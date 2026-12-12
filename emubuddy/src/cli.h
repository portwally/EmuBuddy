/* EmuBuddy command line (MAME apple2gs style). See cli.c. */
#ifndef EMUBUDDY_CLI_H
#define EMUBUDDY_CLI_H

/* Translates EmuBuddy options into KEGS core arguments in place.
 * Returns 0, or -1 after printing an error. Exits after -help. */
int	emubuddy_cli(int *argc, char ***argv);
/* Shared folders and loose image files, inserted after start-up. */
int	emubuddy_cli_later_count(void);
const char *emubuddy_cli_later(int i);
/* Window size from -resolution / -scale (0 = not given). */
void	emubuddy_cli_window(int *w, int *h, int *scale);
/* Screen from -screen: 1 = the main screen, 2 = the next (0 = not given). */
int	emubuddy_cli_screen(void);
/* Window title from -title / -profile ("" = default). */
const char *emubuddy_cli_title(void);
/* The folder EmuBuddy was started in. */
const char *emubuddy_cli_start_dir(void);
/* The name from -profile ("" = none). */
const char *emubuddy_cli_profile(void);
int	emubuddy_cli_check(int argc, char **argv);
void	emubuddy_cli_set_profile(const char *name);
int	emubuddy_cli_had_options(void);
/* emubuddy_cli() again for a bookmark switch: never exits; on an error
 * (-1) everything is as before, on success the old command line is gone. */
int	emubuddy_cli_switch(int *argc, char ***argv);
/* 1 when the Launcher started this EmuBuddy */
int cli_from_launcher(void);
/* File from -quitshot: a PNG of the screen is saved there when EmuBuddy quits ("" = none). */
const char *emubuddy_cli_quitshot(void);
/* 1 when settings came from the command line and must not be saved. */
extern int	g_config_session_only;
/* 1 when a bookmark's own config file is in use (it is saved). */
extern int	g_config_bookmark;

#endif
