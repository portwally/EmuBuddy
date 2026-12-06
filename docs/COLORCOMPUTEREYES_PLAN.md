# Color ComputerEyes GS: plan

The Color ComputerEyes (Digital Vision, 1989) is a slot card for the Apple IIgs that turns a video signal into a
**Super Hi-Res colour picture**, 320 × 200. It is the IIgs successor of the ComputerEyes/2, which EmuBuddy already has
(`docs/COMPUTEREYES_PLAN.md`). The card is simple: a TV colour decoder (TDA3330) turns the video into red, green and
blue, and a 6-bit A/D converter samples the one colour the software picks. The software does the rest: one column per
video frame, about 6 seconds for a picture.

In EmuBuddy the video comes from **the computer's camera** or a **picture file**, as for the ComputerEyes/2, and the
test is Digital Vision's own GS/OS program, **ComputerEyes 3.12**.

## 1. Sources

| What | Where |
|---|---|
| The software: `COMPUTEREYES/EYES` (S16, 109,566 bytes), "ComputerEyes Color Video Digitizer, Version 3.12, © 1989 Digital Vision, GS/OS version by Daniel Lovy", with `CONFIG.DAT` and a Super Hi-Res sample, `CLOWN` | `Computer Eyes Disk.po` (800 KB, volume TSCAN), from the Apple II Documentation Project. The user's copy is in the reference folder `/Applications/Emulatoren/Apple IIgs disks/ComputerEyes/gs/` (not published), the files in `gs/eyes-files/` |
| The card's registers, schematic, photos; a disassembly of `EYES` (6502bench SourceGen project); a small capture program for the Apple II+ | markadev, https://markadev.github.io/AppleII-RevEng/Digital-Vision-ComputerEyes-IIgs/ and https://github.com/markadev/AppleII-RevEng/tree/main/Digital-Vision-ComputerEyes-IIgs. **The repository has no licence:** it is used as a description of the card only; no code is copied. The disassembly's notes and labels are in `gs/eyes-disassembly-notes (markadev).txt` |
| The manual: "Color ComputerEyes GS" (36 scanned pages; chapter 6 describes a capture) | `gs/computereyesgs_manual.pdf`, `gs/pages/` |
| The demo disk with the driver `DRV.COL` (its capture is simulated; the driver holds a capture loop) | `gs/0375_Computereyes_demo.po`, `gs/DRV.COL.s` |

No emulator has this card.

## 2. The card (from markadev's page)

The registers are at `$C080 + slot × 16`:

| Register | Read | Write |
|---|---|---|
| 0 | bit 7: 0 during blanking (horizontal or vertical)<br>bit 6: SENSE, the value last written to bit 4<br>bits 5–0: the 6-bit sample of the chosen colour | bit 7: sample blue; bit 6: green; bit 5: red (one at a time)<br>bit 4: SENSE<br>bit 3: no colour (grey picture)<br>bit 2: "fast" horizontal scan (6 seconds)<br>bit 1: the camera's picture to the monitor (preview)<br>bit 0: reset the horizontal sweep (1 = held in reset) |
| 1 | — | any value: start one A/D conversion |

How `EYES` captures (from the disassembly's notes; `capture_rgb` and the routines after it):

- **Card detection** (`detect_card`): writes SENSE 0, 1, 0 and reads it back in bit 6. Otherwise "Cannot Find Card at Slot #".
- **Video detection** (`detect_video`): watches the blanking bit go 1 and 0 within a timeout. Otherwise "No Video Signal Detected".
- **The sweep:** clearing bit 0 starts the card's horizontal sweep. On the card, the sample point moves one step right **every video frame**, so a column is a frame. The software first skips some frames (`skip_left_side_column`, `left_blanking_width`).
- **Each column** (`wait_for_vsync`, then a fixed delay for the top edge): **one row per scan line**, 200 lines. On each line the program starts the next colour's conversion and reads the previous one: blue, red, green, blue … The first blue sample is thrown away. It runs at **2.8 MHz**; the program sets the IIgs speed itself (`$C036`): 1 MHz around detection, 2.8 MHz for the scan, its own speed afterwards.
- **320 columns**, 64,000 bytes per colour. A "fast" scan takes each column once (about 5.3 s at 60 frames a second). A normal scan takes each column twice and averages them (`capture_second_column`).
- Afterwards `range_calc_loop` finds each colour's lowest and highest value, and the program turns the data into a Super Hi-Res picture with a palette, or into grey (Capture B/W), double hi-res, Dazzle Draw format or **raw data** (192,256 bytes: red, green, blue, 6 bits each, and 256 bytes of settings).

## 3. Decisions

| Question | Decision |
|---|---|
| Whose code | EmuBuddy's own (`emubuddy/src/ceyesgs.c`), written from markadev's description and the disassembly's notes. No MAME code exists for it. Credit markadev in the manual. |
| Card ROM | None, as for the ComputerEyes/2. |
| Picture source | The same as the ComputerEyes/2 (`sdl_ceyes2.c`): the camera (on only while a program uses the card, warm-up, 4:3 crop) or a picture file. It grows a colour picture: 320 × 200 RGB next to the 280 × 193 grey one. |
| Where the row and column come from | **Counted conversions** (changed after phase 0, see section 6): every register 1 write is one sample; after the first (thrown-away) blue, each three are one row's red, green and blue; 200 rows make a column, and in a normal ("slow") scan each column is taken twice. The count restarts when bit 0 resets the sweep. This does not depend on the IIgs speed or on how exactly KEGS times the loop. The blanking bit still follows a made-up video timing, so detection and the frame waits work. |
| Speed | No forced 1 MHz: `EYES` sets `$C036` itself, and with counted conversions the speed does not matter. Check at ZipGS speeds that the wait for vertical blanking (a 1 MHz loop) still finds it. |
| The A/D's 9 µs | The sample is ready at once; the software's own delay is longer anyway. |
| Slot | `EYES` asks for the slot in its Configuration (its `CONFIG.DAT` starts with 7). The manual: any slot set to Your Card; slots 3 and 4 also with the built-in port. Slot 3 in the Slots window already has five choices; proposal: one **ComputerEyes** choice for slot 3 and a button for the model (**/2** or **Color GS**). CLI `-sl3 ceyesgs`. Ask the user. |
| Preview (bit 1) | Phase 3: show the camera's live picture in the window while the bit is on (View Video Input), as a monitor on the card's video out would. Shared with the ComputerEyes/2's monitor relay. |

## 4. Phases

| Phase | Work | Done when |
|---|---|---|
| 0 ✅ | **`EYES` in EmuBuddy, without the card.** Done 2026-12-06, see section 6. Make a System 6 hard disk copy with the `COMPUTEREYES` folder (or start the 800 KB disk). Does it start, does its Configuration take slot 3, does it say "Cannot Find Card"? Read chapter 6 of the manual and the disassembly around `capture_rgb`, `wait_for_vsync` and `precise_delay` for: the frames skipped at the left, the top delay, the sweep in fast and normal mode, and what bit 3 (grey) changes. | We know how it is started and what the card must answer. |
| 1 ✅ | **The card**, `ceyesgs.c`: the two registers, SENSE, blanking from the beam, the sweep (frames since reset), channel select, the 6-bit sample of the picture file at (column, beam line). Slots window and CLI. | Headless: `EYES` finds the card and a video signal, Capture Color scans a test picture (colour bars, a gradient, a circle) and a photo into Super Hi-Res, in both fast and normal mode; the colours, the edges and the shape are right. Capture B/W gives grey. |
| 2 ✅ | **The camera** for this card: colour frames from `sdl_ceyes2.c`. | In a real window, `EYES` takes a colour photo from the Mac's camera. |
| 3 ✅ | **Preview**: View Video Input shows the live camera in the window (both cards). | Aiming works. |
| 4 (manual, README ✅; homepage open) | **Manual, README, homepage**: a section next to the ComputerEyes/2 one, the software's source, the credit. | Manual PDF rebuilt. |

## 5. Risks and open points

- **GS/OS and the program's own checks.** `EYES` may check more than SENSE and blanking (for example how long a frame takes). Phase 0 and 1 find out.
- **Timing at 2.8 MHz.** KEGS runs "2.8 MHz" as about 2.5 MHz on average; if the program's per-line loop counts on exact cycles, rows may slip. The beam model then shows it at once (a slanted picture); counting conversions is the fallback.
- **Speeds above 2.8 MHz** (ZipGS): see Decisions.
- **Colour levels.** The real card's 6-bit values cover only part of 0–63, and `EYES` stretches them (`range_calc_loop`). EmuBuddy's values can use the full range; check that the picture is not too strong.
- **Windows and Linux**: as for the ComputerEyes/2, only the Mac is tried by hand.

## 6. Phase 0 findings (2026-12-06)

**`EYES` runs in EmuBuddy.** Test disk: a copy of the System 6 hard disk with `EYES` as `System/Start` and its
`CONFIG.DAT` and `CLOWN` next to it. It opens its Configuration dialog (Slot 7, Monitor Type Composite/RGB). Slot 3 is
accepted, and Image ▸ Capture Color then says **"Cannot Find Card at Slot #3"**, as expected without the card.

**Reading the code.** The program file (OMF) was loaded into one image the way markadev's project lays it out
(segment 3 holds the capture code; its addresses are the image offset minus `$B1EB`) and the capture routines
disassembled. What the card must do:

| Routine | What it does | What the card must answer |
|---|---|---|
| `detect_card` | At 2.8 MHz: writes `$01`, reads (bit 6 must be 0); writes `$11`, reads (bit 6 must be 1); writes `$01`, reads (bit 6 must be 0). Bit 0 stays 1 (sweep held in reset). | SENSE: bit 6 = the last bit 4 written. |
| `detect_video` | At 1 MHz: up to 256 reads for bit 7 = 1, then up to 256 reads for bit 7 = 0. Otherwise "No Video Signal Detected". | Bit 7 must change within about 2.5 ms each way: 1 during the picture, 0 in blanking. |
| `wait_for_vsync` | At 1 MHz: waits for bit 7 = 0, waits about 15 µs, reads again; if still 0 it is the vertical blanking (a horizontal one is shorter). Then `precise_delay` with the top setting (28: about 2.4 ms, roughly 36 lines). | Horizontal blanking shorter than ~12 µs, vertical blanking much longer. |
| `capture_rgb` setup | Builds the three register 0 values: blue `$80`, red `$20`, green `$40`, each ORed with `scan_options` (bit 3 grey, bit 2 fast, from Capture Settings), and patches them into the loops. Writes `scan_options` with bit 0 = 0: **the sweep starts**. | Start the sweep (and the sample count) when bit 0 goes 1 → 0. |
| Left edge | Waits for `left_blanking_width` (120) vertical blankings, twice as many in a slow scan: the sweep is still left of the picture. | Nothing (no conversions happen). |
| First column | Selects blue, triggers a conversion (register 1). Sets `$C036` = `$84` (fast). | — |
| Each column (`capture_next_column`) | `wait_for_vsync`, then 200 rows. Each row, three times: write register 0 (select the next colour), read register 0 (the previous conversion's 6 bits), write register 1 (convert), store, 6 NOPs. Order: select red / read blue / convert red; select green / read red / convert green; select blue / read green / convert blue. **The loop does not wait for a horizontal sync:** it is timed (with the NOPs) to take one scan line at 2.8 MHz. | The value read is the one converted at the previous register 1 write. Each sample belongs to the row in which it was converted: the blue converted at the end of row *y* is read at the start of row *y*+1 and stored as row *y* (the first blue goes in front of the buffer). |
| Slow scan (`capture_second_column`) | The same column again in the next frame, each value averaged with the first: `(old + new) / 2`. | In a slow scan the sweep moves every second frame. |
| End | After 64,000 rows per colour (320 columns), reads the last blue, finds each colour's lowest and highest value, writes `$01` (sweep reset). | — |

The data is stored a column at a time (index = column × 200 + row). The manual's chapter 6 matches: about 6 seconds
for 320 columns plus a second of set-up, one column per vertical scan, the sample point a delay after each horizontal
sync that grows slowly; the three colours are taken at the same point and held, and the A/D reads them one after the
other. "Slow" capture speed halves the sweep.

**Consequences for phase 1:**

- **Rows and columns by count**, not from the beam: the loop is only timed, not synchronised, so KEGS's slightly different
  2.8 MHz and any ZipGS speed would make the beam model drift. Sample number *n* after the sweep starts (the first is
  number 0, the thrown-away blue): row = (*n* − 1) / 3 mod 200 for *n* ≥ 1, colour = red, green, blue in turn, column =
  (*n* − 1) / 600, halved in a slow scan. The colour actually used is the one selected in register 0 at the
  conversion (bits 7–5), not the order, so a program that reads them differently still gets the right colour.
- **Bit 7 from a made-up video timing** on the emulated 1 MHz clock: 262 lines of 65 cycles, the first 20 lines vertical
  blanking, the first 11 cycles of each line horizontal blanking. Only detection and the frame waits use it.
- **Bit 3 (grey)**: the sample is the brightness for every colour.
- **Bit 1 (preview)** is never set by the capture; it belongs to View Video Input (phase 3).
- Picture source: 320 × 200 RGB, 6 bits a colour (0–63).

## 7. Phase 1 results (2026-12-06)

`emubuddy/src/ceyesgs.c`, wired like the ComputerEyes/2 (I/O hooks in `moremem.c`, reset, setting
"Color ComputerEyes GS slot", CLI `-sl3 ceyesgs`). The picture comes from `sdl_ceyes2.c`, which now also gives a
320 × 200 colour picture (picture file, `-ceyes2pic`, shared with the ComputerEyes/2; the camera's colour frame for
phase 2). Tested headless with `EYES` 3.12 at the default ZipGS 16 MHz:

| Test | Result |
|---|---|
| Capture Color, normal speed (`$04`) | 192,001 conversions (1 + 320 × 200 × 3), none out of the expected colour order. Colour bars, a circle and a grey ramp come out with the right colours, a round circle and straight edges. |
| Capture Color, Capture Speed slow (`$00`) | 384,001 conversions, picture the same. |
| Capture B/W (`$0C`: bit 3 grey) | A grey photo. |
| A photo in colour | Right; `EYES` picks 16 colours and stretches each colour's range (Auto Calibrate), so colours look stronger. |
| ComputerEyes/2 after the shared picture code changed | Unchanged. |

**Slots window:** a sixth choice in slot 3, **CE GS** (the user's choice, 2026-12-06); the ComputerEyes/2's label is
shortened to **CE/2** so the six fit. The status line under the slots names the chosen card in full and where its
picture comes from; the Picture.../Camera button serves both. The Launcher's slot 3 has `ceyesgs` too (its edit window is
20 points wider for it).

**A known difference:** the conversions are counted, so `EYES`'s left and top centring values (`left_blanking_width`,
the top delay) do not move the picture as they would on a real card. The whole picture file (its middle 4:3) is always
the scan.

## 8. Phase 2 result (2026-12-06)

In a real window (`build/EmuBuddy.app`, ZipGS 64 MHz, the user's own settings), `EYES` took a **colour photo from the
Mac's camera**: the user confirmed "my camera picture in colour". The camera code needed nothing new beyond phase 1
(both the grey and the colour picture are kept from each camera frame). The EYES test disk in the reference folder
hangs at boot without an Uthernet II (its system starts the network); start it with `-sl4 uthernet2`.

## 9. Phase 3: the preview (2026-12-06)

`EYES`'s View Video Input writes `$03` (preview bit 1, sweep held), hides the cursor, waits for a key or a click,
and writes `$01`. While bit 1 is on, the window shows the camera's live picture (640 × 480, 4:3, every camera frame),
or the picture file, the way Second Sight and the PC Transporter show theirs (`ceyes_preview_picture` in
`sdl_ceyes2.c`, drawn by `sdl_render_secondsight`, also recorded by Record Video). The camera stays on while the
preview is shown. The ComputerEyes/2's monitor relay (CER0 bit 6) does the same, but only while its interface is off,
so a scan never hides the screen; Digital Vision's routines never set it. Tested headless with a picture file; the
ComputerEyes/2 scans are unchanged. The user confirmed the live camera preview in a real window (2026-12-06).
