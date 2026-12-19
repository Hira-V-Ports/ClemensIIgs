// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
#pragma once
// clemv_api.h -- the machine (hirav/glue.c, the Clemens core) as the frontend
// (ClemensIIgs/clemens.cpp, freestanding) sees it (Hira-V; not part of Clemens).
// Plain C: the two halves are built against different headers.
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// The machine, an Apple IIgs, from ROM 3 (256 KiB: banks $FC-$FF, in order)
// with `ram_kb` of RAM (a multiple of 64; 1024 the built-in, up to 8192).
// The machine keeps a pointer to the ROM. `log` gets Clemens's messages if
// `verbose`. Nonzero if the ROM or the memory is wrong.
int clemv_init(const uint8_t * rom, unsigned ram_kb, void (*log)(const char *), int verbose);

// One video frame: the machine run to its next vertical blank.
void clemv_frame(void);

// The sound the frames made: `n` samples (mono, 48 kHz; 800 a display
// frame), the surplus dropped a sample at a time, a shortage the last held.
void clemv_sound(int16_t * out, unsigned n);

// A key of the ADB keyboard (CLEM_ADB_KEY_*: Apple's key codes) down or up,
// with Caps Lock's state. The mouse: where it is on the picture (CLEMV_W x
// CLEMV_SHOWN_H) and its button -- the IIgs's own cursor follows it there.
void clemv_key(unsigned adb, int down, int caps);
void clemv_mouse(int x, int y, int button);
// Joystick 0: paddles 0 and 1 at x, y (0-1023), buttons 0 and 1 (bits).
void clemv_paddle(int x, int y, unsigned buttons);

// Text typed at the keyboard from display frame `at_frame` (counted from the
// first clemv_frame): a key every four frames, letters as capitals, | for
// RETURN. For starting a program from a command line, and for tests.
void clemv_type(const char * text, unsigned at_frame);

// A disk into a drive: 0 and 1 the 3.5" drives (800K: .po, .2mg, .woz),
// 2 and 3 the 5.25" (140K: .dsk/.do, .po, .2mg, .woz), `ext` the image's
// extension (no dot). The image is nibblized into the drive's own buffer and
// may go once this returns. Nonzero if the drive is full or the image wrong.
int clemv_insert(int drive, const uint8_t * image, uint32_t size, const char * ext);

// THE PICTURE (hirav/picture.c), on the GPU's surfaces:
//   the canvas, CLEMV_W x CLEMV_H 4-bit palette indices (WM_INDEXED4: each
//   row its 16 colours, CLEMV_ROW_PALETTE bytes, then its pixels, two a byte,
//   the left one low; CLEMV_STRIDE bytes a row at least) -- or, with 640 mode
//   blended (clemv_blend640), 8-bit ones (WM_INDEXED8_ROWS: each row its 256
//   colours, CLEMV_ROW_PALETTE8 bytes, then a byte a pixel; CLEMV_STRIDE8
//   at least; a row that needs only 16 uses the first 16) -- each row shown
//   CLEMV_SHOWN_H / CLEMV_H times (a render size 1 x 2 times the texture): the picture is CLEMV_W x
//   CLEMV_SHOWN_H;
//   text and all: the Apple II modes' 560 x 192 (text too) at (CLEMV_TEXT_X,
//   CLEMV_TEXT_Y) on the picture, in a border.
// clemv_picture_setup once, with the //e's video ROM
// (4 KiB, the character set); clemv_draw after each frame, into the canvas
// buffer `buffer` (0..CLEMV_BUFFERS - 1: what it last showed is remembered, a row redrawn only
// if it changed), the picture `xoff` pixels into each row (a multiple of 4;
// the row's palette is always at its start) -- nonzero if the palettes changed.
#define CLEMV_BUFFERS 4			// the window's: on screen, taken, waiting, one drawn
#define CLEMV_W 640
#define CLEMV_H 200
#define CLEMV_SHOWN_H 400
#define CLEMV_ROW_PALETTE 64
#define CLEMV_STRIDE (CLEMV_ROW_PALETTE + CLEMV_W / 2)
#define CLEMV_ROW_PALETTE8 1024
#define CLEMV_STRIDE8 (CLEMV_ROW_PALETTE8 + CLEMV_W)
#define CLEMV_TEXT_X 40
#define CLEMV_TEXT_Y 8
void clemv_picture_setup(const uint8_t * charrom);
int clemv_draw(uint8_t * canvas, uint32_t stride, unsigned xoff, unsigned buffer);
// 640 mode blended (nonzero) or exact: each pixel through the kernel
// [1/4, 1/2, 1/4] across its neighbours, as the IIgs's monitor softened them,
// or each pixel its own. Blended, the canvas is 8 bits a pixel (above): call
// it before the first clemv_draw, and make the canvas as it answers --
// nonzero if blended (0 too if there was no memory for its tables).
int clemv_blend640(int on);

// For measuring: the CPU steps the last frame took (instructions and the
// like), and the 40-column text page as 24 lines of 40 ASCII characters.
uint32_t clemv_steps(void);
void clemv_text40(char out[24][41]);

// For checking a change to the core is exact (host/gshost.c): a hash of the
// machine as the last frame left it -- the Mega II's banks (the screens), the
// CPU's registers, the clock -- and of the sound it made.
uint32_t clemv_state_hash(void);
// ...and for driving a device directly: a byte written as the CPU would
// (bank, address), between frames.
void clemv_poke(unsigned bank, unsigned addr, unsigned value);
uint32_t clemv_audio_hash(void);

#ifdef __cplusplus
}
#endif
