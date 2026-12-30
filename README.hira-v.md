# ClemensIIgs.app ("Clemens IIgs"): Clemens on Hira-V

An Apple IIgs (ROM 3) with 4 MiB (1-8 MiB, `ram =`), two 3.5" and two 5.25"
drives, the Ensoniq DOC and the Apple II speaker, the ADB keyboard and mouse,
and joystick 0, from Samir Sinha's [Clemens](https://github.com/samkusin/clemens_iigs)
(MIT, `clemens/LICENSE.txt`), commit `8208d629`. Its core is taken: the 65816
(`emulator.c`), memory and the Mega II/FPI (`clem_mem.c`, `clem_mmio.c`,
`emulator_mmio.c`), the VGC (`clem_vgc.c`, and `render.c` for hi-res and
double hi-res), the sound GLU and DOC (`clem_audio.c`), the IWM and its drives
(`clem_iwm.c`, `clem_drive*.c`, `clem_disk.c`, `clem_smartport.c`), the disk
image formats (`clem_2img.c`, `clem_woz.c`), ADB and the game port
(`clem_adb.c`), the SCC, RTC, timer and the debugger's tables
(`clem_disasm.c`, `clem_debug.c`). Not its ImGui/sokol host (`host/`), its
backend thread, its serializer (`serializer.h`, mpack), its debugger UI, or
its cards (the Mockingboard).

| | |
|---|---|
| `clemens/` | the core, as upstream, with the changes below |
| `hirav/glue.c` | the machine around it: init, the frame loop, disks, sound out, keys, mouse, paddles, typing |
| `hirav/picture.c` | the picture: a WM_INDEXED4 canvas (a palette a row), text and all, 640 x 200 shown as 640 x 400 |
| `hirav/compat.c`, `hirav/sys.cpp` | the C library the core calls (newlib's headers, nothing linked) |
| `hirav/clemv_api.h` | the machine as the frontend sees it (plain C) |
| `clemens.cpp` | the frontend: window, sound, keys, files, settings |
| `host/gshost.c` | the same machine built for the host: the reference every change is held to |

## Status

Built for every machine (`DYN_APPS` in `software/Makefile`), and tested working
on the Tang and the Blackhole (2026-10-26).
- **The Tang** (A25, RV32): held to upstream by `host/gshost.c` (below); no
  `emu/tests/` suite yet. It works on the board; its speed there is not measured.
- **The Blackhole** (X280, RV64): first checked by hand on 2026-10-23, booting
  `/sd/iigs/system.2mg` (`hw_platform/blackhole/docs/Porting.md`, log). <!-- sd-compat: history -->

Built with `uint32_t` as `unsigned int` (`-U__UINT32_TYPE__ ...`, the
Makefile, for both machines): newlib's riscv32 one is `unsigned long`, the same 32 bits, but
Clemens's prototypes and definitions then disagree. `compat.c` is built
without it (it is newlib's own).

## The keyboard and the joystick

The keyboard is the IIgs's ADB keyboard, two ways (the setting `keyboard`): by position (the
default: key for key) or by characters (what the PC's key types is what the IIgs gets, on its US
layout, the IIgs's Shift pressed for a character that needs it). Its own keys and joystick 0 are
game controls (docs/Gamepads.md, "Clemens IIgs"): Open Apple, Option, Control, RESET, and the joystick's
two buttons, four directions and X and Y axes (`clemv_paddle`), bound in `controls.cfg` (defaults:
left Alt, right Alt, left Ctrl, F12; the joystick unbound, since the IIgs has its own keypad).
Ctrl+F2 opens the dialog.

## The window

The picture is 640 × 400: a canvas view of 640 × 200, a palette a row (`WM_INDEXED4`), text and
all -- Super Hi-Res 640 mode is its native width; 320 mode and the Apple II modes are drawn into
it doubled across. The window manager draws it at the window's size, box-filtered
(`software/apps/common/picture.hpp`): drag the frame to any size and the picture fits inside,
centred, its proportions kept; let go and the window shrinks round it. Ctrl+F11 / Ctrl+F12 (Ctrl
alone) step to the next whole size; never below ¼ or above 4×. It opens at the size it last had
(`state.cfg`), or `--size=WxH`, `--size=I:O`, `--size=auto` (the biggest whole size that fits,
2× at most). Control-Reset is Ctrl+Shift+F12 (the IIgs ignores the Shift); Ctrl+Alt+F12 restarts.
Text used to be a 1-bit window text layer, which could not be scaled; it is drawn into the canvas
now (`hirav/picture.c`), each text line 8 rows with the IIgs's 16 colours for their palette.

## The ROMs and disks

None are in the repo (`.gitignore`). In a `roms` folder
(`/net/data/roms/iigs/`, `/local/disks/sys/data/roms/iigs/`):

- `gs_rom_3.rom`, 256 KiB: banks $FC-$FF in order -- the FC-FD chip's 128K
  then the FE-FF chip's: `cat "Apple IIgs FC-FD ROM3 - 341-0737 - 27C1001.bin"
  "Apple IIGS ROM 3 Banks FF-FE - 341-0748 (new).bin" > gs_rom_3.rom` (the
  "(new)" dumps are already FE-then-FF; the reset vector at the end is $FA62).
  Clemens supports ROM 3 only.
- `Apple2e_Enhanced_Video.rom`, 4 KiB: the character set (the enhanced //e's,
  which is the IIgs's); also looked for in
  `/net/data/roms/apple2/` and `/local/disks/sys/data/roms/apple2/`.

Disks in a `disks` folder (`/net/data/assets/iigs/`,
`/local/disks/sys/data/assets/iigs/`): `.2mg`, `.po`, `.woz`
(over 140K: a 3.5" disk; 140K: a 5.25"), `.dsk`, `.do`. `ClemensIIgs system`
boots `system.2mg` (GS/OS 6.0.2's System disk: to the Finder in about 150
emulated seconds, as a real floppy does). `ClemensIIgs dos33 +RUN HELLO|` types
the text 25 s in (`|` a RETURN). Read-only for now: nothing is written back. A path to a folder
is taken by its last name as a bare disk name, so `ClemensIIgs system` typed in
Navigator in `/local/disks/sys` (which the shell hands over as `/local/disks/sys/system`, the system
services' folder) still finds `system.2mg` (`76f09d8`, 2026-10-23).

## Changes to the core

Every one is under `#if defined(HIRAV)` (or a macro that is empty without
it) and commented `Hira-V:` (`grep -rn Hira-V clemens/`).

Porting:
- `external/cross_endian.h`: newlib has no `<endian.h>`: the compiler's byte
  swaps, little-endian.
- `clem_debug.c`: the debug log buffer 4 KiB, not 6.5 MiB (a dynamic
  program's `.bss` is in its image).
- `emulator.c`: the empty RAM bank (64 KiB) on the heap; `emulator_mmio.c`'s
  unused copy guarded out.

Speed (each held to upstream by `host/gshost.c`, below):
- `clem_cycle.h`: the scanline counter without `% 65`; the PHI0 sync without
  a 64-bit remainder (to the edge is within a step: itself or 0).
  `HIRAV_CYCLE_INLINE`: always inlined into `clem_mem.c` only.
- `clem_mem.c`: `clem_read`/`clem_write` handle plain memory in a leaf
  function; I/O pages go to upstream's, renamed `_clem_read_full`/`_full`.
- `emulator_mmio.c`: lazy device syncs -- each device synced when it is due,
  I/O catching up only the device it reaches; the common step one compare
  against the next event's clock; the Mega II count and 60 Hz timer brought
  up to date only when looked at.
- `clem_mmio.c`: `hirav_mmio_catch_up` before every I/O read and write.
- `clem_iwm.c`: the SmartPort bus call cached with the drive off; whole bit
  cells skipped to the next scanline edge; the speed gate skipped when its
  inputs are unchanged; `clem_iwm_glu_sync_to`; the hold timer's ns only
  while it runs.
- `clem_audio.c`: no divide below a sample's time; the DOC slot counted
  along; halted oscillators' cycles counted off at once.
- `clem_mmio_types.h`: the fields all that needs.

## Testing: `host/gshost.c`

`gshost ROM FRAMES [OUT]` runs the machine for that many frames and writes
`OUT.txt` (each frame: a hash of the Mega II banks, the CPU registers and the
clock; a hash of its sound; the steps it took), `OUT.ppm` (the composed
picture) and prints the 40-column text screen. Built with `-DHIRAV` it is
this port's core; without, upstream's -- the reference.

| | |
|---|---|
| `GSHOST_DISK=D:PATH[,D:PATH]` | disks: drive 0/1 3.5", 2/3 5.25" |
| `GSHOST_TYPE=F:TEXT` | typed from frame F (`clemv_type`) |
| `GSHOST_INPUT=F:k:CODE:DOWN,...` | before frame F: an ADB key (`k`), the mouse (`m:X:Y:B`), joystick 0 (`j:X:Y:B`), a poked byte (`p:BANK:ADDR:V`), a canned DOC oscillator (`doc`) |
| `GSHOST_CHARROM`, `GSHOST_SNAP=N` | the character set; a PPM every N frames |
| `GSHOST_PICHASH`, `GSHOST_NOHASH` | each frame's picture hashed too; no hashes (profiling) |

## Open

- Writing disks back; SmartPort hard disks (`clemens_assign_smartport_disk`
  and Clemens's `clem_prodos_disk.cpp`, C++, not ported).
- Super Hi-Res 320 mode, and the Apple II modes, are drawn doubled into the 640-wide texture
  (a frame may mix 320 and 640 lines, per line's SCB); a 320-wide texture while no line is in
  640 mode would halve that work.
- The keypad as joystick 0 (`clemv_paddle` exists); the second pointer (the
  host's arrow shows over the IIgs's).
- An `emu/tests/` suite (the equivalence runs live outside the repo so far).
- Speed on the Tang board.
