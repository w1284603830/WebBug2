// The port's own pause menu (sm2_menu.cpp): START (Esc / Enter on the keyboard) in gameplay opens it instead of the
// game's pause screen. Mouse, keyboard and controller work in it; the game's own pages (missions, stats, save/load,
// the game's options) are opened from it. Drawn by loader/src/menu (Direct2D into a texture) over the frozen frame.
#pragma once

#include <string>

namespace menuui {
struct NameState;
struct NameHit;
}

namespace sm2menu {

void install();  // before the XBE entry point: the START call in the gameplay input check comes here (ini pause_menu)
void on_swap();  // D3DDevice_Swap, game thread, after the frame is shown: while the menu is open the game waits here;
                 // over the game's title the port's menu is drawn every frame (the game runs on)
void draw_between(); // the in-between frames (frame interpolation): the title's menu again over them
bool blocking(); // XInputGetState: the game sees no input (a menu is open, or a key used in it is still held)
bool modal();    // the pause menu is open: the game waits in D3DDevice_Swap (the title's menu lets it run)
// XInputGetState when not blocking(): true = the game reads Back as held (a 250 ms press after the menu's Map item;
// Back in gameplay opens the game's map screen, which stays until B).
bool map_press();
// The menu's pointer for other port overlays (the game's own pages with the mouse): its tip at (x, y) in pixels of the
// area xd3d::ov::begin reported (ov_h = that height; the pointer is sized by it, u = ov_h / 1080), alpha 0..1.
// Game thread, between xd3d::ov::begin and xd3d::ov::end. The first call loads Direct2D (delay-loaded).
bool draw_map_bars(int category, bool expanded);
void draw_pointer(float x, float y, int ov_h, float alpha);
// The port's name-entry page over the whole frame (sm2_uimouse.cpp: the game's name page under it), drawn by menu/
// like the pause menu and redrawn only when the state changes; the caret blinks as a separate quad. Game thread,
// between xd3d::ov::begin and xd3d::ov::end (ow x oh: the area it reported). hit: the cells as fractions of that area
// (the caret in canvas pixels). The language is the menu's own (state.english is filled in here).
void draw_name_box(const menuui::NameState &state, menuui::NameHit &hit, bool caret_on, int ow, int oh);
// The port's plain page backdrop over the whole frame (ow x oh, between xd3d::ov::begin and end): covers the game's
// front-end pages between the title and a new game (the name page draws its own).
void draw_front_backdrop(int ow, int oh);
// tests: --menu-script "S:step,..." seconds after the game's first frame. Steps: open, close, up, down, left, right,
// ok, back, tab+, tab-, reset, pad, mouse, move:X:Y (1920x1080 units), click:X:Y, shot
bool parse_script(const std::wstring &spec);
// The corner display (D3DDevice_Swap, game thread, after the frame and the port's overlays): the frame rate when
// fps_overlay is on, and a notice for a few seconds (notice(), any thread; the text in the menu's language).
void osd_frame();
void notice(const std::wstring &zh, const std::wstring &en);

} // namespace sm2menu
