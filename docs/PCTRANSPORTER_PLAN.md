# PC Transporter: plan

A new card for `docs/CARDS_PLAN.md`. Written 2026-11-27; phases 0–6 done 2026-11-28.

The **PC Transporter** (Applied Engineering, late 1980s) is an IBM PC-XT on an Apple II card. It has:

- a **NEC V30** CPU (an 8086 with the 80186's extra instructions) at 7.16 MHz;
- **768 KB of RAM**, which the Apple II side can also read and write;
- PC-XT chips, mostly inside custom ASICs: an 8253 timer, an 8237 DMA controller, a speaker;
- **CGA video**, shown on a CGA monitor or on the IIgs's analog RGB monitor;
- a PC floppy controller, the **TransDrive**, for 360 KB 5.25" and 720 KB 3.5" PC disks;
- **hard disk emulation:** the PC's hard disk is a file (`MSDOSVOL`) on a ProDOS volume.

The card has no ROM of its own. Apple II software, the PC Transporter system disk, sets everything up: it loads
the V30's BIOS into the card's RAM, starts the V30, and then serves the PC's disk and keyboard. The design team
(The Engineering Department) included the Apple /// designer Wendell Sander and ProDOS author Dick Huston.

EmuBuddy would run MS-DOS and PC programs (CGA games, Windows 3.0) on the IIgs, as owners of the card did.

## 1. Decisions (proposed)

| Question | Proposal |
|---|---|
| Reference for the card | **MAME's `src/devices/bus/a2bus/pc_xporter.cpp`** (R. Belmont, reverse-engineered by Peter Ferrie, **BSD-3-Clause**). Since its rework on 2026-09-24, MS-DOS and Windows 3.0 run on it. Its notes describe every register (`$C800–$CFFF`, `$CF20–$CF37`). A BSD-3 port into GPL 3 EmuBuddy works, as with the Votrax: license file in the folder, credit in the manual. |
| V30 CPU | Port **MAME's NEC core** (`src/devices/cpu/nec/`: `nec.cpp`, `necinstr.hxx`, `necea.h`, `necmodrm.h`, `necpriv.ipp`; BSD-3) into `emubuddy/src/v30/`. MAME's card runs DOS on this exact core, V30 quirks included. Done in phase 1 as C++ with a C interface (`v30.h`), like `imagewriter.cpp`: MAME's instruction files stay unchanged in `v30/mame/`, and only the device and memory framework is replaced. |
| Fallback CPU core | A GPL-2-or-later or permissive C 8086/80186 core, e.g. PCem's or VirtualXT's. Use only if porting MAME's core turns out too large. Its license must be checked first. |
| PC chips | Written new in C, small: 8253 timer (3 counters), 8237 DMA (4 channels, as MAME's `PCXPORT_DMAC` variant), speaker, CGA 6845 + picture. MAME's 8259 is only a stub on this card: the Apple side software runs the interrupt controller and raises the V30's INT through `$CF30/$CF31`. |
| Slot | The card uses EmuBuddy's generic slot card interface (`slotcard.h`: `$C0n0`, `$Cs00`, `$C800–$CFFF`), so it can go in any slot 1–7. Slots window: offer it in **slot 4** (choices Empty / Mockingboard / Phasor / Uthernet II / PC Transporter) and in **slot 2** (instead of the modem port). The user decides the default; until then, Empty. |
| Picture | As with Second Sight (`secondsight_picture()`, `sdl_driver.c`): while the PC runs and its screen is selected, the window shows the CGA picture scaled to fit, like an RGB monitor switched to the card. A key and menu item switch between IIgs and PC screens. Owners did the same with a monitor switch box. |
| Keyboard | Nothing new: the IIgs keyboard stays the IIgs's. The Apple side driver reads it and passes keys to the PC through ports `$60–$64`. The modifier register `$CF36` is only needed on a IIe; on the IIgs the driver reads `$C025`. This must be checked in phase 3. |
| Hard disk | Nothing new in EmuBuddy: the Apple side driver reads and writes `MSDOSVOL` through ProDOS. The card only passes the requests (mailbox `$C822–$C82A`). |
| Floppies (TransDrive) | Last and optional: an Apple **ISM** (the MFM half of the later SWIM) at `$CF20–$CF27`, 16 MHz, 250 kbit/s MFM, with PC disk images (`.img`, 360 KB / 720 KB). EmuBuddy has only the IWM, so this is new work. Without it, programs reach the PC through the hard disk file, and PC files get onto it via the PC Transporter utilities or a disk tool. |
| Software | **Not shipped.** The PC Transporter system disks (1.30 and 2.0) are on the Apple II Documentation Project (`mirrors.apple2.org.za/.../Interface Cards/CPU/AE PC Transporter/`), with the manual (v1.31). DOS is the user's own; the tests use FreeDOS (GPL). Download only with the user's permission, into the reference folder. |

## 2. Facts (from MAME's `pc_xporter.cpp`, 2026-09-24)

### Memory and windows (Apple II side)

- The card takes the `$C800–$CFFF` space (any access to `$CFFF` releases it; reading `$Cs00` claims it).
- `$C800–$CBFF` = the V30's I/O ports `$000–$3FF`. The Apple side reads and writes the PC's I/O through them.
- `$CC00–$CDFF` and `$CE00–$CEFF`: two windows into the card's RAM. They are placed by `$CF05/$CF06` and `$CF0E/$CF0F`.
- `$CF00–$CF02` is a 24-bit RAM pointer. `$CF03` reads or writes at the pointer and increments it; `$CF04` does the same without incrementing.
- PC RAM `$A0000–$AFFFF` holds the BIOS that the Apple side loads. It is mirrored at `$F0000` so that the V30 can boot from it. `$B8000–$BFFFF` is the CGA picture memory. `$BF400` holds the routing table: one nibble per port, which tells whether the card or the Apple side answers that port.

### Control

- **`$CF30/$CF31`** is a clear/set pair:
  - writing a 1 to a bit of `$CF30` clears that bit, and writing a 1 to `$CF31` sets it;
  - bit 4 = V30 reset, bit 5 = V30 halt, bit 6 = V30 INT request, bit 7 = the card's IRQ to the Apple II enabled;
  - reading `$CF31` gives the transfer status instead: 8- or 16-bit access, read or write.
- **`$CF32`:** bit 7 reads 1 while the PC waits on the Apple side for an I/O port. Writing bit 7 tells the PC that the transfer is complete.
- **`$CF34/$CF35`:** the I/O port that the PC accessed.
- **I/O ports the Apple side answers:**
  1. the V30 stops on the access;
  2. the card raises the Apple's IRQ;
  3. the Apple side reads the port number and does the work (disk, keyboard, screen modes);
  4. the V30 goes on.

  This is the heart of the card, and it is also where its timing matters most.
- **Ports `$22–$27`:** disk requests (operation, drive, offset into `MSDOSVOL`, sector count). **`$C828–$C82A`:** a pointer to a ProDOS MLI call made for the PC.
- **`$CAC1–$CAC5`:** the date and time for the PC's clock, filled in by the Apple side.
- **`$C832/$C833`:** the CGA mode or 6845 register that the Apple side sets up.

### What MAME's card still lacks (TODO in the source)

- A wait loop at `$70B0–$70C5` for the V30's answer about an FPU.
- `$CF28–$CF2B`, `$CF33` and `$CF37` are not understood.

## 3. Phases

### Phase 0: reference

- Build a current MAME (newer than 2026-09-24; the installed 0.262 has the card from before its rework) in the reference folder, as for GSSquared. Never with `-sound coreaudio`.
- With the user's permission, download into `/Applications/Emulatoren/Apple IIgs disks/PC Transporter/reference/`:
  - the system disks (1.30: BIOS Drivers, MS-DOS Volume, Utilities; 2.0 System Disk);
  - the manual.
- In MAME (`apple2gs`, card in a free slot):
  - boot the 2.0 system disk;
  - set up a hard disk file;
  - start MS-DOS (the user's own copy);
  - record screenshots and a log of the card's register traffic (MAME's `LOG_PORTS`/`LOG_IRQ`), headless, on copies of the disks.
- Check whether the card works in MAME's IIgs at all. If it only works in the IIe, say so before phase 1.
- Write down in this file: which slot, which IIgs settings (slot set to "Your Card", speed), what the disk does at each step.

### Phase 0 results (2026-11-28, done)

- **Reference MAME:** git master `ef242a94` (2026-11-27), built only for the IIgs (`./a2gs`) and the IIe (`./a2e`) in
  `/Applications/Emulatoren/mame-master`, 4 minutes each. Tools and notes: `reference/README.txt` and `reference/tools/`
  in `/Applications/Emulatoren/Apple IIgs disks/PC Transporter/` (not to be published).
- **ROMs:** MAME master's IIgs also wants two keyboard microcontroller ROMs, and they're not on this Mac. Running with
  `-adb:0 hle_keyboard -adb:1 hle_mouse` avoids them. The IIgs ROM 3 must be the copy in Ample's folder: the copy in
  `Emulatoren/bios` has another checksum, and with it the machine hangs at start.
- **The card works in MAME's IIgs** with system disk 2.0. Its menu runs, `AEPC.SYSTEM` finds the card, the V30 runs, and the
  CGA screen says `DISK READ ERROR` because no disk holds MS-DOS yet. The 2.0 hard disk file `MSDOSVOL` (578 KB) is an empty
  volume formatted by DOS 3.3. The 1.30 one holds only the PC Transporter utilities. Neither has MS-DOS.
- **Slot 4:**
  - the slot must be set to "Your Card" in the IIgs Control Panel (BRAM `$24` = 1), otherwise the software says
    `PC TRANSPORTER CARD NOT FOUND`;
  - with the card in slot 4, the PC side warns `MOUSE CARD NOT FOUND`, because the IIgs mouse firmware lives in slot 4;
  - in slot 7 (the default "Your Card"), the mouse stays available.

  EmuBuddy should set slot 4 to "Your Card" itself when the card is chosen, as it does for the Mockingboard, and the
  manual should mention the mouse.
- **The system disk supports the IIgs:** it has `AEPCKEY.GS`, and its READ.ME lists fixes for ROM 03 and System 5.0.
- **Manual:** the card goes in any slot except 3. Disks for the PC can be:
  - PC floppies in drives on the card (TransDrive, Apple 3.5 Drive);
  - "ProDOS drives" (the IIgs's own drives, MS-DOS data in ProDOS blocks);
  - `MSDOSVOL` hard disk files on any ProDOS volume.
- **DOS:** the user has no MS-DOS, and MS-DOS can't be downloaded legally, so the tests use **FreeDOS 1.3** (GPL,
  `FD13-FloppyEdition.zip` from ibiblio). `reference/tools/mk360.py` makes a 360 KB boot floppy from its 720 KB boot
  disk: kernel, `COMMAND.COM`, `SYS`, `FORMAT`, `FDISK` and `MEM`.
- **FreeDOS runs on the card in MAME's IIgs:**
  - it boots from the card's 5.25" TransDrive to `A:\>`;
  - `SYS C:` and `FDISK /ACTIVATE:1` make the hard disk file bootable;
  - it then boots from `C:` with no floppy at all (`reference/shots/freedos-booted-from-C.png`).

  **The test disk for phases 2–4:** `reference/testdisks/AEPC 2.0 FreeDOS C.po`. It is the 2.0 system disk set up with
  A> = TransDrive 1 (5.25"), C> = `/AEPC/MSDOSVOL` (on, with FreeDOS) and D> = none.
- **Card software:**
  - **The stock 2.0 settings** make A> an Apple 3.5 Drive on the card's port, C> `/AE1/MSDOS2` (off) and D> `/AEPC/MSDOSVOL` (on).
  - **The Control Panel** opens when the space bar is pressed once while `AEPC.SYSTEM` starts. Its menus take a number and Return, and Esc goes up one level. In text fields the left arrow erases.
  - **Messages from the card's own PC BIOS** (`AEPCBIOS`), in `AEPC.SYSTEM`:
    - `LOADING FROM DISK`;
    - `DISK READ ERROR` (the boot read failed);
    - `BASIC NOT LOADED, RESET SYSTEM` (nothing bootable: no active partition made the MBR call INT 18h).
- **Things to watch in EmuBuddy:**
  - FreeDOS's 2-second "F5 to skip" pause never ended without a key. Either the PC's timer tick doesn't advance there, or it's MAME's doing; phase 3 checks the BIOS tick count (`0040:006C`).
  - MAME typed long command lines with lost characters.
  - MAME ran the IIgs with the card at about 450 % speed on this Mac.
- **Not checked:** CGA graphics modes, the IIgs's 3.5" drives as "ProDOS drives" for the PC, and Windows 3.0 (FreeDOS
  with Windows is not a fair test).

### Phase 1: the V30

- Port MAME's NEC core to `emubuddy/src/v30/` (C, with `LICENSE` and `README.md` like `votrax/`). Interface:
  - `v30_new` and `v30_reset`;
  - `v30_run(cycles)`;
  - memory and I/O callbacks;
  - `v30_set_irq`, `v30_set_halt`.
- Test without the card:
  - a small test program run headless;
  - instruction tests checked against MAME's own run;
  - if a free test set for the V20/V30 exists (e.g. the SingleStepTests suites), use it as test data only, never shipped, and check its license first.
- Done when the tests pass and 10 seconds of V30 code at 7.16 MHz cost under a second of CPU time.

### Phase 1 results (2026-11-28, done)

- **The core:** `emubuddy/src/v30/` (`v30.h`, `v30.cpp`, `mame/`, `LICENSE`, `README.md`), from MAME commit ef242a94.
  - MAME's instruction files are copied unchanged, except for one fix (below). `v30.cpp` carries `nec.cpp`'s frame: prefetch, reset, interrupts, `execute_run` and the odd-word I/O latch.
  - Kept from MAME: the I/O access retry (`v30_retry_access`) the card's 6502 handshake can use, the interrupt acknowledge callback that supplies the vector, and NMI and POLL.
  - The card's HALT and RESET lines are the card's own job: it doesn't call `v30_run` while halted, and calls `v30_reset`.
  - Memory below a set size is a plain array (`fast_mem`); the rest goes through callbacks.
  - The main build compiles it (`-std=c++17`); a local build of the whole app passes. The Windows and Linux CI builds will compile it after the next push. Nothing calls it yet.
  - Not tested yet: the card's own stall path. MAME's card rewinds IP from inside the port callback and suspends the CPU; the test uses `v30_retry_access` instead. Phase 2 covers this.
- **Tests:** `build/test_v30` (`tests/test_v30.c`, CMake target `test_v30`).
  - A hand-assembled program, run as V30 and as V20, covers arithmetic, LOOP, memory, the stack, DAA, DIV, OUT, an IN retried once, and an interrupt that wakes HLT, then IRET. All pass.
  - **Speed:** 10 s of V30 time at 7.16 MHz takes 0.09 s of CPU time on this Mac, against a 1 s limit. That holds with the RAM as a plain array and with every access through the callbacks, the way the card's BIOS at F0000 will be read.
- **Hardware test suite:** `build/test_v30 --moo --v30 <folder>` runs the SingleStepTests V20 suite.
  - **Why not MAME's own run:** the instruction files are copied unchanged, so comparing with MAME would only check the frame around them. A suite recorded on a real chip checks the frame and MAME's code together. "Done" means every remaining failure is explained, not that none remain.
  - **The suite:** Daniel Balsom, MIT, recorded on a real NEC V20. There is no V30 suite, and the V20 has the same instruction set.
  - **Where it is:** all 361 files, 657 MB, in the reference folder under `singlesteptests-v20/`, not in EmuBuddy. `flagmasks.txt` is made from the suite's `metadata.json` and supplies the undefined-flag masks.
  - **What is compared:** registers, flags under the masks, and every byte written. Cycle counts are not compared.
  - **Result with the V30 settings** (the card's): 3,082,038 of 3,125,000 pass (98.6%). In V20 mode: 94.3%. MAME's V20 mode lacks the V30 fixes for DAA, DAS, AAA, AAS, IMUL and shifts, which the real V20 shares.
- **Fixed in MAME's code:** `ENTER` with a nesting level of 2 or more.
  - MAME read the outer frame pointers from the new BP instead of the old one, and reserved the locals before the pushes.
  - It now follows the 80186/V20 order and passes 1,999 of 2,000.
  - The fix is marked `EmuBuddy:` in `mame/necinstr.hxx`. It is worth offering to MAME.
- **What still fails** (42,962 tests). All of it is MAME's own behaviour. The first four groups are things DOS programs don't use:
  - 30,000: the undefined opcodes 63, 66 and 67. MAME decodes them as one byte; the V20 reads a ModR/M byte.
  - 5,561: the NEC-only REPC/REPNC prefixes on MOVS, STOS, LODS, INS and OUTS. The V20 repeats them like REP; MAME stops on CY.
  - 4,033: the NEC-only BCD string instructions ADD4S, SUB4S and CMP4S, on the suite's random, non-BCD data.
  - 3,353: the NEC-only bit-field instructions INS and EXT.
  - 15: a word at segment offset FFFFh. The V20 takes the second byte from offset 0 of the segment; MAME takes the next linear address. Any program can do this, but it's rare (an odd stack pointer, a word at the very end of a segment).

### Phase 2: the card without the V30

- `pctransporter.c`, a `Slot_card`. It covers:
  - the 768 KB RAM and the `$C800–$CFFF` windows and pointer;
  - `$CF30–$CF37` (the V30 stays halted);
  - the card's IRQ to the IIgs;
  - a reset.
- Slots window choice, config key, CLI `-sl4 pctransporter` (and `-sl2`).
- Test: the system disk boots, finds the card, tests its memory and loads the BIOS into `$A0000`. Compare the card's RAM with MAME's (`EMUBUDDY_DUMPRAM`, or a card RAM dump).

### Phase 2 results (2026-11-28, done)

- **The card:** `emubuddy/src/pctransporter.c`, a `Slot_card` ported from MAME's `pc_xporter.cpp`. It covers:
  - the 768 KB RAM;
  - the `$C800` port mailbox (PC ports `$000-$3FF`);
  - the `$CC00` and `$CE00` windows and the `$CF00-$CF04` pointer. Pointer writes to `$B0000-$BFFFF` also reach a 16 KB CGA memory, as in MAME;
  - `$CF30-$CF32`, the control register pair and the handshake. The V30 lines are kept and read back, but the V30 isn't run yet;
  - the card's IRQ to the IIgs (`IRQ_PENDING_PCT`, raised only by a pending PC transfer, so not yet);
  - the reset, as MAME's: the V30 is to be held in HALT, and the status bits at `$CF31` stay as they are.
  - `$CF20-$CF27` (the ISM) and the other `$CFxx` bytes are plain storage for now. The CGA registers `$CF2C-$CF2F` are stored as ports `$3D6-$3D9`.
- **Slot 4:** `moremem.c` now gives a card with firmware in slot 4 its `$C400` page (read and write), before the Mockingboard. Setting `PC Transporter slot` (`g_pctransporter_slot`, 0 or 4). CLI: `-sl4 pctransporter` (or `pct`); the other `-sl4` choices take it out.
- **Slots window:** slot 4 has a fifth choice, PC Transporter. The window grew to 640 pixels, the width of EmuBuddy's screen, and every row's buttons now start at x=160 instead of 196. `ui_segment` (`ui.c`, used only by this window) now sizes the buttons by their labels when a label doesn't fit an equal share. Tested headless: choosing it and Apply put the card in at once, no restart ("Slots applied"). A config file with only `g_pctransporter_slot = 4` brings it back at startup. Writing the setting uses EmuBuddy's usual config table, but wasn't run: test runs with command-line options are "This run only".
- **Slot 2:** not done. The user chose slot 4 as the default, and slot 2 can follow in phase 6 if wanted.
- **Debugging:** `EMUBUDDY_PCT_LOG=1/2/3` logs the control writes, all `$CFxx` writes, and also the reads. `EMUBUDDY_PCT_DUMP=<file>` writes the card RAM at each V30 start (`<file>.1`, `.2`, …) and at the end (`<file>.end`).
- **Test,** headless, from a copy of the FreeDOS test disk (`-hard1`), the card in slot 4 (BRAM `$24`=1), choosing `1` in the startup menu:
  - The Apple side writes the same `$CF30-$CF32` sequence as on MAME. MAME's run was recorded with a Lua write tap, the card in slot 7 and in slot 4 (BRAM from `tools/rtc.slot4card`).
  - It starts the V30 twice: first for the coprocessor check (`FNINIT`/`FNSTSW` at the reset vector), then for the PC's BIOS.
  - Between the two it writes its title and a warning on the PC screen: "MOUSE HANDLER: MOUSE CARD NOT FOUND … Press any key to continue". Slot 4 is the IIgs mouse slot; MAME shows the same in slot 4. After a key it goes on.
  - **The card's whole 768 KB is identical to MAME's at both V30 starts,** with the card in slot 4 in both: 0 bytes different. That includes the PC-screen area, the port routing table at `$BF400` and the vector byte at `$BFFFE`. MAME's RAM was read through the card's own pointer (`$CF00-$CF03`) from the Lua script. With MAME in slot 7, only the mouse warning's text differs.
  - After the second start, AEPC.SYSTEM waits for the PC (`$CF31` bit 7 written over and over), as expected without the V30.

### Phase 3: the PC runs

- Wire the V30 to the card:
  - RAM and the BIOS mirror at `$F0000`;
  - the routing table;
  - stopping the V30 on Apple-side ports, with `$CF32/$CF34/$CF35`;
  - INT through `$CF30/$CF31` and the vector at `$BFFFE`;
  - halt and reset.
- Run the V30 in slices next to the 65816, at 7.16 MHz in emulated time.
- Add the 8253, the 8237 and the speaker, mixed into `sound.c`.
- Test, from a hard disk file on a copy of a ProDOS volume:
  1. the PC's BIOS starts;
  2. MS-DOS boots to `A>` or `C>`;
  3. `DIR` lists the files.
- Read the result from the CGA text memory at `$B8000` (before the picture exists), and check keys through `EMUBUDDY_KEYS`.
- **The clock and the year 2000:** the PC gets its date from the Apple's clock (the Apple side fills `$CAC1-$CAC5`: year, month, day, hour, minute). The PC Transporter software needs Little Blue's `APLCLOCK.EXE` (the "Aplclock Utility", the Y2K fix, from the user) to get years from 2000 on right. Copy it onto the test disk's `MSDOSVOL`, run it from `AUTOEXEC.BAT`, and check that DOS shows today's date. A copy is in the reference folder under `dos/`; like the system disks, EmuBuddy doesn't ship it.

### Phase 3 results (2026-11-28, done)

- **The V30 runs on the card** (`pctransporter.c`), wired as in MAME's card:
  - **Memory:** the card's RAM at `$00000-$AFFFF`, the BIOS (RAM `$A0000`) again at `$F0000`, and the CGA's 16 KB at `$B8000`, mirrored at `$BC000`.
  - **Ports `$000-$3FF`:** the mailbox. The routing table at `$BF400` says which ports the 6502 serves. Touching one stops the V30 and raises the card's IRQ, with the port at `$CF34/$CF35` and the direction and size in `$CF31`. `$CF32` lets the V30 go on. A read the 6502 must answer is run again (MAME's `m_pc_in_restart`).
  - **Interrupts:** INT through `$CF31/$CF30` bit 6; the vector comes from `$BFFFE` on the acknowledge.
  - **HALT and RESET:** `$CF31/$CF30` bits 5 and 4. The V30 stays off until the first HALT release, as MAME's `set_disable`.
  - **The CGA's registers** `$3D0-$3DF`, for the V30 and the Apple side: the 6845 index and data, mode, color, and the status port `$3DA`. Its retrace bits follow the V30's clock: 456 clocks a line, 262 lines.
- **Timing:** the V30 runs at 7.16 MHz, exactly 7 clocks to each 1 MHz IIgs cycle. A new event (`EV_PCT`, `sim65816.c`) runs it once per scan line, in emulated time, so it keeps step with the 65816 at any speed setting.
- **Not added, as in MAME:** the 8253, 8237 and 8259. MAME's card has them as devices, but the V30 can't reach them: its port map is all mailbox (and CGA), and the Apple side software does that work. There is no PC speaker sound in MAME either. If the Apple side turns speaker ports into Apple speaker clicks, that comes for free; not checked.
- **Test,** headless, a copy of the FreeDOS test disk, card in slot 4:
  1. The BIOS starts; FreeDOS boots from C: (`MSDOSVOL`) with no floppy and runs `AUTOEXEC.BAT` (`VER`).
  2. `C:\>` comes up without a key at FreeDOS's F5 pause; MAME needs one there.
  3. `DIR`, typed on the IIgs keyboard (`EMUBUDDY_TYPE`), lists KERNEL.SYS, COMMAND.COM and AUTOEXEC.BAT.
  - The screen was read from the CGA memory, which `EMUBUDDY_PCT_DUMP` now also writes, with the mailbox ports. The screen is in 40-column mode.
- **The clock:** `tools/fatput.py` in the reference folder copies a file into `MSDOSVOL` on a `.po`. With it, APLCLOCK.EXE went onto a copy of the test disk.
  - It reports itself as "Aplclock Utility V1.3".
  - It prints the right time, but the date `Tue 1-01-1980`, and DOS's `DATE` stays at 1980.
  - The Apple side passes the right date: the mailbox holds the year 2026 as a word at ports `$2C0/$2C1`, then month, day, hour and minute at `$2C2-$2C5`.
  - **MAME shows exactly the same** with the same disk: the year is lost on the PC side, in this APLCLOCK or the card's BIOS, not in the emulation. Open: whether there's a later fixed APLCLOCK, or what else the fix needs.

### Phase 4: the CGA picture

- 6845 registers (`$CF2C/$CF2D`), mode and colour (`$CF2E/$CF2F`).
- Modes: 40/80-column text, 320×200 4-colour, 640×200 2-colour.
- `pctransporter_picture()` and the screen switch (key, menu, window title).
- Test:
  - DOS text, a CGA game and Windows 3.0 (if the user has it);
  - compare screenshots with MAME's;
  - add an `EMUBUDDY_` variable that saves the PC screen headless.

### Phase 4 results (2026-11-28, done)

- **The picture** (`pctransporter_picture()` in `pctransporter.c`), from the CGA's registers and its 16 KB, as MAME's `isa8_cga_device` draws it:
  - 40×25 and 80×25 text, from the 6845's displayed columns and rows, character height and start address, with the cursor (and its blink modes) and blinking characters;
  - 320×200 four colours (both palettes, intensity, the mono bit) and 640×200 two colours, with the even/odd line banks;
  - the IBM palette with brown, the border colour, and video off.
- **Shown in the window** as Second Sight's picture is (`sdl_driver.c`): 4:3, scaled to fit, border around it. It shows while the V30 runs, and also while the V30 is halted if the Apple side has drawn on the PC screen since then. That covers the startup title and the "MOUSE CARD NOT FOUND … Press any key" warning in slot 4, which you must see to go on.
- **The switch:** View > PC Transporter Screen (Ctrl-F5) switches between the PC's screen and the IIgs's while the PC runs. It's saved as the setting `PC Transporter screen`. The item is greyed out without the card.
- **The font:** IBM's CGA character ROM (`5788005.u33`, its 8×8 font at `$1800`), which EmuBuddy doesn't ship. The user's file is read, as for the SCSI and SC-01 ROMs: the setting `PC Transporter CGA ROM`, the CLI `-cgarom <file>`, or MAME's `cga.zip` / `5788005.u33` next to the IIgs ROM. Without it, the IIgs's own characters stand in for 0-127, with simple shapes for the box and block characters.
- **Headless:** `EMUBUDDY_PCT_SHOT=<file>` saves the PC's 640×200 picture (PPM) when EmuBuddy ends.
- **Test,** compared with MAME's CGA snapshots of the same moment, the card in slot 4 in both. Each was **0 pixels different**:
  - the slot 4 mouse warning (40-column text);
  - `GFX.COM`, a 49-byte test program (in the reference folder under `dos/`): 320×200 four colours (cyan, magenta, white), then 640×200 two colours;
  - `TXT80.COM`, 47 bytes: 80×25 text with all 256 characters in all 256 colour combinations (blink and cursor off, since their timing differs).
  - Also checked: FreeDOS's boot text and `DIR` in the window, the IIgs-character fallback without the ROM, and the View menu switching to the IIgs screen while the PC runs.
- **Not done:** a window title change. Ctrl-F5 itself is not tested headless: test keys go straight to the IIgs, so the menu item was clicked instead. A CGA game and Windows 3.0 were not tried (none at hand).

### Phase 5: TransDrive floppies

- The ISM at `$CF20–$CF27`, MFM encoding of `.img` images, two drives (360 KB and 720 KB).
- Drives window entries for them.
- Test: format, copy and boot a PC floppy image. Only if the user wants PC floppies.

### Phase 5 results (2026-11-28, done)

- **The TransDrive controller** (`transdrive.c`): the ISM, ported from MAME's `swim1.cpp` (its ISM half, reading and writing), with the card's wiring from `pc_xporter.cpp`:
  - PHASE 0/1 are the drive's DIRECTION and STEP, and TRACK 0 comes back on PHASE 2;
  - the mode register's enable bits select a drive, which then spins;
  - HDSEL is inverted for the side, and the write protect is in the handshake register.
- **The drives:** TransDrive 1 is a 5.25" 360K drive (42 tracks), TransDrive 2 a 3.5" 720K drive (84 tracks), both 300 RPM, MFM at 250 kbit/s.
  - A disk is a PC disk image (`.img`, raw sectors: 160K, 180K, 320K, 360K or 720K).
  - The track under the head is built as MFM cells in IBM's layout, with the gaps of MAME's `pc_dsk.cpp`.
  - What the ISM writes goes into the cells. When the write ends or the head moves, the track is decoded, and every good sector goes back into the image file at once.
  - The decoding starts where the last write started, so a new sector wins over what is left of the old track. Formatting writes about 95% of a turn, from wherever the disk is: the ISM has no index.
- **A fast disk:** the Apple side software times the disk with polling loops, which run out far too soon above 2.8 MHz (at "Unlimited", a sector's data was never found). So when the software polls for the next byte, or for room to write one, the ISM's clock runs ahead to the moment it's there (at most a turn). Unlike slowing the 65816 while a drive spins, this works at every speed. Slowing it was tried first, and broke the PC's floppy calls at "Unlimited".
- **Settings:** `PC Transporter TransDrive 1 (5.25")` and `... 2 (3.5")`, the CLI `-pcflop1` / `-pcflop2`, and two rows in the Drives window while the card is plugged in. The rows are TD1 and TD2: click to choose an image, drop one on them, Lock, Eject; Eject All empties them too. A change is saved like the other drives.
- **Test,** headless, card in slot 4, on copies (the test disk `FreeDOS boot 360K.img` in TransDrive 1):
  1. **FreeDOS boots from A:**, at Unlimited speed and at 2.8 MHz, as in MAME. It's faster than MAME: the kernel is in by frame 3000, where MAME needs 9400.
  2. **`DIR` of A:** lists the same 8 files, serial number 87BE-6273 and 130,048 bytes free, as MAME.
  3. **Writing:** `COPY FDCONFIG.SYS NEW.TXT` on A:. Afterwards **the image file is byte for byte identical to MAME's** after the same copy, and NEW.TXT equals FDCONFIG.SYS, with both FATs the same.
  4. **FORMAT** (FreeDOS's) on a blank image inserted after the start:
     - It formats all 40 tracks: every sector holds its fill byte, and it writes a FreeDOS boot sector labelled EBTEST.
     - Then it stops with a DOS error writing the FAT ("unknown unit for driver").
     - Started from a FreeDOS floppy instead, it stops at once with "Format failed, error in first 7 sectors", exactly as MAME does in either case.
     - Formatting therefore doesn't fully work with FreeDOS's FORMAT, in MAME either. The PC Transporter's own utilities were not tried.
  - The Drives window rows, Lock, Eject and the saving of the setting were checked with clicks.
- **Test aids:**
  - `EMUBUDDY_PCT_INSERT=<frame>:<1|2>:<image>` puts a disk in at a frame;
  - `EMUBUDDY_PCT_LOG=5` prints the ISM's registers;
  - `EMUBUDDY_KEYS` takes `/n` to hold a key n frames.
- **Found on the way (not the TransDrive):**
  - The PC side gets Shift from the IIgs's `$C025`, read a moment after the key. A test key pressed together with Shift, or pasted text, gives the unshifted character ("A:" arrives as "a;"); a key held longer, or typed as people do, is fine.
  - The card's `$CF36` is read only once, at the start, and answers 0x83 as in MAME.
  - Very short test key presses (3 frames) are sometimes missed at the DOS prompt.
- **Tested later (2026-11-28, after phase 6),** EmuBuddy and MAME alike:
  - **TransDrive 2 with a 720K disk**, set up as A: in the card's Control Panel: `DIR` lists the 12 files, and after a `COPY` to it the image is byte for byte identical to MAME's.
  - **Both drives at once** (A: TransDrive 1, B: TransDrive 2): DOS still finds only one floppy, and treats B: as a second name for A: ("Insert diskette in drive B:"). MAME does the same.
  - **A disk swap** in TransDrive 1: `DIR A:` afterwards shows the new disk's serial number with the old disk's files. MAME does the same.

### Phase 6: settings, Launcher, documents

- Launcher: the slot choice and a PC disk field.
- README, `docs/CLI.md`, the manual (section, credit for R. Belmont, Peter Ferrie and the MAME NEC core authors, index entry), PDF.
- Update `docs/CARDS_PLAN.md`.

### Phase 6 results (2026-11-28, done)

- **Launcher:**
  - `pctransporter` is a fifth choice for slot 4 in the profile editor. The editor is 790 pixels wide now (was 740), so the row fits.
  - A **PC disk** field (`pcflop1`, TransDrive 1) is the eighth row of the left column. It is passed as `-pcflop1` and shown in the Library's details; it also counts as a disk for the "used by" list and the cover facts. Attract-Mode scripts with `-pcflop1` are read in.
  - The cover facts say "PC Transporter".
  - German: "PC-Disk".
  - Fixed on the way: Choose Screenshot... in the simple editor wrote into the 5.25" drive 2 field (index 15) instead of the Screenshot field (16).
  - `tests/test_profile.c` checks `-sl4 pctransporter -pcflop1 "..."`; all 5 Launcher tests pass.
- **README:** slot table, a PC Transporter paragraph (what to bring: the system disk, DOS, `MSDOSVOL`; Ctrl-F5; the CGA ROM; the PC rows of the Drives window; the mouse warning in slot 4), and credits (R. Belmont, Peter Ferrie, MAME's NEC core by Bryan McPhail and others, Olivier Galibert's ISM).
- **`docs/CLI.md`:** `-sl4 pctransporter` no longer says "in progress".
- **Manual:**
  - a section "The PC Transporter" in chapter 4 (setup in three steps, the two screens, the CGA ROM, the PC floppies, and a "By the way" note on what was tested);
  - PC Transporter Screen in the View menu table and Ctrl-F5 among the function keys;
  - `-sl4 pctransporter`, `-cgarom` and `-pcflop1/-pcflop2` in the command line chapter;
  - the credit, index entries "PC Transporter" and "MS-DOS";
  - new Slots and Drives pictures with the card, taken headless from a copy of System 6 (`EMUBUDDY_DRAWNBAR`, `EMUBUDDY_WSHOT`);
  - PDF rebuilt (66 pages).
- **`docs/CARDS_PLAN.md`:** the card in the "what EmuBuddy has" table, marked done.
- **Not done:**
  - the card in slot 2 (the plan's other proposal; slot 4 is enough so far);
  - a picture of the PC's screen in the manual (added afterwards: `img/pctransporter.png`, FreeDOS listing a floppy);
  - a TransDrive 2 field in the Launcher (the Drives window and `-pcflop2` have it).

### The timer (2026-11-29)

- **The problem:** CGA games were tried. Flight Simulator 3 showed the outside view but a black instrument panel and then stood still; Planet X3 stopped halfway through drawing its title. MAME did exactly the same (FS3's picture 0 pixels different). The BIOS tick count at `0040:006C` stayed 0: the PC never got a timer interrupt, and DOS's clock stood still.
- **What the card has:** MAME's notes name a uPD71054 (an 8254), but MAME doesn't connect it ("$CF28: unknown device"). The 2.0 driver shows how it works:
  - The driver passes the PC's ports `$40-$43` to `$CF28-$CF2B` (counters 0-2, control word; the BIOS writes `$36` and a count of 0, as on a PC).
  - Its interrupt handler (`$215B`, in ProDOS's interrupt table at `$BF80`) needs `$CF30` bit 7, then tests `$CF32`: bit 7 a PC port access, bit 6 a PC keyboard code in `$CF33`, **bit 5 the timer**. For bit 5 it writes `$20` to `$CF32` and calls its software 8259 (`$49E3`, A = 0), which leaves vector 08 at `$BFFFE` and raises the V30's INT.
- **In EmuBuddy:** an 8254 at `$CF28-$CF2B`, 1.193182 MHz (14/12 of the IIgs's 1 MHz cycle), modes 0-5 (1 and 5 wait for a gate edge that counters 0 and 1 never get), latch and read-back commands, a new count in modes 2/3 from the next period. Each rising edge of counter 0's output sets `$CF32` bit 5 and `$CF30` bit 7 and raises the card's IRQ (if `$CF31` bit 7 enabled it); a write with bit 5 to `$CF32` clears it. Checked once per scan line. Counter 2 makes no sound (the PC speaker isn't emulated).
- **Results:**
  - FreeDOS: `TIME /T` 30 seconds apart shows 30.0 seconds; every tick is taken (425 ticks, 425 acknowledgements).
  - **Flight Simulator 3** (CGA, from a 720K disk in TransDrive 2): the instrument panel is drawn and its clock runs in step with the IIgs (25 s per 1500 frames), also at 2.8 MHz.
  - **Planet X3** (`PX3_CGA`, CGA 320×200): the title picture and the game run.
  - Unchanged: `TXT80.COM` and `GFX.COM` pictures (0 pixels different from before, which matched MAME), floppy reads, typing.
  - **SimCity** (the 1996 SimCity Classic) still stops at once with "run-time error R6000 – stack overflow", as in MAME. Not looked into.
- **Not checked:** MAME has no timer, so these results have nothing to compare with; the real card was not available. Whether the real card stops ticks while the V30 is halted is unknown (the driver writes mode 1 to counter 0 then, which stops it here too).
- **Seen on the way:** a PC disk in TransDrive 2 at EmuBuddy's start reads as "General failure" on A:; inserted after the start it works. MAME hangs at "LOADING FROM DISK" with a non-bootable disk there instead. Not looked into.

## 4. Risks and open points

- **Size.** The V30 core port and the card logic are the largest new piece since SCSI. Phases 1–4 are the useful part; phase 5 can wait.
- **Timing between the two CPUs.** The PC stops on every Apple-side port and the IIgs answers through its IRQ. If the slices are too coarse, DOS will be slow or time out. MAME's `stall_v30` logic is the guide.
- **IIgs specifics.** The card was sold for the IIe and the IIgs. MAME's work was mostly done on the IIe. Things to check in phase 0:
  - the IIgs's speed;
  - the shadowing of `$C800` with INTC8ROM;
  - `$C025` for the modifiers.
- **Software.** EmuBuddy neither ships nor downloads the system disks or MS-DOS; the user supplies them. The manual says where they are found.
- **Not in MAME either:** the FPU socket (8087) and the parts of `$CF2C–$CF37` that nobody understands yet (the timer at `$CF28–$CF2B` is worked out, see "The timer").

## 5. Sources

- MAME, `src/devices/bus/a2bus/pc_xporter.cpp` and `src/devices/bus/isa/cga.cpp` (`isa8_cga_pcxport_device`), commit "a2bus/pc_xporter.cpp: Major rework to working status" of 2026-09-24 — https://github.com/mamedev/mame
- MAME NEC core, `src/devices/cpu/nec/` (BSD-3).
- Apple II Documentation Project, Interface Cards / CPU / AE PC Transporter: disk images (1.30, 2.0), User's Manual v1.31 — http://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Interface%20Cards/CPU/AE%20PC%20Transporter/
- EmuBuddy: `slotcard.h`, `hsscsi.c` (a card with `$C800` space), `secondsight.c` (a second picture), `votrax/` (a ported BSD-3 model).
