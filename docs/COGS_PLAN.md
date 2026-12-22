# CoGS card: plan

CoGS (Rob Perissi, https://a2cogs.com) is a network card for the Apple II with a Raspberry Pi Pico 2 W on it. The card
does the network work itself: Wi-Fi, TCP, TLS, HTTPS, JSON. The IIgs talks to it through sixteen registers. It also is
a disk drive whose disk images come from a web server, and it plays music and radio streams.

Written 2026-12-22 from the CoGS Technical Reference (firmware 1.53, revision 50, https://a2cogs.com/docs/techref.md).
All phases are done (sections 8 to 13). Chapter numbers below are those of the Technical Reference.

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
The CI
ran the test on Windows and on both Linux versions, where it passed (run 51003848295); GitHub had no Mac machine free for that
run.

## 9. Results of phase 1 (2026-12-22)

`cogs.c` is the card: the 16 registers, both FIFOs, frames, errors and resync, and the commands that need no network.
`-sl4 cogs` puts it into slot 4 and takes the other cards out of that slot. `tests/test_cogs.c` drives it through its
registers (407 checks). `EMUBUDDY_COGS_LOG=1` prints every frame.

**Choices**

- PING reports only hash and random as available. Each later phase adds its bits.
- The link is down and Wi-Fi join and save answer 11, unsupported. A scan finds no networks. A network name or password
  is never stored.
- `$50`-`$5B` answer with their own opcode and code 11; commands that have no reply stay silent; everything else gets
  the ERROR event with code 11. No command is left without its answer.
- PREFS and CARDCFG are kept in EmuBuddy's config file (`g_cogs_prefs`, `g_cogs_cardcfg`).
- Memory, temperature and voltage in STATUS are fixed numbers; the serial number in CARD_INFO is 0.
- `$C400` reads `$FF`: no slot ROM until phase 3, so that the IIgs doesn't take the card for a disk.
- The Slots window and the Launcher offer the card since phase 5. Bookmarks keep it.

**In the IIgs** (headless, on copies)

- SDK programs at 2.8, 16 and 128 MHz, with the same frames at each speed: PING and SERVICES work. CATALOG, SOCKET,
  WEATHER, VOLUME and STREAM end with an error message, as they should for now. None hangs.
- GS/OS 6.1 starts with the card in. The CoGS Status desk accessory shows the card, its services and the time. The CoGS
  control panel opens; time zone, Auto-sync, Scan and Join each get a proper answer.
- The card's settings outlive a restart when they are in the config file: with `-save` or in a bookmark. A plain start
  with command-line options saves nothing, as with every other setting.
- A boot program sends two PINGs with `sta DATA,x` while a reply is waiting: both replies arrive whole at 1, 2.8, 8 and
  128 MHz, so the byte the store reads does go back.
- Not tried: the classic desk accessory (it lives in the card's own ROM) and a real IIgs with the same programs.

The CI passed on Windows and both Linux versions (run 51023835227). The Mac job was given no machine by GitHub again
("capacity constraints").

## 10. Results of phase 2 (2026-12-22)

`cogs_net.c` is the network, `cogs_json.c` the lookup for JSON_GET. Every connection, web request and name lookup has a
thread of its own; the emulator never waits for one. `tests/run_cogs.py` starts a web, a WebSocket, a TCP and a TLS
server on this computer and runs `test_cogs` against them (694 checks; also clean under the address and thread
sanitizers).

**What works:** HTTP and HTTPS with all flags, JSON_GET, RESOLVE, TCP_PING, sockets plain, with TLS and as WebSocket,
TLS_INFO, and the Wi-Fi commands, which show one network, "EmuBuddy", that is always joined.

**Choices**

- PING now reports `$3F`: network, TLS, HTTP, hash, random, JSON. Bit 7, the network tools, stays off, because
  ICMP_PING and TRACEROUTE answer "unsupported". Without libcurl everything is as in phase 1.
- Every network name and password is accepted, none is stored, and the log leaves them out.
- The card shows 192.168.64.3 (since phase 4 192.168.64.253), an address of EmuBuddy's own network (`net_slirp.c`). Its connections are those of the
  computer, so 127.0.0.1 is the computer itself.
- Only `http://` and `https://` addresses, also after a redirect. libcurl could otherwise read the computer's files.
- What the FIFO has no room for is held in the computer's memory. Above 256 KB the server is made to wait; nothing is
  dropped. Without STREAM a body is awaited whole, up to 1 MB, then it is passed on as it comes.
- A server that sends nothing for 60 seconds ends the request with code 3 (tested with the limit set to 2 seconds). An
  IIgs that takes its time to read is no silence. A connection may take 15 seconds.
- In web requests the card calls itself `EmuBuddy/<version>`, without the word CoGS.
- With HDRECHO the status line and the empty line are included, and `total_len` counts them. The Technical Reference
  leaves that open.
- SEND_ACK waits while more than 64 KB are still to be sent.
- CLOSE for a socket that is not open gives the ERROR event with code 8, except when the server's own CLOSED is still
  unread: then there is only that one.
- On Windows TLS_INFO has no version, cipher or name: Windows' TLS does not tell libcurl.

**In the IIgs** (headless, on copies)

- The SDK's Catalog, Socket and Weather examples work at 2.8, 16 and 128 MHz, with real servers.
- The CoGS control panel in GS/OS: link up, Scan, Join, Test Connection (page status, TLS version, certificate), and in
  Net Tools Lookup, Ping (by TCP), Port and My IP. Trace says "unsupported".
- The SDK gives up after a number of looks at STATUS, not after a time. At high speeds a very slow server can therefore
  be too late for a program, as on an accelerated IIgs.
- Not tried: the Windows build (it compiles; the CI will run its test), a WebSocket or Game Room server on the
  internet, and programs other than these.

## 11. Results of phase 3 (2026-12-22)

`cogs_vol.c` holds the eight disks: mounting, 2IMG headers, the cache, writing. Three sides use it: the commands `$50` to
`$5B` and `$69` (`cogs.c`), the slot ROM (`cogs_sp.c`, reached through `smartport.c`) and the window (`ui_cogs.c`).
`cogs_net.c` got requests for a part of a file. The emulator never waits: a block call that needs the network runs its
ROM instruction again until the block is there, so clock and picture go on.

**What works** (headless, on copies, with a web server on this computer)

- GS/OS 6.1 starts up from an image in drive 1 (Startup = slot 4), and ProDOS 8 as well, also with a server that takes
  3 seconds for every answer.
- Started from slot 7, GS/OS shows the network disks on the desktop. A file copied to one is the same there, both forks.
- Dragging a disk to the Trash empties the drive for good; Restart keeps it. A new address in the window appears on
  the running desktop; the old disk turns grey, as after any eject.
- Bookmarks and Recent keep the addresses (`cogs1` to `cogs8`), and the config file keeps characters such as `% # = & ;`.
- `tests/run_cogs.py`: 1111 checks, also clean under the address and thread sanitizers.

**For the user:** Disks > Network Disks (CoGS), and `-cogs1` to `-cogs8`. Slot 4 must be "Your Card" in the IIgs Control
Panel; the window says so when it is not.

**Different from the real card, on purpose**

- A disk can be written only when the server says `X-CoGS-Writable: 1`. The others are read only from the start: a server
  that overlooks Content-Range could otherwise replace the whole image with one block.
- What was read stays in memory while the disk is mounted, and nowhere else. No cache or list for the next start.
- A server that does not answer shows an empty drive and is tried again every 30 seconds. The start of GS/OS waits for
  it once, 16 seconds at most. A block that can't be read is
  an error, but the disk stays.
- A block is given up after 8 seconds of silence, with a second try on a new connection for reads.
- The server must know byte ranges. For one that sends only whole files the window says "no ranges on server", and
  reads fail with code 11.
- FORMAT does nothing and reports success (or "write protected").
- No check for two disks with the same volume name; no polling for a changed share; no boot menu, CONFIG or desk
  accessory. That GS/OS is running is learned from its extended SmartPort calls.

**Also fixed:** a server that closes a TLS connection without saying goodbye was reported as an error (code 4) with newer
versions of OpenSSL and with Windows. That was the one check that failed in the CI after phase 2.

**Blocked:** disks.a2cogs.com answers EmuBuddy with "403, you have been blocked" (Cloudflare). So the SDK's VOLUME example
ends with error 12, and no disk from there can be mounted. The cause is not known: it may
be the name EmuBuddy, the internet address or another rule. EmuBuddy does not disguise itself; Rob Perissi would have to
look at it. The catalogue on a2cogs.com itself can be read.

**Not tried:** a real CoGS Image Manager share (writing was tested with our own server, after chapter 6), Windows and Linux.

## 12. Results of phase 4 (2026-12-22)

**Byte streams** (`$70` to `$74`, in `cogs_net.c`): http, https and `tcp://`, with the card's 32 KB ring. While it is full
the server waits. Seeking, making stereo mono, and handle 2 (the document that an HTTP command with RETAIN left) work as
described. While a stream is open the card says so in its state register.

**Link layer** (`$40` to `$44` and `$96`, `cogs_link.c`): the frames go into EmuBuddy's own network, the same as the
Uthernet II's (`net_slirp.c`). Bridge and NAT mode, polled or as events. The web gateway starts for it, too.

**What works**

- The SDK's Stream example, at 2.8 and 128 MHz, with a page from a2cogs.com.
- GS/OS 6.1 with Marinetti and the "CoGS" link layer 1.4, at 2.8 and 128 MHz: it connects while the system starts and
  gets its address by DHCP. The browser Peel then shows pages from this computer (192.168.64.254) and, at 128 MHz, from
  the internet by name. A page of 67 KB arrives complete at both speeds. It also works with a network disk mounted, and
  with an Uthernet II in slot 3. The web gateway starts.
- NAT mode with a test program against the real libslirp: a DNS question and the start of a TCP connection.
- `tests/run_cogs.py`: about 1713 checks (the number varies a little with the timing), also clean under the address and thread sanitizers. The link layer is tested there
  against an imitated network.

**Choices**

- The card's own address is now 192.168.64.253. The old one, .3, could be given to a second DHCP client.
- The Apple is one more machine in EmuBuddy's network, not in the house's: nobody outside can call it.
- No MP3 and no other compressed sound: such a stream is refused with code 11. No equalizer. `tool://` and `card:/`
  are refused as well; what they deliver exists only in the real firmware.
- Without the wire byte's NOEQ bit a `$00` arrives as `$01`, as on the card, because a zero stops the IIgs's sound chip.
- A soft reset (CONTROL bit 0) ends streams and leaves an open link alone; the slot's RESET ends both. The Technical
  Reference does not say what happens to the link.
- LINK_IP without an open link answers 8. A seek that fails leaves the stream in the state "error"; it can be closed, or
  replaced by a new STREAM_OPEN.

**Also fixed:** the very first UDP packet after the network had started was lost (libslirp did not know the time yet).
That concerned the Uthernet II, too.

**Not tried:** NAT mode from Marinetti, the IP65 driver, a program that plays sound through a stream. A page
through the web gateway was tried in phase 5; the CI has run the tests on Windows and Linux since.

## 13. Results of phase 5 (2026-12-22)

- **Slots window:** CoGS is the sixth choice for slot 4. Apply plugs it in or takes it out at once, without a restart.
  The line about the web gateway shows for this card, too.
- **Launcher:** `cogs` for slot 4, and a field "Network disk" (`cogs1`) under More settings. The other seven drives work
  as `cogs2` to `cogs8` in the profile file. A game with the card counts as one with Internet.
- **Status bar:** Net out / in counts the packets of Marinetti's link layer; the HD light shows when a network disk is
  used. What the card does by itself (web, sockets) is not counted.
- **Bookmark Editor:** `cogs` for slot 4 and a field "Network disk" on the Drives page; the other seven addresses are kept.
- **Start window:** a setup with the card says "CoGS".
- **Manual** (chapter 4, new pictures), README and CLI.md.
- **Also fixed:** the Launcher's edit window cut off the last choice of slot 3 in German; a row of buttons whose
  names need more room than there is no longer draws them over each other.

Checked headless: the card in and out by mouse, the counter with Marinetti, the light during a start from a network
disk, the editors in EmuBuddy and in the Launcher (also in German), and an https page in Peel through the web gateway.

**Not tried:** a real card next to it, a real CoGS share. `disks.a2cogs.com` answers EmuBuddy with 403.
