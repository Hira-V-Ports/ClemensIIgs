// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// clemens -- ClemensIIgs.app ("Clemens IIgs"): Samir Sinha's Clemens, an Apple IIgs
// (ROM 3) with 4 MiB, two 3.5" and two 5.25" drives, in a window.
//
//   ClemensIIgs                  the IIgs with no disk: its "Check startup device"
//   ClemensIIgs System.2mg       an 800K disk in 3.5" drive 1 (slot 5), booted
//   ClemensIIgs prodos.po        a 140K disk in 5.25" drive 1 (slot 6)
//   ClemensIIgs A.2mg B.po       ...one in each, as their sizes say
//   ClemensIIgs dos33 +RUN HELLO|  ...everything after the + typed 25 s in, | a RETURN
//   ... --size=WxH, --size=I:O   open the 640 x 400 picture at that size, not the
//                                  last one (--size=auto: the biggest whole size that fits); picture.hpp
//   ... --blend-640              Super Hi-Res 640 mode softened, as a monitor showed
//                                  it ([1/4, 1/2, 1/4]; the setting blend640, below)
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
// THE SETTINGS, /local/disks/sys/config/ClemensIIgs/app.cfg over app.base.cfg (ucfg):
//
//   roms = /local/disks/sys/data/roms/iigs/     where the ROMs are; one line a folder, in order
//                                               unset: roms/iigs/ in each data folder (SYS_DIR)
//   disks = /local/disks/sys/data/assets/iigs/  where a bare disk name is looked for; likewise
//                                               unset: assets/iigs/ in each data folder (SYS_DIR)
//   ram = 4096                                  the IIgs's memory in KiB (1024-8192, in 64s)
//
// THE CLOCK. The IIgs makes 59.92 frames a second; here one a display frame
// (60.000: 0.13% fast). Its sound, 801 samples a frame at 48 kHz, goes out
// 800 a display frame, a surplus sample dropped now and then. The window asks
// for WM_EV_FRAME, one a display frame: the display is the clock.
//
// THE PICTURE is 640 x 400: a canvas view of 640 x 200 4-bit palette indices,
// each row its own 16 colours (WM_INDEXED4: Super Hi-Res's lines each the
// palette its SCB names; --blend-640 8-bit ones, WM_INDEXED8_ROWS, for the
// kernel's 256 colours a row), text and all (hirav/picture.c) -- the CPU draws a
// row once, the window manager draws the canvas at the window's size, box-
// filtered (apps/common/picture.hpp: any drag, the window shrunk round the
// picture on release; Ctrl+F11 / Ctrl+F12 the next whole size, 1/4 .. 4 times
// as wide as the screen holds). Super Hi-Res's 640 mode is the native width;
// 320 mode and the Apple II modes are drawn into it (hirav/clemv_api.h).
//
// THE KEYBOARD is the IIgs's ADB keyboard (Apple's key codes), two ways (the setting `keyboard`):
// positions (the default: key for key, the IIgs's key where the PC's is) or characters (what the
// PC's key types is what the IIgs gets, on its US layout: the IIgs's Shift pressed for a character
// that needs it, the PC's own not passed on; a key typing no such character goes by position).
//
//   right Alt, Windows   Option              Caps Lock      Caps Lock
//   Pause          pause                     (Ctrl+F11 / Ctrl+F12 size the picture)
//
// THE IIgs'S OWN KEYS AND ITS JOYSTICK are game controls (lib/libu/upadmap.hpp; docs/Gamepads.md
// "Clemens IIgs"): Open Apple, Option, Control, RESET (Ctrl+Shift+RESET Control-Reset, Ctrl+Open
// Apple+RESET a restart), and joystick 0 -- buttons 0 and 1, its four directions, its X and Y as
// axes -- bound in /local/disks/sys/config/ClemensIIgs/controls.cfg over controls.base.cfg (left Alt, right Alt,
// left Ctrl, F12; the joystick unbound: the IIgs has a keypad of its own). Ctrl+F2 opens the
// system's dialog for them. A key bound to one is the function's, not typed.
//
// THE MOUSE is the IIgs's: its own cursor follows the pointer.
//
// Every 10 s it says what a display frame's emulation took; on closing, what
// it measured.
#include "libu.hpp"
#include "audiostream.hpp"         // the sound: a planar stream (u::audio::Stream, docs/Audio-Graph.md §9)
#include "picture.hpp"
#include "ucfg.hpp"
#include "hirav/clemv_api.h"
#include "ui/fit.hpp"
#include "upadmap.hpp"                     // the game controls (lib/libu)

using namespace u;

HIRAV_STACK(65536);
// The machine (4 MiB of RAM by default, the Mega II's banks, Clemens's own
// state), the drives' nibble buffers (about 1.7 MiB with every drive used),
// the ROM, a disk image while it is read.
HIRAV_HEAP(16777216);

extern "C" char __image_start[];          // user/dyn.ld: where the loader put this image
namespace {

using i16 = int16_t;

constexpr u32 kBuffers = CLEMV_BUFFERS;    // on screen, taken, waiting, and one drawn: one always free
constexpr u32 kLead = 3;                  // frames of sound ahead of the mixer, put there at open
constexpr u32 kLow = 1, kHigh = 5;        // the guard: past these, a frame more or less
constexpr u32 kCatchUpMax = 4;            // display frames run at one wake, at most
constexpr u32 kRing = 4096;               // samples (mono): over 5 frames
constexpr u32 kPath = 256;
constexpr u32 kReportFrames = 600;        // the periodic line: every 10 s
constexpr u32 kImageMax = 1u << 20;       // a disk image read whole: 800K and a .2mg's header

constinit u::audio::Stream g_snd;   // the sound: mono, 16-bit, a planar stream
u32       g_per = 0;
i16       g_samples[2048];

// The window: the picture a canvas view of CLEMV_W x CLEMV_H (picture.hpp).
i32  g_win = -1;
u8*  g_canvas = nullptr;
u32  g_stride = 0;
usys::uaddr_t g_canvas_id = 0;            // the canvas view's texture: what a present names
picture::Window g_pic;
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
bool busy(u32 b) {
    if (i32(b) == g_shown) return true;
    for (u32 i = 0; i < g_queued; ++i) if (g_queue[i] == b) return true;
    return false;
}

u32 free_buffer() {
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

// Presented as the LATEST: it replaces a picture still waiting (never seen: that buffer is
// ours again, the picture counted dropped), so a frame late or a burst of them shows the
// newest picture, not one older -- the least latency.
i32 present_latest(u32 b) {
    const i32 dropped = wm_present(g_win, b | usys::WM_PRESENT_LATEST, g_canvas_id);
    if (dropped <= 0) return dropped;
    u32 k = 0;
    for (u32 j = 0; j < g_queued; ++j)
        if (!(u32(dropped) & (1u << g_queue[j]))) g_queue[k++] = g_queue[j];
    g_drops += g_queued - k;
    g_queued = k;
    return 0;
}

void present(u32 b) {
    if (present_latest(b) < 0) { ++g_drops; return; }
    g_queue[g_queued++] = b;
}

void picture() {
    ++g_pictures;
    const u32 b = free_buffer();
    if (b == kBuffers) { ++g_drops; return; }
    clemv_draw(g_canvas + b * g_stride * CLEMV_H, g_stride, 0, b);
    present(b);
}

// ---------------------------------------------------------------------------
//  The sound
// ---------------------------------------------------------------------------
void sound_out(u32 n, const i16* from) {
    usys::AudioRing& h = g_snd.header();
    const u32 room = audio_space(&h, kRing);
    if (n > room) n = room;
    const u32 w = h.write;
    int16_t* const plane = g_snd.s16(0);
    for (u32 i = 0; i < n; ++i) plane[(w + i) % kRing] = from ? from[i] : i16(0);
    __atomic_store_n(&h.write, w + n, __ATOMIC_RELEASE);
}

// ---------------------------------------------------------------------------
//  One display frame
// ---------------------------------------------------------------------------
void controls_frame();                     // (Keys, below)

void run_frame() {
    const Clock t0 = clock();
    controls_frame();                                  // the IIgs's keys pressed and let go, the joystick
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
//  Keys: by position (USB usages, usys::HID_KEY_*) to the ADB keyboard's
// ---------------------------------------------------------------------------
constexpr u8 kNone = 0xFF;
u8 adb_code(u32 code) {
    switch (code) {
    // letters
    case usys::HID_KEY_A: return 0x00; case usys::HID_KEY_B: return 0x0B; case usys::HID_KEY_C: return 0x08; case usys::HID_KEY_D: return 0x02;
    case usys::HID_KEY_E: return 0x0E; case usys::HID_KEY_F: return 0x03; case usys::HID_KEY_G: return 0x05; case usys::HID_KEY_H: return 0x04;
    case usys::HID_KEY_I: return 0x22; case usys::HID_KEY_J: return 0x26; case usys::HID_KEY_K: return 0x28; case usys::HID_KEY_L: return 0x25;
    case usys::HID_KEY_M: return 0x2E; case usys::HID_KEY_N: return 0x2D; case usys::HID_KEY_O: return 0x1F; case usys::HID_KEY_P: return 0x23;
    case usys::HID_KEY_Q: return 0x0C; case usys::HID_KEY_R: return 0x0F; case usys::HID_KEY_S: return 0x01; case usys::HID_KEY_T: return 0x10;
    case usys::HID_KEY_U: return 0x20; case usys::HID_KEY_V: return 0x09; case usys::HID_KEY_W: return 0x0D; case usys::HID_KEY_X: return 0x07;
    case usys::HID_KEY_Y: return 0x11; case usys::HID_KEY_Z: return 0x06;
    // digits
    case usys::HID_KEY_1: return 0x12; case usys::HID_KEY_2: return 0x13; case usys::HID_KEY_3: return 0x14; case usys::HID_KEY_4: return 0x15;
    case usys::HID_KEY_5: return 0x17; case usys::HID_KEY_6: return 0x16; case usys::HID_KEY_7: return 0x1A; case usys::HID_KEY_8: return 0x1C;
    case usys::HID_KEY_9: return 0x19; case usys::HID_KEY_0: return 0x1D;
    // punctuation
    case usys::HID_KEY_GRAVE: return 0x32; case usys::HID_KEY_MINUS: return 0x1B; case usys::HID_KEY_EQUALS: return 0x18; case usys::HID_KEY_LBRACKET: return 0x21;
    case usys::HID_KEY_RBRACKET: return 0x1E; case usys::HID_KEY_BACKSLASH: return 0x2A; case usys::HID_KEY_SEMICOLON: return 0x29; case usys::HID_KEY_APOSTROPHE: return 0x27;
    case usys::HID_KEY_COMMA: return 0x2B; case usys::HID_KEY_PERIOD: return 0x2F; case usys::HID_KEY_SLASH: return 0x2C;
    // the rest of the main block
    case usys::HID_KEY_SPACE: return 0x31;                     // space
    case usys::HID_KEY_TAB: return 0x30;                     // tab
    case usys::HID_KEY_ENTER: return 0x24;                     // return
    case usys::HID_KEY_BACKSPACE: return 0x33;                     // backspace: delete
    case usys::HID_KEY_ESCAPE: return 0x35;                     // escape
    case usys::HID_KEY_CAPSLOCK: return 0x39;                     // caps lock
    case usys::HID_KEY_LSHIFT: return 0x38; case usys::HID_KEY_RSHIFT: return 0x7B;              // shifts
    case usys::HID_KEY_LCTRL: return 0x36; case usys::HID_KEY_RCTRL: return 0x7D;       // controls
    case usys::HID_KEY_LALT: return 0x37;                     // left Alt: Open Apple
    case usys::HID_KEY_RALT: case usys::HID_KEY_LGUI: case usys::HID_KEY_RGUI: return 0x3A;   // right Alt, Windows: Option
    // function keys (F12 is RESET)
    case usys::HID_KEY_F1: return 0x7A; case usys::HID_KEY_F2: return 0x78; case usys::HID_KEY_F3: return 0x63; case usys::HID_KEY_F4: return 0x76;
    case usys::HID_KEY_F5: return 0x60; case usys::HID_KEY_F6: return 0x61; case usys::HID_KEY_F7: return 0x62; case usys::HID_KEY_F8: return 0x64;
    case usys::HID_KEY_F9: return 0x65; case usys::HID_KEY_F10: return 0x6D; case usys::HID_KEY_F11: return 0x67; case usys::HID_KEY_F12: return 0x7F;
    // arrows and the block above them
    case usys::HID_KEY_UP: return 0x3E; case usys::HID_KEY_DOWN: return 0x3D;
    case usys::HID_KEY_LEFT: return 0x3B; case usys::HID_KEY_RIGHT: return 0x3C;
    case usys::HID_KEY_INSERT: return 0x72; case usys::HID_KEY_HOME: return 0x73; case usys::HID_KEY_PAGEUP: return 0x74;
    case usys::HID_KEY_DELETE: return 0x75; case usys::HID_KEY_END: return 0x77; case usys::HID_KEY_PAGEDOWN: return 0x79;
    // the keypad
    case usys::HID_KEY_KP_0: return 0x52; case usys::HID_KEY_KP_1: return 0x53; case usys::HID_KEY_KP_2: return 0x54; case usys::HID_KEY_KP_3: return 0x55;
    case usys::HID_KEY_KP_4: return 0x56; case usys::HID_KEY_KP_5: return 0x57; case usys::HID_KEY_KP_6: return 0x58; case usys::HID_KEY_KP_7: return 0x59;
    case usys::HID_KEY_KP_8: return 0x5B; case usys::HID_KEY_KP_9: return 0x5C; case usys::HID_KEY_KP_PERIOD: return 0x41; case usys::HID_KEY_KP_PLUS: return 0x45;
    case usys::HID_KEY_KP_MINUS: return 0x4E; case usys::HID_KEY_KP_MULTIPLY: return 0x43; case usys::HID_KEY_KP_DIVIDE: return 0x4B;
    case usys::HID_KEY_KP_ENTER: return 0x4C; case usys::HID_KEY_NUMLOCK: return 0x47;
    }
    return kNone;
}

// Characters: a character's key on the IIgs's US layout (as a PC key's usage, then adb_code),
// and whether it is typed with Shift. 0: none.
u8 us_key_of(u32 ch, bool& shift) {
    static const char kPlain[] = "`1234567890-=qwertyuiop[]\\asdfghjkl;'zxcvbnm,./ ";
    static const char kShifted[] = "~!@#$%^&*()_+QWERTYUIOP{}|ASDFGHJKL:\"ZXCVBNM<>?";
    static const u8 kUsage[] = {
        usys::HID_KEY_GRAVE, usys::HID_KEY_1, usys::HID_KEY_2, usys::HID_KEY_3, usys::HID_KEY_4, usys::HID_KEY_5,
        usys::HID_KEY_6, usys::HID_KEY_7, usys::HID_KEY_8, usys::HID_KEY_9, usys::HID_KEY_0, usys::HID_KEY_MINUS,
        usys::HID_KEY_EQUALS, usys::HID_KEY_Q, usys::HID_KEY_W, usys::HID_KEY_E, usys::HID_KEY_R, usys::HID_KEY_T,
        usys::HID_KEY_Y, usys::HID_KEY_U, usys::HID_KEY_I, usys::HID_KEY_O, usys::HID_KEY_P, usys::HID_KEY_LBRACKET,
        usys::HID_KEY_RBRACKET, usys::HID_KEY_BACKSLASH, usys::HID_KEY_A, usys::HID_KEY_S, usys::HID_KEY_D,
        usys::HID_KEY_F, usys::HID_KEY_G, usys::HID_KEY_H, usys::HID_KEY_J, usys::HID_KEY_K, usys::HID_KEY_L,
        usys::HID_KEY_SEMICOLON, usys::HID_KEY_APOSTROPHE, usys::HID_KEY_Z, usys::HID_KEY_X, usys::HID_KEY_C,
        usys::HID_KEY_V, usys::HID_KEY_B, usys::HID_KEY_N, usys::HID_KEY_M, usys::HID_KEY_COMMA, usys::HID_KEY_PERIOD,
        usys::HID_KEY_SLASH, usys::HID_KEY_SPACE,
    };
    for (u32 i = 0; kPlain[i]; ++i) if (u32(u8(kPlain[i])) == ch) { shift = false; return kUsage[i]; }
    for (u32 i = 0; kShifted[i]; ++i) if (u32(u8(kShifted[i])) == ch) { shift = true; return kUsage[i]; }
    return 0;
}

constexpr u8 kAdbShift = 0x38;
bool g_characters = false;                 // the setting `keyboard`: characters (else positions)
u8   g_held[128] = {};                     // ADB keys held, by how many: let go when the focus goes
u8   g_sent[256];                          // by PC key: the ADB key its press holds (kNone: none; release_all)
bool g_sent_shift[256] = {};               // ...with the IIgs's Shift for it
bool g_caps = false;
void hold(u8 adb, bool down) {
    if (adb >= 128) return;
    if (down) { if (g_held[adb]++ == 0) clemv_key(adb, 1, g_caps ? 1 : 0); }
    else if (g_held[adb] && --g_held[adb] == 0) clemv_key(adb, 0, g_caps ? 1 : 0);
}

// The game controls: an ADB key held while the function is (Open Apple, Option, Control, RESET),
// or joystick 0's buttons, directions and axes.
enum Kind : u8 { kAdb, kButton, kDir, kAxis };
struct Function { const char* name; Kind kind; u8 n; };   // n: the ADB key; the button; the direction; the paddle
constexpr u8 kStickUp = 1, kStickDown = 2, kStickLeft = 4, kStickRight = 8;
constexpr Function kFunctions[] = {
    {"Open Apple", kAdb, 0x37}, {"Option", kAdb, 0x3A}, {"Control", kAdb, 0x36}, {"RESET", kAdb, 0x7F},
    {"Joystick button 0", kButton, 0}, {"Joystick button 1", kButton, 1},
    {"Joystick up", kDir, kStickUp}, {"Joystick down", kDir, kStickDown},
    {"Joystick left", kDir, kStickLeft}, {"Joystick right", kDir, kStickRight},
    {"Joystick X:axis", kAxis, 0}, {"Joystick Y:axis", kAxis, 1},
};
constexpr u32 kFunctionCount = sizeof kFunctions / sizeof kFunctions[0];
upadmap::Input* g_controls = nullptr;
upadmap::Edges  g_edges;

// Once a frame: the ADB keys pressed and let go, and joystick 0 -- a paddle at its end while a
// direction is held, else where its axis is (511, the middle, with none).
void controls_frame() {
    if (!g_controls) return;
    g_controls->poll();
    g_edges.each(*g_controls, 0, [](u32 f, bool down) { if (kFunctions[f].kind == kAdb) hold(kFunctions[f].n, down); });
    unsigned buttons = 0;
    u8 dir = 0;
    int paddle[2] = {511, 511};
    for (u32 f = 0; f < kFunctionCount; ++f) {
        const Function& fn = kFunctions[f];
        if (fn.kind == kButton && g_controls->down(0, f)) buttons |= 1u << fn.n;
        else if (fn.kind == kDir && g_controls->down(0, f)) dir |= fn.n;
        else if (fn.kind == kAxis) paddle[fn.n] = int((g_controls->axis(0, f) + 32768) * 1023 / 65535);
    }
    g_controls->end_frame();
    clemv_paddle(dir & kStickLeft ? 0 : dir & kStickRight ? 1023 : paddle[0],
                 dir & kStickUp ? 0 : dir & kStickDown ? 1023 : paddle[1], buttons);
}

void key(const usys::WmEvent& e) {
    using namespace usys;
    if (g_pic.key(e)) return;                         // Ctrl+F11 / Ctrl+F12: the next whole size (picture.hpp)
    if (upadmap::dialog_key(e)) {                     // Ctrl+F2: the game controls' dialog
        if (g_controls && g_controls->open_dialog("Clemens IIgs", nullptr, 0) <= 0) say("the controls dialog would not start");
        return;
    }
    if (g_controls) g_controls->key(e);
    const bool down = e.y & KEY_PRESSED;
    g_caps = (e.y & MOD_CAPS) != 0;
    if (e.x == KEY_PAUSE) {
        if (down && !(e.y & KEY_REPEAT)) { g_paused = !g_paused; say(g_paused ? "paused" : "running"); }
        return;
    }
    const u8 usage = u8(usys::key_usage(e.a));
    if (down && (e.y & KEY_REPEAT)) return;  // the IIgs repeats keys itself
    if (down && g_controls && g_controls->key_bound(0, usage)) return;   // a function's key (controls_frame)
    // The Shifts: the IIgs's by position; with characters, a character's own instead.
    if (g_characters && (usage == HID_KEY_LSHIFT || usage == HID_KEY_RSHIFT)) return;
    if (!down) {                                      // to the key its press went to
        if (g_sent[usage] != kNone) {
            hold(g_sent[usage], false);
            if (g_sent_shift[usage]) hold(kAdbShift, false);
        }
        g_sent[usage] = kNone; g_sent_shift[usage] = false;
        return;
    }
    u8 adb = kNone;
    bool shift = false;
    if (g_characters && e.b && !(e.y & (MOD_CTRL | MOD_ALT | MOD_GUI)))
        if (const u8 u = us_key_of(e.b, shift)) adb = adb_code(u);
    if (adb == kNone) { adb = adb_code(usage); shift = false; }   // by position
    if (adb == kNone || adb == g_sent[usage]) return;
    if (g_sent[usage] != kNone) { hold(g_sent[usage], false); if (g_sent_shift[usage]) hold(kAdbShift, false); }
    g_sent[usage] = adb; g_sent_shift[usage] = shift;
    if (shift) hold(kAdbShift, true);
    hold(adb, true);
}

void release_all() {
    for (u32 k = 0; k < 128; ++k) if (g_held[k]) { g_held[k] = 0; clemv_key(k, 0, 0); }
    for (u32 i = 0; i < 256; ++i) { g_sent[i] = kNone; g_sent_shift[i] = false; }
    if (g_controls) g_controls->all_up();
    g_edges.release(0, [](u32, bool) {});
}

void pointer(const usys::WmEvent& e) {
    // the client area's coordinates to the canvas's (wm_map: the view's place and size), its
    // rows CLEMV_SHOWN_H / CLEMV_H to a picture row
    usys::WmPoint p{};
    if (wm_map(g_win, 0, e.x, e.y, &p) < 0) return;
    clemv_mouse(p.tx, p.ty * i32(CLEMV_SHOWN_H / CLEMV_H), int(e.a & 1u));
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
        const i32 n = g_pic.wait(ev, 16, flags);   // (less the toolkit's: picture.hpp)
        if (n <= 0) return;
        for (i32 i = 0; i < n; ++i) {
            const usys::WmEvent& e = ev[i];
            switch (e.type) {
            case usys::WM_EV_KEY:   key(e); break;
            case usys::WM_EV_MOVE: case usys::WM_EV_DOWN: case usys::WM_EV_UP: pointer(e); break;
            case usys::WM_EV_SHOWN: on_shown(u32(e.x)); break;
            case usys::WM_EV_FRAME: tick(u16(e.x)); break;
            case usys::WM_EV_RESIZED: g_pic.resized(e); break;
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

ucfg::Cfg g_config;                         // config/ClemensIIgs/app[.base].cfg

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
    ucfg::each_folder(g_config, "roms", usys::DIR_DATA, "roms/iigs/", look);
    if (!found) u::each_dir(usys::DIR_DATA, 0, "roms/apple2/", [&](const char* dir) { look(dir); return found != nullptr; });
    if (!found) Line().s("clemens: no ").s(what).s(" ROM (").s(names[0]).s(", ").d(size).s(" bytes) in the settings' roms folders").out();
    return found;
}

// A file, not a folder: what a disk image can be.
bool is_file(const char* path) {
    usys::Stat st{};
    return stat(ustr(path), &st) == 0 && !(st.attr & usys::ATTR_DIR);
}

// What `arg` names: a path as given, or a bare name (NAME, or NAME with an
// image's extension) in each `disks` folder in turn. Its path into `path`.
//
// A path to a FOLDER is taken by its last name, as a bare one: Navigator's shell
// hands a program a word that names something in its current folder as the
// absolute path, so "ClemensIIgs system" typed in /local/disks/sys arrived as /local/disks/sys/system -- the
// system services' folder -- and was read as a disk. A folder is never a disk.
bool find(const char* arg, char* path) {
    char base[kPath];
    if (has_slash(arg)) {
        if (is_file(arg) || !exists(arg)) { cat(path, kPath, arg); return is_file(path); }
        u32 end = u::strlen(arg);
        while (end && arg[end - 1] == '/') --end;              // "/local/disks/sys/system/" too
        u32 start = end;
        while (start && arg[start - 1] != '/') --start;
        u32 n = 0;
        for (u32 k = start; k < end && n + 1 < kPath; ++k) base[n++] = arg[k];
        base[n] = 0;
        if (!n) return false;
        arg = base;
    }
    bool found = false;
    ucfg::each_folder(g_config, "disks", usys::DIR_DATA, "assets/iigs/", [&](const char* dir) {
        if (found) return;
        for (const char* ext : { "", ".2mg", ".po", ".woz", ".dsk", ".do", ".2MG", ".PO", ".WOZ", ".DSK" }) {
            join(path, kPath, dir, arg, ext);
            if (is_file(path)) { found = true; return; }
        }
    });
    if (!found) { cat(path, kPath, arg); found = is_file(path); }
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
bool open_window(const char* title, const ucfg::State& state, const Args& args, bool blended) {
    usys::WmCreate req{};
    // The 640 x 400 picture (state.cfg's size, --size, or the biggest whole one that fits); the texture
    // 640 x 200, each row shown twice at 1:1.
    req.bg = 0xFF000000u;                                           // the filler: the bars while it is resized
    req.flags = usys::WM_FRAME_EVENTS;
    g_pic.texture(CLEMV_W, CLEMV_H);
    if (!g_pic.open(req, CLEMV_W, CLEMV_SHOWN_H, state, args, "clemens")) return false;
    g_win = g_pic.win;
    usys::WmCanvas cq{};
    // 4 bits a pixel, each row its 16 colours; blended, 8 (256 colours a row: the kernel's, picture.c)
    cq.w = CLEMV_W; cq.h = CLEMV_H; cq.buffers = kBuffers;
    cq.flags = blended ? usys::WM_INDEXED8_ROWS : usys::WM_INDEXED4;
    if (!g_pic.canvas(cq, "clemens")) return false;
    g_canvas = reinterpret_cast<u8*>(uintptr_t(cq.canvas));
    g_canvas_id = cq.canvas;
    g_stride = cq.stride;
    memset(g_canvas, 0, g_stride * CLEMV_H * kBuffers);            // black, the palettes and all
    clemv_picture_setup(g_charrom);
    g_pic.title(title);                    // shaped in the theme's UI font (ui.lib)
    present(0);
    wm_present(g_win);                                              // and the window
    return true;
}

bool open_sound() {
    u::audio::Stream::Config sc;
    sc.channels = 1; sc.sample = u::audio::Sample::S16; sc.samples = kRing;
    const i32 e = g_snd.open(sc);
    g_per = g_snd.per_frame();
    if (e < 0) { Line().s("clemens: no sound: ").d(e).out(); return false; }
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
    {
        // The keyboard's way, and the game controls: controls.cfg beside the settings, over its base.
        release_all();                                 // (every PC key holding none)
        char mode[16] = {};
        g_characters = g_config.get("keyboard", mode, sizeof mode) && ustr(mode) == ustr("characters");
        static char cpath[kPath];
        static const char* names[kFunctionCount];
        for (u32 f = 0; f < kFunctionCount; ++f) names[f] = kFunctions[f].name;
        if (!u::dir_path(usys::DIR_CONFIG, usys::DIR_APP | usys::DIR_WRITE, "controls.cfg", cpath, kPath)) cpath[0] = 0;
        g_controls = new upadmap::Input();
        g_controls->begin(cpath, names, kFunctionCount, 1);
        if (!g_controls->load()) Line().s("clemens: controls: neither ").s(cpath).s(" nor its .base.cfg").out();
        Line().s("clemens: keyboard by ").s(g_characters ? "characters" : "positions").out();
    }

    // 640 mode blended: the setting, or --blend-640
    char blend[8] = "no";
    g_config.get("blend640", blend, sizeof blend);
    bool blended = blend[0] == 'y';

    char title[usys::kTitleMax] = "Clemens IIgs";
    u32 used = 0;
    bool named = false;
    for (u32 a = 1; a < args.count(); ++a) {
        if (picture::is_option(args[a])) continue;             // open_window's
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
            // "Clemens IIgs - System" for System.2mg (the file's name, without folder
            // or extension); just "Clemens IIgs" with no disk.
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
    blended = clemv_blend640(blended ? 1 : 0) != 0;     // before the canvas: it says its format
    if (blended) say("640 mode blended");

    if (!open_window(title, *state, args, blended)) return 1;
    if (!open_sound()) { wm_destroy(g_win); return 1; }

    usys::AudioRing& h = g_snd.header();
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
    const u32 underruns = g_snd.header().underruns;
    g_snd.close();
    g_pic.save(*state);                               // where it was and how big, for next time
    report(underruns);
    wm_destroy(g_win);
    return 0;
}
