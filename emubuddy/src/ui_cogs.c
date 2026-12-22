/* EmuBuddy: the Network Disks window (Disks menu). The eight drives of the
 * CoGS card: each holds the web address of a disk image (cogs_vol.c). */
#include "ui.h"
#include <stdio.h>
#include <string.h>
#include "cogs.h"
#include "cogs_vol.h"

extern unsigned int g_c02d_int_crom;	/* moremem.c: bit n = slot n is "Your Card" */

#define ROW_H		27
#define FIELD_X		30
#define FIELD_W		350
#define TEXT_X		(FIELD_X + FIELD_W + 8)

static UiWindow	g_cogs_win;
static char	g_edit[COGS_UNITS][256];	/* the card takes 255 characters */
static char	g_shown[COGS_UNITS][256];	/* the address when it was filled in */

/* The fields follow the settings (a program or a bookmark can change them),
 * but not while something else is typed there. */
static void
follow(int unit)
{
	const char	*s = cogs_vol_stored(unit);

	if(strcmp(s, g_shown[unit])) {
		if(!strcmp(g_edit[unit], g_shown[unit])) {
			snprintf(g_edit[unit], sizeof(g_edit[0]), "%s", s);
		}
		snprintf(g_shown[unit], sizeof(g_shown[0]), "%s", s);
	}
}

static void
use_field(int unit)
{
	char	*s = g_edit[unit];
	int	n, error;

	n = (int)strspn(s, " ");		/* spaces around a pasted address */
	memmove(s, s + n, strlen(s + n) + 1);
	for(n = (int)strlen(s); n && s[n - 1] == ' '; n--) {
		s[n - 1] = 0;
	}
	error = cogs_vol_mount_set(unit, (unsigned char *)s, n);
	if(error == E_VOL_DUP) {
		ui_message("This disk is in another drive already");
	} else if(error) {
		ui_message("Not a web address (http:// or https://)");
	}
}

static void
cogs_draw(UiWindow *win, int cx, int cy)
{
	char		text[64], label[8];
	const char	*hint;
	int		i, y, r, same, cw = win->w - 2;

	for(i = 0; i < COGS_UNITS; i++) {
		follow(i);
		y = 8 + i * ROW_H;
		snprintf(label, sizeof(label), "%d", i + 1);
		ui_draw_text(cx + 12, cy + y + 1, label, UI_BLACK);
		r = ui_textfield(win, cx, cy, FIELD_X, y, FIELD_W, g_edit[i],
							sizeof(g_edit[0]));
		same = !strcmp(g_edit[i], cogs_vol_stored(i));
		cogs_vol_text(i, text, sizeof(text));
		if(same) {
			ui_draw_text(cx + TEXT_X, cy + y + 1, text, UI_GREY);
		}
		if(r == 2) {			/* Return, also to try again */
			use_field(i);
		} else if(ui_button(win, cx, cy, cw - 10 - 70, y - 3, 70, 24,
				same || !g_edit[i][0] ? "Eject" : "Mount",
				g_edit[i][0] || !same)) {
			if(same) {
				g_edit[i][0] = 0;
			}
			use_field(i);
		}
	}
	y = 8 + COGS_UNITS * ROW_H + 4;
	ui_draw_text(cx + 10, cy + y,
		"The web address of a disk image in ProDOS order (.po, .hdv, .2mg).",
		UI_GREY);
	if(!g_cogs_slot) {
		hint = "The CoGS card is not in the IIgs.";
	} else if(!(g_c02d_int_crom & (1 << g_cogs_slot))) {
		hint = "Set slot 4 to \"Your Card\" in the IIgs Control Panel, "
							"then restart.";
	} else {
		hint = "To start from drive 1, set Startup to slot 4 in the "
							"IIgs Control Panel.";
	}
	ui_draw_text(cx + 10, cy + y + 17, hint, UI_BLACK);
}

int
ui_cogs_is_open(void)
{
	return g_cogs_win.open;
}

void
ui_cogs_toggle(void)
{
	int	i;

	if(g_cogs_win.open) {
		ui_window_close(&g_cogs_win);
		return;
	}
	for(i = 0; i < COGS_UNITS; i++) {
		snprintf(g_shown[i], sizeof(g_shown[0]), "%s", cogs_vol_stored(i));
		snprintf(g_edit[i], sizeof(g_edit[0]), "%s", g_shown[i]);
	}
	snprintf(g_cogs_win.title, sizeof(g_cogs_win.title),
							"Network Disks (CoGS)");
	g_cogs_win.w = 640;
	g_cogs_win.h = UI_TITLE_H + 8 + COGS_UNITS * ROW_H + 4 + 34 + 10;
	g_cogs_win.closable = 1;
	g_cogs_win.modal = 0;
	g_cogs_win.draw = cogs_draw;
	if(g_cogs_win.x == 0 && g_cogs_win.y == 0) {
		ui_window_center(&g_cogs_win);
	}
	ui_window_open(&g_cogs_win);
}
