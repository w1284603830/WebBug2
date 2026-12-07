#pragma once
#include <string_view>

namespace sm2camera
{
inline constexpr const char *kFramings[] = {"original", "raised", "shoulder"};
inline constexpr float kMinDistance = 0.8f, kMaxDistance = 1.5f;
enum class Projection { Auto, Native, HorPlus };
inline constexpr const char *kProjections[] = {"auto", "native", "horplus"};
struct Options
{
    Projection projection = Projection::Auto;
    float view = 90, crosshair_y = 40, turn_speed = 720; // turn_speed is retained for older settings files
    bool face = true;
};
inline bool parse_projection(std::string_view word, Projection &out)
{
    for (int i = 0; i < 3; ++i)
        if (word == kProjections[i]) { out = static_cast<Projection>(i); return true; }
    return false;
}

inline bool parse_framing(std::string_view word, int &framing)
{
    for (int i = 0; i < 3; ++i)
    {
        if (word == kFramings[i])
        {
            framing = i;
            return true;
        }
    }
    return false;
}

// Optional research overrides. Ordinary gameplay reads the live Config.
bool parameter(std::wstring_view name, const wchar_t *value);
void enable_trace();
void install();
// Preserve the mouse camera's existing ownership checks, including native pad/lock input.
const float *presented_view(const float *owned);
// Vertical distance from the optical axis at unit camera depth, in the last displayed world view.
bool aim_slope(float &offset);
bool action_owned(void *subject, bool active_attack = false);
bool wall_normal(void *hero, float &x, float &y, float &z, bool active_attack);
void face_action(void *hero, float x, float y, float z, const char *action, bool wall_attack=false);
} // namespace sm2camera
