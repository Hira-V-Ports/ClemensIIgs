// clemens -- Clemens.app: Samir Sinha's Clemens, an Apple IIgs (ROM 3).
//
// FIRST STEP: a probe, no window -- the machine booted for 20 s of its frames
// as fast as the CPU goes, what a frame took printed, and the text screen.
// The window, sound, keys and disks come next.
#include "libu.hpp"
#include "ucfg.hpp"
#include "hirav/clemv_api.h"

using namespace u;

HIRAV_STACK(65536);
// The machine: ROM 3 (256 KiB), 4 MiB of RAM, the Mega II's banks, Clemens's
// own state.
HIRAV_HEAP(8388608);

extern "C" char __image_start[];          // user/dyn.ld: where the loader put this image
namespace {

constexpr u32 kPath = 256;
void say(const char* s) { Line().s("clemens: ").s(s).out(); }

u8* slurp(const char* path, u32* size) {
    const i32 fd = open(ustr(path), usys::OPEN_RDONLY);
    if (fd < 0) return nullptr;
    const i64 n = lseek(fd, 0, usys::WHENCE_END);
    u8* data = nullptr;
    if (n > 0 && n <= (1 << 20) && lseek(fd, 0, usys::WHENCE_SET) == 0) {
        data = static_cast<u8*>(malloc(u32(n)));
        if (data && read(fd, data, u32(n)) != i32(n)) { free(data); data = nullptr; }
    }
    close(fd);
    *size = data ? u32(n) : 0u;
    return data;
}

}  // namespace

int umain(const Args& args) {
    ucfg::Cfg config = ucfg::load_cfg(args);
    u8* rom = nullptr;
    u32 got = 0;
    for (const char* path : { "/sd/roms/iigs/gs_rom_3.rom", "/net/roms/iigs/gs_rom_3.rom" }) {
        rom = slurp(path, &got);
        if (rom && got == 262144) { Line().s("clemens: ROM 3 from ").s(path).out(); break; }
        free(rom); rom = nullptr;
    }
    if (!rom) { say("no ROM 3 (gs_rom_3.rom, 256 KiB) in /sd/roms/iigs/ or /net/roms/iigs/"); return 1; }
    if (clemv_init(rom, 4096, say, 0)) return 1;
    Line().s("clemens: image at ").x(u32(uintptr_t(__image_start))).out();

    constexpr u32 kFrames = 1200, kSpan = 120;
    u64 total = 0, span = 0;
    u32 steps = 0;
    for (u32 f = 1; f <= kFrames; ++f) {
        const Clock t0 = clock();
        clemv_frame();
        const u32 e = us_between(t0, clock());
        total += e; span += e; steps += clemv_steps();
        if (f % kSpan == 0) {
            Line().s("clemens: frames ").d(f - kSpan + 1).s("-").d(f).s(": ").d(u32(span / kSpan))
                  .s(" us a frame of 16667, ").d(steps / kSpan).s(" steps").out();
            span = 0; steps = 0;
        }
    }
    Line().s("clemens: ").d(kFrames).s(" frames, ").d(u32(total / kFrames)).s(" us a frame").out();
    static char text[24][41];
    clemv_text40(text);
    for (u32 r = 0; r < 24; ++r) Line().s("clemens: |").s(text[r]).s("|").out();
    return 0;
}
