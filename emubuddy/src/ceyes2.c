/* EmuBuddy: the Digital Vision ComputerEyes/2 video digitizer, a slot card
 * that turns a video picture into a grey Apple II picture.
 *
 * Ported from MAME's card (src/devices/bus/a2bus/computereyes2.cpp, by
 * R. Belmont, BSD-3-Clause).
 *
 * The picture comes from the host: the computer's camera or a picture file,
 * through g_ceyes2_grab (set by sdl_driver.c). It is taken the moment the
 * software switches the interface on.
 *
 * The card has three registers in its slot's I/O space:
 *   $C0n0 CER0  read:  bit 0 capture bit (1 = darker than the current
 *                      level), bit 4 sync (0 during sync), bit 5 test bit
 *               write: bits 0-3 brightness, bit 6 monitor relay, bit 7 test
 *   $C0n1 CER1  write: bits 0-3 contrast, bit 7 interface off
 *   $C0n2 CER2  write: any value starts a pixel (the level goes back to $E0)
 * How Digital Vision's own capture code (ML1 on the ComputerEyes/2 demo disk)
 * uses it, at 1 MHz:
 *   - it waits for vertical sync, then reads one pixel per scan line, one
 *     column per video frame;
 *   - multi-level: 7 quick reads of CER0 per pixel, then a CER2 write; the
 *     card lowers its level by $20 on each read ($E0 ... $20), so the sum of
 *     the capture bits is the grey level 0-7; 140 columns;
 *   - single-level: a CER2 write, then one read per pixel; 280 columns;
 *   - both start 193 pixels per column.
 * A real card samples where the video beam is. EmuBuddy takes the pixel's
 * column and row from the count of CER2 writes instead, so the picture stays
 * right however the software's timing drifts (an interrupt, a fast IIgs).
 * MAME counts only pixels read 7 times, so its single-level scan never
 * leaves column 0. */

#include "defc.h"
#include <string.h>

#define CE_W	280
#define CE_H	193

int	g_ceyes2_slot = 0;		/* 0 = no card, else its slot */
char	*g_ceyes2_picture = "";		/* a picture file instead of the camera */

/* The host fills a CE_W x CE_H grey picture (0 = black, 255 = white).
 * Returns 0 if it has no picture. */
int	(*g_ceyes2_grab)(unsigned char *grey, int w, int h) = 0;

/* The interface is on: the IIgs runs at 1 MHz (sim65816.c), since the
 * capture software counts on the 1 MHz Apple II's timing. */
int	g_ceyes2_scanning = 0;

/* Set on every access to the card: the host keeps the camera on only while
 * the IIgs software uses the card (sdl_ceyes2.c clears it). */
int	g_ceyes2_used = 0;

static int	g_ce_col, g_ce_cer0, g_ce_cer1 = 0x80, g_ce_cer2;
static int	g_ce_reads;		/* reads since the pixel started */
static int	g_ce_pixels;		/* pixel starts (CER2) in this scan */
static int	g_ce_multi;		/* 7 reads per pixel (else 1) */
static int	g_ce_active;
static unsigned char g_ce_pic[CE_W * CE_H];
static int	g_ce_log = -1;

static int
ce_log(void)
{
	if(g_ce_log < 0) {
		g_ce_log = getenv("EMUBUDDY_CEYESLOG") != 0;
	}
	return g_ce_log;
}

/* CER0 bit 6: the monitor relay puts the camera's picture on the monitor,
 * for aiming. Only while the interface is off, so a scan never hides the
 * screen; EmuBuddy shows it in the window (sdl_ceyes2.c) */
int
ceyes2_preview(void)
{
	return g_ceyes2_slot && (g_ce_cer0 & 0x40) && (g_ce_cer1 & 0x80);
}

void
ceyes2_reset(void)
{
	g_ce_col = -1;
	g_ce_cer0 = 0;
	g_ce_cer2 = 0;
	g_ce_cer1 = 0x80;		/* interface off */
	g_ce_active = 0;
	g_ceyes2_scanning = 0;
}

static void
ce_take_picture(void)
{
	memset(g_ce_pic, 0, sizeof(g_ce_pic));
	if(!g_ceyes2_grab || !g_ceyes2_grab(g_ce_pic, CE_W, CE_H)) {
		/* no picture: a grey ramp from left to right, so the card
		 * still shows that it works */
		int	x, y;

		for(y = 0; y < CE_H; y++) {
			for(x = 0; x < CE_W; x++) {
				g_ce_pic[y * CE_W + x] = (unsigned char)(x * 255 / (CE_W - 1));
			}
		}
	}
	if(ce_log()) {
		printf("ceyes2: picture taken\n");
	}
}

word32
ceyes2_read(int reg, dword64 dfcyc)
{
	dword64	ticks;
	int	ret, pos, h, v, row, x, level, col;

	g_ceyes2_used = 1;

	switch(reg) {
	case 0:
		if(g_ce_cer0 & 0x80) {
			return g_ce_cer0 | 0x20;		/* test bit */
		}
		ret = (g_ce_cer0 & 0xc0) | 0x10;
		/* the video beam, at 1 MHz: 65 cycles a line, 262 lines */
		ticks = dfcyc >> 16;
		pos = (int)(ticks % (65 * 262));
		h = pos % 65;
		v = pos / 65;
		if(v > 224 || h > 49) {
			ret &= ~0x10;			/* sync */
		}
		/* The pixel's column and row come from the software's own pixel
		 * count: 193 pixel starts (CER2 writes) per column. Multi-level
		 * reads a pixel before its CER2 write and skips the first, single-
		 * level reads after it. A real card samples where the video beam
		 * is; counting instead keeps the picture right whatever the speed
		 * of the software, or an interrupt in the middle of a column. */
		if(!(g_ce_cer1 & 0x80) && g_ce_active) {
			if(g_ce_multi) {
				col = g_ce_pixels / 193;
				row = g_ce_pixels % 193 - 1;
			} else {
				col = (g_ce_pixels - 1) / 193;
				row = (g_ce_pixels - 1) % 193;
			}
			if(row < 0) {
				row = 0;
			} else if(row > CE_H - 1) {
				row = CE_H - 1;
			}
			if(col != g_ce_col) {
				g_ce_col = col;
				if(ce_log() && (g_ce_col % 20) == 0) {
					printf("ceyes2: column %d (%s)\n", g_ce_col,
						g_ce_multi ? "multi-level" : "single-level");
				}
			}
			x = g_ce_multi ? g_ce_col * 2 : g_ce_col;
			if(x > CE_W - 1) {
				x = CE_W - 1;
			}
			if(g_ce_multi) {
				level = 0xe0 - 0x20 * (g_ce_reads < 6 ? g_ce_reads : 6);
			} else {
				level = 0x80;
			}
			if(g_ce_pic[row * CE_W + x] <= level) {
				ret |= 1;			/* darker */
			}
			g_ce_reads++;
		}
		return ret;
	case 1:
		return g_ce_cer1;
	case 2:
		return g_ce_cer2;
	}
	return 0;
}

void
ceyes2_write(int reg, int val)
{
	static int	nlog = 0;

	g_ceyes2_used = 1;

	if(ce_log() && nlog < 12) {
		nlog++;
		printf("ceyes2: write $C0n%d = %02x\n", reg, val);
	}
	switch(reg) {
	case 0:
		g_ce_cer0 = val & 0xcf;
		break;
	case 1:
		if(!(val & 0x80) && (g_ce_cer1 & 0x80)) {
			/* the interface goes on: take the picture */
			g_ce_col = -1;
			g_ce_pixels = 0;
			g_ce_reads = 0;
			g_ce_multi = 1;
			g_ce_active = 0;
			ce_take_picture();
		}
		if((val & 0x80) && !(g_ce_cer1 & 0x80) && ce_log()) {
			printf("ceyes2: scan ended: %d pixel starts, last column %d\n",
				g_ce_pixels, g_ce_col);
		}
		g_ce_cer1 = val;
		if(g_ceyes2_scanning != (!(val & 0x80) && g_ceyes2_slot)) {
			g_ceyes2_scanning = !g_ceyes2_scanning;
			engine_recalc_events();		/* the new speed now */
		}
		break;
	case 2:				/* start a pixel */
		g_ce_cer2 = val;
		g_ce_pixels++;
		if(g_ce_pixels > 4 && g_ce_pixels < 16) {
			/* the first pixels tell how the software reads */
			g_ce_multi = g_ce_reads > 3;
		}
		g_ce_reads = 0;
		g_ce_active = 1;
		break;
	}
}
