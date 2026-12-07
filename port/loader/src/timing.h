// Game timing: make the Xbox time-stamp counter users tick at the Xbox CPU clock (733.33 MHz).
#pragma once

void install_sm2_timing_patches(); // Spider-Man 2: XAPI QPC, XMV QPC, and .text bare rdtsc
void timing_pause(bool on);        // the port's pause menu (sm2_menu.cpp): the game's clock stands still while on

