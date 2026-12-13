#pragma once

#include <string>
#include <vector>

// PC subtitle overlay fed by the Chinese patch or the English sound clock.
namespace sm2subs {

struct Frame {
    std::vector<std::wstring> lines;
    bool tutorial_voice=false;
    bool english=false;
    float native_tut_top = 0.0f; // >0 when the game's tutorial box is visible (640x480 game Y of its top edge)
};

bool install();
// Returns true when g_cfg.sub_modern captured subtitle lines for the frame currently being presented.
bool current_frame(Frame &out);

namespace english {
bool install();
void tick();
bool current_frame(Frame &out);
}

} // namespace sm2subs
