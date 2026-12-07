// The game's own pages of menu batch 2 (shop, mission results, race results, mission failed, message boxes) read for
// the port's redrawn pages, and the actions that drive the game's page underneath (sm2_pages.cpp).
// Everything here runs on the game thread (D3DDevice_Swap or the game's input poll). Texts are decoded with
// sm2text::decode (the Chinese atlas order, sm2_gametext.h).
//
// Contract between the front end (Claude: sm2_menu*, menu/*) and the native side (sm2_pages.cpp). Change it only
// together; add fields at the end of a struct.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct IDirect3DTexture9;

namespace sm2pages {

enum class Kind {
    None,
    Shop,    // the upgrade shop (pause system page 9), its buy question included (Shop::asking)
    Result,  // mission complete (the results page with its stat lines and hero point total)
    Race,    // race / challenge results (best time, your time, new record)
    Failed,  // mission failed: retry / restart the chapter
    Message, // a message box with one answer (OK) or none (the game is busy: "checking hard disk")
    Choice,  // a message box with two answers (yes / no)
    Cinema,
};

struct ShopItem {
    std::wstring category; // the line above the name (英雄升级 …)
    std::wstring name;     // 摆荡速度 1 级
    std::wstring state;    // the game's state line (未获得 / 已获得 / why it is locked)
    std::wstring desc;     // 提高你的摆荡速度
    int cost = 0;          // hero points
    int status = 0;        // 0 can buy, 1 owned, 2 too few hero points, 3 not available yet
    IDirect3DTexture9 *icon = nullptr; // the game's own icon as a host texture (null: none); valid this frame only
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1; // the icon's part of that texture
    std::wstring price_text, availability; // separate native lines: COSTS ... / PURCHASED or NOT AVAILABLE
};

struct Shop {
    std::wstring title;        // 升级商店
    std::wstring points_label; // 当前英雄点数
    int points = 0;
    std::wstring help;         // 在上方选择物品以查看说明，满足条件即可购买。
    std::vector<ShopItem> items; // in the game's order (the strip)
    int selected = 0;
    bool asking = false;       // the buy question is up
    std::wstring question;     // 购买此升级？
    std::vector<std::wstring> answers; // 是 / 否
    int answer = 0;
    std::wstring empty_text; // NO ITEMS AVAILABLE, in the price field of an empty store
};

struct Line {
    std::wstring label, value;
    int style = 0; // 0 a stat line, 1 a smaller line under the one before, 2 good (the game's green), 3 a heading
};

struct Result {
    std::wstring title;    // 任务完成 / 竞速结果 / 任务失败
    std::wstring subtitle; // the game's small line (MISSION COMPLETE …)
    std::vector<Line> lines;
    std::wstring total_label, total_value; // 累计获得英雄点数 250
    std::wstring banner;   // 新纪录！ (empty: none)
    std::vector<std::wstring> choices; // failed: 重试任务 / 重新开始本章; race: 确定 when visible
    int selected = -1;
    uint32_t accent_argb = 0; // native foreground of the mission total, or the race time/outcome (also distinguishes a tie)
};

struct Message {
    std::wstring text;                 // the box's text (the game's own wrapping removed)
    std::vector<std::wstring> answers; // 确定, or 是 / 否; empty: the game is busy, no answer yet
    int selected = 0;
};

struct State {
    Kind kind = Kind::None;
    Shop shop;
    Result result;   // Result, Race, Failed
    Message message; // Message, Choice
    uint32_t serial = 0; // changes when another page (or another instance of the same page) comes up
};

// Which of these pages is up now and what it shows. False (kind None) when none is up.
bool read(State &out);
bool cinema_list();
bool covered();
bool playing_film();

// The game's own input on the page that is up (as its buttons would do it):
void select(int index); // shop item, answer of the buy question / message box, failed choice
void confirm();         // A on the current selection
void back();            // B (leave the shop, no to a question that has one)

// Tests: the state in the log ("[pages] ...") whenever it changes.
void trace(const State &s);

} // namespace sm2pages
