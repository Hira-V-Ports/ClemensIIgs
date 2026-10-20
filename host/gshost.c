// gshost.c -- Clemens.app's machine built for the host: the reference the
// app is held to, and the record every change to the core is checked against
// (Hira-V; not part of Clemens). The same core and glue as the app.
//
//   cc -O2 -std=gnu11 -w -DHIRAV -IClemens/hirav -IClemens/clemens \
//      Clemens/clemens/*.c Clemens/hirav/glue.c Clemens/host/gshost.c -o gshost
//   ./gshost ROM FRAMES [OUT]
//
// ROM: ROM 3, 256 KiB (banks $FC-$FF). OUT.txt (default "gshost"): each
// frame's state and sound hashes, and its CPU steps; OUT.ppm the last
// picture, the canvas and the text layer over it (GSHOST_CHARROM: the //e's
// video ROM; GSHOST_SNAP=N: OUT-FRAME.ppm every N frames).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include "clemv_api.h"

// hirav/sys.cpp's calls, for the host
int hirav_sys_open(const char * path, unsigned flags) { return open(path, (int)flags, 0644); }
int hirav_sys_read(int fd, void * buf, unsigned n) { return (int)read(fd, buf, n); }
int hirav_sys_write(int fd, const void * buf, unsigned n) { return (int)write(fd, buf, n); }
long long hirav_sys_lseek(int fd, long long off, unsigned whence) { return lseek(fd, off, (int)whence); }
int hirav_sys_close(int fd) { return close(fd); }
const unsigned hirav_sys_rdonly = O_RDONLY, hirav_sys_wronly = O_WRONLY, hirav_sys_creat = O_CREAT,
               hirav_sys_trunc = O_TRUNC;

// The app's random numbers (hirav/compat.c), not the host's
static uint32_t s_rand = 1;
int rand(void) { s_rand = s_rand * 1103515245u + 12345u; return (int)((s_rand >> 16) & 0x7fff); }
void srand(unsigned seed) { s_rand = seed; }

static void say(const char * s) { fprintf(stderr, "%s\n", s); }

// The window's surfaces, here in memory: the canvas (three buffers, drawn in
// turn as the app's are; each row its palette, then its 4-bit pixels), the
// text layer.
#define TEXT_STRIDE 96
static uint8_t s_canvases[3][CLEMV_STRIDE * CLEMV_H];
static uint8_t * s_canvas = s_canvases[0];		// the one last drawn
static uint8_t s_text[CLEMV_TEXT_LINES * TEXT_STRIDE * CLEMV_TEXT_H];
static uint32_t s_pals[CLEMV_TEXT_LINES * 8];

static uint32_t blend(uint32_t under, uint32_t over)
{
	const uint32_t a = over >> 24;
	if (a == 255) return over;
	if (a == 0) return under;
	uint32_t out = 0xff000000u;
	for (int s = 0; s < 24; s += 8) {
		const uint32_t u = (under >> s) & 255, o = (over >> s) & 255;
		out |= ((o * a + u * (255 - a)) / 255) << s;
	}
	return out;
}

static void write_ppm(const char * path)
{
	FILE * f = fopen(path, "wb");
	if (!f) return;
	fprintf(f, "P6\n%d %d\n255\n", CLEMV_W, CLEMV_SHOWN_H);
	for (int y = 0; y < CLEMV_SHOWN_H; y++)
		for (int x = 0; x < CLEMV_W; x++) {
			// each canvas row shown CLEMV_SHOWN_H / CLEMV_H times, as on the
			// screen; a pixel the low nibble (x even) or high of its byte,
			// through its row's palette
			const uint8_t * row = s_canvas + y / (CLEMV_SHOWN_H / CLEMV_H) * CLEMV_STRIDE;
			const unsigned v = (row[CLEMV_ROW_PALETTE + x / 2] >> ((x & 1) * 4)) & 15;
			uint32_t c;
			memcpy(&c, row + v * 4, 4);
			const int tx = x - CLEMV_TEXT_X, ty = y - CLEMV_TEXT_Y;
			if (tx >= 0 && tx < CLEMV_TEXT_W && ty >= 0 && ty < CLEMV_TEXT_LINES * CLEMV_TEXT_H) {
				const int line = ty / CLEMV_TEXT_H, row = ty % CLEMV_TEXT_H;
				const uint32_t * words = (const uint32_t *)(s_text + (line * CLEMV_TEXT_H + row) * TEXT_STRIDE);
				const int bit = (words[tx >> 5] >> (tx & 31)) & 1;
				c = blend(c, s_pals[line * 8 + bit]);
			}
			const uint8_t rgb[3] = { (uint8_t)c, (uint8_t)(c >> 8), (uint8_t)(c >> 16) };
			fwrite(rgb, 1, 3, f);
		}
	fclose(f);
}

int main(int argc, char ** argv)
{
	if (argc < 3) { fprintf(stderr, "usage: gshost ROM FRAMES [OUT]\n"); return 2; }
	FILE * f = fopen(argv[1], "rb");
	static uint8_t rom[262144];
	if (!f || fread(rom, 1, sizeof rom, f) != sizeof rom) { fprintf(stderr, "gshost: no ROM 3\n"); return 1; }
	fclose(f);
	const int frames = atoi(argv[2]);
	char path[1024];
	snprintf(path, sizeof path, "%s.txt", argc > 3 ? argv[3] : "gshost");
	if (clemv_init(rom, 4096, say, getenv("GSHOST_VERBOSE") != NULL)) return 1;
	// GSHOST_DISK=DRIVE:PATH (drive 0/1 3.5", 2/3 5.25"), several separated by ','
	if (getenv("GSHOST_DISK")) {
		char list[2048];
		snprintf(list, sizeof list, "%s", getenv("GSHOST_DISK"));
		for (char * item = strtok(list, ","); item; item = strtok(NULL, ",")) {
			const int drive = item[0] - '0';
			FILE * d = fopen(item + 2, "rb");
			if (!d) { fprintf(stderr, "gshost: no %s\n", item + 2); return 1; }
			static uint8_t image[4 << 20];
			const size_t n = fread(image, 1, sizeof image, d);
			fclose(d);
			const char * dot = strrchr(item + 2, '.');
			if (clemv_insert(drive, image, (uint32_t)n, dot ? dot + 1 : "")) return 1;
		}
	}
	static uint8_t charrom[4096];
	if (getenv("GSHOST_CHARROM")) {
		FILE * c = fopen(getenv("GSHOST_CHARROM"), "rb");
		if (!c || fread(charrom, 1, sizeof charrom, c) != sizeof charrom) { fprintf(stderr, "gshost: no character ROM\n"); return 1; }
		fclose(c);
	}
	clemv_picture_setup(s_text, TEXT_STRIDE, TEXT_STRIDE * CLEMV_TEXT_H, s_pals, charrom);
	// GSHOST_BLEND: 640 mode's pairs blended (Clemens.app's --blend-640)
	if (getenv("GSHOST_BLEND")) clemv_blend640(1);
	const int snap = getenv("GSHOST_SNAP") ? atoi(getenv("GSHOST_SNAP")) : 0;
	const char * out = argc > 3 ? argv[3] : "gshost";
	FILE * txt = fopen(path, "w");
	// GSHOST_INPUT: before frame F, items separated by ',':
	//   F:k:CODE:DOWN   an ADB key (hex code) down (1) or up (0)
	//   F:m:X:Y:B       the mouse at canvas (X, Y), button B
	//   F:doc           an Ensoniq oscillator started, running, interrupting at each wrap
	//   F:p:BANK:ADDR:V a byte poked (hex)
	//   F:j:X:Y:B       joystick 0 (paddles 0-1023, buttons)
	// GSHOST_TYPE=FRAME:TEXT -- typed from that frame (clemv_type: | is RETURN)
	if (getenv("GSHOST_TYPE")) {
		const char * t = getenv("GSHOST_TYPE");
		const char * colon = strchr(t, ':');
		if (colon) clemv_type(colon + 1, (unsigned)atoi(t));
	}
	const int nohash = getenv("GSHOST_NOHASH") != NULL;
	const int pichash = getenv("GSHOST_PICHASH") != NULL;
	static char input[4096];
	snprintf(input, sizeof input, "%s", getenv("GSHOST_INPUT") ? getenv("GSHOST_INPUT") : "");
	for (int i = 0; i < frames; i++) {
		for (char * item = input; *item; ) {
			char * end = strchr(item, ',');
			char one[128];
			snprintf(one, sizeof one, "%.*s", end ? (int)(end - item) : (int)strlen(item), item);
			item = end ? end + 1 : item + strlen(item);
			int f = atoi(one);
			if (f != i) continue;
			char * c = strchr(one, ':');
			if (!c) continue;
			unsigned a = 0, b = 0, d = 0;
			if (c[1] == 'k' && sscanf(c + 3, "%x:%u", &a, &b) == 2) clemv_key(a, (int)b, 0);
			else if (c[1] == 'm' && sscanf(c + 3, "%u:%u:%u", &a, &b, &d) == 3) clemv_mouse((int)a, (int)b, (int)d);
			else if (c[1] == 'j' && sscanf(c + 3, "%u:%u:%u", &a, &b, &d) == 3) clemv_paddle((int)a, (int)b, d);
			else if (c[1] == 'p' && sscanf(c + 3, "%x:%x:%x", &a, &b, &d) == 3) clemv_poke(a, b, d);
			else if (!strcmp(c + 1, "doc")) {
				// the wave RAM: 256 bytes of 0x80 (0 would halt it), auto-increment
				clemv_poke(0xe0, 0xc03c, 0x60); clemv_poke(0xe0, 0xc03e, 0); clemv_poke(0xe0, 0xc03f, 0);
				for (int k = 0; k < 256; k++) clemv_poke(0xe0, 0xc03d, 0x80 + (k & 0x3f));
				// oscillator 0: frequency, volume, table at 0 (256 bytes), free-run with IE
				static const unsigned regs[][2] = { {0x00, 0x80}, {0x20, 0x02}, {0x40, 0xff}, {0x80, 0x00},
					{0xc0, 0x00}, {0xe1, 0x02}, {0xa0, 0x08} };
				clemv_poke(0xe0, 0xc03c, 0x0f);
				for (unsigned k = 0; k < sizeof regs / sizeof regs[0]; k++) {
					clemv_poke(0xe0, 0xc03e, regs[k][0]);
					clemv_poke(0xe0, 0xc03d, regs[k][1]);
				}
			}
		}
		clemv_frame();
		// GSHOST_NOHASH: no per-frame hashes (for profiling the machine alone)
		if (txt && !nohash) fprintf(txt, "%d %08x %08x %u\n", i, clemv_state_hash(), clemv_audio_hash(), clemv_steps());
		s_canvas = s_canvases[i % 3];
		clemv_draw(s_canvas, CLEMV_STRIDE, 0, (unsigned)i);
		// GSHOST_PICHASH: a column more, the picture's hash (canvas, palette, text)
		if (txt && pichash) {
			uint32_t h = 2166136261u;
			const uint32_t * w = (const uint32_t *)s_canvas;
			for (unsigned k = 0; k < sizeof s_canvases[0] / 4; k++) h = (h ^ w[k]) * 16777619u;
			w = (const uint32_t *)s_text;
			for (unsigned k = 0; k < sizeof s_text / 4; k++) h = (h ^ w[k]) * 16777619u;
			for (unsigned k = 0; k < sizeof s_pals / 4; k++) h = (h ^ s_pals[k]) * 16777619u;
			fprintf(txt, "pic %d %08x\n", i, h);
		}
		if (snap && i % snap == snap - 1) {
			char name[1100];
			snprintf(name, sizeof name, "%s-%05d.ppm", out, i + 1);
			write_ppm(name);
		}
	}
	if (txt) fclose(txt);
	snprintf(path, sizeof path, "%s.ppm", out);
	write_ppm(path);
	static char text[24][41];
	clemv_text40(text);
	for (int r = 0; r < 24; r++) printf("|%s|\n", text[r]);
	return 0;
}
