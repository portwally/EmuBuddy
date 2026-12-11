/* EmuBuddy bookmarks: see bookmarks.h. The file format and the command line
 * come from the Launcher's profile.c, built into EmuBuddy too, so both read
 * a bookmark the same way. */
#include "bookmarks.h"
#include "profile.h"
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
