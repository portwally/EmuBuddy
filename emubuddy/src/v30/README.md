# NEC V30 processor core

The processor of the PC Transporter card, from MAME's `src/devices/cpu/nec` by Bryan McPhail and others
(https://github.com/mamedev/mame, commit ef242a94, 2026-11-27), BSD-3-Clause license (`LICENSE`).

- `mame/` holds MAME's instruction files, unchanged except for one fix (below): `necinstr.h`, `necinstr.hxx`, `nec80inst.hxx`, `necmacro.h`,
  `necmodrm.h`, `necea.h` and `necpriv.ipp`. `nec_ops.h` is lines 176-692 of MAME's `nec.h`, the handler
  declarations. `endianness.h` is EmuBuddy's stand-in for the one macro `necpriv.ipp` takes from MAME's library.
- `v30.cpp` is what `nec.cpp` and `nec.h` hold around those files: the class with MAME's member names, the prefetch,
  fetch, reset, interrupts, `execute_run` and the odd-word I/O latch, as MAME has them. MAME's device, address spaces,
  debugger and save states became a plain object and the callbacks of `v30.h`. It is C++, like `imagewriter.cpp`;
  `v30.h` is a C interface.
- Kept from MAME: the V30's flag quirks (`has_v30_quirks`), the divide quirk, the V30's prefetch (6 bytes, 2 clocks)
  and cycle counts, the 8080 emulation mode (BRKEM), and MAME's I/O access retry (`v30_retry_access`). The core
  can also run as a V20 (8-bit bus, no V30 quirks), which is how it is checked against the V20 test suite.
- One fix in MAME's code, marked `EmuBuddy:` in `mame/necinstr.hxx`: `ENTER` with a nesting level of 2 or more now
  copies the outer frame pointers from the old BP and reserves the locals after the pushes, as the 80186 and V20 do.
- Left out: the V33 address translation, MAME's logging (`logerror` does nothing), the debugger and save states.

Tests: `tests/test_v30.c` (a small program, the interrupt and retry paths, and a speed test), and
`tests/test_v30_moo.c`, which runs the SingleStepTests V20 suite (Daniel Balsom, MIT,
https://github.com/SingleStepTests/v20) on the core. The suite is not part of EmuBuddy:

    cmake --build build --target test_v30 && build/test_v30
    build/test_v30 --moo --v30 <folder of the suite's v1_native_binary MOO files>

(`--v30` runs the core with the card's V30 settings; without it, as a V20.)

Result (2026-11-28) with the V30 settings: 3,082,038 of the suite's 3,125,000 tests pass (98.6%). The rest are
MAME's own behaviour on things DOS programs don't use: the undefined opcodes 63, 66 and 67; the NEC-only
REPC/REPNC prefixes on MOVS, STOS, LODS, INS and OUTS; ADD4S/SUB4S/CMP4S on non-BCD data; INS/EXT; and a word at
segment offset FFFFh. The details are in `docs/PCTRANSPORTER_PLAN.md`, phase 1.

To follow a newer MAME: copy the files in `mame/` again (keeping the `EmuBuddy:` fix unless MAME has its own), compare
`nec.cpp` and `nec.h` with `v30.cpp` and carry the changes over, run the tests, and note the commit here.
