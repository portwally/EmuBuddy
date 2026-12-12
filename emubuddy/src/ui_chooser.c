/* EmuBuddy: the start chooser (docs/BOOKMARKS_PLAN.md section 7). When
 * EmuBuddy starts without options it opens before the IIgs runs: the last
 * 10 setups (newest selected) and the bookmarks. Return starts the
 * selection, Escape starts My Setup. Bookmarks > Start Chooser... opens it
 * later; then a start is a switch like any other. */
#include "ui.h"
#include "bookmarks.h"
#include "recent.h"
#include "cli.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define CH_W		700
#define CH_H		430		/* content height */

extern int	g_ui_pause;

static UiWindow	g_ch_win, g_name_win;
static int	g_ch_atstart;		/* opened at start: the IIgs waits */
static int	g_ch_list;		/* 0 recent, 1 bookmarks */
static int	g_ch_rsel, g_ch_rtop, g_ch_bsel = -1, g_ch_btop;
static int	g_ch_show = 1;
static int	g_ch_centered;
static int	g_ch_auto;		/* frames until the newest starts */
static int	g_ch_closing;
static char	g_ch_rows[16][560];
static char	g_name[150];

/* Start what is selected; my_setup: My Setup whatever is selected. */
static void
ch_start(int my_setup)
{
	char	what[260];
	int	kind = my_setup ? RECENT_MYSETUP : 0, ok = 0;

	if(!my_setup && g_ch_list == 0 && g_ch_rsel >= 0) {
		kind = recent_kind(g_ch_rsel);
	} else if(!my_setup && g_ch_list == 1 && g_ch_bsel >= 0) {
		kind = RECENT_BOOKMARK;
	} else if(!my_setup) {
		return;			/* nothing selected */
	}
	g_ch_closing = 1;
	ui_window_close(&g_ch_win);
	g_ch_closing = 0;
	if(g_ch_atstart) {
		/* the IIgs has not run yet: no question, nothing is lost */
		g_ch_atstart = 0;
		if(kind == RECENT_MYSETUP) {
			ok = 0;		/* it is loaded already */
		} else if(g_ch_list == 1) {
			ok = bookmarks_switch(g_ch_bsel);
		} else {
			ok = recent_switch_index(g_ch_rsel);
		}
		(void)ok;		/* a refused one says why; My Setup runs */
		g_ui_pause = 0;
		recent_start();
		return;
	}
	if(kind == RECENT_MYSETUP) {
		ui_bookmark_request("");
	} else if(g_ch_list == 1) {
		ui_bookmark_request(bookmarks_name(g_ch_bsel));
	} else if(kind == RECENT_BOOKMARK) {
		ui_bookmark_request(recent_name(g_ch_rsel));
	} else {
		snprintf(what, sizeof(what), "recent/%s", recent_ref(g_ch_rsel));
		ui_bookmark_request(what);
	}
}

/* ---- Save as Bookmark (an unsaved setup) ---- */

static void
name_draw(UiWindow *win, int cx, int cy)
{
	char	err[1500];
	int	bw = 90, by = win->h - UI_TITLE_H - 36, r, go;

	ui_draw_text(cx + 16, cy + 12, "Name of the bookmark:", UI_BLACK);
	r = ui_textfield(win, cx, cy, 16, 32, win->w - 2 - 32, g_name,
							sizeof(g_name));
	ui_draw_text(cx + 16, cy + 60, "Its battery RAM goes with it.", UI_GREY);
	if(ui_button(win, cx, cy, win->w - 2 - 2 * bw - 26, by, bw, 24,
							"Cancel", 1)) {
		ui_window_close(win);
		return;
	}
	go = ui_button(win, cx, cy, win->w - 2 - bw - 16, by, bw, 24, "Save",
							g_name[0] != 0);
	if((go || r == 2) && g_name[0]) {
		if(recent_save_as_bookmark(g_ch_rsel, g_name, err,
							sizeof(err)) != 0) {
			ui_message("%s", err);
			return;
		}
		ui_window_close(win);
		ui_message("Saved as bookmark %s", g_name);
	}
}

static void
name_open(void)
{
	snprintf(g_name, sizeof(g_name), "%s", recent_name(g_ch_rsel));
#ifdef _WIN32
	{	/* "Setup of 11 Dec 22:55": Windows can't name a folder with ':' */
		char	*c;

		for(c = g_name; *c; c++) {
			if(*c == ':') {
				*c = '.';
			}
		}
	}
#endif
	snprintf(g_name_win.title, sizeof(g_name_win.title), "Save as Bookmark");
	g_name_win.w = 400;
	g_name_win.h = 150;
	g_name_win.closable = 1;
	g_name_win.modal = 1;
	g_name_win.draw = name_draw;
	ui_window_center(&g_name_win);
	ui_window_open(&g_name_win);
	ui_textfield_focus(&g_name_win, g_name, sizeof(g_name));
}

/* ---- the window ---- */

static void
ch_draw(UiWindow *win, int cx, int cy)
{
	static const char	*rrows[16], *brows[1000];
	static const int	cols[3] = { 0, 220, 320 };
	int			nr, nb, i, r, by = CH_H - 34, x;
	int			kind;
	const char		*bm = NULL;

	if(!g_ch_centered) {
		g_ch_centered = 1;	/* opened before the first frame */
		ui_window_center(win);
		return;
	}
	nr = recent_count();
	for(i = 0; i < nr && i < 16; i++) {
		snprintf(g_ch_rows[i], sizeof(g_ch_rows[i]), "%s\t%s\t%s",
			recent_name(i), recent_when(i), recent_detail(i));
		rrows[i] = g_ch_rows[i];
	}
	nb = bookmarks_count();
	for(i = 0; i < nb && i < 1000; i++) {
		brows[i] = bookmarks_name(i);
	}
	if(g_ch_rsel >= nr) {
		g_ch_rsel = nr - 1;
	}
	if(g_ch_bsel >= nb) {
		g_ch_bsel = nb - 1;
	}

	ui_draw_text(cx + 10, cy + 8, "Recent", UI_BLACK);
	ui_list_columns(cols, 3);
	r = ui_list(win, cx, cy, 10, 26, CH_W - 2 - 20, 10 * 18 + 2, rrows, nr,
						&g_ch_rsel, &g_ch_rtop);
	if(r) {
		g_ch_list = 0;
		g_ch_bsel = -1;
		if(r == 2) {
			ch_start(0);
			return;
		}
	}
	ui_draw_text(cx + 10, cy + 218, "Bookmarks", UI_BLACK);
	r = ui_list(win, cx, cy, 10, 236, CH_W - 2 - 20, 7 * 18 + 2, brows, nb,
						&g_ch_bsel, &g_ch_btop);
	if(r) {
		g_ch_list = 1;
		g_ch_rsel = -1;
		if(r == 2) {
			ch_start(0);
			return;
		}
	}
	if(g_ch_list == 0 && g_ch_rsel < 0 && g_ch_bsel < 0 && nr > 0) {
		g_ch_rsel = 0;
	}

	kind = g_ch_list == 0 ? recent_kind(g_ch_rsel) :
				(g_ch_bsel >= 0 ? RECENT_BOOKMARK : 0);
	if(g_ch_list == 1 && g_ch_bsel >= 0) {
		bm = bookmarks_name(g_ch_bsel);
	} else if(kind == RECENT_BOOKMARK) {
		bm = recent_name(g_ch_rsel);
	}

	if(ui_checkbox(win, cx, cy, 10, by + 4, "Show this at start",
								&g_ch_show)) {
		bookmarks_set_chooser(g_ch_show);
	}
	x = CH_W - 2 - 10 - 90;
	if(ui_button(win, cx, cy, x, by, 90, 24, "Start", kind != 0)) {
		ch_start(0);
		return;
	}
	x -= 80;
	if(ui_button(win, cx, cy, x, by, 70, 24, "Edit", bm != NULL)) {
		ui_bmedit_open(bm);
	}
	x -= 150;
	if(ui_button(win, cx, cy, x, by, 140, 24, "Save as Bookmark",
					kind == RECENT_SETUP)) {
		name_open();
	}
	ui_draw_text(cx + 10, cy + by - 20, g_ch_atstart ?
		"Return starts the selection, Escape starts My Setup." :
		"Return switches to the selection.", UI_GREY);
}

static int
ch_key(UiWindow *win, int sc)
{
	int	*sel = g_ch_list == 0 ? &g_ch_rsel : &g_ch_bsel;
	int	n = g_ch_list == 0 ? recent_count() : bookmarks_count();

	(void)win;
	switch(sc) {
	case SDL_SCANCODE_RETURN:
	case SDL_SCANCODE_KP_ENTER:
		ch_start(0);
		return 1;
	case SDL_SCANCODE_ESCAPE:
		if(g_ch_atstart) {
			ch_start(1);
		} else {
			ui_window_close(&g_ch_win);
		}
		return 1;
	case SDL_SCANCODE_UP:
		if(*sel > 0) {
			(*sel)--;
		}
		return 1;
	case SDL_SCANCODE_DOWN:
		if(*sel < n - 1) {
			(*sel)++;
		}
		return 1;
	}
	return 0;
}

static void
ch_on_close(UiWindow *win)
{
	(void)win;
	if(!g_ch_closing && g_ch_atstart) {
		g_ch_atstart = 0;	/* closed at start: My Setup runs */
		g_ui_pause = 0;
		recent_start();
	}
}

void
ui_chooser_open(int at_start)
{
	if(g_ch_win.open) {
		return;
	}
	snprintf(g_ch_win.title, sizeof(g_ch_win.title), "Start EmuBuddy");
	g_ch_win.w = CH_W;
	g_ch_win.h = CH_H + UI_TITLE_H;
	g_ch_win.closable = 1;
	g_ch_win.modal = 0;
	g_ch_win.draw = ch_draw;
	g_ch_win.on_key = ch_key;
	g_ch_win.on_close = ch_on_close;
	g_ch_atstart = at_start;
	g_ch_list = 0;
	g_ch_rsel = 0;			/* the newest */
	g_ch_rtop = 0;
	g_ch_bsel = -1;
	g_ch_show = bookmarks_chooser_on();
	g_ch_centered = 0;
	if(at_start) {
		g_ui_pause = 1;		/* the IIgs waits for the choice */
	}
	recent_count();
	ui_window_center(&g_ch_win);
	ui_window_open(&g_ch_win);
}

int
ui_chooser_waiting(void)
{
	return (g_ch_atstart && g_ch_win.open) || g_ch_auto > 0;
}

void
ui_chooser_dismiss(void)
{
	if(g_ch_auto > 0) {		/* a disk came in: My Setup runs */
		g_ch_auto = 0;
		g_ui_pause = 0;
		recent_start();
		return;
	}
	if(!(g_ch_atstart && g_ch_win.open)) {
		return;
	}
	g_ch_atstart = 0;
	g_ch_closing = 1;
	ui_window_close(&g_ch_win);
	g_ch_closing = 0;
	g_ui_pause = 0;
	recent_start();
}

int
ui_chooser_is_open(void)
{
	return g_ch_win.open;
}

/* At start (from ui_app_init): open the chooser, start the newest setup,
 * or just note My Setup. */
void
ui_chooser_at_start(void)
{
	const char	*e = getenv("EMUBUDDY_CHOOSER");
	const char	*vd = getenv("SDL_VIDEODRIVER");
	int		wanted = !emubuddy_cli_had_options();

	/* headless test runs don't wait for a choice unless asked to */
	if(vd && !strcmp(vd, "dummy") && !(e && atoi(e))) {
		wanted = 0;
	}
	if(e && e[0] == '0') {
		wanted = 0;
	}
	/* only My Setup to choose: nothing to ask */
	if(!wanted || (recent_count() <= 1 && bookmarks_count() == 0)) {
		recent_start();
		return;
	}
	if(bookmarks_chooser_on()) {
		ui_chooser_open(1);
	} else if(recent_count() > 0 && recent_kind(0) != RECENT_MYSETUP) {
		/* the newest, after half a second: a disk opened from the
		 * Finder comes as a drop event and starts My Setup instead */
		g_ch_auto = 30;
		g_ui_pause = 1;
	} else {
		recent_start();
	}
}

void
ui_chooser_tick(void)
{
	if(g_ch_auto > 0 && --g_ch_auto == 0) {
		g_ui_pause = 0;
		recent_count();
		recent_switch_index(0);
		recent_start();
	}
}
