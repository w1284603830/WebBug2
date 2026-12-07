#pragma once

#include <string>
#include <vector>

// The Chinese build's subtitles under the game's own pages, plus PC-rendered subtitle capture (sm2_subtitles.cpp).
namespace sm2subs {

struct Frame {
    std::vector<std::wstring> lines;
    bool tutorial_voice=false;
    float native_tut_top = 0.0f; // >0 when the game's tutorial box is visible (640x480 game Y of its top edge)
};

bool install();
// Returns true when g_cfg.sub_modern captured subtitle lines for the frame currently being presented.
bool current_frame(Frame &out);

} // namespace sm2subs
