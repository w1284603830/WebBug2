#pragma once
#include <windows.h>
#include <string>

// --test-ui-window drives only our hidden HWND. The game uses its usual window procedure,
// message queue, client/screen transforms, focus checks, capture state and input polls.
namespace sm2ui::window_test {
bool load(const std::wstring &file);
bool enabled();
bool focused();
bool key_down(int vk);
bool screen_point(POINT *p);
void clip(const RECT *screen_rect);
void frame(unsigned frame);
void save_frame();
void menu_tick(unsigned tick);
void inspect(unsigned frame);
}
