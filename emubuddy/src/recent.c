/* EmuBuddy recent setups (docs/BOOKMARKS_PLAN.md section 7).
 *
 * Recent/recent.txt holds up to 10 lines "time<TAB>kind<TAB>ref", newest
 * first: kind M = My Setup, B = a bookmark (ref = its name), S = an unsaved
 * setup (ref = file base: Recent/<base>.emubuddy-profile and <base>.data/).
 *
 * Unsaved setups come from two places:
 *  - a run started with options that was not a bookmark (a disk opened from
 *    the Finder, a script): kept when it ends;
 *  - My Setup: its state when it started is kept in ".pending" and becomes
 *    "Setup of <date>" if the machine (ROM, RAM, slots, disks) changed. */
#include "recent.h"
#include "bookmarks.h"
#include "profile.h"
#include "cli.h"
#include "ui.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define RECENT_MAX	10

typedef struct {
	long	t;
	int	kind;
	char	ref[200];
	char	name[200];
	char	detail[300];
	char	when[40];
} Entry;

static char	g_dir[1200];
static Entry	g_e[RECENT_MAX + 2];
static int	g_n;
static int	g_kind;			/* what runs now */
static char	g_ref[200];
static char	g_next_ref[200];	/* the setup a switch goes to */
static int	g_started;
static int	g_fresh;		/* g_e has names and details */
static Uint64	g_fresh_at;

extern int	g_config_session_only, g_config_bookmark;

const char *
recent_dir(void)
{
	char	*pref, *slash;
	size_t	n;

	if(g_dir[0]) {
		return g_dir;
	}
	if(getenv("EMUBUDDY_PROFILES") && getenv("EMUBUDDY_PROFILES")[0]) {
		/* next to the test folder: <parent>/Recent */
		snprintf(g_dir, sizeof(g_dir), "%s", bookmarks_dir());
		slash = strrchr(g_dir, '/');
		if(strrchr(g_dir, '\\') && (!slash || strrchr(g_dir, '\\') > slash)) {
			slash = strrchr(g_dir, '\\');
		}
		if(slash) {
			snprintf(slash + 1, sizeof(g_dir) - (size_t)(slash + 1 - g_dir),
								"Recent");
		} else {
			snprintf(g_dir, sizeof(g_dir), "Recent");
		}
	} else {
		pref = SDL_GetPrefPath("EmuBuddy", "Recent");
		snprintf(g_dir, sizeof(g_dir), "%s", pref ? pref : "./Recent/");
		SDL_free(pref);
	}
	n = strlen(g_dir);
	if(n > 1 && (g_dir[n - 1] == '/' || g_dir[n - 1] == '\\')) {
		g_dir[n - 1] = 0;
	}
	return g_dir;
}

static void
setup_paths(const char *base, char *prof, int pn, char *data, int dn)
{
	if(prof) {
		snprintf(prof, (size_t)pn, "%s/%s.emubuddy-profile", recent_dir(),
								base);
	}
	if(data) {
		snprintf(data, (size_t)dn, "%s/%s.data", recent_dir(), base);
	}
}

/* Delete a folder and the files in it (no subfolders are made in one). */
static void
remove_dir(const char *dir)
{
	char	**g, path[1500];
	int	n = 0, i;

	g = SDL_GlobDirectory(dir, "*", 0, &n);
	for(i = 0; g && i < n; i++) {
		snprintf(path, sizeof(path), "%s/%s", dir, g[i]);
		SDL_RemovePath(path);
	}
	SDL_free(g);
	SDL_RemovePath(dir);
}

static void
remove_setup(const char *base)
{
	char	prof[1400], data[1400];

	setup_paths(base, prof, sizeof(prof), data, sizeof(data));
	SDL_RemovePath(prof);
	remove_dir(data);
}

/* ---- the list file ---- */

static void
list_read(void)
{
	char	path[1300], *text, *line, *next;
	size_t	len;

	g_n = 0;
	g_fresh = 0;
	snprintf(path, sizeof(path), "%s/recent.txt", recent_dir());
	text = SDL_LoadFile(path, &len);
	for(line = text; line && *line && g_n < RECENT_MAX; line = next) {
		char	*t1, *t2;

		next = strchr(line, '\n');
		if(next) {
			*next++ = 0;
		}
		t1 = strchr(line, '\t');
		t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
		if(!t2 || (t1[1] != 'M' && t1[1] != 'B' && t1[1] != 'S')) {
			continue;
		}
		g_e[g_n].t = atol(line);
		g_e[g_n].kind = t1[1];
		snprintf(g_e[g_n].ref, sizeof(g_e[g_n].ref), "%s", t2 + 1);
		g_n++;
	}
	SDL_free(text);
}

static int
by_time(const void *a, const void *b)
{
	const Entry	*x = a, *y = b;

	return (y->t > x->t) - (y->t < x->t);
}

static void
list_write(void)
{
	char	path[1300], buf[RECENT_MAX * 260], *p = buf;
	int	i;

	qsort(g_e, (size_t)g_n, sizeof(g_e[0]), by_time);
	while(g_n > RECENT_MAX) {	/* the oldest leaves the list */
		g_n--;
		if(g_e[g_n].kind == RECENT_SETUP) {
			remove_setup(g_e[g_n].ref);	/* an automatic copy */
		}
	}
	for(i = 0; i < g_n; i++) {
		p += snprintf(p, sizeof(buf) - (size_t)(p - buf), "%ld\t%c\t%s\n",
					g_e[i].t, g_e[i].kind, g_e[i].ref);
	}
	SDL_CreateDirectory(recent_dir());
	snprintf(path, sizeof(path), "%s/recent.txt", recent_dir());
	SDL_SaveFile(path, buf, (size_t)(p - buf));
}

/* Put kind/ref on top at time t (an entry that is there moves); a later
 * note is always newer, even within the same second. */
static void
list_note(int kind, const char *ref_in, long t)
{
	char	ref[200];
	int	i, k;

	snprintf(ref, sizeof(ref), "%s", ref_in);	/* may point into g_e */
	list_read();
	for(i = 0; i < g_n; i++) {
		if(g_e[i].kind == kind && !strcmp(g_e[i].ref, ref)) {
			break;
		}
	}
	for(k = 0; k < g_n; k++) {
		if(k != i && g_e[k].t >= t) {
			t = g_e[k].t + 1;
		}
	}
	if(i == g_n) {
		g_n++;
	}
	g_e[i].t = t;
	g_e[i].kind = kind;
	snprintf(g_e[i].ref, sizeof(g_e[i].ref), "%s", ref);
	list_write();
}

/* ---- comparing machines ---- */

static const char *g_sig_keys[] = { "rom", "ramsize", "sl1", "sl2", "sl3",
	"sl4", "sl7", "mbspeech", "fujinet", "hsscsirom", "flop1", "flop2",
	"flop3", "flop4", "hard1", "hard2", "hard3", "hard4", "hard5", "hard6",
	"hard7", "pcflop1", "cogs1", "cogs2", "cogs3", "cogs4", "cogs5",
	"cogs6", "cogs7", "cogs8", "share", NULL };

static int
same_machine(const Profile *a, const Profile *b)
{
	int	k;

	for(k = 0; g_sig_keys[k]; k++) {
		if(strcmp(profile_get(a, g_sig_keys[k]),
					profile_get(b, g_sig_keys[k]))) {
			return 0;
		}
	}
	return 1;
}

/* The unsaved setup in the list that is the same machine as p, or NULL. */
static const char *
same_setup(const Profile *p, const char *except)
{
	static Profile	q;
	char		prof[1400];
	int		i;

	list_read();
	for(i = 0; i < g_n; i++) {
		if(g_e[i].kind != RECENT_SETUP || !strcmp(g_e[i].ref, except)) {
			continue;
		}
		setup_paths(g_e[i].ref, prof, sizeof(prof), NULL, 0);
		if(profile_load(&q, prof) == 0 && same_machine(p, &q)) {
			return g_e[i].ref;
		}
	}
	return NULL;
}

static void
setup_title(long t, char *out, int n)
{
	time_t		tt = (time_t)t;
	struct tm	*tm = localtime(&tt);

	if(tm) {
		strftime(out, (size_t)n, "Setup of %d %b %H:%M", tm);
		if(out[9] == '0') {		/* "Setup of 08 Dec" -> "8 Dec" */
			memmove(out + 9, out + 10, strlen(out + 10) + 1);
		}
	} else {
		snprintf(out, (size_t)n, "Setup");
	}
}

/* A file base no setup has: setup-<t>, or setup-<t>-2 ... */
static void
unique_base(long t, char *out, int n)
{
	char	prof[1400], data[1400];
	int	k;

	snprintf(out, (size_t)n, "setup-%ld", t);
	for(k = 2; k < 1000; k++) {
		setup_paths(out, prof, sizeof(prof), data, sizeof(data));
		if(!SDL_GetPathInfo(prof, NULL) && !SDL_GetPathInfo(data, NULL)) {
			return;
		}
		snprintf(out, (size_t)n, "setup-%ld-%d", t, k);
	}
}

/* A title no other unsaved setup in the list has ("... (2)"). */
static void
unique_title(char *title, int n, const char *except)
{
	static Profile	q;
	char		prof[1400], base[100];
	int		i, k, taken;

	snprintf(base, sizeof(base), "%s", title);
	for(k = 2; k < 100; k++) {
		taken = 0;
		list_read();
		for(i = 0; i < g_n && !taken; i++) {
			if(g_e[i].kind != RECENT_SETUP ||
					!strcmp(g_e[i].ref, except)) {
				continue;
			}
			setup_paths(g_e[i].ref, prof, sizeof(prof), NULL, 0);
			taken = profile_load(&q, prof) == 0 &&
					!strcmp(profile_name(&q), title);
		}
		if(!taken) {
			return;
		}
		snprintf(title, (size_t)n, "%s (%d)", base, k);
	}
}

/* Keep the running machine as unsaved setup base, taken at time t. */
static void
write_setup(const char *base, long t)
{
	static Profile	p;
	char		prof[1400], data[1400], cfg[1500], title[80], tv[32];

	setup_paths(base, prof, sizeof(prof), data, sizeof(data));
	SDL_CreateDirectory(recent_dir());
	SDL_CreateDirectory(data);
	profile_init(&p);
	setup_title(t, title, sizeof(title));
	unique_title(title, sizeof(title), base);
	profile_set(&p, "name", title);
	snprintf(tv, sizeof(tv), "%ld", t);
	profile_set(&p, "taken", tv);
	bookmarks_build_current(&p);
	profile_save(&p, prof);
	snprintf(cfg, sizeof(cfg), "%s/emubuddy.config", data);
	bookmarks_write_config(cfg);
}

/* ---- what runs ---- */

static void
mysetup_profile_write(void)
{
	static Profile	p;
	char		prof[1400];

	setup_paths("My Setup", prof, sizeof(prof), NULL, 0);
	profile_init(&p);
	profile_set(&p, "name", "My Setup");
	bookmarks_build_current(&p);
	SDL_CreateDirectory(recent_dir());
	profile_save(&p, prof);
}

void
recent_enter(void)
{
	long	now = (long)time(NULL);

	if(!g_started) {
		return;
	}
	if(bookmarks_active_recent()[0]) {
		g_kind = RECENT_SETUP;
		snprintf(g_ref, sizeof(g_ref), "%s", g_next_ref);	/* switched */
		list_note(RECENT_SETUP, g_ref, now);
	} else if(bookmarks_active()[0]) {
		g_kind = RECENT_BOOKMARK;
		snprintf(g_ref, sizeof(g_ref), "%s", bookmarks_active());
		list_note(RECENT_BOOKMARK, g_ref, now);
	} else if(g_config_session_only && !g_config_bookmark) {
		g_kind = 'U';			/* kept when it ends */
		g_ref[0] = 0;
	} else {
		g_kind = RECENT_MYSETUP;
		snprintf(g_ref, sizeof(g_ref), "-");
		list_note(RECENT_MYSETUP, "-", now);
		write_setup(".pending", now);	/* how it is now */
		mysetup_profile_write();
	}
}

void
recent_leave(void)
{
	static Profile	cur, pend;
	char		prof[1400], from[1400], to[1400], base[64], same_ref[200];
	char		title[100];
	const char	*same;
	long		now = (long)time(NULL), t;

	if(!g_started) {
		return;
	}
	profile_init(&cur);
	bookmarks_build_current(&cur);
	if(g_kind == RECENT_MYSETUP) {
		mysetup_profile_write();
		setup_paths(".pending", prof, sizeof(prof), NULL, 0);
		if(profile_load(&pend, prof) != 0) {
			list_note(RECENT_MYSETUP, "-", now);
			return;
		}
		if(same_machine(&cur, &pend)) {
			remove_setup(".pending");	/* not changed */
			list_note(RECENT_MYSETUP, "-", now);
			return;
		}
		same = same_setup(&pend, "");
		if(same) {			/* that machine is in the list */
			snprintf(same_ref, sizeof(same_ref), "%s", same);
			remove_setup(".pending");
			list_note(RECENT_SETUP, same_ref, now);
			list_note(RECENT_MYSETUP, "-", now);	/* above it */
			return;
		}
		/* My Setup changed: its old state becomes an unsaved setup */
		t = atol(profile_get(&pend, "taken"));
		unique_base(t ? t : now, base, sizeof(base));
		snprintf(title, sizeof(title), "%s", profile_name(&pend));
		unique_title(title, sizeof(title), ".pending");
		if(strcmp(title, profile_name(&pend))) {
			profile_set(&pend, "name", title);
			profile_save(&pend, prof);
		}
		setup_paths(".pending", NULL, 0, from, sizeof(from));
		setup_paths(base, NULL, 0, to, sizeof(to));
		if(SDL_GetPathInfo(from, NULL) && !SDL_RenamePath(from, to)) {
			remove_setup(".pending");	/* can't keep it */
			list_note(RECENT_MYSETUP, "-", now);
			return;
		}
		setup_paths(".pending", from, sizeof(from), NULL, 0);
		setup_paths(base, to, sizeof(to), NULL, 0);
		if(!SDL_RenamePath(from, to)) {
			remove_setup(base);
			remove_setup(".pending");
			list_note(RECENT_MYSETUP, "-", now);
			return;
		}
		list_note(RECENT_SETUP, base, now);
		list_note(RECENT_MYSETUP, "-", now);	/* My Setup above it */
		printf("recent: kept %s\n", base);
	} else if(g_kind == 'U') {
		same = same_setup(&cur, "");
		if(same) {
			snprintf(same_ref, sizeof(same_ref), "%s", same);
			list_note(RECENT_SETUP, same_ref, now);
			return;
		}
		unique_base(now, base, sizeof(base));
		write_setup(base, now);
		list_note(RECENT_SETUP, base, now);
		printf("recent: kept %s\n", base);
	} else if(g_kind == RECENT_BOOKMARK) {
		list_note(RECENT_BOOKMARK, g_ref, now);	/* used until now */
	} else if(g_kind == RECENT_SETUP) {
		static Profile	p;

		/* its file follows what was changed by hand */
		setup_paths(g_ref, prof, sizeof(prof), NULL, 0);
		if(profile_load(&p, prof) == 0) {
			bookmarks_build_current(&p);
			profile_save(&p, prof);
		}
		list_note(RECENT_SETUP, g_ref, now);
	}
}

void
recent_start(void)
{
	const char	*vd = getenv("SDL_VIDEODRIVER");

	/* a headless test run keeps nothing unless it has its own folder */
	if(vd && !strcmp(vd, "dummy") && !(getenv("EMUBUDDY_PROFILES") &&
					getenv("EMUBUDDY_PROFILES")[0])) {
		return;
	}
	g_started = 1;
	recent_enter();
}

void
recent_rename_bookmark(const char *oldname, const char *newname)
{
	int	i;

	list_read();
	for(i = 0; i < g_n; i++) {
		if(g_e[i].kind == RECENT_BOOKMARK && !SDL_strcasecmp(g_e[i].ref, oldname)) {
			snprintf(g_e[i].ref, sizeof(g_e[i].ref), "%s", newname);
		}
	}
	list_write();
	if(g_kind == RECENT_BOOKMARK && !SDL_strcasecmp(g_ref, oldname)) {
		snprintf(g_ref, sizeof(g_ref), "%s", newname);
	}
}

/* ---- the list for the chooser ---- */

static void
detail_for(const Profile *p, char *out, int n)
{
	const char	*rom = profile_get(p, "rom"), *v, *disk = NULL;
	const char	*cards[6];
	int		nc = 0, k, len;
	static const char *dkeys[] = { "hard1", "flop3", "flop1", "cdrom", NULL };

	rom = rom[0] ? (strrchr(rom, '/') ? strrchr(rom, '/') + 1 : rom) : "";
	if((v = profile_get(p, "sl3"))[0] && strcmp(v, "none")) {
		cards[nc++] = !strcmp(v, "uthernet2") ? "Uthernet II" :
			!strcmp(v, "secondsight") ? "Second Sight" :
			!strcmp(v, "ceyes2") ? "CE/2" : !strcmp(v, "ceyesgs") ?
			"CE GS" : !strcmp(v, "voc") ? "Overlay" : v;
	}
	if((v = profile_get(p, "sl4"))[0] && strcmp(v, "none")) {
		cards[nc++] = !strcmp(v, "mockingboard") ? "Mockingboard" :
			!strcmp(v, "phasor") ? "Phasor" : !strcmp(v, "uthernet2") ?
			"Uthernet II" : !strcmp(v, "pctransporter") ?
			"PC Transporter" : !strcmp(v, "cogs") ? "CoGS" : v;
	}
	if(!strcmp(profile_get(p, "sl7"), "hsscsi")) {
		cards[nc++] = "HS SCSI";
	}
	if(!strcmp(profile_get(p, "sl2"), "fujinet")) {
		cards[nc++] = "FujiNet";
	}
	for(k = 0; dkeys[k] && !disk; k++) {
		if((v = profile_get(p, dkeys[k]))[0]) {
			disk = strrchr(v, '/') ? strrchr(v, '/') + 1 : v;
		}
	}
	len = snprintf(out, (size_t)n, "%s%s%s", rom, rom[0] ? " - " : "",
						profile_get(p, "ramsize"));
	for(k = 0; k < nc && len < n; k++) {
		len += snprintf(out + len, (size_t)(n - len), " - %s", cards[k]);
	}
	if(disk && len < n) {
		snprintf(out + len, (size_t)(n - len), " - %s", disk);
	}
}

static void
when_for(long t, char *out, int n)
{
	time_t		tt = (time_t)t, now = time(NULL);
	struct tm	a, b, *tm;

	tm = localtime(&now);
	if(!tm) {
		out[0] = 0;
		return;
	}
	b = *tm;
	tm = localtime(&tt);
	if(!tm) {
		out[0] = 0;
		return;
	}
	a = *tm;
	if(a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) {
		strftime(out, (size_t)n, "today %H:%M", &a);
	} else if(a.tm_year == b.tm_year && a.tm_yday + 1 == b.tm_yday) {
		strftime(out, (size_t)n, "yesterday", &a);
	} else {
		strftime(out, (size_t)n, "%d %b", &a);
		if(out[0] == '0') {
			memmove(out, out + 1, strlen(out));
		}
	}
}

int
recent_count(void)
{
	static Profile	p;
	char		prof[1400];
	int		i, k = 0, ok, gone = 0;

	/* drawn every frame: the files are read again once a second */
	if(g_fresh && SDL_GetTicks() - g_fresh_at < 1000) {
		return g_n;
	}
	list_read();
	bookmarks_scan();
	for(i = 0; i < g_n; i++) {
		Entry	*e = &g_e[i];

		ok = 0;
		if(e->kind == RECENT_BOOKMARK) {
			int b = bookmarks_find(e->ref);

			if(b >= 0 && profile_load(&p, bookmarks_path(b)) == 0) {
				snprintf(e->name, sizeof(e->name), "%s", e->ref);
				ok = 1;
			}
		} else {
			setup_paths(e->kind == RECENT_MYSETUP ? "My Setup" : e->ref,
						prof, sizeof(prof), NULL, 0);
			if(profile_load(&p, prof) == 0) {
				snprintf(e->name, sizeof(e->name), "%s",
							profile_name(&p));
				ok = 1;
			} else if(e->kind == RECENT_MYSETUP) {
				profile_init(&p);
				snprintf(e->name, sizeof(e->name), "My Setup");
				ok = 1;
			}
		}
		if(!ok) {
			gone++;
			continue;	/* gone (a deleted bookmark): left out */
		}
		if(e->kind == RECENT_MYSETUP) {
			snprintf(e->name, sizeof(e->name), "My Setup");
		}
		detail_for(&p, e->detail, sizeof(e->detail));
		when_for(e->t, e->when, sizeof(e->when));
		g_e[k++] = *e;
	}
	if(gone) {		/* the list file forgets them (frees places) */
		g_n = k;
		list_write();
	}
	for(i = 0; i < k && g_e[i].kind != RECENT_MYSETUP; i++) {
	}
	if(i == k && k < RECENT_MAX + 2) {	/* My Setup is always there */
		Entry	*e = &g_e[k++];

		memset(e, 0, sizeof(*e));
		e->kind = RECENT_MYSETUP;
		snprintf(e->ref, sizeof(e->ref), "-");
		snprintf(e->name, sizeof(e->name), "My Setup");
		setup_paths("My Setup", prof, sizeof(prof), NULL, 0);
		if(profile_load(&p, prof) == 0) {
			detail_for(&p, e->detail, sizeof(e->detail));
		} else {
			snprintf(e->detail, sizeof(e->detail), "your normal setup");
		}
	}
	g_n = k;
	g_fresh = 1;
	g_fresh_at = SDL_GetTicks();
	return g_n;
}

int
recent_kind(int i)
{
	return (i >= 0 && i < g_n) ? g_e[i].kind : 0;
}

const char *
recent_name(int i)
{
	return (i >= 0 && i < g_n) ? g_e[i].name : "";
}

const char *
recent_when(int i)
{
	return (i >= 0 && i < g_n) ? g_e[i].when : "";
}

const char *
recent_detail(int i)
{
	return (i >= 0 && i < g_n) ? g_e[i].detail : "";
}

static int
switch_setup(const char *base_in, const char *name_in)
{
	char	prof[1400], data[1400], base[200], name[200];
	int	r;

	/* copies: leaving the running machine rereads and sorts g_e */
	snprintf(base, sizeof(base), "%s", base_in);
	snprintf(name, sizeof(name), "%s", name_in);
	setup_paths(base, prof, sizeof(prof), data, sizeof(data));
	snprintf(g_next_ref, sizeof(g_next_ref), "%s", base);
	r = bookmarks_switch_recent(prof, name, data);
	g_next_ref[0] = 0;
	return r;
}

int
recent_switch_index(int i)
{
	if(i < 0 || i >= g_n) {
		return -1;
	}
	switch(g_e[i].kind) {
	case RECENT_MYSETUP:
		return bookmarks_switch(-1);
	case RECENT_BOOKMARK: {
		char	ref[200];

		snprintf(ref, sizeof(ref), "%s", g_e[i].ref);
		return bookmarks_switch_name(ref);
	}
	}
	return switch_setup(g_e[i].ref, g_e[i].name);
}

const char *
recent_ref(int i)
{
	return (i >= 0 && i < g_n) ? g_e[i].ref : "";
}

const char *
recent_name_of(const char *ref)
{
	int	i, n = recent_count();

	for(i = 0; i < n; i++) {
		if(g_e[i].kind == RECENT_SETUP && !strcmp(g_e[i].ref, ref)) {
			return g_e[i].name;
		}
	}
	return ref;
}

int
recent_switch(const char *ref)
{
	int	i, n = recent_count();

	for(i = 0; i < n; i++) {
		if(g_e[i].kind == RECENT_SETUP && !strcmp(g_e[i].ref, ref)) {
			return switch_setup(g_e[i].ref, g_e[i].name);
		}
	}
	ui_message("That setup is not in the recent list any more");
	return -1;
}

int
recent_save_as_bookmark(int i, const char *name, char *err, int errsize)
{
	static Profile	p;
	char		prof[1400], data[1400], to[1300], todata[1300];
	char		base[200];

	if(i < 0 || i >= g_n || g_e[i].kind != RECENT_SETUP) {
		snprintf(err, (size_t)errsize, "not an unsaved setup");
		return -1;
	}
	if(g_kind == RECENT_SETUP && !strcmp(g_ref, g_e[i].ref)) {
		snprintf(err, (size_t)errsize, "it is running - use Save Current "
					"Setup as Bookmark");
		return -1;
	}
	if(bookmarks_name_problem(name)) {
		snprintf(err, (size_t)errsize, "%s", bookmarks_name_problem(name));
		return -1;
	}
	bookmarks_file_for(name, to, sizeof(to));
	snprintf(todata, sizeof(todata), "%s/%s.data", bookmarks_dir(), name);
	if(SDL_GetPathInfo(to, NULL) || bookmarks_find(name) >= 0) {
		snprintf(err, (size_t)errsize, "there is a bookmark called %s",
								name);
		return -1;
	}
	if(SDL_GetPathInfo(todata, NULL)) {
		snprintf(err, (size_t)errsize, "a folder %s.data is left in the "
				"bookmarks folder; move it away first", name);
		return -1;
	}
	snprintf(base, sizeof(base), "%s", g_e[i].ref);
	setup_paths(base, prof, sizeof(prof), data, sizeof(data));
	if(profile_load(&p, prof) != 0) {
		snprintf(err, (size_t)errsize, "can't read %s", prof);
		return -1;
	}
	profile_set(&p, "name", name);
	profile_set(&p, "taken", "");
	SDL_CreateDirectory(bookmarks_dir());
	if(SDL_GetPathInfo(data, NULL) && !SDL_RenamePath(data, todata)) {
		snprintf(err, (size_t)errsize, "can't move %s", data);
		return -1;
	}
	if(profile_save(&p, to) != 0) {
		SDL_RenamePath(todata, data);
		snprintf(err, (size_t)errsize, "can't write %s", to);
		return -1;
	}
	SDL_RemovePath(prof);
	list_read();
	for(i = 0; i < g_n; i++) {	/* the entry is the bookmark now */
		if(g_e[i].kind == RECENT_SETUP && !strcmp(g_e[i].ref, base)) {
			g_e[i].kind = RECENT_BOOKMARK;
			snprintf(g_e[i].ref, sizeof(g_e[i].ref), "%s", name);
		}
	}
	list_write();
	bookmarks_scan();
	printf("recent: %s is bookmark %s\n", base, name);
	return 0;
}
