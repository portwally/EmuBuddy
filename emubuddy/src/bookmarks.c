/* EmuBuddy bookmarks: see bookmarks.h and docs/BOOKMARKS_PLAN.md. The file
 * format and the command line come from the Launcher's profile.c, built into
 * EmuBuddy too, so both read a bookmark the same way. Files are looked at
 * with SDL's calls, which take UTF-8 paths on every system. */
#include "defc.h"
#include "bookmarks.h"
#include "recent.h"
#include "profile.h"
#include "cli.h"
#include "ui.h"
#include "uthernet2.h"
#include <SDL3/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BM_MAX	256

typedef struct {
	char	name[200];
	char	path[1100];
} Bookmark;

static Bookmark	g_bm[BM_MAX];
static int	g_nbm;
static char	g_bm_dir[1100];
static char	g_active[200];		/* the running bookmark ("" = My Setup) */
static int	g_active_recent;	/* g_active is a setup from Recent/ */

extern int	g_cfg_skip_disk_lines, g_cfg_no_rom_reload;	/* config.c */
extern int	g_window_scale, g_pctransporter_slot;
extern int	g_slot7_scsi, g_uthernet2_slot, g_secondsight, g_voc_enable;
extern int	g_ceyes2_slot, g_ceyesgs_slot, g_slot4_mockingboard;
extern int	g_fujinet_slot, g_serial_cfg[2], g_limit_speed, g_zip_speed_mhz;
extern int	g_rom_version, g_config_kegs_update_needed;
extern word32	g_mem_size_exp;
extern byte	g_bram[2][256];
extern char	g_config_kegs_name[];
extern char	*g_bridge_root;
void	config_slot4_cards(void);	/* config.c */
#include "cogs.h"
void	ui_auto_share(void);
void	ui_auto_bridge(void);
void	sdl_switch_window(int old_scale);
void	sdl_retitle(void);

static int
is_abs(const char *p)
{
	return p[0] == '/' || p[0] == '\\' || (p[0] && p[1] == ':');
}

const char *
bookmarks_dir(void)
{
	const char	*e;
	char		*pref, tmp[1100];
	size_t		n;

	if(g_bm_dir[0]) {
		return g_bm_dir;
	}
	e = getenv("EMUBUDDY_PROFILES");
	if(e && e[0]) {
		if(is_abs(e) || !emubuddy_cli_start_dir()[0]) {
			snprintf(g_bm_dir, sizeof(g_bm_dir), "%s", e);
		} else {	/* relative: to where EmuBuddy was started */
			snprintf(tmp, sizeof(tmp), "%s/%s",
						emubuddy_cli_start_dir(), e);
			snprintf(g_bm_dir, sizeof(g_bm_dir), "%s", tmp);
		}
	} else {
		pref = SDL_GetPrefPath("EmuBuddy", "Profiles");
		snprintf(g_bm_dir, sizeof(g_bm_dir), "%s", pref ? pref : "./Profiles/");
		SDL_free(pref);
	}
	n = strlen(g_bm_dir);
	if(n > 1 && (g_bm_dir[n - 1] == '/' || g_bm_dir[n - 1] == '\\')) {
		g_bm_dir[n - 1] = 0;
	}
	return g_bm_dir;
}

static int
bm_cmp(const void *a, const void *b)
{
	return SDL_strcasecmp(((const Bookmark *)a)->name,
				((const Bookmark *)b)->name);
}

int
bookmarks_scan(void)
{
	static Profile	p;		/* large: not on the stack */
	char		**g;
	int		count = 0, i;

	g_nbm = 0;
	g = SDL_GlobDirectory(bookmarks_dir(), "*.emubuddy-profile",
					SDL_GLOB_CASEINSENSITIVE, &count);
	for(i = 0; g && i < count && g_nbm < BM_MAX; i++) {
		Bookmark	*b = &g_bm[g_nbm];

		snprintf(b->path, sizeof(b->path), "%s/%s", bookmarks_dir(), g[i]);
		if(profile_load(&p, b->path) != 0) {
			continue;
		}
		snprintf(b->name, sizeof(b->name), "%s", profile_name(&p));
		g_nbm++;
	}
	SDL_free(g);
	qsort(g_bm, (size_t)g_nbm, sizeof(g_bm[0]), bm_cmp);
	return g_nbm;
}

int
bookmarks_count(void)
{
	return g_nbm;
}

const char *
bookmarks_name(int i)
{
	return (i >= 0 && i < g_nbm) ? g_bm[i].name : "";
}

const char *
bookmarks_path(int i)
{
	return (i >= 0 && i < g_nbm) ? g_bm[i].path : "";
}

void
bookmarks_data_dir(int i, char *out, int outsize)
{
	/* the Launcher names the folder after the profile's name */
	snprintf(out, (size_t)outsize, "%s/%s.data", bookmarks_dir(),
							bookmarks_name(i));
}

int
bookmarks_args(int i, const char *exe, char *buf, int bufsize, char **argv,
			int maxargs, char *err, int errsize)
{
	static Profile	p;
	char		data[1300];

	if(i < 0 || i >= g_nbm || profile_load(&p, g_bm[i].path) != 0) {
		snprintf(err, (size_t)errsize, "can't read the bookmark");
		return -1;
	}
	bookmarks_data_dir(i, data, sizeof(data));
	return profile_build_args(&p, exe, data, buf, bufsize, argv, maxargs,
							err, errsize);
}

void
bookmarks_log(void)
{
	static char	buf[16384], line[20000];
	char		*argv[PROFILE_MAX_ARGS], err[300];
	const char	*e = getenv("EMUBUDDY_BOOKMARKS_LOG");
	int		i, n;

	/* called once at start: a Launcher run is already on a bookmark (with
	 * -profile but no -cfg it uses My Setup's file, so it is My Setup) */
	snprintf(g_active, sizeof(g_active), "%s",
			g_config_bookmark ? emubuddy_cli_profile() : "");
	bookmarks_scan();
	if(!e || !e[0]) {
		return;
	}
	n = bookmarks_count();
	printf("bookmarks: %d in %s\n", n, bookmarks_dir());
	for(i = 0; i < n; i++) {
		int	argc = bookmarks_args(i, "EmuBuddy", buf, sizeof(buf), argv,
					PROFILE_MAX_ARGS, err, sizeof(err));

		if(argc < 0) {
			printf("bookmark %s: %s\n", bookmarks_name(i), err);
			continue;
		}
		profile_cmdline(argv, argc, line, sizeof(line));
		printf("bookmark %s: %s\n", bookmarks_name(i), line);
	}
	fflush(stdout);
}

/* ------------------------------------------------------------------ */
/* Switching (docs/BOOKMARKS_PLAN.md section 4) */

const char *
bookmarks_active(void)
{
	return g_active_recent ? "" : g_active;
}

const char *
bookmarks_active_recent(void)
{
	return g_active_recent ? g_active : "";
}

int
bookmarks_find(const char *name)
{
	int	i;

	for(i = 0; i < g_nbm; i++) {
		if(!SDL_strcasecmp(g_bm[i].name, name)) {
			return i;
		}
	}
	return -1;
}

static int
bm_exists(const char *path, int want_dir)
{
	SDL_PathInfo	info;

	if(!SDL_GetPathInfo(path, &info)) {
		return 0;
	}
	return want_dir ? info.type == SDL_PATHTYPE_DIRECTORY :
				info.type != SDL_PATHTYPE_NONE;
}

/* The first file or folder bookmark i names that is not there ("" = all
 * there). A relative path is taken from the bookmark's own folder, where
 * EmuBuddy reads its settings (and so opens its disks). */
static const char *
bm_missing(const char *ppath, const char *data)
{
	static const char *keys[] = { "rom", "rompath", "flop1", "flop2",
		"flop3", "flop4", "hard1", "hard2", "hard3", "hard4", "hard5",
		"hard6", "hard7", "cdrom", "pcflop1", "hsscsirom", "share",
		"bridge", NULL };
	static Profile	p;
	static char	path[1100], full[1300];
	const char	*v;
	int		k;

	if(profile_load(&p, ppath) != 0) {
		return ppath;
	}
	for(k = 0; keys[k]; k++) {
		v = profile_get(&p, keys[k]);
		if(!v[0] || !SDL_strcasecmp(v, "none")) {
			continue;
		}
		profile_expand_path(v, path, sizeof(path));
		if(is_abs(path)) {
			snprintf(full, sizeof(full), "%s", path);
		} else {
			snprintf(full, sizeof(full), "%s/%s", data, path);
		}
		if(!bm_exists(full, !strcmp(keys[k], "rompath"))) {
			return path;
		}
	}
	return "";
}

static void
bm_msg(const char *name, const char *what)
{
	ui_message("%s: %s", name, what);
	printf("bookmarks: %s: %s\n", name, what);
}

/* KEGS options handled by the core's own parser at start; in a bookmark's
 * extra options they do nothing on a switch. 1 = takes a value. */
static int
bm_core_only(const char *o, int *takes_value)
{
	static const char *flags[] = { "-badrd", "-noignbadacc", "-noignhalt",
		"-24", "-16", "-15", "-noshm", "-joystick", "-dhr140", "-bw",
		"-logpc", NULL };
	static const char *valued[] = { "-skip", "-audio", "-arate", "-v",
		"-display", NULL };
	int	k;

	for(k = 0; flags[k]; k++) {
		if(!strcmp(o, flags[k])) {
			*takes_value = 0;
			return 1;
		}
	}
	for(k = 0; valued[k]; k++) {
		if(!strcmp(o, valued[k])) {
			*takes_value = 1;
			return 1;
		}
	}
	return !strncmp(o, "-NS", 3) ? (*takes_value = 0, 1) : 0;
}

/* Switch to the profile at ppath with its folder data, shown as name
 * (ppath NULL = My Setup). recent: it is a setup kept in Recent/. */
static int
bm_switch_profile(const char *ppath, const char *name, const char *data,
								int recent)
{
	static char	buf[16384];
	static char	*my_argv[2] = { "EmuBuddy", NULL };
	static Profile	p;
	char		*argv[PROFILE_MAX_ARGS + 1], **av, err[1300];
	char		cfg[1400];
	const char	*miss;
	SDL_IOStream	*io;
	int		argc = 0, ac, k, tv, old_scale, i = ppath ? 0 : -1;
	int		made_data = 0, had_cfg = 0;

	/* 1. check everything first: a failed switch changes nothing */
	if(i >= 0) {
		if(profile_load(&p, ppath) != 0) {
			bm_msg(name, "can't read it");
			return -1;
		}
		argc = profile_build_args(&p, "EmuBuddy", data, buf, sizeof(buf),
				argv, PROFILE_MAX_ARGS, err, sizeof(err));
		if(argc < 0) {
			bm_msg(name, err);
			return -1;
		}
		argv[argc] = NULL;
		miss = bm_missing(ppath, data);
		if(miss[0]) {
			snprintf(err, sizeof(err), "%s not found", miss);
			bm_msg(name, err);
			return -1;
		}
		made_data = !bm_exists(data, 1);
		SDL_CreateDirectory(data);
		snprintf(cfg, sizeof(cfg), "%s/emubuddy.config", data);
		had_cfg = bm_exists(cfg, 0);
		io = bm_exists(data, 1) ? SDL_IOFromFile(cfg, "ab") : NULL;
		if(!io) {
			snprintf(err, sizeof(err), "can't write in %s", data);
			bm_msg(name, err);
			return -1;
		}
		SDL_CloseIO(io);
	}
	ac = (i >= 0) ? argc : 1;
	av = (i >= 0) ? argv : my_argv;
	if(emubuddy_cli_check(ac, av) != 0) {
		bm_msg(name, "a setting is not right");
		if(!had_cfg && i >= 0) {	/* a refused one leaves nothing */
			SDL_RemovePath(cfg);
		}
		if(made_data) {
			SDL_RemovePath(data);
		}
		return -1;
	}
	printf("bookmarks: switching to %s\n", name);

	/* 2. the machine we leave keeps its settings and battery RAM (and goes
	 * into the recent setups) */
	recent_leave();
	config_write_config_kegs_file(0);

	/* 3. the new command line, read as at start (checked above) */
	if(emubuddy_cli_switch(&ac, &av) != 0) {
		bm_msg(name, "a setting is not right");
		return -1;
	}

	/* 4. power off: a spinning drive stops (a half-written track is lost,
	 * as on a real IIgs), its disks come out, every setting goes back to
	 * its start value; the ROM is loaded once, at the end */
	iwm_reset();
	ui_eject_all();
	old_scale = g_window_scale;
	g_cfg_no_rom_reload = 1;
	config_clear_overrides();
	config_reset_defaults();

	/* 5. the bookmark's settings (or My Setup's file) */
	if(i >= 0) {
		for(k = 1; k < ac; k++) {
			const char	*v = (k + 1 < ac) ? av[k + 1] : NULL;

			if(!strcmp(av[k], "-cfg") && v) {
				config_set_config_kegs_name(v);
				k++;
			} else if(!strcmp(av[k], "-mem") && v) {
				g_mem_size_exp = strtol(v, 0, 0) & 0x00ff0000;
				k++;
			} else if(bm_core_only(av[k], &tv)) {
				k += (tv && v) ? 1 : 0;	/* only at start */
			} else if(av[k][0] == '-') {
				k += config_add_argv_override(&av[k][1], v);
			}
		}
		config_seed_bookmark(g_config_kegs_name);
		g_cfg_skip_disk_lines = 1;
		snprintf(g_active, sizeof(g_active), "%s", name);
		g_active_recent = recent;
	} else {
		config_set_config_kegs_name(config_home_path());
		g_active[0] = 0;
		g_active_recent = 0;
	}
	config_parse_config_kegs_file();
	g_cfg_skip_disk_lines = 0;
	g_cfg_no_rom_reload = 0;

	/* 6. cards that are set up when they come in */
	config_slot4_cards();
	ceyes2_reset();
	ceyesgs_reset();
	uthernet2_reset();

	/* 7. power on: ROM, RAM size, slot 7 card ROM, then start */
	load_roms_init_memory();
	do_reset();

	/* 8. shared folders, bridge, loose images, window */
	for(k = 0; k < emubuddy_cli_later_count(); k++) {
		ui_insert_auto(emubuddy_cli_later(k));
	}
	ui_auto_share();
	ui_auto_bridge();
	sdl_switch_window(old_scale);
	sdl_retitle();
	g_config_kegs_update_needed = 1;	/* the new file gets all settings */
	ui_message("%s", name);
	bookmarks_state_log();
	recent_enter();
	ui_chooser_dismiss();	/* switched from the menu while it waited */
	return 0;
}

int
bookmarks_switch(int i)
{
	char	data[1300];

	if(i >= g_nbm) {
		return -1;
	}
	if(i < 0) {
		return bm_switch_profile(NULL, "My Setup", "", 0);
	}
	bookmarks_data_dir(i, data, sizeof(data));
	return bm_switch_profile(bookmarks_path(i), bookmarks_name(i), data, 0);
}

int
bookmarks_switch_recent(const char *ppath, const char *name, const char *data)
{
	return bm_switch_profile(ppath, name, data, 1);
}

int
bookmarks_switch_name(const char *name)
{
	int	i;

	if(!name || !name[0]) {
		return bookmarks_switch(-1);
	}
	if(!strncmp(name, "recent/", 7)) {	/* a recent setup, by its file */
		return recent_switch(name + 7);
	}
	bookmarks_scan();
	i = bookmarks_find(name);
	if(i < 0) {
		bm_msg(name, "no such bookmark");
		return -1;
	}
	return bookmarks_switch(i);
}

/* Developer aid: EMUBUDDY_BOOKMARKS_LOG=1 prints the machine after each
 * switch (and on "log" in EMUBUDDY_BOOKMARK). */
void
bookmarks_state_log(void)
{
	const char	*e = getenv("EMUBUDDY_BOOKMARKS_LOG");
	Disk		*d;
	unsigned	sum = 0;
	int		slot, k, nd;

	if(!e || !e[0]) {
		return;
	}
	for(k = 0; k < 256; k++) {
		sum = sum * 31 + g_bram[1][k] + g_bram[0][k];
	}
	printf("bmstate: active=\"%s\" cfg=%s rom=%d ram=%uK speed=%d zip=%d "
		"ser=%d,%d s3:uth=%d ss=%d voc=%d ce2=%d cegs=%d s4:mb=%d pct=%d "
		"cogs=%d fuji=%d s7=%d bram=%08x bridge=%s\n", g_active, g_config_kegs_name,
		g_rom_version, (unsigned)(g_mem_size_exp >> 10), g_limit_speed,
		g_zip_speed_mhz, g_serial_cfg[0], g_serial_cfg[1],
		g_uthernet2_slot, g_secondsight, g_voc_enable, g_ceyes2_slot,
		g_ceyesgs_slot, g_slot4_mockingboard, g_pctransporter_slot,
		g_cogs_slot, g_fujinet_slot, g_slot7_scsi, sum,
		(g_bridge_root && g_bridge_root[0]) ? "on" : "off");
	for(slot = 5; slot <= 7; slot++) {
		nd = (slot == 7) ? MAX_C7_DISKS : 2;
		for(k = 0; k < nd; k++) {
			d = iwm_get_dsk_from_slot_drive(slot, k);
			if(d && d->fd >= 0 && d->name_ptr) {
				printf("bmstate: s%dd%d = %s\n", slot, k + 1,
								d->name_ptr);
			}
		}
	}
	fflush(stdout);
}

/* Developer aid: EMUBUDDY_BOOKMARK="name@frame;..." switches at that frame
 * ("My Setup" = your normal setup, "log" prints the machine, "save:name"
 * saves the running machine as bookmark name). */
void
bookmarks_dev_tick(int frames)
{
	const char	*p = getenv("EMUBUDDY_BOOKMARK");
	char		name[200];
	int		f, n;

	while(p && sscanf(p, "%199[^@;]@%d%n", name, &f, &n) == 2) {
		if(f == frames) {
			if(!strcmp(name, "log")) {
				bookmarks_state_log();
			} else if(!strncmp(name, "save:", 5)) {
				char	err[1500];

				if(bookmarks_save_current(name + 5, err,
							sizeof(err)) != 0) {
					printf("bookmarks: %s\n", err);
				}
			} else {
				bookmarks_switch_name(strcmp(name, "My Setup") ?
								name : NULL);
			}
		}
		p += n;
		if(*p == ';') {
			p++;
		}
	}
}

/* ------------------------------------------------------------------ */
/* For the menu */

/* Reads the folder again when it changed: a bookmark added, removed, or a
 * file changed in place (the Launcher saves a renamed profile that way).
 * Returns 1 if it read it. */
int
bookmarks_rescan_if_changed(void)
{
	static Sint64	last = -1;
	SDL_PathInfo	info;
	char		**g, path[1300];
	Sint64		sig = 0;
	int		count = 0, i;

	if(SDL_GetPathInfo(bookmarks_dir(), &info)) {
		sig = info.modify_time;
	}
	g = SDL_GlobDirectory(bookmarks_dir(), "*.emubuddy-profile",
					SDL_GLOB_CASEINSENSITIVE, &count);
	for(i = 0; g && i < count; i++) {
		snprintf(path, sizeof(path), "%s/%s", bookmarks_dir(), g[i]);
		if(SDL_GetPathInfo(path, &info)) {
			sig = sig * 31 + info.modify_time + (Sint64)info.size;
		}
	}
	SDL_free(g);
	sig = sig * 31 + count;
	if(sig == last) {
		return 0;
	}
	last = sig;
	bookmarks_scan();
	return 1;
}

/* "Don't ask again" for the switch question: one setting for all
 * bookmarks, in <folder>/bookmarks.settings. */
static void
bm_settings_path(char *out, int n)
{
	snprintf(out, (size_t)n, "%s/bookmarks.settings", bookmarks_dir());
}

static int	g_noask = -1;		/* -1: not read yet */
static int	g_chooser = -1;

static void
bm_settings_read(void)
{
	char	path[1200], *text, *p;
	size_t	len;

	if(g_noask >= 0) {
		return;
	}
	g_noask = 0;
	g_chooser = 1;			/* the start chooser is on at first */
	bm_settings_path(path, sizeof(path));
	text = SDL_LoadFile(path, &len);
	if(text) {
		p = strstr(text, "noask");
		if(p && (p = strchr(p, '=')) != NULL) {
			g_noask = atoi(p + 1) ? 1 : 0;
		}
		p = strstr(text, "chooser");
		if(p && (p = strchr(p, '=')) != NULL) {
			g_chooser = atoi(p + 1) ? 1 : 0;
		}
		SDL_free(text);
	}
}

static void
bm_settings_write(void)
{
	char	path[1200], text[128];

	SDL_CreateDirectory(bookmarks_dir());
	bm_settings_path(path, sizeof(path));
	snprintf(text, sizeof(text), "# EmuBuddy bookmarks\nnoask = %d\n"
				"chooser = %d\n", g_noask, g_chooser);
	SDL_SaveFile(path, text, strlen(text));
}

int
bookmarks_noask(void)
{
	bm_settings_read();
	return g_noask;
}

void
bookmarks_set_noask(int on)
{
	bm_settings_read();
	g_noask = on ? 1 : 0;
	bm_settings_write();
}

int
bookmarks_chooser_on(void)
{
	bm_settings_read();
	return g_chooser;
}

void
bookmarks_set_chooser(int on)
{
	bm_settings_read();
	g_chooser = on ? 1 : 0;
	bm_settings_write();
}

/* ------------------------------------------------------------------ */
/* Save Current Setup as Bookmark (docs/BOOKMARKS_PLAN.md phase 3) */

extern int	g_fujinet, g_mb_speech, g_fullscreen, g_crt;
extern int	g_scanline_simulator, g_ui_hide_status;
extern char	*g_cfg_rom_path, *g_hsscsi_rom, *g_pct_flop1;
void	ui_auto_share_path(char *path, int n);

/* The file for a bookmark called name (the Launcher's rule). */
void
bookmarks_file_for(const char *name, char *out, int n)
{
	char	clean[200];
	int	k = 0;

	for(; *name && k < 150; name++) {
		clean[k++] = strchr("/\\:*?\"<>|", *name) ? '_' : *name;
	}
	clean[k] = 0;
	snprintf(out, (size_t)n, "%s/%s.emubuddy-profile", bookmarks_dir(),
					clean[0] ? clean : "bookmark");
}

/* Set key, or clear it if it was there and v is empty (no new empty keys). */
static void
bm_set(Profile *p, const char *key, const char *v)
{
	if(v[0] || profile_get(p, key)[0]) {
		profile_set(p, key, v);
	}
}

static const char *
bm_disk(int slot, int drive)
{
	Disk	*d = iwm_get_dsk_from_slot_drive(slot, drive);

	/* a shared folder is a disk too; it is stored as "share" */
	if(!d || d->fd < 0 || !d->name_ptr || d->dynapro_info_ptr) {
		return "";
	}
	return d->name_ptr;
}

const char *
bookmarks_name_problem(const char *name)
{
	size_t	n = strlen(name);

	if(!name[0] || name[0] == '.' || name[0] == ' ') {
		return "give the bookmark a name (not starting with . or a space)";
	}
	if(name[n - 1] == ' ' || name[n - 1] == '\t') {
		return "a bookmark name can't end with a space";
	}
#ifdef _WIN32
	if(name[n - 1] == '.') {
		return "a bookmark name can't end with a dot";
	}
#endif
#ifdef _WIN32
	if(strpbrk(name, "/\\:*?\"<>|")) {	/* its folder is named after it */
		return "a bookmark name can't have / \\ : * ? \" < > |";
	}
#else
	if(strchr(name, '/')) {
		return "a bookmark name can't have /";
	}
#endif
	return NULL;
}

/* The running machine into p (ROM, RAM, speed, slots, disks, window);
 * other keys of p stay. */
void
bookmarks_build_current(void *pv)
{
	Profile		*p = pv;
	char		v[64], key[16], autodir[1300];
	const char	*share = "";
	int		i, slot, d, nd;
	static const char *s1[] = { "none", "modem", NULL, NULL, "imagewriter",
							"postscript" };

	/* the machine */
	if(g_cfg_rom_path && is_abs(g_cfg_rom_path)) {
		profile_set(p, "rom", g_cfg_rom_path);
	} else {
		bm_set(p, "rom", "");		/* found as EmuBuddy finds it */
	}
	snprintf(v, sizeof(v), "%uM", (unsigned)(g_mem_size_exp >> 20));
	profile_set(p, "ramsize", v);
	if(g_limit_speed == 0) {
		snprintf(v, sizeof(v), "max");
	} else if(g_limit_speed == 1) {
		snprintf(v, sizeof(v), "1");
	} else if(g_limit_speed == 2) {
		snprintf(v, sizeof(v), "2.8");
	} else {
		snprintf(v, sizeof(v), "%d", g_zip_speed_mhz);
	}
	profile_set(p, "mhz", v);

	/* the slots */
	for(i = 0; i < 2; i++) {
		const char *card = (g_serial_cfg[i] >= 0 && g_serial_cfg[i] <= 5) ?
					s1[g_serial_cfg[i]] : NULL;

		if(i == 1 && g_fujinet && g_fujinet_slot == 2) {
			card = "fujinet";
		}
		snprintf(key, sizeof(key), "sl%d", i + 1);
		if(card) {
			profile_set(p, key, card);
		}			/* else: a setting slots can't name; kept in its file */
	}
	profile_set(p, "sl3", g_uthernet2_slot == 3 ? "uthernet2" :
		g_secondsight ? "secondsight" : g_ceyes2_slot == 3 ? "ceyes2" :
		g_ceyesgs_slot == 3 ? "ceyesgs" : g_voc_enable ? "voc" : "none");
	profile_set(p, "sl4", g_cogs_slot == 4 ? "cogs" :
		g_slot4_mockingboard == 1 ? "mockingboard" :
		g_slot4_mockingboard == 2 ? "phasor" :
		g_uthernet2_slot == 4 ? "uthernet2" :
		g_pctransporter_slot == 4 ? "pctransporter" : "none");
	profile_set(p, "sl7", g_slot7_scsi == 2 ? "hsscsi" :
				g_slot7_scsi == 1 ? "scsi" : "none");
	snprintf(v, sizeof(v), "%d", g_mb_speech);
	bm_set(p, "mbspeech", (g_mb_speech && g_slot4_mockingboard) ? v : "");
	bm_set(p, "fujinet", g_fujinet ? "on" : "");
	bm_set(p, "hsscsirom", (g_slot7_scsi == 2 && g_hsscsi_rom) ?
							g_hsscsi_rom : "");

	/* the disks */
	bm_set(p, "flop1", bm_disk(6, 0));
	bm_set(p, "flop2", bm_disk(6, 1));
	bm_set(p, "flop3", bm_disk(5, 0));
	bm_set(p, "flop4", bm_disk(5, 1));
	for(i = 1; i <= 7; i++) {
		snprintf(key, sizeof(key), "hard%d", i);
		bm_set(p, key, bm_disk(7, i - 1));
	}
	bm_set(p, "cdrom", "");		/* the CD is hard7 now */
	bm_set(p, "pcflop1", (g_pctransporter_slot && g_pct_flop1) ?
							g_pct_flop1 : "");
	for(i = 1; i <= 8; i++) {	/* web addresses, for the CoGS card */
		snprintf(key, sizeof(key), "cogs%d", i);
		bm_set(p, key, g_cogs_slot ? g_cogs_disk[i - 1] : "");
	}
	ui_auto_share_path(autodir, sizeof(autodir));
	for(slot = 5; slot <= 7 && !share[0]; slot++) {
		nd = (slot == 7) ? MAX_C7_DISKS : 2;
		for(d = 0; d < nd; d++) {
			Disk *dk = iwm_get_dsk_from_slot_drive(slot, d);

			if(dk && dk->fd >= 0 && dk->dynapro_info_ptr &&
					dk->name_ptr && strcmp(dk->name_ptr, autodir)) {
				share = dk->name_ptr;	/* not the automatic one */
				break;
			}
		}
	}
	bm_set(p, "share", share);

	/* the window */
	snprintf(v, sizeof(v), "%d", g_window_scale);
	profile_set(p, "scale", v);
	profile_set(p, "fullscreen", g_fullscreen ? "1" : "0");
	profile_set(p, "crt", g_crt ? "1" : "0");
	profile_set(p, "statusbar", g_ui_hide_status ? "0" : "1");
	snprintf(v, sizeof(v), "%d", g_scanline_simulator);
	bm_set(p, "scanlines", g_scanline_simulator ? v : "");
}

/* The running machine's settings and battery RAM into the file cfg; the
 * running file name stays. */
void
bookmarks_write_config(const char *cfg)
{
	char	save_name[1100];
	int	so = g_config_session_only, bm = g_config_bookmark;
	int	upd = g_config_kegs_update_needed;

	snprintf(save_name, sizeof(save_name), "%s", g_config_kegs_name);
	g_config_session_only = 0;
	config_set_config_kegs_name(cfg);
	config_write_config_kegs_file(0);
	config_set_config_kegs_name(save_name);
	g_config_session_only = so;
	g_config_bookmark = bm;
	/* the running file is saved when it was due anyway (not rewritten on
	 * every start: a disk that is not plugged in would lose its line) */
	g_config_kegs_update_needed = upd;
}

int
bookmarks_save_current(const char *name, char *err, int errsize)
{
	static Profile	p;
	char		path[1300], data[1400], cfg[1500];

	/* a name that is there already is fine as it is (a Launcher name
	 * may have a colon) */
	if(bookmarks_find(name) < 0 && bookmarks_name_problem(name)) {
		snprintf(err, (size_t)errsize, "%s", bookmarks_name_problem(name));
		return -1;
	}
	if(!name[0] || strchr(name, '/')) {
		snprintf(err, (size_t)errsize, "%s",
			"a bookmark name can't be empty or have /");
		return -1;
	}
	SDL_CreateDirectory(bookmarks_dir());
	bookmarks_scan();
	if(bookmarks_find(name) >= 0) {	/* that bookmark, in its own file */
		snprintf(path, sizeof(path), "%s",
					bookmarks_path(bookmarks_find(name)));
		name = bookmarks_name(bookmarks_find(name));	/* its spelling */
	} else {
		bookmarks_file_for(name, path, sizeof(path));
		if(bm_exists(path, 0)) {	/* another bookmark's file */
			snprintf(err, (size_t)errsize, "the file %s belongs to "
				"another bookmark; choose another name", path);
			return -1;
		}
	}
	if(profile_load(&p, path) != 0) {	/* new; else keep cover etc. */
		profile_init(&p);
	}
	profile_set(&p, "name", name);
	bookmarks_build_current(&p);

	/* its own folder (made first: a name the system can't use as a folder
	 * stops here, before anything is written) */
	snprintf(data, sizeof(data), "%s/%s.data", bookmarks_dir(), name);
	SDL_CreateDirectory(data);
	if(!bm_exists(data, 1)) {
		snprintf(err, (size_t)errsize, "can't make the folder %s", data);
		return -1;
	}
	if(profile_save(&p, path) != 0) {
		snprintf(err, (size_t)errsize, "can't write %s", path);
		return -1;
	}

	/* the folder gets the running machine's settings and battery RAM */
	snprintf(cfg, sizeof(cfg), "%s/emubuddy.config", data);
	bookmarks_write_config(cfg);
	bookmarks_scan();
	printf("bookmarks: saved %s\n", path);
	return 0;
}

/* ------------------------------------------------------------------ */
/* Bookmark Editor support (phase 4) */

/* A bookmark was renamed: its folder follows, and if it is the running one,
 * the running settings file and the menu check mark follow too. */
int
bookmarks_rename_data(const char *oldname, const char *newname, char *err,
								int errsize)
{
	char	from[1300], to[1300], cfg[1400];

	if(!strcmp(oldname, newname)) {
		return 0;
	}
	int	running = !g_active_recent && !SDL_strcasecmp(g_active, oldname);

	snprintf(from, sizeof(from), "%s/%s.data", bookmarks_dir(), oldname);
	snprintf(to, sizeof(to), "%s/%s.data", bookmarks_dir(), newname);
	/* "Theos" to "theos" is the same folder on a Mac */
	if(bm_exists(to, 0) && SDL_strcasecmp(from, to)) {
		snprintf(err, (size_t)errsize, "a folder %s.data is left in the "
				"bookmarks folder; move it away first", newname);
		return -1;
	}
	if(running) {
		/* EmuBuddy's current folder is the bookmark's folder, which
		 * Windows won't rename */
		(void)!chdir(bookmarks_dir());
	}
	if(bm_exists(from, 1) && !SDL_RenamePath(from, to)) {
		snprintf(err, (size_t)errsize, "can't rename %s", from);
		if(running) {
			(void)!chdir(from);
		}
		return -1;
	}
	if(running) {
		(void)!chdir(to);
		snprintf(cfg, sizeof(cfg), "%s/emubuddy.config", to);
		config_set_config_kegs_name(cfg);
		snprintf(g_active, sizeof(g_active), "%s", newname);
		emubuddy_cli_set_profile(newname);
		sdl_retitle();
	}
	return 0;
}

#ifdef __APPLE__
int	mac_trash(const char *path);		/* ui_mac_menu.m */
#endif

/* To the Trash on the Mac; elsewhere into "<Profiles>/Deleted Bookmarks". */
static int
bm_trash(const char *path)
{
	char		dir[1300], to[1600];
	const char	*base = strrchr(path, '/');
	int		k;

	if(!bm_exists(path, 0)) {
		return 0;
	}
#ifdef __APPLE__
	if(mac_trash(path) == 0) {
		return 0;
	}
#endif
	snprintf(dir, sizeof(dir), "%s/Deleted Bookmarks", bookmarks_dir());
	SDL_CreateDirectory(dir);
	base = base ? base + 1 : path;
	/* ".deleted" at the end: a scan never takes it for a bookmark */
	snprintf(to, sizeof(to), "%s/%s.deleted", dir, base);
	for(k = 2; bm_exists(to, 0) && k < 100; k++) {
		snprintf(to, sizeof(to), "%s/%s %d.deleted", dir, base, k);
	}
	return SDL_RenamePath(path, to) ? 0 : -1;
}

int
bookmarks_delete(const char *name, char *err, int errsize)
{
	int	i = bookmarks_find(name);
	char	data[1300], cfg[1400];

	if(i < 0) {
		snprintf(err, (size_t)errsize, "no bookmark %s", name);
		return -1;
	}
	if(!g_active_recent && !SDL_strcasecmp(g_active, name)) {
		snprintf(err, (size_t)errsize,
			"%s is running - switch to another one first", name);
		return -1;
	}
	if(bm_trash(bookmarks_path(i)) != 0) {
		snprintf(err, (size_t)errsize, "can't delete %s",
							bookmarks_path(i));
		return -1;
	}
	/* its settings and battery RAM go too; disks and pictures the
	 * Launcher copied into its folder stay (another bookmark may use
	 * them), as the Launcher's own Delete does */
	bookmarks_data_dir(i, data, sizeof(data));
	snprintf(cfg, sizeof(cfg), "%s/emubuddy.config", data);
	bm_trash(cfg);
	SDL_RemovePath(data);		/* only if it is empty now */
	printf("bookmarks: deleted %s\n", name);
	bookmarks_scan();
	return 0;
}
