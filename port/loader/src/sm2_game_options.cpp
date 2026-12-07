#include "sm2_game_options.h"
#include "common.h"
#include "sm2_padmap.h"
#include <algorithm>
#include <cmath>

namespace sm2options {
namespace {
using Object = uintptr_t;
template<class T> T &at(Object base, unsigned offset = 0) { return *reinterpret_cast<T *>(base + offset); }
Object object(Object base, unsigned offset) { return base ? at<Object>(base,offset) : 0; }
Object save_state() { return g_cfg.known_build ? object(at<Object>(0x500E90),288) : 0; }
Object controller_page() { return object(object(at<Object>(0x4F6AE0),16),16); }
constexpr unsigned offsets[] = {920,921,924,928,932,936,940,941,942};
}
bool available() { return save_state() && controller_page() && object(at<Object>(0x4F6EA8),444); }

int read(Field item)
{
    Object save = save_state();
    if (!save) return 0;
    if (item == Effects || item == Music) return std::clamp(int(std::lround(10*at<float>(save,offsets[item]))),0,10);
    if (item == AudioMode) {
        // World disables row 2 and queries the sound device again when saving (0x25FE10).
        int mode = reinterpret_cast<int(__cdecl *)()>(0x21C2F0)();
        return mode == 0 ? 0 : mode == 1 ? 1 : 2;
    }
    if (item == Layout) return std::clamp(at<int>(save,936),0,3);
    return at<unsigned char>(save,offsets[item]) != 0;
}

unsigned layout_flags()
{
    Object ui = g_cfg.known_build ? at<Object>(0x4F6AE0) : 0;
    return ui ? unsigned(at<unsigned char>(ui,92) != 0) | (unsigned(at<unsigned char>(ui,93) != 0) << 1) : 0;
}
int permute_action(int a, unsigned flags)
{
    using namespace sm2pad;
    if (flags & 1) {
        if (a == Swing) return Modifier;
        if (a == Modifier) return Swing;
    }
    if (flags & 2) {
        if (a == Jump) return Counter;
        if (a == Counter) return Jump;
        if (a == Web) return Attack;
        if (a == Attack) return Web;
    }
    return a;
}

void change(Field item, int value)
{
    if (!available() || item == AudioMode || value == read(item)) return;
    Object save = save_state();
    if (item == Effects || item == Music) {
        const float gain = std::clamp(value,0,10)*0.1f;
        at<float>(save,offsets[item]) = gain;
        const auto set = reinterpret_cast<void(__cdecl *)(int,float)>(0x21C380);
        if (item == Music) set(2,gain);
        else for (int channel : {0,1,3,4,5,6}) set(channel,gain);
    } else if (item == Layout) {
        at<int>(save,936) = std::clamp(value,0,3);
        reinterpret_cast<void(__thiscall *)(Object,int)>(0x1DE310)(controller_page(),at<int>(save,936));
    } else {
        at<unsigned char>(save,offsets[item]) = value != 0;
        if (item == Rumble) {
            Object device = object(at<Object>(0x501124),4);
            if (device) reinterpret_cast<void(__thiscall *)(Object)>(value ? 0x2B0070 : 0x2B0080)(device);
        } else if (item == InvertX || item == InvertY) {
            reinterpret_cast<void(__thiscall *)(Object)>(0x15A280)(object(at<Object>(0x4F6EA8),444));
        }
        // Player update 0x12C050 consumes EasySwing. The HUD reads Score directly.
    }
    if (g_cfg.background) logf("[game-options] field=%u value=%d layout=%u",unsigned(item),read(item),layout_flags());
}
}
