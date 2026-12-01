// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// glue.c -- the Apple IIgs around the Clemens core, for Hira-V (Hira-V; not
// part of Clemens). It takes the place of Clemens's own host (host/: ImGui,
// sokol, its backend thread): the frontend reads the ROM and hands its bytes
// over (hirav/clemv_api.h).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emulator.h"
#include "emulator_mmio.h"
#include "clem_2img.h"
#include "clem_woz.h"
#include "clem_mem.h"
#include "clemv_api.h"

void (*hirav_compat_log)(const char *) = NULL;		// compat.c: printf's destination
int hirav_compat_verbose = 0;							// compat.c: printf heard at all

#if defined(HIRAV)
void hirav_mmio_catch_up(ClemensMMIO *mmio, unsigned mask);	// emulator_mmio.c: before the host touches a device
#else
#define hirav_mmio_catch_up(mmio, mask)				// upstream's core (the reference) syncs every step
#endif

static ClemensMachine *	s_machine;
static ClemensMMIO *	s_mmio;
static void				(*s_log)(const char *);
static uint32_t			s_steps;
static uint32_t			s_audio_hash;

// The sound, mono: what the frames made and the frontend has not yet taken.
// A IIgs frame makes 801.07 samples at 48 kHz; a display frame takes 800.
#define SOUND_FIFO 4096
static int16_t			s_fifo[SOUND_FIFO];
static unsigned			s_fifo_n;
static int16_t			s_last;

static uint32_t
fnv(uint32_t h, const void *data, uint32_t n)
{
	const uint8_t *p = data;
	while (n--)
		h = (h ^ *p++) * 16777619u;
	return h;
}

static void
say(const char *what)
{
	if (s_log)
		s_log(what);
}

int
clemv_init(
		const uint8_t * rom,
		unsigned ram_kb,
		void (*log)(const char *),
		int verbose)
{
	s_log = log;
	hirav_compat_log = log;
	hirav_compat_verbose = verbose;
	// ROM 3's reset vector, at the end of bank $FF
	const uint16_t reset = rom[CLEM_IIGS_ROM3_SIZE - 4] | (rom[CLEM_IIGS_ROM3_SIZE - 3] << 8);
	if (reset < 0xc000) {
		say("clemv: that is not a IIgs ROM 3 (banks $FC-$FF: its reset vector is wrong)");
		return 1;
	}
	const unsigned ram_banks = ram_kb / 64;
	if (ram_banks < 16 || ram_banks > 128 || ram_kb % 64) {
		say("clemv: the memory must be 1024 to 8192 KiB, in 64s");
		return 1;
	}
	s_machine = calloc(1, sizeof(*s_machine));
	s_mmio = calloc(1, sizeof(*s_mmio));
	void *e0 = calloc(1, CLEM_IIGS_BANK_SIZE), *e1 = calloc(1, CLEM_IIGS_BANK_SIZE);
	void *fpi = calloc(ram_banks, CLEM_IIGS_BANK_SIZE);
	void *cards = calloc(1, 2048 * CLEM_CARD_SLOT_COUNT);
	if (!s_machine || !s_mmio || !e0 || !e1 || !fpi || !cards) {
		say("clemv: no memory for the machine");
		return 1;
	}
	if (clemens_init(s_machine, CLEM_CLOCKS_PHI0_CYCLE, CLEM_CLOCKS_PHI2_FAST_CYCLE, (void *)rom,
			CLEM_IIGS_ROM3_SIZE / CLEM_IIGS_BANK_SIZE, e0, e1, fpi, ram_banks) != 0) {
		say("clemv: the machine would not initialize");
		return 1;
	}
	clem_mmio_init(s_mmio, &s_machine->dev_debug, s_machine->mem.bank_page_map, cards, ram_banks,
			CLEM_IIGS_ROM3_SIZE / CLEM_IIGS_BANK_SIZE, s_machine->mem.mega2_bank_map[0],
			s_machine->mem.mega2_bank_map[1], &s_machine->tspec);
	static struct ClemensAudioMixBuffer mix;
	mix.frames_per_second = 48000;
	mix.stride = 2 * sizeof(float);
	mix.frame_count = 48000 / 4;
	mix.data = calloc(mix.frame_count, mix.stride);
	clemens_assign_audio_mix_buffer(s_mmio, &mix);
	s_machine->cpu.pins.resbIn = false;
	s_machine->resb_counter = 3;
	return 0;
}

// TYPING (clemv_type): a character to its ADB key, and Shift with it.
// Letters are typed with Caps Lock on (capitals); | is RETURN.
// ASCII to ADB key codes (Clemens's: clem_mmio_defs.h CLEM_ADB_KEY_*); bit 7
// Shift; 0xff none. Letters are typed with Caps Lock on, so both cases are
// the letter's key; | is RETURN.
static const uint8_t kAsciiAdb[128] = {
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
	0x31, 0x92, 0xa7, 0x94, 0x95, 0x97, 0x9a, 0x27, 0x99, 0x9d, 0x9c, 0x98, 0x2b, 0x1b, 0x2f, 0x2c,
	0x1d, 0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1a, 0x1c, 0x19, 0xa9, 0x29, 0xab, 0x18, 0xaf, 0xac,
	0x93, 0x00, 0x0b, 0x08, 0x02, 0x0e, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25, 0x2e, 0x2d, 0x1f,
	0x23, 0x0c, 0x0f, 0x01, 0x10, 0x20, 0x09, 0x0d, 0x07, 0x11, 0x06, 0x21, 0x2a, 0x1e, 0x96, 0x9b,
	0x32, 0x00, 0x0b, 0x08, 0x02, 0x0e, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25, 0x2e, 0x2d, 0x1f,
	0x23, 0x0c, 0x0f, 0x01, 0x10, 0x20, 0x09, 0x0d, 0x07, 0x11, 0x06, 0xa1, 0x24, 0x9e, 0xb2, 0xff,
};

static uint8_t
adb_of(char c, int *shift)
{
	const uint8_t k = (unsigned char)c < 128 ? kAsciiAdb[(unsigned char)c] : 0xff;
	*shift = k != 0xff && (k & 0x80);
	return k == 0xff ? 0xff : (uint8_t)(k & 0x7f);
}

static char		s_type[256];
static unsigned	s_type_at, s_type_pos;
static uint32_t	s_frame_no;

void
clemv_type(
		const char * text,
		unsigned at_frame)
{
	snprintf(s_type, sizeof(s_type), "%s", text);
	s_type_at = at_frame;
	s_type_pos = 0;
}

// One step of the typing, before each frame: a key every four frames --
// Shift and the key down, two frames later both up.
static void
type_step(void)
{
	if (!s_type[s_type_pos] || s_frame_no < s_type_at)
		return;
	const unsigned phase = (s_frame_no - s_type_at) % 4;
	int shift;
	const uint8_t key = adb_of(s_type[s_type_pos], &shift);
	if (key == 0xff) {
		s_type_pos++;
		return;
	}
	if (phase == 0) {
		if (shift)
			clemv_key(CLEM_ADB_KEY_LSHIFT, 1, 1);
		clemv_key(key, 1, 1);
	} else if (phase == 2) {
		clemv_key(key, 0, 1);
		if (shift)
			clemv_key(CLEM_ADB_KEY_LSHIFT, 0, 1);
		s_type_pos++;
		s_type_at = s_frame_no + 2;
	}
}

void
clemv_frame(void)
{
	type_step();
	s_frame_no++;
	s_steps = 0;
	for (;;) {
		const bool was = s_mmio->vgc.vbl_started;
		clemens_emulate_cpu(s_machine);
		clemens_emulate_mmio(s_machine, s_mmio);
		s_steps++;
		if (was && !s_mmio->vgc.vbl_started)
			break;
	}
	// the sound to the frame's end (a device may make it lazily)
	hirav_mmio_catch_up(s_mmio, 1u << 3);
	ClemensAudio audio;
	s_audio_hash = 2166136261u;
	if (clemens_get_audio(&audio, s_mmio)) {
		for (unsigned i = 0; i < audio.frame_count; i++) {
			const unsigned at = (audio.frame_start + i) % audio.frame_total;
			const float *lr = (const float *)(audio.data + at * audio.frame_stride);
			s_audio_hash = fnv(s_audio_hash, lr, audio.frame_stride);
			if (s_fifo_n < SOUND_FIFO) {
				// both channels, each within +-1
				const int v = (int)((lr[0] + lr[1]) * 16383.0f);
				s_fifo[s_fifo_n++] = (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
			}
		}
		clemens_audio_next_frame(s_mmio, audio.frame_count);
	}
}

void
clemv_sound(
		int16_t * out,
		unsigned n)
{
	unsigned k = n < s_fifo_n ? n : s_fifo_n;
	memcpy(out, s_fifo, k * sizeof(int16_t));
	if (k)
		s_last = s_fifo[k - 1];
	for (unsigned i = k; i < n; i++)
		out[i] = s_last;					// short: the last sample held
	// what is left starts the next; past a few samples' slack, one or two go
	// (the surplus is 1.07 a frame: a dropped sample is not heard)
	unsigned drop = s_fifo_n - k > 64 ? (s_fifo_n - k > 128 ? 2 : 1) : 0;
	if (k + drop > s_fifo_n)
		drop = s_fifo_n - k;
	memmove(s_fifo, s_fifo + k + drop, (s_fifo_n - k - drop) * sizeof(int16_t));
	s_fifo_n -= k + drop;
}

void
clemv_key(
		unsigned adb,
		int down,
		int caps)
{
	struct ClemensInputEvent e;
	memset(&e, 0, sizeof(e));
	e.type = down ? kClemensInputType_KeyDown : kClemensInputType_KeyUp;
	e.value_a = (int16_t)adb;
	e.adb_key_toggle_mask = caps ? CLEM_ADB_KEYB_TOGGLE_CAPS_LOCK : 0;
	hirav_mmio_catch_up(s_mmio, 0x3f);
	clemens_input(s_mmio, &e);
}

void
clemv_mouse(
		int x,
		int y,
		int button)
{
	struct ClemensInputEvent e;
	static int s_button;
	memset(&e, 0, sizeof(e));
	// canvas pixels to the screen's: Super Hi-Res's 320 or 640 by 200, or an
	// Apple II mode's 280 (560) by 192 in its border
	if (s_mmio->vgc.mode_flags & CLEM_VGC_SUPER_HIRES) {
		const uint8_t *e1 = s_machine->mem.mega2_bank_map[1];
		bool has640 = false;
		for (unsigned r = 0; r < 200 && !has640; r++)
			has640 = (e1[0x9d00 + r] & 0x80) != 0;
		e.value_a = (int16_t)(has640 ? x : x / 2);
		e.value_b = (int16_t)(y / 2);
	} else {
		e.value_a = (int16_t)((x - CLEMV_TEXT_X) / 2);
		e.value_b = (int16_t)((y - CLEMV_TEXT_Y) / 2);
	}
	e.type = kClemensInputType_MouseMoveAbsolute;
	hirav_mmio_catch_up(s_mmio, 0x3f);
	clemens_input(s_mmio, &e);
	if (button != s_button) {
		s_button = button;
		e.type = button ? kClemensInputType_MouseButtonDown : kClemensInputType_MouseButtonUp;
		e.value_a = e.value_b = 1;
		clemens_input(s_mmio, &e);
	}
}

void
clemv_paddle(
		int x,
		int y,
		unsigned buttons)
{
	struct ClemensInputEvent e;
	memset(&e, 0, sizeof(e));
	e.type = kClemensInputType_Paddle;
	e.value_a = (int16_t)x;
	e.value_b = (int16_t)y;
	e.gameport_button_mask = buttons & CLEM_GAMEPORT_BUTTON_MASK_BUTTONS;	// joystick 0
	hirav_mmio_catch_up(s_mmio, 0x3f);
	clemens_input(s_mmio, &e);
}

void
clemv_poke(
		unsigned bank,
		unsigned addr,
		unsigned value)
{
	// a data write by the CPU's bus: I/O as well as memory (and its cycle)
	clem_write(s_machine, (uint8_t)value, (uint16_t)addr, (uint8_t)bank, CLEM_MEM_FLAG_DATA);
}

uint32_t
clemv_steps(void)
{
	return s_steps;
}

void
clemv_text40(
		char out[24][41])
{
	const uint8_t *e0 = s_machine->mem.mega2_bank_map[0];
	for (int row = 0; row < 24; row++) {
		const unsigned base = 0x400 + (row & 7) * 0x80 + (row >> 3) * 0x28;
		for (int c = 0; c < 40; c++) {
			const uint8_t ch = e0[base + c] & 0x7f;
			out[row][c] = ch < 0x20 ? ch + 0x40 : ch;
		}
		out[row][40] = 0;
	}
}

uint32_t
clemv_state_hash(void)
{
	uint32_t h = 2166136261u;
	h = fnv(h, s_machine->mem.mega2_bank_map[0], CLEM_IIGS_BANK_SIZE);
	h = fnv(h, s_machine->mem.mega2_bank_map[1], CLEM_IIGS_BANK_SIZE);
	h = fnv(h, &s_machine->cpu.regs, sizeof(s_machine->cpu.regs));
	h = fnv(h, &s_machine->tspec.clocks_spent, sizeof(s_machine->tspec.clocks_spent));
	h = fnv(h, &s_machine->cpu.cycles_spent, sizeof(s_machine->cpu.cycles_spent));
	return h;
}

uint32_t
clemv_audio_hash(void)
{
	return s_audio_hash;
}

static bool
ext_is(const char *ext, const char *a, const char *b)
{
	return ext && (!strcmp(ext, a) || !strcmp(ext, b));
}

int
clemv_insert(
		int drive,
		const uint8_t * image,
		uint32_t size,
		const char * ext)
{
	static uint8_t *bits[kClemensDrive_Count];
	if (drive < 0 || drive >= kClemensDrive_Count)
		return 1;
	const bool is35 = drive == kClemensDrive_3_5_D1 || drive == kClemensDrive_3_5_D2;
	const unsigned disk_type = is35 ? CLEM_DISK_TYPE_3_5 : CLEM_DISK_TYPE_5_25;
	const uint32_t bits_size = clem_disk_calculate_nib_storage_size(disk_type);
	// the nibble buffer: once a drive, when it is first given a disk
	if (!bits[drive]) {
		bits[drive] = calloc(1, bits_size);
		if (!bits[drive]) {
			say("clemv: no memory for the disk's nibbles");
			return 1;
		}
		clemens_assign_disk_buffer(s_mmio, drive, bits[drive], bits[drive] + bits_size);
	}
	hirav_mmio_catch_up(s_mmio, 0x3f);
	struct ClemensNibbleDisk *disk = clemens_insert_disk(s_mmio, drive);
	if (!disk) {
		say("clemv: that drive already has a disk");
		return 1;
	}
	disk->bits_data = bits[drive];
	disk->bits_data_end = bits[drive] + bits_size;
	bool ok = false;
	if (ext_is(ext, "woz", "WOZ")) {
		struct ClemensWOZDisk woz;
		memset(&woz, 0, sizeof(woz));
		woz.nib = disk;
		int errc = 0;
		clem_woz_unserialize(&woz, image, size, 2, &errc);
		ok = errc == 0;
	} else {
		struct Clemens2IMGDisk d;
		memset(&d, 0, sizeof(d));
		if (ext_is(ext, "2mg", "2MG"))
			ok = clem_2img_parse_header(&d, image, image + size);
		else if (ext_is(ext, "po", "PO") || ext_is(ext, "hdv", "HDV"))
			ok = clem_2img_generate_header(&d, CLEM_DISK_FORMAT_PRODOS, image, image + size, 0, 0);
		else if (ext_is(ext, "dsk", "DSK") || ext_is(ext, "do", "DO"))
			ok = clem_2img_generate_header(&d, CLEM_DISK_FORMAT_DOS, image, image + size, 0, 0);
		if (ok) {
			d.nib = disk;
			ok = clem_2img_nibblize_data(&d);
		}
	}
	if (!ok) {
		clemens_eject_disk(s_mmio, drive);
		say("clemv: that disk image would not load");
		return 1;
	}
	return 0;
}

int clemv_picture(ClemensMachine *machine, ClemensMMIO *mmio, uint8_t *canvas, uint32_t stride,
		unsigned xoff, unsigned buffer);		// picture.c

int
clemv_draw(
		uint8_t * canvas,
		uint32_t stride,
		unsigned xoff,
		unsigned buffer)
{
	return clemv_picture(s_machine, s_mmio, canvas, stride, xoff, buffer % CLEMV_BUFFERS);
}
