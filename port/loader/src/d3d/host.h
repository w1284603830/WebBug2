// Host side of the graphics layer: the game window (own UI thread) and the Direct3D 9 device.
#pragma once

#include "common.h"

#include <d3d9.h>

namespace host3d {

// Starts the UI thread; returns once the window exists. A zero width fits the largest aspect_w:aspect_h client
// area on the screen; a zero height alone follows from the width and the aspect.
bool open_window(int width, int height, int aspect_w, int aspect_h);
HWND window();
void set_title(const char *text);
bool create_device(); // on the calling (game render) thread; back buffer = the largest monitor
// The part of the back buffer this frame uses (the client area, shrunk to fit the back buffer if needed) and
// the picture inside it (the game's aspect, centred; the rest are black bars). present() shows that part.
void frame_layout(RECT *frame, RECT *picture);
// Mouse while captured (the input poll captures it only during active gameplay; focus loss releases): raw
// counts since the last call, wheel notches (+ = away from the user), buttons bit 0-4 = left, right, middle,
// X1, X2.
bool mouse_captured();
bool mouse_foreground();
bool mouse_key_down(int vk);
bool mouse_screen_point(POINT *p);
bool mouse_over_window(POINT screen);
void test_mouse_packet(int dx,int dy, USHORT flags=0, SHORT wheel=0);
// Menus (input/menu_mouse.cpp): while on, a click does not capture the mouse and the wheel counts for menu_wheel_take.
void set_menu_mode(bool on);
void set_cursor_hidden(bool on); // no cursor over the window while on (a movie plays)
int menu_wheel_take();
int free_wheel_take(); // wheel notches while not captured and the port menu is closed (the game's own menus)
// The cursor over the game's picture while the mouse is not captured and the window is in front: 0..1 across and down.
bool cursor_in_picture(float *x, float *y);
void request_capture(bool on); // from any thread; capturing needs the window in front
// Game thread, once per input poll: apply the gameplay state as the capture state. With mouse_look off the
// caller passes false. The window thread still refuses capture when another window is in front or the game is
// minimised, and re-applies the state when focus returns.
void follow_capture(bool on);
void set_fullscreen(bool on);  // from any thread (PC SETTINGS > VIDEO > FULLSCREEN)
bool fullscreen();
// From any thread after a render-size change: fullscreen at a fixed height (480P-2160P) switches the display to a
// mode of that height while the game is in front; otherwise the desktop mode (host.cpp apply_display_mode).
void update_display_mode();
void mouse_take(int *dx, int *dy, int *wheel);
int mouse_buttons();
IDirect3DDevice9 *dev();      // the device the port draws with (frame interpolation: a recording proxy around it)
IDirect3DDevice9 *real_dev(); // the Direct3D 9 device itself
// INTZ: a depth-stencil format that can also be sampled as a texture (driver extension, all current GPUs)
constexpr D3DFORMAT FMT_INTZ = (D3DFORMAT)MAKEFOURCC('I', 'N', 'T', 'Z');
bool intz();
bool is_ex(); // true when created via Direct3DCreate9Ex (no D3DPOOL_MANAGED)
void begin_scene();                         // BeginScene once per frame, lazily
void end_scene();                           // close the scene (before StretchRect); the next draw reopens one
HRESULT present();                          // EndScene + Present (D3DERR_DEVICELOST: see xd3d recover_device)
// Reset with the creation parameters: every D3DPOOL_DEFAULT resource and reference to the back buffer and depth
// surface must be released first; afterwards Direct3D is back at its default states.
bool reset_device();
bool window_closed();

} // namespace host3d
