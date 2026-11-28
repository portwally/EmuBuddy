/* The PC Transporter's TransDrive floppy controller and its two PC drives.
 *
 * The controller at $CF20-$CF27 is an Apple ISM ("Integrated Sander
 * Machine", the MFM half of what became the SWIM), clocked at 16 MHz. It
 * is a port of the ISM part (reading and writing) of MAME's
 * src/devices/machine/swim1.cpp (Olivier Galibert, BSD-3-Clause), with the
 * PC Transporter's own wiring from MAME's bus/a2bus/pc_xporter.cpp
 * (R. Belmont, Peter Ferrie, BSD-3-Clause); the license is in v30/LICENSE.
 * The ISM is always in ISM mode here: the card's reset knocks it there and
 * the card wiring keeps mode bit 6 set.
 *
 * The drives are PC drives on the end of an Apple controller:
 *   - the ISM's PHASE 0 is the drive's DIRECTION, PHASE 1 its STEP (a step
 *     on the falling edge), and the drive's TRACK 0 comes back on PHASE 2;
 *   - its two enable lines (mode bits 1 and 2, gated by MOTORON) select a
 *     drive, and a selected drive spins;
 *   - HDSEL (mode bit 5) is inverted for the drive's side select;
 *   - the drive's write protect is bit 3 of the handshake register.
 * TransDrive 1 is a 5.25" 360K drive (42 tracks), TransDrive 2 a 3.5" 720K
 * drive (84 tracks), both 300 RPM, MFM at 250 kbit/s, as in MAME.
 *
 * A drive holds a PC disk image (raw sectors: 160K-360K 5.25", 720K 3.5").
 * The track under the head is built as MFM bit cells in IBM's layout, the
 * same gaps as MAME's pc_dsk.cpp (80, 50, 22, 80); a cell is 2 microseconds,
 * 100000 cells a turn. Flux changes the ISM writes go into the cells; when
 * the head leaves the track or the write ends, the track is decoded again
 * and every good sector goes back into the image file.
 *
 * Time is counted in the ISM's half clocks (32 MHz), from the 65816's
 * dfcyc (1.0227 MHz cycles << 16). The Apple side software times the disk
 * with its own polling loops, which run out far too soon when the 65816 is
 * faster than 2.8 MHz. So the disk is fast, like EmuBuddy's fast 3.5" disk
 * emulation: when the software polls for the next byte (reading) or for
 * room in the FIFO (writing) and it isn't there yet, the ISM's clock runs
 * ahead to the moment it is, at most one turn of the disk. The ISM's time
 * may so run ahead of the 65816's; it simply waits for it.
 *
 * EMUBUDDY_PCT_LOG=5 prints the ISM's register accesses. */

#include "transdrive.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TICKS_PER_CELL	64		/* 2 us at 32 MHz */
#define CELLS		100000		/* one turn at 300 RPM */
#define TICKS_PER_TURN	((uint64_t)TICKS_PER_CELL * CELLS)
#define NEVER		(~(uint64_t)0)

enum { M_MARK = 0x100, M_CRC = 0x200, M_CRC0 = 0x400 };
enum {
	P_MINCT, P_MULT, P_SSL, P_SSS, P_SLL, P_SLS, P_RPT, P_CSLS,
	P_LSL, P_LSS, P_LLL, P_LLS, P_LATE, P_TIME0, P_EARLY, P_TIME1
};
enum {
	CSM_INIT, CSM_COUNT_MIN, CSM_WAIT_NON_MIN, CSM_CHECK_MARK,
	CSM_SYNCHRONIZED
};

typedef struct {
	char	path[1024];
	uint8_t	*img;
	long	size;
	int	cyls, sides, spt;
	int	wp;
	int	ro;			/* the file can't be written */
	int	tracks;			/* the drive's: 42 or 84 */
	int	cyl, dir, stp, side;
	int	mon;			/* 0 = the motor runs (active low) */
	/* the track under the head */
	uint8_t	bits[CELLS / 8];
	int	tcyl, tside, tvalid, dirty;
	int	writing;
	uint64_t wr_pos, wr_start;
} Td_drive;

static Td_drive	g_td[2] = {
	{ .tracks = 42, .mon = 1 },
	{ .tracks = 84, .mon = 1 },
};
static Td_drive	*g_cur;			/* the selected drive, or none */
static int	g_hdsel;

/* the ISM */
static uint8_t	m_param[16];
static uint8_t	m_mode = 0x40, m_setup;
static uint8_t	m_error;
static uint8_t	m_param_idx, m_fifo_pos;
static uint8_t	m_tss_sr, m_tss_output, m_current_bit = 0xff;
static uint16_t	m_fifo[2];
static uint16_t	m_sr;
static uint16_t	m_crc = 0xcdb4;
static uint32_t	m_half_cycles_before_change;
static uint8_t	m_correction_factor[2];
static uint64_t	m_latest_edge;
static uint8_t	m_prev_ls = (1 << 2) | 1;
static uint8_t	m_csm_state = CSM_INIT;
static uint32_t	m_csm_error_counter[2];
static uint8_t	m_csm_pair_side, m_csm_min_count;
static uint8_t	m_tsm_out, m_tsm_bits;
static int	m_tsm_mark;
static uint8_t	m_phases;		/* the ISM's phase register */
static uint64_t	m_last_sync;

static int	g_td_log = -1;

static int
td_log(void)
{
	if(g_td_log < 0) {
		const char *s = getenv("EMUBUDDY_PCT_LOG");
		g_td_log = s ? atoi(s) : 0;
	}
	return g_td_log >= 5;
}

/* 65816 time (cycles of 7159090 / 7 Hz, << 16) to ISM half clocks (32
 * MHz). A double keeps it monotonic and exact enough for days. */
static uint64_t
ticks(uint64_t dfcyc)
{
	return (uint64_t)((double)dfcyc * (32000000.0 * 7.0 /
						(7159090.0 * 65536.0)));
}

/* ---- the drive: MFM cells ---- */

static uint16_t
crc_byte(uint16_t crc, uint8_t b)
{
	int i;

	crc ^= (uint16_t)b << 8;
	for(i = 0; i < 8; i++) {
		crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
	}
	return crc;
}

typedef struct {
	uint8_t	*bits;
	int	pos;
	int	last;			/* the last data bit written */
} Mfm_out;

static void
cell(Mfm_out *o, int bit)
{
	if(o->pos < CELLS) {
		if(bit) {
			o->bits[o->pos >> 3] |= 0x80 >> (o->pos & 7);
		}
		o->pos++;
	}
}

static void
mfm_byte(Mfm_out *o, uint8_t b)
{
	int i, d;

	for(i = 7; i >= 0; i--) {
		d = (b >> i) & 1;
		cell(o, !o->last && !d);
		cell(o, d);
		o->last = d;
	}
}

static void
mfm_raw(Mfm_out *o, uint16_t w)		/* a sync word with a missing clock */
{
	int i;

	for(i = 15; i >= 0; i--) {
		cell(o, (w >> i) & 1);
	}
	o->last = w & 1;
}

static void
mfm_fill(Mfm_out *o, uint8_t b, int n)
{
	while(n-- > 0) {
		mfm_byte(o, b);
	}
}

/* IBM's track: gap 4a, IAM, gap 1, then each sector's ID and data */
static void
track_build(Td_drive *d)
{
	Mfm_out	o;
	int	s, i;
	uint16_t crc;
	const uint8_t *data;

	memset(d->bits, 0, sizeof(d->bits));
	d->tcyl = d->cyl;
	d->tside = d->side;
	d->tvalid = 1;
	d->dirty = 0;
	if(!d->img || d->cyl >= d->cyls || d->side >= d->sides) {
		return;			/* unformatted: no flux at all */
	}
	o.bits = d->bits;
	o.pos = 0;
	o.last = 0;
	mfm_fill(&o, 0x4e, 80);
	mfm_fill(&o, 0x00, 12);
	mfm_raw(&o, 0x5224); mfm_raw(&o, 0x5224); mfm_raw(&o, 0x5224);
	mfm_byte(&o, 0xfc);
	mfm_fill(&o, 0x4e, 50);
	for(s = 0; s < d->spt; s++) {
		mfm_fill(&o, 0x00, 12);
		mfm_raw(&o, 0x4489); mfm_raw(&o, 0x4489); mfm_raw(&o, 0x4489);
		crc = 0xcdb4;		/* the CRC of A1 A1 A1 */
		{
			uint8_t id[5] = { 0xfe, (uint8_t)d->cyl,
				(uint8_t)d->side, (uint8_t)(s + 1), 2 };
			for(i = 0; i < 5; i++) {
				mfm_byte(&o, id[i]);
				crc = crc_byte(crc, id[i]);
			}
		}
		mfm_byte(&o, crc >> 8);
		mfm_byte(&o, crc & 0xff);
		mfm_fill(&o, 0x4e, 22);
		mfm_fill(&o, 0x00, 12);
		mfm_raw(&o, 0x4489); mfm_raw(&o, 0x4489); mfm_raw(&o, 0x4489);
		crc = crc_byte(0xcdb4, 0xfb);
		mfm_byte(&o, 0xfb);
		data = d->img + ((long)(d->cyl * d->sides + d->side) * d->spt
								+ s) * 512;
		for(i = 0; i < 512; i++) {
			mfm_byte(&o, data[i]);
			crc = crc_byte(crc, data[i]);
		}
		mfm_byte(&o, crc >> 8);
		mfm_byte(&o, crc & 0xff);
		mfm_fill(&o, 0x4e, 80);
	}
	while(o.pos < CELLS) {
		mfm_byte(&o, 0x4e);
	}
}

static int
cell_get(const Td_drive *d, long c)
{
	c %= CELLS;
	return (d->bits[c >> 3] >> (7 - (c & 7))) & 1;
}

static void
cell_set(Td_drive *d, long c, int v)
{
	c %= CELLS;
	if(v) {
		d->bits[c >> 3] |= 0x80 >> (c & 7);
	} else {
		d->bits[c >> 3] &= ~(0x80 >> (c & 7));
	}
}

/* the data byte in the 16 cells at c: data bits are the odd cells */
static uint8_t
rd_byte(const Td_drive *d, long c)
{
	uint8_t b = 0;
	int	k;

	for(k = 0; k < 8; k++) {
		b = (uint8_t)((b << 1) | cell_get(d, c + 2 * k + 1));
	}
	return b;
}

/* the track's cells back into sectors: every ID with a good CRC followed
 * by a data field with a good CRC. The scan starts where the last write
 * started and goes on for two turns, so that a sector across that point is
 * found too; the first good copy of a sector wins. A write covers less than
 * a turn (formatting writes about 95% of one, from wherever the disk is:
 * the ISM has no index), and what is left of the old track must not win
 * over what was just written. */
static void
track_decode(Td_drive *d)
{
	long	c, start = (long)((d->wr_start / TICKS_PER_CELL) % CELLS);
	long	end = start + 2L * CELLS;
	uint16_t sr = 0;
	int	have_id = 0, id_r = 0, id_n = 0;
	long	id_at = 0;
	uint8_t	buf[6 + 1024];
	char	found[64];
	int	saved = 0;
	FILE	*f;

	if(!d->img || d->tcyl >= d->cyls || d->tside >= d->sides) {
		return;
	}
	memset(found, 0, sizeof(found));
	for(c = start; c < end; c++) {
		sr = (sr << 1) | cell_get(d, c);
		if(sr != 0x4489) {
			continue;
		}
		/* a sync: count those in a row, then read the mark */
		{
			long	p = c + 1;
			int	n = 1, i, j, len;
			uint16_t crc;
			uint8_t	mark;

			while(p + 16 <= end + CELLS) {
				uint16_t w = 0;
				for(i = 0; i < 16; i++) {
					w = (w << 1) | cell_get(d, p + i);
				}
				if(w != 0x4489) {
					break;
				}
				n++;
				p += 16;
			}
			c = p - 1;
			sr = 0;
			if(n < 3) {
				continue;
			}
			/* the bytes after the syncs: data bits are the odd
			 * cells */
			mark = rd_byte(d, p);
			if(mark == 0xfe) {
				for(j = 0; j < 6; j++) {
					buf[j] = rd_byte(d, p + 16 + 16 * j);
				}
				crc = crc_byte(0xcdb4, 0xfe);
				for(j = 0; j < 6; j++) {
					crc = crc_byte(crc, buf[j]);
				}
				have_id = (crc == 0);
				id_r = buf[2];
				id_n = buf[3];
				id_at = p;
				c = p + 16 * 7 - 1;
			} else if((mark == 0xfb || mark == 0xf8) && have_id &&
						p - id_at < 16 * 80) {
				have_id = 0;
				len = 128 << (id_n & 3);
				if(len != 512) {
					continue;
				}
				crc = crc_byte(0xcdb4, mark);
				for(j = 0; j < len + 2; j++) {
					buf[j] = rd_byte(d, p + 16 + 16 * j);
					crc = crc_byte(crc, buf[j]);
				}
				c = p + 16 * (len + 3) - 1;
				if(crc != 0 || id_r < 1 || id_r > d->spt ||
							found[id_r]) {
					continue;
				}
				found[id_r] = 1;
				memcpy(d->img + ((long)(d->tcyl * d->sides +
					d->tside) * d->spt + id_r - 1) * 512,
					buf, 512);
				saved++;
			}
		}
	}
	if(td_log()) {
		printf("transdrive: track %d side %d written back, %d "
			"sectors\n", d->tcyl, d->tside, saved);
	}
	if(!saved || !d->path[0]) {
		return;
	}
	f = fopen(d->path, "r+b");
	if(!f) {
		printf("transdrive: can't write %s\n", d->path);
		return;
	}
	{
		long off = (long)(d->tcyl * d->sides + d->tside) * d->spt * 512;
		fseek(f, off, SEEK_SET);
		fwrite(d->img + off, 1, (size_t)d->spt * 512, f);
	}
	fclose(f);
}

static void
track_flush(Td_drive *d)
{
	if(d->tvalid && d->dirty) {
		track_decode(d);
		d->dirty = 0;
	}
}

static void
track_need(Td_drive *d)
{
	if(!d->tvalid || d->tcyl != d->cyl || d->tside != d->side) {
		track_flush(d);
		track_build(d);
	}
}

/* the next flux change at or after tick from */
static uint64_t
next_transition(Td_drive *d, uint64_t from)
{
	uint64_t base, c, n;

	if(!d || !d->img || d->mon) {
		return NEVER;
	}
	track_need(d);
	base = from - from % TICKS_PER_TURN;
	c = (from % TICKS_PER_TURN + TICKS_PER_CELL - 1) / TICKS_PER_CELL;
	for(n = 0; n <= CELLS; n++, c++) {
		long cc = (long)(c % CELLS);
		if((cc & 7) == 0 && d->bits[cc >> 3] == 0 && n + 8 <= CELLS) {
			n += 7;
			c += 7;
			continue;
		}
		if(cell_get(d, cc)) {
			return base + c * TICKS_PER_CELL;
		}
	}
	return NEVER;
}

static void
write_clear(Td_drive *d, uint64_t from, uint64_t to)
{
	uint64_t c = (from + TICKS_PER_CELL - 1) / TICKS_PER_CELL;
	uint64_t e = (to + TICKS_PER_CELL / 2) / TICKS_PER_CELL;

	if(e > c + CELLS) {
		c = e - CELLS;
	}
	for(; c < e; c++) {
		cell_set(d, (long)(c % CELLS), 0);
	}
}

static void
write_start(Td_drive *d, uint64_t t)
{
	if(!d || !d->img || d->mon || d->wp || d->writing) {
		return;
	}
	track_need(d);
	d->writing = 1;
	d->wr_pos = d->wr_start = t;
}

static void
write_flux(Td_drive *d, uint64_t t)
{
	uint64_t c;

	if(!d || !d->writing) {
		return;
	}
	c = (t + TICKS_PER_CELL / 2) / TICKS_PER_CELL;
	write_clear(d, d->wr_pos, c * TICKS_PER_CELL);
	cell_set(d, (long)(c % CELLS), 1);
	d->wr_pos = c * TICKS_PER_CELL + 1;
	d->dirty = 1;
}

static void
write_end(Td_drive *d, uint64_t t)
{
	if(!d || !d->writing) {
		return;
	}
	write_clear(d, d->wr_pos, t);
	if(td_log()) {
		printf("transdrive: write on track %d side %d, %.0f cells\n",
			d->cyl, d->side, (double)(t - d->wr_start) /
							TICKS_PER_CELL);
	}
	d->writing = 0;
	d->dirty = 1;
	track_flush(d);
}

static void
drive_step(Td_drive *d, int dir, int stp)
{
	d->dir = dir;
	if(d->stp != stp) {
		d->stp = stp;
		if(!stp) {		/* a step on the falling edge */
			if(d->dir) {
				d->cyl--;
			} else {
				d->cyl++;
			}
			if(d->cyl < 0) {
				d->cyl = 0;
			} else if(d->cyl > d->tracks - 1) {
				d->cyl = d->tracks - 1;
			}
		}
	}
}

/* ---- the card's wiring (pc_xporter.cpp) ---- */

static void
phases_out(void)
{
	uint8_t p = m_phases & (m_phases >> 4);	/* outputs enabled */

	if(g_cur) {
		drive_step(g_cur, p & 1, (p >> 1) & 1);
	}
}

static void
devsel_w(int devsel, uint64_t t)
{
	Td_drive *nd = (devsel >= 1 && devsel <= 2) ? &g_td[devsel - 1] : 0;
	int i;

	if(nd == g_cur) {
		return;
	}
	if(g_cur) {
		write_end(g_cur, t);
	}
	for(i = 0; i < 2; i++) {
		g_td[i].mon = (&g_td[i] == nd) ? 0 : 1;
	}
	g_cur = nd;
	phases_out();
	if(g_cur) {
		g_hdsel = (m_mode >> 5) & 1;
		g_cur->side = g_hdsel ? 0 : 1;
	}
}

static void
hdsel_w(int state)
{
	if(state != g_hdsel && g_cur) {
		g_cur->side = state ? 0 : 1;
	}
	g_hdsel = state;
}

/* ---- the ISM (swim1.cpp) ---- */

static void
crc_clear(void)
{
	m_crc = 0xcdb4;
}

static void
crc_update(int bit)
{
	if((m_crc ^ (bit ? 0x8000 : 0x0000)) & 0x8000) {
		m_crc = (m_crc << 1) ^ 0x1021;
	} else {
		m_crc = m_crc << 1;
	}
}

static void
fifo_clear(void)
{
	m_fifo_pos = 0;
	crc_clear();
}

static int
fifo_push(uint16_t data)
{
	if(m_fifo_pos >= 2) {
		return 1;
	}
	m_fifo[m_fifo_pos++] = data;
	return 0;
}

static uint16_t
fifo_pop(void)
{
	uint16_t r;

	if(m_fifo_pos == 0) {
		return 0xffff;
	}
	r = m_fifo[0];
	m_fifo[0] = m_fifo[1];
	m_fifo_pos--;
	return r;
}

/* the sum of the cell-length thresholds, the first k of them */
static uint64_t
thresh(int scale, int a, int b, int k)
{
	uint32_t v = m_param[P_MINCT] + 3 * 2;

	if(k >= 1) v += m_param[a] + 2 * 2;
	if(k >= 2) v += m_param[b] + 2 * 2;
	if(k >= 3) v += m_param[P_RPT] + 2 * 2;
	return ((uint64_t)scale * v) >> 8;
}

static uint32_t
count_cells(uint64_t cycles, int scale, int a, int b)
{
	uint32_t k;

	for(k = 0; k < 4; k++) {
		if(cycles <= thresh(scale, a, b, (int)k)) {
			return k;
		}
	}
	return 4;
}

static void
ism_sync(uint64_t next_sync)
{
	if(m_last_sync > next_sync) {
		return;
	}
	if(!(m_mode & 0x08)) {
		m_last_sync = next_sync;
		return;
	}
	if(m_mode & 0x10) {
		/* write */
		uint64_t cycles = next_sync - m_last_sync;

		while(cycles) {
			if(m_half_cycles_before_change) {
				if(cycles >= m_half_cycles_before_change) {
					cycles -= m_half_cycles_before_change;
					m_half_cycles_before_change = 0;
				} else {
					m_half_cycles_before_change -= cycles;
					cycles = 0;
					break;
				}
			}
			if(m_tss_output & 0xc) {
				int bit;
				if(m_tss_output & 8) {
					bit = (m_tss_output >> 1) & 1;
					m_tss_output &= ~0xa;
				} else {
					bit = m_tss_output & 1;
					m_tss_output = 0;
				}
				if(bit) {
					write_flux(g_cur, next_sync - cycles);
					m_half_cycles_before_change =
						m_param[P_TIME1] + 2 * 2;
				} else {
					m_half_cycles_before_change =
						m_param[P_TIME0] + 2 * 2;
				}
				if(m_setup & 8) {
					m_half_cycles_before_change <<= 1;
				}
				continue;
			}
			if(m_current_bit == 0xff) {
				/* MAME stops here (a sequence break) */
				break;
			}
			if(m_current_bit == 0) {
				if(m_sr & M_CRC) {
					m_sr = m_crc >> 8;
				} else {
					uint16_t r = fifo_pop();
					if(r == 0xffff && !m_error) {
						m_error |= 0x01;
						write_end(g_cur, m_last_sync);
						m_current_bit = 0xff;
						m_half_cycles_before_change = 0;
						m_mode &= ~8;
						break;
					}
					if(r & M_CRC) {
						m_sr = M_CRC | (m_crc >> 8);
					} else {
						m_sr = r & (M_MARK | M_CRC | 0xff);
					}
				}
				m_current_bit = 8;
				if(m_sr & M_MARK) {
					crc_clear();
				}
			}
			m_current_bit--;
			{
				int bit = (m_sr >> m_current_bit) & 1;
				if(!(m_sr & M_MARK)) {
					crc_update(bit);
				}
				m_tss_sr = (m_tss_sr << 1) | bit;
				if(m_setup & 0x40) {
					m_tss_output = 4 | bit;
				} else {
					static const uint8_t tss[4] =
						{ 5, 0xd, 4, 5 };
					if((m_sr & M_MARK) &&
						((m_tss_sr & 0xf) == 8)) {
						m_tss_output = 0xc;
					} else {
						m_tss_output = tss[m_tss_sr & 3];
					}
				}
			}
		}
	} else {
		/* read */
		while(m_last_sync < next_sync) {
			uint64_t cycles_to_next, when;
			int	will_hit_edge, scale, i;
			uint32_t sct, lct;
			int	resolved_ls_count = 0;
			int	resolved_ls_type[2] = { 0, 0 };

			when = next_transition(g_cur, m_latest_edge + 2);
			if(when == NEVER || when > next_sync) {
				cycles_to_next = next_sync - m_latest_edge;
				will_hit_edge = 0;
			} else {
				cycles_to_next = when - m_latest_edge;
				will_hit_edge = 1;
			}
			scale = m_correction_factor[m_csm_pair_side];
			if(scale < 192) {
				scale |= 256;
			}
			if(m_prev_ls == 0x5) {
				/* the previous was short */
				sct = count_cells(cycles_to_next, scale,
							P_SSS, P_SLS);
				lct = count_cells(cycles_to_next, scale,
							P_SSL, P_SLL);
			} else if(m_prev_ls == 0x6 || m_prev_ls == 0x7 ||
					m_prev_ls == 0x9 || m_prev_ls == 0xd) {
				/* marginal */
				sct = count_cells(cycles_to_next, scale,
							P_LSS, P_CSLS);
				lct = count_cells(cycles_to_next, scale,
							P_LSL, P_CSLS);
			} else {
				/* long */
				sct = count_cells(cycles_to_next, scale,
							P_LSS, P_LLS);
				lct = count_cells(cycles_to_next, scale,
							P_LSL, P_LLL);
			}
			if((sct == 4 || lct == 4) && !m_error) {
				m_error |= 0x20;
			}
			if(will_hit_edge) {
				int previous_marginal, current_marginal;

				if(sct == 0) {
					sct = lct = 1;
				}
				if(sct == 4) {
					sct = 3;
				}
				if(lct == 4) {
					lct = 3;
				}
				previous_marginal = m_prev_ls == 0x6 ||
					m_prev_ls == 0x7 || m_prev_ls == 0x9 ||
					m_prev_ls == 0xd;
				current_marginal = (sct == 1 && lct > 1) ||
					(lct == 1 && sct > 1);
				if(previous_marginal && current_marginal) {
					if(!m_error) {
						m_error |= 0x40;
					}
					resolved_ls_count = 2;
					resolved_ls_type[0] = (m_prev_ls >> 2) & 3;
					resolved_ls_type[1] = (int)lct;
				} else {
					if(previous_marginal) {
						resolved_ls_type[resolved_ls_count++]
						    = (sct == 1) ? (m_prev_ls & 3)
						    : ((m_prev_ls >> 2) & 3);
					}
					if(!current_marginal) {
						resolved_ls_type[resolved_ls_count++]
						    = (int)(sct == 1 ? sct : lct);
					}
				}
				m_prev_ls = (uint8_t)((lct << 2) | sct);
			}

			for(i = 0; i != resolved_ls_count; i++) {
				int type = resolved_ls_type[i];
				int drop_one_bit = 0;

				switch(m_csm_state) {
				case CSM_INIT:
					m_csm_error_counter[0] =
						m_csm_error_counter[1] = 0;
					m_csm_pair_side = 0;
					m_csm_min_count = 0;
					m_csm_state = CSM_COUNT_MIN;
					break;
				case CSM_COUNT_MIN:
					if(type != 1) {
						m_csm_state = CSM_INIT;
						break;
					}
					m_csm_error_counter[m_csm_pair_side] +=
						m_param[P_MULT] *
						(uint32_t)(cycles_to_next >> 1);
					m_csm_min_count++;
					if(m_csm_min_count == 64) {
						int j;
						for(j = 0; j != 2; j++) {
							m_correction_factor[j] =
							    (uint8_t)(m_csm_error_counter[j] >> 8);
							if(!m_error &&
							  (m_csm_error_counter[j] < 0xc000 ||
							   m_csm_error_counter[j] >= 0x1c000)) {
								m_error |= 0x08;
							}
						}
						m_csm_state = CSM_WAIT_NON_MIN;
					}
					break;
				case CSM_WAIT_NON_MIN:
					if(type == 1) {
						break;
					}
					m_csm_state = CSM_CHECK_MARK;
					m_tsm_out = 0;
					m_tsm_mark = 0;
					m_tsm_bits = 0;
					crc_clear();
					drop_one_bit = 1;
					/* fall through */
				case CSM_CHECK_MARK:
				case CSM_SYNCHRONIZED:
					if(m_setup & 0x04) {
						int k;
						for(k = 0; k != type; k++) {
							int bit = (k + 1 == type);
							m_tsm_out = (m_tsm_out << 1) | bit;
							if(m_tsm_out & 0x80) {
								if(fifo_push(m_tsm_out) && !m_error) {
									m_error |= 0x01;
								}
								m_tsm_out = 0;
							}
						}
					} else {
						static const uint32_t nb[6] =
							{ 1, 1, 2, 1, 2, 2 };
						static const uint32_t bb[6] =
							{ 1, 0, 1, 0, 1, 0 };
						int idx = (m_tsm_out & 1 ? 0 : 3) +
								type - 1;
						int nbc = (int)nb[idx];
						int bbc = (int)bb[idx];
						int k;

						if(drop_one_bit) {
							nbc--;
						}
						if(idx == 5) {
							m_tsm_mark = 1;
						}
						for(k = 0; k != nbc; k++) {
							int bit = (bbc >> (nbc - 1 - k)) & 1;
							m_tsm_out = (m_tsm_out << 1) | bit;
							m_tsm_bits++;
							crc_update(bit);
							if(m_tsm_bits == 8) {
								uint16_t val;
								if(m_csm_state == CSM_CHECK_MARK) {
									if(!m_tsm_mark) {
										m_csm_state = CSM_INIT;
										break;
									}
									m_csm_state = CSM_SYNCHRONIZED;
								}
								val = m_tsm_out & 0xff;
								if(m_tsm_mark) {
									m_tsm_mark = 0;
									val |= M_MARK;
									crc_clear();
								}
								if(!m_crc) {
									val |= M_CRC0;
								}
								if(fifo_push(val) && !m_error) {
									m_error |= 0x01;
								}
								m_tsm_bits = 0;
							}
						}
					}
					break;
				}
				m_csm_pair_side = !m_csm_pair_side;
			}

			if(will_hit_edge) {
				m_latest_edge += cycles_to_next;
				m_last_sync = m_latest_edge;
			} else {
				m_last_sync = next_sync;
			}
		}
	}
	m_last_sync = next_sync;
}

static uint8_t
ism_read(int reg, uint64_t t)
{
	ism_sync(t);
	switch(reg & 7) {
	case 0: {			/* data */
		uint16_t r = fifo_pop();
		if(!m_error) {
			if(r == 0xffff) {
				m_error |= 4;
			} else if(r & M_MARK) {
				m_error |= 2;
			}
		}
		return (uint8_t)r;
	}
	case 1: {			/* mark */
		uint16_t r = fifo_pop();
		if(!m_error && r == 0xffff) {
			m_error |= 4;
		}
		return (uint8_t)r;
	}
	case 2: {			/* error */
		uint8_t err = m_error;
		m_error = 0;
		return err;
	}
	case 3: {			/* parameter RAM */
		uint8_t r = m_param[m_param_idx];
		m_param_idx = (m_param_idx + 1) & 15;
		return r;
	}
	case 4:				/* phases */
		return m_phases;
	case 5:
		return m_setup;
	case 6:
		return m_mode;
	default: {			/* 7: handshake */
		uint8_t h = 0;
		if(m_fifo_pos > 0) {
			if(m_fifo[m_fifo_pos - 1] & M_MARK) {
				h |= 0x01;
			}
			if(!(m_fifo[m_fifo_pos - 1] & M_CRC0)) {
				h |= 0x02;
			}
		}
		if(!g_cur || !g_cur->img || g_cur->wp) {
			h |= 0x0c;
		}
		if(m_error) {
			h |= 0x20;
		}
		if(m_mode & 0x10) {
			if(m_fifo_pos == 0) {
				h |= 0xc0;
			} else if(m_fifo_pos == 1) {
				h |= 0x80;
			}
		} else {
			if(m_fifo_pos == 2) {
				h |= 0xc0;
			} else if(m_fifo_pos == 1) {
				h |= 0x80;
			}
		}
		return h;
	}
	}
}

static void
ism_write(int reg, uint8_t data, uint64_t t)
{
	uint8_t prev_mode = m_mode;

	ism_sync(t);
	switch(reg & 7) {
	case 0:
		if(fifo_push(data) && !m_error) {
			m_error |= 0x04;
		}
		break;
	case 1:
		if(fifo_push(M_MARK | data) && !m_error) {
			m_error |= 0x04;
		}
		break;
	case 2:
		if(fifo_push(M_CRC) && !m_error) {
			m_error |= 0x04;
		}
		break;
	case 3:
		m_param[m_param_idx] = data;
		m_param_idx = (m_param_idx + 1) & 15;
		break;
	case 4:
		m_phases = data;
		phases_out();
		break;
	case 5:
		m_setup = data;
		break;
	case 6:				/* mode: clear bits (never bit 6) */
		m_mode &= ~(data & ~0x40);
		m_param_idx = 0;
		break;
	case 7:				/* mode: set bits */
		m_mode |= data | 0x40;
		break;
	}
	if(m_mode & 0x01) {
		fifo_clear();
	}
	if((m_mode ^ prev_mode) & 0x86) {
		devsel_w(m_mode & 0x80 ? (m_mode >> 1) & 3 : 0, t);
	}
	if((m_mode ^ prev_mode) & 0x20) {
		hdsel_w((m_mode >> 5) & 1);
	}
	if((m_mode & 0x18) == 0x18 && (prev_mode & 0x18) != 0x18) {
		/* write mode on */
		m_current_bit = 0;
		write_start(g_cur, m_last_sync);
	} else if((prev_mode & 0x18) == 0x18 && (m_mode & 0x18) != 0x18) {
		/* write mode off */
		write_end(g_cur, m_last_sync);
		m_current_bit = 0xff;
		m_half_cycles_before_change = 0;
	}
	if((m_mode & 0x18) == 0x08 && (prev_mode & 0x18) != 0x08) {
		/* read mode on */
		m_current_bit = 0;
		m_sr = 0;
		m_latest_edge = m_last_sync;
		m_prev_ls = (1 << 2) | 1;
		m_csm_state = m_setup & 0x04 ? CSM_SYNCHRONIZED : CSM_INIT;
		m_csm_error_counter[0] = m_csm_error_counter[1] = 0;
		m_correction_factor[0] = m_correction_factor[1] = 0;
		m_csm_pair_side = 0;
		m_csm_min_count = 0;
	} else if((prev_mode & 0x18) == 0x08 && (m_mode & 0x18) != 0x08) {
		/* read mode off */
		m_current_bit = 0xff;
		m_half_cycles_before_change = 0;
	}
}

/* ---- the card's registers $CF20-$CF27 ---- */

/* the fast disk: run the ISM ahead until a byte (or room) is there */
static void
fast_forward(uint64_t t)
{
	uint64_t start, step = 16 * TICKS_PER_CELL;

	if(!(m_mode & 0x08) || !g_cur || !g_cur->img || g_cur->mon) {
		return;
	}
	ism_sync(t);
	start = m_last_sync;
	if(m_mode & 0x10) {
		while(m_fifo_pos >= 2 && (m_mode & 0x08) &&
				m_last_sync - start < TICKS_PER_TURN) {
			ism_sync(m_last_sync + step);
		}
	} else {
		while(m_fifo_pos == 0 && m_last_sync - start < TICKS_PER_TURN) {
			ism_sync(m_last_sync + step);
		}
	}
}

unsigned
transdrive_read(int reg, uint64_t dfcyc)
{
	uint64_t t = ticks(dfcyc);
	unsigned v;

	switch(reg & 7) {
	case 4:
		/* TRACK 0 comes back on PHASE 2, active low */
		v = (m_phases & ~0x04) |
			((!g_cur || g_cur->cyl != 0) ? 0x04 : 0x00);
		break;
	case 7:
		fast_forward(t);
		v = ism_read(7, t) & ~0x08;
		if(g_cur && g_cur->img && !g_cur->wp) {
			v |= 0x08;
		}
		break;
	case 0: case 1:
		fast_forward(t);
		v = ism_read(reg, t);
		break;
	default:
		v = ism_read(reg, t);
		break;
	}
	if(td_log()) {
		printf("transdrive: $CF2%d -> %02x\n", reg & 7, v);
	}
	return v;
}

void
transdrive_write(int reg, unsigned val, uint64_t dfcyc)
{
	if(td_log()) {
		printf("transdrive: $CF2%d <- %02x\n", reg & 7, val);
	}
	ism_write(reg & 7, (uint8_t)val, ticks(dfcyc));
}

void
transdrive_reset(uint64_t dfcyc)
{
	int i;

	if(g_cur) {
		write_end(g_cur, ticks(dfcyc));
	}
	g_cur = 0;
	for(i = 0; i < 2; i++) {
		g_td[i].mon = 1;
	}
	g_hdsel = 0;
	m_mode = 0x40;			/* the card's door knock */
	m_setup = 0;
	m_param_idx = 0;
	memset(m_param, 0, sizeof(m_param));
	m_error = 0;
	m_fifo_pos = 0;
	m_current_bit = 0xff;
	m_half_cycles_before_change = 0;
	m_phases = 0;
	m_last_sync = ticks(dfcyc);
}

/* ---- disks ---- */

static int
geometry(long size, int *cyls, int *sides, int *spt)
{
	static const long g[][4] = {
		{ 163840, 40, 1, 8 }, { 184320, 40, 1, 9 },
		{ 327680, 40, 2, 8 }, { 368640, 40, 2, 9 },
		{ 737280, 80, 2, 9 },
	};
	unsigned i;

	for(i = 0; i < sizeof(g) / sizeof(g[0]); i++) {
		if(size == g[i][0]) {
			*cyls = (int)g[i][1];
			*sides = (int)g[i][2];
			*spt = (int)g[i][3];
			return 0;
		}
	}
	return -1;
}

int
transdrive_insert(int drive, const char *path)
{
	Td_drive *d;
	FILE	*f;
	long	size;

	if(drive < 0 || drive > 1) {
		return -1;
	}
	transdrive_eject(drive);
	if(!path || !path[0]) {
		return 0;
	}
	d = &g_td[drive];
	f = fopen(path, "rb");
	if(!f) {
		printf("transdrive: can't open %s\n", path);
		return -1;
	}
	fseek(f, 0, SEEK_END);
	size = ftell(f);
	fseek(f, 0, SEEK_SET);
	if(geometry(size, &d->cyls, &d->sides, &d->spt)) {
		printf("transdrive: %s is not a PC disk image (%ld bytes; "
			"160K-360K or 720K)\n", path, size);
		fclose(f);
		return -1;
	}
	d->img = malloc((size_t)size);
	if(!d->img || fread(d->img, 1, (size_t)size, f) != (size_t)size) {
		fclose(f);
		free(d->img);
		d->img = 0;
		return -1;
	}
	fclose(f);
	d->size = size;
	snprintf(d->path, sizeof(d->path), "%s", path);
	f = fopen(path, "r+b");
	d->wp = d->ro = (f == 0);
	if(f) {
		fclose(f);
	}
	d->tvalid = 0;
	printf("transdrive: drive %d: %s (%d tracks, %d side%s, %d sectors)"
		"%s\n", drive + 1, path, d->cyls, d->sides,
		d->sides > 1 ? "s" : "", d->spt, d->wp ? ", locked" : "");
	return 0;
}

void
transdrive_eject(int drive)
{
	Td_drive *d;

	if(drive < 0 || drive > 1) {
		return;
	}
	d = &g_td[drive];
	if(d->writing) {
		d->writing = 0;
		d->dirty = 1;
	}
	track_flush(d);
	free(d->img);
	d->img = 0;
	d->path[0] = 0;
	d->tvalid = 0;
}

int
transdrive_locked(int drive)
{
	return drive >= 0 && drive <= 1 && g_td[drive].img && g_td[drive].wp;
}

int
transdrive_read_only(int drive)
{
	return drive >= 0 && drive <= 1 && g_td[drive].img && g_td[drive].ro;
}

/* the Lock box: a write-protect tab (a read-only file stays locked) */
void
transdrive_set_lock(int drive, int on)
{
	if(drive >= 0 && drive <= 1 && g_td[drive].img) {
		g_td[drive].wp = on || g_td[drive].ro;
	}
}

const char *
transdrive_path(int drive)
{
	return (drive >= 0 && drive <= 1) ? g_td[drive].path : "";
}

void
transdrive_flush(void)
{
	int i;

	for(i = 0; i < 2; i++) {
		if(!g_td[i].writing) {
			track_flush(&g_td[i]);
		}
	}
}
