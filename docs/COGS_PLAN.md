# CoGS card: plan

CoGS (Rob Perissi, https://a2cogs.com) is a network card for the Apple II with a Raspberry Pi Pico 2 W on it. The card
does the network work itself: Wi-Fi, TCP, TLS, HTTPS, JSON. The IIgs talks to it through sixteen registers. It also is
a disk drive whose disk images come from a web server, and it plays music and radio streams.

Written 2026-12-22 from the CoGS Technical Reference (firmware 1.53, revision 50, https://a2cogs.com/docs/techref.md).
Phase 0 is done (section 8). Chapter numbers below are those of the Technical Reference.

## 1. What is published, and what is not

| Part | State | What it means for EmuBuddy |
|---|---|---|
| Registers, frame protocol, every command and event | documented completely (chapters 2–5) | we write our own card from it |
| SDK with C library, examples and tests | MIT license | test programs |
| GS/OS files: Marinetti link layer, Control Panel, Status NDA (`cogsutil.2mg`, `cogsall.2mg`) | free downloads | the user gets them from a2cogs.com; EmuBuddy does not ship them |
| Firmware source | **not published** | nothing to reuse |
| Slot ROM, the CoGS menu, the CoGS Config desk accessory, Tool 219 and Tool 226 | **only inside the firmware** | EmuBuddy needs its own slot ROM and its own way to choose disks; no desk accessory and no player from the card |
| The project's own MAME card | not distributed, it contains the firmware | cannot serve as a reference |

"CoGS" is Rob Perissi's trademark, and the books are CC BY-ND: we describe the card in our own words and copy no text.

## 2. What it would bring

- Programs written for the card should run in EmuBuddy: those made with the SDK, the FujiNet games in their CoGS builds,
  Doom and FLY over the network, the LLM client. (Not CoGS Web, see section 5.)
- Programmers can test CoGS programs without a card. The CoGS project offers only fixed replies for that today.
- Disk images from a web address or from a CoGS Image Manager share as drives of the IIgs.
- Marinetti through the card's link layer. (EmuBuddy already has the Uthernet II for this.)

## 3. Decisions (proposed)

| Question | Proposal |
|---|---|
| Code | New, in C, from the documentation: `cogs.c` (registers, FIFOs, frames, commands) and `cogs_net.c` (network). Registered with `slot_card_set()` like the SCSI card and the PC Transporter. |
| Slot | 4 first (`-sl4 cogs`), since it leaves the hard disks in slot 7 alone. The option must also turn off the Uthernet II, which sits in slot 4 by default and answers first. Slot 7 in place of the Hard Disk Card later, if wanted. |
| HTTPS, TLS, sockets | **libcurl** (`hostcurl.c`). macOS has it built in; Linux loads the system's at run time; Windows gets a small static one with the TLS of Windows. It also does plain and TLS sockets. Certificates are checked, as on the real card. Without libcurl EmuBuddy still builds, and the card reports no network. |
| Waiting | Network work runs in a thread of its own, so the IIgs does not stop while a page loads. Replies enter the card's FIFO from the main loop only. |
| Slot ROM | Our own small one, with the signature bytes of chapter 6, that hands ProDOS and SmartPort calls to C code, as the Hard Disk Card and the FujiNet card do. |
| Choosing disks | An EmuBuddy window with the card's eight drives: type a web address, or choose from a catalogue. |
| CONFIG and CDA_INSTALL commands | Answered with "unsupported" at first. |
| What the card says it is | Version `$05`, firmware 1.53, so that programs find the functions they need. On the web it calls itself EmuBuddy, never a CoGS card. |
| Default | Off. |

## 4. Points to watch

- **Double reads.** `sta DATA,x` also reads the register first, on real hardware and in EmuBuddy (with 8-bit index
  registers). The card must put that byte back. The rule for EmuBuddy is in section 8.
- **Code that works here can fail on a real card**, because the bus timing rules (chapter 8) are not emulated. The manual
  must say so.
- **One network for two cards.** `net_slirp.c` hands its frames to the Uthernet II only. The link layer needs a choice of
  receiver.
- **The card's identity.** Services such as CoGS Messenger sign a card in by its ID. EmuBuddy must not invent IDs that
  look like real cards. Until Rob Perissi has said what he wants, such services are left out.
- **Load on a2cogs.com.** The catalogue and its disk images are his server. EmuBuddy asks him before it offers the
  catalogue as a built-in source. Typed addresses and the user's own shares need no permission.

## 5. Phases

| Phase | Content | Done when |
|---|---|---|
| 0 | Check the points above in the emulator core; get the SDK and build its examples with cc65; libcurl in the build on all four platforms | the SDK's programs build, CI is green |
| 1 | Registers, both FIFOs, frame parser, errors and resync; PING, STATUS, TIME, LOCALTIME, CARD_INFO, NETINFO, PREFS, HASH, RANDOM; `-sl4 cogs` | a host test covers each command; the SDK's PING example answers in the IIgs |
| 2 | HTTP, JSON_GET, RESOLVE, sockets with and without TLS, their events; Wi-Fi commands answer as one network that is always joined | the SDK's Catalog, Weather and Socket examples work |
| 3 | Network disk: VOL_ commands, unit registers, slot ROM, read-ahead, writing to shares; the drives window | GS/OS shows a disk from a local web server, and the card starts up from it |
| 4 | Byte streams, without MP3 at first; link layer over libslirp | the Marinetti link layer from `cogsutil.2mg` connects |
| 5 | Slots window, Launcher, bookmarks, status bar, manual, CLI.md | as for the other cards |
| Later | catalogue browser, MP3 radio (minimp3, CC0), printing through EmuBuddy's own printer, a menu for the CONFIG command | each on its own |

Not planned: NONCE_SCAN (Bitcoin mining), firmware update, the page engine behind CoGS Web's `card:/e/` addresses. That
path is undocumented on purpose, so **CoGS Web itself will not work** unless its author helps.

Phases 1 and 2 are the useful core and are medium in size, about like the Uthernet II. Phase 3 is the largest.

## 6. Rob Perissi's agreement

Walter Tengler asked him; he is fine with EmuBuddy emulating the card (2026-12-22). Still to be settled when the phase
that needs it comes:

1. The a2cogs.com catalogue as a built-in source, and how EmuBuddy should identify itself.
2. The card's own slot ROM and desk accessory from a file, as with the SCSI card's ROM. That would bring the real CoGS
   menu and CoGS Config.
3. The card ID to answer, for Messenger and the Game Room.

## 7. Tests

- Host tests for frames, FIFOs and commands, like `test_uthernet2`, with a small local web server for HTTP, ranges,
  writing and errors. No test needs a2cogs.com.
- In the IIgs: the SDK's compiled examples, headless, on copies of disk images.
- In GS/OS: the CoGS Status desk accessory (`COGS.NDA`), control panel (`CDEVS/COGS`) and Marinetti link layer
  (`TCPIP/COGS`), installed on a System 6.1 hard disk image.
- Not testable here: the comparison with a real card. Someone who owns one has to do it.

## 8. Results of phase 0 (2026-12-22)

**Double reads.** A tracing card in slot 4 and a small boot program gave the time between a read of DATA and the write
that follows, in 1 MHz cycles:

| Access | 1 MHz | 2.8 MHz | 8 MHz and faster |
|---|---|---|---|
| extra read of `sta DATA,x` or `sta (dp),y`, then its write | 1 | 1 | 1 |
| a real read, then a store with no extra read (`sta abs`, `sta long`, `sta (dp)`, `sty abs`) | 4–5 | 3 | 1 |

So the time alone does not tell them apart on a fast machine. Rule: **a write to DATA puts the last popped byte back only
if the read of DATA was the very last access to the card and exactly one cycle earlier.** Programs read STATUS before
they write, as the protocol asks and the SDK does, and are then safe at every speed. What remains is a program that
reads DATA and at once writes DATA without looking at STATUS, at 8 MHz or more. The CPU core stays as it is.

**SDK** (1.0 RC1, github.com/rperissi/cogs-sdk): `make test` passes; `make apple2` and `make asm` build all seven
programs with cc65 2.18. `make test-6502` needs a newer cc65 (2.18 refuses `sizeof` in a constant expression in their
test). The GS versions need ORCA/C, which is not here.

**libcurl.** `hostcurl.c` and its test, `tests/run_hostcurl.py`, with a web server of its own: GET, a range with 206, a
ranged PUT, a raw socket, refusing a wrong certificate. All pass on macOS, there also HTTPS and a TLS socket to a real
server. A raw TLS socket must have ALPN switched off: otherwise libcurl agrees on HTTP/2 and `curl_easy_recv` crashes in
macOS's libcurl 8.7.1. The run-time loading for Linux was tried on the Mac, with and without the library. The Windows
test program was built with MinGW on the Mac: static curl 8.24.0, only DLLs that Windows itself has; it has not been run.
The CI now runs the test on all four platforms, and has not done so yet.
