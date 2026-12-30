# Clemens IIgs

`ClemensIIgs.app` ("Clemens IIgs"; `Clemens.app` until 2026-11-17): an Apple IIgs (ROM 3) with
4 MiB, two 3.5" and two 5.25" drives, in a window, for Hira-V. It is Samir Sinha's Clemens with a
Hira-V frontend.

This repository is one of the "Hira-V Ports": a program another project wrote, made to run on
Hira-V as an app bundle. Hira-V's `software/ports/README.md` describes them all.

## Upstream

| | |
|---|---|
| Project | Samir Sinha's Clemens: <https://github.com/samkusin/clemens_iigs> |
| Commit | `8208d629` |
| Taken | the core, in `clemens/`: the 65816, memory and the Mega II/FPI, the VGC, the sound GLU and DOC, the IWM and its drives, the disk image formats, ADB and the game port, the SCC, RTC and timer; and upstream's `LICENSE.txt` |
| Not taken | the ImGui/sokol host, the backend thread, the serializer, the debugger UI, the cards (the Mockingboard) |

## Licence

MIT: [LICENSE.txt](LICENSE.txt) has the full text (upstream's, also kept as
[clemens/LICENSE.txt](clemens/LICENSE.txt)); `clemens/external/cross_endian.h` is public domain.
Hira-V's own files here (the table below) are under the Mozilla Public License 2.0 (MPL-2.0), as is the Hira-V SDK the port builds against; each of their source files carries MPL-2.0's notice, and the MPL-2.0 text is at the end of LICENSE.txt. `hirav/picture.c`'s colour table is Clemens's (MIT), as LICENSE.txt says.

## What Hira-V changed and added

Changes inside `clemens/` are described in [README.hira-v.md](README.hira-v.md), "Changes to the
core". Hira-V added:

| File | What |
|---|---|
| `clemens.cpp` | the frontend: the window, sound, keys, files, settings |
| `hirav/glue.c` | the machine around the core: init, the frame loop, disks, sound out, keys, mouse, paddles, typing |
| `hirav/picture.c` | the picture: a WM_INDEXED4 canvas (a palette a row) |
| `hirav/compat.c`, `hirav/sys.cpp` | the C library pieces the core calls (newlib's headers, nothing linked) |
| `hirav/clemv_api.h` | the machine as the frontend sees it (plain C) |
| `host/gshost.c` | the same machine built for a PC: the reference every change is held to |
| `ClemensIIgs.app/`, `icon.txt` | the bundle's skeleton (`info.cfg`, strings) and its icon |

## Building

Not on its own: this repository is a submodule of Hira-V, at `software/ports/ClemensIIgs`, and is
built only as part of Hira-V. It needs Hira-V's headers (`software/include/`), its libraries
(`software/lib/NAME/`, included as `"NAME/NAME.hpp"`) and its `software/Makefile`.

- Fetch it with Hira-V: `git clone --recurse-submodules`, or `git submodule update --init
  software/ports` in a clone. A port that is not checked out is left out of the build
  (`PORTS_ABSENT`).
- Hira-V's `software/Makefile` builds it with the other apps (`make -C software apps`; also
  `all`, `disk`, `install-apps`, `install-disk`). There it is the program `clemens`
  (`PORT_PROGS`: `clemens:ClemensIIgs`) and the bundle `ClemensIIgs.app`; its rules are the section headed
  CLEMENS IIGS.
- Products: `software/build_out/<config>/ports/ClemensIIgs/` (the objects, `clemens.elf`, `clemens.bin`,
  the bundle `ClemensIIgs.app`), and the zar bundle the installs put on a card,
  `software/build_out/<config>/apps/packed/ClemensIIgs.app`.
- Its base settings are Hira-V's `software/disk/config/ClemensIIgs/app.base.cfg`.

## Machines

Built for every Hira-V machine (`DYN_APPS` in Hira-V's `software/Makefile`): the Tang (Andes A25, RV32), the Blackhole (X280), the Pioneer (SG2042), the VisionFive 2 (JH7110) and the SpacemiT K3. Hira-V's `software/ports/README.md` records it as tested working on the Tang and the Blackhole (2026-10-26).

## ROMs and data

The IIgs ROM 3 as one 256 KiB file, `gs_rom_3.rom` (Clemens supports ROM 3 only), and the enhanced
//e's character set, `Apple2e_Enhanced_Video.rom`, in the settings' `roms` folders:
`/net/data/roms/iigs/`, then `/local/disks/sys/data/roms/iigs/` (the character set also in
`/net/data/roms/apple2/`, `/local/disks/sys/data/roms/apple2/`). Disk images (`.2mg`, `.po`, `.woz`, `.dsk`,
`.do`) in the `disks` folders: `/net/data/assets/iigs/`, then `/local/disks/sys/data/assets/iigs/`. None are in
this repository (`.gitignore` keeps out `roms/` and the image formats). How to make
`gs_rom_3.rom` from the two chip dumps is in [README.hira-v.md](README.hira-v.md).

ROMs, disk images and game data are never committed to this repository.

## Status and limits

- Held to upstream by the host reference; no `emu/tests/` suite yet. Its speed on the Tang board
  is not measured.
- Disks are read-only: nothing is written back. SmartPort hard disks are not ported.
- Not yet: the keypad as joystick 0; a narrower texture for the 320-wide modes.

## Using it

```
ClemensIIgs                  the IIgs with no disk: "Check startup device!"
ClemensIIgs System.2mg       an 800K disk in 3.5" drive 1 (slot 5), booted
ClemensIIgs prodos.po        a 140K disk in 5.25" drive 1 (slot 6); A.2mg B.po: one in each
ClemensIIgs dos33 +RUN HELLO|  ...and everything after the + typed 25 s in (| a RETURN)
ClemensIIgs --blend-640 ...  Super Hi-Res 640 mode softened, as a monitor showed it ([1/4, 1/2, 1/4])
```

### Settings

`/local/disks/sys/config/ClemensIIgs/app.cfg` over `app.base.cfg`: `roms` (folders the IIgs ROM and the //e's
character set are looked for in), `disks` (folders a bare disk name is looked for in), `ram` (KiB),
`blend640` (`yes`/`no`), `keyboard` (`positions` or `characters`, below).

### The keyboard

The IIgs's ADB keyboard, two ways (the setting `keyboard`):

- **positions** (the default): key for key, the IIgs's key where the PC's is (Apple's ADB key
  codes).
- **characters**: what the PC's key types is what the IIgs gets, on its US layout — the IIgs's
  Shift pressed for a character that needs it, the PC's own not passed on. A key typing no such
  character, or with Ctrl, Alt or Windows held, goes by position.

Right Alt and Windows are Option, Caps Lock is Caps Lock. The mouse is the IIgs's: its cursor
follows the pointer.

### The controls

The IIgs's own keys and joystick 0 are game controls (Hira-V's docs/Gamepads.md, "Clemens IIgs"), each bound to
keys and/or a game controller's controls, in `/local/disks/sys/config/ClemensIIgs/controls.cfg` over
`controls.base.cfg`. **Ctrl+F2** opens the Controls dialog. A key bound to a function is the
function's, not typed.

| Function | Default key |
|---|---|
| Open Apple (Command) | Left Alt |
| Option | Right Alt |
| Control | Left Ctrl |
| RESET (Ctrl+Shift+RESET: Control-Reset; Ctrl+Open Apple+RESET: a restart) | F12 |
| Joystick button 0, button 1 | none |
| Joystick up, down, left, right (a paddle at its end) | none |
| Joystick X, Y (axes: a controller's stick) | none |

The joystick is unbound by default (the IIgs has a keypad of its own): set it in the dialog.

### The app's own keys

| Key | |
|---|---|
| Ctrl+F2 | the Controls dialog |
| Pause | pause |
| Ctrl+F11 / Ctrl+F12 | the picture a whole size smaller / bigger |

## More

- [README.hira-v.md](README.hira-v.md): how it was ported, the ROMs, the changes to the core, testing
- [docs/ClemensIIgs_Porting.md](docs/ClemensIIgs_Porting.md): what the port taught
