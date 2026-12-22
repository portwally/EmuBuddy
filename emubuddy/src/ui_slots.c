/* EmuBuddy: the Slots window. Shows what is plugged into each of the seven
 * IIgs slots and lets you change it. Choices are staged and applied with the
 * Apply button; changing slot 7 restarts the machine (the card ROM changes). */
#include "defc.h"
#include "ui.h"
#include "webgate.h"
#include "localtalk.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

extern int	g_serial_cfg[2];
extern char	*g_serial_device[2];
extern int	g_voc_enable;
extern int	g_secondsight;
extern int	g_slot4_mockingboard;
extern int	g_mb_speech;		/* mbspeech.c: speech chips 0-2 */
extern int	g_slot7_scsi;
extern int	g_uthernet2_slot;
extern int	g_ceyes2_slot;
extern int	g_ceyesgs_slot;		/* ceyesgs.c: Color ComputerEyes GS */
extern char	*g_ceyes2_picture;	/* ceyes2.c: "" = the camera */
extern int	g_pctransporter_slot;	/* pctransporter.c */
void		pctransporter_attach(int slot);
#include "cogs.h"
extern int	g_config_kegs_update_needed;
void		cfg_file_update_ptr(char **strptr, const char *str, int need_update);
void		scc_config_changed(int port, int cfg_changed, int remote_changed,
						int serial_dev_changed);

#define ROW_H	34
#define SEG_X	160	/* where the choices start */

extern int	g_fujinet;		/* smartport.c: FujiNet on or off */
extern int	g_fujinet_slot;		/* 0 with the hard disks, 2 slot 2 */
extern char	*g_hsscsi_rom;		/* hsscsi.c */
int		hsscsi_rom_found(void);
int		hsscsi_rom_file_ok(const char *path);
static int	g_rom_found;		/* looked up when the window opens */
static int	g_sc01_found;		/* the SC-01 ROM, likewise */
int		mbspeech_sc01_rom_found(void);
extern int	g_mb_sc01;

typedef struct {
	const char	*name;		/* what the slot is for */
	const char	*labels[6];
	int		n;		/* number of choices, 0 = fixed */
	unsigned	enabled;	/* bit i: choice i selectable */
	const char	*fixed;		/* text for fixed slots */
} SlotDef;

static const SlotDef g_slots[7] = {
	{ "Printer Port", { "Idle", "Modem", "ImageWriter", "PostScript" }, 4, 15, NULL },
	{ "Modem Port", { "Idle", "Modem", "FujiNet", NULL }, 3, 7, NULL },
	{ "Video / Net", { "Empty", "Overlay", "Second Sight", "Uthernet II", "CE/2", "CE GS" }, 6, 63, NULL },
	{ "Sound / Net", { "Empty", "Mockingboard", "Phasor", "Uthernet II", "PC Transporter" }, 5, 31, NULL },
	{ "3.5\" Drives", { NULL, NULL, NULL, NULL }, 0, 0, "Built in (see Drives)" },
	{ "5.25\" Drives", { NULL, NULL, NULL, NULL }, 0, 0, "Built in (see Drives)" },
	{ "Storage", { "Empty", "Hard Disk Card", "HS SCSI Card", NULL }, 3, 7, NULL },
};

static UiWindow	g_slots_win;
static int	g_pend[7];

/* Current choice of each slot, from the core. -1 if it is something this
 * window doesn't show (for example a saved TCP serial setup). */
static int
slot_current(int i)
{
	switch(i) {
	case 0: return g_serial_cfg[0] == 5 ? 3 : g_serial_cfg[0] == 4 ? 2 :
						g_serial_cfg[0] == 1 ? 1 :
						(g_serial_cfg[0] == 0 ? 0 : -1);
	case 1:		/* 2: the FujiNet card sits in slot 2 (smartport.c) */
		if(g_fujinet && g_fujinet_slot == 2) {
			return 2;
		}
		return g_serial_cfg[1] == 1 ? 1 : (g_serial_cfg[1] == 0 ? 0 : -1);
	case 2: return g_ceyesgs_slot == 3 ? 5 : g_ceyes2_slot == 3 ? 4 :
			g_uthernet2_slot == 3 ? 3 : g_secondsight ? 2 :
						(g_voc_enable ? 1 : 0);
	case 3:	/* 1 Mockingboard, 2 Phasor (g_slot4_mockingboard), 3 Uthernet II,
		 * 4 PC Transporter */
		if(g_cogs_slot == 4) {	/* the CoGS card: only by -sl4 so far */
			return -1;
		}
		if(g_pctransporter_slot == 4) {
			return 4;
		}
		if(g_slot4_mockingboard == 1 || g_slot4_mockingboard == 2) {
			return g_slot4_mockingboard;
		}
		return g_uthernet2_slot == 4 ? 3 : 0;
	case 6: return (g_slot7_scsi >= 0 && g_slot7_scsi <= 2) ? g_slot7_scsi : 1;
	}
	return 0;
}

static void
load_pending(void)
{
	int	i;

	for(i = 0; i < 7; i++) {
		g_pend[i] = slot_current(i);
	}
}

static int
is_dirty(void)
{
	int	i;

	for(i = 0; i < 7; i++) {
		if(g_slots[i].n && g_pend[i] != slot_current(i)) {
			return 1;
		}
	}
	return 0;
}

static void
apply(void)
{
	int	restart = (g_pend[6] != slot_current(6)), p;

	/* the FujiNet card goes into slot 2 or leaves it: a card ROM comes
	 * or goes, so the machine restarts; the modem port is idle with it */
	if((g_pend[1] == 2) != (slot_current(1) == 2)) {
		restart = 1;
		if(g_pend[1] == 2) {
			g_fujinet = 1;
			g_fujinet_slot = 2;
			g_serial_cfg[1] = 0;
			scc_config_changed(1, 1, 0, 0);
		} else {
			g_fujinet_slot = 0;	/* back with the hard disks */
			g_fujinet = 0;
		}
	}
	for(p = 0; p < 2; p++) {
		if(p == 1 && g_pend[1] == 2) {
			continue;		/* FujiNet: done above */
		}
		if(g_pend[p] != slot_current(p) && g_pend[p] >= 0) {
			/* choice 2 = ImageWriter (mode 4), 3 = PostScript (mode 5) */
			g_serial_cfg[p] = (g_pend[p] == 2) ? 4 :
					(g_pend[p] == 3) ? 5 : g_pend[p];
			scc_config_changed(p, 1, 0, 0);	/* reopen in new mode */
			if(g_pend[p] == 0) {
				/* Idle: no real device either */
				cfg_file_update_ptr(&g_serial_device[p], "", 1);
			}
		}
	}
	g_voc_enable = g_pend[2] == 1;
	g_secondsight = g_pend[2] == 2;
	g_ceyes2_slot = (g_pend[2] == 4) ? 3 : 0;
	if(!g_ceyes2_slot) {
		ceyes2_reset();		/* out: no 1 MHz scan left on */
	}
	g_ceyesgs_slot = (g_pend[2] == 5) ? 3 : 0;
	if(!g_ceyesgs_slot) {
		ceyesgs_reset();
	}
	g_slot4_mockingboard = (g_pend[3] == 1 || g_pend[3] == 2) ? g_pend[3] : 0;
	g_uthernet2_slot = (g_pend[2] == 3) ? 3 : (g_pend[3] == 3) ? 4 : 0;
	g_pctransporter_slot = (g_pend[3] == 4) ? 4 : 0;
	pctransporter_attach(g_pctransporter_slot);	/* in or out at once */
	if(g_pend[3] >= 0) {	/* another choice for slot 4: the CoGS card goes */
		g_cogs_slot = 0;
		cogs_attach(0);
	}
	g_slot7_scsi = g_pend[6];	/* 0 empty, 1 hard disk card, 2 HS SCSI */
	g_config_kegs_update_needed = 1;
	if(restart) {
		load_roms_init_memory();	/* new slot 7 card ROM */
		do_reset();
		if(g_pend[6] == 2 && g_slot7_scsi != 2) {
			/* config_load_roms() fell back to the hard disk card */
			ui_message("No SCSI card ROM: Hard Disk Card used");
		} else {
			ui_message("Slots applied - machine restarted");
		}
	} else {
		ui_message("Slots applied");
	}
	load_pending();
}

/* The picture chosen for the ComputerEyes cards, instead of the camera */
static void
ceyes2_picture_picked(const char *path)
{
	const char	*dot = strrchr(path, '.');

	if(!dot || (strcasecmp(dot, ".png") && strcasecmp(dot, ".bmp"))) {
		ui_message("ComputerEyes takes a PNG or BMP picture");
		return;
	}
	cfg_file_update_ptr(&g_ceyes2_picture, path, 1);
	ui_message("ComputerEyes scans this picture");
}

/* Where the ComputerEyes cards' picture comes from, for the status line */
static void
ceyes2_source(char *buf, int n)
{
	const char	*name;

	/* CE/2 = ComputerEyes/2, CE GS = Color ComputerEyes GS */
	const char	*card = g_pend[2] == 5 ? "Color ComputerEyes GS" :
				g_pend[2] == 4 ? "ComputerEyes/2" : "ComputerEyes";

	if(!g_ceyes2_picture || !g_ceyes2_picture[0]) {
		snprintf(buf, n, "%s: takes its picture from the camera", card);
		return;
	}
	name = strrchr(g_ceyes2_picture, '/');
	name = name ? name + 1 : g_ceyes2_picture;
	snprintf(buf, n, "%s: scans the picture %.30s", card, name);
}

/* The file chosen as the ROM of the High-Speed SCSI Card */
static void
scsi_rom_picked(const char *path)
{
	if(!hsscsi_rom_file_ok(path)) {
		ui_message("Not the SCSI card ROM (341-0803.bin, 32 KB)");
		return;
	}
	cfg_file_update_ptr(&g_hsscsi_rom, path, 1);
	g_rom_found = 1;
	g_pend[6] = 2;			/* the card it is for */
	ui_message("SCSI card ROM set - click Apply");
}

static void
slots_draw(UiWindow *win, int cx, int cy)
{
	int	i, y, dirty = is_dirty(), cw = win->w - 2, by;
	char	label[16], line[80];

	for(i = 0; i < 7; i++) {
		const SlotDef *s = &g_slots[i];

		y = 6 + i * ROW_H;
		ui_hline(cx, cy + y + ROW_H - 3, cw, UI_LGREY);
		snprintf(label, sizeof(label), "Slot %d", i + 1);
		ui_draw_text(cx + 10, cy + y + 6, label, UI_BLACK);
		ui_draw_text(cx + 70, cy + y + 6, s->name, UI_BLACK);
		if(s->n == 0) {
			ui_draw_text(cx + SEG_X, cy + y + 6, s->fixed, UI_GREY);
			continue;
		}
		if(ui_segment(win, cx, cy, SEG_X, y + 2, cw - SEG_X - 10, 24,
				s->labels, s->n, &g_pend[i], s->enabled)) {
			/* there is one Uthernet II card: slot 3 or slot 4 */
			if(i == 2 && g_pend[2] == 3 && g_pend[3] == 3) {
				g_pend[3] = 0;
			} else if(i == 3 && g_pend[3] == 3 && g_pend[2] == 3) {
				g_pend[2] = 0;
			}
		}
	}
	by = 6 + 7 * ROW_H + 4;
	ui_draw_text(cx + 10, cy + by,
		"Cards also need \"Your Card\" for that slot in the", UI_GREY);
	ui_draw_text(cx + 10, cy + by + 17,
		"IIgs Control Panel. Slot 7 changes restart the machine.", UI_GREY);
	if(g_uthernet2_slot) {		/* where an IIgs browser finds the web gateway */
		ui_draw_text(cx + 10, cy + by + 34, webgate_status(), UI_GREY);
	}
	/* AppleTalk: the IIgs chooses the port itself (its Control Panel) */
	ui_draw_text(cx + 10, cy + by + 51, localtalk_status(), UI_GREY);
	ui_draw_text(cx + 10, cy + by + 68, g_rom_found ?
		"HS SCSI Card: its ROM file is there" :
		"HS SCSI Card: needs its ROM, 341-0803.bin or a2hsscsi.zip",
		(g_pend[6] == 2 && !g_rom_found) ? UI_BLACK : UI_GREY);
	/* FujiNet: its devices come through the Hard Disk Card (smartport.c) */
	ui_draw_text(cx + 10, cy + by + 85, smartport_fujinet_status(), UI_GREY);
	/* the Mockingboard's Votrax SC-01: only with its ROM (mbspeech.c) */
	ui_draw_text(cx + 10, cy + by + 102, !g_mb_sc01 ? "Votrax SC-01: off" :
		g_sc01_found ? "Votrax SC-01: on the Mockingboard, its ROM is there" :
		"Votrax SC-01: needs its ROM, sc01a.bin or votrax.zip", UI_GREY);
	ceyes2_source(line, sizeof(line));
	ui_draw_text(cx + 10, cy + by + 119, line, UI_GREY);
	by += 17 + 17 + 17 + 17 + 17 + 17 + 17 + 17 + 8;
	if(ui_button(win, cx, cy, 10, by, 110, 24, "SCSI ROM...", 1)) {
		ui_file_browser_open("Choose the SCSI Card ROM", scsi_rom_picked);
	}
	/* on or off at once: no restart, the devices come and go */
	if(ui_button(win, cx, cy, 10 + 110 + 8, by, 110, 24,
				g_fujinet ? "FujiNet Off" : "FujiNet On", 1)) {
		g_fujinet = !g_fujinet;
		if(!g_fujinet && g_fujinet_slot) {
			/* its card leaves slot 2: as with Apply */
			g_fujinet_slot = 0;
			load_roms_init_memory();
			do_reset();
			load_pending();
		}
		g_config_kegs_update_needed = 1;
		ui_message(g_fujinet ? "FujiNet on - start FujiNet-PC" :
							"FujiNet off");
	}
	/* the Mockingboard's or Phasor's speech chips: at once, no restart */
	if(ui_button(win, cx, cy, 10 + 2 * (110 + 8), by, 110, 24,
			g_mb_speech >= 2 ? "Speech: Two" : g_mb_speech == 1 ?
			"Speech: One" : "Speech: None", 1)) {
		g_mb_speech = (g_mb_speech + 1) % 3;
		g_config_kegs_update_needed = 1;
		ui_message(g_mb_speech == 0 ? "No speech chips (SSI-263)" :
			g_mb_speech == 1 ? "One speech chip (SSI-263)" :
						"Two speech chips (SSI-263)");
	}
	/* ComputerEyes cards: a picture file, or back to the camera; at once */
	if(ui_button(win, cx, cy, 10 + 3 * (110 + 8), by, 84, 24,
			(g_ceyes2_picture && g_ceyes2_picture[0]) ? "Camera" :
							"Picture...", 1)) {
		if(g_ceyes2_picture && g_ceyes2_picture[0]) {
			cfg_file_update_ptr(&g_ceyes2_picture, "", 1);
			ui_message("ComputerEyes uses the camera");
		} else {
			ui_file_browser_open("Choose a picture for ComputerEyes",
							ceyes2_picture_picked);
		}
	}
	if(ui_button(win, cx, cy, cw - 10 - 80, by, 80, 24, "Apply", dirty)) {
		apply();
	}
	if(ui_button(win, cx, cy, cw - 10 - 80 - 8 - 80, by, 80, 24, "Revert",
								dirty)) {
		load_pending();
	}
}

int
ui_slots_is_open(void)
{
	return g_slots_win.open;
}

void
ui_slots_toggle(void)
{
	if(g_slots_win.open) {
		ui_window_close(&g_slots_win);
		return;
	}
	load_pending();
	snprintf(g_slots_win.title, sizeof(g_slots_win.title), "Slots");
	g_slots_win.w = 640;		/* six choices (ui_segment sizes them by their labels); at
				 * most 640, the width of the screen */
	g_slots_win.h = UI_TITLE_H + 6 + 7 * ROW_H + 4 + 136 + 8 + 24 + 12;
	g_rom_found = hsscsi_rom_found();
	g_sc01_found = mbspeech_sc01_rom_found();
	g_slots_win.closable = 1;
	g_slots_win.modal = 0;
	g_slots_win.draw = slots_draw;
	if(g_slots_win.x == 0 && g_slots_win.y == 0) {
		ui_window_center(&g_slots_win);
	}
	ui_window_open(&g_slots_win);
}
