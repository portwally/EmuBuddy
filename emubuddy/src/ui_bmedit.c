/* EmuBuddy: the Bookmark Editor (docs/BOOKMARKS_PLAN.md section 6).
 * Lists the bookmarks (Launcher profiles) and edits one: name, memory,
 * speed, slots, disks, window and extra options. The choices come from the
 * table the Launcher's edit window uses (g_profile_choices, profile.c).
 * Keys this window doesn't show (cover, description, plays ...) are kept. */
#include "ui.h"
#include "bookmarks.h"
#include "recent.h"
#include "profile.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <string.h>

typedef struct {
	const char	*key, *label;
	int		folder;		/* 1 a folder, not a file; 2 a web address */
	int		page;		/* 1 Drives, 2 Hard Disks */
} EdPath;

static const EdPath g_ed_paths[] = {
	{ "rom", "ROM file", 0, 1 },
	{ "flop3", "3.5\" drive 1", 0, 1 },
	{ "flop4", "3.5\" drive 2", 0, 1 },
	{ "flop1", "5.25\" drive 1", 0, 1 },
	{ "flop2", "5.25\" drive 2", 0, 1 },
	{ "cdrom", "CD-ROM", 0, 1 },
	{ "pcflop1", "PC disk", 0, 1 },
	{ "cogs1", "Network disk", 2, 1 },	/* the CoGS card's drive 1 */
	{ "share", "Shared folder", 1, 1 },
	{ "bridge", "Bridge folder", 1, 1 },
	{ "hard1", "Hard disk 1", 0, 2 },
	{ "hard2", "Hard disk 2", 0, 2 },
	{ "hard3", "Hard disk 3", 0, 2 },
	{ "hard4", "Hard disk 4", 0, 2 },
	{ "hard5", "Hard disk 5", 0, 2 },
	{ "hard6", "Hard disk 6", 0, 2 },
	{ "hard7", "Hard disk 7", 0, 2 },
};
#define NPATH	((int)(sizeof(g_ed_paths) / sizeof(g_ed_paths[0])))

/* Small enough for the smallest EmuBuddy screen (704 x 502). */
#define ED_W		700
#define ED_H		430		/* content height */
#define LIST_W		150
#define RX		170		/* the right part */
#define SEG_X		(RX + 100)
#define SEG_W		420
#define TOP_Y		72		/* first row of a page */
#define ROW		27
#define RED		0xC00000

static UiWindow	g_ed_win;
static Profile	g_ed_p;			/* as loaded: unknown keys live here */
static char	g_ed_orig[200];		/* its name when loaded ("" = new) */
static char	g_ed_copy_from[200];	/* Copy: whose battery RAM to take */
static char	g_ed_name[200], g_ed_extra[PROFILE_VAL_MAX];
static char	g_ed_path[NPATH][600];
static int	g_ed_sel[PROFILE_NCHOICES];
static int	g_ed_crt, g_ed_full, g_ed_bar;
static int	g_ed_list_sel = -1, g_ed_list_top;
static int	g_ed_pick = -1;		/* which path row the chooser fills */
static int	g_ed_closing;		/* closing without the question */
static int	g_ed_centered;		/* centred once the screen size is known */
static int	g_ed_page;		/* 0 Machine, 1 Drives, 2 Hard Disks */

/* what to do after the "save changes?" question */
enum { PA_NONE, PA_SELECT, PA_NEW, PA_COPY, PA_CLOSE };
static int	g_ed_pending, g_ed_pending_sel;
static UiWindow	g_ask_win, g_del_win;

static void
set_keep(Profile *p, const char *key, const char *v)
{
	if(v[0] || profile_get(p, key)[0]) {
		profile_set(p, key, v);
	}
}

static int
is_on(const char *v)
{
	return v[0] && strcmp(v, "0") && SDL_strcasecmp(v, "off") &&
			SDL_strcasecmp(v, "no") && SDL_strcasecmp(v, "false");
}

/* Fill the widgets from g_ed_p. */
static void
ed_fill(void)
{
	int	i;

	snprintf(g_ed_name, sizeof(g_ed_name), "%s", profile_name(&g_ed_p));
	snprintf(g_ed_extra, sizeof(g_ed_extra), "%s",
					profile_get(&g_ed_p, "extra"));
	for(i = 0; i < PROFILE_NCHOICES; i++) {
		const char *v = profile_get(&g_ed_p, g_profile_choices[i].key);

		/* not set: nothing chosen, My Setup's setting is used */
		g_ed_sel[i] = v[0] ? profile_choice_index(&g_profile_choices[i],
								v) : -1;
	}
	for(i = 0; i < NPATH; i++) {
		snprintf(g_ed_path[i], sizeof(g_ed_path[i]), "%s",
				profile_get(&g_ed_p, g_ed_paths[i].key));
	}
	g_ed_crt = is_on(profile_get(&g_ed_p, "crt"));
	g_ed_full = is_on(profile_get(&g_ed_p, "fullscreen"));
	g_ed_bar = !profile_get(&g_ed_p, "statusbar")[0] ||
				is_on(profile_get(&g_ed_p, "statusbar"));
}

/* The profile as the widgets have it. */
static void
ed_build(Profile *out)
{
	int	i;

	*out = g_ed_p;
	profile_set(out, "name", g_ed_name);
	set_keep(out, "extra", g_ed_extra);
	for(i = 0; i < PROFILE_NCHOICES; i++) {
		const ProfileChoice *c = &g_profile_choices[i];

		/* nothing chosen: the value stays as it was (unset, or a name
		 * this table doesn't list, like "mockingboarda") */
		if(g_ed_sel[i] >= 0) {
			profile_set(out, c->key, c->values[g_ed_sel[i]]);
		}
	}
	for(i = 0; i < NPATH; i++) {
		set_keep(out, g_ed_paths[i].key, g_ed_path[i]);
	}
	/* the three boxes: a value that already means what the box shows
	 * stays as it is ("0", "off", "1", "on" ...) */
	if(is_on(profile_get(out, "crt")) != g_ed_crt) {
		set_keep(out, "crt", g_ed_crt ? "1" : "");
	}
	if(is_on(profile_get(out, "fullscreen")) != g_ed_full) {
		set_keep(out, "fullscreen", g_ed_full ? "1" : "");
	}
	if((!profile_get(out, "statusbar")[0] ||
			is_on(profile_get(out, "statusbar"))) != g_ed_bar) {
		set_keep(out, "statusbar", g_ed_bar ? "" : "0");
	}
}

static int
ed_dirty_closed(void)
{
	static Profile	t;
	int		i;

	if(!g_ed_orig[0]) {
		return 1;			/* new, not saved yet */
	}
	ed_build(&t);
	for(i = 0; i < t.n; i++) {
		if(strcmp(t.kv[i].value, profile_get(&g_ed_p, t.kv[i].key))) {
			return 1;
		}
	}
	return 0;
}

static int
ed_dirty(void)
{
	return g_ed_win.open && ed_dirty_closed();
}

static void
ed_load(int i)
{
	if(i < 0 || i >= bookmarks_count() ||
				profile_load(&g_ed_p, bookmarks_path(i)) != 0) {
		return;
	}
	snprintf(g_ed_orig, sizeof(g_ed_orig), "%s", bookmarks_name(i));
	g_ed_copy_from[0] = 0;
	g_ed_list_sel = i;
	ui_textfield_unfocus();
	ed_fill();
}

/* "base", or "base 2", "base 3" ... whichever is free */
static void
free_name(const char *base, char *out, int n)
{
	int	k;

	snprintf(out, (size_t)n, "%s", base);
	for(k = 2; bookmarks_find(out) >= 0 && k < 1000; k++) {
		snprintf(out, (size_t)n, "%s %d", base, k);
	}
}

static void
ed_new(int copy)
{
	char	base[200];

	if(copy && g_ed_orig[0]) {
		snprintf(g_ed_copy_from, sizeof(g_ed_copy_from), "%s", g_ed_orig);
		snprintf(base, sizeof(base), "%s copy", g_ed_name);
		ed_build(&g_ed_p);	/* the copy starts as shown */
	} else {
		g_ed_copy_from[0] = 0;
		snprintf(base, sizeof(base), "New Bookmark");
		profile_init(&g_ed_p);
	}
	g_ed_p.path[0] = 0;
	free_name(base, g_ed_name, sizeof(g_ed_name));
	profile_set(&g_ed_p, "name", g_ed_name);
	g_ed_orig[0] = 0;
	g_ed_list_sel = -1;
	ed_fill();
	ui_textfield_focus(&g_ed_win, g_ed_name, sizeof(g_ed_name));
}

static int
copy_file(const char *from, const char *to)
{
	size_t	n;
	void	*d = SDL_LoadFile(from, &n);
	int	ok;

	if(!d) {
		return -1;
	}
	ok = SDL_SaveFile(to, d, n);
	SDL_free(d);
	return ok ? 0 : -1;
}

static int
ed_save(void)
{
	static Profile	t;
	char		path[1300], buf[8000], err[1500], *argv[PROFILE_MAX_ARGS];
	char		from[1400], to[1400];
	int		renamed = g_ed_orig[0] && strcmp(g_ed_orig, g_ed_name);
	int		other;

	if((renamed || !g_ed_orig[0]) && bookmarks_name_problem(g_ed_name)) {
		ui_message("Not saved: %s", bookmarks_name_problem(g_ed_name));
		return -1;
	}
	bookmarks_scan();
	other = bookmarks_find(g_ed_name);
	if(other >= 0 && (!g_ed_orig[0] ||
			SDL_strcasecmp(bookmarks_path(other), g_ed_p.path))) {
		ui_message("There is a bookmark called %s already", g_ed_name);
		return -1;
	}
	if(g_ed_orig[0] && !renamed && g_ed_p.path[0]) {
		/* the file it was loaded from, whatever it is called */
		snprintf(path, sizeof(path), "%s", g_ed_p.path);
	} else {
		bookmarks_file_for(g_ed_name, path, sizeof(path));
		/* a file of that name that is not this bookmark's own
		 * ("Theos" to "theos" is the same file on a Mac) */
		if(SDL_GetPathInfo(path, NULL) && (!g_ed_p.path[0] ||
				SDL_strcasecmp(path, g_ed_p.path))) {
			ui_message("Not saved: the file %s belongs to another "
							"bookmark", path);
			return -1;
		}
	}
	ed_build(&t);
	if(renamed) {
		/* disks the Launcher copied into its folder move with it */
		char	oldp[1400], newp[1400], v[PROFILE_VAL_MAX + 200];
		size_t	ol;
		int	k;

		snprintf(oldp, sizeof(oldp), "%s/%s.data/", bookmarks_dir(),
								g_ed_orig);
		snprintf(newp, sizeof(newp), "%s/%s.data/", bookmarks_dir(),
								g_ed_name);
		ol = strlen(oldp);
		for(k = 0; k < t.n; k++) {
			if(!strncmp(t.kv[k].value, oldp, ol)) {
				snprintf(v, sizeof(v), "%s%s", newp,
							t.kv[k].value + ol);
				profile_set(&t, t.kv[k].key, v);
			}
		}
	}
	if(profile_build_args(&t, "EmuBuddy", "", buf, sizeof(buf), argv,
			PROFILE_MAX_ARGS, err, sizeof(err)) < 0) {
		ui_message("Not saved: %s", err);
		return -1;
	}
	SDL_CreateDirectory(bookmarks_dir());
	if(!g_ed_orig[0]) {
		/* a folder left by a deleted bookmark: its old battery RAM
		 * is not this new one's */
		snprintf(from, sizeof(from), "%s/%s.data/emubuddy.config",
					bookmarks_dir(), g_ed_name);
		if(SDL_GetPathInfo(from, NULL)) {
			snprintf(to, sizeof(to), "%s.old", from);
			SDL_RemovePath(to);
			SDL_RenamePath(from, to);
		}
	}
	if(renamed && bookmarks_rename_data(g_ed_orig, g_ed_name, err,
							sizeof(err)) != 0) {
		ui_message("Not saved: %s", err);
		return -1;
	}
	/* renamed: the file is renamed (keeps "Theos" to "theos" right) */
	if(renamed && g_ed_p.path[0] && strcmp(g_ed_p.path, path) &&
				!SDL_RenamePath(g_ed_p.path, path)) {
		bookmarks_rename_data(g_ed_name, g_ed_orig, err, sizeof(err));
		ui_message("Can't rename %s", g_ed_p.path);
		return -1;
	}
	if(profile_save(&t, path) != 0) {
		if(renamed) {		/* put it back as it was */
			if(g_ed_p.path[0] && strcmp(g_ed_p.path, path)) {
				SDL_RenamePath(path, g_ed_p.path);
			}
			bookmarks_rename_data(g_ed_name, g_ed_orig, err,
								sizeof(err));
		}
		ui_message("Can't write %s", path);
		return -1;
	}
	if(renamed) {
		recent_rename_bookmark(g_ed_orig, g_ed_name);
	}
	if(!g_ed_orig[0] && g_ed_copy_from[0]) {
		/* a copy takes its battery RAM and settings along */
		snprintf(from, sizeof(from), "%s/%s.data/emubuddy.config",
					bookmarks_dir(), g_ed_copy_from);
		snprintf(to, sizeof(to), "%s/%s.data", bookmarks_dir(),
								g_ed_name);
		if(SDL_GetPathInfo(from, NULL) && SDL_CreateDirectory(to)) {
			snprintf(to, sizeof(to), "%s/%s.data/emubuddy.config",
					bookmarks_dir(), g_ed_name);
			copy_file(from, to);
		}
	}
	snprintf(t.path, sizeof(t.path), "%s", path);
	g_ed_p = t;
	snprintf(g_ed_orig, sizeof(g_ed_orig), "%s", g_ed_name);
	g_ed_copy_from[0] = 0;
	bookmarks_scan();
	g_ed_list_sel = bookmarks_find(g_ed_name);
	if(!SDL_strcasecmp(bookmarks_active(), g_ed_name)) {
		ui_message("Saved %s - Switch uses the changes now", g_ed_name);
	} else {
		ui_message("Saved %s", g_ed_name);
	}
	printf("bookmarks: edited %s\n", path);
	return 0;
}

static void
ed_do(int action, int sel)
{
	switch(action) {
	case PA_SELECT:
		ed_load(sel);
		break;
	case PA_NEW:
		ed_new(0);
		break;
	case PA_COPY:
		ed_new(1);
		break;
	case PA_CLOSE:
		g_ed_closing = 1;
		ui_window_close(&g_ed_win);
		g_ed_closing = 0;
		break;
	}
}

/* ---- "Save the changes?" ---- */

static void
ask_draw(UiWindow *win, int cx, int cy)
{
	char	line[300];
	int	bw = 100, by = win->h - UI_TITLE_H - 36, x = win->w - 2 - 16;

	snprintf(line, sizeof(line), "Save the changes to %s?", g_ed_name);
	ui_draw_text(cx + 16, cy + 14, line, UI_BLACK);
	ui_draw_text(cx + 16, cy + 34, "If you don't, they are lost.", UI_GREY);
	x -= bw;
	if(ui_button(win, cx, cy, x, by, bw, 24, "Save", 1)) {
		ui_window_close(win);
		if(ed_save() == 0) {
			ed_do(g_ed_pending, g_ed_pending_sel);
		}
		return;
	}
	x -= bw + 10;
	if(ui_button(win, cx, cy, x, by, bw, 24, "Cancel", 1)) {
		ui_window_close(win);
		if(g_ed_pending == PA_SELECT) {
			g_ed_list_sel = bookmarks_find(g_ed_orig);
		}
		return;
	}
	if(ui_button(win, cx, cy, 16, by, bw + 10, 24, "Don't Save", 1)) {
		ui_window_close(win);
		ed_do(g_ed_pending, g_ed_pending_sel);
	}
}

/* Do action now, or after asking when there are unsaved changes. */
static void
ed_request(int action, int sel)
{
	if(!ed_dirty()) {
		ed_do(action, sel);
		return;
	}
	g_ed_pending = action;
	g_ed_pending_sel = sel;
	ui_textfield_unfocus();
	snprintf(g_ask_win.title, sizeof(g_ask_win.title), "Bookmarks");
	g_ask_win.w = 420;
	g_ask_win.h = 120;
	g_ask_win.closable = 1;
	g_ask_win.modal = 1;
	g_ask_win.draw = ask_draw;
	ui_window_center(&g_ask_win);
	ui_window_open(&g_ask_win);
}

/* ---- Delete ---- */

static void
del_draw(UiWindow *win, int cx, int cy)
{
	char	line[300], err[1500];
	int	bw = 100, by = win->h - UI_TITLE_H - 36;
	int	i;

#ifdef __APPLE__
	snprintf(line, sizeof(line), "Move the bookmark %s to the Trash?",
								g_ed_orig);
#else
	snprintf(line, sizeof(line), "Delete the bookmark %s?", g_ed_orig);
#endif
	ui_draw_text(cx + 16, cy + 14, line, UI_BLACK);
	ui_draw_text(cx + 16, cy + 34,
		"Its battery RAM goes too. The disks it uses are not touched.",
								UI_GREY);
	if(ui_button(win, cx, cy, win->w - 2 - 2 * bw - 26, by, bw, 24,
							"Cancel", 1)) {
		ui_window_close(win);
		return;
	}
	if(ui_button(win, cx, cy, win->w - 2 - bw - 16, by, bw, 24,
							"Delete", 1)) {
		ui_window_close(win);
		i = g_ed_list_sel;
		if(bookmarks_delete(g_ed_orig, err, sizeof(err)) != 0) {
			ui_message("%s", err);
			return;
		}
#ifdef __APPLE__
		ui_message("%s is in the Trash", g_ed_orig);
#else
		ui_message("%s is in Profiles/Deleted Bookmarks", g_ed_orig);
#endif
		if(bookmarks_count() == 0) {
			ed_new(0);
			return;
		}
		ed_load(i < bookmarks_count() ? i : bookmarks_count() - 1);
	}
}

static void
del_open(void)
{
	snprintf(g_del_win.title, sizeof(g_del_win.title), "Delete Bookmark");
	g_del_win.w = 470;
	g_del_win.h = 120;
	g_del_win.closable = 1;
	g_del_win.modal = 1;
	g_del_win.draw = del_draw;
	ui_window_center(&g_del_win);
	ui_window_open(&g_del_win);
}

/* ---- the window ---- */

static void
picked(const char *path)
{
	if(g_ed_pick >= 0 && g_ed_pick < NPATH && path && path[0]) {
		snprintf(g_ed_path[g_ed_pick], sizeof(g_ed_path[0]), "%s", path);
	}
	g_ed_pick = -1;
}

/* Is the file a path field names missing? A web address never is. Relative paths are taken from
 * the bookmark's own folder, as EmuBuddy does. */
static int
path_missing(int i)
{
	const char	*v = g_ed_path[i];
	char	exp[700], full[1400];

	if(!v[0] || g_ed_paths[i].folder == 2) {
		return 0;
	}
	profile_expand_path(v, exp, sizeof(exp));
	if(exp[0] == '/' || exp[0] == '\\' || (exp[0] && exp[1] == ':')) {
		snprintf(full, sizeof(full), "%s", exp);
	} else {
		snprintf(full, sizeof(full), "%s/%s.data/%s", bookmarks_dir(),
							g_ed_name, exp);
	}
	return !SDL_GetPathInfo(full, NULL);
}

static void
ed_draw(UiWindow *win, int cx, int cy)
{
	static const char	*rows[1000];
	static char		tabs[3][40];
	static const char	*tab_p[3] = { tabs[0], tabs[1], tabs[2] };
	char			title[200];
	int			i, n, y, r, bw = 76, miss[3] = { 0, 0, 0 };
	int			by = ED_H - 34;

	if(!g_ed_centered) {
		g_ed_centered = 1;	/* opened before the first frame */
		ui_window_center(win);
		return;
	}
	/* the list */
	n = bookmarks_count();
	for(i = 0; i < n && i < 1000; i++) {
		rows[i] = bookmarks_name(i);
	}
	r = ui_list(win, cx, cy, 10, 10, LIST_W, by - 20, rows, n,
					&g_ed_list_sel, &g_ed_list_top);
	if(r && g_ed_list_sel >= 0 && strcmp(rows[g_ed_list_sel], g_ed_orig)) {
		ed_request(PA_SELECT, g_ed_list_sel);
	}
	if(ui_button(win, cx, cy, 10, by, 48, 24, "New", 1)) {
		ed_request(PA_NEW, 0);
	}
	if(ui_button(win, cx, cy, 61, by, 48, 24, "Copy", g_ed_orig[0] != 0)) {
		ed_request(PA_COPY, 0);
	}
	if(ui_button(win, cx, cy, 112, by, 48, 24, "Delete",
			g_ed_orig[0] && SDL_strcasecmp(g_ed_orig, bookmarks_active()))) {
		del_open();
	}

	/* name and the pages; a page with a missing file says so */
	ui_draw_text(cx + RX, cy + 11, "Name", UI_BLACK);
	ui_textfield(win, cx, cy, SEG_X, 10, SEG_W, g_ed_name, sizeof(g_ed_name));
	for(i = 0; i < NPATH; i++) {
		if(path_missing(i)) {
			miss[g_ed_paths[i].page] = 1;
		}
	}
	snprintf(tabs[0], sizeof(tabs[0]), "Machine");
	snprintf(tabs[1], sizeof(tabs[1]), miss[1] ? "Drives (!)" : "Drives");
	snprintf(tabs[2], sizeof(tabs[2]), miss[2] ? "Hard Disks (!)" :
								"Hard Disks");
	if(ui_segment(win, cx, cy, RX, 38, ED_W - 2 - RX - 10, 24, tab_p, 3,
							&g_ed_page, 7)) {
		ui_textfield_unfocus();
	}

	y = TOP_Y;
	if(g_ed_page == 0) {
		for(i = 0; i < PROFILE_NCHOICES; i++, y += ROW) {
			const ProfileChoice *c = &g_profile_choices[i];

			ui_draw_text(cx + RX, cy + y + 3, c->title, UI_BLACK);
			ui_segment(win, cx, cy, SEG_X, y, SEG_W, 23,
					(const char **)c->values, c->n,
					&g_ed_sel[i], (1u << c->n) - 1);
		}
		y += 4;
		ui_checkbox(win, cx, cy, SEG_X, y, "Full screen", &g_ed_full);
		ui_checkbox(win, cx, cy, SEG_X + 130, y, "CRT effect", &g_ed_crt);
		ui_checkbox(win, cx, cy, SEG_X + 260, y, "Status bar", &g_ed_bar);
		y += ROW;
		ui_draw_text(cx + RX, cy + y + 1, "Extra options", UI_BLACK);
		ui_textfield(win, cx, cy, SEG_X, y, SEG_W, g_ed_extra,
							sizeof(g_ed_extra));
		y += ROW;
		ui_draw_text(cx + RX, cy + y + 1,
			(!SDL_strcasecmp(g_ed_orig, bookmarks_active()) && g_ed_orig[0]) ?
			"Running now: Switch restarts it with the changes." :
			"Nothing chosen = My Setup's setting is used.", UI_GREY);
	} else {
		for(i = 0; i < NPATH; i++) {
			int x = SEG_X;

			if(g_ed_paths[i].page != g_ed_page) {
				continue;
			}
			ui_draw_text(cx + RX, cy + y + 1, g_ed_paths[i].label,
				path_missing(i) ? RED : UI_BLACK);
			ui_textfield(win, cx, cy, x, y, SEG_W - 60, g_ed_path[i],
							sizeof(g_ed_path[i]));
			x += SEG_W - 56;
			if(g_ed_paths[i].folder != 2 &&
				ui_button(win, cx, cy, x, y - 1, 28, 20, "..", 1)) {
				g_ed_pick = i;
				snprintf(title, sizeof(title), "Choose %s",
							g_ed_paths[i].label);
				if(g_ed_paths[i].folder) {
					ui_folder_browser_open(title, picked);
				} else {
					ui_file_browser_open(title, picked);
				}
			}
			x += 32;
			if(ui_button(win, cx, cy, x, y - 1, 22, 20, "x",
							g_ed_path[i][0])) {
				g_ed_path[i][0] = 0;
			}
			y += ROW + 3;
		}
		ui_draw_text(cx + RX, cy + y + 4, "A red name: the file is not "
				"there.  .. chooses one, x empties it.", UI_GREY);
	}

	/* Revert, Save, Switch */
	if(ui_button(win, cx, cy, ED_W - 2 - 10 - bw, by, bw, 24, "Switch",
							g_ed_name[0] != 0)) {
		if(!ed_dirty() || ed_save() == 0) {
			ui_bookmark_request(g_ed_name);
		}
	}
	if(ui_button(win, cx, cy, ED_W - 2 - 2 * (10 + bw), by, bw, 24, "Save",
								ed_dirty())) {
		ed_save();
	}
	if(ui_button(win, cx, cy, ED_W - 2 - 3 * (10 + bw), by, bw, 24, "Revert",
					g_ed_orig[0] && ed_dirty())) {
		ed_load(bookmarks_find(g_ed_orig));
	}
}

static void
ed_on_close(UiWindow *win)
{
	if(!g_ed_closing && ed_dirty_closed()) {
		ui_window_open(win);		/* ask first */
		ed_request(PA_CLOSE, 0);
	}
}

void
ui_bmedit_open(const char *name)
{
	int	i;

	if(g_ed_win.open) {
		return;
	}
	snprintf(g_ed_win.title, sizeof(g_ed_win.title), "Bookmarks");
	g_ed_win.w = ED_W;
	g_ed_win.h = ED_H + UI_TITLE_H;
	g_ed_win.closable = 1;
	g_ed_win.modal = 0;
	g_ed_win.draw = ed_draw;
	g_ed_win.on_close = ed_on_close;
	bookmarks_scan();
	i = bookmarks_find(name ? name : bookmarks_active());
	if(i < 0 && bookmarks_count() > 0) {
		i = 0;
	}
	ui_window_center(&g_ed_win);
	ui_window_open(&g_ed_win);
	g_ed_centered = 0;
	if(i >= 0) {
		ed_load(i);
	} else {
		ed_new(0);
	}
}

int
ui_bmedit_is_open(void)
{
	return g_ed_win.open;
}
