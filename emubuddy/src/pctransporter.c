/* Applied Engineering PC Transporter for EmuBuddy: a PC-XT on an Apple II
 * card (NEC V30, 768 KB of RAM, CGA, a floppy controller).
 *
 * A port of MAME's src/devices/bus/a2bus/pc_xporter.cpp (R. Belmont, with
 * reverse-engineering by Peter Ferrie, BSD-3-Clause; commit ef242a94). The
 * card has no ROM: the Apple side software (AEPC.SYSTEM) loads the PC's
 * BIOS into the card's RAM at $A0000, which the V30 also sees at $F0000,
 * and then lets the V30 run. In the slot:
 *   $Cs00-$CsFF  nothing (reading it hands the card $C800-$CFFF)
 *   $C800-$CBFF  the PC's I/O ports $000-$3FF: a mailbox both CPUs see
 *   $CC00-$CDFF  a 512-byte window into the card's RAM ($CF05/$CF06)
 *   $CE00-$CEFF  a 256-byte window into the card's RAM ($CF0E/$CF0F)
 *   $CF00-$CF02  a pointer into the card's RAM, $CF03 reads or writes there
 *                and steps, $CF04 without stepping
 *   $CF20-$CF27  the TransDrive floppy controller (an Apple ISM)
 *   $CF2C-$CF2F  the CGA's 6845 and mode registers
 *   $CF30/$CF31  control, clear/set pairs: bit 4 V30 RESET, bit 5 V30 HALT,
 *                bit 6 INT to the V30, bit 7 the card's IRQ to the 65816
 *   $CF32        the transfer handshake: bit 7 = PC data pending / done
 *   $CF34/$CF35  the PC I/O port the V30 touched
 *   $CF36        modifier keys (for a IIe; the IIgs driver reads $C025)
 * Every other byte of $CF00-$CFFE is plain storage, as in MAME.
 *
 * The V30 (v30/, MAME's NEC core) runs at 7.16 MHz, 7 clocks to each 1 MHz
 * cycle of the IIgs, in step with the 65816: an event (EV_PCT) runs it once
 * per scan line. It sees the card's RAM at $00000-$AFFFF, the BIOS (the RAM
 * at $A0000) again at $F0000, and the CGA's 16 KB at $B8000 (mirrored at
 * $BC000). Its I/O ports $000-$3FF are the mailbox: a table the Apple side
 * keeps in the card's RAM ($BF400) says which ports the 6502 must serve.
 * Touching one stops the V30 and raises the card's IRQ; the 6502 reads the
 * port number at $CF34/$CF35, does the work and lets the V30 go on with
 * $CF32. A port read the 6502 must answer is run again afterwards. The
 * 6502 also plays the PC's interrupt controller: it raises the V30's INT
 * with $CF31 bit 6 and leaves the vector at $BFFFE. The CGA's registers
 * ($3D0-$3DF) are on the card itself.
 *
 * The CGA's picture (pctransporter_picture) is shown in the window while the
 * PC runs, as a monitor on the card would; View > PC Transporter Screen
 * switches back to the IIgs. Text needs IBM's CGA character ROM, which
 * EmuBuddy doesn't ship: the user's file is read (the setting "PC
 * Transporter CGA ROM", -cgarom, or MAME's cga.zip / 5788005.u33 next to the
 * IIgs ROM). Without it the IIgs's own character set stands in.
 *
 * As in MAME, the PC's 8253 timer, 8237 DMA and 8259 are not reachable by
 * the V30: the Apple side software does that work.
 *
 * EMUBUDDY_PCT_LOG=1 prints the control register writes, =2 also the other
 * $CFxx registers, =3 also their reads, =4 also the V30's stops for the
 * 6502. EMUBUDDY_PCT_DUMP=<file> writes the
 * card's 768 KB of RAM to <file>.1, .2, ... each time the Apple side lets the
 * V30 out of HALT, and to <file>.end when EmuBuddy ends (with <file>.cga,
 * the CGA's memory, and <file>.ports, the mailbox). EMUBUDDY_PCT_SHOT=<file>
 * writes the PC's 640x200 picture as a PPM file when EmuBuddy ends.
 * EMUBUDDY_PCT_INSERT="<frame>:<1|2>:<image>" puts a PC disk image into a
 * TransDrive at that frame. The TransDrive controller is transdrive.c. */

#include "defc.h"
#include "slotcard.h"
#include "v30/v30.h"
#include "transdrive.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define PCT_RAM_SIZE		(768 * 1024)
/* the per-port routing nibbles at the top of the card's RAM */
#define PCT_PORT_ROUTING	0xbf400

int	g_pctransporter_slot = 0;	/* config: the card's slot, 0 = none */

static byte	g_pct_ram[PCT_RAM_SIZE];
static byte	g_pct_c800_ram[0x400];	/* the PC's ports $000-$3FF */
static byte	g_pct_regs[0x400];	/* $CC00-$CFFF as plain storage */
static byte	g_pct_cga_vram[0x4000];	/* the CGA's 16 KB at $B8000 */
static word32	g_pct_offset;		/* $CF00-$CF02 */
static word32	g_pct_cc00_offset, g_pct_ce00_offset;
static byte	g_pct_cpu_status;	/* bits 4/5: V30 RESET/HALT asserted */
static byte	g_pct_control;
static int	g_pct_irq_enable;
static int	g_pct_reset_during_halt;
static byte	g_pct_data_pending;	/* bit 7: a V30 access waits */
static byte	g_pct_xfer_complete;
static int	g_pct_slot;		/* where it is plugged in, 0 = out */
static int	g_pct_log = -1;
static int	g_pct_dumped;

/* the V30 */
static v30	*g_pct_cpu;
static int	g_pct_enabled;		/* let out of HALT once (MAME's DISABLE) */
static int	g_pct_halt_line = 1;	/* HALT input, $CF31/$CF30 bit 5 */
static int	g_pct_reset_line;	/* RESET input, $CF31/$CF30 bit 4 */
static int	g_pct_stalled;		/* waits for the 6502 ($CF32) */
static word32	g_pct_in_restart = 0xffff;	/* port read being run again */
static int	g_pct_apple_io;		/* the Apple side touches a port */
static dword64	g_pct_last_dfcyc;	/* V30 time is up to here */
static dword64	g_pct_frac;		/* V30 clocks << 16 not run yet */
static long	g_pct_budget;		/* clocks owed to the V30 (or ahead) */
static dword64	g_pct_clocks;		/* V30 clocks since attach */
static int	g_pct_event;		/* EV_PCT is queued */

/* the CGA's registers */
static int	g_cga_index;
static byte	g_cga_crtc[32];
static byte	g_cga_mode, g_cga_color;

/* the CGA's picture */
char	*g_pct_cga_rom = "";		/* config: the CGA character ROM file */
int	g_pct_show_pc = 1;		/* config: show the PC screen when it runs */
char	*g_pct_flop1 = "";		/* config: TransDrive 1's disk image */
char	*g_pct_flop2 = "";		/* config: TransDrive 2's disk image */
static byte	g_cga_font[256 * 8];	/* 8x8 cells, from the ROM at $1800 */
static int	g_cga_font_state;	/* 0 not tried, 1 the ROM, 2 the IIgs's */
static char	g_pct_rom_dir[1024];	/* the IIgs ROM: look next to it */
static word32	g_cga_pix[640 * 200];
/* the Apple side draws on the PC screen (title, warnings) while the V30 is
 * halted: the PC screen shows when it did so since the V30 was halted */
static dword64	g_pct_apple_cga_dfcyc, g_pct_halt_dfcyc;
extern word32	g_vbl_count;
extern byte	g_font_array[256][8];	/* video.c: the IIgs's character set */

extern dword64	g_cur_dfcyc;
void	add_event_pct(dword64 dfcyc);
void	remove_event_pct(void);

#define PCT_LINE_DFCYC	(65LL << 16)	/* run the V30 once per scan line */

static int
pct_log(void)
{
	if(g_pct_log < 0) {
		g_pct_log = getenv("EMUBUDDY_PCT_LOG") ?
					atoi(getenv("EMUBUDDY_PCT_LOG")) : 0;
	}
	return g_pct_log;
}

/* The Apple side can aim its windows anywhere in a 24-bit space, but only
 * the card's 768 KB decodes */
static unsigned
ram_r(word32 addr)
{
	return (addr < PCT_RAM_SIZE) ? g_pct_ram[addr] : 0xff;
}

static void
ram_w(word32 addr, unsigned val)
{
	if(addr < PCT_RAM_SIZE) {
		g_pct_ram[addr] = val;
	}
}

/* The card's timer: an NEC uPD71054 (an 8254) at $CF28-$CF2B, counters 0-2
 * and the control word, clocked at 1.193182 MHz like a PC's. The Apple side
 * passes the PC's ports $40-$43 to it. Counter 0's output is the PC's
 * heartbeat: each rising edge sets $CF32 bit 5 (with $CF30 bit 7) and raises
 * the card's IRQ; the 6502 driver ($215B) then writes $20 to $CF32 and gives
 * the V30 IRQ 0 (INT 8). Worked out from the 2.0 driver, MAME doesn't have it. */
typedef struct {
	int	mode, rw, running, null_count;
	unsigned n;			/* the count loaded, 0 = 65536 */
	dword64	start;			/* tick it was loaded at */
	unsigned pending_n;		/* modes 2/3: a new count for the next period */
	dword64	pending_at;		/* ... from this tick (0 = none) */
	int	wphase, rphase;		/* LSB/MSB order of rw = 3 */
	unsigned wlsb;
	int	latched, status_latched;
	unsigned latch;
	byte	status;
	dword64	checked;		/* counter 0: edges counted up to here */
} Pct_pit;

static Pct_pit	g_pit[3];
static byte	g_pct_timer;		/* $20: counter 0 has ticked */

static void	update_irq(void);

static dword64
pit_ticks(dword64 dfcyc)
{
	/* 1.0227 MHz cycles (<< 16) to 1.193182 MHz ticks: 14/12 */
	return (dfcyc / 6 * 7) >> 16;
}

static unsigned
pit_n(const Pct_pit *c)
{
	return c->n ? c->n : 65536;
}

/* modes 2/3: a count written while running starts at the next period */
static void
pit_apply_pending(Pct_pit *c, dword64 t)
{
	if(c->pending_at && t >= c->pending_at) {
		c->start = c->pending_at;
		c->n = c->pending_n;
		c->pending_at = 0;
	}
}

/* rising edges of the output in (from, to], for the heartbeat */
static dword64
pit_edges(Pct_pit *c, dword64 from, dword64 to)
{
	dword64	e0, e1, N, total = 0;

	if(!c->running || to <= from) {
		return 0;
	}
	if(c->pending_at && to > c->pending_at && from < c->pending_at) {
		total = pit_edges(c, from, c->pending_at);
		from = c->pending_at;
		pit_apply_pending(c, from);
		/* the edge at the period's end is counted above */
	}
	pit_apply_pending(c, from);
	if(from < c->start) {
		from = c->start;
	}
	e0 = from - c->start;
	e1 = to - c->start;
	N = pit_n(c);
	switch(c->mode) {
	case 2: case 3:
		return total + e1 / N - e0 / N;
	case 0:
		return total + (e0 < N && e1 >= N);
	case 4:
		return total + (e0 < N + 1 && e1 >= N + 1);
	}
	return total;
}

static unsigned
pit_count(Pct_pit *c, dword64 t, int *out)
{
	dword64	e, N, pos, half;

	pit_apply_pending(c, t);
	N = pit_n(c);
	*out = 1;
	if(!c->running) {
		*out = (c->mode != 0);
		return c->n;
	}
	e = t - c->start;
	switch(c->mode) {
	case 0:
		*out = (e >= N);
		return (unsigned)((N - e % 65536) & 0xffff);
	case 4:
		*out = (e != N);
		return (unsigned)((N - e % 65536) & 0xffff);
	case 2:
		pos = e % N;
		*out = (pos != N - 1);
		return (unsigned)((N - pos) & 0xffff);
	case 3:
		pos = e % N;
		half = (N + 1) / 2;
		*out = (pos < half);
		return (unsigned)((N - 2 * (pos % half)) & 0xffff);
	}
	return c->n;
}

static void
pit_load(Pct_pit *c, unsigned n, dword64 t)
{
	dword64	N;

	c->null_count = 0;
	if(c->mode == 1 || c->mode == 5) {
		/* these start on a gate edge, which counters 0 and 1 never get */
		c->n = n;
		c->running = 0;
		return;
	}
	if(c->running && (c->mode == 2 || c->mode == 3)) {
		N = pit_n(c);
		pit_apply_pending(c, t);
		c->pending_n = n;
		c->pending_at = c->start + ((t - c->start) / N + 1) * N;
		return;
	}
	c->n = n;
	c->start = t;
	c->running = 1;
	c->pending_at = 0;
}

static void
pit_write(int reg, unsigned val, dword64 dfcyc)
{
	dword64	t = pit_ticks(dfcyc);
	Pct_pit	*c;
	int	i, out;

	if(reg == 3) {
		i = val >> 6;
		if(i == 3) {		/* read-back: bits 1-3 pick the counters */
			for(i = 0; i < 3; i++) {
				if(!(val & (2 << i))) {
					continue;
				}
				c = &g_pit[i];
				if(!(val & 0x20) && !c->latched) {
					c->latch = pit_count(c, t, &out);
					c->latched = 1;
				}
				if(!(val & 0x10) && !c->status_latched) {
					pit_count(c, t, &out);
					c->status = (out << 7) | (c->null_count << 6) |
						(c->rw << 4) | (c->mode << 1);
					c->status_latched = 1;
				}
			}
			return;
		}
		c = &g_pit[i];
		if(((val >> 4) & 3) == 0) {	/* counter latch */
			if(!c->latched) {
				c->latch = pit_count(c, t, &out);
				c->latched = 1;
			}
			return;
		}
		if(i == 0) {
			g_pit[0].checked = t;
		}
		c->rw = (val >> 4) & 3;
		c->mode = (val >> 1) & 7;
		if(c->mode > 5) {
			c->mode -= 4;
		}
		c->running = 0;
		c->pending_at = 0;
		c->null_count = 1;
		c->wphase = c->rphase = 0;
		c->latched = c->status_latched = 0;
		return;
	}
	c = &g_pit[reg];
	if(reg == 0) {
		/* the edges so far belong to the old count */
		if(pit_edges(c, c->checked, t)) {
			g_pct_timer = 0x20;
			update_irq();
		}
		c->checked = t;
	}
	switch(c->rw) {
	case 1:
		pit_load(c, val, t);
		break;
	case 2:
		pit_load(c, val << 8, t);
		break;
	case 3:
		if(!c->wphase) {
			c->wlsb = val;
			c->wphase = 1;
			if(c->mode == 0) {	/* the LSB stops it */
				c->running = 0;
			}
		} else {
			c->wphase = 0;
			pit_load(c, c->wlsb | (val << 8), t);
		}
		break;
	}
}

static unsigned
pit_read(int reg, dword64 dfcyc)
{
	Pct_pit	*c;
	unsigned v;
	int	out;

	if(reg == 3) {
		return 0xff;
	}
	c = &g_pit[reg];
	if(c->status_latched) {
		c->status_latched = 0;
		return c->status;
	}
	v = c->latched ? c->latch : pit_count(c, pit_ticks(dfcyc), &out);
	switch(c->rw) {
	case 1:
		c->latched = 0;
		return v & 0xff;
	case 2:
		c->latched = 0;
		return v >> 8;
	}
	if(!c->rphase) {
		c->rphase = 1;
		return v & 0xff;
	}
	c->rphase = 0;
	c->latched = 0;
	return v >> 8;
}

/* once per scan line: did counter 0 tick? */
static void
pit_check(dword64 dfcyc)
{
	dword64	t = pit_ticks(dfcyc);

	if(pit_edges(&g_pit[0], g_pit[0].checked, t) && !g_pct_timer) {
		if(pct_log()) {
			printf("pctransporter: timer tick (IRQ %s)\n",
				g_pct_irq_enable ? "on" : "off");
		}
		g_pct_timer = 0x20;
		update_irq();
	}
	g_pit[0].checked = t;
}

static void
pit_reset(void)
{
	memset(g_pit, 0, sizeof(g_pit));
	g_pct_timer = 0;
}

static void
update_irq(void)
{
	if((g_pct_data_pending || g_pct_timer) && g_pct_irq_enable) {
		add_irq(IRQ_PENDING_PCT);
	} else {
		remove_irq(IRQ_PENDING_PCT);
	}
}

/* EMUBUDDY_PCT_DUMP: the card's RAM each time the V30 is let go (<file>.1,
 * <file>.2, ...) and when EmuBuddy ends (<file>.end) */
static void
pct_dump_to(const char *suffix)
{
	const char *path = getenv("EMUBUDDY_PCT_DUMP");
	char	name[1100];
	FILE	*f;

	if(!path || !path[0]) {
		return;
	}
	snprintf(name, sizeof(name), "%s.%s", path, suffix);
	path = name;
	f = fopen(path, "wb");
	if(!f) {
		printf("pctransporter: cannot write %s\n", path);
		return;
	}
	fwrite(g_pct_ram, 1, PCT_RAM_SIZE, f);
	fclose(f);
	printf("pctransporter: card RAM written to %s\n", path);
}

static void	pct_shot_end(void);

static void
pct_dump_end(void)
{
	const char *path = getenv("EMUBUDDY_PCT_DUMP");
	char	name[1100];
	FILE	*f;

	if(!g_pct_slot) {
		return;
	}
	pct_shot_end();
	if(!path) {
		return;
	}
	pct_dump_to("end");
	/* the PC's ports (the mailbox): <file>.ports */
	snprintf(name, sizeof(name), "%s.ports", path);
	f = fopen(name, "wb");
	if(f) {
		fwrite(g_pct_c800_ram, 1, sizeof(g_pct_c800_ram), f);
		fclose(f);
	}
	/* and the CGA's 16 KB: <file>.cga */
	snprintf(name, sizeof(name), "%s.cga", path);
	f = fopen(name, "wb");
	if(f) {
		fwrite(g_pct_cga_vram, 1, sizeof(g_pct_cga_vram), f);
		fclose(f);
	}
	if(g_pct_cpu) {
		printf("pctransporter: V30 at %04x:%04x, %llu clocks run\n",
			v30_get(g_pct_cpu, V30_PS), v30_get(g_pct_cpu, V30_IP),
			(unsigned long long)g_pct_clocks);
	}
}

/* $CF03/$CF04 writes to $B0000-$BFFFF also reach the CGA's memory, which
 * the V30 sees at $B8000 (16 KB, mirrored), as in MAME */
static void
pointer_w(unsigned val)
{
	ram_w(g_pct_offset, val);
	if(g_pct_offset >= 0xb0000 && g_pct_offset <= 0xbffff) {
		g_pct_cga_vram[g_pct_offset & 0x3fff] = val;
		g_pct_apple_cga_dfcyc = g_cur_dfcyc;
	}
}

/* ---- the CGA's registers, ports $3D0-$3DF (MAME's isa8_cga_device) ---- */

/* $3DA: bit 0 while the beam is outside the picture (retrace or border),
 * bit 3 during vertical sync. A CGA line is 912 dots of 14.318 MHz, 456 V30
 * clocks; 262 lines, 200 of them with picture, vsync from line 224. */
static unsigned
cga_status(void)
{
	dword64	t = g_pct_clocks;
	int	line = (int)((t / 456) % 262), pos = (int)(t % 456);
	unsigned v = 0;

	if(line >= 200 || pos >= 320) {
		v |= 0x01;
	}
	if(line >= 224 && line < 227) {
		v |= 0x08;
	}
	return v;
}

static unsigned
cga_r(int off)
{
	switch(off & 0xf) {
	case 1: case 3: case 5: case 7:
		/* the 6845's light pen and cursor registers read back */
		if(g_cga_index >= 12 && g_cga_index <= 17) {
			return g_cga_crtc[g_cga_index];
		}
		return 0;
	case 10:
		return cga_status();
	}
	return 0xff;
}

static void
cga_w(int off, unsigned val)
{
	switch(off & 0xf) {
	case 0: case 2: case 4: case 6:
		g_cga_index = val & 0x1f;
		break;
	case 1: case 3: case 5: case 7:
		g_cga_crtc[g_cga_index] = val;
		break;
	case 8:
		g_cga_mode = val;
		break;
	case 9:
		g_cga_color = val;
		break;
	}
}

/* ---- the PC's I/O ports ---- */

/* the 6502's job for a port: 0 none, else bit 0: it supplies a read */
static unsigned
port_routing(word32 port)
{
	unsigned entry = ram_r(PCT_PORT_ROUTING + (port & ~1U));

	return (port & 1) ? (entry >> 4) : (entry & 0x0f);
}

/* The V30 touched a port the 6502 serves: tell it which, raise the card's
 * IRQ and stop the V30 until $CF32 (MAME's stall_v30). For a read the 6502
 * answers (supply), the instruction is run again afterwards. */
static void
stall_v30(word32 port, int is_read, int is_16bit, int supply)
{
	g_pct_data_pending = 0x80;
	g_pct_regs[0x334] = port & 0xff;
	g_pct_regs[0x335] = (port >> 8) & 0xff;
	g_pct_regs[0x331] &= ~0xc0;
	if(is_read) {
		g_pct_regs[0x331] |= 0x80;	/* the 6502 must supply data */
	}
	if(is_16bit) {
		g_pct_regs[0x331] |= 0x40;
	}
	if(is_read && supply) {
		/* wind IP back to the start of the instruction */
		v30_set(g_pct_cpu, V30_IP, (v30_pcbase(g_pct_cpu) -
				((word32)v30_get(g_pct_cpu, V30_PS) << 4)) & 0xffff);
	}
	g_pct_stalled = 1;
	v30_abort_run(g_pct_cpu);
	update_irq();
	if(pct_log() >= 4) {
		printf("pctransporter: V30 %s port %03x (%s)%s\n",
			is_read ? "IN" : "OUT", port, is_16bit ? "word" : "byte",
			(is_read && supply) ? ", run again" : "");
	}
}

/* MAME's x86_port_r for one port (a byte, or the low byte of a word):
 * the mailbox, and the 6502's part */
static void
x86_port_read(word32 port, int is_16bit)
{
	unsigned routing = g_pct_apple_io ? 0 : port_routing(port);

	if(routing == 0) {
		/* the V30 has the mailbox to itself */
	} else if(!(routing & 1)) {
		/* the mailbox holds the answer; the 6502 runs afterwards */
		stall_v30(port, 1, is_16bit, 0);
	} else if(port != g_pct_in_restart) {
		/* the 6502 works the answer out: run the IN again then */
		g_pct_in_restart = port;
		stall_v30(port, 1, is_16bit, 1);
	} else {
		g_pct_in_restart = 0xffff;	/* served */
	}
}

static void
x86_port_written(word32 port, int is_16bit)
{
	if(!g_pct_apple_io && port_routing(port) != 0) {
		stall_v30(port, 0, is_16bit, 0);
	}
}

/* The PC's ports as the Apple side reads and writes them ($C800-$CBFF) */
static unsigned
port_r(int port)
{
	port &= 0x3ff;
	if(port >= 0x3d0 && port <= 0x3df) {
		return cga_r(port);
	}
	return g_pct_c800_ram[port];
}

static void
port_w(int port, unsigned val)
{
	port &= 0x3ff;
	if(port >= 0x3d0 && port <= 0x3df) {
		cga_w(port, val);
		return;
	}
	g_pct_c800_ram[port] = val;
}

/* ---- the V30's bus ---- */

static uint8_t
v30_mem_r(void *ctx, uint32_t a)
{
	(void)ctx;
	if(a >= 0xb8000 && a <= 0xbffff) {
		return g_pct_cga_vram[a & 0x3fff];
	}
	if(a >= 0xf0000) {			/* the BIOS, from $A0000 */
		return g_pct_ram[0xa0000 + (a & 0xffff)];
	}
	return 0xff;
}

static void
v30_mem_w(void *ctx, uint32_t a, uint8_t v)
{
	(void)ctx;
	if(a >= 0xb8000 && a <= 0xbffff) {
		g_pct_cga_vram[a & 0x3fff] = v;
	}
}

static uint8_t
v30_in8(void *ctx, uint16_t port)
{
	(void)ctx;
	if(port >= 0x400) {
		return 0xff;
	}
	if(port >= 0x3d0 && port <= 0x3df) {
		return cga_r(port);
	}
	x86_port_read(port, 0);
	return g_pct_c800_ram[port];
}

static uint16_t
v30_in16(void *ctx, uint16_t port)
{
	(void)ctx;
	if(port >= 0x400) {
		return 0xffff;
	}
	if(port >= 0x3d0 && port <= 0x3df) {
		return cga_r(port) | (cga_r(port + 1) << 8);
	}
	x86_port_read(port, 1);
	return g_pct_c800_ram[port] | (g_pct_c800_ram[port + 1] << 8);
}

static void
v30_out8(void *ctx, uint16_t port, uint8_t v)
{
	(void)ctx;
	if(port >= 0x400) {
		return;
	}
	if(port >= 0x3d0 && port <= 0x3df) {
		cga_w(port, v);
		return;
	}
	g_pct_c800_ram[port] = v;
	x86_port_written(port, 0);
}

static void
v30_out16(void *ctx, uint16_t port, uint16_t v)
{
	(void)ctx;
	if(port >= 0x400) {
		return;
	}
	if(port >= 0x3d0 && port <= 0x3df) {
		cga_w(port, v & 0xff);
		cga_w(port + 1, v >> 8);
		return;
	}
	g_pct_c800_ram[port] = v & 0xff;
	g_pct_c800_ram[port + 1] = v >> 8;
	x86_port_written(port, 1);
}

/* the 6502 leaves the interrupt vector at the top of the card's RAM */
static int
v30_irq_ack(void *ctx)
{
	(void)ctx;
	return ram_r(0xbfffe);
}

static int
v30_running(void)
{
	return g_pct_cpu && g_pct_enabled && !g_pct_halt_line &&
				!g_pct_reset_line && !g_pct_stalled;
}

/* Runs the V30 up to dfcyc: 7 V30 clocks to each 1 MHz cycle */
static void
pct_catch_up(dword64 dfcyc)
{
	dword64	clocks;
	int	used;

	if(dfcyc <= g_pct_last_dfcyc) {
		return;
	}
	g_pct_frac += (dfcyc - g_pct_last_dfcyc) * 7;
	g_pct_last_dfcyc = dfcyc;
	clocks = g_pct_frac >> 16;
	g_pct_frac &= 0xffff;
	if(!v30_running()) {
		g_pct_budget = 0;
		g_pct_clocks += clocks;
		return;
	}
	g_pct_budget += (long)clocks;
	while(g_pct_budget > 0 && v30_running()) {
		used = v30_run(g_pct_cpu, (int)g_pct_budget);
		g_pct_budget -= used;
		g_pct_clocks += used;
	}
	if(!v30_running()) {
		g_pct_budget = 0;
	}
}

/* ---- the CGA's picture ---- */

static const word32 g_cga_palette[16] = {
	0xff000000, 0xff0000aa, 0xff00aa00, 0xff00aaaa,
	0xffaa0000, 0xffaa00aa, 0xffaa5500, 0xffaaaaaa,
	0xff555555, 0xff5555ff, 0xff55ff55, 0xff55ffff,
	0xffff5555, 0xffff55ff, 0xffffff55, 0xffffffff
};

void
pctransporter_set_rom_dir(const char *iigs_rom)
{
	snprintf(g_pct_rom_dir, sizeof(g_pct_rom_dir), "%s",
						iigs_rom ? iigs_rom : "");
	g_cga_font_state = 0;
}

static int
cga_font_read(const char *path)
{
	static byte rom[0x2000];

	if(rom_file_read(path, "5788005.u33", rom, sizeof(rom)) != 0) {
		return 0;
	}
	memcpy(g_cga_font, rom + 0x1800, sizeof(g_cga_font));
	printf("pctransporter: CGA character ROM %s\n", path);
	return 1;
}

/* The IIgs's characters for 0-127 (7 dots wide), and simple shapes for the
 * PC's box and block characters */
static void
cga_font_fallback(void)
{
	int	c, r;
	byte	*g;

	for(c = 0; c < 256; c++) {
		g = &g_cga_font[c * 8];
		for(r = 0; r < 8; r++) {
			g[r] = (c >= 0x20 && c < 0x7f) ?
				(byte)((g_font_array[0x80 | c][r] & 0x7f) << 1) : 0;
		}
		if(c >= 0xb0 && c <= 0xb2) {			/* shades */
			for(r = 0; r < 8; r++) {
				g[r] = c == 0xb0 ? ((r & 1) ? 0x22 : 0x88) :
					c == 0xb1 ? ((r & 1) ? 0x55 : 0xaa) :
					((r & 1) ? 0xdd : 0x77);
			}
		} else if(c == 0xdb) {				/* block */
			memset(g, 0xff, 8);
		} else if(c == 0xdc) {
			memset(g + 4, 0xff, 4);
		} else if(c == 0xdf) {
			memset(g, 0xff, 4);
		} else if(c >= 0xb3 && c <= 0xda) {		/* lines */
			const char *h = "\xc4\xcd\xc1\xc2\xc3\xc5\xca\xcb\xcc\xce\xbf\xc0\xd9\xda"
				"\xb4\xb9\xbb\xbc\xc8\xc9";
			int	horiz = strchr(h, c) != NULL, vert = !(c == 0xc4 ||
							c == 0xcd);

			for(r = 0; r < 8; r++) {
				g[r] = (vert ? 0x18 : 0) | ((horiz && r == 3) ? 0xff : 0);
			}
		}
	}
}

static void
cga_font_load(void)
{
	char	path[1100];
	const char *slash;
	int	dirlen;

	if(g_cga_font_state) {
		return;
	}
	g_cga_font_state = 1;
	if(g_pct_cga_rom && g_pct_cga_rom[0] && cga_font_read(g_pct_cga_rom)) {
		return;
	}
	if(g_pct_rom_dir[0]) {
		slash = strrchr(g_pct_rom_dir, '/');
		dirlen = slash ? (int)(slash - g_pct_rom_dir + 1) : 0;
		snprintf(path, sizeof(path), "%.*scga.zip", dirlen, g_pct_rom_dir);
		if(cga_font_read(path)) {
			return;
		}
		snprintf(path, sizeof(path), "%.*s5788005.u33", dirlen,
								g_pct_rom_dir);
		if(cga_font_read(path)) {
			return;
		}
	}
	printf("pctransporter: no CGA character ROM (cga.zip or 5788005.u33):"
					" the IIgs's characters stand in\n");
	cga_font_fallback();
	g_cga_font_state = 2;
}

/* 1 when the CGA ROM's font is used (for the Slots window) */
int
pctransporter_cga_rom_found(void)
{
	cga_font_load();
	return g_cga_font_state == 1;
}

/* The 320x200 mode's colours 1-3, as MAME's set_palette_luts */
static void
cga_lut_2bpp(int lut[4])
{
	int	hi = (g_cga_color & 0x10) >> 1;

	lut[0] = (g_cga_mode & 0x10) ? 0 : (g_cga_color & 0x0f);
	if(g_cga_mode & 0x04) {
		lut[1] = hi | 3; lut[2] = hi | 4; lut[3] = hi | 7;
	} else if(g_cga_color & 0x20) {
		lut[1] = hi | 3; lut[2] = hi | 5; lut[3] = hi | 7;
	} else {
		lut[1] = hi | 2; lut[2] = hi | 4; lut[3] = hi | 6;
	}
}

static void
cga_draw_text(void)
{
	int	cols, rows, ch, row, col, y, x, cw, c, at, fg, bg, k;
	int	cur_on, cs, ce, blink_on, blink_phase;
	word32	start, cur, a, bits;
	word32	*out;
	const byte *g;

	cols = (g_cga_mode & 1) ? 80 : 40;
	if(g_cga_crtc[1] >= 1 && g_cga_crtc[1] <= cols) {
		cols = g_cga_crtc[1];
	}
	ch = (g_cga_crtc[9] & 0x1f) + 1;
	if(ch > 8) {
		ch = 8;
	}
	rows = g_cga_crtc[6] & 0x7f;
	if(rows < 1 || rows * ch > 200) {
		rows = 200 / ch;
	}
	cw = (g_cga_mode & 1) ? 8 : 16;
	start = ((word32)(g_cga_crtc[12] & 0x3f) << 8) | g_cga_crtc[13];
	cur = ((word32)(g_cga_crtc[14] & 0x3f) << 8) | g_cga_crtc[15];
	cs = g_cga_crtc[10] & 0x1f;
	ce = g_cga_crtc[11] & 0x1f;
	/* 6845 cursor mode, R10 bits 6-5: 01 = off, 10/11 = blinking */
	k = (g_cga_crtc[10] >> 5) & 3;
	cur_on = (k == 0) || (k >= 2 && ((g_vbl_count >> (k == 2 ? 3 : 4)) & 1));
	blink_on = (g_cga_mode & 0x20) != 0;
	blink_phase = (g_vbl_count >> 4) & 1;
	for(row = 0; row < rows; row++) {
		for(col = 0; col < cols; col++) {
			a = ((start + row * cols + col) * 2) & 0x3fff;
			c = g_pct_cga_vram[a];
			at = g_pct_cga_vram[(a + 1) & 0x3fff];
			fg = at & 0x0f;
			bg = blink_on ? ((at >> 4) & 7) : ((at >> 4) & 15);
			g = &g_cga_font[c * 8];
			for(y = 0; y < ch; y++) {
				bits = g[y];
				if(blink_on && (at & 0x80) && blink_phase) {
					bits = 0;
				}
				if(cur_on && ((start + row * cols + col) & 0x3fff) ==
						cur && y >= cs && y <= ce) {
					bits = 0xff;
				}
				out = g_cga_pix + (row * ch + y) * 640 + col * cw;
				for(x = 0; x < cw && col * cw + x < 640; x++) {
					k = (bits >> (7 - x * 8 / cw)) & 1;
					out[x] = g_cga_palette[k ? fg : bg];
				}
			}
		}
	}
}

static void
cga_draw_graphics(void)
{
	int	y, x, lut[4], fg;
	word32	start, base, b;
	word32	*out;

	start = ((((word32)(g_cga_crtc[12] & 0x3f) << 8) | g_cga_crtc[13]) * 2);
	cga_lut_2bpp(lut);
	fg = g_cga_color & 0x0f;
	for(y = 0; y < 200; y++) {
		base = start + (y >> 1) * 80 + (y & 1) * 0x2000;
		out = g_cga_pix + y * 640;
		for(x = 0; x < 80; x++) {
			b = g_pct_cga_vram[(base + x) & 0x3fff];
			if(g_cga_mode & 0x10) {		/* 640x200, 2 colours */
				int k;
				for(k = 0; k < 8; k++) {
					out[x * 8 + k] = g_cga_palette[((b >> (7 - k))
							& 1) ? fg : 0];
				}
			} else {			/* 320x200, 4 colours */
				int k;
				for(k = 0; k < 4; k++) {
					word32 v = g_cga_palette[lut[(b >> (6 -
								2 * k)) & 3]];
					out[x * 8 + k * 2] = v;
					out[x * 8 + k * 2 + 1] = v;
				}
			}
		}
	}
}

/* The PC's picture for the window: 1 and a 640x200 ARGB picture while the
 * PC's screen is in use and chosen, 0 for the IIgs's own picture. In use:
 * the V30 runs, or the Apple side has drawn on it (with the video on) since
 * the V30 was last halted. */
int
pctransporter_picture(word32 **pix, int *w, int *h, word32 *border,
								int *changed)
{
	int	in_use;

	if(!g_pct_slot || !g_pct_show_pc) {
		return 0;
	}
	in_use = (g_pct_enabled && !g_pct_halt_line) ||
		((g_cga_mode & 0x08) && g_pct_apple_cga_dfcyc > g_pct_halt_dfcyc);
	if(!in_use) {
		return 0;
	}
	cga_font_load();
	memset(g_cga_pix, 0, sizeof(g_cga_pix));
	*border = 0xff000000;
	if(g_cga_mode & 0x08) {			/* video on */
		if(g_cga_mode & 0x02) {
			cga_draw_graphics();
			if(!(g_cga_mode & 0x10)) {
				*border = g_cga_palette[g_cga_color & 0x0f];
			}
		} else {
			cga_draw_text();
			*border = g_cga_palette[g_cga_color & 0x0f];
		}
	}
	*pix = g_cga_pix;
	*w = 640;
	*h = 200;
	*changed = 1;
	return 1;
}

/* For the View menu: -1 no card (or no PC running), else whether the PC's
 * screen is chosen */
/* EMUBUDDY_PCT_SHOT=<file.ppm>: the PC's 640x200 picture when EmuBuddy
 * ends (headless tests) */
static void
pct_shot_end(void)
{
	const char *path = getenv("EMUBUDDY_PCT_SHOT");
	word32	*pix, border, v;
	int	w, h, changed, i, show = g_pct_show_pc;
	FILE	*f;

	if(!path || !path[0] || !g_pct_slot) {
		return;
	}
	g_pct_show_pc = 1;
	if(!pctransporter_picture(&pix, &w, &h, &border, &changed)) {
		g_pct_show_pc = show;
		printf("pctransporter: no PC screen to save\n");
		return;
	}
	g_pct_show_pc = show;
	f = fopen(path, "wb");
	if(!f) {
		return;
	}
	fprintf(f, "P6\n%d %d\n255\n", w, h);
	for(i = 0; i < w * h; i++) {
		v = pix[i];
		fputc((v >> 16) & 0xff, f);
		fputc((v >> 8) & 0xff, f);
		fputc(v & 0xff, f);
	}
	fclose(f);
	printf("pctransporter: PC screen written to %s\n", path);
}

int
pctransporter_screen_state(void)
{
	if(!g_pct_slot) {
		return -1;
	}
	return g_pct_show_pc;
}

void
pctransporter_toggle_screen(void)
{
	g_pct_show_pc = !g_pct_show_pc;
}

/* EMUBUDDY_PCT_INSERT="<frame>:<drive 1|2>:<image>[;...]": puts a disk
 * into a TransDrive at that frame (VBL), for tests */
static void
pct_test_insert(void)
{
	static const char *s;
	static word32 last_vbl;
	int	frame, drive, n;
	char	path[1024];
	const char *p;

	if(!s) {
		s = getenv("EMUBUDDY_PCT_INSERT");
		if(!s) {
			s = "";
		}
	}
	if(!*s || g_vbl_count == last_vbl) {
		return;
	}
	last_vbl = g_vbl_count;
	for(p = s; sscanf(p, "%d:%d:%1023[^;]%n", &frame, &drive, path, &n) == 3;
								p += n) {
		if((word32)frame == g_vbl_count) {
			transdrive_insert(drive - 1, path);
		}
		if(p[n] != ';') {
			break;
		}
		n++;
	}
}

void
pctransporter_event(dword64 dfcyc)
{
	g_pct_event = 0;
	if(!g_pct_slot) {
		return;
	}
	pct_test_insert();
	pct_catch_up(dfcyc);
	pit_check(dfcyc);
	add_event_pct(dfcyc + PCT_LINE_DFCYC);
	g_pct_event = 1;
}

static unsigned pct_exp_read2(int off, unsigned long long dfcyc);

/* EMUBUDDY_PCT_LOG=3: reads of $CF00-$CFFF too, a repeated read once */
static unsigned
pct_exp_read(int off, unsigned long long dfcyc)
{
	static int last_off = -1, last_val = -1, repeats;
	unsigned rv;

	rv = pct_exp_read2(off, dfcyc);
	if(pct_log() >= 3 && off >= 0x700) {
		if(off == last_off && (int)rv == last_val) {
			repeats++;
		} else {
			if(repeats) {
				printf("pctransporter:   (%d more)\n", repeats);
			}
			printf("pctransporter: $%04X -> %02x\n", 0xc800 + off, rv);
			last_off = off;
			last_val = rv;
			repeats = 0;
		}
	}
	return rv;
}

static unsigned
pct_exp_read2(int off, unsigned long long dfcyc)
{
	unsigned rv;

	if(off < 0x400) {
		g_pct_apple_io = 1;
		rv = port_r(off);
		g_pct_apple_io = 0;
		return rv;
	}
	if(off < 0x600) {		/* $CC00-$CDFF (2 pages) */
		return ram_r(g_pct_cc00_offset + off - 0x400);
	}
	if(off < 0x700) {		/* $CE00-$CEFF (1 page) */
		return ram_r(g_pct_ce00_offset + off - 0x600);
	}
	switch(off) {
	case 0x700:
		return g_pct_offset & 0xff;
	case 0x701:
		return (g_pct_offset >> 8) & 0xff;
	case 0x702:
		return (g_pct_offset >> 16) & 0xff;
	case 0x703:			/* read, then step */
		rv = ram_r(g_pct_offset);
		g_pct_offset++;
		return rv;
	case 0x704:			/* read, no step */
		return ram_r(g_pct_offset);
	case 0x705:			/* $CC00 window bits 23-16 */
		return g_pct_cc00_offset >> 16;
	case 0x706:			/* bits 15-8 */
		return (g_pct_cc00_offset >> 8) & 0xff;
	case 0x70e:			/* $CE00 window bits 23-16 */
		return g_pct_ce00_offset >> 16;
	case 0x70f:			/* bits 15-8 */
		return (g_pct_ce00_offset >> 8) & 0xff;
	case 0x736:
		/* modifier keys, idle: control and shift up (active low),
		 * no Apple keys, caps lock up */
		return 0x83;
	case 0x730:			/* bit 7: an access waits or the timer ticked */
		return (g_pct_regs[off & 0x3ff] & 0x7f) | g_pct_data_pending |
						(g_pct_timer ? 0x80 : 0);
	case 0x731:			/* V30 RESET/HALT in bits 4 and 5 */
		return g_pct_cpu_status | (g_pct_regs[0x331] & 0xcf);
	case 0x732:			/* the I/O handshake; bit 5 the timer */
		return (g_pct_regs[off & 0x3ff] & 0x5f) | g_pct_data_pending |
								g_pct_timer;
	case 0x728: case 0x729: case 0x72a: case 0x72b:
		return pit_read(off & 3, dfcyc);
	case 0x720: case 0x721: case 0x722: case 0x723:
	case 0x724: case 0x725: case 0x726: case 0x727:
		/* the TransDrive floppy controller */
		return transdrive_read(off & 7, dfcyc);
	}
	return g_pct_regs[off & 0x3ff];
}

static void
pct_exp_write(int off, unsigned val, unsigned long long dfcyc)
{
	if(off < 0x400) {
		g_pct_apple_io = 1;
		port_w(off, val);
		g_pct_apple_io = 0;
		return;
	}
	if(off < 0x600) {
		ram_w(g_pct_cc00_offset + off - 0x400, val);
		return;
	}
	if(off < 0x700) {
		ram_w(g_pct_ce00_offset + off - 0x600, val);
		return;
	}
	if(pct_log() >= 2 || (pct_log() && off >= 0x730 && off <= 0x732)) {
		printf("pctransporter: $%04X <- %02x\n", 0xc800 + off, val);
	}
	switch(off) {
	case 0x700:
		g_pct_offset = (g_pct_offset & ~0xffU) | val;
		break;
	case 0x701:
		g_pct_offset = (g_pct_offset & ~0xff00U) | (val << 8);
		break;
	case 0x702:
		g_pct_offset = (g_pct_offset & ~0xff0000U) | (val << 16);
		break;
	case 0x703:			/* write, then step */
		pointer_w(val);
		g_pct_offset++;
		break;
	case 0x704:			/* write, no step */
		pointer_w(val);
		break;
	case 0x705:
		g_pct_cc00_offset = (g_pct_cc00_offset & 0xffff) | (val << 16);
		break;
	case 0x706:
		g_pct_cc00_offset = (g_pct_cc00_offset & 0xff00ff) | (val << 8);
		break;
	case 0x70e:
		g_pct_ce00_offset = (g_pct_ce00_offset & 0xffff) | (val << 16);
		break;
	case 0x70f:
		g_pct_ce00_offset = (g_pct_ce00_offset & 0xff00ff) | (val << 8);
		break;
	case 0x720: case 0x721: case 0x722: case 0x723:
	case 0x724: case 0x725: case 0x726: case 0x727:
		transdrive_write(off & 7, val, dfcyc);
		break;
	case 0x728: case 0x729: case 0x72a: case 0x72b:
		pit_write(off & 3, val, dfcyc);
		break;
	case 0x72c: case 0x72d: case 0x72e: case 0x72f:
		/* the CGA's 6845 select/data, mode and color: the PC's ports
		 * $3D6, $3D7, $3D8, $3D9 (the picture is phase 4) */
		cga_w(0x3d6 + (off - 0x72c), val);
		break;
	case 0x730:			/* control: a 1 clears the bit */
		if(val & 0x10) {	/* RESET released */
			g_pct_reset_line = 0;
			g_pct_reset_during_halt = 1;
			g_pct_cpu_status &= ~0x10;
		}
		if(val & 0x20) {	/* HALT released: the V30 runs */
			if(g_pct_reset_during_halt) {
				v30_reset(g_pct_cpu);
				g_pct_budget = 0;
				g_pct_reset_during_halt = 0;
			}
			g_pct_halt_line = 0;
			g_pct_enabled = 1;
			g_pct_cpu_status &= ~0x20;
			if(pct_log()) {
				printf("pctransporter: V30 out of HALT at "
					"%04x:%04x\n", v30_get(g_pct_cpu, V30_PS),
					v30_get(g_pct_cpu, V30_IP));
			}
			{
				char	n[16];
				snprintf(n, sizeof(n), "%d", ++g_pct_dumped);
				pct_dump_to(n);
			}
		}
		if(val & 0x40) {	/* INT to the V30 released */
			g_pct_control &= ~0x40;
			v30_set_irq(g_pct_cpu, 0);
		}
		if(val & 0x80) {	/* the card's IRQ off */
			g_pct_irq_enable = 0;
			g_pct_control &= ~0x80;
			update_irq();
		}
		break;
	case 0x731:			/* control: a 1 sets the bit */
		if(val & 0x10) {	/* RESET: the V30 resets and waits */
			g_pct_reset_line = 1;
			v30_reset(g_pct_cpu);
			g_pct_budget = 0;
		}
		if(val & 0x20) {	/* HALT */
			g_pct_halt_line = 1;
			g_pct_halt_dfcyc = g_cur_dfcyc;
		}
		if(val & 0x40) {	/* INT to the V30; vector at $BFFFE */
			g_pct_control |= 0x40;
			v30_set_irq(g_pct_cpu, 1);
		}
		if(val & 0x80) {	/* the card's IRQ on */
			g_pct_control |= 0x80;
			g_pct_irq_enable = 1;
			update_irq();
		}
		g_pct_cpu_status |= (val & 0x30);
		g_pct_regs[0x331] = (g_pct_regs[0x331] & ~0x0f) | (val & 0x0f);
		break;
	case 0x732:			/* the 6502 has done the transfer */
		g_pct_xfer_complete = val & 0x80;
		if(val & 0x20) {	/* the timer's tick is taken */
			g_pct_timer = 0;
			update_irq();
		}
		if(val & 0x80) {
			/* the 6502 has done the transfer: the V30 goes on */
			g_pct_data_pending = 0;
			g_pct_stalled = 0;
			update_irq();
		}
		break;
	default:
		g_pct_regs[off & 0x3ff] = val;
		break;
	}
}

/* $Cs00-$CsFF: no ROM. Reading the page hands the card $C800 (moremem.c). */
static unsigned
pct_rom_read(int off, unsigned long long dfcyc)
{
	(void)off;
	(void)dfcyc;
	return 0xff;
}

/* $C0n0-$C0nF: not used by the card */
static unsigned
pct_io_read(int reg, unsigned long long dfcyc)
{
	(void)reg;
	(void)dfcyc;
	return 0xff;
}

static void
pct_io_write(int reg, unsigned val, unsigned long long dfcyc)
{
	(void)reg;
	(void)val;
	(void)dfcyc;
}

/* The IIgs's reset: as MAME's device_reset. The V30 goes into HALT (phase
 * 3); like MAME, the status bits read at $CF31 are left as they are. */
static void
pct_reset(void)
{
	g_pct_halt_line = 1;
	g_pct_halt_dfcyc = g_cur_dfcyc;
	g_pct_stalled = 0;
	g_pct_in_restart = 0xffff;
	g_pct_reset_during_halt = 0;
	g_pct_data_pending = 0;
	g_pct_xfer_complete = 0;
	g_pct_control = 0;
	g_pct_irq_enable = 0;
	g_pct_timer = 0;
	remove_irq(IRQ_PENDING_PCT);
	transdrive_reset(g_cur_dfcyc);
}

static Slot_card g_pct_card = {
	"PC Transporter",
	pct_io_read, pct_io_write, pct_rom_read, pct_exp_read, pct_exp_write,
	pct_reset
};

/* Puts the card into slot (1-7) or takes it out (0). The card's RAM is
 * cleared when it goes in, as at power on. */
void
pctransporter_attach(int slot)
{
	if(g_pct_slot == slot) {
		return;
	}
	if(g_pct_slot && slot_card_get(g_pct_slot) == &g_pct_card) {
		slot_card_set(g_pct_slot, 0);
	}
	remove_irq(IRQ_PENDING_PCT);
	if(g_pct_event) {
		remove_event_pct();
		g_pct_event = 0;
	}
	g_pct_slot = 0;
	if(slot < 1 || slot > 7) {
		return;
	}
	if(!g_pct_cpu) {
		v30_bus	bus;

		memset(&bus, 0, sizeof(bus));
		bus.fast_mem = g_pct_ram;
		bus.fast_size = 0xb0000;
		bus.read8 = v30_mem_r;
		bus.write8 = v30_mem_w;
		bus.in8 = v30_in8;
		bus.out8 = v30_out8;
		bus.in16 = v30_in16;
		bus.out16 = v30_out16;
		bus.irq_ack = v30_irq_ack;
		g_pct_cpu = v30_new(&bus, V30_TYPE_V30);
	}
	v30_reset(g_pct_cpu);
	g_pct_enabled = 0;
	g_pct_reset_line = 0;
	g_pct_budget = 0;
	g_pct_frac = 0;
	g_pct_clocks = 0;
	g_cga_index = 0;
	memset(g_cga_crtc, 0, sizeof(g_cga_crtc));
	g_cga_mode = g_cga_color = 0;
	g_pct_apple_cga_dfcyc = g_pct_halt_dfcyc = 0;
	memset(g_pct_ram, 0, sizeof(g_pct_ram));
	memset(g_pct_c800_ram, 0, sizeof(g_pct_c800_ram));
	memset(g_pct_regs, 0, sizeof(g_pct_regs));
	memset(g_pct_cga_vram, 0, sizeof(g_pct_cga_vram));
	g_pct_offset = g_pct_cc00_offset = g_pct_ce00_offset = 0;
	g_pct_cpu_status = 0;
	g_pct_dumped = 0;
	pit_reset();
	g_pct_slot = slot;
	slot_card_set(slot, &g_pct_card);	/* calls pct_reset() */
	transdrive_insert(0, g_pct_flop1);
	transdrive_insert(1, g_pct_flop2);
	g_pct_last_dfcyc = g_cur_dfcyc;
	add_event_pct(g_cur_dfcyc + PCT_LINE_DFCYC);
	g_pct_event = 1;
	if(getenv("EMUBUDDY_PCT_DUMP") || getenv("EMUBUDDY_PCT_SHOT")) {
		static int registered;
		if(!registered) {
			registered = 1;
			atexit(pct_dump_end);
		}
	}
	printf("pctransporter: in slot %d\n", slot);
}

int
pctransporter_slot(void)
{
	return g_pct_slot;
}
