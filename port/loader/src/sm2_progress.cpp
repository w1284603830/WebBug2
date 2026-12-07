// The game's missions, stats and save slots for the port's "progress" page (PC移植_方案与进度.md, 2026-12-05
// 「菜单第 1 批」). World XBE, IDA static analysis (work/ida/task_menu2):
//
//  * Pause pages: [[0x4F6AE0] + 16] is the interface's page list (made by sub_20FEC0). Page 0 missions (vtable
//    0x46DEE8), 1 status, 2 options, 3 save / load, 5 stats lists, 6 save slots (0x46E4A8).
//  * To-do list: page 0 + 316 holds 13 entries of 20 bytes (sub_1EAA10 shows up to 8 of them): +0 the goal's text
//    (the game's string object: +0 char *), +12 how many are needed, +16 how many are done; an entry is in use when
//    +12 > 0, done when +16 >= +12. The list stays filled while the page is closed (sub_1E4FA0 reads it for the HUD).
//  * Stats: M = page 5; category c (0..4) has [M + 14496 + 4c] lines (sub_1DED40 registers them while a level loads);
//    line i at M + 96 + 24 (120c + i): +0 label (char *), +8 type, +12 the value (float *), +16 the goal (float *,
//    types 1 and 2), +20 a text (char *, type 6). Formatting as sub_1EAF50 does it, the string table's words
//    included; done / not yet for types 1-3 (the game colours them green / yellow). Category names: the stats
//    page's header ids (sub_200600): 80, 81, 83, 84; category 0 is the status page's (77, CURRENT STATUS).
//  * Save slots: one save game (Partition1\UDATA\4156002b\<12 hex>) holds three slot files "Xbox-ESpider-Man 20..22"
//    of 49152 bytes, all zero when empty. Header: u16 year, month, day, hour, minute, second of the save, u32 at +12
//    the play time in seconds, the player's name at +46 (10 bytes). Measured on the saves of work/savename.
//  * Save / load: the actions stay the game's. The port's page hands over to the game's save page (tab 1 of the pause
//    screen = page 3: save / load / new game, then page 6: the slot), which asks its own questions (overwrite?) and
//    shows its own result. The steps are pressed through sm2_uimouse_native (select a row, then A).
#include "sm2_progress.h"

#include "common.h"
#include "sm2_gametext.h"
#include "sm2_uimouse_native.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace sm2progress {
namespace {

using namespace menuui;

constexpr uintptr_t kGame = 0x500E90, kUi = 0x4F6AE0, kLanguage = 0x4F6940;
constexpr uintptr_t kWrappedText = 0x46E990;

bool english() { return g_cfg.game_language.rfind("zh", 0) != 0; }
std::wstring T(const wchar_t *zh, const wchar_t *en) { return english() ? en : zh; }

// ---------------------------------------------------------------- raw reads (no C++ objects under __try)
struct RawGoal { const char *text; int total, done; };
struct RawLine { const char *label; int type; float value, goal; bool has_value, has_goal; const char *str; };
struct RawStats { int n[5]; RawLine line[5][120]; };

template <class T> T rd(uintptr_t a) { return *reinterpret_cast<const T *>(a); }

int read_goals(RawGoal *out, const char **note)
{
    int n = 0;
    *note = nullptr;
    __try {
        uintptr_t ui = rd<uintptr_t>(kUi);
        if (!ui) return 0;
        uintptr_t pages = rd<uintptr_t>(ui + 16);
        if (!pages) return 0;
        uintptr_t page = rd<uintptr_t>(pages);
        if (!page || rd<uintptr_t>(page) != 0x46DEE8) return 0;
        for (int e = 0; e < 13; e++) {
            uintptr_t entry = page + 316 + 20 * e;
            int total = rd<int>(entry + 12), done = rd<int>(entry + 16);
            if (total <= 0 || total > 1000000) continue;
            out[n++] = {rd<const char *>(entry), total, std::clamp(done, 0, 1000000)};
        }
        uintptr_t line = rd<uintptr_t>(page + 172); // "mi_text_description_line_01"
        if (line && rd<uintptr_t>(line) == kWrappedText) *note = rd<const char *>(line + 104);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return n;
    }
    return n;
}

bool read_stats(RawStats &r)
{
    memset(&r, 0, sizeof r);
    __try {
        uintptr_t ui = rd<uintptr_t>(kUi);
        if (!ui) return false;
        uintptr_t pages = rd<uintptr_t>(ui + 16);
        if (!pages) return false;
        uintptr_t m = rd<uintptr_t>(pages + 20);
        if (!m) return false;
        for (int c = 0; c < 5; c++) {
            int n = std::clamp(rd<int>(m + 14496 + 4 * c), 0, 120);
            for (int i = 0; i < n; i++) {
                uintptr_t l = m + 96 + 24 * (120 * c + i);
                RawLine &o = r.line[c][r.n[c]];
                o.label = rd<const char *>(l);
                o.type = rd<int>(l + 8);
                const float *v = rd<const float *>(l + 12), *g = rd<const float *>(l + 16);
                o.str = rd<const char *>(l + 20);
                __try {
                    if (v) o.value = *v, o.has_value = true;
                    if (g && (o.type == 1 || o.type == 2)) o.goal = *g, o.has_goal = true;
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                }
                r.n[c]++;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

int language()
{
    __try {
        return rd<int>(kLanguage);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// ---------------------------------------------------------------- values as the game writes them (sub_1EAF50)
std::wstring hms(int s)
{
    if (s < 0) s = 0;
    int h = std::min(s / 3600, 999);
    wchar_t b[32];
    swprintf(b, 32, L"%02d:%02d:%02d", h, s % 3600 / 60, s % 60);
    return b;
}

std::wstring decimals(float f, int places, const wchar_t *sep)
{
    wchar_t b[64];
    int d1 = (int)(f * 10.0f) % 10, d2 = (int)(f * 100.0f) % 10, d3 = (int)(f * 1000.0f) % 10;
    if (places == 2) swprintf(b, 64, L"%d%s%d%d", (int)f, sep, std::abs(d1), std::abs(d2));
    else swprintf(b, 64, L"%d%s%d%d%d", (int)f, sep, std::abs(d1), std::abs(d2), std::abs(d3));
    return b;
}

StatLine format_line(const RawLine &l, int lang)
{
    StatLine s;
    s.label = sm2text::decode(l.label);
    const float f = l.value;
    const int v = (int)f, goal = (int)l.goal;
    const bool metric = lang != 0;
    const wchar_t *sep = lang == 3 || lang == 4 || lang == 5 ? L"," : L".";
    switch (l.type) {
    case 0: s.value = std::to_wstring(v); break;
    case 1:
        s.value = std::to_wstring(v) + L" / " + std::to_wstring(goal);
        s.state = v >= goal ? 1 : 2;
        break;
    case 2:
        s.value = sm2text::format(16, v); // LEVEL %d
        s.state = v >= goal ? 1 : 2;
        break;
    case 3:
        s.value = sm2text::text(v ? 85 : 86); // ACQUIRED / NOT ACQUIRED
        s.state = v ? 1 : 2;
        break;
    case 4: s.value = hms(v); break;
    case 5: s.value = sm2text::format(87, v); break; // %d HITS
    case 6: s.value = sm2text::decode(l.str); break;
    case 7: s.value = metric ? sm2text::format(89, (int)((float)v * 1.609f)) : sm2text::format(88, v); break; // KPH / MPH
    case 8: s.value = metric ? sm2text::format(91, (int)((float)v * 0.305f)) : sm2text::format(90, v); break; // M / FT
    case 9: s.value = decimals(f, 2, sep) + L"%"; break;
    case 10: s.value = decimals(metric ? f * 1.609f : f, 3, sep) + L" " + sm2text::text(92); break;
    case 11: s.value = decimals(f, 3, sep); break;
    default: s.value = std::to_wstring(v); break;
    }
    if (!l.has_value && l.type != 6) s.value = L"\x2014";
    return s;
}

// ---------------------------------------------------------------- save slots
struct SlotFile { bool used = false; uint16_t date[6] = {}; uint32_t play = 0; char name[11] = {}; };

std::wstring save_dir()
{
    std::wstring hdd = host_full_path(g_cfg.hdd_dir.empty() ? g_cfg.port_dir + L"\\savedata" : g_cfg.hdd_dir); // as k_file
    std::wstring base = hdd + L"\\Partition1\\UDATA\\4156002b\\";
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((base + L"*").c_str(), &fd);
    std::wstring found;
    if (h == INVALID_HANDLE_VALUE) return found;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
        std::wstring dir = base + fd.cFileName;
        if (GetFileAttributesW((dir + L"\\Xbox-ESpider-Man 20").c_str()) != INVALID_FILE_ATTRIBUTES) {
            found = dir;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

SlotFile read_slot(const std::wstring &dir, int i)
{
    SlotFile s;
    if (dir.empty()) return s;
    std::wstring path = dir + L"\\Xbox-ESpider-Man 2" + std::to_wstring(i);
    FILE *f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) return s;
    uint8_t h[64] = {};
    size_t got = fread(h, 1, sizeof h, f);
    fclose(f);
    if (got < 58) return s;
    for (uint8_t b : h)
        if (b) s.used = true;
    if (!s.used) return s;
    memcpy(s.date, h, sizeof s.date);
    memcpy(&s.play, h + 12, 4);
    memcpy(s.name, h + 46, 10);
    return s;
}

// ---------------------------------------------------------------- hand-over
int g_action = -1, g_slot = 0, g_stage = 0;
int g_return_action = -1, g_return_slot = 0;
bool g_timed_out = false;
ULONGLONG g_deadline;

} // namespace

void read(MenuState &s)
{
    // missions
    RawGoal raw[13];
    const char *note = nullptr;
    int n = read_goals(raw, &note);
    s.goals.clear();
    for (int i = 0; i < n; i++) {
        Goal g;
        g.text = sm2text::decode(raw[i].text);
        g.total = raw[i].total;
        g.done = std::min(raw[i].done, raw[i].total);
        if (!g.text.empty()) s.goals.push_back(g);
    }
    s.todo_title = sm2text::text(156); // TO-DO LIST
    if (s.todo_title.empty()) s.todo_title = T(L"\x5F85\x529E\x6E05\x5355", L"To-do list"); // 待办清单
    s.todo_note = sm2text::decode(note);

    // stats
    static RawStats st; // 16 KB: not on the game thread's stack
    s.groups.clear();
    if (read_stats(st)) {
        const int names[5] = {77, 80, 81, 83, 84}; // CURRENT STATUS, COMBAT / LOCOMOTION UPGRADES, AWARDS, GAME STATS
        const int lang = language();
        for (int c = 0; c < 5; c++) {
            StatGroup g;
            g.name = sm2text::text(names[c]);
            for (int i = 0; i < st.n[c]; i++) g.lines.push_back(format_line(st.line[c][i], lang));
            if (!g.lines.empty()) s.groups.push_back(std::move(g));
        }
    }

    // save slots
    std::wstring dir = save_dir();
    s.slots.assign(3, SaveSlot{});
    int newest = -1;
    uint64_t newest_key = 0;
    for (int i = 0; i < 3; i++) {
        SlotFile f = read_slot(dir, i);
        if (!f.used) continue;
        SaveSlot &o = s.slots[i];
        o.name = sm2text::decode(f.name, 10);
        if (o.name.empty()) o.name = T(L"\x5B58\x6863 ", L"Save ") + std::to_wstring(i + 1); // 存档
        o.detail = T(L"\x6E38\x620F\x65F6\x95F4 ", L"Play time ") + hms((int)f.play); // 游戏时间
        wchar_t b[64];
        swprintf(b, 64, L"%04u-%02u-%02u  %02u:%02u", f.date[0], f.date[1], f.date[2], f.date[3], f.date[4]);
        o.date = b;
        uint64_t key = ((uint64_t)f.date[0] << 40) | ((uint64_t)f.date[1] << 32) | ((uint64_t)f.date[2] << 24) |
                       ((uint64_t)f.date[3] << 16) | ((uint64_t)f.date[4] << 8) | f.date[5];
        if (key > newest_key) newest_key = key, newest = i;
    }
    if (newest >= 0) s.slot = newest;
    logf("[progress] %d goals, %d stat groups, save slots %s%s%s (%s)", (int)s.goals.size(), (int)s.groups.size(),
         s.slots[0].name.empty() ? "-" : "1", s.slots[1].name.empty() ? "-" : "2", s.slots[2].name.empty() ? "-" : "3",
         dir.empty() ? "no save game" : narrow(dir).c_str());
}

bool has_save()
{
    std::wstring dir = save_dir();
    for (int i = 0; i < 3; i++)
        if (read_slot(dir, i).used) return true;
    return false;
}

void hand_over(int action, int slot)
{
    namespace nat = sm2ui::native;
    const auto p = nat::current();
    g_action = action;
    g_slot = std::clamp(slot, 0, 2);
    g_stage = 0;
    g_return_action = -1;
    g_timed_out = false;
    if (!p.front && p.id == 6 && p.object) {
        if (*reinterpret_cast<const int *>(p.object + 228) == action && action != kNewGame) g_stage = 1;
        else nat::button(p, nat::B);
    }
    g_deadline = GetTickCount64() + 8000;
    static const char *names[] = {"save", "load", "new game"};
    logf("[progress] the game's save page: %s%s", names[std::clamp(action, 0, 2)],
         action == kNewGame ? "" : (std::string(" slot ") + std::to_string(g_slot + 1)).c_str());
}

int transaction_slot() { return g_action >= 0 && g_action != kNewGame && g_stage == 2 ? g_slot : -1; }
bool navigating() { return g_action >= 0 && g_stage < 2; }
bool take_return(int &slot, int &action, bool &timed_out)
{
    if (g_return_action < 0) return false;
    slot = g_return_slot;
    action = g_return_action;
    timed_out = g_timed_out;
    g_return_action = -1;
    return true;
}

void tick()
{
    if (g_action < 0) return;
    namespace nat = sm2ui::native;
    const nat::Page p = nat::current();
    // The native answer handler rebuilds page 6 with slot 1 focused. Restore only the
    // selection that originated this transaction, once, when the game returns to its list.
    if (g_stage == 2) {
        if (p.id == 7 && !p.front) return;
        if (p.id == 6 && p.object && !p.front && g_action != kNewGame) {
            nat::select(p, nat::Hit{nat::Kind::Row, g_slot, 0, 0, 0, 0});
            if (g_cfg.background) logf("[progress] returned to slot %d", g_slot + 1);
        }
        if (!p.front && (p.id == 3 || p.id == 6)) {
            g_return_action = g_action;
            g_return_slot = g_slot;
        }
        g_action = -1;
        return;
    }
    if (GetTickCount64() > g_deadline) {
        logf("[progress] save navigation timed out at step %d", g_stage);
        g_return_action = g_action;
        g_return_slot = g_slot;
        g_timed_out = true;
        g_action = -1;
        return;
    }
    if (!p.object || p.front) return;
    if (g_stage == 0 && p.id == 3) {
        nat::confirm(p, nat::Hit{nat::Kind::Row, g_action, 0, 0, 0, 0});
        logf("[progress] save page: row %d chosen (now page %d)", g_action, nat::current().id);
        if (g_action == kNewGame) g_stage = 2;
        // the slot list comes after the game's "checking hard disk" box (page 7), seen up for 9.5 s
        else g_stage = 1, g_deadline = GetTickCount64() + 30000;
    } else if (g_stage == 1 && p.id == 6) {
        nat::confirm(p, nat::Hit{nat::Kind::Row, g_slot, 0, 0, 0, 0});
        logf("[progress] save page: slot %d chosen (now page %d)", g_slot + 1, nat::current().id);
        g_stage = 2;
    }
}

} // namespace sm2progress
