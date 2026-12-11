/* EmuBuddy recent setups (docs/BOOKMARKS_PLAN.md section 7): the last 10
 * machines run - bookmarks, My Setup, and unsaved setups kept as a profile
 * plus battery RAM in ".../EmuBuddy/Recent/". */
#ifndef EMUBUDDY_RECENT_H
#define EMUBUDDY_RECENT_H

enum { RECENT_MYSETUP = 'M', RECENT_BOOKMARK = 'B', RECENT_SETUP = 'S' };

/* The folder (next to Profiles/). No slash at the end. */
const char	*recent_dir(void);
/* Once at start, after the settings are read: notes what runs now. */
void		recent_start(void);
/* The running machine is left (a switch, or quit): an unsaved setup or a
 * changed My Setup is kept. recent_enter notes the new one. */
void		recent_leave(void);
void		recent_enter(void);
/* The list, newest first (read again from recent.txt). */
int		recent_count(void);
int		recent_kind(int i);
const char	*recent_name(int i);	/* "My Setup", bookmark, "Setup of ..." */
const char	*recent_when(int i);	/* "today 14:02", "yesterday", "8 Dec" */
const char	*recent_detail(int i);	/* "ROM03 - 4 MB - SCSI - theos.po" */
/* An unsaved setup's file base ("setup-<time>"), and its name by base. */
const char	*recent_ref(int i);
const char	*recent_name_of(const char *ref);
/* Switch to entry i (any kind), or to the unsaved setup with that base. */
int		recent_switch_index(int i);
int		recent_switch(const char *ref);
/* A bookmark was renamed: its entry follows. */
void		recent_rename_bookmark(const char *oldname, const char *newname);
/* Turn unsaved setup i into bookmark name: its file and battery RAM move
 * into Profiles/. 0 or -1 (err says why). */
int		recent_save_as_bookmark(int i, const char *name, char *err,
			int errsize);

#endif
