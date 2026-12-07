// Controllers other than Xbox ones (those stay on XInput, input/xinput.cpp). Shared by the loader and SM2Launcher.exe.
// With SDL3.dll beside the program, SDL3 reads PlayStation (PS3/PS4/PS5), Nintendo (Switch Pro, Joy-Con pair) and
// other gamepads, with hot-plug and rumble; Xbox-type pads are left to XInput so none is read twice. Without SDL3.dll,
// PlayStation 4/5 controllers are read straight from HID (input/ps_pad.h).
// Buttons come out in the XInput layout by position: the bottom face button is A (cross on PlayStation, B on
// Nintendo), the right one B, the left one X, the top one Y; Share/Create/minus and the touchpad click are BACK,
// Options/plus START, the sticks' clicks LS/RS.
#pragma once

#include <cstdint>
#include <string>

namespace gamepads {

enum Kind : int { kOther = 1, kNintendo = 2, kPS3 = 3, kPS4 = 4, kPS5 = 5 };
inline bool playstation(int kind) { return kind >= kPS3 && kind <= kPS5; }
const char *kind_name(int kind); // "PS5", "Switch", "controller"

struct State {
    int kind = 0;            // Kind
    bool bluetooth = false;
    uint16_t buttons = 0;    // XInput wButtons bits (d-pad 0x000F, START 0x10, BACK 0x20, LS 0x40, RS 0x80, LB 0x100,
                             // RB 0x200, A 0x1000, B 0x2000, X 0x4000, Y 0x8000)
    uint8_t lt = 0, rt = 0;  // 0..255
    int16_t lx = 0, ly = 0, rx = 0, ry = 0; // XInput ranges, up = positive
};

// Starts reading (a background thread). Safe to call more than once. log, when given, hears about the backend and
// controllers found or lost.
void start(void (*log)(const char *text) = nullptr);
// The connected controllers' latest input; returns how many were written.
int poll(State *out, int max);
// Both motors of every connected controller (XInput's left = strong / low frequency, right = weak / high frequency),
// 0..255; sent from the background thread when the value changes.
void rumble(uint8_t strong, uint8_t weak);
// Motors off and SDL closed; call before the process ends (the loader ends with TerminateProcess, so no atexit).
void shutdown();
// "SDL 3.4.20", "HID" or "" (not started)
const char *backend();
// SM2Launcher --pad-selftest: SDL virtual controllers (DualSense, DualShock 4, Switch Pro, generic, Xbox 360) through
// the same type detection, button and axis mapping and rumble path. Needs SDL3.dll; true when every check passes.
bool selftest(std::string &report);

} // namespace gamepads
