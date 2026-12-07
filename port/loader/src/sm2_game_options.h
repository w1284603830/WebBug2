#pragma once

namespace sm2options {
enum Field { Score, Rumble, AudioMode, Effects, Music, Layout, InvertY, InvertX, EasySwing };
bool available();
int read(Field item); // volumes are the eleven retail steps
void change(Field item, int value);
unsigned layout_flags();
// The same permutation maps logical actions to guest buttons and resolved guest icons back to actions.
int permute_action(int action, unsigned flags);
}
