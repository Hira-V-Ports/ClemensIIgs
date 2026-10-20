// clemens -- Clemens.app ("Clemens"): Samir Sinha's Clemens, an Apple IIgs
// (ROM 3) with 4 MiB, two 3.5" and two 5.25" drives, in a window.
//
//   Clemens                      the IIgs with no disk: its "Check startup device"
//   Clemens System.2mg           an 800K disk in 3.5" drive 1 (slot 5), booted
//   Clemens prodos.po            a 140K disk in 5.25" drive 1 (slot 6)
//   Clemens A.2mg B.po           ...one in each, as their sizes say
//   Clemens dos33 +RUN HELLO|    ...everything after the + typed 25 s in, | a RETURN
//   ... --1x, --2x               the 640 x 400 picture once or twice as big (1x if
//                                  not given), cut to what the screen holds
//   ... --blend-640              Super Hi-Res 640 mode blended, as a monitor showed
//                                  it (the setting blend640, below)
//
// THE CORE is Clemens's (Clemens/clemens/, Clemens/README.hira-v.md), the
// machine around it hirav/glue.c, its picture hirav/picture.c, and the C
// library it calls hirav/compat.c; this file is the frontend, reaching the
// machine through hirav/clemv_api.h.
//
// DISKS are a path, or a bare name in each `disks` folder of the settings in
// turn: .2mg .po .woz (800K: a 3.5" disk; 140K: a 5.25" one), .dsk .do (a
// 5.25" one). Each is read whole, and not written back yet.
//
// THE ROMS. The IIgs needs ROM 3, banks $FC-$FF as one 256 KiB file
// (gs_rom_3.rom: the FC-FD chip's 128K, then the FE-FF chip's), and the
// character set: the enhanced //e's video ROM (Apple2e_Enhanced_Video.rom,
// 4 KiB). Apple's, and not free to give away: put them in a `roms` folder.
//
// THE SETTINGS, /sd/config/Clemens/app.cfg over app.base.cfg (ucfg):
//
//   roms = /sd/roms/iigs/        where the ROMs are; one line a folder, in order
//   disks = /sd/iigs/            where a bare disk name is looked for; likewise
//   ram = 4096                   the IIgs's memory in KiB (1024-8192, in 64s)
//
// THE CLOCK. The IIgs makes 59.92 frames a second; here one a display frame
// (60.000: 0.13% fast). Its sound, 801 samples a frame at 48 kHz, goes out
// 800 a display frame, a surplus sample dropped now and then. The window asks
// for WM_EV_FRAME, one a display frame: the display is the clock.
//
// THE PICTURE is 640 x 400: a canvas of 640 x 200 4-bit palette indices,
// each row its own 16 colours (WM_INDEXED4: Super Hi-Res's lines each the
// palette its SCB names), magnified 1 x 2 -- the window manager shows each row
// twice, the CPU draws it once (hirav/clemv_api.h's CLEMV_H, CLEMV_SHOWN_H).
// Text is a 1-bit text layer of 24 lines over it, the IIgs's text colours each
// line's palette (hirav/picture.c).
//
// THE KEYBOARD is the IIgs's ADB keyboard, key for key (Apple's key codes):
//
//   left Alt       Open Apple (Command)      right Alt, Windows   Option
//   F12            RESET (Ctrl+F12 Control-Reset, Ctrl+Alt+F12 a restart)
//   Caps Lock      Caps Lock                 Pause                pause
//
// THE MOUSE is the IIgs's: its own cursor follows the pointer.
//
// Every 10 s it says what a display frame's emulation took; on closing, what
// it measured.
#include "libu.hpp"
#include "magnify.hpp"
#include "ucfg.hpp"
#include "hirav/clemv_api.h"
#include "ui/fit.hpp"

using namespace u;

HIRAV_STACK(65536);
// The machine (4 MiB of RAM by default, the Mega II's banks, Clemens's own
// state), the drives' nibble buffers (about 1.7 MiB with every drive used),
// the ROM, a disk image while it is read.
HIRAV_HEAP(16777216);

extern "C" char __image_start[];          // user/dyn.ld: where the loader put this image
namespace {

using i16 = int16_t;

constexpr u32 kBuffers = 3;
constexpr u32 kLead = 3;                  // frames of sound ahead of the mixer, put there at open
constexpr u32 kLow = 1, kHigh = 5;        // the guard: past these, a frame more or less
constexpr u32 kCatchUpMax = 4;            // display frames run at one wake, at most
constexpr u32 kRing = 4096;               // samples (mono): over 5 frames
constexpr u32 kPath = 256;
constexpr u32 kReportFrames = 600;        // the periodic line: every 10 s
constexpr u32 kExt = 0x100;               // keys.hpp: the E0 page of a Set-2 code
constexpr u32 kImageMax = 1u << 20;       // a disk image read whole: 800K and a .2mg's header

struct alignas(16) AudioBuf {
    usys::AudioRing h;
    i16 s[kRing];
};

AudioBuf* g_abuf = nullptr;
i32       g_stream = -1;
u32       g_per = 0;
i16       g_samples[2048];

// The window. The picture is drawn into the canvas at (g_ox, g_oy) when the
// canvas holds it all; otherwise into g_off, and the part that fits copied.
i32  g_win = -1;
u8*  g_canvas = nullptr;
u32  g_stride = 0;
u32  g_mag = 1;                           // the picture's scale (1..2): magnified g_mag x 2 * g_mag
u32  g_cw = 0, g_ch = 0;
u32  g_canvas_id = 0;
i32  g_ox = 0, g_oy = 0;
u8*  g_off = nullptr;
i32  g_shown = -1;
u32  g_queue[kBuffers] = {};
u32  g_queued = 0;
u8*  g_charrom = nullptr;

// State.
bool g_paused = false;
bool g_quit = false;

// Measured.
u32 g_frames = 0, g_pictures = 0, g_drops = 0, g_extra = 0, g_skipped = 0, g_late = 0;
u64 g_emu_us = 0, g_draw_us = 0, g_span_us = 0;
u32 g_emu_max = 0;

void say(const char* s) { Line().s("clemens: ").s(s).out(); }

// ---------------------------------------------------------------------------
//  The picture
// ---------------------------------------------------------------------------
bool direct() { return g_cw >= CLEMV_W && g_ch >= CLEMV_H; }

// The text layer, where the picture's text goes in the client. A new one each
// time the picture moves (a resize): picture.c then redraws every line.
bool make_text() {
    usys::WmText t{};
    // in the client area's coordinates: the picture's, g_mag to a pixel (the
    // text layer itself is not magnified: at 2x its lines are half size)
    constexpr i32 kRows = CLEMV_SHOWN_H / CLEMV_H;
    t.x = int16_t((g_ox + CLEMV_TEXT_X) * i32(g_mag)); t.y = int16_t((g_oy * kRows + CLEMV_TEXT_Y) * i32(g_mag));
    t.w = CLEMV_TEXT_W; t.line_h = CLEMV_TEXT_H; t.lines = CLEMV_TEXT_LINES; t.bpp = 1;
    if (wm_text(g_win, &t) < 0) { say("no text layer"); return false; }
    clemv_picture_setup(reinterpret_cast<u8*>(uintptr_t(t.bits)), t.stride, t.line_bytes,
                        reinterpret_cast<u32*>(uintptr_t(t.pals)), g_charrom);
    return true;
}

void layout() {
    g_ox = direct() ? i32(g_cw - CLEMV_W) / 2 & ~3 : 0;
    g_oy = direct() ? i32(g_ch - CLEMV_H) / 2 : 0;
    if (!direct() && !g_off) g_off = static_cast<u8*>(malloc(CLEMV_STRIDE * CLEMV_H));
    // every buffer black: the space around the picture stays so
    for (u32 b = 0; b < kBuffers; ++b) memset(g_canvas + b * g_stride * g_ch, 0, g_stride * g_ch);
    make_text();
}

bool busy(u32 b) {
    if (i32(b) == g_shown) return true;
    for (u32 i = 0; i < g_queued; ++i) if (g_queue[i] == b) return true;
    return false;
}

u32 free_buffer() {
    if (g_queued >= kBuffers - 1) return kBuffers;
    u32 b = 0;
    while (b < kBuffers && busy(b)) ++b;
    return b;
}

void on_shown(u32 b) {
    u32 k = 0;
    while (k < g_queued && g_queue[k] != b) ++k;
    if (k == g_queued) return;
    for (u32 j = k + 1; j < g_queued; ++j) g_queue[j - k - 1] = g_queue[j];
    g_queued -= k + 1;
    g_shown = i32(b);
}

void present(u32 b) {
    if (wm_present(g_win, b, g_canvas_id) < 0) { ++g_drops; return; }
    g_queue[g_queued++] = b;
}

void picture() {
    ++g_pictures;
    const u32 b = free_buffer();
    if (b == kBuffers) { ++g_drops; return; }
    u8* base = g_canvas + b * g_stride * g_ch;
    if (direct()) {
        clemv_draw(base + u32(g_oy) * g_stride, g_stride, u32(g_ox), b);
    } else {
        // one off-screen picture (picture.c's buffer 0), its top left copied:
        // each row's palette and the pixels that fit
        clemv_draw(g_off, CLEMV_STRIDE, 0, 0);
        const u32 bytes = CLEMV_ROW_PALETTE + ((g_cw < CLEMV_W ? g_cw : CLEMV_W) + 1u) / 2u;
        for (u32 y = 0; y < g_ch && y < CLEMV_H; ++y)
            memcpy(base + y * g_stride, g_off + y * CLEMV_STRIDE, bytes);
    }
    present(b);
}

// ---------------------------------------------------------------------------
//  The sound
// ---------------------------------------------------------------------------
void sound_out(u32 n, const i16* from) {
    usys::AudioRing& h = g_abuf->h;
    const u32 room = audio_space(&h, kRing);
    if (n > room) n = room;
    const u32 w = h.write;
    for (u32 i = 0; i < n; ++i) g_abuf->s[(w + i) % kRing] = from ? from[i] : i16(0);
    __atomic_store_n(&h.write, w + n, __ATOMIC_RELEASE);
}

// ---------------------------------------------------------------------------
//  One display frame
// ---------------------------------------------------------------------------
void run_frame() {
    const Clock t0 = clock();
    clemv_frame();
    const Clock t1 = clock();
    picture();
    clemv_sound(g_samples, g_per);
    sound_out(g_per, g_samples);
    ++g_frames;
    const u32 e = us_between(t0, clock());
    g_emu_us += e; g_span_us += e;
    g_draw_us += us_between(t1, clock());
    if (e > g_emu_max) g_emu_max = e;
    if (g_frames % kReportFrames == 0) {
        static u32 span_late = 0;
        Line().s("clemens: ").d(g_frames).s(" frames: emulation ").d(u32(g_span_us / kReportFrames))
              .s(" us a frame of 16667, ").d(g_late - span_late).s(" display frames missed").out();
        g_span_us = 0; span_late = g_late;
    }
}

// ---------------------------------------------------------------------------
//  Keys: Set-2 codes (the E0 page at kExt) to the ADB keyboard's
// ---------------------------------------------------------------------------
constexpr u8 kNone = 0xFF;
u8 adb_code(u32 code) {
    switch (code) {
    // letters
    case 0x1C: return 0x00; case 0x32: return 0x0B; case 0x21: return 0x08; case 0x23: return 0x02;
    case 0x24: return 0x0E; case 0x2B: return 0x03; case 0x34: return 0x05; case 0x33: return 0x04;
    case 0x43: return 0x22; case 0x3B: return 0x26; case 0x42: return 0x28; case 0x4B: return 0x25;
    case 0x3A: return 0x2E; case 0x31: return 0x2D; case 0x44: return 0x1F; case 0x4D: return 0x23;
    case 0x15: return 0x0C; case 0x2D: return 0x0F; case 0x1B: return 0x01; case 0x2C: return 0x10;
    case 0x3C: return 0x20; case 0x2A: return 0x09; case 0x1D: return 0x0D; case 0x22: return 0x07;
    case 0x35: return 0x11; case 0x1A: return 0x06;
    // digits
    case 0x16: return 0x12; case 0x1E: return 0x13; case 0x26: return 0x14; case 0x25: return 0x15;
    case 0x2E: return 0x17; case 0x36: return 0x16; case 0x3D: return 0x1A; case 0x3E: return 0x1C;
    case 0x46: return 0x19; case 0x45: return 0x1D;
    // punctuation
    case 0x0E: return 0x32; case 0x4E: return 0x1B; case 0x55: return 0x18; case 0x54: return 0x21;
    case 0x5B: return 0x1E; case 0x5D: return 0x2A; case 0x4C: return 0x29; case 0x52: return 0x27;
    case 0x41: return 0x2B; case 0x49: return 0x2F; case 0x4A: return 0x2C;
    // the rest of the main block
    case 0x29: return 0x31;                     // space
    case 0x0D: return 0x30;                     // tab
    case 0x5A: return 0x24;                     // return
    case 0x66: return 0x33;                     // backspace: delete
    case 0x76: return 0x35;                     // escape
    case 0x58: return 0x39;                     // caps lock
    case 0x12: return 0x38; case 0x59: return 0x7B;              // shifts
    case 0x14: return 0x36; case kExt | 0x14: return 0x7D;       // controls
    case 0x11: return 0x37;                     // left Alt: Open Apple
    case kExt | 0x11: case kExt | 0x1F: case kExt | 0x27: return 0x3A;   // right Alt, Windows: Option
    // function keys (F12 is RESET)
    case 0x05: return 0x7A; case 0x06: return 0x78; case 0x04: return 0x63; case 0x0C: return 0x76;
    case 0x03: return 0x60; case 0x0B: return 0x61; case 0x83: return 0x62; case 0x0A: return 0x64;
    case 0x01: return 0x65; case 0x09: return 0x6D; case 0x78: return 0x67; case 0x07: return 0x7F;
    // arrows and the block above them
    case kExt | 0x75: return 0x3E; case kExt | 0x72: return 0x3D;
    case kExt | 0x6B: return 0x3B; case kExt | 0x74: return 0x3C;
    case kExt | 0x70: return 0x72; case kExt | 0x6C: return 0x73; case kExt | 0x7D: return 0x74;
    case kExt | 0x71: return 0x75; case kExt | 0x69: return 0x77; case kExt | 0x7A: return 0x79;
    // the keypad
    case 0x70: return 0x52; case 0x69: return 0x53; case 0x72: return 0x54; case 0x7A: return 0x55;
    case 0x6B: return 0x56; case 0x73: return 0x57; case 0x74: return 0x58; case 0x6C: return 0x59;
    case 0x75: return 0x5B; case 0x7D: return 0x5C; case 0x71: return 0x41; case 0x79: return 0x45;
    case 0x7B: return 0x4E; case 0x7C: return 0x43; case kExt | 0x4A: return 0x4B;
    case kExt | 0x5A: return 0x4C; case 0x77: return 0x47;
    }
    return kNone;
}

bool g_down[128] = {};                     // ADB keys held: let go when the focus goes

void key(const usys::WmEvent& e) {
    using namespace usys;
    const bool down = e.y & KEY_PRESSED;
    if (e.x == KEY_PAUSE) {
        if (down && !(e.y & KEY_REPEAT)) { g_paused = !g_paused; say(g_paused ? "paused" : "running"); }
        return;
    }
    const u8 adb = adb_code(e.a & 0x1FFu);
    if (adb == kNone) return;
    if (down && (e.y & KEY_REPEAT)) return;  // the IIgs repeats keys itself
    if (down == g_down[adb]) return;
    g_down[adb] = down;
    clemv_key(adb, down, (e.y & MOD_CAPS) != 0);
}

void release_all() {
    for (u32 k = 0; k < 128; ++k) if (g_down[k]) { g_down[k] = false; clemv_key(k, 0, 0); }
}

void pointer(const usys::WmEvent& e) {
    // the client area's coordinates to the picture's: g_mag to a picture
    // pixel, and the picture's rows CLEMV_SHOWN_H / CLEMV_H to a canvas row
    constexpr i32 kRows = CLEMV_SHOWN_H / CLEMV_H;
    clemv_mouse(e.x / i32(g_mag) - g_ox, e.y / i32(g_mag) - g_oy * kRows, int(e.a & 1u));
}

void resized(const usys::WmEvent& e) {
    g_canvas = reinterpret_cast<u8*>(uintptr_t(e.a));
    g_canvas_id = e.a;
    g_stride = e.b & ~usys::WM_RESIZE_DONE;
    g_cw = u32(e.x); g_ch = u32(e.y);
    layout();
    g_queued = 0; g_shown = -1;
}

u32  g_due = 0;
bool g_ticked = false;
u16  g_fc = 0;
void tick(u16 fc) {
    g_due += g_ticked ? u16(fc - g_fc) : 1u;
    g_fc = fc; g_ticked = true;
}

void events(bool block) {
    usys::WmEvent ev[16];
    for (u32 flags = block ? usys::WM_WAIT_BLOCK : 0u;; flags = 0) {
        const i32 n = wm_wait(ev, 16, flags);
        if (n <= 0) return;
        for (i32 i = 0; i < n; ++i) {
            const usys::WmEvent& e = ev[i];
            switch (e.type) {
            case usys::WM_EV_KEY:   key(e); break;
            case usys::WM_EV_MOVE: case usys::WM_EV_DOWN: case usys::WM_EV_UP: pointer(e); break;
            case usys::WM_EV_SHOWN: on_shown(u32(e.x)); break;
            case usys::WM_EV_FRAME: tick(u16(e.x)); break;
            case usys::WM_EV_RESIZED: resized(e); break;
            case usys::WM_EV_CLOSE: g_quit = true; break;
            case usys::WM_EV_FOCUS: if (!e.a) release_all(); break;
            case usys::WM_EV_LOST:  release_all(); break;
            }
        }
        if (n < 16) return;
    }
}

// ---------------------------------------------------------------------------
//  Files
// ---------------------------------------------------------------------------
u8* slurp(const char* path, u32* size, u32 max) {
    const i32 fd = open(ustr(path), usys::OPEN_RDONLY);
    if (fd < 0) return nullptr;
    const i64 n = lseek(fd, 0, usys::WHENCE_END);
    u8* data = nullptr;
    if (n > 0 && n <= i64(max) && lseek(fd, 0, usys::WHENCE_SET) == 0) {
        data = static_cast<u8*>(malloc(u32(n)));
        if (data && read(fd, data, u32(n)) != i32(n)) { free(data); data = nullptr; }
    }
    close(fd);
    *size = data ? u32(n) : 0u;
    return data;
}

bool exists(const char* path) { usys::Stat st{}; return stat(ustr(path), &st) == 0; }
bool has_slash(const char* s) { for (; *s; ++s) if (*s == '/') return true; return false; }
void cat(char* d, u32 cap, const char* a, const char* b = "", const char* c = "") {
    u32 n = 0;
    for (const char* s : { a, b, c }) while (*s && n + 1 < cap) d[n++] = *s++;
    d[n] = 0;
}
void join(char* d, u32 cap, const char* dir, const char* name, const char* ext = "") {
    const u32 n = u::strlen(dir);
    cat(d, cap, dir, n && dir[n - 1] == '/' ? "" : "/", name);
    cat(d + u::strlen(d), cap - u::strlen(d), ext);
}

ucfg::Cfg g_config;                         // /sd/config/Clemens/app[.base].cfg

template <class F> void each_folder(const char* key, const char* d1, const char* d2, F&& look) {
    if (g_config.each(key, [&](const char* dir, u32) { look(dir); }) == 0) { look(d1); look(d2); }
}

// A ROM by one of its names, `size` bytes: in the `roms` folders, then the
// //e's (the character set is the enhanced //e's video ROM).
u8* load_rom(const char* const* names, u32 size, const char* what) {
    u8* found = nullptr;
    auto look = [&](const char* dir) {
        for (const char* const* n = names; *n && !found; ++n) {
            char path[kPath];
            join(path, kPath, dir, *n);
            u32 got = 0;
            u8* d = slurp(path, &got, size);
            if (d && got == size) found = d;
            else free(d);
        }
    };
    each_folder("roms", "/sd/roms/iigs/", "/net/roms/iigs/", look);
    if (!found) { look("/sd/roms/apple2/"); look("/net/roms/apple2/"); }
    if (!found) Line().s("clemens: no ").s(what).s(" ROM (").s(names[0]).s(", ").d(size).s(" bytes) in the settings' roms folders").out();
    return found;
}

// What `arg` names: a path as given, or a bare name (NAME, or NAME with an
// image's extension) in each `disks` folder in turn. Its path into `path`.
bool find(const char* arg, char* path) {
    if (has_slash(arg)) { cat(path, kPath, arg); return exists(path); }
    bool found = false;
    each_folder("disks", "/sd/iigs/", "/net/iigs/", [&](const char* dir) {
        if (found) return;
        for (const char* ext : { "", ".2mg", ".po", ".woz", ".dsk", ".do", ".2MG", ".PO", ".WOZ", ".DSK" }) {
            join(path, kPath, dir, arg, ext);
            if (exists(path)) { found = true; return; }
        }
    });
    if (!found) { cat(path, kPath, arg); found = exists(path); }
    return found;
}

// A disk into the drive its size says: 3.5" (over 140K) or 5.25", the first
// of the two that is empty. 0 if it went in.
int insert(const char* path, u32* used) {
    u32 size = 0;
    u8* image = slurp(path, &size, kImageMax);
    if (!image) { Line().s("clemens: ").s(path).s(": not read (1 MiB at most)").out(); return 1; }
    const char* ext = "";
    for (const char* s = path; *s; ++s) if (*s == '.') ext = s + 1;
    // a .woz says which itself, in its INFO chunk (byte 21: 1 5.25", 2 3.5")
    bool big = size > 143360 + 64;
    if ((ext[0] == 'w' || ext[0] == 'W') && size > 21) big = image[21] == 2;
    const u32 first = big ? 0u : 2u;         // kClemensDrive_3_5_D1, kClemensDrive_5_25_D1
    const u32 drive = *used >> first & 1u ? first + 1 : first;
    int r = 1;
    if (*used >> drive & 1u) Line().s("clemens: ").s(path).s(": both drives are full").out();
    else if (clemv_insert(int(drive), image, size, ext)) Line().s("clemens: ").s(path).s(" could not be loaded").out();
    else {
        *used |= 1u << drive;
        Line().s("clemens: ").s(path).s(big ? " in 3.5\" drive " : " in 5.25\" drive ").d(drive - first + 1).out();
        r = 0;
    }
    free(image);
    return r;
}

// ---------------------------------------------------------------------------
//  Setting up
// ---------------------------------------------------------------------------
bool open_window(const char* title, const ucfg::State& state, const Args& args) {
    usys::WmCreate req{};
    usys::WmGeometry geo{};
    const bool have_geo = wm_geometry(-1, &geo) == 0;
    // 1x (640 x 400 is already the IIgs's picture, lines doubled) unless
    // --1x or --2x, cut to what the screen holds (user/magnify.hpp); bigger
    // is no use (3x is 1920 x 1200). The canvas's rows are shown 2 * g_mag times.
    constexpr u32 kRows = CLEMV_SHOWN_H / CLEMV_H;
    g_mag = magnify::choose(args, CLEMV_W, CLEMV_SHOWN_H, 1, have_geo ? &geo : nullptr);
    if (g_mag > 2) g_mag = 2;
    req.w = CLEMV_W; req.h = CLEMV_H;
    req.bg = 0xFF000000u;
    req.flags = usys::WM_INDEXED4 | usys::WM_FRAME_EVENTS | magnify::flag(g_mag, g_mag * kRows);
    req.buffers = kBuffers;
    if (have_geo) {
        ui::fit::Place p{-1, -1, i32(CLEMV_W * g_mag), i32(CLEMV_SHOWN_H * g_mag)};   // the window: magnified
        state.get("main.x", p.x); state.get("main.y", p.y);
        if (p.x < 0 && p.y < 0) {
            p.x = (geo.screen_w - (p.w + geo.left + geo.right)) / 2;
            p.y = (geo.screen_h - (p.h + geo.top + geo.bottom)) / 2;
        }
        p = ui::fit::window(p, ui::fit::Screen{geo.screen_w, geo.screen_h, geo.left, geo.top, geo.right, geo.bottom});
        req.x = p.x; req.y = p.y;                                    // the canvas stays CLEMV_W x CLEMV_H
    } else {
        req.flags |= usys::WM_PLACE_AUTO;
    }
    g_win = wm_create(&req);
    if (g_win < 0) { Line().s("clemens: no window: ").d(g_win).out(); return false; }
    g_canvas = reinterpret_cast<u8*>(uintptr_t(req.canvas));
    g_stride = req.stride;
    g_cw = req.w; g_ch = req.h;
    wm_title(g_win, ustr(title));
    layout();
    present(0);
    return true;
}

bool open_sound() {
    g_abuf = static_cast<AudioBuf*>(aligned_alloc(16, sizeof(AudioBuf)));
    if (!g_abuf) return false;
    g_abuf->h = usys::AudioRing{};
    usys::AudioOpen ao{};
    ao.ring = u32(uintptr_t(g_abuf));
    ao.samples = kRing;
    ao.channels = 1;
    ao.volume = usys::AUDIO_UNITY;
    ao.pan = 0;
    g_stream = audio_open(&ao);
    g_per = ao.per_frame;
    if (g_stream < 0) { Line().s("clemens: no sound: ").d(g_stream).out(); return false; }
    if (g_per != 800) Line().s("clemens: the mixer takes ").d(g_per).s(" samples a frame, not 800").out();
    if (g_per > sizeof g_samples / sizeof g_samples[0]) g_per = sizeof g_samples / sizeof g_samples[0];
    return true;
}

void report(u32 underruns) {
    const u32 frames = g_frames ? g_frames : 1u;
    Line().s("clemens: ").d(g_frames).s(" display frames, ").d(g_pictures).s(" pictures, ").d(g_drops)
          .s(" dropped, ").d(underruns).s(" audio underruns").out();
    Line().s("clemens: pacing: ").d(g_extra).s(" frames added, ").d(g_skipped).s(" let go (the ring's guard), ")
          .d(g_late).s(" display frames missed").out();
    Line().s("clemens: emulation ").d(u32(g_emu_us / frames)).s(" us a display frame (max ").d(g_emu_max)
          .s("), of it the picture ").d(u32(g_draw_us / frames)).out();
}

}  // namespace

int umain(const Args& args) {
    g_config = ucfg::load_cfg(args);
    ucfg::State* state = new ucfg::State(args);

    static const char* const rom_names[] = { "gs_rom_3.rom", "APPLE2GS.ROM2", nullptr };
    static const char* const char_names[] = { "Apple2e_Enhanced_Video.rom", nullptr };
    u8* rom = load_rom(rom_names, 262144, "IIgs ROM 3");
    g_charrom = load_rom(char_names, 4096, "character set");
    if (!rom || !g_charrom) return 1;

    char verbose[8] = "no";
    g_config.get("verbose", verbose, sizeof verbose);
    u32 ram = 4096;
    char ram_s[12] = {};
    if (g_config.get("ram", ram_s, sizeof ram_s)) {
        ram = 0;
        for (const char* s = ram_s; *s >= '0' && *s <= '9'; ++s) ram = ram * 10 + u32(*s - '0');
    }
    // the ROM stays: the machine reads it where it is
    if (clemv_init(rom, ram, say, verbose[0] == 'y')) return 1;

    // 640 mode blended: the setting, or --blend-640
    char blend[8] = "no";
    g_config.get("blend640", blend, sizeof blend);
    bool blended = blend[0] == 'y';

    char title[usys::kTitleMax] = "Clemens";
    u32 used = 0;
    bool named = false;
    for (u32 a = 1; a < args.count(); ++a) {
        if (magnify::is_option(args[a])) continue;             // open_window's
        if ("--blend-640" == args[a]) { blended = true; continue; }
        char arg[kPath] = {}, path[kPath];
        args[a].copy_to(arg, kPath - 1);
        if (arg[0] == '+') {
            // typed 25 s in (1500 frames: a 5.25" disk has booted): this word
            // and every one after it, with the spaces the shell took out
            static char text[256];
            u32 n = 0;
            for (u32 b = a; b < args.count(); ++b) {
                char word[kPath] = {};
                args[b].copy_to(word, kPath - 1);
                if (b > a && n + 1 < sizeof text) text[n++] = ' ';
                for (const char* t = word + (b == a ? 1 : 0); *t && n + 1 < sizeof text; ++t) text[n++] = *t;
            }
            text[n] = 0;
            clemv_type(text, 1500);
            break;
        }
        if (!find(arg, path)) { Line().s("clemens: no such disk: ").s(arg).out(); return 1; }
        if (insert(path, &used)) return 1;
        if (!named) {                                   // the first disk names the window
            named = true;
            // "Clemens - System" for System.2mg (the file's name, without folder
            // or extension); just "Clemens" with no disk.
            const char* name = path;
            for (const char* s = path; *s; ++s) if (*s == '/') name = s + 1;
            u32 end = u::strlen(name);
            for (u32 k = end; k-- > 0;) if (name[k] == '.') { end = k; break; }
            u32 t = u::strlen(title);
            for (const char* s = " - "; *s && t + 1 < sizeof title; ++s) title[t++] = *s;
            for (u32 k = 0; k < end && t + 1 < sizeof title; ++k) title[t++] = name[k];
            title[t] = 0;
        }
    }
    Line().s("clemens: image at ").x(u32(uintptr_t(__image_start))).out();
    clemv_blend640(blended ? 1 : 0);
    if (blended) say("640 mode blended");

    if (!open_window(title, *state, args)) return 1;
    if (!open_sound()) { wm_destroy(g_win); return 1; }

    usys::AudioRing& h = g_abuf->h;
    sound_out(kLead * g_per, nullptr);
    while (!g_quit) {
        events(true);
        if (g_due > kCatchUpMax) { g_late += g_due - kCatchUpMax; g_due = kCatchUpMax; }
        audio_space(&h, kRing);
        const u32 ahead = h.write - __atomic_load_n(&h.read, __ATOMIC_ACQUIRE);
        if (g_due && ahead > kHigh * g_per) { --g_due; ++g_skipped; }
        else if (ahead < kLow * g_per) { ++g_due; ++g_extra; }
        for (; g_due && !g_quit; --g_due) {
            if (g_paused) { sound_out(g_per, nullptr); continue; }
            run_frame();
        }
    }

    // The sound first (QuickNES's lesson: shutdown work with it open underruns)
    const u32 underruns = g_abuf->h.underruns;
    audio_close(g_stream);
    usys::WmGeometry geo{};
    if (wm_geometry(g_win, &geo) == 0) {
        state->set("main.x", geo.x); state->set("main.y", geo.y);
        state->save();
    }
    report(underruns);
    wm_destroy(g_win);
    return 0;
}
