// glue.c -- the Apple IIgs around the Clemens core, for Hira-V (Hira-V; not
// part of Clemens). It takes the place of Clemens's own host (host/: ImGui,
// sokol, its backend thread): the frontend reads the ROM and hands its bytes
// over (hirav/clemv_api.h).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emulator.h"
#include "emulator_mmio.h"
#include "clemv_api.h"

void (*hirav_compat_log)(const char *) = NULL;		// compat.c: printf's destination
int hirav_compat_verbose = 0;							// compat.c: printf heard at all

static ClemensMachine *	s_machine;
static ClemensMMIO *	s_mmio;
static void				(*s_log)(const char *);
static uint32_t			s_steps;
static uint32_t			s_audio_hash;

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

void
clemv_frame(void)
{
	s_steps = 0;
	for (;;) {
		const bool was = s_mmio->vgc.vbl_started;
		clemens_emulate_cpu(s_machine);
		clemens_emulate_mmio(s_machine, s_mmio);
		s_steps++;
		if (was && !s_mmio->vgc.vbl_started)
			break;
	}
	ClemensAudio audio;
	s_audio_hash = 2166136261u;
	if (clemens_get_audio(&audio, s_mmio)) {
		for (unsigned i = 0; i < audio.frame_count; i++) {
			const unsigned at = (audio.frame_start + i) % audio.frame_total;
			s_audio_hash = fnv(s_audio_hash, audio.data + at * audio.frame_stride, audio.frame_stride);
		}
		clemens_audio_next_frame(s_mmio, audio.frame_count);
	}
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

int clemv_picture(ClemensMachine *machine, ClemensMMIO *mmio, uint8_t *canvas, uint32_t stride,
		unsigned buffer, uint32_t *palette);		// picture.c

int
clemv_draw(
		uint8_t * canvas,
		uint32_t stride,
		unsigned buffer,
		uint32_t * palette)
{
	return clemv_picture(s_machine, s_mmio, canvas, stride, buffer % 3, palette);
}
