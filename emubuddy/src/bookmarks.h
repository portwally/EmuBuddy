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

/* Switch the running EmuBuddy to bookmark i (-1 = My Setup, the normal
 * emubuddy.config): the machine we leave is saved, the new settings are
 * read, the IIgs is powered on. Returns 0, or -1 (a message says why; the
 * running machine is unchanged). */
int		bookmarks_switch(int i);
/* The same by name (NULL or "" = My Setup); the folder is read again
 * first, so the name is looked up as it is now. */
int		bookmarks_switch_name(const char *name);
/* The running bookmark's name ("" = My Setup). */
const char	*bookmarks_active(void);
/* Index of the bookmark with that name, or -1. */
int		bookmarks_find(const char *name);
/* The file a bookmark called name has (or would have). */
void		bookmarks_file_for(const char *name, char *out, int n);
/* Why name can't be a new bookmark's name, or NULL if it can (its file
 * and folder are named after it). */
const char	*bookmarks_name_problem(const char *name);
/* Save Current Setup as Bookmark: the running machine (ROM, RAM, speed,
 * slots, disks, window) into bookmark name (made or updated; its cover and
 * other Launcher keys stay), and its settings and battery RAM into the
 * bookmark's own folder. The running machine stays as it is. 0 or -1. */
int		bookmarks_save_current(const char *name, char *err, int errsize);
/* After renaming bookmark oldname to newname: its folder is renamed too;
 * for the running bookmark the settings file follows. 0 or -1. */
int		bookmarks_rename_data(const char *oldname, const char *newname,
			char *err, int errsize);
/* Moves the bookmark file and its folder to the Trash (not the running
 * one). 0 or -1. */
int		bookmarks_delete(const char *name, char *err, int errsize);
/* The running setup if it came from Recent/ (its name), else "". */
const char	*bookmarks_active_recent(void);
/* Switch to a setup kept in Recent/ (as bookmarks_switch). */
int		bookmarks_switch_recent(const char *ppath, const char *name,
			const char *data);
/* The running machine into profile p (ROM, RAM, speed, slots, disks,
 * window); other keys stay. p is a Profile (profile.h). */
void		bookmarks_build_current(void *p);
/* The running machine's settings and battery RAM into the file cfg. */
void		bookmarks_write_config(const char *cfg);
/* Reads the folder again if it changed; 1 if it did. */
int		bookmarks_rescan_if_changed(void);
/* "Don't ask again" before switching (one setting for all bookmarks). */
int		bookmarks_noask(void);
void		bookmarks_set_noask(int on);
/* "Show this at start" of the start chooser (on unless turned off). */
int		bookmarks_chooser_on(void);
void		bookmarks_set_chooser(int on);
/* Developer aids: EMUBUDDY_BOOKMARKS_LOG and EMUBUDDY_BOOKMARK. */
void		bookmarks_state_log(void);
void		bookmarks_dev_tick(int frames);

#endif
