#pragma once

#include <windows.h>
#include <cstdint>
#include <string>

namespace sm2ui {
void install();
bool parse_script(const std::wstring &spec);
void on_swap(uint32_t frame);
void draw_between(); // interpolated 60 fps: the in-between frame shows the same box and pointer
void window_message(HWND window, UINT message, WPARAM key, LPARAM data);
void controller(bool used, bool connected);
void host_mouse_used();
void map_pad_legend(bool down);
bool active();
bool consumes_key(uint16_t key);
uint32_t map_buttons(); // Xbox digital bits at 0..15, analog buttons at 16..23
}
