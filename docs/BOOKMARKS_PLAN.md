# Bookmarks in EmuBuddy: plan

Status: plan, decisions taken with Wally on 2026-12-11 (switch in place, shared
with the Launcher, own battery RAM, start chooser with recent setups incl.
unsaved ones, newest selected); phases 0-5 done, phase 6 docs done.

## 1. What we want

A **Bookmarks** menu in EmuBuddy's menu bar that switches the running
emulator to a ready-made IIgs: ROM, RAM, speed, the card in every slot, every
disk in its drive, and its own battery RAM (Control Panel settings).
EmuBuddy stays open; the IIgs inside does a **power-on start**, like turning
a real IIgs off, changing the cards and disks, and turning it on again.
It works with or without the Launcher. Started on its own, EmuBuddy first
shows a **start chooser** with the last 10 setups and the bookmarks.

A **Bookmark Editor** window makes, changes, copies and deletes bookmarks,
and **Save Current Setup as Bookmark...** turns the machine you are running
into one.

## 2. Decisions

1. **Switching happens inside the running EmuBuddy.** EmuBuddy is not
   restarted. The settings change, then the IIgs does a power-on start from
   the bookmark's startup disk. ROM, RAM and new cards only take effect from
   power-on, so the IIgs has to start over.
2. **A bookmark is a Launcher profile.** Same `.emubuddy-profile` files in
   the same folder (`~/Library/Application Support/EmuBuddy/Profiles/`, or the
   app-data folder on Windows/Linux). EmuBuddy reads and writes them itself;
   the Launcher is not needed. A bookmark made in EmuBuddy appears in the
   Launcher, and a Launcher game appears in the Bookmarks menu.
3. **Each bookmark keeps its own battery RAM** in
   `<name>.data/emubuddy.config`, as Launcher games already do. While a
   bookmark runs, settings and battery RAM are saved there, and your normal
   `~/emubuddy.config` is left alone.
4. **"My Setup"** at the top of the list goes back to your normal
   `~/emubuddy.config` machine the same way.

## 3. What is there already (building blocks)

All the pieces for switching in place already exist:

| Part | Today | Where |
|---|---|---|
| Slots 1-4, 7, speech | Slots window Apply changes cards live; slot 7 or FujiNet reloads the ROMs and resets | `ui_slots.c: apply()` |
| ROM file | `cfg_file_update_rom()` + `load_roms_init_memory()` | `config.c`, `sim65816.c` |
| RAM size | `memory_ptr_init()` (called by `load_roms_init_memory`) reads `g_mem_size_exp` | `sim65816.c` |
| Power-on start | Machine > Hard Reset = `load_roms_init_memory(); do_reset();` | `ui_app.c` |
| Disks | `ui_eject_all()`, `drive_insert()`, `ui_insert_auto()` | `ui_drives.c` |
| Speed | `set_limit()` (Speed menu) | `ui_app.c` |
| Battery RAM | `clk_bram_set()`, written by `config_write_config_kegs_file()` | `clock.c`, `config.c` |
| Shared folder | `ui_auto_share()` | `ui_drives.c` |
| Window size, CRT, scanlines, full screen | View menu commands | `ui_app.c` |
| Profile files | `profile_load/save`, `profile_build_args` | `launcher/src/profile.c` (no SDL) |
| Command-line words to settings | `emubuddy_cli()` | `cli.c` |
| Run-time menu list | recent disks (`menu_rebuild_recent`); Mac menu bar built from the same tables | `ui_app.c`, `ui_mac_menu.m` |

## 4. How a switch works

1. **Save the machine we leave.** Write its config (battery RAM, settings)
   to its own file: the bookmark's `.data/emubuddy.config`, or
   `~/emubuddy.config` for My Setup. Disks are flushed (as on eject).
2. **Read the new bookmark.** Load the `.emubuddy-profile`, turn it into
   settings with the same rules the Launcher uses (`profile_build_args`, then
   the words go through EmuBuddy's own `emubuddy_cli` parser, so `extra`
   options and every card name work exactly as on the command line). Then
   read the bookmark's `.data/emubuddy.config` for battery RAM. A bookmark
   without one starts with fresh battery RAM (or a copy of My Setup's; see
   section 9).
3. **Check first.** A missing disk or ROM file stops the switch with a
   message ("Theos: disk theos.po not found"); the running machine is
   untouched.
4. **Apply.** Eject all, set ROM, RAM, speed, slots (the code of the Slots
   window's Apply, moved into a function both use), insert the disks, shared
   folder, window options; make the bookmark's config file the active one
   (`config_set_config_kegs_name`).
5. **Power-on start.** `load_roms_init_memory(); do_reset();` The title bar
   and status bar show the bookmark's name; the menu shows a check mark.

Before step 1 EmuBuddy asks "Switch to Theos? The running IIgs will be
turned off." with a "Don't ask again" box (unsaved work in the IIgs is lost,
like on a real power-off).

A run started by the Launcher (with `-profile`) is just a run where a
bookmark is already active; switching works the same.

## 5. The menu

New top-level menu between **Disks** and **Machine**, on the Mac menu bar and
in the drawn bar on Windows/Linux:

```
Bookmarks
  Save Current Setup as Bookmark...
  Edit Bookmarks...
  Start Chooser...
  ---------------------------------
  My Setup                 (your normal emubuddy.config)
  ---------------------------------
  5 to 12
  C64Can
  Theos                    (check mark = running)
  ...
```

- Sorted by name; up to 40 in the menu, the editor reaches the rest.
- The list is read when the menu opens, so bookmarks made in the Launcher
  while EmuBuddy runs appear at once.

## 6. The Bookmark Editor window

Drawn with EmuBuddy's own UI (like Slots and Drives).

```
+-- Bookmarks ------------------------------------------------------+
| [list]                | Name      [Theos                       ]  |
|  5 to 12              | ROM       [ROM 03 (default)        ] [..] |
|  C64Can               | RAM       [4 MB v]   Speed [2.8 MHz v]    |
| >Theos                | Slot 1    [Empty v]  Slot 2 [Empty v]     |
|                       | Slot 3    [Empty v]  Slot 4 [Mouse v]     |
|                       | Slot 7    [SCSI v]   Speech [off v]       |
|                       | 3.5" 1-2  [....................] [..][x]  |
|                       | 5.25" 1-2 [....................] [..][x]  |
|                       | Hard 1-7  [/Users/.../theos.po ] [..][x]  |
|                       | CD-ROM, PC disk, Shared folder   [..][x]  |
|                       | Window    [2x v] Full screen [ ] CRT [ ]  |
|                       | Extra options [                       ]   |
| [New] [Copy] [Delete] |                  [Revert] [Save] [Switch] |
+-------------------------------------------------------------------+
```

- The slot choices come from one shared table, also used by the Slots
  window and the Launcher's edit window, so a new card is added once.
- `..` opens the file browser; `x` empties the field. A missing file is red.
- **Switch** = Save, then switch as in section 4.
- Launcher-only keys (cover, description, plays) are kept as they are.
- Delete moves the bookmark file and its `.data/` folder to the Trash.

## 7. The start chooser

When EmuBuddy is started on its own (double-click, Dock, Start menu: **no
command-line options**), a start chooser opens before the IIgs is turned on.
A start with options - the Launcher (it always passes `-profile` and more),
a script, or a disk image opened from the Finder - skips it and starts as
today.

```
+-- Start EmuBuddy -------------------------------------------------+
| Recent                                                            |
| > Theos              today 14:02   ROM 03 · 4 MB · SCSI · theos.po |
|   Setup of 10 Dec    yesterday     ROM 03 · 8 MB · CE GS · eyes.hdv|
|   My Setup           8 Dec         ROM 03 · 8 MB · 2 disks         |
|   ... (up to 10)                                                  |
| Bookmarks                                                         |
|   5 to 12   C64Can   Civilis   Conquer 3 Sandstorm   Theos  ...   |
|                                                                   |
| [x] Show this at start   [Save as Bookmark] [Edit] [New]  [Start] |
+-------------------------------------------------------------------+
```

- **Recent = the last 10 setups run, newest first, and the newest is
  selected**, so Return just carries on where you stopped. Double-click or
  Return starts the selection; Escape starts My Setup.
- A recent entry is one of three things:
  - a **bookmark** you ran (the entry points at its file);
  - **My Setup** (your normal `~/emubuddy.config`);
  - an **unsaved setup**: a run you changed by hand (slots, disks, RAM...)
    and never saved as a bookmark. When EmuBuddy quits, or switches away
    from it, it keeps a copy: a profile plus its battery RAM, in
    `.../EmuBuddy/Recent/` (not in `Profiles/`, so the Launcher does not
    list them). Its name is "Setup of <date time>".
- **Save as Bookmark** turns an unsaved setup into a real bookmark (asks for
  a name, moves its file and battery RAM into `Profiles/`).
- The list is kept in `.../EmuBuddy/Recent/recent.txt` (path and time per
  line). The same setup twice (same ROM, RAM, slots, disks) is one entry,
  moved to the top. With more than 10, the oldest unsaved setup's files are
  deleted (they are automatic copies; bookmarks are never deleted, they
  just leave the list).
- **Show this at start** off = EmuBuddy starts the newest recent setup
  straight away, as today. Bookmarks > Start Chooser... opens it again and
  has the same box.
- Each line shows ROM, RAM, the notable cards and the startup disk, so
  unsaved setups can be told apart.
- Starting from the chooser is the first "switch" (section 4) done before
  power-on: same code, nothing new to test twice.

## 8. Phases

**Phase 0 - shared profile code. ✅ (2026-12-11)** EmuBuddy builds the
Launcher's `launcher/src/profile.c` and `lang.c` as its own small library
(`eb_profile` in `emubuddy/src/CMakeLists.txt`), so it works with
`-DEMUBUDDY_WITH_LAUNCHER=OFF` too; the files stay where they are and the
Launcher is unchanged. New `emubuddy/src/bookmarks.c/.h`: the folder (same
rule as the Launcher, `EMUBUDDY_PROFILES` included), the list sorted by name,
each bookmark's `.data` folder and command line. Test aid
`EMUBUDDY_BOOKMARKS_LOG=1` prints them at start. Checked: for copies of all
33 of Wally's profiles EmuBuddy gives exactly the Launcher's command line;
the Launcher's profile, lang and attract tests pass.

**Phase 1 - switching engine. ✅ (2026-12-11)** `bookmarks_switch(i)` in
`bookmarks.c` (-1 = My Setup):
1. the machine we leave is saved to its own file;
2. the bookmark's command line goes through `emubuddy_cli()` again
   (`emubuddy_cli_reset()` makes it re-runnable);
3. power off: `iwm_reset()` stops a spinning drive (no "drive busy" wait),
   all disks out, `config_clear_overrides()` + `config_reset_defaults()`
   (every setting back to its start value, from the table's defaults);
4. the bookmark's file is read (`config_seed_bookmark()` copies My Setup
   into an empty one, without disks), its disk lines are skipped
   (`g_cfg_skip_disk_lines`: disks come from the bookmark), then the
   bookmark's settings on top;
5. PC Transporter, ComputerEyes and Uthernet are set up again;
6. `load_roms_init_memory(); do_reset();` (ROM, RAM size, slot 7 ROM);
7. shared folders, window size (`sdl_set_window_scale`), full screen,
   title.
Missing disk/ROM/folder files stop the switch before anything changes.
Saving: a bookmark run (switched to, or started by the Launcher with
`-profile` and `-cfg`) now saves into the bookmark's own file
(`g_config_bookmark`); `~/emubuddy.config` is not touched; other one-off
command-line runs still save nothing. `-ramsize` is now a setting
(`-g_mem_size_exp`), not `-mem`, so the 8 MB default stays the default.
"My Setup" = the config found at start (`config_home_path()`).
Test aids: `EMUBUDDY_BOOKMARK="name@frame;My Setup@frame;log@frame"`,
`EMUBUDDY_BOOKMARKS_LOG=1` (prints `bmstate:` lines: ROM, RAM, speed,
cards, disks, battery RAM checksum).
Checked headless on copies: My Setup -> TestB (1 MB, 8 MHz, CE GS, slot 7
empty, 3.5" disk) -> My Setup -> TestB -> TestA (4 MB, 2.8 MHz, Uthernet II,
Mockingboard, SCSI + 3.5"): every value right after each switch, the right
disk boots, a switch during booting works, battery RAM is per bookmark and
My Setup gets its own back, My Setup's file keeps its settings, a missing
disk stops the switch; a Launcher-style start copies My Setup into the
empty bookmark file and saves there; `-ramsize 2M -mhz 8` alone still
saves nothing.

**Phase 2 - Bookmarks menu. ✅ (2026-12-11, needs Wally's check in a real
window)** New menu between Disks and Machine (drawn bar and Mac menu bar,
same table in `ui_app.c`): My Setup, the bookmarks (up to 40, sorted; the
running one has a check mark), "Ask Before Switching". The list is read
again when the Profiles folder changes (checked once a second). Picking one
asks "Switch to X? The running IIgs is turned off..." with "Don't ask
again"; that setting is one for all bookmarks, in
`<Profiles>/bookmarks.settings`, and the menu item turns asking back on.
Save Current Setup and the Bookmark Editor come in phases 3 and 4.
Test aid: `EMUBUDDY_OPEN=bmask:<name>` opens the question.
Checked headless (drawn bar): menu shot with the check mark on a
Launcher-style TestB run; question shot; clicks on Don't ask again +
Switch (switches, setting saved), on a bookmark in the open menu (switches
at once), on Ask Before Switching (setting back to ask).

**Review fixes (2026-12-11, after a code review of phases 0-2):**
- A failed switch changes nothing: the command line runs as a transaction
  (`emubuddy_cli_switch`: on an error the old title, quitshot, flags and
  lists come back; `-help`, `-validate`, `-showconfig` in a bookmark are
  errors, never `exit()`). Missing files (now also `rompath`) and a
  `.data` folder that can't be written are found before anything happens;
  a refused bookmark gets no `.data` folder.
- `~/emubuddy.config` can't get a bookmark's settings: the core cuts the
  config name to its basename only when the chdir into its folder worked.
- Switching goes by name, not list position (the question, the menu's own
  copy of the names), and runs in `app_tick`, not inside a window's draw.
- The menu notices a bookmark changed in place (a rename by the Launcher):
  the rescan looks at every file's time and size, not just the folder.
- The drawn menu (Windows/Linux) shows only what fits on the screen, then
  "More Bookmarks..." opens a list of all of them (`EMUBUDDY_OPEN=bmlist`).
- After a switch the host bridge comes back (`ui_auto_bridge`), and
  `-resolution`/`-scale` apply (`sdl_switch_window`).
- Mac menu: Quit/About are matched by their exact labels, so a bookmark
  called "Quit..." or "About..." is safe.
- `-mem` is a setting now too, so it no longer changes the default RAM.
- Old KEGS start-only flags in `extra` (`-bw`, `-dhr140`, ...) are skipped
  on a switch instead of eating the next option.
- The ROM is loaded once per switch (`g_cfg_no_rom_reload`).
- Relative disk paths in a bookmark are checked from its `.data` folder
  (where EmuBuddy opens them); a relative `EMUBUDDY_PROFILES` is taken from
  the folder EmuBuddy was started in.
- `-profile` names up to 199 characters; `-profile` without `-cfg` counts as
  My Setup (that is the file it saves to).
- A Launcher start with no `~/emubuddy.config` no longer creates an empty
  one, and creates the bookmark's `.data` folder if it is missing.
- bookmarks.c uses SDL's file calls (UTF-8 paths on Windows too). Still
  open: `profile.c` (shared with the Launcher) and the core use `fopen`, so
  a Windows user name with letters outside the code page may break both.
- Older bug fixed on the way: recent disks 1-5 in the Disks menu had the
  same command numbers as the bridge, skin and auto-share commands (now
  80-89).
Checked headless again: the whole switch sequence, a missing disk, `-help`
in extra, a `.data` that is a file, Launcher start with and without a home
config, `-mem` alone, the menu with 45 bookmarks, the More window, a rename
while running; the Launcher's tests pass.

**Phase 3 - Save Current Setup as Bookmark.** ✅ Name question, reads the
running machine into a profile, copies the battery RAM into `.data/`. Test:
save, switch away, switch back: same slots, disks, RAM, speed, battery RAM.

Done:
- Bookmarks > "Save Current Setup as Bookmark..." (top of the menu) opens a
  small window with a name field. The field holds the running bookmark's
  name, so Save updates it. An existing name shows "Replace" plus a note.
  Return saves; Escape closes the window.
- `ui_textfield` / `ui_textfield_focus` in ui.c is the toolkit's first text
  field. While it has the keyboard, keys and typed text go to it, not to the
  IIgs. It handles UTF-8, Backspace, Delete, the arrows, Home/End and Cmd+V
  paste. The editor (phase 4) uses it too.
- `bookmarks_save_current(name)` writes:
  - the profile: rom (only if absolute), ramsize, mhz, sl1-4 and sl7 card
    names, mbspeech (only with a Mockingboard or Phasor), fujinet,
    hsscsirom, flop1-4, hard1-7, pcflop1, share (not the automatic
    "EmuBuddy Files" folder), scale, fullscreen, crt, statusbar, scanlines.
    Other keys of an existing profile (cover, description, extra ...) stay.
  - `<name>.data/emubuddy.config`: the running machine's settings and
    battery RAM (written through the normal config writer, then the running
    file name is put back).
  - A new name follows the editor's rule (phase 4: no /, no leading dot or
    space; on Windows also none of \ : * ? " < > |); the folder is made
    before the profile is written, so a refusal leaves nothing behind.
- Test aids: `EMUBUDDY_BOOKMARK="save:name@frame"`, `EMUBUDDY_OPEN=bmsave`
  (or `bmsave:name`); `EMUBUDDY_CHARS` now sets the key code too and takes
  text "-" for a key with no text ("Return:-"), so it can type into the field.
- Tested headless: TestA, TestB and My Setup saved as SavedA/B/Mine, then
  switched away and back to each: the same ROM, RAM, speed, serial, slot
  3/4/7 cards, disks and bridge; battery RAM lines identical to the source;
  cover/description of an existing profile kept on Replace; typing a name
  (with Backspace and the arrows) and Return saved it; bad names refused.

**Phase 4 - Bookmark Editor.** ✅ Section 6, with the shared slot table.
Test with `EMUBUDDY_OPEN=bookmarks`, window shots, edit/save/reload; unknown
keys survive.

Done:
- Bookmarks > "Edit Bookmarks..." opens the editor (`ui_bmedit.c`), on the
  running bookmark. It is 700 x 450, so it fits the smallest EmuBuddy
  screen (704 x 502, a fresh setup); the sketch above was too wide for it.
  Left: the list with New, Copy, Delete. Right: the name, then three pages:
  - Machine: the nine choices, Full screen / CRT effect / Status bar, Extra
    options.
  - Drives: ROM, 3.5" 1-2, 5.25" 1-2, CD-ROM, PC disk, shared and bridge
    folder.
  - Hard Disks: 1-7.
  Each file row has ".." (chooser) and "x" (empty); a missing file has a red
  label, and its page says "(!)". Bottom right: Revert, Save, Switch.
- The choices come from `g_profile_choices` in launcher/src/profile.c; the
  Launcher's edit window now fills its table from it too (no change in what
  the Launcher shows or writes). The Slots window keeps its own table: it
  works on the running machine's settings, not on profile words.
- A key that is not set shows nothing chosen (My Setup's setting is used)
  and stays unset; a value the table doesn't list (an alias like
  "mockingboarda") is kept. Keys the editor doesn't show (cover,
  description, plays, hsscsirom ...) are kept.
- Save checks a new or changed name: not taken, no leading dot or space,
  no / (on Windows also none of \ : * ? " < > |); a name that is there
  already (a Launcher name like "Zork: I") is kept as it is. It checks
  the values with profile_build_args. Renaming renames the `.data` folder;
  for the running bookmark the settings file and the title follow. Copy
  takes the battery RAM along on its first Save. Switch saves first, then
  switches as the menu does (with the question unless turned off).
- Leaving unsaved changes (another bookmark, New, Copy, closing the window)
  asks "Save the changes to X?" (Don't Save / Cancel / Save).
- Delete asks, then moves the file and its `.data` folder to the Trash
  (Mac); elsewhere into `<Profiles>/Deleted Bookmarks/` with ".deleted"
  added, so no scan takes it for a bookmark. The running
  bookmark can't be deleted.
- Toolkit: a click outside the window of the text field that has the
  keyboard gives the keys back to the IIgs; a window wider than the screen
  is not put left of the edge.
- Test aid: `EMUBUDDY_OPEN=bmedit` or `bmedit:name`.
- Tested headless with clicks and typed keys: edit memory and slot 3,
  rename (file and folder renamed, old file gone, cover/description kept);
  Copy (same battery RAM); the unsaved question with Cancel and Revert;
  Delete (file and folder gone from Profiles); Switch from the editor
  (also after a Delete); renaming the running bookmark (settings file
  follows); New + 4M + Save + Switch (settings seeded from My Setup, 4M);
  edit the running bookmark, Save, Switch (4M became 8M); "Zork: I" saved
  as it is, a / in a new name refused; window shots at 704 x 502 and
  1276 x 877. Launcher tests 5/5 (its edit window was not opened).

**Phase 5 - start chooser and recent setups.** ✅ Section 7: the chooser,
`Recent/` with unsaved setups kept on quit and switch, `recent.txt`, Save as
Bookmark, "Show this at start", Bookmarks > Start Chooser.... Test: start
with no options in a scratch HOME (chooser shows, newest selected, Return
starts it); start with options (no chooser); run an unsaved setup, quit,
start again (it is first in Recent); 11 setups (oldest unsaved one deleted,
bookmarks kept); Save as Bookmark (file moves to Profiles/, battery RAM
with it).

Done:
- `recent.c`: `Recent/recent.txt` (time, kind M/B/S, ref), up to 10, newest
  first; a later note is always newer, even in the same second. Past 10
  the oldest leaves; an unsaved setup's files are deleted then, a
  bookmark only leaves the list.
- Unsaved setups ("Setup of 11 Dec 22:55", files `setup-<time>.*` with a
  `.data` folder) come from:
  - a run started with options that is not a bookmark (a file opened, a
    script), kept when it ends (quit or switch);
  - My Setup: its state at start is kept in `.pending`; if the machine
    (ROM, RAM, slots, disks) changed by the end, that old state becomes an
    unsaved setup under My Setup. Unchanged: `.pending` is deleted.
  The same machine twice is one entry (moved up). A recent setup that
  runs is updated from the machine when it is left.
- `ui_chooser.c`: "Start EmuBuddy" (700 x 450, fits 704 x 502): Recent
  (name, when, ROM - RAM - cards - startup disk) and Bookmarks; the newest
  is selected. Return or double-click starts, Up/Down move, Escape or the
  close box starts My Setup. The IIgs is paused until then (it has not run
  a frame), so a start is a switch without a question. Buttons: Show this
  at start, Save as Bookmark (unsaved setups: name asked, file and battery
  RAM moved to Profiles/, the entry becomes the bookmark), Edit (opens the
  editor on that bookmark), Start. No New button: the editor has one.
- At start: no options (a "-psn" from an old Finder doesn't count) and
  something to choose -> the chooser; "Show this at start" off -> the
  newest starts at the first frame. With options (the Launcher) -> no
  chooser; a Launcher bookmark is noted as that bookmark.
- Bookmarks > "Start Chooser..." opens it any time; Start then switches
  as the menu does (asks unless turned off). The setting is `chooser = 0/1`
  in `bookmarks.settings`.
- Front-window keys: `UiWindow.on_key` (Return, Escape, arrows).
- Headless runs (SDL_VIDEODRIVER=dummy) skip the chooser unless
  `EMUBUDDY_CHOOSER=1`, so test scripts don't wait; `EMUBUDDY_CHOOSER=0`
  turns it off anywhere. `EMUBUDDY_OPEN=chooser` opens it.
- Tested headless: plain start (My Setup noted, nothing kept); option run
  (kept with its RAM, card and disk); the chooser shot (paused, newest
  selected); Return starts it, Escape starts My Setup; Slots change of My
  Setup keeps the old state under My Setup (twice); the same setup twice
  is one entry; 11+ setups (oldest copies deleted, TestA's file kept);
  Save as Bookmark (moved, entry turned into the bookmark); menu chooser
  switch; chooser off starts the newest; option and Launcher starts show
  no chooser.
- My Setup is always in Recent (added at the end if the list has none),
  so on the first start after the update Return starts it.
- While the start chooser waits, the picture is blank (no "PAUSED"). A
  switch from the menu or the editor, or a file dropped or opened from the
  Finder, makes it go away: the switch runs, or My Setup runs with the file.
- Renaming a bookmark in the editor renames its recent entry; a deleted
  bookmark's entry is just not shown.
- A headless run (dummy video) keeps no recent setups unless it has its own
  folder (EMUBUDDY_PROFILES), so test runs never reach the real list.
- More tests: empty Recent + Return (My Setup); a switch while the chooser
  waits (it goes, TestA noted); a disk dropped while it waits (My Setup
  with the disk, the old state kept); headless without a folder writes
  nothing; a rename in the editor follows in recent.txt.

**Phase 6 - manual, README, CLI.md, release.** Bookmarks section with a
picture, index, troubleshooting. Release (1.6.0) only when you say so.

Docs done (release still open):
- Manual: new Chapter 9 "Bookmarks" (the menu, making a bookmark, the
  Bookmark Editor, the start window) with three pictures
  (`img/menu-bookmarks.png`, `img/bookmarks-editor.png`, `img/chooser.png`,
  taken headless at 704 x 502 with example bookmarks); the Launcher and the
  command line moved to Chapters 10 and 11, references renumbered. Chapter 1
  names the Bookmarks menu and the start window; Appendix A has three
  troubleshooting rows; Appendix B lists `Profiles` as bookmarks and the
  new `Recent` folder. Index: bookmarks, Bookmarks menu, Bookmark Editor,
  battery RAM, My Setup, Recent list, start window, Save Current Setup as
  Bookmark. PDF rebuilt (80 pages).
- README: a feature line and a "Bookmarks" section before the Launcher.
- CLI.md: "Bookmarks and the start window" (which starts skip it,
  `-profile`, `Recent/`, `EMUBUDDY_CHOOSER`, headless rules).
- Lists (`ui_list`) now end a column that does not fit with "..." instead
  of cutting it at the edge (seen in the start window's details).

## 9. Tests (headless, on copies)

- Scratch HOME and a scratch Profiles folder (`EMUBUDDY_PROFILES=dir`, as
  the Launcher has); copies of disk images only; never your own profiles.
- Each switch is checked for: ROM version, RAM size, every slot's card,
  every drive's file, speed, battery RAM bytes in the right config file.
- Many switches in a row (memory and open files do not grow).

## 10. Still open (small, will ask when we get there)

- A new bookmark with no battery RAM yet: start fresh, or copy My Setup's?
  (Proposed: copy My Setup's, so the Control Panel looks as you are used to.)
- Things that only change at program start (borderless window, high DPI,
  software renderer) are not bookmark keys; if a bookmark's `extra` holds
  one, EmuBuddy says it will apply next time.

## 11. Audit fixes (2026-12-12)

A second audit (Fable) of phases 0-6; all fixed:
- Recent: the switch target is kept apart from what runs (`g_next_ref`),
  so a refused switch no longer writes the running machine into the target
  setup; names and refs are copied before the list is reread (no wrong
  name, no My Setup mix-up); "is it running" goes by ref. Setup files get a
  unique base (`setup-<t>-2` ...) and a unique title ("... (2)"); renames
  are checked. Gone entries leave `recent.txt`.
- Switching: the command line is checked (`emubuddy_cli_check`) before the
  running machine is left; a refused bookmark leaves no `.data` folder.
- Start chooser: keys go to a window only after it was opened or clicked
  (`g_key_win` in ui.c), so Return typed for the IIgs no longer starts the
  menu-opened chooser. With "Show this at start" off the newest waits 30
  frames, paused, so a disk opened from the Finder starts My Setup instead.
  Pause is ignored while the chooser waits. My Setup is not check-marked
  while an unsaved setup runs. On Windows the suggested name has no colon.
- Editor: Save writes to the file the bookmark came from; a name whose file
  belongs to another bookmark is refused; a rename renames the file (case
  changes work), moves paths inside `<name>.data/` along, puts things back
  if a step fails, and follows in the window title; Full screen, CRT and
  Status bar compare by meaning (no false "changed"); `statusbar = off` is
  read as off; longer name and extra fields; a new bookmark doesn't take a
  deleted one's battery RAM. Delete trashes the profile and the battery RAM
  file only; disks and pictures in the folder stay. Off the Mac the
  messages say "Deleted Bookmarks", not Trash. Running checks ignore case.
- Names can't end with a space (or a dot on Windows). Profile values with
  " #" or spaces at the ends are written in quotes and read back as they
  were (profile.c, with a Launcher test).
- Writing another config file no longer marks the running one for saving.
- Docs: what stays with a bookmark (Control Panel; cards and disks only
  via Save Current Setup), Drives page contents, Start Chooser and the box,
  Finder opens, menu name.
- Not changed: Save Current Setup keeps one shared folder (a profile has
  one `share` key).
- Tested headless: two setups in one second; refused switch between
  unsaved setups; switch after My Setup changed; keys after a click on the
  IIgs screen; Finder drop with the chooser off, and without; " #" disk
  round trip; editor not "changed" after Save Current Setup; rename with a
  disk inside `.data`; refused option; trailing-space name. Delete was not
  run (it would use the real Trash). Launcher tests 5/5.
