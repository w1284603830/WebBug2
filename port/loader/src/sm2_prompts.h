#pragma once
#include <cstdint>
#include <cstring>

namespace sm2prompt {
enum class Mode { Auto, Keyboard, PlayStation, Xbox, Original };
inline constexpr const char *names[] = {"auto","keyboard","playstation","xbox","original"};
inline bool parse(const char *s, Mode &mode)
{
    for (int i = 0; i < 5; ++i) {
        if (std::strcmp(s, names[i]) == 0) { mode = static_cast<Mode>(i); return true; }
    }
    return false;
}
void install();
void draw();       // current NGL draw list, before the port pause menu
void next_frame(); // after the completed game's frame, including any modal recomposition
float footer_width(char glyph, float scale, float stock);
void keyboard();
void menu_pad(bool playstation);
Mode display_mode();
Mode last_device();
void scripted_pad_press(); // background --press, independent of physical XInput slots
void mouse_motion(long dx, long dy);
void controller(Mode source, unsigned slot, uint16_t buttons, unsigned lt, unsigned rt,
                int lx, int ly, int rx, int ry);
} // namespace sm2prompt
