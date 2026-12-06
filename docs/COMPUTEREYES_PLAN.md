# ComputerEyes/2 video digitizer: plan

ComputerEyes/2 (Digital Vision, mid-1980s) is a slot card for the Apple II that turns a video signal (a camera, a VCR)
into a black-and-white picture on the Apple. Its software scans the picture one column at a time and reads each pixel's
brightness as a series of yes/no answers ("darker than this level?"). A scan takes several seconds; the subject has to
keep still.

In EmuBuddy the video signal comes from **the computer's camera**, or from a **picture file**. The IIgs then "takes a
photo" with its own 1980s software.

## 1. Decisions

| Question | Decision |
|---|---|
| Where the card's behaviour comes from | MAME's card, `src/devices/bus/a2bus/computereyes2.cpp`, by R. Belmont, **BSD-3-Clause**, ported to C like the PC Transporter. Credit in the manual and the About text. |
| Card ROM | None: the card has no ROM. Everything is done by the Apple II software. |
| Picture source | The computer's camera through **SDL3's camera API** (`SDL_OpenCamera`, in SDL 3.4: AVFoundation on the Mac, Media Foundation on Windows, V4L2 on Linux), or a picture file (for tests, and for people without a camera). |
| When the picture is taken | Like MAME: the moment the software switches the interface on (`CER1` bit 7 goes from 1 to 0), EmuBuddy grabs one camera frame and keeps it as a 280 × 193 grey picture for that scan. |
| Slot | To be decided after the software is found (phase 0): it may expect one slot. Until then, offered in slots 2, 3 and 4 in the Slots window, CLI `-sl<n> ceyes2`. Default stays empty. MAME offers the card for the II+ and IIe, **not** in its IIgs slot list. |
| Camera permission | The Mac asks the first time. The app's Info.plist gets `NSCameraUsageDescription` in the same post-build step as `NSLocalNetworkUsageDescription` (`emubuddy/src/CMakeLists.txt`). There is no hardened runtime, so no entitlement is needed. The camera is opened only while the card is in a slot, and closed when it isn't used. |
| Software | **Not shipped.** Downloaded only with the user's permission, into a reference folder outside the repository. |

## 2. The card (from MAME's source)

Only three registers in the slot's I/O space ($C0n0–$C0n2) are used; the rest read 0.

| Register | Read | Write |
|---|---|---|
| `CER0` $C0n0 | bit 0: the capture bit (1 = this pixel is darker than the current level); bit 4: sync (0 during horizontal or vertical sync); bit 5: test bit (echoed when bit 7 was written); bit 6: the monitor relay as written | bits 0–3: brightness; bit 6: monitor relay; bit 7: test mode |
| `CER1` $C0n1 | as written | bits 0–3: contrast (stored, unused by MAME); bit 7: interface **off** when 1. Going from 1 to 0 takes the picture and starts at column 0. |
| `CER2` $C0n2 | as written | any write starts the next column of 192 pixels and resets the level |

How a scan reads:

- Each pixel is read 7 times at falling levels ($E0, $C0 … $20).
- The 7th read moves on to the next pixel down.
- After 192 pixels the column is done, and the next write to `CER2` starts the next column, up to 280 columns.
- The picture is 280 × 192 (Apple II hi-res), 8 grey levels.
- MAME's grey value is 0.2126 R + 0.7152 G + 0.0722 B.
- **Sync:** MAME derives the sync bit from a 1 MHz video beam (65 cycles per line, 262 lines), from the emulated time. EmuBuddy uses the same, from its own cycle count.
- **A quirk to fix:** MAME picks the pixel's row from the beam position (`v - 2`), not from its own row counter, and doesn't check the bounds. EmuBuddy clamps it, and checks against the real software which row it should be (phase 0).

## 3. Phases

| Phase | Work | Done when |
|---|---|---|
| 0 | **Software and manual.** Find Digital Vision's ComputerEyes/2 disk and manual. With the user's permission, download them into a reference folder. Find out: the slot it expects, whether it runs on a IIgs, whether it needs 1 MHz, and its picture formats (hi-res, double hi-res, Super Hi-Res, Print Shop). Also look for "ComputerEyes GS", which a Syndicomm catalogue lists with Super Hi-Res saving: is that this card with other software, or a different card? | We know which disk to test with and what it expects, or we know there is none and write our own capture program (6502, a few hundred bytes, like `reference/sstest` for Second Sight). |
| 1 | **The card** in `emubuddy/src/ceyes2.c`: the registers, the scan and the sync timing, with a **picture file** as the source (`-ceyes2pic <file>`, BMP, or PNG if SDL 3.4 reads it). Slots window entry, `-sl<n> ceyes2`. | Headless: the software (or our program) scans a test picture, and the hi-res screen shows it in 8 grey levels. A gradient picture gives 8 even steps. |
| 2 | **The camera**: open the first camera when the card is in a slot, keep the newest frame, and take it when the scan starts. Choosing the camera, and switching between camera and picture file, in the Slots window. If no camera, or permission is refused: a message, and a grey test picture. | In a real window, the IIgs takes a photo from the Mac's camera. The permission question shows once with the text from Info.plist. |
| 3 | **The monitor relay** (`CER0` bit 6), optional: on a real card it switches the monitor to the camera picture, to aim the camera. EmuBuddy could show the live camera picture in the window while the bit is on. | Aiming works as on the real card. |
| 4 | **Manual and homepage**: a section on the card (camera, picture file, permission, the slot), the Slots window picture, a homepage card "Take photos with the IIgs". | Manual PDF rebuilt; released with the next version. |

### Phase 0 findings (2026-12-06)

- **Downloaded** (user's OK) into `/Applications/Emulatoren/Apple IIgs disks/ComputerEyes/` (not published): "Computereyes System Software (Digital Vision)(1984)", a DOS 3.3 disk. It is **ComputerEyes Executive, Revision 4.0, 1985, Print Shop compatible**, with normal, 4-level, 8-level and "direct graphic" capture, and five sample hi-res pictures (NAN, GARFIELD, GRANDMA, SALLY, HERMAN). Its driver `CEDRIVER.P` (loaded at $8000, 2470 bytes) uses only the **game port**: annunciators $C058–$C05F and buttons $C061/$C062. So it is for the **first ComputerEyes**, which plugged into the game port, **not** the ComputerEyes/2 slot card that MAME emulates. Files extracted to `files/` there.
- **Downloaded next** (user's OK), into `ce2/` and `gs/` there:
  - **ComputerEyes/2 demonstration disk** (ProDOS, 140 KB, "COMPUTEREYES/2 DEMO, STARTUP V1.0, 9/86"). It "uses the actual ComputerEyes/2 menu structure", with sample hi-res and double hi-res pictures. Its `ML1` (at $7800) reads and writes the slot registers $C0n0, $C0n1 and $C0n2, the three registers of MAME's card. Whether the demo really captures with a card present, or only shows pictures, is to be tried once the card works.
  - **Color ComputerEyes GS manual** (1989, 36 scanned pages, no text layer). This is a **different, colour card for the IIgs**: 6-bit A/D for red, green and blue, 320 × 200 colour or 320/640 × 200 grey in Super Hi-Res, GS/OS software, any slot set to "Your Card" (slots 3 and 4 work with "Built-in"). One column per frame, so about 6 s for a picture. "Raw data" files are 192,256 bytes: 64,000 red, 64,000 green, 64,000 blue (6 bits each), then 256 bytes of settings.
  - **Color ComputerEyes IIgs demo** (800 KB). The demo itself is a *simulation*, in BASIC. But its driver `DRV.COL` ($6200, 11,384 bytes, 65816 code) holds a real capture loop. It:
    - writes a channel select to $C0n0 (values $80, $20, $40, ORed with settings);
    - waits for sync on bit 7 of $C0n0;
    - reads a 6-bit sample from $C0n1;
    - sets the IIgs speed register $C036 around it.
  
  The disk also has a raw picture (`VIVIAN`) and 14 colour pictures. No emulator has this card, so its protocol would have to be read from `DRV.COL`.
- Helper: `prodos.py` there reads ProDOS files from .po and DOS-order .dsk images. `da65` (cc65) is installed for disassembly.

### Phases 1 and 2 status (2026-12-06)

- **Phase 1 done, tested headless.** The demo's BASIC only *simulates* scans ("exact simulations of actual acquisitions") and never touches the card. But its `ML1` ($7800) is Digital Vision's real driver, with a jump table: $7800 finds the card (the test bit), $7803 hi-res single-level, $7806 hi-res multi-level. A copy of the demo disk with one STARTUP line changed (`POKE 30783,48: CALL 30720: HGR: CALL 30726`) runs the real capture code. Both modes give the test picture (grey ramp, inverted circle, black band) and a photo correctly, across the full width.
- **How the real software reads** (from `ML1`), and what EmuBuddy does differently from MAME:
  - It waits for vertical sync, then reads **one pixel per scan line**, at 1 MHz (each loop is 65 cycles), so **one column is one video frame**.
  - Multi-level: 7 reads, then a `CER2` write; 140 columns. Single-level: a `CER2` write, then 1 read; 280 columns.
  - EmuBuddy takes each pixel's column and row from the count of `CER2` writes (193 per column in both modes), not from the video beam: started from the Finder, the software's loop drifted behind the beam and the bottom rows fell off the picture.
  - MAME moves to the next column after 192 pixels of 7 reads each. With single-level that never happens, and with multi-level it covers only the left half of the picture. EmuBuddy finds the mode from the first pixels (1 or 7 reads), and uses 2 picture columns per column in multi-level. Single-level compares against the middle level ($80).
  - The camera is on only while the software uses the card, and off 10 s after. Its first frames are dark, so a scan waits until it has run for a second (at most 4 s).
- **Speed:** the software needs the 1 MHz timing. At 2.8 MHz the picture is diagonal stripes. While the interface is on (`CER1` bit 7 = 0), EmuBuddy runs the IIgs at 1 MHz (`g_ceyes2_scanning`, one test in `sim65816.c`), then goes back to the chosen speed. Tested at the default ZipGS 16 MHz.
- **Phase 2 done, tried by hand 2026-12-06 (a photo from the Mac's camera):** `sdl_ceyes2.c` opens the first camera while the card is in a slot and no picture file is set, keeps its newest frame as grey (the middle 4:3), and the card takes it when a scan starts. `NSCameraUsageDescription` is set in the app's Info.plist. A picture file (`-ceyes2pic`, BMP or PNG) is used instead of the camera when set. The Slots window has a **Picture...** button (it becomes **Camera** once a picture is set) and a line saying where the picture comes from.

### Three cards, and which first

| Card | Picture | Emulation to port | Software |
|---|---|---|---|
| ComputerEyes (game port, 1984) | hi-res, 8 grey levels | none | full program (Executive 4.0) |
| ComputerEyes/2 (slot, 1986) | hi-res/double hi-res grey | **MAME's** | demo disk only |
| Color ComputerEyes GS (slot, 1989) | **Super Hi-Res colour** | none | demo with the real driver; the real program not found |

## 4. Risks and open points

- **No software found** (phase 0). Then our own capture program is the only way to use the card, which is much less fun. That is the first thing to settle.
- **Speed:** the software may count on a 1 MHz Apple II for its timing. On a IIgs at 2.8 MHz or with ZipGS it may scan wrongly. If so, the scan needs the IIgs slowed down (as the real IIgs did for slot cards), or a note to choose 1 MHz.
- **Windows and Linux:** SDL's camera API exists there, but only the Mac will be tried by hand; the others only pass CI's start test.
- **Camera picture shape:** cameras give 16:9; the card wants 4:3 (280 × 192). Crop the middle, as a video camera of the time would have shown.

## 5. Sources

- MAME, `src/devices/bus/a2bus/computereyes2.cpp` and `cards.cpp` (option `ceyes2`), BSD-3-Clause, R. Belmont: https://github.com/mamedev/mame
- Internet Archive, "Computereyes System Software (Digital Vision)(1984)": https://archive.org/details/a2_Computereyes_System_Software_Digital_Vision_1984 (possibly the first, non-/2 ComputerEyes; to be checked in phase 0)
- apple2history.org, peripherals chapter (ComputerEyes, ComputerEyes GS): https://www.apple2history.org/history/ah13/
- SDL3 camera API: `SDL_camera.h` (SDL 3.4.22 installed here)
