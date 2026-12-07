#pragma once
#include <cstdint>

namespace sm2hud {
// Installed only for the supported World executable in the native 16:9 mode.
void install();
float *project_objective(float *out, float x, float y, float z, int entity,
                         float eye_x, float eye_y, float eye_z, uint8_t *offscreen);
}
