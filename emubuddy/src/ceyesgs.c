/* EmuBuddy: the Digital Vision Color ComputerEyes GS, a slot card that turns
 * a video picture into a 320 x 200 colour picture for the Apple IIgs.
 *
 * EmuBuddy's own code, written from markadev's description of the card
 * (https://markadev.github.io/AppleII-RevEng/Digital-Vision-ComputerEyes-IIgs/)
 * and from how Digital Vision's program ComputerEyes 3.12 (EYES) uses it.
 * Plan and findings: docs/COLORCOMPUTEREYES_PLAN.md.
 *
 * Two registers in the slot's I/O space:
 *   $C0n0 read:  bit 7 0 during blanking (horizontal or vertical)
 *                bit 6 SENSE, the last bit 4 written
 *                bits 5-0 the last A/D conversion, 6 bits
 *         write: bit 7 blue, bit 6 green, bit 5 red (the colour to convert)
 *                bit 4 SENSE, bit 3 no colour (grey), bit 2 fast scan,
 *                bit 1 the camera to the monitor (preview),
 *                bit 0 1 = the horizontal sweep held in reset
 *   $C0n1 write: start one A/D conversion
 * On the card, the point on each scan line where the colour is sampled moves
 * one step right every video frame (every second frame in a slow scan), and
 * EYES reads one pixel per scan line: a column per frame. Its per-line loop is
 * only timed, not synchronised, so EmuBuddy takes the pixel's row and column
 * from the count of conversions since the sweep started: the first is a blue
 * that EYES throws away, then red, green and blue for each row, 200 rows a
 * column, each column twice in a slow scan. That keeps the picture right at
 * any IIgs speed. Bit 7 follows a made-up video timing, for the program's
 * detection and its waits for the next frame. */

#include "defc.h"
#include <string.h>

#define CG_W	320
#define CG_H	200

int	g_ceyesgs_slot = 0;		/* 0 = no card, else its slot */

/* The host fills a CG_W x CG_H RGB picture (3 bytes a pixel, 0-255).
 * Returns 0 if it has no picture. (sdl_ceyes2.c) */
int	(*g_ceyesgs_grab)(unsigned char *rgb, int w, int h) = 0;

extern int	g_ceyes2_used;		/* sdl_ceyes2.c: camera on while used */

static int	g_cg_reg0 = 0x01;	/* last register 0 write */
static int	g_cg_latch;		/* last conversion, 6 bits */
static int	g_cg_sweep;		/* the sweep runs (bit 0 = 0) */
static int	g_cg_fast;		/* one pass per column (bit 2) */
static long	g_cg_n;			/* conversions since the sweep started */
static long	g_cg_wrong;		/* colours out of the usual order */
static unsigned char g_cg_pic[CG_W * CG_H * 3];
static int	g_cg_log = -1;

static int
cg_log(void)
{
	if(g_cg_log < 0) {
		g_cg_log = getenv("EMUBUDDY_CEYESLOG") != 0;
	}
	return g_cg_log;
}

/* Bit 1: the camera's picture goes to the card's monitor output (EYES's
 * View Video Input); EmuBuddy shows it in the window (sdl_ceyes2.c) */
int
ceyesgs_preview(void)
{
	return g_ceyesgs_slot && (g_cg_reg0 & 0x02);
}

void
ceyesgs_reset(void)
{
	g_cg_reg0 = 0x01;
	g_cg_latch = 0;
	g_cg_sweep = 0;
	g_cg_n = 0;
}

static void
cg_take_picture(void)
{
	if(!g_ceyesgs_grab || !g_ceyesgs_grab(g_cg_pic, CG_W, CG_H)) {
		/* no picture: colour bars over a grey ramp, so the card still
		 * shows that it works */
		static const unsigned char bars[8][3] = {
			{ 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 },
			{ 0, 255, 0 }, { 255, 0, 255 }, { 255, 0, 0 },
			{ 0, 0, 255 }, { 0, 0, 0 } };
		int	x, y, c;

		for(y = 0; y < CG_H; y++) {
			for(x = 0; x < CG_W; x++) {
				unsigned char *p = &g_cg_pic[(y * CG_W + x) * 3];

				for(c = 0; c < 3; c++) {
					p[c] = (y < CG_H * 2 / 3) ? bars[x * 8 / CG_W][c] :
						(unsigned char)(x * 255 / (CG_W - 1));
				}
			}
		}
	}
	if(cg_log()) {
		printf("ceyesgs: picture taken\n");
	}
}

/* One A/D conversion of the colour chosen in register 0 */
static void
cg_convert(void)
{
	long	k;
	int	row, col, pass, ch, v;
	const unsigned char *p;

	if(!g_cg_sweep) {
		g_cg_latch = 0;
		return;
	}
	k = g_cg_n - 1;			/* conversion 0: EYES's thrown-away blue */
	g_cg_n++;
	if(k < 0) {
		k = 0;
	}
	row = (int)((k / 3) % CG_H);
	pass = (int)(k / (3 * CG_H));
	col = g_cg_fast ? pass : pass / 2;
	if(col > CG_W - 1) {
		col = CG_W - 1;
	}
	p = &g_cg_pic[(row * CG_W + col) * 3];
	if(g_cg_reg0 & 0x80) {
		ch = 2;				/* blue */
	} else if(g_cg_reg0 & 0x40) {
		ch = 1;				/* green */
	} else {
		ch = 0;				/* red (or none) */
	}
	if(g_cg_n > 1 && ch != (int)(k % 3)) {
		g_cg_wrong++;
	}
	if(g_cg_reg0 & 0x08) {
		v = (2126 * p[0] + 7152 * p[1] + 722 * p[2]) / 10000;	/* grey */
	} else {
		v = p[ch];
	}
	g_cg_latch = v >> 2;		/* 6 bits */
}

word32
ceyesgs_read(int reg, dword64 dfcyc)
{
	int	pos, ret;

	g_ceyes2_used = 1;
	if(reg != 0) {
		return 0;
	}
	ret = g_cg_latch | ((g_cg_reg0 & 0x10) << 2);
	/* the video signal, on the 1 MHz clock: 262 lines of 65 cycles, the
	 * first 20 lines vertical blanking, the first 11 cycles of each line
	 * horizontal blanking */
	pos = (int)((dfcyc >> 16) % (65 * 262));
	if(pos / 65 >= 20 && pos % 65 >= 11) {
		ret |= 0x80;
	}
	return ret;
}

void
ceyesgs_write(int reg, int val)
{
	g_ceyes2_used = 1;
	if(reg == 1) {
		cg_convert();
		return;
	}
	if(reg != 0) {
		return;
	}
	if(!(val & 1) && !g_cg_sweep) {
		/* the sweep starts: the picture is taken */
		g_cg_sweep = 1;
		g_cg_fast = (val & 0x04) != 0;
		g_cg_n = 0;
		g_cg_wrong = 0;
		cg_take_picture();
		if(cg_log()) {
			printf("ceyesgs: sweep started ($%02x, %s scan)\n", val,
				g_cg_fast ? "fast" : "slow");
		}
	} else if((val & 1) && g_cg_sweep) {
		g_cg_sweep = 0;
		if(cg_log()) {
			printf("ceyesgs: sweep ended: %ld conversions, %ld out of "
				"order\n", g_cg_n, g_cg_wrong);
		}
	}
	g_cg_reg0 = val;
}
