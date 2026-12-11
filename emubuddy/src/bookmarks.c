/* EmuBuddy bookmarks: see bookmarks.h. The file format and the command line
 * come from the Launcher's profile.c, built into EmuBuddy too, so both read
 * a bookmark the same way. */
#include "defc.h"
#include "bookmarks.h"
#include "profile.h"
#include "cli.h"
#include "ui.h"
#include "uthernet2.h"
#include <SDL3/SDL.h>
#include <sys/stat.h>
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

extern int	g_cfg_skip_disk_lines;	/* config.c */
extern int	g_window_scale, g_fullscreen, g_pctransporter_slot;
extern int	g_slot7_scsi, g_uthernet2_slot, g_secondsight, g_voc_enable;
extern int	g_ceyes2_slot, g_ceyesgs_slot, g_slot4_mockingboard;
extern int	g_fujinet_slot, g_serial_cfg[2], g_limit_speed, g_zip_speed_mhz;
extern int	g_rom_version, g_config_kegs_update_needed;
extern word32	g_mem_size_exp;
extern byte	g_bram[2][256];
extern char	g_config_kegs_name[];
void	pctransporter_attach(int slot);
void	ui_auto_share(void);
void	sdl_set_window_scale(int s);
void	sdl_retitle(void);

const char *
bookmarks_dir(void)
{
	const char	*e;
	char		*pref;
	size_t		n;

	if(g_bm_dir[0]) {
		return g_bm_dir;
	}
	e = getenv("EMUBUDDY_PROFILES");
	if(e && e[0]) {
		snprintf(g_bm_dir, sizeof(g_bm_dir), "%s", e);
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

	/* called once at start: a Launcher run is already on a bookmark */
	snprintf(g_active, sizeof(g_active), "%s", emubuddy_cli_profile());
	if(!e || !e[0]) {
		return;
	}
	n = bookmarks_scan();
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

/* The first file or folder bookmark i names that is not there ("" = all
 * there). */
static const char *
bm_missing(int i)
{
	static const char *keys[] = { "rom", "flop1", "flop2", "flop3", "flop4",
		"hard1", "hard2", "hard3", "hard4", "hard5", "hard6", "hard7",
		"cdrom", "pcflop1", "hsscsirom", "share", "bridge", NULL };
	static Profile	p;
	static char	path[1100];
	struct stat	st;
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
		if(stat(path, &st) != 0) {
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

int
bookmarks_switch(int i)
{
	static char	buf[16384];
	char		*argv[PROFILE_MAX_ARGS + 1], **av, err[300], data[1300];
	const char	*miss, *name = (i >= 0) ? bookmarks_name(i) : "My Setup";
	int		argc = 0, ac, k, old_scale, new_scale, fs, w, h, scale;

	if(i >= g_nbm) {
		return -1;
	}
	if(i >= 0) {
		argc = bookmarks_args(i, "EmuBuddy", buf, sizeof(buf), argv,
					PROFILE_MAX_ARGS, err, sizeof(err));
		if(argc < 0) {
			bm_msg(name, err);
			return -1;
		}
		argv[argc] = NULL;
		miss = bm_missing(i);
		if(miss[0]) {
			snprintf(err, sizeof(err), "%s not found", miss);
			bm_msg(name, err);
			return -1;
		}
		bookmarks_data_dir(i, data, sizeof(data));
		SDL_CreateDirectory(data);
	}
	printf("bookmarks: switching to %s\n", name);

	/* 1. the machine we leave keeps its settings and battery RAM */
	config_write_config_kegs_file(0);

	/* 2. the new command line, read as at start */
	emubuddy_cli_reset();
	if(i >= 0) {
		ac = argc;
		av = argv;
		if(emubuddy_cli(&ac, &av) != 0) {
			bm_msg(name, "a setting is not right");
			return -1;
		}
	}

	/* 3. power off: a spinning drive stops (a half-written track is lost,
	 * as on a real IIgs), its disks come out, every setting goes back to
	 * its start value */
	iwm_reset();
	ui_eject_all();
	old_scale = g_window_scale;
	config_clear_overrides();
	config_reset_defaults();

	/* 4. the bookmark's settings (or My Setup's file) */
	if(i >= 0) {
		for(k = 1; k < ac; k++) {
			const char	*v = (k + 1 < ac) ? av[k + 1] : NULL;

			if(!strcmp(av[k], "-cfg") && v) {
				config_set_config_kegs_name(v);
				k++;
			} else if(!strcmp(av[k], "-mem") && v) {
				g_mem_size_exp = strtol(v, 0, 0) & 0x00ff0000;
				k++;
			} else if(av[k][0] == '-') {
				k += config_add_argv_override(&av[k][1], v);
			}
		}
		config_seed_bookmark(g_config_kegs_name);
		g_cfg_skip_disk_lines = 1;
		snprintf(g_active, sizeof(g_active), "%s", name);
	} else {
		config_set_config_kegs_name(config_home_path());
		g_config_session_only = 0;
		g_config_bookmark = 0;
		g_active[0] = 0;
	}
	config_parse_config_kegs_file();
	g_cfg_skip_disk_lines = 0;

	/* 5. cards that are set up when they come in */
	pctransporter_attach(g_pctransporter_slot);
	ceyes2_reset();
	ceyesgs_reset();
	uthernet2_reset();

	/* 6. power on: ROM, RAM size, slot 7 card ROM, then start */
	load_roms_init_memory();
	do_reset();

	/* 7. shared folders and loose images, window */
	for(k = 0; k < emubuddy_cli_later_count(); k++) {
		ui_insert_auto(emubuddy_cli_later(k));
	}
	ui_auto_share();
	emubuddy_cli_window(&w, &h, &scale);
	new_scale = scale > 0 ? scale : g_window_scale;
	fs = g_fullscreen;
	g_window_scale = old_scale;
	if(new_scale != old_scale) {
		sdl_set_window_scale(new_scale);
	}
	g_fullscreen = fs;
	sdl_retitle();
	g_config_kegs_update_needed = 1;	/* the new file gets all settings */
	ui_message("%s", name);
	bookmarks_state_log();
	return 0;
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
		"fuji=%d s7=%d bram=%08x\n", g_active, g_config_kegs_name,
		g_rom_version, (unsigned)(g_mem_size_exp >> 10), g_limit_speed,
		g_zip_speed_mhz, g_serial_cfg[0], g_serial_cfg[1],
		g_uthernet2_slot, g_secondsight, g_voc_enable, g_ceyes2_slot,
		g_ceyesgs_slot, g_slot4_mockingboard, g_pctransporter_slot,
		g_fujinet_slot, g_slot7_scsi, sum);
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
	int		f, n, i;

	while(p && sscanf(p, "%199[^@;]@%d%n", name, &f, &n) == 2) {
		if(f == frames) {
			if(!strcmp(name, "log")) {
				bookmarks_state_log();
			} else if(!strcmp(name, "My Setup")) {
				bookmarks_switch(-1);
			} else {
				bookmarks_scan();
				i = bookmarks_find(name);
				if(i < 0) {
					printf("bookmarks: no bookmark %s\n", name);
				} else {
					bookmarks_switch(i);
				}
			}
		}
		p += n;
		if(*p == ';') {
			p++;
		}
	}
}
