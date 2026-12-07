#include "sm2_prompts.h"
#include "common.h"
#include <algorithm>
#include <atomic>
#include <cstdlib>

namespace sm2prompt {
namespace {
std::atomic<Mode> last{Mode::Keyboard};
struct Stick {
    int x = 0, y = 0;
    bool moved(int nx, int ny) {
        const auto radius = int64_t(nx)*nx + int64_t(ny)*ny;
        if (radius < 7000LL*7000) { x=y=0; return false; }
        if (radius <= 10000LL*10000) return false;
        int dx=nx-x, dy=ny-y;
        if (int64_t(dx)*dx + int64_t(dy)*dy < 6000LL*6000) return false;
        x=nx; y=ny;
        return true;
    }
};
struct Pad {
    unsigned down = 0;
    Stick left, right;
};
Pad pads[2][8]; // game input polling thread: [PlayStation][slot]; Xbox slots 4-7 = other non-XInput pads
}

Mode last_device() { return last.load(std::memory_order_relaxed); }
Mode display_mode() { return g_cfg.prompt_icons == Mode::Auto ? last_device() : g_cfg.prompt_icons; }
void menu_pad(bool playstation) { last.store(playstation ? Mode::PlayStation : Mode::Xbox, std::memory_order_relaxed); }
void keyboard() { last.store(Mode::Keyboard, std::memory_order_relaxed); }
void scripted_pad_press() { last.store(Mode::Xbox, std::memory_order_relaxed); }
void mouse_motion(long dx, long dy)
{
    // Net displacement within a short burst rejects oscillating jitter. Separate
    // accumulators for the window's raw input and background scripted samples.
    thread_local ULONGLONG start;
    thread_local int64_t x, y;
    const auto now=GetTickCount64();
    if (now-start>120) { start=now; x=y=0; }
    x+=dx; y+=dy;
    if (std::abs(x)+std::abs(y)>=8) { keyboard(); start=now; x=y=0; }
}
void controller(Mode source, unsigned slot, uint16_t buttons, unsigned lt, unsigned rt,
                int lx, int ly, int rx, int ry)
{
    if (slot>=8) return;
    Pad &p=pads[source==Mode::PlayStation][slot];
    unsigned down=buttons & 0xf3ff;
    if (lt>(p.down & 0x400 ? 24u : 40u)) down|=0x400;
    if (rt>(p.down & 0x800 ? 24u : 40u)) down|=0x800;
    bool l=p.left.moved(lx,ly), r=p.right.moved(rx,ry);
    if ((down & ~p.down) || l || r) last.store(source,std::memory_order_relaxed);
    p.down=down;
}
} // namespace sm2prompt
