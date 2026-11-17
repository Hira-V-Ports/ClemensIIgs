# Clemens IIgs

`ClemensIIgs.app` ("Clemens IIgs"): an Apple IIgs (ROM 3), Samir Sinha's Clemens with a Hira-V frontend. How it was
ported and its internals: [README.hira-v.md](README.hira-v.md). Source: `clemens.cpp` (the
frontend), `hirav/glue.c` (the core's glue), `clemens/` (upstream).

```
ClemensIIgs                  the IIgs with no disk: "Check startup device!"
ClemensIIgs System.2mg       an 800K disk in 3.5" drive 1 (slot 5), booted
ClemensIIgs prodos.po        a 140K disk in 5.25" drive 1 (slot 6); A.2mg B.po: one in each
ClemensIIgs dos33 +RUN HELLO|  ...and everything after the + typed 25 s in (| a RETURN)
ClemensIIgs --blend-640 ...  Super Hi-Res 640 mode blended, as a monitor showed it
```

## Settings

`/sd/config/ClemensIIgs/app.cfg` over `app.base.cfg`: `roms` (folders the IIgs ROM and the //e's
character set are looked for in), `disks` (folders a bare disk name is looked for in), `ram` (KiB),
`blend640` (`yes`/`no`), `keyboard` (`positions` or `characters`, below).

## The keyboard

The IIgs's ADB keyboard, two ways (the setting `keyboard`):

- **positions** (the default): key for key, the IIgs's key where the PC's is (Apple's ADB key
  codes).
- **characters**: what the PC's key types is what the IIgs gets, on its US layout — the IIgs's
  Shift pressed for a character that needs it, the PC's own not passed on. A key typing no such
  character, or with Ctrl, Alt or Windows held, goes by position.

Right Alt and Windows are Option, Caps Lock is Caps Lock. The mouse is the IIgs's: its cursor
follows the pointer.

## The controls

The IIgs's own keys and joystick 0 are game controls (docs/Gamepads.md, "Clemens"), each bound to
keys and/or a game controller's controls, in `/sd/config/ClemensIIgs/controls.cfg` over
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

## The app's own keys

| Key | |
|---|---|
| Ctrl+F2 | the Controls dialog |
| Pause | pause |
| Ctrl+F11 / Ctrl+F12 | the picture a whole size smaller / bigger |
