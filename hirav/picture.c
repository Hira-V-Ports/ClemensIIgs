// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// The IIgs colour table is Clemens's (clem_display.cpp, MIT; see LICENSE.txt).
//
// picture.c -- the IIgs's screen on Hira-V's GPU (Model C2): the pictures,
// as 4-bit palette indices on an INDEXED4 canvas, text and all
// (Hira-V; not part of Clemens). Clemens's own host draws with shaders; its
// render.c does hi-res and double hi-res (into indices, as here).
//
// THE CANVAS is 640 x 200, each row shown twice (the window is magnified 1 x
// 2: the window manager sends each row twice, the CPU never copies it): Super
// Hi-Res's 200 lines (320 mode two pixels a dot), or the Apple II modes' 560 x
// 192 in a 40 x 4 border of the border colour -- the picture 640 x 400, as a
// monitor shows it. Each canvas ROW has its own 16 colours (WM_INDEXED4: the
// row's palette, then its pixels, two a byte, the left one low):
//
//   - Super Hi-Res: a line's palette is the one its SCB names, from the palette
//     RAM ($E1:9E00), its pixels that palette's colour numbers: 320 mode's
//     nibbles each twice, 640 mode's 2-bit pixels each the entry its column
//     takes (+8, +12, +0, +4 -- so the thin lines of the Finder's dithering are
//     exactly the IIgs's). One table look-up and one 16-bit store a byte.
//     (A picture that changes palettes during the frame -- "3200 colours" --
//     shows the palettes as the frame ends.)
//   - BLENDED (clemv_blend640), the canvas is 8 bits a pixel (WM_INDEXED8_ROWS:
//     256 colours a row, below) and a 640 mode line is drawn through the
//     kernel [1/4, 1/2, 1/4], as a monitor softened it: every pixel keeps its
//     place, its neighbours a quarter each, and the Finder's dithered thin
//     lines are solid colours whichever column they start in. A pixel's colour
//     is fixed by its column in the group of 4 and the three 2-bit pixels, 8
//     bits: that is its index, and the row's palette the 256 colours the
//     line's SCB palette makes (s_kern_pal, made again when the palette RAM
//     changes). The row wraps round at its ends (pixel -1 is pixel 639, both
//     column +4): a dithered pattern goes on unbroken.
//   - the Apple II modes: every row the mode's colours -- lo-res's 16 (the
//     border one of them), double hi-res's 16 in its order (likewise), hi-res's
//     8 and the border as 8. They are drawn as before, a byte a pixel (lo-res
//     and double hi-res colour c as c << 4, hi-res colour h as (h << 5) + 16,
//     render.c's; the border 1), into a line apart, and packed into the row.
//
// A canvas row is drawn only if what it shows changed since that BUFFER last
// drew it (the frontend's three, each a frame or two behind): a static screen
// costs a signature a row.
//
// TEXT is drawn into the canvas like the rest, so it scales with the picture
// (the window manager draws the canvas at any size): a text line is 8 canvas
// rows, each with the IIgs's 16 colours for its palette -- the text colours
// and the border are then simply theirs -- and its own border band. A line is
// drawn again in a buffer only when its characters, its column mode, the
// flashing or the colours changed since that buffer last had it: text costs
// nothing while it stands. The glyphs are the //e's video ROM (the IIgs's
// character set), 7 x 8, 40 columns each dot twice.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "emulator.h"
#include "emulator_mmio.h"
#include "render.h"
#include "clemv_api.h"

#define CANVAS_W	640
#define CANVAS_H	200
#define PAL4_BYTES	64		// a row's palette, its first bytes: WM_INDEXED4's 16 colours
#define PAL8_BYTES	1024	// WM_INDEXED8_ROWS's 256 (blended)
#define A2_X		40		// the Apple II modes' picture in the canvas
#define A2_Y		4
#define BUFFERS		CLEMV_BUFFERS
#define BORDER_IX	1

// The IIgs's 16 colours (Clemens's host, clem_display.cpp kGr16Colors), and
// its double hi-res and hi-res orders (kDblHiresColors, kHiresColors)
#define RGBA(r, g, b)	(0xff000000u | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (r))
static const uint32_t kGr16[16] = {
	RGBA(0, 0, 0), RGBA(221, 0, 51), RGBA(0, 0, 153), RGBA(221, 34, 221),
	RGBA(0, 119, 34), RGBA(85, 85, 85), RGBA(34, 34, 255), RGBA(102, 170, 255),
	RGBA(136, 85, 0), RGBA(255, 102, 0), RGBA(170, 170, 170), RGBA(255, 153, 136),
	RGBA(17, 221, 0), RGBA(255, 255, 0), RGBA(68, 255, 153), RGBA(255, 255, 255),
};
static const uint32_t kDblHires[16] = {
	RGBA(0, 0, 0), RGBA(221, 0, 51), RGBA(136, 85, 0), RGBA(255, 102, 0),
	RGBA(0, 119, 34), RGBA(85, 85, 85), RGBA(17, 221, 0), RGBA(255, 255, 0),
	RGBA(0, 0, 153), RGBA(221, 34, 221), RGBA(170, 170, 170), RGBA(255, 153, 136),
	RGBA(34, 34, 255), RGBA(102, 170, 255), RGBA(68, 255, 153), RGBA(255, 255, 255),
};
static const uint32_t kHires[8] = {
	RGBA(0x00, 0x00, 0x00), RGBA(0x11, 0xdd, 0x00), RGBA(0xdd, 0x22, 0xdd), RGBA(0xff, 0xff, 0xff),
	RGBA(0x00, 0x00, 0x00), RGBA(0xff, 0x66, 0x00), RGBA(0x22, 0x22, 0xff), RGBA(0xff, 0xff, 0xff),
};
#undef RGBA

enum { MODE_NONE, MODE_SHR, MODE_TEXT, MODE_LORES, MODE_DLORES, MODE_HIRES, MODE_DHIRES };

// The character ROM.
static const uint8_t *s_charrom;

// What each buffer's rows show, and what each text line shows.
static uint32_t		s_row_sig[BUFFERS][200];
static uint32_t		s_frame_sig[BUFFERS];		// the mode, page and border it was drawn with
static uint32_t		s_text_sig[BUFFERS][24];		// what each buffer's text lines show (0: not text)

// Super Hi-Res, exactly: a copy of what the screen (and the SCBs, and the
// palette RAM) held when last looked at, the frame each row last changed, and
// the frame each buffer last drew it -- a row compared a word at a time
// (heap: a dynamic program's .bss is in its image)
static uint8_t *	s_shr_last;					// 200 x 160
static uint8_t		s_scb_last[200];
static uint32_t		s_shr_changed[200];
static uint32_t		s_shr_drawn[BUFFERS][200];
static uint32_t		s_pic_frame = 1;
static uint8_t		s_pal_last[512];
static int			s_pal_mode = -1;			// what s_pal_last was taken in
static uint32_t		s_pal_frame = 1;			// the frame s_shr_pal last changed
static uint32_t		s_pal_drawn[BUFFERS];		// the frame each buffer's row palettes were last written

// The palettes: Super Hi-Res's 16 (the palette RAM's), or the Apple II mode's,
// and the Apple II modes' byte-a-pixel colours to theirs (s_to4)
static uint32_t		s_shr_pal[16][16];
static uint32_t		s_a2_pal[16];
static uint8_t		s_to4[256];
static uint8_t		s_line[CANVAS_W];			// an Apple II mode's line, a byte a pixel
static int			s_blend;					// 640 mode blended, the canvas 8 bits a pixel (clemv_blend640; kept across a setup)

// Blended: a 640 mode byte, with the pixel to its left and the one to its
// right, to its 4 pixels' indices (the leftmost the lowest byte), and each
// SCB palette's 256 kernel colours (made when first used after a change)
// -- heap, 16 KiB each, only when blended
static uint32_t *	s_kern;						// [(left << 10) | (byte << 2) | right]
static uint32_t	(*s_kern_pal)[256];				// [16][256]
static uint32_t		s_kern_stale;				// palettes to make again, a bit each

// The canvas's format: where pixel x of a row is, and runs of pixels -- 4
// bits a pixel (two a byte, the left one low) or, blended, 8. Every row but a
// blended 640 one uses 16 colours, its palette's first 64 bytes, either way.
static uint8_t *
px_at(uint8_t *row, unsigned x)
{
	return s_blend ? row + PAL8_BYTES + x : row + PAL4_BYTES + x / 2;
}

static unsigned
px_bytes(unsigned n)
{
	return s_blend ? n : n / 2;
}

// n pixels of colour c from x (both even)
static void
fill_px(uint8_t *row, unsigned x, unsigned n, unsigned c)
{
	memset(px_at(row, x), s_blend ? (int)c : (int)(c * 0x11), px_bytes(n));
}

// n pixels from x (both even), from bytes a pixel through map (NULL: the
// bytes are the colours)
static void
put_px(uint8_t *row, unsigned x, const uint8_t *v, unsigned n, const uint8_t *map)
{
	uint8_t *o = px_at(row, x);
	if (s_blend) {
		for (unsigned i = 0; i < n; i++)
			o[i] = map ? map[v[i]] : v[i];
	} else {
		for (unsigned i = 0; i < n; i += 2)
			*o++ = map ? (uint8_t)(map[v[i]] | (map[v[i + 1]] << 4)) : (uint8_t)(v[i] | (v[i + 1] << 4));
	}
}

static int
differs(const uint8_t *a, const uint8_t *b, unsigned words)
{
	const uint32_t *x = (const uint32_t *)a, *y = (const uint32_t *)b;
	for (unsigned i = 0; i < words; i++)
		if (x[i] != y[i])
			return 1;
	return 0;
}

// Super Hi-Res: a byte to its 4 canvas pixels (two bytes of nibbles)
static uint16_t		s_shr320[256], s_shr640[256];
static uint32_t		s_shr320_8[256];			// blended: 320 mode's, a byte a pixel

static uint32_t
sig_of(const uint8_t *p, unsigned n, uint32_t h)
{
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

void
clemv_picture_setup(const uint8_t *charrom)
{
	s_charrom = charrom;
	for (unsigned b = 0; b < 256; b++) {
		const unsigned hi = b >> 4, lo = b & 15;
		s_shr320[b] = (uint16_t)(hi | (hi << 4) | (lo << 8) | (lo << 12));
		s_shr320_8[b] = hi | (hi << 8) | (lo << 16) | (lo << 24);
		// 640 mode: four 2-bit pixels, from palette columns +8, +12, +0, +4
		s_shr640[b] = (uint16_t)((8 + (b >> 6)) | ((12 + ((b >> 4) & 3)) << 4) |
				((0 + ((b >> 2) & 3)) << 8) | ((4u + (b & 3)) << 12));
	}
	memset(s_row_sig, 0xff, sizeof(s_row_sig));
	memset(s_frame_sig, 0xff, sizeof(s_frame_sig));
	if (!s_shr_last)
		s_shr_last = calloc(200, 160);
	memset(s_scb_last, 0, sizeof(s_scb_last));
	if (s_shr_last)
		memset(s_shr_last, 0, 200 * 160);
	s_pic_frame = 1;
	for (unsigned y = 0; y < 200; y++)
		s_shr_changed[y] = 1;
	memset(s_shr_drawn, 0, sizeof(s_shr_drawn));
	s_pal_mode = -1;
	s_pal_frame = 1;
	memset(s_pal_drawn, 0, sizeof(s_pal_drawn));
	memset(s_text_sig, 0xff, sizeof(s_text_sig));
}

// The kernel's tables (clemv_blend640): each 640 mode byte with its
// neighbours to its pixels' indices -- pixel k (0-3, the byte's bits 7-6 to
// 1-0) is (k << 6) | (left << 4) | (itself << 2) | right
static int
kern_setup(void)
{
	if (!s_kern)
		s_kern = malloc(4096 * sizeof(uint32_t));
	if (!s_kern_pal)
		s_kern_pal = malloc(16 * sizeof(*s_kern_pal));
	if (!s_kern || !s_kern_pal)
		return 0;
	for (unsigned key = 0; key < 4096; key++) {
		const unsigned l = key >> 10, b = (key >> 2) & 0xff, r = key & 3;
		const unsigned p0 = b >> 6, p1 = (b >> 4) & 3, p2 = (b >> 2) & 3, p3 = b & 3;
		s_kern[key] = ((0u << 6) | (l << 4) | (p0 << 2) | p1) |
				(((1u << 6) | (p0 << 4) | (p1 << 2) | p2) << 8) |
				(((2u << 6) | (p1 << 4) | (p2 << 2) | p3) << 16) |
				(((3u << 6) | (p2 << 4) | (p3 << 2) | r) << 24);
	}
	s_kern_stale = 0xffff;
	return 1;
}

// SCB palette n's 256 kernel colours: a quarter of the left pixel's, a half
// of its own, a quarter of the right one's, each channel rounded
static const uint32_t *
kern_pal(unsigned n)
{
	uint32_t *out = s_kern_pal[n];
	if (s_kern_stale >> n & 1) {
		s_kern_stale &= ~(1u << n);
		static const uint8_t column[4] = { 8, 12, 0, 4 };	// a pixel's group by its place in the byte
		const uint32_t *pal = s_shr_pal[n];
		for (unsigned i = 0; i < 256; i++) {
			const unsigned k = i >> 6;
			const uint32_t a = pal[column[(k + 3) & 3] + ((i >> 4) & 3)];
			const uint32_t b = pal[column[k] + ((i >> 2) & 3)];
			const uint32_t c = pal[column[(k + 1) & 3] + (i & 3)];
			uint32_t v = 0xff000000u;
			for (unsigned sh = 0; sh < 24; sh += 8)
				v |= ((((a >> sh) & 0xff) + 2 * ((b >> sh) & 0xff) + ((c >> sh) & 0xff) + 2) >> 2) << sh;
			out[i] = v;
		}
	}
	return out;
}

// A 640 mode line, blended, into canvas row y: its 256 kernel colours, then
// each pixel's index (the row wraps round: pixel -1 is pixel 639)
static void
shr_row_blended(uint8_t *row, unsigned xoff, const uint8_t *src, unsigned palette)
{
	memcpy(row, kern_pal(palette), PAL8_BYTES);
	uint32_t *out = (uint32_t *)(row + PAL8_BYTES + xoff);
	unsigned l = src[159] & 3;
	for (unsigned x = 0; x < 160; x++) {
		const unsigned b = src[x];
		out[x] = s_kern[(l << 10) | (b << 2) | (src[x < 159 ? x + 1 : 0] >> 6)];
		l = b & 3;
	}
}

// Super Hi-Res line y (0-199) into canvas row y: its palette, its pixels (the
// picture `xoff` pixels into the row, a multiple of 4).
static void
shr_row(uint8_t *canvas, uint32_t stride, unsigned xoff, const uint8_t *e1, unsigned y)
{
	const uint8_t scb = e1[0x9d00 + y];
	const uint8_t *src = e1 + 0x2000 + y * 160;
	uint8_t *row = canvas + y * stride;
	if (s_blend && (scb & 0x80)) {
		shr_row_blended(row, xoff, src, scb & 0x0f);
		return;
	}
	memcpy(row, s_shr_pal[scb & 0x0f], PAL4_BYTES);
	if (scb & 0x80) {
		uint16_t *out = (uint16_t *)px_at(row, xoff);
		for (unsigned x = 0; x < 160; x++)
			out[x] = s_shr640[src[x]];
	} else if (scb & 0x20) {
		// fill mode: a 0 dot takes the colour to its left
		uint8_t last = 0, dots[640];
		for (unsigned x = 0; x < 160; x++) {
			uint8_t hi = src[x] >> 4, lo = src[x] & 15;
			if (hi) last = hi; else hi = last;
			if (lo) last = lo; else lo = last;
			dots[4 * x] = dots[4 * x + 1] = hi;
			dots[4 * x + 2] = dots[4 * x + 3] = lo;
		}
		put_px(row, xoff, dots, 640, NULL);
	} else if (s_blend) {
		uint32_t *out = (uint32_t *)px_at(row, xoff);
		for (unsigned x = 0; x < 160; x++)
			out[x] = s_shr320_8[src[x]];
	} else {
		uint16_t *out = (uint16_t *)px_at(row, xoff);
		for (unsigned x = 0; x < 160; x++)
			out[x] = s_shr320[src[x]];
	}
}

// An Apple II mode's line (s_line, a byte a pixel, 560 of them) packed into
// canvas row y at the picture's place.
static void
pack_line(uint8_t *canvas, uint32_t stride, unsigned xoff, unsigned y)
{
	put_px(canvas + y * stride, xoff + A2_X, s_line, 560, s_to4);
}

// Every row's palette (the Apple II mode's), and the border band around the
// picture.
static void
border(uint8_t *canvas, uint32_t stride, unsigned xoff)
{
	const unsigned b = s_to4[BORDER_IX];
	for (unsigned y = 0; y < CANVAS_H; y++) {
		uint8_t *row = canvas + y * stride;
		memcpy(row, s_a2_pal, PAL4_BYTES);
		if (y < A2_Y || y >= A2_Y + 192) {
			fill_px(row, xoff, CANVAS_W, b);
		} else {
			fill_px(row, xoff, A2_X, b);
			fill_px(row, xoff + A2_X + 560, CANVAS_W - A2_X - 560, b);
		}
	}
}

// Lo-res text row r (0-23): two blocks of 4 lines, 40 (or 80, double lo-res)
// across, into canvas rows A2_Y + 8r .. +7.
static void
lores_row(uint8_t *canvas, uint32_t stride, unsigned xoff, const uint8_t *main, const uint8_t *aux,
		unsigned offset, unsigned r, int dbl)
{
	for (unsigned half = 0; half < 2; half++) {
		const unsigned y = A2_Y + 8 * r + 4 * half;
		uint8_t *o = s_line;
		for (unsigned c = 0; c < 40; c++) {
			if (dbl) {
				// the aux column's colour is its nibble rotated left one
				uint8_t a = aux[offset + c], m = main[offset + c];
				a = half ? a >> 4 : a & 15;
				a = (uint8_t)(((a << 1) | (a >> 3)) & 15);
				m = half ? m >> 4 : m & 15;
				memset(o, a << 4, 7);
				memset(o + 7, m << 4, 7);
			} else {
				const uint8_t m = main[offset + c];
				memset(o, (half ? m >> 4 : m & 15) << 4, 14);
			}
			o += 14;
		}
		pack_line(canvas, stride, xoff, y);
		uint8_t *px = px_at(canvas + y * stride, xoff + A2_X);
		for (unsigned k = 1; k < 4; k++)
			memcpy(px + k * stride, px, px_bytes(560));
	}
}

// The text page's character for row r, column x (0-39 or 0-79).
static uint8_t
text_char(const uint8_t *main, const uint8_t *aux, unsigned offset, unsigned x, int col80)
{
	if (col80)
		return (x & 1) ? main[offset + (x >> 1)] : aux[offset + (x >> 1)];
	return main[offset + x];
}

// Text line r into canvas rows A2_Y + 8r .. +7: each row the IIgs's 16
// colours, its border band, and 560 dots of ink fg on background bg.
static void
text_row(uint8_t *canvas, uint32_t stride, unsigned xoff, const uint8_t *main, const uint8_t *aux,
		unsigned offset, unsigned r, int col80, int altset, int flash, unsigned fg, unsigned bg,
		unsigned border_c)
{
	const unsigned cols = col80 ? 80 : 40;
	for (unsigned g = 0; g < 8; g++) {
		uint8_t *row = canvas + (A2_Y + 8 * r + g) * stride;
		memcpy(row, kGr16, PAL4_BYTES);
		fill_px(row, xoff, A2_X, border_c);
		fill_px(row, xoff + A2_X + 560, CANVAS_W - A2_X - 560, border_c);
		uint8_t *o = s_line;
		for (unsigned x = 0; x < cols; x++) {
			unsigned c = text_char(main, aux, offset, x, col80);
			// mii's (and the //e's) flashing: the primary set's $40-$7F
			// alternate between inverse and normal
			if (!altset && c >= 0x40 && c <= 0x7f)
				c = flash ? c - 0x40 : c + 0x40;
			// the ROM's 0 bits are the ink, bit 0 the leftmost dot
			const uint8_t ink = (uint8_t)(~s_charrom[(c << 3) + g] & 0x7f);
			for (unsigned d = 0; d < 7; d++) {
				const uint8_t v = (uint8_t)((ink >> d) & 1 ? fg : bg);
				*o++ = v;
				if (!col80)
					*o++ = v;
			}
		}
		put_px(row, xoff + A2_X, s_line, 560, NULL);
	}
}

int
clemv_picture(
		ClemensMachine *machine,
		ClemensMMIO *mmio,
		uint8_t *canvas,
		uint32_t stride,
		unsigned xoff,
		unsigned buffer)
{
	const struct ClemensVGC *vgc = &mmio->vgc;
	const uint8_t *e0 = machine->mem.mega2_bank_map[0], *e1 = machine->mem.mega2_bank_map[1];
	const unsigned flags = vgc->mode_flags;
	const int shr = (flags & CLEM_VGC_SUPER_HIRES) != 0;
	const int graphics = (flags & CLEM_VGC_GRAPHICS_MODE) != 0;
	const int mixed = (flags & CLEM_VGC_MIXED_TEXT) != 0;
	const int dbl = (flags & CLEM_VGC_DBLRES_MASK) == CLEM_VGC_DBLRES_MASK;
	int mode = MODE_TEXT;
	if (shr)
		mode = MODE_SHR;
	else if (graphics && (flags & CLEM_VGC_HIRES))
		mode = dbl ? MODE_DHIRES : MODE_HIRES;
	else if (graphics)
		mode = dbl ? MODE_DLORES : MODE_LORES;
	const unsigned border_c = mmio->dev_rtc.ctl_c034 & 0x0f;
	int changed = 0;

	// The palettes: the palette RAM's (compared with its copy), or the Apple
	// II mode's colours (by mode and border: they are in the frame's signature)
	++s_pic_frame;
	if (mode == MODE_SHR) {
		if (s_pal_mode != MODE_SHR || differs(e1 + 0x9e00, s_pal_last, 128)) {
			memcpy(s_pal_last, e1 + 0x9e00, 512);
			for (unsigned i = 0; i < 256; i++) {
				const unsigned w = e1[0x9e00 + 2 * i] | (e1[0x9e01 + 2 * i] << 8);
				const unsigned r = (w >> 8) & 15, g = (w >> 4) & 15, b = w & 15;
				s_shr_pal[i >> 4][i & 15] = 0xff000000u | ((b * 17) << 16) | ((g * 17) << 8) | (r * 17);
			}
			s_pal_frame = s_pic_frame;
			s_kern_stale = 0xffff;		// the kernel colours made again as used
			changed = 1;
		}
	} else if (s_pal_mode != mode || s_a2_pal[15] == 0 ||
			s_a2_pal[s_to4[BORDER_IX]] != kGr16[border_c]) {
		// lo-res's 16 colours and double hi-res's (each with the border one
		// of them), or hi-res's 8 and the border as 8
		const uint32_t *sixteen = (mode == MODE_DHIRES) ? kDblHires : kGr16;
		for (unsigned v = 0; v < 256; v++)
			s_to4[v] = (uint8_t)(mode == MODE_HIRES ? (v >> 5) & 7 : v >> 4);
		if (mode == MODE_HIRES) {
			for (unsigned c = 0; c < 16; c++)
				s_a2_pal[c] = c < 8 ? kHires[c] : 0xff000000u;
			s_a2_pal[8] = kGr16[border_c];
			s_to4[BORDER_IX] = 8;
		} else {
			for (unsigned c = 0; c < 16; c++) {
				s_a2_pal[c] = sixteen[c];
				if (sixteen[c] == kGr16[border_c])
					s_to4[BORDER_IX] = (uint8_t)c;
			}
		}
		changed = 1;
	}
	s_pal_mode = mode;

	// What this buffer was last drawn as: a different mode or page redraws it
	ClemensVideo video;
	memset(&video, 0, sizeof(video));
	const int page2 = (mmio->mmap_register & CLEM_MEM_IO_MMAP_TXTPAGE2) &&
			!(mmio->mmap_register & CLEM_MEM_IO_MMAP_80COLSTORE);
	uint32_t frame_sig = (uint32_t)mode * 4 + (uint32_t)page2 * 2 + (uint32_t)mixed +
			(mode == MODE_SHR ? 0 : border_c * 64);
	if (frame_sig != s_frame_sig[buffer]) {
		s_frame_sig[buffer] = frame_sig;
		memset(s_row_sig[buffer], 0xff, sizeof(s_row_sig[buffer]));
		memset(s_shr_drawn[buffer], 0, sizeof(s_shr_drawn[buffer]));
		if (mode != MODE_SHR)
			border(canvas, stride, xoff);
		memset(s_text_sig[buffer], 0xff, sizeof(s_text_sig[buffer]));	// text lines drawn again too
	}

	if (mode == MODE_SHR) {
		for (unsigned y = 0; y < 200; y++) {
			const uint8_t *src = e1 + 0x2000 + y * 160;
			if (s_shr_last && (e1[0x9d00 + y] != s_scb_last[y] || differs(src, s_shr_last + y * 160, 40))) {
				memcpy(s_shr_last + y * 160, src, 160);
				s_scb_last[y] = e1[0x9d00 + y];
				s_shr_changed[y] = s_pic_frame;
			}
			if (!s_shr_last || s_shr_drawn[buffer][y] < s_shr_changed[y]) {
				s_shr_drawn[buffer][y] = s_pic_frame;
				shr_row(canvas, stride, xoff, e1, y);
			}
		}
		// palettes changed since this buffer last had them: every row's again
		if (s_pal_drawn[buffer] < s_pal_frame) {
			s_pal_drawn[buffer] = s_pic_frame;
			for (unsigned y = 0; y < 200; y++) {
				const uint8_t scb = e1[0x9d00 + y];
				if (s_blend && (scb & 0x80))		// a blended line's: its kernel colours
					memcpy(canvas + y * stride, kern_pal(scb & 0x0f), PAL8_BYTES);
				else
					memcpy(canvas + y * stride, s_shr_pal[scb & 0x0f], PAL4_BYTES);
			}
		}
	} else if (mode != MODE_TEXT) {
		clemens_get_graphics_video(&video, machine, mmio);
		if (mode == MODE_HIRES || mode == MODE_DHIRES) {
			// render.c a scanline at a time, where it changed
			const unsigned lines = video.scanline_count;
			for (unsigned y = 0; y < lines; y++) {
				const unsigned off = video.scanlines[y].offset;
				uint32_t sig = sig_of(e0 + off, 40, 2166136261u);
				if (mode == MODE_DHIRES)
					sig = sig_of(e1 + off, 40, sig);
				if (sig == s_row_sig[buffer][y])
					continue;
				s_row_sig[buffer][y] = sig;
				// render.c, one scanline: it writes two rows, `stride` apart,
				// from the texture pointer it is given -- 0 apart, the one
				// line, packed into its canvas row (the window manager shows it
				// twice)
				ClemensVideo one = video;
				one.scanline_start = y;
				one.scanline_count = 1;
				clemens_render_graphics(&one, e0, e1, s_line, 560, 1, 0);
				pack_line(canvas, stride, xoff, A2_Y + y);
			}
		} else {
			const unsigned rows = mixed ? 20 : 24;
			for (unsigned r = 0; r < rows; r++) {
				const unsigned off = video.scanlines[r].offset;
				uint32_t sig = sig_of(e0 + off, 40, 2166136261u);
				if (mode == MODE_DLORES)
					sig = sig_of(e1 + off, 40, sig);
				if (sig == s_row_sig[buffer][r])
					continue;
				s_row_sig[buffer][r] = sig;
				lores_row(canvas, stride, xoff, e0, e1, off, r, mode == MODE_DLORES);
			}
		}
	}

	// Text: the lines it shows on (graphics, or the top 20 lines of a mixed
	// mode, elsewhere -- drawn above, over a mode change's fresh rows)
	const int col80 = (flags & CLEM_VGC_80COLUMN_TEXT) != 0;
	const int altset = (flags & CLEM_VGC_ALTCHARSET) != 0;
	const int flash = (vgc->vbl_counter >> 4) & 1;
	const unsigned first_text = (mode == MODE_SHR) ? 24 : !graphics ? 0 : mixed ? 20 : 24;
	ClemensVideo text;
	memset(&text, 0, sizeof(text));
	clemens_get_text_video(&text, mmio);
	for (unsigned r = 0; r < 24; r++) {
		if (r < first_text || !text.scanlines) {
			s_text_sig[buffer][r] = 0;
			continue;
		}
		// what the line shows: its characters, the column mode, the
		// character set, the flash, the colours (never 0: 0 is "hidden")
		const unsigned off = text.scanlines[r].offset;
		const uint8_t how[6] = { (uint8_t)col80, (uint8_t)altset, (uint8_t)flash,
				(uint8_t)(vgc->text_fg_color & 15), (uint8_t)(vgc->text_bg_color & 15), (uint8_t)border_c };
		uint32_t sig = sig_of(how, sizeof(how), 2166136261u);
		sig = sig_of(e0 + off, 40, sig);
		if (col80)
			sig = sig_of(e1 + off, 40, sig);
		sig |= 1;
		if (sig == s_text_sig[buffer][r])
			continue;
		s_text_sig[buffer][r] = sig;
		text_row(canvas, stride, xoff, e0, e1, off, r, col80, altset, flash,
				vgc->text_fg_color & 15, vgc->text_bg_color & 15, border_c);
	}
	return changed;
}

int
clemv_blend640(int on)
{
	if (on && !kern_setup())
		on = 0;							// no memory for the tables: exact, 4 bits
	if (!on != !s_blend) {
		s_blend = on != 0;
		memset(s_frame_sig, 0xff, sizeof(s_frame_sig));	// every buffer drawn again
	}
	return s_blend;
}
