// picture.c -- the IIgs's screen on Hira-V's GPU (Model C2): the pictures,
// as palette indices on an INDEXED8 canvas, and text, on a 1-bit text layer
// (Hira-V; not part of Clemens). Clemens's own host draws with shaders; its
// render.c does hi-res and double hi-res (into indices, as here).
//
// THE CANVAS is 640 x 400: Super Hi-Res's 200 lines twice (320 mode two
// pixels a dot), or the Apple II modes' 560 x 384 (192 lines twice) in a
// 40 x 8 border of the border colour. Its palette is the GPU's:
//
//   - Super Hi-Res: entry (palette << 4) | colour -- exactly the IIgs's 16
//     palettes of 16 colours, from its palette RAM ($E1:9E00). The CPU only
//     spreads each line's nibbles (or 640 mode's pairs) into bytes and adds
//     the line's palette: one table look-up and one word store for 4 pixels.
//     (A picture that changes palettes during the frame -- "3200 colours" --
//     shows the palettes as the frame ends.)
//   - the Apple II modes: lo-res and double hi-res colour c at c << 4,
//     hi-res colour h at (h << 5) + 16 (render.c's), the border at 1.
//
// A canvas row is drawn only if what it shows changed since that BUFFER last
// drew it (the frontend's three, each a frame or two behind): a static screen
// costs a signature a row.
//
// THE TEXT LAYER is 24 lines of 560 x 16, one bit a pixel, over the canvas:
// each line its own palette, [0] background and [1] ink -- the IIgs's text
// colours, or both transparent where the picture shows (graphics; the top 20
// lines of a mixed mode). A line's bits are rewritten only when its characters,
// its column mode or the flashing changed: text costs nothing while it stands.
// The glyphs are the //e's video ROM (the IIgs's character set), 7 x 8, each
// row twice, 40 columns each dot twice.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "emulator.h"
#include "emulator_mmio.h"
#include "render.h"
#include "clemv_api.h"

#define CANVAS_W	640
#define CANVAS_H	400
#define A2_X		40		// the Apple II modes' picture in the canvas
#define A2_Y		8
#define BUFFERS		3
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

// The text layer (the frontend's: wm_text), and the character ROM.
static uint8_t *	s_bits;
static uint32_t		s_stride, s_line_bytes;
static uint32_t *	s_pals;
static const uint8_t *s_charrom;

// What each buffer's rows show, and what each text line shows.
static uint32_t		s_row_sig[BUFFERS][CANVAS_H / 2];
static uint32_t		s_frame_sig[BUFFERS];		// the mode, page and border it was drawn with
static uint32_t		s_text_sig[24];
static uint32_t		s_palette_sig = 1;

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
static int			s_pal_mode = -1;			// what s_palette_sig / s_pal_last were taken in

static int
differs(const uint8_t *a, const uint8_t *b, unsigned words)
{
	const uint32_t *x = (const uint32_t *)a, *y = (const uint32_t *)b;
	for (unsigned i = 0; i < words; i++)
		if (x[i] != y[i])
			return 1;
	return 0;
}

// Super Hi-Res: a byte to its 4 canvas pixels (one word), before the palette
static uint32_t		s_shr320[256], s_shr640[256];

static uint32_t
sig_of(const uint8_t *p, unsigned n, uint32_t h)
{
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

void
clemv_picture_setup(
		uint8_t *text_bits,
		uint32_t text_stride,
		uint32_t text_line_bytes,
		uint32_t *text_pals,
		const uint8_t *charrom)
{
	s_bits = text_bits;
	s_stride = text_stride;
	s_line_bytes = text_line_bytes;
	s_pals = text_pals;
	s_charrom = charrom;
	for (unsigned b = 0; b < 256; b++) {
		const uint32_t hi = b >> 4, lo = b & 15;
		s_shr320[b] = hi | (hi << 8) | (lo << 16) | (lo << 24);
		// 640 mode: four 2-bit pixels, from palette columns +8, +12, +0, +4
		s_shr640[b] = (8 + (b >> 6)) | ((12 + ((b >> 4) & 3)) << 8) |
				((0 + ((b >> 2) & 3)) << 16) | ((4u + (b & 3)) << 24);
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
	memset(s_text_sig, 0xff, sizeof(s_text_sig));
}

// Super Hi-Res line y (0-199) into canvas rows 2y and 2y + 1.
static void
shr_row(uint8_t *canvas, uint32_t stride, const uint8_t *e1, unsigned y)
{
	const uint8_t scb = e1[0x9d00 + y];
	const uint8_t *src = e1 + 0x2000 + y * 160;
	uint32_t *out = (uint32_t *)(canvas + 2 * y * stride);
	const uint32_t pal = (scb & 0x0f) * 0x10101010u;
	if (scb & 0x80) {
		for (unsigned x = 0; x < 160; x++)
			out[x] = s_shr640[src[x]] | pal;
	} else if (scb & 0x20) {
		// fill mode: a 0 dot takes the colour to its left
		uint8_t last = 0;
		uint8_t *o = (uint8_t *)out;
		for (unsigned x = 0; x < 160; x++) {
			uint8_t hi = src[x] >> 4, lo = src[x] & 15;
			if (hi) last = hi; else hi = last;
			if (lo) last = lo; else lo = last;
			const uint8_t p = (uint8_t)((scb & 0x0f) << 4);
			o[0] = o[1] = p | hi;
			o[2] = o[3] = p | lo;
			o += 4;
		}
	} else {
		for (unsigned x = 0; x < 160; x++)
			out[x] = s_shr320[src[x]] | pal;
	}
	memcpy(canvas + (2 * y + 1) * stride, out, CANVAS_W);
}

// The border band around the Apple II modes' picture.
static void
border(uint8_t *canvas, uint32_t stride)
{
	for (unsigned y = 0; y < CANVAS_H; y++) {
		uint8_t *row = canvas + y * stride;
		if (y < A2_Y || y >= A2_Y + 384) {
			memset(row, BORDER_IX, CANVAS_W);
		} else {
			memset(row, BORDER_IX, A2_X);
			memset(row + A2_X + 560, BORDER_IX, CANVAS_W - A2_X - 560);
		}
	}
}

// Lo-res text row r (0-23): two blocks of 4 lines, 40 (or 80, double lo-res)
// across, into canvas rows A2_Y + 16r .. +15.
static void
lores_row(uint8_t *canvas, uint32_t stride, const uint8_t *main, const uint8_t *aux,
		unsigned offset, unsigned r, int dbl)
{
	uint8_t *top = canvas + (A2_Y + 16 * r) * stride + A2_X;
	for (unsigned half = 0; half < 2; half++) {
		uint8_t *row = top + 8 * half * stride;
		uint8_t *o = row;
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
		for (unsigned k = 1; k < 8; k++)
			memcpy(row + k * stride, row, 560);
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

// Text line r into the text layer: 560 dots, each glyph row twice.
static void
text_line(const uint8_t *main, const uint8_t *aux, unsigned offset, unsigned r, int col80,
		int altset, int flash)
{
	uint32_t row_bits[8][18];
	memset(row_bits, 0, sizeof(row_bits));
	const unsigned cols = col80 ? 80 : 40, w = col80 ? 7 : 14;
	for (unsigned x = 0; x < cols; x++) {
		unsigned c = text_char(main, aux, offset, x, col80);
		// mii's (and the //e's) flashing: the primary set's $40-$7F
		// alternate between inverse and normal
		if (!altset && c >= 0x40 && c <= 0x7f)
			c = flash ? c - 0x40 : c + 0x40;
		const uint8_t *glyph = s_charrom + (c << 3);
		const unsigned at = x * w;
		for (unsigned g = 0; g < 8; g++) {
			// the ROM's 0 bits are the ink, bit 0 the leftmost dot
			const uint8_t ink = (uint8_t)(~glyph[g] & 0x7f);
			for (unsigned d = 0; d < 7; d++) {
				if (!(ink & (1u << d)))
					continue;
				const unsigned px = at + (col80 ? d : 2 * d);
				row_bits[g][px >> 5] |= 1u << (px & 31);
				if (!col80)
					row_bits[g][(px + 1) >> 5] |= 1u << ((px + 1) & 31);
			}
		}
	}
	uint8_t *line = s_bits + r * s_line_bytes;
	for (unsigned g = 0; g < 8; g++) {
		memcpy(line + (2 * g) * s_stride, row_bits[g], sizeof(row_bits[g]));
		memcpy(line + (2 * g + 1) * s_stride, row_bits[g], sizeof(row_bits[g]));
	}
}

int
clemv_picture(
		ClemensMachine *machine,
		ClemensMMIO *mmio,
		uint8_t *canvas,
		uint32_t stride,
		unsigned buffer,
		uint32_t *palette)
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

	// The palette: the palette RAM (compared with its copy), or the Apple II
	// modes' colours (by mode and border)
	++s_pic_frame;
	int pal_new;
	if (mode == MODE_SHR) {
		pal_new = s_pal_mode != MODE_SHR || differs(e1 + 0x9e00, s_pal_last, 128);
		if (pal_new)
			memcpy(s_pal_last, e1 + 0x9e00, 512);
	} else {
		const uint32_t pal_sig = (uint32_t)mode * 16 + border_c;
		pal_new = s_pal_mode != mode || pal_sig != s_palette_sig;
		s_palette_sig = pal_sig;
	}
	s_pal_mode = mode;
	if (pal_new) {
		changed = 1;
		if (mode == MODE_SHR) {
			for (unsigned i = 0; i < 256; i++) {
				const unsigned w = e1[0x9e00 + 2 * i] | (e1[0x9e01 + 2 * i] << 8);
				const unsigned r = (w >> 8) & 15, g = (w >> 4) & 15, b = w & 15;
				palette[i] = 0xff000000u | ((b * 17) << 16) | ((g * 17) << 8) | (r * 17);
			}
		} else {
			for (unsigned i = 0; i < 256; i++)
				palette[i] = 0xff000000u;
			const uint32_t *sixteen = (mode == MODE_DHIRES) ? kDblHires : kGr16;
			for (unsigned c = 0; c < 16; c++)
				palette[c << 4] = sixteen[c];
			if (mode == MODE_HIRES)
				for (unsigned h = 0; h < 8; h++)
					palette[(h << 5) + 16] = kHires[h];
			palette[BORDER_IX] = kGr16[border_c];
		}
	}

	// What this buffer was last drawn as: a different mode or page redraws it
	ClemensVideo video;
	memset(&video, 0, sizeof(video));
	const int page2 = (mmio->mmap_register & CLEM_MEM_IO_MMAP_TXTPAGE2) &&
			!(mmio->mmap_register & CLEM_MEM_IO_MMAP_80COLSTORE);
	uint32_t frame_sig = (uint32_t)mode * 4 + (uint32_t)page2 * 2 + (uint32_t)mixed;
	if (frame_sig != s_frame_sig[buffer]) {
		s_frame_sig[buffer] = frame_sig;
		memset(s_row_sig[buffer], 0xff, sizeof(s_row_sig[buffer]));
		memset(s_shr_drawn[buffer], 0, sizeof(s_shr_drawn[buffer]));
		if (mode != MODE_SHR)
			border(canvas, stride);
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
				shr_row(canvas, stride, e1, y);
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
				// render.c, one scanline: it writes its two canvas rows from
				// the texture pointer it is given
				ClemensVideo one = video;
				one.scanline_start = y;
				one.scanline_count = 1;
				clemens_render_graphics(&one, e0, e1, canvas + (A2_Y + 2 * y) * stride + A2_X, 560, 2,
						stride);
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
				lores_row(canvas, stride, e0, e1, off, r, mode == MODE_DLORES);
			}
		}
	}

	// The text layer: the lines text shows on, the others transparent
	const int col80 = (flags & CLEM_VGC_80COLUMN_TEXT) != 0;
	const int altset = (flags & CLEM_VGC_ALTCHARSET) != 0;
	const int flash = (vgc->vbl_counter >> 4) & 1;
	const unsigned first_text = (mode == MODE_SHR) ? 24 : !graphics ? 0 : mixed ? 20 : 24;
	ClemensVideo text;
	memset(&text, 0, sizeof(text));
	clemens_get_text_video(&text, mmio);
	for (unsigned r = 0; r < 24; r++) {
		if (r < first_text || !text.scanlines) {
			if (s_text_sig[r] != 0) {
				s_text_sig[r] = 0;
				s_pals[r * 8 + 0] = 0;
				s_pals[r * 8 + 1] = 0;
			}
			continue;
		}
		// what the line shows: its characters, the column mode, the
		// character set, the flash, the colours (never 0: 0 is "hidden")
		const unsigned off = text.scanlines[r].offset;
		const uint8_t how[5] = { (uint8_t)col80, (uint8_t)altset, (uint8_t)flash,
				(uint8_t)(vgc->text_fg_color & 15), (uint8_t)(vgc->text_bg_color & 15) };
		uint32_t sig = sig_of(how, sizeof(how), 2166136261u);
		sig = sig_of(e0 + off, 40, sig);
		if (col80)
			sig = sig_of(e1 + off, 40, sig);
		sig |= 1;
		if (sig == s_text_sig[r])
			continue;
		s_text_sig[r] = sig;
		text_line(e0, e1, off, r, col80, altset, flash);
		s_pals[r * 8 + 0] = kGr16[vgc->text_bg_color & 15];
		s_pals[r * 8 + 1] = kGr16[vgc->text_fg_color & 15];
	}
	return changed;
}
