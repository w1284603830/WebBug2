// PlayStation controllers (DualShock 4, DualSense, DualSense Edge) read straight from HID, over USB or Bluetooth:
// Windows does not present them as XInput pads. Shared by the loader (input/xinput.cpp) and SM2Launcher.exe.
// Their buttons come out in the XInput layout (cross = A, circle = B, square = X, triangle = Y, L1 = LB, R1 = RB,
// Share/Create and the touchpad click = BACK, Options = START, L3/R3 = the stick clicks), so everything after this
// treats them as one more pad. Rumble goes out as the controllers' output reports (the light bar is left alone);
// shared access (other programs keep working).
#pragma once

#include <cstdint>

namespace pspad {

struct State {
    int kind = 0;            // 4 = DualShock 4, 5 = DualSense (Edge included)
    bool bluetooth = false;
    uint16_t buttons = 0;    // XInput wButtons bits (d-pad 0x000F, START 0x10, BACK 0x20, LS 0x40, RS 0x80, LB 0x100,
                             // RB 0x200, A 0x1000, B 0x2000, X 0x4000, Y 0x8000)
    uint8_t lt = 0, rt = 0;  // L2 / R2, 0..255
    int16_t lx = 0, ly = 0, rx = 0, ry = 0; // XInput ranges, up = positive
};

// Starts the background scan (new controllers within ~2 s, readers per controller). Safe to call more than once.
// log, when given, is told when a controller is found or lost.
void start(void (*log)(const char *text) = nullptr);
// The connected controllers' latest input; returns how many were written.
int poll(State *out, int max);
// One input report into s (exposed for the self-test). kind 4/5; bt = the controller is on Bluetooth.
bool parse_report(int kind, bool bt, const uint8_t *r, int n, State &s);
// VID/PID -> kind (0 = not a PlayStation controller)
int kind_of(unsigned vid, unsigned pid);
// Both motors of every connected controller (XInput's left = strong / low frequency, right = weak / high frequency),
// 0..255. Sent on a background thread and only when the value changes; motors are stopped when the process exits.
void rumble(uint8_t strong, uint8_t weak);
// Motors off now, on the calling thread (before the process ends; also tried at exit).
void motors_off();
// One output report for the self-test and the sender: kind 4/5, bt as above; out_len = the device's output report
// length (the buffer is padded to it). Returns the bytes to write.
int rumble_report(int kind, bool bt, uint8_t strong, uint8_t weak, uint8_t *out, int out_len);

} // namespace pspad
