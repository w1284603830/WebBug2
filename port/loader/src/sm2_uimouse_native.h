#pragma once
#include <cstdint>
#include <vector>

namespace sm2ui::native {
enum Button { Start = 1, Up, Down, Left, Right, A, B, X, Y, LT, RT };
enum class Kind { Row, Tab, Hint, Title, ShopItem, ShopAnswer, Continue, MapLegend };
struct Page {
    uintptr_t system = 0, object = 0;
    int id = -1, mode = 0;
    bool front = false;
    bool naming() const;
    bool name_box() const; // the boot name entry (item 38: continue without saving), not the pause screen's (40: cancel)
    bool map() const { return id == -3 && object != 0; }
    bool skip() const { return id == -4 && object != 0; }
    bool operator==(const Page &) const = default;
};
struct Hit {
    Kind kind;
    int index;
    float l, t, r, b;
};
bool install();
Page current();
bool gameplay_mouse_allowed();
void next_frame(bool collect);
void layout(const Page &page, std::vector<Hit> &hits);
int selection(const Page &page);
bool select(const Page &page, const Hit &hit);
void confirm(const Page &page, const Hit &hit);
void button(const Page &page, Button code);
void wheel(const Page &page, const Hit *hit, int delta);
void map_bar_ready(bool ready);
bool custom_map_visible();
bool map_legend_open();
void toggle_map_legend();
void map_frame(const Page &page, unsigned frame);
void cancel_map_input();
void map_pan(float dx, float dy, unsigned frame);
void character(const Page &page, char key);
// The name the page holds: bytes as the game stores them (A-Z, 0-9, space once typed; the default can be localized
// font bytes) and whether it is still the untouched default, which the next key or Backspace clears.
struct Name { char bytes[16]; int length; bool untouched; };
bool name(const Page &page, Name &out);
// The game's front end (title, the boot save pages, the name page): its state (+76; 3 = the title) and page (+24)
// with the page's vtable. state -1: no front end (in the game).
struct Front { int state = -1, id = -1; uintptr_t vt = 0; };
Front front();
void trace(const Page &page, unsigned frame);
bool fixture(const char *name);
}
