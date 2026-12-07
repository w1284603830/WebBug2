// The game's missions, stats and save slots for the port's "progress" page, and the hand-over to the game's own
// save / load page (sm2_progress.cpp).
#pragma once

#include "menu/menu_pages.h"

namespace sm2progress {

// Fills the page's data from the game (game thread, game paused): goals, stat groups, save slots.
void read(menuui::MenuState &s);
// A save slot holds a save (the title's START then loads it; without one it starts a new game).
bool has_save();

// The save page's actions, done by the game's own page once the port's menu has closed (its own questions and
// results stay: overwrite? / saved). action: 0 save, 1 load, 2 new game; slot 0..2 (ignored for a new game).
enum Action { kSave = 0, kLoad = 1, kNewGame = 2 };
void hand_over(int action, int slot);
// Zero-based target while the game is asking about or writing the selected slot.
int transaction_slot();
bool navigating();
bool take_return(int &slot, int &action, bool &timed_out);
// Every frame on the game thread (D3DDevice_Swap): drives the game's page through the steps of a hand-over.
void tick();

} // namespace sm2progress
