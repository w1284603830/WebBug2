#pragma once
#include <cstdint>

namespace sm2web {
void install();
void input(bool keyboard_web, bool pad_web, bool modifier, bool keyboard_attack, bool pad_attack);
struct Reticle { bool visible, target; uint32_t shots; };
Reticle reticle(); // game thread, after the final camera pose
void draw(bool interpolated = false);
void release_texture();
}
