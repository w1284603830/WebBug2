// The port's own menus (pause menu, options, confirmation): what they show and how they look. Input handling and the
// link to the game live elsewhere; this file only turns a MenuState into a picture and the clickable boxes.
#pragma once

#include "menu_canvas.h"

#include <string>
#include <vector>

namespace menuui {

// Progress: the game's own missions, stats and save/load pages redrawn as tabs of one page. Title: the port's menu
// over the game's title screen.
// Shop, Result, Message: the game's own pages of batch 2 redrawn over the game's page (sm2_pages.h reads them).
enum class Page { Pause, Options, Confirm, Progress, Title, Shop, Result, Message, Bindings, Guide, Cinema };
enum class Device { KeyboardMouse, Gamepad }; // which hints to show (the last device used)

struct PauseItem {
    std::wstring label;
    std::wstring note;      // one line under the info card when hovered
    bool sub = false;       // opens a page (chevron)
    bool danger = false;    // red highlight (quit)
    bool gap_before = false;
};

struct Goal { std::wstring text; int done = 0, total = 1; };

struct OptionRow {
    enum Kind { Section, Slider, Toggle, Choice, Action, Status } kind = Toggle;
    std::wstring label;
    std::wstring desc;
    std::vector<std::wstring> choices;      // Choice
    std::vector<std::wstring> choice_desc;  // Choice: one line per choice (description column)
    int index = 0, def_index = 0;           // Choice / Toggle (0 off, 1 on)
    float value = 0, vmin = 0, vmax = 1, def_value = 0;
    std::wstring value_text;                // Slider / Status / Action text
    bool restart = false;                   // takes effect after a restart
    int light = 0;                          // Status: 0 none, 1 green (connected), 2 grey (nothing there)
};

struct OptionTab {
    std::wstring name;
    std::vector<OptionRow> rows;
};

// one line of the game's stats page: its label and value as the game formats them
struct StatLine {
    std::wstring label, value;
    int state = 0; // 0 a plain number, 1 done (the game's green), 2 not yet (the game's yellow)
};
struct StatGroup {
    std::wstring name;
    std::vector<StatLine> lines;
};
// a save slot as the game's save page lists it
struct SaveSlot {
    std::wstring name;   // the save's name, empty: an empty slot
    std::wstring detail; // a second line (what the game knows of it)
    std::wstring date;   // the game's date and time of the save
};

// an upgrade of the game's shop
struct ShopCard {
    std::wstring category, name, state, desc;
    int cost = 0;
    int status = 0; // 0 can buy, 1 owned, 2 too few hero points, 3 not available yet
};
// a line of the game's results page
struct ResultLine {
    std::wstring label, value;
    int style = 0; // 0 a stat line, 1 a smaller line under the one before, 2 good (green), 3 a heading
};

struct BindingRow {
    int action = 0;
    std::wstring name, original, value[2];
};
struct BindingPage {
    bool pad = false, listening = false, playstation = false;
    int group = 0, row = 0, slot = 0;
    std::vector<std::wstring> groups;
    std::vector<BindingRow> rows;
    std::wstring notice, missing;
};

struct MenuState {
    Page page = Page::Pause;
    Device device = Device::KeyboardMouse;
    int pad_hints = -1;
    bool ps_hints = false;
    bool show_pad() const { return pad_hints < 0 ? device == Device::Gamepad : pad_hints != 0; }
    float open = 1;                  // 0..1 opening animation
    float mouse_x = -1, mouse_y = -1;
    bool cursor = true;
    bool english = false;            // the page's own words in English (the caller gives every other text)

    // pause
    std::vector<PauseItem> items;
    int hover = 0;
    std::wstring chapter, district, version;
    std::vector<Goal> goals;
    std::wstring hero_points, play_time, completion;

    BindingPage bindings;
    int guide_device = 0; // keyboard, Xbox, PlayStation
    std::wstring guide_layout, guide_swing;
    std::vector<BindingRow> guide_rows;

    // options
    std::vector<OptionTab> tabs;
    int tab = 0, tab_hover = -1;
    int row = -1;                    // hovered row
    int scroll = 0;                  // first row shown (kept by the caller: HitMap::scroll after each draw)
    bool reset_hover = false;

    // progress: tabs (missions, stats, save / load)
    std::vector<std::wstring> prog_tabs;
    int prog_tab = 0, prog_tab_hover = -1;
    std::wstring todo_title, todo_note; // missions: the game's heading and line above its list
    std::vector<StatGroup> groups;      // stats
    int group = 0, group_hover = -1;
    int line_scroll = 0;                // stats: first line shown (HitMap::line_scroll after each draw)
    std::vector<SaveSlot> slots;        // save / load
    int slot = 0;                       // the chosen slot
    int slot_button = -1;               // hovered button of the chosen slot: 0 save, 1 load
    bool newgame_hover = false;
    std::wstring save_note;             // the last result (saved, loaded, failed)
    bool save_note_ok = true;

    // title (items, hover and version as on the pause page)
    bool title_backdrop = false;        // previews: draw the background frame itself (in game the game's frame is under)
    std::wstring credit;                // the Chinese release's credit line, kept on the title

    // shop (its buy question drawn over it while shop_asking)
    std::wstring shop_title, shop_points_label, shop_help;
    int shop_points = 0;
    std::vector<ShopCard> shop_items;
    int shop_sel = 0, shop_hover = -1;
    int shop_scroll = 0;                // first row of tiles shown (HitMap::shop_scroll after each draw)
    bool shop_asking = false;
    std::wstring shop_question;
    std::vector<std::wstring> shop_answers;
    int shop_answer = 0;
    bool buy_hover = false;

    // results: 0 mission complete, 1 race, 2 mission failed
    int result_kind = 0;
    std::wstring result_title, result_subtitle, result_total_label, result_total_value, result_banner;
    bool result_banner_warn = false; // race tie: banner shown in red/crimson instead of green
    std::vector<ResultLine> result_lines;
    std::vector<std::wstring> result_choices; // failed: retry / restart the chapter; others: continue
    int result_sel = 0, result_hover = -1;

    // message box (over whatever the game shows; no answers = the game is busy)
    std::wstring msg_title, msg_text;
    std::vector<std::wstring> msg_answers;
    int msg_sel = 0, msg_hover = -1;
    float busy_phase = 0;               // the busy marker's animation (0..1, the caller advances it)

    // confirm (drawn over the page below it)
    Page under = Page::Pause;
    std::wstring confirm_title, confirm_body, confirm_ok, confirm_cancel;
    bool confirm_danger = false;
    int confirm_hover = 1;           // 0 ok, 1 cancel
};

// clickable boxes found while drawing (canvas pixels)
struct HitMap {
    std::vector<Box> items;     // pause items
    std::vector<Box> tabs;      // options tabs
    std::vector<Box> rows;      // options rows (sections get an empty box)
    std::vector<Box> left, right; // per row: the ‹ › arrows of choices / the slider track in left
    Box reset, ok, cancel, back;
    int scroll = 0;             // options: the first row drawn (the selected row is always shown)
    bool overflow = false;      // options: some rows of the tab are scrolled out
    std::vector<Box> groups;    // progress, stats: the groups on the left
    std::vector<Box> slots;     // progress, save / load: the slot cards
    Box slot_save, slot_load, newgame; // the chosen slot's buttons, new game
    int line_scroll = 0;        // progress, stats: the first line drawn
    int line_fit = 0;           // progress, stats: how many lines the list shows (a page for ← →)
    std::vector<Box> shop_tiles; // shop: the item tiles (index = item; items scrolled out get an empty box)
    std::vector<Box> icons;      // shop: where the caller puts the game's icons (index = item; the last = the big one)
    int icon_big = -1;           // shop: the item whose icon goes in icons.back()
    Box buy;                     // shop: the buy button
    int shop_scroll = 0, shop_cols = 1;
    std::vector<Box> answers;    // the answers of the message box, the buy question or the results page
};

void draw(Canvas &c, const MenuState &s, HitMap &hit);
// the arrow pointer alone (its tip at x, y), for a separate small texture moved by the mouse
void draw_cursor(Canvas &c, float x, float y, float u);

// The game's name-entry page (sm2_uimouse.cpp), redrawn as a whole page of its own over everything: at boot (a new
// game from the title) and from the pause screen's save page (new game). The game's page stays underneath and does
// the work: the cells are its items (0-25 A-Z, 26-34 1-9, 35 0, 36 space, 37 clear, then at boot 38 continue without
// saving and 39 start, from the pause screen 39 start and 40 cancel); a controller moves its selection, the mouse
// picks an item, the keyboard types through the page's own handlers.
constexpr int kNameItems = 41;
constexpr int kNameNoSave = 38, kNameStart = 39, kNameCancel = 40;
struct NameState {
    std::wstring text;        // the name as the game holds it (A-Z, 0-9, space; the default may be localized)
    bool selected = false;     // the game's default name: the next key replaces it
    bool pad = false;          // a controller: the game's selection is shown, with the controller's buttons
    bool ps = false;           // PlayStation button pictures
    int grid_selection = -1;   // the game's selected item
    std::vector<std::wstring> pad_keys; // the physical buttons (Xbox names) for select, delete, start, back
    bool back = false;         // the game's legend has B (back): the boot page goes back to the title, the other to saves
    uint64_t grid_mask = 0;    // the page's enabled items (which buttons it has: boot or pause screen)
    int length = 0, limit = 10; // bytes in the game's buffer
    int notice = 0;            // the line under the box: 0 what to type, 1 not a letter or digit, 2 the name is full
    int hover = -1;            // the item under the mouse
    bool english = false;
    bool from_pause() const { return (grid_mask >> kNameCancel) & 1; } // start and cancel instead of no-save and start
};
struct NameHit {
    Box cells[kNameItems];     // canvas pixels (draw_name_box hands them on as fractions of the frame); w = 0: none
    bool caret = false;        // drawn by the caller (it blinks): canvas pixels
    float caret_x = 0, caret_y = 0, caret_w = 0, caret_h = 0;
};
void draw_name(Canvas &c, const NameState &s, NameHit &hit);
// The plain backdrop of the port's pages (navy, a web in the corner), over the whole canvas: also shown while the
// game's own front end changes pages between the title and the start of a game (sm2_menu.cpp draw_front_backdrop).
void draw_page_backdrop(Canvas &c);

// Batch 3: PC-rendered Chinese subtitles (backdrop / size / position), redrawn tutorial card and loading screen.
struct SubtitleState {
    std::vector<std::wstring> lines; // decoded lines of the active subtitle cue
    int bg = 1;                      // 0 off (outline + shadow), 1 translucent box, 2 dark box
    int size = 1;                    // 0 small, 1 standard, 2 large
    int pos = 1;                     // 0 low, 1 standard, 2 high
    float lift_u = 0;                // extra upward offset in layout units (1 u = 1 px at 1080p)
    bool full_frame = false;         // preview: draw over canvas backdrop; in-game: compact texture
};
float subtitle_bottom_u(int pos);
void wrap_english_caption(Canvas &c, SubtitleState &s, float max_w);
void measure_subtitles(Canvas &c, const SubtitleState &s, float max_w, int &out_w, int &out_h);
void draw_subtitles(Canvas &c, const SubtitleState &s);

struct TutorialToken {
    enum Kind { Text, Key, PadFace, PadShoulder, Mouse, Newline } kind = Text;
    std::wstring label; // Text, Key ("Ctrl", "Space"), PadFace ("A"/"B"/"X"/"Y"), PadShoulder ("LT"/"LB"/"LS")
    int mouse_which = 0; // Mouse: 0 LMB, 1 RMB, 2 wheel
    uint32_t pad_color = 0; // PadFace: optional override color (0 = Xbox default A/B/X/Y)
};
struct TutorialCardState {
    std::vector<TutorialToken> tokens;
    bool english = false;
    bool full_frame = false; // preview: draw over canvas backdrop at bottom center; in-game: compact texture
};
void measure_tutorial_card(Canvas &c, const TutorialCardState &s, float max_w, int &out_w, int &out_h);
void draw_tutorial_card(Canvas &c, const TutorialCardState &s);

struct LoadingUiState {
    std::wstring caption;   // 加载中…… / LOADING...
    std::wstring subtitle;  // optional context (chapter / district / tip)
    float progress = -1.0f; // 0..1 when known, <0 indeterminate
    float phase = 0.0f;     // 0..1 spinner phase
    bool english = false;
};
void draw_loading_screen(Canvas &c, const LoadingUiState &s);

} // namespace menuui
