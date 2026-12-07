#pragma once
#include "sm2_uimouse_native.h"
#include "common.h"

namespace sm2map {
// These are native 640x480 picture coordinates. Geometry::locate uses this same space.
constexpr int category_text[] = {108,110,111,109};
constexpr float top=0, top_end=32, foot=453, foot_end=480, detail=431;
constexpr int cells=4;
inline float half_width() { return g_cfg.widescreen ? 1280.f/3.f : 320.f; }
inline sm2ui::native::Hit cell(bool header,int index)
{
    using namespace sm2ui::native;
    constexpr int actions[] = {0,A,Y,B};
    const float half=half_width(), width=half*2/cells, l=320-half+index*width;
    return {header ? Kind::Tab : index ? Kind::Hint : Kind::MapLegend,
            header ? index : actions[index], l,header?top:foot,l+width,header?top_end:foot_end};
}
}
