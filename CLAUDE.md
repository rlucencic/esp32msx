# esp32msx: MSX1 and MSX2 on the Makerfabs MaTouch ESP32-S3 7" and the M5Stack Tab5

An MSX1 (64 KB, TMS9918A/9929A) or MSX2 (a memory mapper of 128 KB to 2 MB,
the Tab5 to 4 MB; V9938 with 128 KB VRAM, RP5C01 clock), 50 or 60 Hz: the Z80 on esp32emu's core with the
MSX's M1 wait state, the slots and subslots, the PPI and keyboard, the
AY-3-8910 with the key click, two floppy drives behind a WD2793 (Philips
style disk ROM), a Sunrise IDE hard disk with Nextor, and ROM cartridges with
their mappers and Konami's SCC. An LVGL setup screen, a web page for images
and live status. ESP-IDF v5.5.6, C.

The board side (tasks, LCD, touch, SD, WiFi, BLE, setup screen, web page,
console) and the Z80 core are the shared library in `../esp32emu`, also used
by `../esp32ste`, `../esp32mac`, `../esp32cpc`, `../esp32zx`, `../esp32cbm`,
`../esp32xl` and `../esp32gs`. The Z80's MSX memory (eight 8 KB banks and the
subslot register at `$FFFF`) is its `CONFIG_Z80_MSX` option. See its
CLAUDE.md; changes there need all projects built, for both boards.

## Hardware

Makerfabs MaTouch ESP32-S3 Parallel TFT with Touch 7", ESP32-S3-WROOM-1-N16R8
(16 MB flash, 8 MB octal PSRAM), 1024x600 RGB565 panel, GT911 touch, microSD,
MAX98357A amplifier. Pins: `../esp32emu/components/emu/include/emu/board.h`.
The native USB port is the console, `/dev/cu.usbmodem1101` on the user's Mac.
The Tab5 is `/dev/cu.usbmodem3101` (its hardware: `../esp32emu/CLAUDE.md`).

## Build, flash, debug

```sh
bash -c '. $IDF_PATH/export.sh >/dev/null 2>&1; \
  export IDF_PYTHON_ENV_PATH=/Users/robertlucencic/.espressif/tools/python/v5.5.6/venv; \
  export PATH=$IDF_PYTHON_ENV_PATH/bin:$PATH; \
  idf.py build && idf.py -p /dev/cu.usbmodem1101 app-flash'
# the Tab5:
  idf.py -B build-tab5 -DIDF_TARGET=esp32p4 -DSDKCONFIG=$PWD/build-tab5/sdkconfig build
  idf.py -B build-tab5 -DIDF_TARGET=esp32p4 -DSDKCONFIG=$PWD/build-tab5/sdkconfig -p /dev/cu.usbmodem3101 flash
```

- `app-flash` writes only the app; `idf.py flash` also writes the ROMs in
  `roms/` (not in git) into 16 KB slots of the `msx_roms` partition
  (0x810000, 256 KB): `msx.rom` 0, `msx2.rom` 2, `msx2ext.rom` 4,
  `disk.rom` 5, `nextor.rom` 6 (top `CMakeLists.txt`, `main/rom_store.c`).
  The partition overlaps the other machines' ROM partitions: switching a
  board needs a full `idf.py flash` there (and here). NVS (WiFi, BLE
  pairings) is shared. A ROM of the same name in `msx/roms/` on the SD
  card (any case; the cartridges' folder) overrides the flashed one (until
  2026-11-17 a shared `roms/`, until 2026-11-18 cartridges in `msx/`:
  esp32emu's `tools/sd_folders.ps1` moves an old card's files).
- `../esp32emu/tools/emu_console.py PORT log N | screenshot F.png | lcd F.png | send "cmd" ... | info | reset | profile ELF [N]`
  with the IDF venv's Python (`-I`).
- `curl http://msx.local/api/status`; disks `curl -T img http://msx.local/disks/`,
  `PUT /api/drive/<n>` (1 and 2 the floppies, 3 the hard disk, 4 the cartridge,
  5 the second cartridge).
- The web page's machine card (`status()`, `main/main.c`) shows the state
  now: the Z80's interrupt mode, the slot in each page and what's there
  (BIOS, BASIC, a mapper segment, a MegaROM's banks, SUB-ROM, disk ROM,
  Nextor), the VDP's mode as its SCREEN with size, colours, page or name
  table, border, sprites, line interrupt, the palette as swatches (the
  V9938's as written, `palette9`), the AY's and the SCC's channels, the
  CAPS lamp, the special keys, the joystick, the drives. The core's copies
  for it: `msx_get_status()`, `msx_get_video()`, `msx_get_sound()`. The
  whole reply has 4 KB (esp32emu's `STATUS_SIZE`); the rows' longest case
  (an MSX2 with an SCC cartridge, all channels sounding) is ~1.8 KB of it,
  measured on the host: keep them short.
  Inserting while the setup screen is open is refused: resume first.
- Flashing restarts the board and ends the user's session: say so first.

Console commands: the shared ones (`s` `L` `r` `F` `t` `i` `p`) and the
MSX's (`main/main.c`): `k <n>` tap a key (row x 8 + column: 63 RETURN, 64
SPACE), `K <n> 0|1` (48 SHIFT, 49 CTRL, 60 STOP), `T <text>` type (`\n`
RETURN; a key down 2 frames, up 2; after what's still being typed),
`j <port> <bits>` joystick (1 up 2 down
4 left 8 right 16 A 32 B), `R <model> [hz] [KB]` restart as 0 MSX1, 1 MSX2,
at 50 or 60 Hz, with the MSX2's mapper in KB (128 to 2048, the Tab5 4096). Touches: Start `t 850 532` (MaTouch), `t 1065 637` (Tab5).

## Layout

| Path | What |
|---|---|
| `main/main.c` | The MSX as an `emu_machine_t`: memory, ROMs, choices (model, memory, video, floppy), key map, joystick, the drives (A:, B:, hard disk, cartridge), status, console |
| `main/settings.c`, `rom_store.c` | NVS settings (`msx`: model, video, floppy, joystick, ram_kb), the ROM partition |
| `components/msx/msx.c` | Slots and memory, the PPI and keyboard, the I/O ports, the frame loop, typing |
| `components/msx/vdp.c` | TMS9918A / V9938: all modes, sprites, the V9938's commands |
| `components/msx/psg.c` | AY-3-8910, SCC, key click: events replayed on the speaker's task |
| `components/msx/fdc.c` | WD2793 (Philips style) and `.dsk` images; blank formatted disks |
| `components/msx/ide.c` | Sunrise IDE with Nextor; blank FAT16 hard disks |
| `components/msx/cart.c` | Cartridges and their mappers |
| `components/msx/rtc.c` | The RP5C01 |
| `components/msx/host/` | Host build for testing on the Mac |
| `roms/` | The ROM images (not distributed; see its README) |

## Architecture

- **Memory**: the Z80 core's eight 8 KB banks (`CONFIG_Z80_MSX`); each slot
  or subslot describes its blocks (`slot_t`: read and write pointers, or
  NULL for a device's registers); `memory_update()` maps the selected ones
  after any change of the primary slots (PPI A), a subslot register (`$FFFF`
  of an expanded slot: the core hands those accesses over), a mapper segment
  or a cartridge bank. Slot 0 BIOS, 1 the cartridge, 2 the Sunrise IDE
  (Nextor; only with a hard disk inserted) or else the second cartridge,
  3-0 RAM / mapper, 3-1 SUB-ROM, 3-2 disk ROM.
- **The mapper's size** (setup screen "Memory", MSX2 only; an MSX1's row is
  its one 64 KB button: the runtime's `choice_names()`): `reserve_memory()`
  reserves the chosen size at power-on (as much as fits next to 3 MB for
  the rest), an MSX1 uses 64 KB of it. A larger size later: `start()`
  restarts the board, which reserves it first thing. The segment registers
  read back with the bits above the size set: `PRINT HEX$(INP(&HFC))` in
  BASIC gives 83 with 2 MB, E3 with 512 KB. The MaTouch stops at 2 MB (3.4
  MB of its PSRAM free while running with 512 KB; cartridges come out of
  that).
- **Floppy Off** leaves the disk ROM out (an MSX without drives): MSX1 BASIC
  has 28815 bytes free instead of 23430, as some cassette-era programs need.
- **Timing**: a frame is 262 (60 Hz) or 313 (50 Hz) lines of 228 T-states at
  3.58 MHz. The Z80 gets a wait state on every M1 cycle as the MSX engine
  adds one: counted from the refresh register's advance.
- **Video**: lines drawn when the beam has passed them; a frame where nothing
  shown changed isn't drawn again. 576x240: the 512 hires pixels (256-pixel
  modes doubled) and 32 of border each side; 192 or 212 lines in the middle.
  On the board `view_width` 800: 800x600, nearest pixel. The `Video` choice
  forces 50 or 60 Hz (the V9938's NT bit; the TMS9929A for MSX1).
- **Sound**: AY at the clock / 2, SCC, key click: register writes are events
  stamped in output samples (clock / 112 = 31,960 Hz), replayed on the
  speaker's task.
- **Floppies** ("Floppy 1" and "Floppy 2" on the setup screen and web page:
  A: and B:, or B: and C: with a hard disk): `.dsk` raw sectors, read and
  written through to the file; the drive's motor runs on 3 s (the disk ROM
  waits a second for it); disk change reported once through `$7FFF` bit 5.
  New disks: formatted 720 KB or 360 KB FAT12.
- **Hard disk**: Sunrise IDE (after openMSX's) with Nextor 2.1.4, one master
  device: a raw image of 512-byte sectors, in place. New disks: an MBR with
  one FAT16 partition from sector 63 (32 or 128 MB). In slot 2, below the
  disk ROM, Nextor starts first and runs the floppies too: with a hard disk
  inserted it is **A:** and the floppy drives **B:** and **C:** (as on a
  real MSX with a Nextor cartridge); without one, the floppies are A: and B:.
- **Cartridges**: plain up to 64 KB (placed by their header) and MegaROMs
  (ASCII 8, ASCII 16, Konami, Konami SCC), the mapper guessed from the code
  as fMSX does, or chosen (2026-12-21): the setup screen's **Mapper** row
  (Auto, ASCII 8, ASCII 16, Konami, SCC; NVS `mapper`) for slot 1, at the
  next start (`msx_cart_mapper()`, then any size goes through that
  mapper); the drive's web row says "(guessed)" or "(chosen)". A second
  cartridge (drive **Cartridge 2**, 2026-12-21) goes in slot 2 while no
  hard disk puts the Sunrise IDE there: each refuses while the other is
  in, with the reason; its mapper is always guessed (a row for each slot
  would make seven setup rows with the sound's; the runtime takes six
  choices, `EMU_UI_MAX_CHOICES`, and seven rows weren't tried on the
  boards' 600-pixel screen). The SCC is one chip: two SCC cartridges share it.
  The web page's MegaROM banks are slot 1's.
- **Clock**: RP5C01 on both models (MSX1 BIOSes with a clock ask for the
  date without one); block 2 starts with the BIOS's defaults (else SCREEN 1,
  WIDTH 29).

### Persistent state

- NVS `msx`: `model`, `video`, `floppy`, `joystick`, `ram_kb` (the MSX2's
  mapper, default 512), `mapper` (slot 1's cartridge, 0 guessed);
  `msxdisks`: the drives' images (`disk_e` the second cartridge). SD card: images in `msx/`, cartridges and overriding
  ROMs in `msx/roms/`.

## Performance (measured 2026-10-18)

- MaTouch: 100%, core 1 ~32%. Tab5: 100%, core 1 ~22%.
- MaTouch, 2026-12-02, the speaker on: with the 32 KB instruction cache
  internal RAM was 8.5 KB free and 40 bytes at the least during an 8 MB
  upload; with 16 KB (`sdkconfig.defaults` since): 24.1 KB free, 14.0 KB
  the least, the upload back identical. At MSX BASIC 100%, core 1 36.6%
  against 36.5% with 32 KB. Its disk loads not measured with 16 KB.

## Lessons

- **The MSX2's clock RAM holds the BIOS's screen settings**: zeroed, it
  started in SCREEN 1 with WIDTH 29. Block 2 gets the defaults.
- **MSX1 BIOSes ask for the date** when there's no clock chip answering: the
  RP5C01 is on both models.
- **The disk ROM waits for the motor**: without the motor status in `$7FFF`
  bit 4 it waited a second on every access.
- **50 Hz BIOS, 60 Hz picture**: the V9938 takes its frame rate from R#9's
  NT bit, which the BIOS sets from its own flag; the `Video` choice holds it.
- **Test cartridges for page 2 must select their slot** (ENASLT): the BIOS
  only maps page 1 for a cartridge it starts.
- **Nextor must start before the DOS1 disk ROM**: in slot 3-3, after the disk
  ROM in 3-2, the DOS1 kernel became the master and Nextor's FAT16 hard disk
  gave "Disk I/O error" (it only worked with the floppies off). Slot 2 makes
  Nextor the master; the disk ROM's drives come after its own.

## Testing

- Doubled tile pixels are measured in
  `docs/tile-pairs-experiment-2026-11-08.md`. The outlined, unrolled aligned
  `pattern8` saves 17.4–26.3% in P4 tile-row kernels. Lilly's valid LCD-on
  repeat reduces combined renderer share from 41.3–42.1% to 38.8–39.1%,
  including the new helper; both builds stay near 60 FPS. Cost: +314 bytes
  linked text, +32 bytes common line stack, and ~12% slower halfword-only
  fallback (normal frames are word-aligned). Native oracles, six software
  replays and S3/P4 builds pass. An initial stale-LCD run is excluded and
  documented; do not reuse its timings. S3 timing remains unmeasured.
  Sprite compositing is measured in the follow-up below.

- Sprite composite bounds are measured in
  `docs/sprite-bounds-experiment-2026-11-08.md`. Over two million native
  row/status/oracle cases and six software replay pairs pass. The isolated
  P4 captured-row kernel costs 10.55% less, with a 1.44% empty-list cost
  increase and +62 bytes linked text; stack is unchanged. Shared display
  fixes discovered during the trial are documented in
  `../esp32emu/docs/display-reliability-2026-11-08.md`. Both full-app
  comparison builds include those fixes. S3 timing remains unmeasured.

- Real-software validation is recorded in
  `docs/software-profile-2026-11-07.md`: six original/retained replays match
  at 114 pictures, eighteen visible-memory/VRAM snapshots and six supported
  audio captures. Lilly's SCREEN 4 gameplay is profiled on Tab5 with both
  builds; its retained core-1 idle is slightly lower despite capped FPS.
  Host command counts are zero after frame 3000 in these replays. The tile
  follow-up above measures `pattern8`; sprites remain the next target.
  Zevimodoki's 64 KB ROM returns to BASIC in both builds; its disk version
  reaches gameplay.
  MSX-Music, later stages, physical input/audio and S3 timing remain open.

- Two packed-bit `pset` rewrites are rejected in
  `docs/logical-pixel-experiment-2026-11-07.md`: exhaustive pixel and
  command/transfer checks pass, but common COPY/NOT paths regress despite
  selective OR/XOR or transparent-zero savings. Production source and
  Tab5 are restored to the retained implementation. The software follow-up
  above now provides a bounded real-game comparison and selects tile/sprite
  work before further command specialization.

- HMMV/HMMM byte-stride iteration is measured in
  `docs/command-stride-experiment-2026-11-07.md`: 65,248 full VRAM/state
  comparisons, 58,224 byte-command oracles, eighteen host pictures, four
  exact P4 LCD comparisons and S3/P4 builds. Large-command P4 cost falls
  14.6–67.2%; YMMM controls cost 1.3–2.5% more. The report records the
  additional register-write stack/code cost and synthetic-only throughput.
  The logical-pixel follow-up rejected two forms; S3 timing remains open.

- SCREEN 5/7's sixteen-color row helper is measured in
  `docs/screen57-palette-experiment-2026-11-07.md`: 262,144 differential
  rows, 32,768 oracle rows, ten host pictures, four exact P4 LCD captures,
  full profiles and S3/P4 builds. P4 row costs fall 20.6–26.7% / 24.2–28.3%;
  the report records stack and core-0 observations. Next profile VDP
  command fill/copy workloads; S3 timing and real software remain open.

- SCREEN 6's row-local four-color helper is measured in
  `docs/screen6-palette-experiment-2026-11-07.md`: native differential/oracle
  checks, ten host pictures, full P4 LCD/profile comparisons and S3/P4 builds.
  It preserves the other modes' stack frame and reduces rendering work;
  the report records control observations and unmeasured S3 timing.

- The SCREEN 7/8 paired VRAM-bank trial is in
  `docs/bitmap-banks-experiment-2026-11-07.md`: native pixel/address checks,
  host bitmap fixtures, P4 timing/full LCD comparisons and S3/P4 builds.
  It measures synthetic P4 rendering headroom; S3 runtime, games, physical
  input and speaker checks remain open.

- **Debugger** (esp32emu's `components/emudbg`, the VS Code extension
  `../esp32emu-vscode`): the board serves it on port 6502;
  `MSX_DEBUG=<port> build/msx_host ...` serves it from the host build, which
  then runs in real time until killed. The CPUs (Z80), `where()`,
  the screen and typing are described in `components/msx/msx.c` (`emudbg_set_machine()`
  at every init).

- **Host build**: `make -C components/msx/host`, then `build/msx_host
  [frames] [out.ppm]`. Environment: `MSX_ROMS=<folder>`, `MSX_MODEL=2`,
  `MSX_RAM=<KB>`, `MSX_HZ=50|60`, `MSX_NODISK=1`, `MSX_DISKA=`, `MSX_DISKB=`,
  `MSX_NEWDISK=<path>`, `MSX_NEWHD=<path>`, `MSX_HD=<image>`,
  `MSX_CART=<rom>` (`MSX_CART2` slot 2's), `MSX_MAPPER=<0-4>`
  (`MSX_MAPPER2`), `MSX_TEXT=1`, `MSX_WAV=<file>`, `MSX_TRACE=<pc>:<n>`,
  `MSX_STATUS=1`, `MSX_SCRIPT=<file>` (lines `<frame> <command>`: `type`,
  `key <n> 0|1`, `joy <port> <bits>`, `shot <file.ppm>`, `text`,
  `insert <drive 1-2> <path>`, `eject <drive>`, `reset`, `peek <hex>`,
  `dump <hex> <n>`, `vram <hex> <n>`, `vdp`, `flush`).
- Checked: MSX1 and MSX2 BASIC, the screen modes and sprites, the V9938's
  commands, floppies (LOAD/SAVE, FILES, new blank disks), Nextor from a
  new hard disk (FAT16, SAVE/FILES), cartridges of each mapper (test ROMs),
  the SCC and AY sound (recorded on the host), on both boards. The Memory
  row (2026-10-18): MSX1 shows its 64 KB, MSX2 the sizes; 2 MB on the
  MaTouch and 4 MB on the Tab5 restarted the board into an MSX2 with that
  much, the mapper registers read 83 82 81 80 and 03 02 01 00.
- **Cartridges** (`tools/cartcheck.py test build/msx_host roms`, made ROMs,
  no disk ROM so $E1xx is free; 2026-12-21): a 128 KB MegaROM whose INIT
  writes $6000 and reads $4100 from RAM (ASCII 16 sees bank 3, Konami its
  fixed bank 0): guessed ASCII 16, Konami chosen, ASCII 16 chosen; a plain
  ROM in slot 2 beside it (both INITs), alone, and not with a hard disk
  in (the IDE takes slot 2): 9 checks. `make -C components/msx/host
  check` (14) as before. sdlmsx headless: both from the command line
  (sdlemu's images fill successive drives since), "ASCII 16 (guessed)",
  the Mapper row's Konami after a reset "(chosen)" with $A0, the hard
  disk and Cartridge 2 refusing each other.
- **Not checked by hand**: games, a Bluetooth keyboard and joystick on the
  MSX, sound on the speakers.
- **Free disk space** (web page): floppies' FAT12 (`msx_floppy_space()`)
  and the hard disk's MBR + FAT16 (`msx_hd_space()`), counted at insert
  and on the emulation task after a flush. Host: Nextor's own counts;
  Tab5 (2026-10-21): a blank floppy 730112.

## Open items

- No cassette, printer, MSX-MUSIC/FM-PAC, MSX-AUDIO; no MSX2+ or turbo R.
- `.dsk` only (no `.dmk`); one hard disk.
- Public on GitHub (`github.com/rlucencic/esp32msx`, pushed to `main`).
  Licence: MIT (`LICENSE`).
- **Clock** (the clock audit, 2026-10-21: `../esp32emu/CLAUDE.md`, To do):
  before NTP (the MaTouch at 1970) the RP5C01's year (year - 1980) is
  negative and its tens digit reads as garbage (`rtc.c`); a clock set by the
  MSX before NTP is shifted by NTP's step (the offset).

## Working with the user

- Expects changes built, flashed and checked on both boards (MaTouch first),
  then a short report of what was verified and what wasn't.
- Keep their private data (WiFi name, IP, SD card contents) out of anything
  meant for publishing.
