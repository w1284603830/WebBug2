#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace sm2mouse {

enum class Recenter { Off, Delayed, Original };
inline constexpr const char *kModes[] = {"off", "delayed", "original"};
inline bool parse_mode(std::string_view word, Recenter &mode)
{
    for (int i = 0; i < 3; ++i) {
        if (word == kModes[i]) {
            mode = static_cast<Recenter>(i);
            return true;
        }
    }
    return false;
}

inline constexpr double kRadiansPerCount = 0.0008;
struct Tuning {
    float scale = 1.0f;
    Recenter recenter = Recenter::Delayed;
    float idle_seconds = 2.0f;
    float move_seconds = 1.5f;
    float degrees_per_second = 40.0f;
};

bool parse_script(const std::wstring &spec);
void install();
void poll(uint32_t frame, int64_t dx, int64_t dy, bool capture, bool right_stick);
void trace_view(uint32_t frame);
// On the game thread, the camera-to-world matrix actually displayed, while direct mouse control owns it.
const float *owned_view();
}
