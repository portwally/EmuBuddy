/* EmuBuddy bookmarks: see bookmarks.h and docs/BOOKMARKS_PLAN.md. The file
 * format and the command line come from the Launcher's profile.c, built into
 * EmuBuddy too, so both read a bookmark the same way. Files are looked at
 * with SDL's calls, which take UTF-8 paths on every system. */
#include "defc.h"
#include "bookmarks.h"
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
void	pctransporter_attach(int slot);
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
	return g_active;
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
bm_missing(int i, const char *data)
{
	static const char *keys[] = { "rom", "rompath", "flop1", "flop2",
		"flop3", "flop4", "hard1", "hard2", "hard3", "hard4", "hard5",
		"hard6", "hard7", "cdrom", "pcflop1", "hsscsirom", "share",
		"bridge", NULL };
	static Profile	p;
	static char	path[1100], full[1300];
	const char	*v;
	int		k;

	if(profile_load(&p, g_bm[i].path) != 0) {
		return g_bm[i].path;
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

int
bookmarks_switch(int i)
{
	static char	buf[16384];
	static char	*my_argv[2] = { "EmuBuddy", NULL };
	char		*argv[PROFILE_MAX_ARGS + 1], **av, err[1300], data[1300];
	char		cfg[1400];
	const char	*miss, *name = (i >= 0) ? bookmarks_name(i) : "My Setup";
	SDL_IOStream	*io;
	int		argc = 0, ac, k, tv, old_scale;

	if(i >= g_nbm) {
		return -1;
	}

	/* 1. check everything first: a failed switch changes nothing */
	if(i >= 0) {
		argc = bookmarks_args(i, "EmuBuddy", buf, sizeof(buf), argv,
					PROFILE_MAX_ARGS, err, sizeof(err));
		if(argc < 0) {
			bm_msg(name, err);
			return -1;
		}
		argv[argc] = NULL;
		bookmarks_data_dir(i, data, sizeof(data));
		miss = bm_missing(i, data);
		if(miss[0]) {
			snprintf(err, sizeof(err), "%s not found", miss);
			bm_msg(name, err);
			return -1;
		}
		SDL_CreateDirectory(data);
		snprintf(cfg, sizeof(cfg), "%s/emubuddy.config", data);
		io = bm_exists(data, 1) ? SDL_IOFromFile(cfg, "ab") : NULL;
		if(!io) {
			snprintf(err, sizeof(err), "can't write in %s", data);
			bm_msg(name, err);
			return -1;
		}
		SDL_CloseIO(io);
	}
	printf("bookmarks: switching to %s\n", name);

	/* 2. the machine we leave keeps its settings and battery RAM */
	config_write_config_kegs_file(0);

	/* 3. the new command line, read as at start (on an error everything
	 * stays as it was) */
	ac = (i >= 0) ? argc : 1;
	av = (i >= 0) ? argv : my_argv;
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
	} else {
		config_set_config_kegs_name(config_home_path());
		g_active[0] = 0;
	}
	config_parse_config_kegs_file();
	g_cfg_skip_disk_lines = 0;
	g_cfg_no_rom_reload = 0;

	/* 6. cards that are set up when they come in */
	pctransporter_attach(g_pctransporter_slot);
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
	return 0;
}

int
bookmarks_switch_name(const char *name)
{
	int	i;

	if(!name || !name[0]) {
		return bookmarks_switch(-1);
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
		"fuji=%d s7=%d bram=%08x bridge=%s\n", g_active, g_config_kegs_name,
		g_rom_version, (unsigned)(g_mem_size_exp >> 10), g_limit_speed,
		g_zip_speed_mhz, g_serial_cfg[0], g_serial_cfg[1],
		g_uthernet2_slot, g_secondsight, g_voc_enable, g_ceyes2_slot,
		g_ceyesgs_slot, g_slot4_mockingboard, g_pctransporter_slot,
		g_fujinet_slot, g_slot7_scsi, sum,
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
 * ("My Setup" = your normal setup, "log" prints the machine). */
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

int
bookmarks_noask(void)
{
	char	path[1200], *text, *p;
	size_t	len;

	if(g_noask >= 0) {
		return g_noask;
	}
	g_noask = 0;
	bm_settings_path(path, sizeof(path));
	text = SDL_LoadFile(path, &len);
	if(text) {
		p = strstr(text, "noask");
		if(p && (p = strchr(p, '=')) != NULL) {
			g_noask = atoi(p + 1) ? 1 : 0;
		}
		SDL_free(text);
	}
	return g_noask;
}

void
bookmarks_set_noask(int on)
{
	char	path[1200], text[64];

	g_noask = on ? 1 : 0;
	SDL_CreateDirectory(bookmarks_dir());
	bm_settings_path(path, sizeof(path));
	snprintf(text, sizeof(text), "# EmuBuddy bookmarks\nnoask = %d\n", g_noask);
	SDL_SaveFile(path, text, strlen(text));
}
