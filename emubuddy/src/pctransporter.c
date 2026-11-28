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
 * Phase 2 of docs/PCTRANSPORTER_PLAN.md: the card without its processor.
 * The V30 core (v30/) is not run yet: the control bits are kept and read
 * back, and the card's IRQ only follows a pending PC transfer.
 *
 * EMUBUDDY_PCT_LOG=1 prints the control register writes, =2 also the other
 * $CFxx registers, =3 also their reads. EMUBUDDY_PCT_DUMP=<file> writes the
 * card's 768 KB of RAM to <file>.1, .2, ... each time the Apple side lets the
 * V30 out of HALT, and to <file>.end when EmuBuddy ends. */

#include "defc.h"
#include "slotcard.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define PCT_RAM_SIZE		(768 * 1024)
/* the per-port routing nibbles at the top of the card's RAM (phase 3) */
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

static void
update_irq(void)
{
	if(g_pct_data_pending && g_pct_irq_enable) {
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

static void
pct_dump_end(void)
{
	if(g_pct_slot) {
		pct_dump_to("end");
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
	}
}

/* The PC's ports as the Apple side reads and writes them: the mailbox.
 * (Phase 3: the CGA's ports $3D0-$3DF and the routing to the 6502.) */
static unsigned
port_r(int port)
{
	return g_pct_c800_ram[port & 0x3ff];
}

static void
port_w(int port, unsigned val)
{
	g_pct_c800_ram[port & 0x3ff] = val;
}

static unsigned pct_exp_read2(int off);

/* EMUBUDDY_PCT_LOG=3: reads of $CF00-$CFFF too, a repeated read once */
static unsigned
pct_exp_read(int off, unsigned long long dfcyc)
{
	static int last_off = -1, last_val = -1, repeats;
	unsigned rv;

	(void)dfcyc;
	rv = pct_exp_read2(off);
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
pct_exp_read2(int off)
{
	unsigned rv;

	if(off < 0x400) {
		return port_r(off);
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
	case 0x730:
		return (g_pct_regs[off & 0x3ff] & 0x7f) | g_pct_data_pending;
	case 0x731:			/* V30 RESET/HALT in bits 4 and 5 */
		return g_pct_cpu_status | (g_pct_regs[0x331] & 0xcf);
	case 0x732:			/* the I/O handshake */
		return (g_pct_regs[off & 0x3ff] & 0x7f) | g_pct_data_pending;
	}
	/* $CF20-$CF27, the TransDrive controller: storage until phase 5 */
	return g_pct_regs[off & 0x3ff];
}

static void
pct_exp_write(int off, unsigned val, unsigned long long dfcyc)
{
	(void)dfcyc;
	if(off < 0x400) {
		port_w(off, val);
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
	case 0x72c: case 0x72d: case 0x72e: case 0x72f:
		/* the CGA's 6845 select/data, mode and color: the PC's ports
		 * $3D6, $3D7, $3D8, $3D9 (the picture is phase 4) */
		port_w(0x3d6 + (off - 0x72c), val);
		break;
	case 0x730:			/* control: a 1 clears the bit */
		if(val & 0x10) {	/* RESET released */
			g_pct_reset_during_halt = 1;
			g_pct_cpu_status &= ~0x10;
		}
		if(val & 0x20) {	/* HALT released: the V30 would run */
			if(g_pct_reset_during_halt) {
				g_pct_reset_during_halt = 0;
			}
			g_pct_cpu_status &= ~0x20;
			if(pct_log()) {
				printf("pctransporter: V30 out of HALT (not run "
								"yet)\n");
			}
			{
				char	n[16];
				snprintf(n, sizeof(n), "%d", ++g_pct_dumped);
				pct_dump_to(n);
			}
		}
		if(val & 0x40) {	/* INT to the V30 released */
			g_pct_control &= ~0x40;
		}
		if(val & 0x80) {	/* the card's IRQ off */
			g_pct_irq_enable = 0;
			g_pct_control &= ~0x80;
			update_irq();
		}
		break;
	case 0x731:			/* control: a 1 sets the bit */
		if(val & 0x40) {	/* INT to the V30; vector at $BFFFE */
			g_pct_control |= 0x40;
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
		if(val & 0x80) {
			g_pct_data_pending = 0;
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
	g_pct_reset_during_halt = 0;
	g_pct_data_pending = 0;
	g_pct_xfer_complete = 0;
	g_pct_control = 0;
	g_pct_irq_enable = 0;
	remove_irq(IRQ_PENDING_PCT);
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
	g_pct_slot = 0;
	if(slot < 1 || slot > 7) {
		return;
	}
	memset(g_pct_ram, 0, sizeof(g_pct_ram));
	memset(g_pct_c800_ram, 0, sizeof(g_pct_c800_ram));
	memset(g_pct_regs, 0, sizeof(g_pct_regs));
	memset(g_pct_cga_vram, 0, sizeof(g_pct_cga_vram));
	g_pct_offset = g_pct_cc00_offset = g_pct_ce00_offset = 0;
	g_pct_cpu_status = 0;
	g_pct_dumped = 0;
	g_pct_slot = slot;
	slot_card_set(slot, &g_pct_card);	/* calls pct_reset() */
	if(getenv("EMUBUDDY_PCT_DUMP")) {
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
