# Porting Clemens to Hira-V: what we learned

`ClemensIIgs.app` ("Clemens IIgs") is an Apple IIgs (ROM 3), from Samir Sinha's Clemens.
It boots ProDOS and DOS 3.3 from its 5.25" drives and GS/OS 6.0.2 from its
3.5" drives to the Finder. The window is a Super Hi-Res desktop on an indexed
canvas, and the Finder is driven by the IIgs's own mouse.

In the emulator, an idle Finder frame takes **7.4 ms of its 16.7**. As ported
it took 17.4 ms and fell behind. Every change that got it there was held
**exactly** to upstream: every frame's machine state, sound and picture, on
eight runs. The code and its README are in `software/ports/ClemensIIgs/`.

**Status (2026-10-26).** Built for both machines, the Tang (A25, RV32) and the
Blackhole (X280, RV64), and tested working on both (2026-10-26). On the
Blackhole it was first checked by hand on 2026-10-23, booting
`/sd/iigs/system.2mg` (`hw_platform/blackhole/docs/Porting.md`, log). The <!-- sd-compat: history -->
figures here are the Tang's, from the emulator, not measured on the board; open
items in §6.

The sixth emulator port (`software/ports/MIIemu/docs/MIIemu_Porting.md` and the four before it).
Only what was new is told here. The IIgs is a different size of problem from
the 8-bit machines. A 65816 at 2.8 MHz drives eight devices, and Clemens
syncs every one of them after every instruction. Most of this document is
about that.

---

## 1. Bringing the core over

Clemens's core is C11, written for 64-bit hosts. Its host (`host/`) is C++,
ImGui and sokol, with a backend thread, and none of that is taken. The glue
(`hirav/glue.c`) does what the host did:

- calloc the machine and its banks;
- `clemens_init` and `clem_mmio_init`;
- a mix buffer;
- the reset (`resbIn = false`, `resb_counter = 3`).

It also runs `clemens_emulate_cpu` and `clemens_emulate_mmio` in turn until
the VGC's `vbl_started` falls. That is one IIgs frame per display frame.

What it took, in the order it showed up:

- **`uint32_t` is two types.** newlib's riscv32 `uint32_t` is `unsigned long`.
  Clemens's prototypes, definitions and function-pointer types assume
  `unsigned int`, and GCC 14 makes the mismatches errors (incompatible
  pointer types). The fix is one flag pair for the core's units:
  `-U__UINT32_TYPE__ '-D__UINT32_TYPE__=unsigned int'` (and `int32_t`'s). It
  is the same 32 bits either way. `compat.c` is built without it, because it
  is newlib's own.
- **`external/cross_endian.h`** errors on unknown platforms. Under HIRAV it
  uses the compiler's byte swaps, little-endian.
- **The image was 6.9 MB.** A dynamic program's `.bss` is in its image (the
  TI99sim lesson), and `clem_debug.c` keeps a 6.5 MiB debug log buffer. It
  is now 4 KiB, and the 64 KiB "empty RAM" bank is moved to the heap. The
  image is now 240 KB.
- **The C library** (`nm -u`) needed the usual list, plus:
  - `fflush`;
  - `sinf`, for the test tone (a Taylor series);
  - the 64-bit divides, which the shared `libdiv64.a` now provides
    (built from `software/lib/libu/div64.cpp`; 49df97a).

  Before that, `__udivdi3` took **31% of all time**. Clemens divides
  `clocks_spent` (a `uint64_t`) at every instruction and every slow cycle,
  and libgcc's 64-bit divide was a 64-step loop here. Section 5 removes
  those divides from the hot paths altogether.
- **The ROM.** Clemens wants ROM 3 as one 256 KiB file, banks $FC-$FF in
  order. The user's collection has it as two 128K chip dumps, and the
  "(new)" ones are already FE-then-FF. `cat` the FC-FD chip, then the FE-FF
  chip. The reset vector at the end ($FA62) is the check.
- **The disk images** were Clemens's host's C++ (`clem_disk_asset.cpp`,
  `clem_storage_unit.cpp`), redone in C in `clemv_insert`:
  1. assign the drive's nibble buffer;
  2. `clemens_insert_disk`;
  3. then, by type, `clem_woz_unserialize`, or `clem_2img_parse_header` /
     `clem_2img_generate_header` and `clem_2img_nibblize_data`.

  The image can go once it is nibblized.
- **Disks for testing.** The user had no IIgs disks. GS/OS 6.0.2's eight
  800K `.2mg` disks are a community release, freely offered at callapple.org
  (Apple's own 6.0.1 link is long dead). Like the ROMs, they are never
  committed.

## 2. The picture on Model C2's surfaces

Clemens's host draws with shaders. Here the picture is a **640 x 200
WM_INDEXED4 canvas** with four buffers (`CLEMV_BUFFERS`; three until 2026-10-27), shown **magnified 1 x 2** (the
window manager sends each row twice: a 640 x 400 picture), plus a **1-bit
text layer**. The details are in `hirav/picture.c`.

- **Each canvas row has its own 16 colours**: its first 64 bytes are its
  palette, then its pixels, 4 bits each. The palettes are in the canvas, so
  each buffer shows exactly the palettes its picture was drawn with.
- **Super Hi-Res** is 200 lines, one a row. A line's palette is the one its
  SCB names. 320 mode's nibbles are each written twice. 640 mode's 2-bit
  pixels each become the palette entry their column takes (+8, +12, +0, +4),
  so the Finder's dithered thin lines are exactly the IIgs's. Each source
  byte is one table look-up and one 16-bit store, fill mode handled. A
  palette RAM change rewrites the rows' palettes, not their pixels;
  "3200 colour" pictures show the palettes as the frame ends.
- **Blended 640 mode** (`--blend-640`, setting `blend640 = yes`; off by
  default): each pixel is drawn through the kernel [1/4, 1/2, 1/4] across
  its neighbours, as an IIgs monitor softened them. Every pixel keeps its
  place, and the Finder's blue-and-white stripes are its periwinkle desktop
  whichever column they start in (the kernel cancels a 2-pixel pattern
  exactly).
  - A pixel's colour is fixed by its column in the group of 4 and the three
    2-bit pixels: 8 bits, which is its index. So blended, the canvas is
    `WM_INDEXED8_ROWS` (256 colours a row) and a 640 line's palette is the
    256 colours its SCB palette makes: no line ever runs out of colours.
  - A byte and its two neighbouring pixels give its four indices from one
    4096-entry table; the palettes are made again, as used, when the palette
    RAM changes. The row wraps round (pixel -1 is pixel 639), so a dithered
    pattern goes on unbroken to the edges.
  - Every other row (320 mode, text, the Apple II modes) uses its 16 colours,
    the palette's first 64 bytes, a byte a pixel. Exact drawing stays
    `WM_INDEXED4`: the 8-bit rows cost the GPU a 1 KiB palette fetch a row.
  - Checked on the host (`GSHOST_BLEND`): the Finder screen equals the kernel
    applied to the exact picture, pixel for pixel.
- **The Apple II modes** draw at 560 x 192 inside a 40 x 4 border:
  - lo-res and double lo-res in `picture.c`;
  - hi-res and double hi-res through Clemens's own `render.c`, which already
    produces indices.

  They draw a byte a pixel into one line, which is packed into the row.
  Every row has the mode's colours: lo-res's 16 and double hi-res's 16 (the
  border colour is one of them), or hi-res's 8 with the border as the ninth.
- **Text** goes on the window's text layer (`wm_text`): 24 lines of 560 x
  16, one bit a pixel, with the //e video ROM's glyphs. Each line has its own
  two-entry palette (the IIgs's text colours, or transparent where a mixed
  mode's graphics show). A line is redrawn only when its characters, column
  mode or the flash changed. Standing text costs nothing.
- **Change tracking.** Each buffer redraws only the rows that changed since
  that buffer last drew them. Super Hi-Res rows are compared word by word
  against a copy of the screen (section 5.6).

## 3. Sound, keys, mouse, typing

- **Sound.** The mix buffer is stereo float at 48 kHz: 801.07 samples per
  IIgs frame. It goes out as mono `int16`, 800 per display frame, through a
  FIFO. The surplus is dropped a sample at a time and a shortage holds the
  last sample. The IIgs runs at 60.000 frames a second instead of 59.92.
- **Keys.** The keyboard is the IIgs's ADB keyboard, key for key: the
  key's position maps to Clemens's ADB codes (`CLEM_ADB_KEY_*`). That was
  Set-2 codes when this was written; since 2026-10-23 (`6fa60e6`) it is USB
  usages (`usys::HID_KEY_*`, `clemens.cpp`). Caps Lock comes from
  the key event's modifier state. F12 is RESET, so Ctrl-F12 is Control-Reset.
  Note that Clemens's **T and Y codes are swapped** against Apple's (T $10,
  Y $11). Clemens's ASCII tables agree with its own defines, so use the
  defines, never Apple's table.
- **Mouse.** The mouse is **absolute**: `kClemensInputType_MouseMoveAbsolute`
  with the pointer in Super Hi-Res coordinates, so the IIgs's own cursor
  follows the host's (both show for now).
- **Typing.** `clemv_type` types from a frame number: one key every four
  frames, Shift where needed, letters with Caps Lock, and `|` for RETURN.
  - On the command line, `ClemensIIgs dos33 +10 PRINT 42|RUN|` types after 25 s.
  - At frame 600 DOS 3.3 is still booting, and the keys are lost.
  - Typing is also what drives the compute benchmark (section 5).

## 4. Holding every change to upstream

Each optimization was checked the way MIIemu's were, with more runs and
interrupts that are actually serviced.

**`host/gshost.c`** builds the same core for the host: with `-DHIRAV` it is
this port's, without it upstream's. Each frame it records a hash of the
Mega II banks, the CPU registers and the clock, plus a hash of the frame's
sound. A change must match upstream on every frame of every run, along with
the final picture. `GSHOST_PICHASH` hashes each frame's composed picture too,
for changes to `picture.c` (which both builds share).

**The eight runs:**

| run | what it exercises |
|---|---|
| boot | ROM 3, no disk, 1200 frames |
| p525 | ProDOS 2.4.3 from the 5.25" drive |
| gsos | GS/OS 6.0.2 from the 3.5" drive to the Finder, 14400 frames |
| finder | the same, then the mouse opens the File menu and keys are pressed |
| doc | an Ensoniq oscillator interrupting, serviced, and a paddle timed (no disk) |
| docp | the same under ProDOS |
| qsec | the quarter-second interrupt, serviced, under ProDOS |
| beep | DOS 3.3, a typed program ringing the Apple II speaker |

**Prove each test can fail.** Every optimization got a mutant: a deliberately
wrong version, which must differ on some run. Two lessons came out of it:

- **An interrupt nobody services tests nothing.** The first DOC and
  quarter-second runs passed every mutant. The interrupt line rose once and
  stayed high, with the CPU masked (14 million steps asserted, all of them
  masked), so the timing of later interrupts could not show. The runs now
  install handlers that clear their source:
  - a native handler behind IRQ.SOUND (`$E1/002C`) that reads the DOC's
    OIR register;
  - a handler behind every bank-E1 interrupt vector that writes C047.

  Interrupts are now taken and serviced (15,461 DOC, 58 quarter-second),
  and the mutants differ.
- **Some mutants are equivalent, and that has to be argued.** Each one below
  changes nothing, for a reason that holds in general, not just in these
  runs:
  - the ADB's pending-IRQ check (only the ADB's own sync sets it, and that
    sync clears it);
  - the paddle timers never due (every clock step is a multiple of 200, so
    the timer's `70 * dt / 200` never truncates);
  - the 60 Hz tick (it is phase-locked to the ADB's poll: both count the
    same Mega II cycles from the same reset);
  - the catch-up's Mega II update (the ADB's sums split differently, and
    its poll never falls inside a catch-up span).

  Each is recorded in the commit messages.
- **The host reference must be the app.** `gshost` first drew into one
  canvas while telling `picture.c` it had three, so the buffers' "what I last
  drew" was a lie. It now has three canvases, as the app does.

**The emulator's frame times are deterministic**, so in this port they are a
measurement. The same build gave the same microseconds to the digit across
runs. The emulator still has no caches, and counts a divide as one
instruction, so the board will differ.

## 5. Optimizations

Clemens runs `clemens_emulate_mmio` after every 65816 instruction, and that
syncs **every device** each time:
- VGC, IWM and its drives, SCC, sound GLU and DOC, game port, ADB;
- the 60 Hz timer;
- the card slots (seven empty pointers walked).

At about 10,400 instructions a frame, that was **55% of the time**. The 65816
and its memory accesses were most of the rest.

**Where it went** (emulator, ms of emulation per display frame):

| | no-disk boot | GS/OS loading | idle Finder | Applesoft loop |
|---|---|---|---|---|
| first probe | 27.5 | | | |
| as ported (1bb0aa7, 9f250a8) | 13.6 | 16.2-17.6 | **17.4** | |
| lazy syncs (dbebb52) | | 13.1-14.0 | 11.2 | 11.10 |
| now (8a5478d) | 10.1 | 9.8-10.6 | **7.4** | **8.81** |

The first probe (27.5 ms) was before the 64-bit divides were dealt with. The
Applesoft loop is the compute benchmark: `ClemensIIgs dos33 +10 FOR I = 1 TO
30000: X = X + I * 2: NEXT|RUN|`, measured over frames 1800-2400 (pure
interpreter work).

### 5.1 The 64-bit divides

Clemens's clock is a `uint64_t` in 1/28.6 MHz units: 200 per 14 MHz cycle,
2800 per Mega II cycle.

- **Mega II cycles.** Clemens counts them as `clocks_spent / 2800`, at every
  instruction. Now the count is carried along from the last one: the clocks
  since, plus the remainder, divided in 32 bits (by a constant: a multiply).
  It is recomputed whole only if the clock goes back (a reset) or jumps 2^31.
- **The PHI0 sync.** Every slow (1 MHz) cycle and every Mega II access syncs
  to the next PHI0 edge with `(next_phi0 - spent) % step`.
  - First the remainder became 32-bit, which removed the 31% `__udivdi3`.
  - Then the divide went entirely: the edge is never more than a step ahead,
    so the remainder is the distance itself, or 0 at exactly a step.
  - This matters on the board, where a divide takes tens of cycles; the
    emulator counts it as one instruction.
- **The scanline counter** (`% 65` each Mega II cycle) is now a compare.
- **The rest:**
  - the DOC's slot (`cycle % (osc + 2)` every DOC cycle) is counted along;
  - the sound GLU's samples-due divide is skipped below one sample;
  - the drive-hold timer's nanoseconds are computed only while it runs.

### 5.2 Lazy device syncs: each device when it is due

**The idea.** A device's sync changes nothing anyone sees until a point that
can be known in advance. So each device is synced only when it is **due**:
at the first instruction end at or past that point. The skipped calls are
made up in one call over their span when something looks. That is exact
when two things hold:

- **The span is chunk-invariant.** One call over it leaves the device as the
  calls over its pieces would: the clocks are sums, and the loops step in
  fixed amounts regardless of where a call ends.
- **Nothing the CPU sees changes inside the span**, no IRQ especially.

**Per device:**

| device | due |
|---|---|
| VGC | the next scanline: its counters, VBL and scanline IRQs, the SCB and palette reads |
| sound GLU + DOC | the next output sample; every step while an oscillator can interrupt; never while every oscillator is halted and the speaker idle (5.4) |
| ADB | the next 60 Hz poll (it counts Mega II cycles); every step during a command (its data moves a byte per call) |
| IWM | never, except when the drive-hold timer runs out (that turns the drive off and the CPU back to fast); every step with a SmartPort device |
| SCC | never while both channels are off (a call just sets its edges from the clock); every step otherwise |
| game port | never, except every step while a paddle timer runs (`70U * dt` overflows past 21 ms) |

**What makes it exact:**

- **Before any I/O access**, `clem_mmio_read`/`write` bring the devices that
  access can reach up to the clock of the **last** step. That is where
  upstream's devices are while an instruction runs. They then sync at the
  instruction's end, as upstream's do.
- **Which devices an access reaches** is mapped from the handlers each
  register calls (`hirav_mmio_io_mask`), with all devices for anything less
  plain:
  - C0E0-EF and C031: the IWM;
  - the keyboard and the ADB GLU: the ADB;
  - C03C-3F: the sound;
  - the counters, mode switches and the floating bus: the VGC;
  - buttons and paddles: the ADB and game port.

  Mapping helped a lot. With every device caught up on every access, a
  disk-reading loop synced all six twice per access, and the boot got
  **slower** than upstream (17.2 vs 16.3 ms). The data were right, the
  policy was wrong.
- **The host catches up too** before it touches a device: keys, mouse,
  paddles, a disk, and the frame's sound before reading it.

**The IWM, drive on.** A mutant routed the IWM's switches to the wrong device
and passed. Its switches step the IWM to the moment of the access
themselves, and its bit-cell loop only acts at whole cells. So the IWM is
lazy with the drive on too, provided it is due when the hold timer would
turn the drive off.

**Two traps.**

- **`clem_util_timer_decrement(x, 0)` returns 0.** An IWM step with no time
  in it, while the hold timer runs, turns the drive off. So a catch-up
  skips a device already synced at that clock, and never adds a step
  upstream did not have.
- **32-bit arithmetic over a long span.** Some syncs do 32-bit arithmetic
  on the time they cover. Each lazy span is either short (a sample, a
  scanline, a 60th of a second) or one whose sync never uses that time.

**The result:** at the idle Finder, per frame, the VGC syncs about 320 times
(262 scanlines plus I/O), the sound about 850, and the rest about 35 each.
Each used to sync 10,400 times.

### 5.3 The common step: one compare

After most instructions there was no I/O, no card, and nothing is due.

- **First:** that step skips the device loop, the gate and the IRQ-line
  recompute, because the lines are made of fields that only a sync, a tick
  or I/O changes.
- **Then:** the Mega II count and the 60 Hz timer are sums, so they too are
  brought up to date only when something looks: a slow step, or a catch-up,
  for the ADB.
  - The ADB's poll and the 60 Hz tick are converted to clocks (Mega II count
    Q is reached at clock Q x 2800).
  - The common step is now **one compare** of the clock against the next
    event, then the CPU's own IRQ/NMI entry check.
- **The speed gate** (`clem_iwm_speed_disk_gate`, twice per instruction) is a
  function of the speed register, the IWM's drive flags and the steps. Only
  I/O or the IWM's own sync changes those, so it runs only then.

This was the largest single gain of the CPU-side round: the benchmark went
from 9.90 to 8.81 ms.

### 5.4 Work that changes nothing, counted off

- **The DOC.** With every enabled oscillator halted (GS/OS leaves all 32 so),
  a DOC cycle only resets the M0 ones. Once they are reset, a cycle changes
  nothing. Those cycles are now counted off at once: `cycle += n` and the
  budget reduced by n cycles.
  - The first version required a whole round of cycles first. A sound sync
    covers about 19 DOC cycles, fewer than the 34 in a round, so it never
    triggered.
  - It now checks whether any M0 reset would change anything.
- **Silent sound.** With every oscillator halted (they mix nothing, so the
  output is 0) and the Apple II speaker idle (no click pending, its count
  stopped, no test tone), every sample is the same and changes no state. The
  sound is then never due. Its samples are made in one go when they are
  looked at: on I/O, or at the frame's end before the host reads them.
  Upstream's speaker count adds `delta_frames` once per sample (k^2 for a
  batch of k), so batching is exact **only** while that count is stopped.
- **The IWM, drive off.** The IWM's bit-cell loop still ran every 4 µs of
  emulated time, to keep its scanline-stretch bookkeeping. Whole cells that
  end before the next scanline edge only move the clock, so they are now
  taken at once.
- **The SmartPort call** with no bus time is a function of the phases and the
  drive flags, and it gives the same result again when called with what it
  last returned. With the drive off it is cached.

### 5.5 Memory accesses

**What got faster.** `clem_read` and `clem_write` lived in another unit from
the interpreter, and their rare I/O path made calls, so every access built a
stack frame for six saved registers.

- Plain memory is now handled in a leaf function: about 20 instructions to
  the data, then the clock step.
- I/O pages go to upstream's functions, renamed.
- The clock step (`_clem_mem_cycle` and below) is forced inline **into
  `clem_mem.c` only** (`HIRAV_CYCLE_INLINE`), because GCC had moved it out of
  line.

**What was rejected:** a unity build of the hot units (interpreter, memory
and I/O in one translation unit), so GCC could inline `clem_read` into the
instructions.

- On the host it gained nothing.
- On RV32, GCC still called `clem_read` from 147 sites.
- Forcing it inline would add about 24 KB to `cpu_execute`, which is already
  **38 KB**, more than the A25's instruction cache.
- The emulator, having no caches, would have shown that as a gain, so it was
  left out.

### 5.6 The picture

Super Hi-Res rows (160 bytes) and the 512-byte palette were FNV-hashed every
frame: about 800 instructions a row, even while the screen stood still.

- Now one copy of the screen, the SCBs and the palette RAM is compared a word
  at a time, about 120 instructions a row.
- Each row keeps the frame it last changed, and each buffer the frame it
  last drew that row.
- It is exact where a hash could collide.

Held frame for frame to the old `picture.c` with `GSHOST_PICHASH`. A mutant
that shared the drawn stamps between the three buffers failed.

### 5.7 What is left

At the idle Finder, about 45% of all instructions are the app's. Of those:

- `clem_read` is the largest: the page lookup, the pin updates and the 64-bit
  clock step. That is real work per access.
- The 65816 interpreter's own overhead is spread thin.

Further gains would mean changing Clemens's clock (a `uint64_t` compared at
every cycle) or its pin model (seven stores per access), for smaller returns
and more risk to exactness.

**No Andes DSP or SIMD instructions are used.** Nothing hot is SIMD-shaped.
The Ensoniq mix runs once per output sample, about 1% of the time, and with
the oscillators halted it doesn't run at all. The Andes-specific gains that
remain are the toolchain's own:
- `-mcpu=a25` code (`zext.b`, `nds.bfoz`, compressed instructions);
- the shared `libdiv64`.

## 6. Open items

- **Writing disks back.** The nibble buffers hold the changes; Clemens's
  `clem_2img_decode_nibblized_disk` and `clem_woz_serialize` would write
  them. Also SmartPort hard disks (Clemens's `clem_prodos_disk.cpp`, C++).
- **A small window** for the 480 x 272 LCD. The 640 x 400 picture is cropped
  there, and a text layer cannot be scaled, so small text would be drawn into
  the canvas.
- **The keypad as joystick 0** (`clemv_paddle` is there). Hiding the host's
  arrow over the picture.
- **An `emu/tests/clemens.sh`.** Not written: the equivalence runs and the
  benchmark are scripts outside the repo so far. The app is tested working on
  both machines (2026-10-26); the automated checks are the emulator's (ProDOS's
  menu, the Finder, the Applesoft loop).
- **The Tang board's numbers.** It works there, but every number here is the
  emulator's.
