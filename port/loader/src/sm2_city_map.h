#pragma once
#include <cstdint>
namespace sm2map {
void install();
bool drag(float from_x, float from_y, float to_x, float to_y);
void cancel_drag();
bool open(); // the full-screen map is up, opening or closing
bool project_objective(float *out, float x, float y, float z, int entity, uint8_t *offscreen);
struct Readout { int altitude, minute; };
Readout readout();
}
