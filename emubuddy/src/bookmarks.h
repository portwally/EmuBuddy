/* EmuBuddy bookmarks: ready-made machines (docs/BOOKMARKS_PLAN.md). A
 * bookmark is a Launcher profile, a ".emubuddy-profile" file in the same
 * folder the Launcher uses, read here without the Launcher. */
#ifndef EMUBUDDY_BOOKMARKS_H
#define EMUBUDDY_BOOKMARKS_H

/* The folder: EMUBUDDY_PROFILES, else the application data folder
 * ".../EmuBuddy/Profiles" (the Launcher's rule). No slash at the end. */
const char	*bookmarks_dir(void);
/* Reads the folder again, sorted by name. Returns the number found. */
int		bookmarks_scan(void);
int		bookmarks_count(void);
/* The bookmark's name (key "name", else the file name) and its file. */
const char	*bookmarks_name(int i);
const char	*bookmarks_path(int i);
/* Its own folder for battery RAM and settings: "<dir>/<name>.data". */
void		bookmarks_data_dir(int i, char *out, int outsize);
/* The EmuBuddy command line for bookmark i, as the Launcher builds it.
 * Returns the number of arguments or -1 (reason in err). */
int		bookmarks_args(int i, const char *exe, char *buf, int bufsize,
			char **argv, int maxargs, char *err, int errsize);
/* Developer aid: EMUBUDDY_BOOKMARKS_LOG=1 prints every bookmark and its
 * command line at start. */
void		bookmarks_log(void);

#endif
