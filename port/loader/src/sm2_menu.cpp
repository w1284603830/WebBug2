// The port's pause menu (see sm2_menu.h). Design: work/menu_design (offline previews: tools/menu_preview).
//
// How it joins the game (World XBE, IDA static analysis, PC移植_方案与进度.md "新暂停菜单"):
//  * Every gameplay frame the HUD update sub_20D320 calls sub_1EEB40, which reads control 204 (START) and, when it was
//    just pressed and no movie, loading, dialog or death is in the way, calls sub_26ACA0(game) at 0x1EED96: pause the
//    game and open interface page 0 (missions). That call comes here instead. When the game would really show its
//    pause screen (the same checks sub_26ACA0 makes), the port's menu opens at the next D3DDevice_Swap; otherwise
//    the game's own function runs as before.
//  * The interface object dword_4F6AE0 (vtable 0x46F3D8) opens a page with vtable +72 = sub_20F0F0(this, fx, page,
//    keep_running, 0, 0); with keep_running 0 it also pauses the game (sub_26ACA0). Pages: 0 missions, 1 stats,
//    2 options, 3 save / load (the pause screen's tabs, switched with LB / RB there).
//  * Save data [dword_500E90 + 288]: +872 hero points (sub_3136F0 reads it as HERO_POINTS).
// While the menu is open the game thread stays in D3DDevice_Swap and the game's clock stands still (timing_pause).
// The page is drawn by menu/ (Direct2D into a WIC bitmap, software) only when something changed, uploaded to one
// texture and drawn over the frame with the pointer as a second small texture.
#include "sm2_menu.h"
#include "sm2_uimouse_test.h"

#include "audio/output.h"
#include "common.h"
#include "d3d/device.h"
#include "d3d/draw.h"
#include "d3d/host.h"
#include "input/gamepads.h"
#include "menu/menu_canvas.h"
#include "menu/menu_pages.h"
#include "settings.h"
#include "sm2_batch3.h"
#include "sm2_control_text.h"
#include "sm2_game_options.h"
#include "sm2_spoken_controls.h"
#include "sm2_map_bar.h"
#include "sm2_city_map.h"
#include "sm2_pages.h"
#include "sm2_progress.h"
#include "sm2_prompts.h"
#include "sm2_subtitles.h"
#include "sm2_uimouse_native.h"
#include "timing.h"
#include "xbe.h"
#include "sm2_ini.h"

#include <windows.h>
#include <d3d9.h>
#include <xinput.h>
#include <xmmintrin.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace sm2menu {
namespace {

using namespace menuui;

// ---------------------------------------------------------------- the game (World XBE)
constexpr uintptr_t kGame = 0x500E90;      // game object: +288 save data, +487 / +498 pause state
constexpr uintptr_t kUi = 0x4F6AE0;        // interface pages: +24 open page (-1 none), +99 a dialog is up
constexpr uintptr_t kHud = 0x4F6ADC;       // in-game overlay: [+52]+44, [+84]+20472 / +20473 block pausing
constexpr uintptr_t kScene = 0x4F6AE8;     // [+30]: blocks pausing
constexpr uintptr_t kInGame = 0x4B1B70;    // byte: gameplay is running
constexpr uintptr_t kStartCall = 0x1EED96; // E8 rel32 -> sub_26ACA0
constexpr uintptr_t kPauseGame = 0x26ACA0; // __thiscall(game): pause, open page 0
constexpr unsigned kOpenPage = 72;         // interface vtable (sub_20F0F0): open(1 = the tabbed pause screen, tab, ...)
constexpr uintptr_t kNextTab = 0x20DE20;   // __thiscall(ui, char next): the pause screen's L / R (page, tab bar, sound)
constexpr unsigned kSaveData = 288, kHeroPoints = 872;
// The pause screen's tabs ([ui+68] vector, current index ui+88): opened at tab N, the game still resets its tab bar to
// tab 0 (sub_20DEC0), so a page other than the first is reached as the player does, with one R from the tab before it.
enum GamePage { kMissions = 0, kSaveLoad = 1, kGameOptions = 2, kStats = 3 };

uint8_t *global(uintptr_t a) { return *reinterpret_cast<uint8_t **>(a); }
template <class T> T at(const uint8_t *p, unsigned off) { return *reinterpret_cast<const T *>(p + off); }

// What sub_26ACA0 checks before it opens the pause screen (its other branches only dim the picture or resume).
bool pause_screen_allowed(uint8_t *game)
{
    uint8_t *ui = global(kUi), *hud = global(kHud), *scene = global(kScene);
    if (!game || !ui || !hud || !scene || !*reinterpret_cast<uint8_t *>(kInGame)) return false;
    if (at<uint8_t>(game, 487) || at<uint8_t>(scene, 30) || at<uint8_t>(game, 498)) return false;
    if (at<int32_t>(ui, 24) >= 0 || at<uint8_t>(ui, 99)) return false; // a page or a dialog is already up
    uint8_t *h52 = at<uint8_t *>(hud, 52), *h84 = at<uint8_t *>(hud, 84);
    if (!h52 || at<uint8_t>(h52, 44)) return false;
    if (h84 && (at<uint8_t>(h84, 20472) || at<uint8_t>(h84, 20473))) return false;
    return true;
}

// Game thread, at the end of the frame (D3DDevice_Swap): the game's interface page, as its pause screen opens it.
void open_game_page(int page)
{
    uint8_t *ui = global(kUi);
    if (!ui) return;
    using Open = uint8_t(__thiscall *)(uint8_t *, uint8_t, int, uint8_t, uint8_t, uint8_t);
    using NextTab = uint8_t(__thiscall *)(uint8_t *, uint8_t);
    Open open = at<Open>(at<uint8_t *>(ui, 0), kOpenPage);
    int first = page > 0 ? page - 1 : 0;
    open(ui, 1, first, 0, 0, 0); // a4 = 0: it pauses the game itself (sub_26ACA0), as START does
    if (page != first) reinterpret_cast<NextTab>(kNextTab)(ui, 1);
    uint8_t *tb = at<uint8_t *>(ui, 68), *te = at<uint8_t *>(ui, 72);
    logf("[menu] the game's pause screen, tab %d of %d (asked %d)", at<int32_t>(ui, 88), tb ? (int)((te - tb) / 4) : 0, page);
}

bool readable(const void *p, size_t n)
{
    MEMORY_BASIC_INFORMATION mi = {};
    if (!p || !VirtualQuery(p, &mi, sizeof mi) || mi.State != MEM_COMMIT || (mi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return false;
    return (uintptr_t)p + n <= (uintptr_t)mi.BaseAddress + mi.RegionSize;
}

// The lines of the game's own stats page: the level's script registers them while it loads (native sub_2F18F0 ->
// sub_1DED40) into M = [[ui + 16] + 20]. Category c (0..4) has [M + 14496 + 4c] lines; line i of category c is at
// M + 96 + 24 * (120c + i): +0 its label (a string of the game's text table), +8 the value's type (sub_1EAF50 formats
// it), +12 the address of the script global it shows (a float). Category 0: hero points, play time (seconds),
// completion (percent). A line is found by its label: the game's text for id N is [[[game + 232]] + 808 + 4N]
// (sub_1E6990), the pointer the native stored. These are the game's own text numbers (checked in game, English and
// Chinese: 485 HERO POINTS, 497 GAMEPLAY TIME, 561 PERCENT GAME COMPLETE), not the numbering of loc/text.
constexpr int kTextPlayTime = 497, kTextCompletion = 561;

const float *status_value(int text_id)
{
    uint8_t *game = global(kGame), *ui = global(kUi);
    if (!game || !ui) return nullptr;
    const uint8_t *texts = at<uint8_t *>(game, 232);
    if (!readable(texts, 4) || !readable(at<uint8_t *>(texts, 0) + 808 + 4 * text_id, 4)) return nullptr;
    uint32_t label = at<uint32_t>(at<uint8_t *>(texts, 0), 808 + 4 * text_id);
    const uint8_t *models = at<uint8_t *>(ui, 16);
    if (!label || !readable(models + 20, 4)) return nullptr;
    const uint8_t *m = at<uint8_t *>(models, 20);
    if (!readable(m, 14496 + 5 * 4)) return nullptr;
    for (int c = 0; c < 5; c++) {
        int n = at<int32_t>(m, 14496 + 4 * c);
        for (int i = 0; i < n && i < 120; i++) {
            const uint8_t *line = m + 96 + 24 * (120 * c + i);
            if (at<uint32_t>(line, 0) != label) continue;
            const float *v = at<const float *>(line, 12);
            return readable(v, 4) ? v : nullptr;
        }
    }
    return nullptr;
}

std::wstring play_time()
{
    const float *v = status_value(kTextPlayTime);
    if (!v || !(*v >= 0) || *v > 360000000.0f) return L"";
    unsigned s = (unsigned)*v;
    wchar_t b[32];
    swprintf(b, 32, L"%02u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
    return b;
}

std::wstring completion()
{
    const float *v = status_value(kTextCompletion);
    if (!v || !(*v >= 0) || *v > 100.5f) return L"";
    wchar_t b[32];
    const float f = *v; // as the game's page shows it: two digits cut, not rounded (sub_1EAF50 type 9)
    swprintf(b, 32, L"%d.%d%d%%", (int)f, (int)(f * 10.0f) % 10, (int)(f * 100.0f) % 10);
    return b;
}

std::wstring hero_points()
{
    uint8_t *game = global(kGame);
    uint8_t *save = game ? at<uint8_t *>(game, kSaveData) : nullptr;
    if (!save) return L"";
    int v = at<int32_t>(save, kHeroPoints);
    if (v < 0 || v > 99999999) return L"";
    std::wstring s = std::to_wstring(v), out;
    for (size_t i = 0; i < s.size(); i++) {
        if (i && (s.size() - i) % 3 == 0) out += L',';
        out += s[i];
    }
    return out;
}

// ---------------------------------------------------------------- state shared with the game's threads
std::atomic<bool> g_open_request{false}, g_open{false}, g_release_wait{false};
// The map item: Back (control 131) in gameplay opens the game's map screen (it stays until B), so once the menu has
// closed and its keys are let go the game reads Back as pressed for a moment (map_press).
std::atomic<bool> g_map_press{false};
std::atomic<ULONGLONG> g_map_until{0};
std::atomic<ULONGLONG> g_release_deadline{0};
bool g_installed;
struct Boot { // the settings the game started with (rows that need a restart compare with these)
    bool fps60 = false, widescreen = false, mouse_look = false;
    int speakers = 2;
    std::string lang;
} g_boot;
ULONGLONG g_first_swap; // ms; the time base of --menu-script

bool english() { return g_boot.lang.rfind("zh", 0) != 0; }
std::wstring T(const wchar_t *zh, const wchar_t *en) { return english() ? en : zh; }

// ---------------------------------------------------------------- tests: scripted steps
struct Step {
    double at;
    std::string what;
    float x = 0, y = 0;
    std::string argument;
};
std::vector<Step> g_script;
size_t g_script_next;
std::mutex g_script_lock;

std::vector<Step> script_due()
{
    std::vector<Step> due;
    if (!g_first_swap) return due;
    std::lock_guard<std::mutex> lk(g_script_lock);
    double t = (GetTickCount64() - g_first_swap) / 1000.0;
    while (g_script_next < g_script.size() && g_script[g_script_next].at <= t) due.push_back(g_script[g_script_next++]);
    return due;
}

// ---------------------------------------------------------------- devices
typedef DWORD(WINAPI *PFN_XGet)(DWORD, XINPUT_STATE *);
typedef DWORD(WINAPI *PFN_XSet)(DWORD, XINPUT_VIBRATION *);
PFN_XGet g_xget;
PFN_XSet g_xset;
void load_xinput()
{
    static bool loaded;
    if (loaded) return;
    loaded = true;
    HMODULE m = LoadLibraryW(L"xinput1_4.dll");
    if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
    if (m) {
        g_xget = (PFN_XGet)GetProcAddress(m, "XInputGetState");
        g_xset = (PFN_XSet)GetProcAddress(m, "XInputSetState");
    }
}

struct Pad {
    WORD buttons = 0, ps_buttons = 0;
    SHORT lx = 0, ly = 0;
    bool ps_stick = false;
    int xinput = 0, ps = 0, ps_kind = 0; // connected controllers (xinput also counts the other Xbox-layout ones)
    int other = 0, other_kind = 0;       // non-XInput, non-PlayStation controllers (SDL3: Nintendo, generic)
};
Pad read_pads()
{
    load_xinput();
    Pad p;
    static ULONGLONG absent[4];
    for (DWORD i = 0; g_xget && i < 4; i++) {
        if (absent[i] && GetTickCount64() - absent[i] < 2000) continue;
        XINPUT_STATE s = {};
        if (g_xget(i, &s) != ERROR_SUCCESS) {
            absent[i] = GetTickCount64();
            continue;
        }
        absent[i] = 0;
        p.xinput++;
        p.buttons |= s.Gamepad.wButtons;
        if (s.Gamepad.bLeftTrigger > 30) p.buttons |= sm2pad::phys_bit(sm2pad::pLT);
        if (s.Gamepad.bRightTrigger > 30) p.buttons |= sm2pad::phys_bit(sm2pad::pRT);
        if (std::abs(s.Gamepad.sThumbLX) > std::abs(p.lx)) p.lx = s.Gamepad.sThumbLX;
        if (std::abs(s.Gamepad.sThumbLY) > std::abs(p.ly)) p.ly = s.Gamepad.sThumbLY;
    }
    gamepads::State ps[4];
    int n = gamepads::poll(ps, 4);
    for (int i = 0; i < n; i++) {
        if (!gamepads::playstation(ps[i].kind)) { // Xbox prompts
            p.xinput++;
            p.other++;
            p.other_kind = ps[i].kind;
            p.buttons |= ps[i].buttons;
            if (ps[i].lt > 30) p.buttons |= sm2pad::phys_bit(sm2pad::pLT);
            if (ps[i].rt > 30) p.buttons |= sm2pad::phys_bit(sm2pad::pRT);
            if (std::abs(ps[i].lx) > std::abs(p.lx)) p.lx = ps[i].lx;
            if (std::abs(ps[i].ly) > std::abs(p.ly)) p.ly = ps[i].ly;
            continue;
        }
        p.ps++;
        p.ps_kind = ps[i].kind;
        p.ps_buttons |= ps[i].buttons;
        if (ps[i].lt > 30) p.ps_buttons |= sm2pad::phys_bit(sm2pad::pLT);
        if (ps[i].rt > 30) p.ps_buttons |= sm2pad::phys_bit(sm2pad::pRT);
        p.buttons |= p.ps_buttons;
        if (std::abs(ps[i].lx) > std::abs(p.lx)) p.lx = ps[i].lx;
        if (std::abs(ps[i].ly) > std::abs(p.ly)) p.ly = ps[i].ly;
        if (std::abs(ps[i].lx) > 16000 || std::abs(ps[i].ly) > 16000) p.ps_stick = true;
    }
    return p;
}

void stop_rumble()
{
    load_xinput();
    for (DWORD i = 0; g_xset && i < 4; i++) {
        XINPUT_VIBRATION v = {};
        g_xset(i, &v);
    }
    gamepads::rumble(0, 0);
}

bool focused() { return host3d::mouse_foreground(); }
bool key(int vk) { return focused() && host3d::mouse_key_down(vk); }

bool menu_keys_down()
{
    for (int vk : {VK_ESCAPE, VK_RETURN, VK_SPACE, VK_BACK, VK_LBUTTON, VK_RBUTTON})
        if (key(vk)) return true;
    return (read_pads().buttons & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B | XINPUT_GAMEPAD_START | XINPUT_GAMEPAD_BACK)) != 0;
}

// ---------------------------------------------------------------- the options
struct Opt {
    OptionRow row;
    std::function<void(OptionRow &)> load; // the current value from g_cfg (index / value / text / restart)
    std::function<void(int)> step;         // left / right (-1 / +1)
    std::function<void(float)> set;        // slider: an absolute value
    std::function<void()> act;             // action rows
    std::function<void()> reset;           // back to the default
    float inc = 0.05f;                     // slider step
};
struct Tab {
    std::wstring name;
    std::vector<Opt> opts;
};

const Config &defaults()
{
    static const Config d{};
    return d;
}

void save() { settings_save(); }

std::wstring pct(float v) { return std::to_wstring((int)std::lround(v * 100)) + L"%"; }
std::wstring fixed2(float v, const wchar_t *suffix = L"")
{
    wchar_t b[32];
    swprintf(b, 32, L"%.2f%s", v, suffix);
    return b;
}

Opt section(const std::wstring &label)
{
    Opt o;
    o.row.kind = OptionRow::Section;
    o.row.label = label;
    return o;
}

Opt toggle(const std::wstring &label, const std::wstring &desc, bool *v, bool def, std::function<void()> changed = nullptr,
           std::function<bool()> restart = nullptr)
{
    Opt o;
    o.row.kind = OptionRow::Toggle;
    o.row.label = label;
    o.row.desc = desc;
    o.row.def_index = def ? 1 : 0;
    o.load = [v, restart](OptionRow &r) {
        r.index = *v ? 1 : 0;
        r.restart = restart && restart();
    };
    o.step = [v, changed](int) {
        *v = !*v;
        if (changed) changed();
        save();
    };
    o.reset = [v, def, changed] {
        if (*v == def) return;
        *v = def;
        if (changed) changed();
    };
    return o;
}

Opt slider(const std::wstring &label, const std::wstring &desc, float *v, float lo, float hi, float inc, float def,
           std::function<std::wstring(float)> text, std::function<void()> changed = nullptr)
{
    Opt o;
    o.row.kind = OptionRow::Slider;
    o.row.label = label;
    o.row.desc = desc;
    o.row.vmin = lo;
    o.row.vmax = hi;
    o.row.def_value = def;
    o.inc = inc;
    o.load = [v, text](OptionRow &r) {
        r.value = *v;
        r.value_text = text(*v);
    };
    o.set = [v, lo, hi, inc, changed](float x) {
        float n = std::clamp(std::round(x / inc) * inc, lo, hi);
        if (std::fabs(n - *v) < 1e-5f) return;
        *v = n;
        if (changed) changed();
        save();
    };
    o.step = [v, inc, set = o.set](int d) { set(*v + d * inc); };
    o.reset = [v, def, changed] {
        *v = def;
        if (changed) changed();
    };
    return o;
}

Opt choice(const std::wstring &label, const std::wstring &desc, std::vector<std::wstring> choices,
           std::vector<std::wstring> choice_desc, int def, std::function<int()> get, std::function<void(int)> put,
           std::function<bool()> restart = nullptr)
{
    Opt o;
    o.row.kind = OptionRow::Choice;
    o.row.label = label;
    o.row.desc = desc;
    o.row.choices = std::move(choices);
    o.row.choice_desc = std::move(choice_desc);
    o.row.def_index = def;
    int n = (int)o.row.choices.size();
    o.load = [get, restart](OptionRow &r) {
        r.index = get();
        r.restart = restart && restart();
    };
    o.step = [get, put, n](int d) {
        put((get() + d + n) % n);
        save();
    };
    o.reset = [get, put, def] {
        if (get() != def) put(def);
    };
    return o;
}

Opt action(const std::wstring &label, const std::wstring &desc, const std::wstring &value, std::function<void()> act)
{
    Opt o;
    o.row.kind = OptionRow::Action;
    o.row.label = label;
    o.row.desc = desc;
    o.row.value_text = value;
    o.act = std::move(act);
    return o;
}

Opt status(const std::wstring &label, const std::wstring &desc, std::function<std::wstring(int &light)> text)
{
    Opt o;
    o.row.kind = OptionRow::Status;
    o.row.label = label;
    o.row.desc = desc;
    o.load = [text](OptionRow &r) { r.value_text = text(r.light); };
    return o;
}

const float kScales[] = {0, 1.0f, 1.5f, 2.0f, 2.25f, 3.0f, 4.0f}; // as the launcher's list (0 = follow the output)
int scale_index()
{
    if (g_cfg.render_native) return 0;
    float s = g_cfg.render_h > 0 ? g_cfg.render_h / 480.0f : g_cfg.scale;
    int best = 1;
    for (int i = 1; i < 7; i++)
        if (std::fabs(kScales[i] - s) < std::fabs(kScales[best] - s)) best = i;
    return best;
}

std::wstring pads_text(int &light)
{
    Pad p = read_pads();
    light = p.xinput || p.ps ? 1 : 2;
    if (p.xinput > p.other) return T(L"Xbox \x624B\x67C4 \x00B7 \x5DF2\x8FDE\x63A5", L"Xbox controller connected"); // Xbox 手柄 · 已连接
    if (p.ps) {
        std::wstring n = p.ps_kind == gamepads::kPS4 ? L"PS4" : p.ps_kind == gamepads::kPS3 ? L"PS3" : L"PS5";
        return n + T(L" \x624B\x67C4 \x00B7 \x5DF2\x8FDE\x63A5", L" controller connected");
    }
    if (p.other) {
        if (p.other_kind == gamepads::kNintendo)
            return T(L"Switch \x624B\x67C4 \x00B7 \x5DF2\x8FDE\x63A5", L"Switch controller connected");
        return T(L"\x624B\x67C4 \x00B7 \x5DF2\x8FDE\x63A5", L"Controller connected"); // 手柄 · 已连接
    }
    return T(L"\x672A\x8FDE\x63A5", L"none connected"); // 未连接
}

struct Menu;
void open_bindings(Menu &m, bool pad);
void open_guide(Menu &m);
bool on_title(const Menu &m);

Opt game_option(sm2options::Field field, std::wstring label, std::vector<std::wstring> values,
                int def, std::vector<std::wstring> descriptions = {})
{
    Opt o;
    o.row.kind = values.empty() ? OptionRow::Toggle : OptionRow::Choice;
    o.row.label = std::move(label);
    o.row.choices = std::move(values);
    o.row.choice_desc = std::move(descriptions);
    o.row.def_index = def;
    const int count = o.row.choices.empty() ? 2 : int(o.row.choices.size());
    o.load = [field](OptionRow &r) { r.index = sm2options::read(field); };
    o.step = [field,count](int d) { sm2options::change(field,(sm2options::read(field)+count+d)%count); };
    o.reset = [field,def] { sm2options::change(field,def); };
    return o;
}

Opt game_volume(sm2options::Field field, std::wstring label)
{
    Opt o;
    o.row.kind = OptionRow::Slider;
    o.row.label = std::move(label);
    o.row.vmax = o.row.def_value = 10;
    o.inc = 1;
    o.load = [field](OptionRow &r) {
        int level = sm2options::read(field);
        r.value = float(level);
        r.value_text = std::to_wstring(level*10)+L"%";
    };
    o.set = [field](float v) { sm2options::change(field,int(std::lround(v))); };
    o.step = [field](int d) { sm2options::change(field,sm2options::read(field)+d); };
    o.reset = [field] { sm2options::change(field,10); };
    return o;
}

std::vector<Tab> build_tabs(Menu &m)
{
    const Config &d = defaults();
    std::vector<Tab> tabs;
    const bool in_game = !on_title(m) && sm2options::available();

    { // game
        Tab t{T(L"\x6E38\x620F", L"Game")}; // 游戏
        t.opts.push_back(section(T(L"\x8BED\x8A00", L"Language"))); // 语言
        t.opts.push_back(choice(
            T(L"\x6E38\x620F\x8BED\x8A00", L"Game language"), // 游戏语言
            T(L"\x6E38\x620F\x7684\x6587\x5B57\x4E0E\x5B57\x5E55\x8BED\x8A00\x3002\x914D\x97F3\x59CB\x7EC8\x662F\x82F1\x6587\x3002",
              L"The language of the game's text and subtitles. The voices are always English."), // 游戏的文字与字幕语言。配音始终是英文。
            {L"English", L"\x7B80\x4F53\x4E2D\x6587"},
            {T(L"Xbox \x539F\x7248\x7684\x82F1\x6587\x3002", L"The original English."), // Xbox 原版的英文。
             T(L"\x7B80\x4F53\x4E2D\x6587\x7248\xFF08\x9700\x8981 lang\\zh-Hans\xFF09\x3002", L"Simplified Chinese (needs lang\\zh-Hans).")},
            1, [] { return g_cfg.game_language == "zh-Hans" ? 1 : 0; },
            [](int i) { g_cfg.game_language = i ? "zh-Hans" : "en"; }, [] { return g_cfg.game_language != g_boot.lang; }));
        t.opts.push_back(section(T(L"\x5B57\x5E55", L"Subtitles"))); // 字幕
        t.opts.push_back(choice(
            T(L"\x5B57\x5E55\x5E95\x6846", L"Subtitle backdrop"), // 字幕底框
            T(L"字幕的背景样式。", L"Subtitle backdrop style."),
            {T(L"\x65E0", L"Off"), T(L"\x534A\x900F\x660E", L"Translucent"), T(L"\x6DF1\x8272", L"Dark")},
            {T(L"\x900F\x660E\x65E0\x5E95\x6846\xFF0C\x4EC5\x4FDD\x7559\x6DF1\x8272\x63CF\x8FB9\x4E0E\x9634\x5F71\x3002", L"No box; dark outline and drop shadow only."),
             T(L"\x67D4\x548C\x7684\x534A\x900F\x660E\x6DF1\x84DD\x5E95\x6761\xFF08\x5EFA\x8BAE\xFF09\x3002", L"Soft translucent navy backdrop (recommended)."),
             T(L"\x9AD8\x5BF9\x6BD4\x5F71\x9662\x6DF1\x8272\x5E95\x6846\x3002", L"High-contrast dark cinema box.")},
            d.sub_bg, [] { return g_cfg.sub_bg; }, [](int i) { g_cfg.sub_bg = std::clamp(i, 0, 2); }));
        t.opts.push_back(choice(
            T(L"\x5B57\x5E55\x5927\x5C0F", L"Subtitle size"), // 字幕大小
            T(L"调整字幕的字号。", L"Subtitle font size."),
            {T(L"\x5C0F", L"Small"), T(L"\x6807\x51C6", L"Standard"), T(L"\x5927", L"Large")}, {},
            d.sub_size, [] { return g_cfg.sub_size; }, [](int i) { g_cfg.sub_size = std::clamp(i, 0, 2); }));
        t.opts.push_back(choice(
            T(L"\x5B57\x5E55\x4F4D\x7F6E", L"Subtitle position"), // 字幕位置
            T(L"\x5B57\x5E55\x8DDD\x753B\x9762\x5E95\x90E8\x7684\x9AD8\x5EA6\x3002\x51FA\x73B0\x6559\x5B66\x5361\x65F6\x4F1A\x81EA\x52A8\x4E0A\x79FB\x907F\x8BA9\x3002",
              L"Vertical height of subtitles; automatically lifts above the tutorial box."),
            {T(L"\x504F\x4F4E", L"Low"), T(L"\x6807\x51C6", L"Standard"), T(L"\x504F\x9AD8", L"High")}, {},
            d.sub_pos, [] { return g_cfg.sub_pos; }, [](int i) { g_cfg.sub_pos = std::clamp(i, 0, 2); }));
        t.opts.push_back(section(T(L"\x8BFB\x53D6", L"Loading"))); // 读取
        t.opts.push_back(toggle(T(L"\x5FEB\x901F\x8BFB\x53D6", L"Fast loading"), // 快速读取
                                T(L"\x4E00\x5757\x6570\x636E\x5230\x4E86\x5C31\x8BFB\x4E0B\x4E00\x5757\xFF0C\x4E0D\x518D\x6BCF\x5757\x56FA\x5B9A\x7B49 30 \x6BEB\x79D2\x3002\x5173\xFF1D\x539F\x7248\x3002",
                                  L"Read the next chunk as soon as one arrives instead of waiting 30 ms each time. Off = the original."),
                                // 一块数据到了就读下一块，不再每块固定等 30 毫秒。关＝原版。
                                &g_cfg.fast_loading, d.fast_loading));
        if (in_game) {
            t.opts.push_back(game_option(sm2options::Score,T(L"显示分数",L"Show score"),{},1));
        }
        tabs.push_back(std::move(t));
    }
    { // display
        Tab t{T(L"\x753B\x9762", L"Display")}; // 画面
        t.opts.push_back(choice(
            T(L"\x663E\x793A\x6A21\x5F0F", L"Display mode"), // 显示模式
            T(L"\x6E38\x620F\x4E2D\x6309 Alt+Enter \x4E5F\x80FD\x5207\x6362\x3002", L"Alt+Enter also switches it in the game."), // 游戏中按 Alt+Enter 也能切换。
            {T(L"\x7A97\x53E3", L"Window"), T(L"\x5168\x5C4F", L"Fullscreen")}, // 窗口 全屏
            {T(L"\x53EF\x4EE5\x62D6\x52A8\x548C\x7F29\x653E\x7684\x7A97\x53E3\x3002", L"A window you can move and resize."), // 可以拖动和缩放的窗口。
             T(L"\x65E0\x8FB9\x6846\x5168\x5C4F\xFF0C\x94FA\x6EE1\x663E\x793A\x5668\x3002", L"Borderless, filling the display.")}, // 无边框全屏，铺满显示器。
            // the requested mode: the window switches on its own thread a moment later (Alt+Enter keeps it in step)
            d.fullscreen ? 1 : 0, [] { return g_cfg.fullscreen ? 1 : 0; },
            [](int i) {
                g_cfg.fullscreen = i == 1;
                host3d::set_fullscreen(g_cfg.fullscreen);
            }));
        t.opts.push_back(choice(
            T(L"\x5185\x90E8\x6E32\x67D3\x5206\x8FA8\x7387", L"Render resolution"), // 内部渲染分辨率
            T(L"\x6E38\x620F\x753B\x9762\x7684\x6E32\x67D3\x5206\x8FA8\x7387\xFF08Xbox \x539F\x7248 640\x00D7" L"480\xFF09\x3002\x8D8A\x9AD8\x8D8A\x6E05\x6670\xFF0C"
              L"\x4E5F\x8D8A\x5403\x663E\x5361\x3002\x8DDF\x968F\x8F93\x51FA\xFF1D\x548C\x7A97\x53E3\x6216\x663E\x793A\x5668\x4E00\x6837\x5927\x3002",
              L"The size the game's picture is rendered at (the Xbox: 640x480). Higher is sharper and needs more of the graphics card. "
              L"Follow the output = the size of the window or display."),
            // 游戏画面的渲染分辨率（Xbox 原版 640×480）。越高越清晰，也越吃显卡。跟随输出＝和窗口或显示器一样大。
            {T(L"\x8DDF\x968F\x8F93\x51FA", L"Follow the output"), L"1\x00D7", L"1.5\x00D7", L"2\x00D7", L"2.25\x00D7", L"3\x00D7", L"4\x00D7"},
            {}, 5, [] { return scale_index(); },
            [](int i) {
                if (i == 0) {
                    g_cfg.render_native = true;
                    g_cfg.render_factor = 1.0f;
                } else {
                    g_cfg.render_native = false;
                    g_cfg.render_h = g_cfg.render_w = 0;
                    g_cfg.scale = kScales[i];
                }
                xd3d::request_render_change();
            }));
        t.opts.push_back(choice(
            T(L"\x5E27\x7387", L"Frame rate"), // 帧率
            T(L"\x96F6\x552E\x7248\x9501 30 \x5E27\x3002\x0036\x0030 \x5E27\x662F\x5F15\x64CE\x81EA\x5E26\x7684\x6A21\x5F0F\xFF0C\x4E0D\x63D2\x5E27\x3002",
              L"The retail game runs at 30 fps. 60 is the engine's own mode, not interpolation."), // 零售版锁 30 帧。60 帧是引擎自带的模式，不插帧。
            {T(L"30 \x5E27", L"30 fps"), T(L"60 \x5E27", L"60 fps")},
            {T(L"\x548C Xbox \x539F\x7248\x76F8\x540C\x3002", L"As on the Xbox."), // 和 Xbox 原版相同。
             T(L"\x5F15\x64CE\x81EA\x5E26\x7684 59.94 Hz \x6A21\x5F0F\xFF0C\x52A8\x4F5C\x66F4\x987A\x3002", L"The engine's own 59.94 Hz mode: smoother motion.")},
            d.fps60 ? 1 : 0, [] { return g_cfg.fps60 ? 1 : 0; }, [](int i) { g_cfg.fps60 = i == 1; },
            [] { return g_cfg.fps60 != g_boot.fps60; }));
        Opt ws = choice(
            T(L"\x753B\x9762\x6BD4\x4F8B", L"Aspect ratio"), // 画面比例
            T(L"16:9 \x7528\x6E38\x620F\x81EA\x5E26\x7684\x5BBD\x5C4F\x6A21\x5F0F\xFF1A\x89C6\x91CE\x66F4\x5BBD\xFF0C\x83DC\x5355\x4E0E HUD \x4FDD\x6301\x539F\x6765\x7684\x5F62\x72B6\x3002",
              L"16:9 uses the game's own widescreen mode: a wider view, menus and HUD keep their shape."),
            // 16:9 用游戏自带的宽屏模式：视野更宽，菜单与 HUD 保持原来的形状。
            {L"4:3", L"16:9"}, {}, d.widescreen ? 1 : 0,
            [] { return (g_cfg.widescreen_next >= 0 ? g_cfg.widescreen_next != 0 : g_cfg.widescreen) ? 1 : 0; },
            [](int i) { g_cfg.widescreen_next = i; },
            [] { return (g_cfg.widescreen_next >= 0 ? g_cfg.widescreen_next != 0 : g_cfg.widescreen) != g_boot.widescreen; });
        t.opts.push_back(ws);
        t.opts.push_back(choice(
            T(L"\x6297\x952F\x9F7F", L"Anti-aliasing"), // 抗锯齿
            T(L"\x5728\x6700\x7EC8\x753B\x9762\x4E0A\x505A\x540E\x5904\x7406\x6297\x952F\x9F7F\x3002",
              L"Post-process anti-aliasing on the final picture."), // 在最终画面上做后处理抗锯齿。
            {T(L"\x5173", L"Off"), L"FXAA", L"SMAA"},
            {T(L"\x4E0D\x6297\x952F\x9F7F\x3002", L"No anti-aliasing."), // 不抗锯齿。
             T(L"\x67D4\x5316\x6240\x6709\x9AD8\x5BF9\x6BD4\x8FB9\x7F18\xFF0C\x753B\x9762\x7A0D\x8F6F\x3002",
               L"Softens every high-contrast edge; the picture is a little softer."), // 柔化所有高对比边缘，画面稍软。
             T(L"\x6309\x8FB9\x7F18\x5F62\x72B6\x6DF7\x5408\xFF0C\x8FB9\x7F18\x66F4\x5E73\x3001\x6587\x5B57\x4E0E\x8D34\x56FE\x4FDD\x6301\x6E05\x6670\x3002",
               L"Blends along the shape of each edge: smoother edges, text and textures stay sharp.")}, // 按边缘形状混合，边缘更平、文字与贴图保持清晰。
            2, [] { return g_cfg.aa ? (g_cfg.aa_method == 1 ? 1 : 2) : 0; },
            [](int i) {
                g_cfg.aa = i != 0;
                if (i) g_cfg.aa_method = i;
            }));
        t.opts.push_back(toggle(T(L"\x8FD0\x52A8\x6A21\x7CCA", L"Motion blur"), // 运动模糊
                                T(L"\x6E38\x620F\x81EA\x5E26\x7684\x5168\x5C4F\x8FD0\x52A8\x6A21\x7CCA\xFF08\x9AD8\x901F\x79FB\x52A8\x548C\x90E8\x5206\x5267\x60C5\x65F6\x51FA\x73B0\xFF09\x3002\x5F00\xFF1D\x539F\x7248\x3002",
                                  L"The game's own full-screen motion blur (at high speed and in some story scenes). On = the original."),
                                // 游戏自带的全屏运动模糊（高速移动和部分剧情时出现）。开＝原版。
                                &g_cfg.motion_blur, d.motion_blur));
        t.opts.push_back(choice(
            T(L"\x5404\x5411\x5F02\x6027\x8FC7\x6EE4", L"Anisotropic filtering"), // 各向异性过滤
            T(L"\x659C\x770B\x7684\x5730\x9762\x4E0E\x5899\x9762\x8D34\x56FE\x66F4\x6E05\x6670\x3001\x79FB\x52A8\x65F6\x8F83\x5C11\x95EA\x70C1\x3002\x5173\xFF1D\x4E0E Xbox \x76F8\x540C\x3002",
              L"Ground and walls seen at a slant look sharper and shimmer less. Off = as on the Xbox."),
            // 斜看的地面与墙面贴图更清晰、移动时较少闪烁。关＝与 Xbox 相同。
            {T(L"\x5173", L"Off"), L"2\x00D7", L"4\x00D7", L"8\x00D7", L"16\x00D7"}, {}, 3,
            [] {
                for (int i = 0; i < 5; i++)
                    if (sm2ini::kAnisotropy[i] == g_cfg.anisotropy) return i;
                return 3;
            },
            [](int i) { g_cfg.anisotropy = sm2ini::kAnisotropy[i]; }));
        t.opts.push_back(slider(T(L"\x4EAE\x5EA6", L"Brightness"), // 亮度
                                T(L"\x753B\x9762\x8F93\x51FA\x7684\x4F3D\x9A6C\x503C\x3002" L"1.00\xFF1D\x539F\x7248\x3002", L"The output gamma. 1.00 = the original."),
                                // 画面输出的伽马值。1.00＝原版。
                                &g_cfg.gamma, 0.5f, 2.0f, 0.05f, d.gamma, [](float v) { return fixed2(v); }));
        // the 16:9 HUD layout (sm2_hud): read every frame, so a change shows at once behind the menu
        t.opts.push_back(section(T(L"HUD\xFF08\x4EC5 16:9\xFF09", L"HUD (16:9 only)"))); // HUD（仅 16:9）
        t.opts.push_back(slider(
            T(L"HUD \x4F4D\x7F6E", L"HUD position"), // HUD 位置
            T(L"16:9 \x65F6\x8840\x91CF\x3001\x5C0F\x5730\x56FE\x7B49 HUD \x79BB\x753B\x9762\x8FB9\x7F18\x591A\x8FD1\x3002" L"0%\xFF1D\x539F\x7248\x4F4D\x7F6E"
              L"\xFF08\x4E2D\x95F4 4:3 \x8303\x56F4\xFF09\xFF0C" L"100%\xFF1D\x8D34\x9F50\x753B\x9762\x8FB9\x7F18\x3002" L"4:3 \x65F6\x4E0D\x8D77\x4F5C\x7528\x3002",
              L"How close the HUD (health, minimap...) sits to the screen edges in 16:9. 0% = its original place (the 4:3 area "
              L"in the middle), 100% = at the edges. No effect in 4:3."),
            // 16:9 时血量、小地图等 HUD 离画面边缘多近。0%＝原版位置（中间 4:3 范围），100%＝贴齐画面边缘。4:3 时不起作用。
            &g_cfg.hud_edge, 0.0f, 1.0f, 0.1f, d.hud_edge, pct));
        t.opts.push_back(slider(
            T(L"HUD \x5927\x5C0F", L"HUD size"), // HUD 大小
            T(L"16:9 \x65F6\x8840\x91CF\x3001\x5C0F\x5730\x56FE\x7B49 HUD \x7684\x5927\x5C0F\x3002" L"100%\xFF1D\x539F\x7248\x5927\x5C0F\x3002"
              L"4:3 \x65F6\x4E0D\x8D77\x4F5C\x7528\x3002",
              L"The size of the HUD (health, minimap...) in 16:9. 100% = the original size. No effect in 4:3."),
            // 16:9 时血量、小地图等 HUD 的大小。100%＝原版大小。4:3 时不起作用。
            &g_cfg.hud_scale, 0.7f, 1.3f, 0.05f, d.hud_scale, pct));
        t.opts.push_back(toggle(
            T(L"\x663E\x793A HUD", L"Show HUD"), // 显示 HUD
            T(L"\x5173\xFF1A" L"16:9 \x65F6\x9690\x85CF\x8840\x91CF\x3001\x5C0F\x5730\x56FE\x3001\x8BA1\x6570\x4E0E\x76EE\x6807\x6807\x8BB0\xFF1B"
              L"\x9501\x5B9A\x6846\x3001\x6559\x5B66\x3001\x63D0\x793A\x4E0E\x5B57\x5E55\x7167\x5E38\x663E\x793A\x3002" L"4:3 \x65F6\x4E0D\x8D77\x4F5C\x7528\x3002",
              L"Off: in 16:9, hides health, the minimap, counters and objective markers; lock-on, tutorials, prompts and "
              L"subtitles still show. No effect in 4:3."),
            // 关：16:9 时隐藏血量、小地图、计数与目标标记；锁定框、教学、提示与字幕照常显示。4:3 时不起作用。
            &g_cfg.hud_show, d.hud_show));
        tabs.push_back(std::move(t));
    }
    { // sound
        Tab t{T(L"\x58F0\x97F3", L"Sound")}; // 声音
        t.opts.push_back(slider(T(L"\x4E3B\x97F3\x91CF", L"Master volume"), T(L"\x6E38\x620F\x7684\x6574\x4F53\x97F3\x91CF\x3002", L"The game's overall volume."),
                                // 主音量 / 游戏的整体音量。
                                &g_cfg.volume, 0.0f, 1.0f, 0.05f, d.volume, pct));
        t.opts.push_back(toggle(T(L"\x6DF7\x54CD", L"Reverb"), // 混响
                                T(L"\x6309\x6E38\x620F\x7684\x8BBE\x5B9A\x91CD\x73B0 Xbox \x7684\x623F\x95F4\x6DF7\x54CD\x6548\x679C\x3002",
                                  L"The Xbox's room reverb, as the game sets it."), // 按游戏的设定重现 Xbox 的房间混响效果。
                                &g_cfg.reverb, d.reverb));
        t.opts.push_back(slider(T(L"\x6DF7\x54CD\x5F3A\x5EA6", L"Reverb level"), T(L"\x6DF7\x54CD\x7684\x97F3\x91CF\x3002" L"100%\xFF1D\x539F\x7248\x3002", L"100% = the original."),
                                // 混响强度 / 混响的音量。100%＝原版。
                                &g_cfg.reverb_gain, 0.0f, 2.0f, 0.05f, d.reverb_gain, pct));
        t.opts.push_back(choice(
            T(L"\x626C\x58F0\x5668", L"Speakers"), // 扬声器
            T(L"\x8033\x673A\x3001\x97F3\x7BB1\x3001\x7535\x89C6\x9009\x7ACB\x4F53\x58F0\x3002", L"Headphones, speakers and TVs: stereo."), // 耳机、音箱、电视选立体声。
            {T(L"\x7ACB\x4F53\x58F0", L"Stereo"), L"5.1"},
            {T(L"\x8033\x673A\x3001\x97F3\x7BB1\x3001\x7535\x89C6\x90FD\x80FD\x542C\x5230\x5168\x90E8\x58F0\x97F3\xFF08\x5EFA\x8BAE\xFF09\x3002",
               L"Every sound on any device (recommended)."), // 耳机、音箱、电视都能听到全部声音（建议）。
             T(L"\x53EA\x6709\x771F\x7684\x63A5\x4E86 5.1 \x73AF\x7ED5\x97F3\x7BB1\x65F6\x624D\x9009\x3002", L"Only with real 5.1 surround speakers.")},
            // 只有真的接了 5.1 环绕音箱时才选。
            0, [] { return g_cfg.speakers == 6 ? 1 : 0; }, [](int i) { g_cfg.speakers = i ? 6 : 2; },
            [] { return g_cfg.speakers != g_boot.speakers; }));
        if (in_game) {
            t.opts.push_back(game_volume(sm2options::Effects,T(L"游戏音效",L"Game sounds")));
            t.opts.push_back(game_volume(sm2options::Music,T(L"音乐",L"Music")));
            t.opts.push_back(status(T(L"原版音讯模式",L"Game audio mode"),{},[](int &light) {
                light = 0;
                int mode = sm2options::read(sm2options::AudioMode);
                return mode == 0 ? T(L"单声道",L"Mono") : mode == 1 ? T(L"立体声",L"Stereo") : L"Dolby Pro Logic";
            }));
        }
        tabs.push_back(std::move(t));
    }
    { // controls
        Tab t{T(L"\x64CD\x4F5C", L"Controls")}; // 操作
        t.opts.push_back(action(T(L"\x952E\x76D8\x4E0E\x9F20\x6807\x6309\x952E", L"Keyboard & mouse bindings"),
            T(L"\x8BBE\x7F6E\x6BCF\x4E2A\x52A8\x4F5C\x7684\x4E3B\x952E\x548C\x5907\x7528\x952E\x3002", L"Choose a primary and secondary input for each action."),
            T(L"\x4FEE\x6539", L"Edit"), [&m] { open_bindings(m, false); }));
        t.opts.push_back(action(T(L"\x624B\x67C4\x6309\x952E", L"Controller bindings"),
            T(L"\x5C06\x52A8\x4F5C\x5206\x914D\x7ED9\x624B\x67C4\x4E0A\x7684\x5B9E\x4F53\x6309\x952E\x3002", L"Assign actions to your controller buttons."),
            T(L"\x4FEE\x6539", L"Edit"), [&m] { open_bindings(m, true); }));
        t.opts.push_back(action(T(L"操作示意", L"Control guide"), {}, T(L"查看", L"View"), [&m] { open_guide(m); }));
        if (in_game) {
            t.opts.push_back(game_option(sm2options::EasySwing,T(L"摆荡模式",L"Swing mode"),
                {T(L"标准",L"Standard"),T(L"简易",L"Easy")},0,
                {T(L"手动起跳，可接双蛛丝和蓄力弹射。",L"Jump manually, attach two webs and charge slingshots."),
                 T(L"按摆荡键起荡，放开时自动起跳。",L"Hold swing to attach. Release to jump automatically.")}));
            t.opts.push_back(game_option(sm2options::Layout,T(L"原版手柄配置",L"Game controller layout"),
                {L"A",L"B",L"C",L"D"},0));
            t.opts.push_back(game_option(sm2options::Rumble,T(L"手柄振动",L"Controller vibration"),{},1));
            t.opts.push_back(game_option(sm2options::InvertY,T(L"手柄镜头上下反转",L"Invert controller look vertically"),{},0));
            t.opts.push_back(game_option(sm2options::InvertX,T(L"手柄镜头左右反转",L"Invert controller look horizontally"),{},0));
        }
        t.opts.push_back(section(T(L"\x9F20\x6807", L"Mouse"))); // 鼠标
        t.opts.push_back(toggle(T(L"\x9F20\x6807\x955C\x5934", L"Mouse camera"), // 鼠标镜头
                                T(L"\x6E38\x620F\x7A97\x53E3\x5728\x524D\x53F0\x65F6\x7531\x9F20\x6807\x8F6C\x52A8\x955C\x5934\xFF08\x9690\x85CF\x5149\x6807\xFF09\x3002\x6309\x4F4F Alt \x53EF\x6682\x65F6\x653E\x5F00\x9F20\x6807\x3002",
                                  L"The mouse turns the camera while the game is in front (the pointer is hidden). Hold Alt to let the mouse go."),
                                // 游戏窗口在前台时由鼠标转动镜头（隐藏光标）。按住 Alt 可暂时放开鼠标。
                                &g_cfg.mouse_look, d.mouse_look, nullptr, [] { return g_cfg.mouse_look && !g_boot.mouse_look; }));
        t.opts.push_back(slider(T(L"\x9F20\x6807\x7075\x654F\x5EA6", L"Mouse sensitivity"), // 鼠标灵敏度
                                T(L"1 \x500D\x65F6\x6BCF 1000 \x4E2A\x9F20\x6807\x8BA1\x6570\x8F6C\x7EA6 46\x00B0\x3002", L"At 1x, 1000 mouse counts turn about 46 degrees."),
                                // 1 倍时每 1000 个鼠标计数转约 46°。
                                &g_cfg.mouse_camera.scale, 0.1f, 6.0f, 0.05f, d.mouse_camera.scale,
                                [](float v) { return fixed2(v, L"\x00D7"); }));
        t.opts.push_back(toggle(T(L"\x9F20\x6807\x4E0A\x4E0B\x53CD\x8F6C", L"Invert mouse"), // 鼠标上下反转
                                T(L"\x6253\x5F00\x540E\xFF0C\x9F20\x6807\x5F80\x4E0A\x79FB\x65F6\x955C\x5934\x5411\x4E0B\x3002", L"Moving the mouse up looks down."),
                                // 打开后，鼠标往上移时镜头向下。
                                &g_cfg.mouse_invert, d.mouse_invert));
        t.opts.push_back(choice(
            T(L"\x955C\x5934\x81EA\x52A8\x56DE\x6B63", L"Camera recentring"), // 镜头自动回正
            T(L"\x7528\x9F20\x6807\x8F6C\x8FC7\x955C\x5934\x4E4B\x540E\xFF0C\x6E38\x620F\x8981\x4E0D\x8981\x628A\x955C\x5934\x62C9\x56DE\x4E3B\x89D2\x8EAB\x540E\x3002\x53F3\x6447\x6746\x59CB\x7EC8\x662F\x539F\x7248\x884C\x4E3A\x3002",
              L"Whether the game swings the camera back behind Spider-Man after the mouse turned it. The right stick always works as on the Xbox."),
            // 用鼠标转过镜头之后，游戏要不要把镜头拉回主角身后。右摇杆始终是原版行为。
            {T(L"\x5173", L"Off"), T(L"\x5954\x8DD1\x4E45\x4E86\x6162\x6162\x56DE\x6B63", L"Slowly, after running"), T(L"\x539F\x7248", L"Original")},
            // 关 / 奔跑久了慢慢回正 / 原版
            {T(L"\x955C\x5934\x4E00\x76F4\x505C\x5728\x4F60\x8F6C\x5230\x7684\x65B9\x5411\x3002", L"The camera stays where you turned it."),
             // 镜头一直停在你转到的方向。
             T(L"\x4E00\x6BB5\x65F6\x95F4\x6CA1\x52A8\x9F20\x6807\x3001\x53C8\x4E00\x76F4\x5728\x8DD1\x6216\x6446\x8361\x65F6\xFF0C\x955C\x5934\x624D\x6162\x6162\x8F6C\x56DE\x8EAB\x540E\x3002",
               L"Only after the mouse rested a while and Spider-Man keeps running or swinging does the camera turn back slowly."),
             // 一段时间没动鼠标、又一直在跑或摆荡时，镜头才慢慢转回身后。
             T(L"\x548C Xbox \x539F\x7248\x4E00\x6837\xFF0C\x4E00\x677E\x624B\x5C31\x81EA\x52A8\x56DE\x6B63\x3002", L"As on the Xbox: it recentres as soon as you let go.")},
            // 和 Xbox 原版一样，一松手就自动回正。
            (int)d.mouse_camera.recenter, [] { return (int)g_cfg.mouse_camera.recenter; },
            [](int i) { g_cfg.mouse_camera.recenter = (sm2mouse::Recenter)i; }));
        t.opts.push_back(toggle(T(L"\x51C6\x661F", L"Crosshair"), // 准星
                                T(L"\x9F20\x6807\x8F6C\x52A8\x955C\x5934\x65F6\xFF0C\x753B\x9762\x4E2D\x592E\x663E\x793A\x51C6\x661F\xFF1B\x5BF9\x51C6\x80FD\x5C04\x86DB\x4E1D\x7684\x76EE\x6807\x65F6\x53D8\x7EA2\x3002",
                                  L"While the mouse turns the camera, a crosshair in the middle of the picture; it turns red on something the web can hit."),
                                // 鼠标转动镜头时，画面中央显示准星；对准能射蛛丝的目标时变红。
                                &g_cfg.crosshair, d.crosshair));
        t.opts.push_back(choice(
            T(L"\x86DB\x4E1D\x7784\x51C6", L"Web aim"), // 蛛丝瞄准
            T(L"\x9F20\x6807\x8F6C\x52A8\x955C\x5934\x65F6\xFF0C\x5C04\x86DB\x4E1D\x952E\xFF08\x9ED8\x8BA4\x53F3\x952E\x6216 F\xFF09\x5C04\x51FA\x7684\x86DB\x4E1D\x5C04\x5411\x54EA\x91CC\x3002\x624B\x67C4\x4E0E\x53F3\x6447\x6746\x59CB\x7EC8\x662F\x539F\x7248\x884C\x4E3A\x3002",
              L"While the mouse turns the camera, where the web key (right button or F by default) shoots. The controller and the right stick always work as on the Xbox."),
            // 鼠标转动镜头时，射蛛丝键（默认右键或 F）射出的蛛丝射向哪里。手柄与右摇杆始终是原版行为。
            {T(L"\x51C6\x661F", L"Crosshair"), T(L"\x539F\x7248", L"Original")}, // 准星 / 原版
            {T(L"\x5C04\x5411\x51C6\x661F\x5BF9\x51C6\x7684\x76EE\x6807\xFF1B\x6CA1\x6709\x76EE\x6807\x5C31\x671D\x51C6\x661F\x65B9\x5411\x7A7A\x5C04\x3002", L"At what the crosshair points at; with nothing there, straight along it."),
             // 射向准星对准的目标；没有目标就朝准星方向空射。
             T(L"\x548C Xbox \x539F\x7248\x4E00\x6837\xFF0C\x7531\x6E38\x620F\x81EA\x52A8\x6311\x9009\x76EE\x6807\x3002", L"As on the Xbox: the game picks the target.")},
            // 和 Xbox 原版一样，由游戏自动挑选目标。
            d.web_aim_crosshair ? 0 : 1, [] { return g_cfg.web_aim_crosshair ? 0 : 1; },
            [](int i) { g_cfg.web_aim_crosshair = i == 0; }));
        t.opts.push_back(toggle(T(L"\x6E38\x620F\x539F\x9875\x9762\x7528\x9F20\x6807", L"Mouse on the game's pages"), // 游戏原页面用鼠标
                                T(L"\x4EFB\x52A1\x3001\x5B58\x6863\x3001\x6E38\x620F\x9009\x9879\x7B49\x6E38\x620F\x539F\x6765\x7684\x9875\x9762\xFF0C\x4EE5\x53CA\x5F00\x59CB\x753B\x9762\xFF0C\x4E5F\x80FD\x7528\x9F20\x6807\x70B9\x9009\x3002",
                                  L"The game's own pages (missions, save, the game's options) and the start screens work with the mouse too."),
                                // 任务、存档、游戏选项等游戏原来的页面，以及开始画面，也能用鼠标点选。
                                &g_cfg.ui_mouse, d.ui_mouse));
        // camera framing (sm2_camera): ordinary follow, swing and crawl views; read every frame
        t.opts.push_back(section(T(L"\x955C\x5934", L"Camera"))); // 镜头
        t.opts.push_back(choice(
            T(L"\x955C\x5934\x6784\x56FE", L"Camera framing"), // 镜头构图
            T(L"\x8DD1\x52A8\x3001\x6446\x8361\x3001\x722C\x5899\x65F6\x955C\x5934\x600E\x4E48\x53D6\x666F\x3002\x5267\x60C5\x548C\x6218\x6597\x9501\x5B9A\x59CB\x7EC8\x7528\x539F\x7248\x955C\x5934\x3002",
              L"How the camera frames Spider-Man while running, swinging and crawling. Cutscenes and lock-on keep the original camera."),
            // 跑动、摆荡、爬墙时镜头怎么取景。剧情和战斗锁定始终用原版镜头。
            {T(L"\x539F\x7248", L"Original"), T(L"\x62AC\x9AD8", L"Raised"), T(L"\x8D8A\x80A9", L"Over the shoulder")},
            // 原版 / 抬高 / 越肩
            {T(L"\x548C Xbox \x539F\x7248\x4E00\x6837\xFF0C\x955C\x5934\x770B\x4E3B\x89D2\x8170\x90E8\xFF0C\x51C6\x661F\x843D\x5728\x4E3B\x89D2\x8EAB\x4E0A\x3002", L"As on the Xbox: the camera looks at the waist and the crosshair sits on Spider-Man."),
             // 和 Xbox 原版一样，镜头看主角腰部，准星落在主角身上。
             T(L"\x955C\x5934\x770B\x5411\x4E3B\x89D2\x5934\x9876\x4E0A\x65B9\xFF0C\x4E3B\x89D2\x5728\x753B\x9762\x4E0B\x65B9\xFF0C\x51C6\x661F\x6307\x5411\x524D\x65B9\x3002", L"The camera looks above Spider-Man's head; he is low in the picture and the crosshair points ahead."),
             // 镜头看向主角头顶上方，主角在画面下方，准星指向前方。
             T(L"\x5728\x62AC\x9AD8\x7684\x57FA\x7840\x4E0A\x5F80\x53F3\x504F\xFF0C\x4E3B\x89D2\x5728\x753B\x9762\x5DE6\x8FB9\xFF0C\x51C6\x661F\x6700\x4E0D\x4F1A\x88AB\x6321\x4F4F\x3002", L"Raised, then moved to the right: Spider-Man on the left, the crosshair clear of him.")},
            // 在抬高的基础上往右偏，主角在画面左边，准星最不会被挡住。
            d.cam_framing, [] { return g_cfg.cam_framing; }, [](int v) { g_cfg.cam_framing = v; }));
        t.opts.push_back(slider(T(L"\x955C\x5934\x8DDD\x79BB", L"Camera distance"), // 镜头距离
                                T(L"100% 为当前构图的预设距离。贴墙时会自动拉近。", L"100% uses the preset distance. The camera moves in near walls."),
                                &g_cfg.cam_distance, 0.8f, 1.5f, 0.05f, d.cam_distance, pct));
        t.opts.push_back(slider(T(L"视野", L"Field of view"),
                                T(L"按 4:3 等效水平角度调整。", L"Horizontal degrees at 4:3."),
                                &g_cfg.camera_options.view, 75, 110, 1, d.camera_options.view,
                                [](float v) { return std::to_wstring(int(std::lround(v))) + L"°"; }));
        t.opts.push_back(section(T(L"\x6309\x952E\x4E0E\x624B\x67C4", L"Keys and controllers"))); // 按键与手柄
        t.opts.push_back(choice(
            T(L"\x6309\x952E\x63D0\x793A", L"Button prompts"), // 按键提示
            T(L"\x6E38\x620F\x63D0\x793A\x91CC\x7684\x6309\x952E\x56FE\x793A\x663E\x793A\x6210\x54EA\x79CD\x8BBE\x5907\x7684\x6309\x952E\x3002",
              L"Which device the buttons in the game's prompts show."),
            // 游戏提示里的按键图示显示成哪种设备的按键。
            {T(L"\x81EA\x52A8", L"Auto"), T(L"\x952E\x76D8\x9F20\x6807", L"Keyboard and mouse"), L"PlayStation", L"Xbox",
             T(L"\x539F\x7248", L"Original")}, // 自动 / 键盘鼠标 / PlayStation / Xbox / 原版
            {T(L"\x8DDF\x7740\x4F60\x6700\x540E\x7528\x7684\x8BBE\x5907\x5207\x6362\xFF1A\x952E\x76D8\x9F20\x6807\x663E\x793A\x4F60\x7ED1\x5B9A\x7684\x952E\xFF0C"
               L"PS \x4E0E Xbox \x624B\x67C4\x663E\x793A\x5404\x81EA\x7684\x6309\x94AE\x3002",
               L"Follows the device you used last: your bound keys, or the PlayStation or Xbox buttons."),
             // 跟着你最后用的设备切换：键盘鼠标显示你绑定的键，PS 与 Xbox 手柄显示各自的按钮。
             T(L"\x663E\x793A\x5F53\x524D\x7684\x952E\x76D8\x548C\x9F20\x6807\x7ED1\x5B9A\x3002", L"Show your current keyboard and mouse bindings."),
             T(L"\x4E00\x76F4\x663E\x793A PS \x624B\x67C4\x7684\x6309\x94AE\x3002", L"Always PlayStation buttons."), // 一直显示 PS 手柄的按钮。
             T(L"\x4E00\x76F4\x663E\x793A\x73B0\x4EE3 Xbox \x624B\x67C4\x7684\x6309\x94AE\x3002", L"Always modern Xbox buttons."),
             // 一直显示现代 Xbox 手柄的按钮。
             T(L"\x4FDD\x7559\x6E38\x620F\x539F\x6765\x7684\x521D\x4EE3 Xbox \x6309\x94AE\x56FE\x793A\x3002", L"The game's own original Xbox buttons.")},
            // 保留游戏原来的初代 Xbox 按钮图示。
            (int)d.prompt_icons, [] { return (int)g_cfg.prompt_icons; },
            [](int i) { g_cfg.prompt_icons = (sm2prompt::Mode)i; }));
        t.opts.push_back(status(T(L"\x624B\x67C4", L"Controller"), // 手柄
                                !strncmp(gamepads::backend(), "SDL", 3)
                                    ? T(L"Xbox、PlayStation、Switch Pro 等手柄（USB 或蓝牙），插上就能用。",
                                        L"Xbox, PlayStation, Switch Pro and other controllers (USB or Bluetooth) work as soon as they are plugged in.")
                                    : T(L"Xbox / XInput \x4E0E PS4 / PS5 \x624B\x67C4\xFF08USB \x6216\x84DD\x7259\xFF09\xFF0C\x63D2\x4E0A\x5C31\x80FD\x7528\x3002",
                                        L"Xbox / XInput and PS4 / PS5 controllers (USB or Bluetooth) work as soon as they are plugged in."),
                                // with SDL3.dll: every controller SDL knows; without it: XInput and PlayStation over HID
                                pads_text));
        tabs.push_back(std::move(t));
    }
    return tabs;
}

// ---------------------------------------------------------------- the menu
enum Act { aResume, aMissions, aMap, aStats, aSave, aOptions, aQuit };

struct Menu {
    MenuState s;
    std::vector<Tab> tabs;
    std::vector<Act> acts; // per pause item
    bool capture_armed = false;
    bool capture_keys[256]{};
    WORD capture_pad = 0;
    HitMap hit;
    bool closing = false;
    float anim = 0;
    int game_page = -1; // opened when the menu has closed
    bool map = false;   // the game's map screen when the menu has closed (map_press)
    bool quit = false;
    int drag = -1;      // slider row held with the mouse
    bool dirty = true;
    bool rehover = false; // the wheel scrolled the rows: find the one under the pointer when it stops
    // the progress page (the game's missions, stats and save pages redrawn) and the title
    bool title = false;       // the menu over the game's title screen (title_frame), not the pause menu
    bool title_start = false; // the title's start: the game's own START once the menu is gone
    int hand_action = -1;     // the save page's action for the game's own page once the menu has closed
    int hand_slot = 0;
    int guide_override = -1, guide_last_mode = -1;
    unsigned guide_revision = ~0u;
    int guide_signature = -1;
    // batch 2: the menu redraws one of the game's own pages (sm2_pages.h) and drives it
    bool native = false;
    std::vector<Goal> source_goals;
    std::wstring source_todo;
    uint32_t progress_revision = ~0u;
    sm2prompt::Mode progress_mode=sm2prompt::Mode::Auto;
    std::wstring native_key; // what was last taken from the game's page (redrawn when it changes)
};

bool on_title(const Menu &m) { return m.title; }

constexpr auto &pad_keys = sm2control::inputs;

std::wstring binding_name(int action, bool pad)
{
    static constexpr const wchar_t *names[] = {
        L"Forward", L"Backward", L"Move left", L"Move right", L"Jump", L"Attack / interact", L"Web", L"Dodge / attach",
        L"Swing", L"Sprint / modifier", L"Center camera", L"Spider reflexes", L"Left stick click", L"Look / camera",
        L"Look up", L"Look down", L"Look left", L"Look right", L"Spider reflexes", L"Lock camera",
        L"D-pad left", L"D-pad right", L"Pause / confirm", L"Map"
    };
    static_assert(std::size(names) == sm2keys::kCount);
    const int k = pad ? pad_keys[action] : action;
    return english() ? names[k] : sm2keys::info(k).name;
}

std::wstring original_input(int k)
{
    if (!english()) return sm2keys::info(k).pad;
    static constexpr const wchar_t *names[] = {
        L"LS \x2191", L"LS \x2193", L"LS \x2190", L"LS \x2192", L"A", L"X", L"Y", L"B", L"RT", L"LT", L"White", L"Black", L"L3", L"R3",
        L"RS \x2193", L"RS \x2191", L"RS \x2190", L"RS \x2192", L"D-pad \x2191", L"D-pad \x2193", L"D-pad \x2190", L"D-pad \x2192", L"Start", L"Back"
    };
    return names[k];
}

std::wstring binding_key_name(uint16_t vk)
{
    if (!vk) return T(L"未绑定",L"Unbound");
    return english() ? widen(sm2keys::ini_name(vk)) : sm2keys::key_name(vk);
}

std::wstring physical_name(int button, bool ps)
{
    if (english() && button >= sm2pad::pUp) return L"D-pad " + std::wstring(1, L"\x2191\x2193\x2190\x2192"[button - sm2pad::pUp]);
    return ps ? sm2pad::phys_ps(button) : sm2pad::phys_xbox(button);
}

void refresh_bindings(Menu &m)
{
    BindingPage &b = m.s.bindings;
    const int keyboard_groups[] = {0, sm2keys::Jump, sm2keys::LookUp, sm2keys::PadUp, sm2keys::kCount};
    const int pad_groups[] = {0, sm2pad::Start, sm2pad::kActions};
    const int *bounds = b.pad ? pad_groups : keyboard_groups;
    const auto keys = key_bindings();
    const auto pad = pad_map();
    b.rows.clear();
    for (int a = bounds[b.group]; a < bounds[b.group + 1]; ++a) {
        BindingRow r;
        r.action = a;
        r.name = binding_name(a, b.pad);
        r.original = original_input(b.pad ? pad_keys[a] : a);
        if (b.pad) r.value[0] = physical_name(pad.src[a], b.playstation);
        else for (int j = 0; j < sm2keys::kSlots; ++j) {
            const uint16_t vk = keys.k[a][j];
            r.value[j] = binding_key_name(vk);
        }
        b.rows.push_back(std::move(r));
    }
    b.missing.clear();
    if (!b.pad) {
        for (auto a : {sm2keys::Jump, sm2keys::Attack, sm2keys::Web, sm2keys::Swing, sm2keys::Start})
            if (!keys.k[a][0] && !keys.k[a][1]) {
                b.missing += b.missing.empty() ? T(L"\x5C1A\x672A\x7ED1\x5B9A  ", L"Unbound  ") : T(L"\x3001", L", ");
                b.missing += binding_name(a, false);
            }
    }
    m.dirty = true;
}

void refresh_guide(Menu &m)
{
    auto &s = m.s;
    const auto mode = sm2prompt::display_mode();
    const int automatic = mode == sm2prompt::Mode::Keyboard ? 0 : mode == sm2prompt::Mode::PlayStation ? 2 : 1;
    if (automatic != m.guide_last_mode) m.guide_override = -1;
    m.guide_last_mode = automatic;
    int device = m.guide_override >= 0 ? m.guide_override : automatic;
    const int layout = sm2options::read(sm2options::Layout), easy = sm2options::read(sm2options::EasySwing);
    int signature = device | (layout << 2) | (easy << 4);
    const unsigned revision = binding_revision();
    if (signature == m.guide_signature && revision == m.guide_revision) return;
    m.guide_signature = signature;
    m.guide_revision = revision;
    s.guide_device = device;
    s.guide_layout = T(L"配置 ", L"Layout ") + std::wstring(1, wchar_t(L'A' + std::clamp(layout, 0, 3)));
    s.guide_swing = easy ? T(L"简易摆荡 · 松开自动起跳", L"Easy swing · release to jump") :
                           T(L"标准摆荡 · 手动起跳", L"Standard swing · jump manually");
    const auto keys = key_bindings();
    const auto pad = pad_map();
    s.guide_rows.clear();
    for (int i = 0; i < (device ? int(sm2pad::kActions) : int(sm2keys::kCount)); ++i) {
        BindingRow row;
        row.action = i;
        row.name = binding_name(i, device != 0);
        if (device) row.value[0] = physical_name(pad.src[i], device == 2);
        else {
            row.value[0] = binding_key_name(keys.k[i][0]);
            if (keys.k[i][1]) row.value[1] = binding_key_name(keys.k[i][1]);
        }
        s.guide_rows.push_back(std::move(row));
    }
    m.dirty = true;
    if (g_cfg.background) logf("[guide] device=%d layout=%d easy=%d rows=%d jump=%s", device, layout, easy,
        int(s.guide_rows.size()), narrow(s.guide_rows[device ? int(sm2pad::Jump) : int(sm2keys::Jump)].value[0]).c_str());
}

void open_guide(Menu &m)
{
    m.s.page = Page::Guide;
    m.guide_override = m.guide_last_mode = m.guide_signature = -1;
    refresh_guide(m);
}

void open_bindings(Menu &m, bool pad)
{
    m.s.page = Page::Bindings;
    auto &b = m.s.bindings;
    b = {};
    b.pad = pad;
    const Pad devices = read_pads();
    b.playstation = devices.ps && !devices.xinput;
    if (!devices.ps && !devices.xinput) b.playstation = g_cfg.prompt_icons == sm2prompt::Mode::PlayStation;
    if (pad) b.groups = {T(L"\x52A8\x4F5C", L"Actions"), T(L"\x83DC\x5355", L"Menu")};
    else b.groups = {T(L"\x79FB\x52A8", L"Movement"), T(L"\x52A8\x4F5C", L"Actions"), T(L"\x89C6\x89D2", L"Camera"), T(L"\x83DC\x5355", L"Menu")};
    refresh_bindings(m);
    if (g_cfg.background) logf("[bindings] opened %s", pad ? "controller" : "keyboard");
}

void select_binding_group(Menu &m, int group)
{
    auto &b = m.s.bindings;
    const int count = int(b.groups.size());
    b.group = (group + count) % count;
    b.row = b.slot = 0;
    b.notice.clear();
    refresh_bindings(m);
}

void listen_binding(Menu &m)
{
    auto &b = m.s.bindings;
    b.listening = true;
    b.notice = b.pad ? T(L"\x6309\x4E0B\x8981\x5206\x914D\x7684\x624B\x67C4\x6309\x952E\x3002", L"Press a controller button.") :
                       T(L"\x6309\x4E0B\x952E\x76D8\x6216\x9F20\x6807\x6309\x952E\xFF0C\x6216\x6EDA\x52A8\x6EDA\x8F6E\x3002", L"Press a key, a mouse button or the wheel.");
    m.capture_pad = read_pads().buttons;
    m.capture_armed = !m.capture_pad;
    for (int i = 1; i < 256; ++i) {
        m.capture_keys[i] = key(i);
        if (m.capture_keys[i]) m.capture_armed = false;
    }
    m.dirty = true;
}

void binding_saved(Menu &m, bool ok, int other = -1)
{
    auto &b = m.s.bindings;
    b.listening = false;
    if (!ok) b.notice = T(L"\x65E0\x6CD5\x4FDD\x5B58\x6309\x952E\x8BBE\x7F6E\x3002", L"Could not save the bindings.");
    else if (other >= 0) {
        b.notice = b.pad ? T(L"\x5DF2\x4EA4\x6362\x6309\x952E \x00B7 ", L"Swapped with ") : T(L"\x6309\x952E\x79FB\x81EA ", L"Input moved from ");
        b.notice += binding_name(other, b.pad);
    } else b.notice = T(L"\x5DF2\x4FDD\x5B58", L"Saved");
    refresh_bindings(m);
    if (g_cfg.background) logf("[bindings] %s action=%d slot=%d value=%s other=%d saved=%d",
        b.pad ? "pad" : "key", b.rows[b.row].action, b.slot, narrow(b.rows[b.row].value[b.slot]).c_str(), other, ok);
}

void clear_binding(Menu &m)
{
    auto &b = m.s.bindings;
    const int a = b.rows[b.row].action;
    if (b.pad) {
        auto map = pad_map();
        const int other = map.set(a, sm2pad::info(a).def);
        binding_saved(m, set_pad_map(map), other);
    } else {
        auto keys = key_bindings();
        keys.k[a][b.slot] = 0;
        binding_saved(m, set_key_bindings(keys));
    }
}

void capture_binding(Menu &m, bool controller, int code)
{
    BindingPage &b = m.s.bindings;
    if (!b.listening) return;
    if (!controller && code == VK_ESCAPE) {
        b.listening = false;
        b.notice.clear();
        m.dirty = true;
        return;
    }
    if (!controller && (code == VK_DELETE || code == VK_BACK)) { clear_binding(m); return; }
    if (controller != b.pad) {
        if (!b.pad && code == sm2pad::pB) capture_binding(m, false, VK_ESCAPE);
        return;
    }
    const int a = b.rows[b.row].action;
    if (controller) {
        if (code < 0 || code >= sm2pad::kPhys) return;
        auto map = pad_map();
        const int other = map.set(a, code);
        binding_saved(m, set_pad_map(map), other);
    } else {
        if (!sm2keys::bindable(uint16_t(code))) {
            b.notice = (code == VK_MENU || code == VK_LMENU || code == VK_RMENU)
                ? T(L"Alt \x7528\x4E8E\x91CA\x653E\x9F20\x6807\x3002\x8BF7\x9009\x62E9\x5176\x4ED6\x952E\x3002", L"Alt releases the mouse. Choose another key.")
                : T(L"\x6B64\x952E\x4E0D\x53EF\x7ED1\x5B9A\x3002\x8BF7\x9009\x62E9\x5176\x4ED6\x952E\x3002", L"This key cannot be bound. Choose another key.");
            m.dirty = true;
            return;
        }
        auto keys = key_bindings();
        const int other = keys.set(a, b.slot, uint16_t(code));
        binding_saved(m, set_key_bindings(keys), other);
    }
}

void open_progress(Menu &m, int tab)
{
    MenuState &s = m.s;
    s.page = Page::Progress;
    s.prog_tab = std::clamp(tab, 0, 2);
    s.prog_tab_hover = -1;
    s.group_hover = -1;
    s.slot_button = s.prog_tab == 2 ? 0 : -1;
    s.newgame_hover = false;
    s.line_scroll = 0;
    m.dirty = true;
}

// the save tab's buttons: the game's own save page does the work after the menu has closed
void save_action(Menu &m, int action)
{
    const MenuState &s = m.s;
    if (action == sm2progress::kLoad && (s.slot < 0 || s.slot >= (int)s.slots.size() || s.slots[s.slot].name.empty())) return;
    m.hand_action = action;
    m.hand_slot = std::clamp(s.slot, 0, 2);
    m.game_page = kSaveLoad;
    m.closing = true;
}

void refresh(Menu &m)
{
    m.s.tabs.resize(m.tabs.size());
    for (size_t t = 0; t < m.tabs.size(); t++) {
        OptionTab &ot = m.s.tabs[t];
        ot.name = m.tabs[t].name;
        ot.rows.resize(m.tabs[t].opts.size());
        for (size_t i = 0; i < m.tabs[t].opts.size(); i++) {
            Opt &o = m.tabs[t].opts[i];
            if (o.load) o.load(o.row);
            ot.rows[i] = o.row;
        }
    }
    m.dirty = true;
}

std::wstring untag(const std::wstring &s, sm2prompt::Mode mode, bool navigation = false);
void refresh_progress_hints(Menu &m)
{
    const auto mode=sm2prompt::display_mode();
    const uint32_t rev=binding_revision();
    if (m.progress_mode==mode && m.progress_revision==rev) return;
    m.s.goals=m.source_goals;
    for (auto &goal:m.s.goals) goal.text=untag(goal.text,mode);
    m.s.todo_note=untag(m.source_todo,mode);
    m.progress_mode=mode; m.progress_revision=rev; m.dirty=true;
}
void build(Menu &m)
{
    MenuState &s = m.s;
    s.english = english();
    struct Item { Act a; const wchar_t *zh, *en, *note_zh, *note_en; bool sub, danger, gap; };
    const Item items[] = {
        {aResume, L"\x7EE7\x7EED\x6E38\x620F", L"Resume", L"\x56DE\x5230\x6E38\x620F", L"Back to the game", false, false, false},
        // 继续游戏 / 回到游戏
        {aMissions, L"\x4EFB\x52A1", L"Missions", L"\x672C\x7AE0\x7684\x5F85\x529E\x6E05\x5355",
         L"This chapter's to-do list", true, false, true},
        // 任务 / 本章的待办清单
        {aMap, L"\x5730\x56FE", L"Map", L"\x57CE\x5E02\x5730\x56FE\xFF08\x6E38\x620F\x539F\x9875\x9762\xFF09",
         L"The city map (the game's page)", true, false, false},
        // 地图 / 城市地图（游戏原页面）
        {aStats, L"\x72B6\x6001\x4E0E\x5956\x52B1", L"Stats", L"\x5F53\x524D\x72B6\x6001\x3001\x5347\x7EA7\x3001\x5956\x52B1\x4E0E\x6E38\x620F\x7EDF\x8BA1",
         L"Status, upgrades, awards and game stats", true, false, false},
        // 状态与奖励 / 当前状态、升级、奖励与游戏统计
        {aSave, L"\x4FDD\x5B58 / \x8BFB\x53D6", L"Save / Load", L"\x4FDD\x5B58\x6216\x8BFB\x53D6\x8FDB\x5EA6",
         L"Save or load your progress", true, false, false},
        // 保存 / 读取 / 保存或读取进度
        {aOptions, L"\x9009\x9879", L"Options", L"\x753B\x9762\x3001\x58F0\x97F3\x4E0E\x64CD\x4F5C\xFF1B\x6E38\x620F\x81EA\x5E26\x7684\x9009\x9879\x4E5F\x4ECE\x8FD9\x91CC\x8FDB\x5165",
         L"Display, sound and controls; the game's own options too", true, false, false},
        // 选项 / 画面、声音与操作；游戏自带的选项也从这里进入
        {aQuit, L"\x9000\x51FA\x6E38\x620F", L"Quit game", L"\x5173\x95ED\x6E38\x620F\xFF08\x4E0A\x6B21\x5B58\x6863\x4E4B\x540E\x7684\x8FDB\x5EA6\x4F1A\x4E22\x5931\xFF09",
         L"Close the game (progress since the last save is lost)", false, true, true},
        // 退出游戏 / 关闭游戏（上次存档之后的进度会丢失）
    };
    for (const Item &it : items) {
        PauseItem p;
        p.label = english() ? it.en : it.zh;
        p.note = english() ? it.note_en : it.note_zh;
        p.sub = it.sub;
        p.danger = it.danger;
        p.gap_before = it.gap;
        s.items.push_back(p);
        m.acts.push_back(it.a);
    }
    s.hover = 0;
    s.version = T(L"\x7B80\x4F53\x4E2D\x6587\x7248 \x00B7 PC \x79FB\x690D ", L"PC port ") + widen(SM2_VERSION); // 简体中文版 · PC 移植
    s.hero_points = hero_points();
    s.play_time = play_time();
    s.completion = completion();
    logf("[menu] card: hero points '%ls', play time '%ls', completion '%ls'", s.hero_points.c_str(), s.play_time.c_str(),
         s.completion.c_str());
    // the progress page: the game's pages as tabs, their data read now (the game is paused)
    s.prog_tabs = {T(L"\x4EFB\x52A1", L"Missions"), T(L"\x72B6\x6001\x4E0E\x5956\x52B1", L"Stats"), // 任务 / 状态与奖励
                   T(L"\x4FDD\x5B58 / \x8BFB\x53D6", L"Save / Load")};                            // 保存 / 读取
    sm2progress::read(s);
    s.goals.erase(std::remove_if(s.goals.begin(), s.goals.end(), [](const Goal &g) { return g.text.empty(); }), s.goals.end());
    m.source_goals=s.goals; m.source_todo=s.todo_note; refresh_progress_hints(m);
    m.tabs = build_tabs(m);
    refresh(m);
    s.tab = 0;
    s.row = -1;
}

bool selectable(const Menu &m, int row)
{
    const auto &rows = m.s.tabs[m.s.tab].rows;
    return row >= 0 && row < (int)rows.size() && rows[row].kind != OptionRow::Section;
}

void move_row(Menu &m, int d)
{
    const auto &rows = m.s.tabs[m.s.tab].rows;
    int n = (int)rows.size(), r = m.s.row;
    if (r < 0) r = d > 0 ? -1 : n;
    for (int k = 0; k < n; k++) {
        r += d;
        if (r < 0 || r >= n) return;
        if (selectable(m, r)) {
            m.s.row = r;
            return;
        }
    }
}

void set_tab(Menu &m, int t)
{
    int n = (int)m.s.tabs.size();
    m.s.tab = (t + n) % n;
    m.s.row = -1;
    m.s.scroll = 0;
    move_row(m, 1);
    m.drag = -1;
}

Opt *current(Menu &m)
{
    if (!selectable(m, m.s.row)) return nullptr;
    return &m.tabs[m.s.tab].opts[m.s.row];
}

void step(Menu &m, int d)
{
    if (Opt *o = current(m)) {
        if (o->step) o->step(d);
        refresh(m);
    }
}

void activate(Menu &m)
{
    Opt *o = current(m);
    if (!o) return;
    if (o->act) o->act();
    else if (o->row.kind == OptionRow::Toggle || o->row.kind == OptionRow::Choice) step(m, 1);
    refresh(m);
}

void reset_tab(Menu &m)
{
    for (Opt &o : m.tabs[m.s.tab].opts)
        if (o.reset) o.reset();
    save();
    refresh(m);
}

void confirm_quit(Menu &m)
{
    MenuState &s = m.s;
    s.under = s.page;
    s.page = Page::Confirm;
    s.confirm_title = T(L"\x9000\x51FA\x6E38\x620F\xFF1F", L"Quit the game?"); // 退出游戏？
    s.confirm_body = m.title ? T(L"\x6E38\x620F\x5C06\x4F1A\x5173\x95ED\x3002", L"The game will close.") // 游戏将会关闭。
                             : T(L"\x4E0A\x6B21\x5B58\x6863\x4E4B\x540E\x7684\x8FDB\x5EA6\x4F1A\x4E22\x5931\x3002", L"Progress since the last save will be lost."); // 上次存档之后的进度会丢失。
    s.confirm_ok = T(L"\x9000\x51FA\x6E38\x620F", L"Quit"); // 退出游戏
    s.confirm_cancel = T(L"\x53D6\x6D88", L"Cancel"); // 取消
    s.confirm_danger = true;
    s.confirm_hover = 1;
}

void pause_choose(Menu &m, int i)
{
    if (i < 0 || i >= (int)m.acts.size()) return;
    switch (m.acts[i]) {
    case aResume: // the title's first item: the game's own START (loads the save, or starts a new game)
        if (m.title) m.title_start = true;
        m.closing = true;
        break;
    case aMissions: open_progress(m, 0); break;
    case aMap:
        m.map = true;
        m.closing = true;
        break;
    case aStats: open_progress(m, 1); break;
    case aSave: open_progress(m, 2); break;
    case aOptions:
        m.s.page = Page::Options;
        set_tab(m, m.s.tab);
        break;
    case aQuit: confirm_quit(m); break;
    }
    m.dirty = true;
}

enum Cmd { cNone, cUp, cDown, cLeft, cRight, cOk, cBack, cTabPrev, cTabNext, cReset, cClose, cClear };

void bindings_command(Menu &m, Cmd c)
{
    auto &b = m.s.bindings;
    if (b.listening) {
        if (c == cBack) capture_binding(m, false, VK_ESCAPE);
        return;
    }
    switch (c) {
    case cUp: b.row = std::max(0, b.row - 1); break;
    case cDown: b.row = std::min(int(b.rows.size()) - 1, b.row + 1); break;
    case cLeft: b.slot = 0; break;
    case cRight: b.slot = b.pad ? 0 : 1; break;
    case cTabPrev: select_binding_group(m, b.group - 1); break;
    case cTabNext: select_binding_group(m, b.group + 1); break;
    case cOk: listen_binding(m); break;
    case cClear: clear_binding(m); break;
    case cReset: binding_saved(m, b.pad ? set_pad_map({}) : set_key_bindings({})); break;
    case cBack: case cClose: m.s.page = Page::Options; break;
    default: break;
    }
}

void progress_command(Menu &m, Cmd c)
{
    MenuState &s = m.s;
    if (c == cTabPrev || c == cTabNext) {
        open_progress(m, (s.prog_tab + (c == cTabNext ? 1 : 2)) % 3);
        return;
    }
    if (c == cBack) {
        s.page = Page::Pause;
        return;
    }
    if (c == cClose) {
        m.closing = true;
        return;
    }
    if (s.prog_tab == 1) { // stats: up / down the group, left / right a page of its lines
        const int n = (int)s.groups.size();
        const int page = std::max(1, m.hit.line_fit);
        if (c == cUp && s.group > 0) s.group--, s.line_scroll = 0;
        else if (c == cDown && s.group < n - 1) s.group++, s.line_scroll = 0;
        else if (c == cLeft) s.line_scroll = std::max(0, m.hit.line_scroll - page);
        else if (c == cRight) s.line_scroll = m.hit.line_scroll + page; // the draw keeps it in the list
    } else if (s.prog_tab == 2) { // saves: up / down the slot (then new game), left / right save or load
        if (c == cUp) {
            if (s.newgame_hover) s.newgame_hover = false, s.slot_button = 0;
            else if (s.slot > 0) s.slot--;
        } else if (c == cDown) {
            if (s.slot < 2) s.slot++;
            else s.newgame_hover = true, s.slot_button = -1;
        } else if ((c == cLeft || c == cRight) && !s.newgame_hover) {
            s.slot_button = s.slot_button == 0 ? 1 : 0;
        } else if (c == cOk) {
            if (s.newgame_hover) save_action(m, sm2progress::kNewGame);
            else save_action(m, s.slot_button == 1 ? sm2progress::kLoad : sm2progress::kSave);
        }
        if (!s.newgame_hover && s.slot_button < 0) s.slot_button = 0;
    }
}

// ---------------------------------------------------------------- batch 2: the game's own pages redrawn
// The game's page stays up underneath and does the work: the menu shows what it reads (sm2pages::read every frame) and
// drives it with the page's own actions (select / confirm / back), never around the game's own questions.
bool native_page(Page p) { return p == Page::Shop || p == Page::Result || p == Page::Message || p == Page::Cinema; }

// The page's actions run the game's code: queued while the menu runs with the C runtime's floating-point modes, done
// once the game's modes are back (title_frame).
struct NativeOp { int what, index; }; // 0 select, 1 confirm, 2 back
std::vector<NativeOp> g_native_ops;
std::atomic<bool> g_wait_film_release{false};
void native_select(int i) { g_native_ops.push_back({0, i}); }
void native_confirm() { g_native_ops.push_back({1, 0}); }
void native_back() { g_native_ops.push_back({2, 0}); }
void native_run_ops()
{
    std::vector<NativeOp> ops;
    ops.swap(g_native_ops);
    for (const NativeOp &o : ops) {
        if (g_cfg.background) logf("[menu] the game's page: %s %d", o.what == 0 ? "select" : o.what == 1 ? "confirm" : "back", o.index);
        if (o.what == 0) sm2pages::select(o.index);
        else if (o.what == 1) {
            g_wait_film_release = sm2pages::cinema_list() && menu_keys_down();
            sm2pages::confirm();
        }
        else sm2pages::back();
    }
}

// what the game's page shows, as one string: the menu redraws when it changes
std::wstring native_key(const sm2pages::State &st)
{
    std::wstring k = std::to_wstring((int)st.kind) + L"|" + std::to_wstring(st.serial) + L"|";
    auto add = [&](const std::wstring &v) { k += v; k += L'\x1F'; };
    auto num = [&](int v) { add(std::to_wstring(v)); };
    const sm2pages::Shop &sh = st.shop;
    add(sh.title); add(sh.points_label); num(sh.points); add(sh.help); add(sh.empty_text); num(sh.selected); num(sh.asking); add(sh.question);
    num(sh.answer);
    for (const std::wstring &a : sh.answers) add(a);
    for (const sm2pages::ShopItem &it : sh.items) { add(it.category); add(it.name); add(it.state); add(it.desc); num(it.cost); num(it.status); }
    const sm2pages::Result &r = st.result;
    add(r.title); add(r.subtitle); add(r.total_label); add(r.total_value); add(r.banner); num(r.selected); num((int)r.accent_argb);
    for (const sm2pages::Line &l : r.lines) { add(l.label); add(l.value); num(l.style); }
    for (const std::wstring &c : r.choices) add(c);
    add(st.message.text); num(st.message.selected);
    for (const std::wstring &a : st.message.answers) add(a);
    return k;
}

// The Xbox's own wording while the game checks its save space ("… don't turn off your Xbox console"): said for a PC.
std::wstring busy_text(const std::wstring &game)
{
    // (the game's own English lines of xbox_hw: CHECKING HARD DISK / SAVING GAME / LOADING GAME ... DON'T TURN OFF YOUR
    // XBOX CONSOLE)
    std::wstring up = game;
    for (wchar_t &ch : up) ch = (wchar_t)towupper(ch);
    auto has = [&](const wchar_t *w) { return up.find(w) != std::wstring::npos; };
    if (has(L"OVERWRITING"))
        return T(L"\x6B63\x5728\x8986\x76D6\x5B58\x6863\xFF0C\x8BF7\x7A0D\x5019\x2026\x2026", L"Overwriting the save, please wait..."); // 正在覆盖存档，请稍候……
    if (has(L"SAVING"))
        return T(L"\x6B63\x5728\x4FDD\x5B58\x6E38\x620F\xFF0C\x8BF7\x7A0D\x5019\x2026\x2026", L"Saving the game, please wait..."); // 正在保存游戏，请稍候……
    if (has(L"LOADING"))
        return T(L"\x6B63\x5728\x8BFB\x53D6\x5B58\x6863\xFF0C\x8BF7\x7A0D\x5019\x2026\x2026", L"Loading the save, please wait..."); // 正在读取存档，请稍候……
    if (has(L"FORMATTING"))
        return T(L"\x6B63\x5728\x683C\x5F0F\x5316\x5B58\x6863\x7A7A\x95F4\xFF0C\x8BF7\x7A0D\x5019\x2026\x2026",
                 L"Formatting the save space, please wait..."); // 正在格式化存档空间，请稍候……
    if (up.empty() || has(L"HARD DISK") || has(L"CHECKING"))
        return T(L"\x6B63\x5728\x68C0\x67E5\x5B58\x6863\x7A7A\x95F4\xFF0C\x8BF7\x7A0D\x5019\x2026\x2026",
                 L"Checking the save space, please wait..."); // 正在检查存档空间，请稍候……
    if (has(L"XBOX")) // another of its "don't turn off" lines
        return T(L"\x6B63\x5728\x5904\x7406\x5B58\x6863\xFF0C\x8BF7\x7A0D\x5019\x2026\x2026", L"Working on the saves, please wait..."); // 正在处理存档，请稍候……
    return game;
}

// The game's button tags in its texts ("按 ~cross 继续", "~attack + ~jump"): the button or key for the device in use.
// Navigation tags use the menu controls. Action tags follow the current live mapping.
std::wstring action_label(int a, sm2prompt::Mode mode)
{
    if (a>=sm2control::MoveStick) {
        const bool look=a==sm2control::LookStick;
        if (mode!=sm2prompt::Mode::Keyboard) {
            static const wchar_t *names[]={L"LS",L"RS",L"LS ↑",L"LS ↓",L"LS ←",L"LS →",L"LS ←/→"};
            return names[a-sm2control::MoveStick];
        }
        if (look && g_cfg.mouse_look) return T(L"鼠标",L"Mouse");
        const auto keys=key_bindings();
        constexpr int move[]={sm2keys::MoveUp,sm2keys::MoveDown,sm2keys::MoveLeft,sm2keys::MoveRight};
        constexpr int camera[]={sm2keys::LookUp,sm2keys::LookDown,sm2keys::LookLeft,sm2keys::LookRight};
        const int *group=look ? camera : move;
        auto one=[&](int index) {
            const auto &slot=keys.k[group[index]];
            return slot[0] || slot[1] ? binding_key_name(slot[0] ? slot[0] : slot[1]) : T(L"未绑定",L"Unbound");
        };
        if (a==sm2control::Sideways) return one(2)+L"/"+one(3);
        if (a>=sm2control::Forward) return one(a-sm2control::Forward);
        return one(0)+L"/"+one(2)+L"/"+one(1)+L"/"+one(3);
    }
    if (mode == sm2prompt::Mode::Keyboard) {
        const auto keys = key_bindings();
        const auto &slots = keys.k[pad_keys[a]];
        if (!slots[0] && !slots[1]) return T(L"未绑定", L"Unbound");
        return binding_key_name(slots[0] ? slots[0] : slots[1]);
    }
    const int p = mode == sm2prompt::Mode::Original ? sm2pad::info(a).def : pad_map().src[a];
    return physical_name(p, mode == sm2prompt::Mode::PlayStation);
}

std::wstring untag(const std::wstring &s, sm2prompt::Mode mode, bool navigation)
{
    auto badge = [](const std::wstring &v) { return english() ? L'[' + v + L']' : L'【' + v + L'】'; };
    if (const auto *l = sm2control::literal(s)) {
        std::wstring v = s;
        for (const auto &r:sm2control::literals) {
          if (r.id!=l->id) continue;
          for (const wchar_t *word : {r.en, r.zh}) {
            const size_t p = v.find(word);
            if (p != v.npos) { v.replace(p,std::wcslen(word),badge(action_label(r.action,mode))); break; }
          }
        }
        if (v != s) return v.find(L'~')==v.npos ? v : untag(v,mode,navigation);
    }
    if (s.find(L'~') == s.npos && std::none_of(s.begin(),s.end(),sm2control::wrapped_glyph)) return s;
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        const bool wrapped=sm2control::wrapped_glyph(s[i]);
        if (!wrapped && s[i]!=L'~') { out+=s[i++]; continue; }
        char glyph=0;
        size_t consumed=1;
        std::string word;
        if (wrapped) glyph=char('!'+s[i]-sm2control::wrapped_glyph_base);
        else {
            size_t end=i+1;
            while (end<s.size() && ((s[end]>=L'a' && s[end]<=L'z') || (s[end]>=L'A' && s[end]<=L'Z'))) ++end;
            for (size_t j=i;j<end;++j) word.push_back(static_cast<char>(s[j]));
            consumed=sm2control::resolve_tag(word.c_str(),word.size(),glyph);
            if (!consumed) { out.append(s,i,end-i); i=end; continue; }
        }
        int a=sm2control::glyph_action(glyph,!navigation && mode!=sm2prompt::Mode::Original);
        std::wstring name;
        const bool confirm=wrapped ? a==sm2pad::Jump : word=="~cross";
        const bool cancel=wrapped ? a==sm2pad::Counter : word=="~circle";
        if (navigation && (confirm || cancel)) {
            if (mode==sm2prompt::Mode::Keyboard) name=confirm ? L"Enter" : L"Esc";
            else name=physical_name(confirm ? sm2pad::pA : sm2pad::pB,mode==sm2prompt::Mode::PlayStation);
        } else if (a >= sm2pad::PadUp || a < 0) {
            constexpr sm2keys::Input moves[] = {sm2keys::MoveUp,sm2keys::MoveDown,sm2keys::MoveLeft,sm2keys::MoveRight};
            if (a >= 0 && mode==sm2prompt::Mode::Keyboard) {
                auto keys = key_bindings();
                const auto &k = keys.k[moves[a-sm2pad::PadUp]];
                name = k[0] || k[1] ? binding_key_name(k[0] ? k[0] : k[1]) : T(L"未绑定",L"Unbound");
            } else name = (mode==sm2prompt::Mode::Keyboard ? T(L"移动",L"Move") : L"LS") +
                (a >= 0 ? std::wstring(1,L"↑↓←→"[a-sm2pad::PadUp]) : L"");
        } else name = action_label(a, mode);
        out += badge(name);
        i += consumed;
    }
    return out;
}

void apply_native(Menu &m, const sm2pages::State &st)
{
    const auto mode = sm2prompt::display_mode();
    auto root = *reinterpret_cast<const uint8_t *const *>(0x4f6ae0);
    const unsigned layout = root ? root[92] | (unsigned(root[93]) << 8) : 0;
    std::wstring key = native_key(st) + L"|" + std::to_wstring(static_cast<int>(mode)) + L"|" +
        std::to_wstring(binding_revision()) + L"|" + std::to_wstring(layout) + (english() ? L"|en" : L"|zh");
    if (key == m.native_key) return;
    m.native_key = key;
    m.dirty = true;
    MenuState &s = m.s;
    auto U = [&](const std::wstring &w) { return untag(w, mode); };
    using sm2pages::Kind;
    if (st.kind == Kind::Shop) {
        const sm2pages::Shop &sh = st.shop;
        s.page = Page::Shop;
        s.shop_title = U(sh.title);
        s.shop_points_label = U(sh.points_label);
        s.shop_points = sh.points;
        s.shop_help = untag(sh.help, mode, true);
        if (sh.items.empty() && !sh.empty_text.empty()) s.shop_help = U(sh.empty_text); // NO ITEMS AVAILABLE
        s.shop_items.clear();
        for (const sm2pages::ShopItem &it : sh.items) s.shop_items.push_back({U(it.category), U(it.name), U(it.state), U(it.desc), it.cost, it.status});
        s.shop_sel = std::clamp(sh.selected, 0, std::max(0, (int)s.shop_items.size() - 1));
        s.shop_asking = sh.asking;
        s.shop_question = U(sh.question);
        s.shop_answers = sh.answers;
        for (auto &answer:s.shop_answers) answer=untag(answer,mode,true);
        s.shop_answer = sh.answer;
    } else if (st.kind == Kind::Result || st.kind == Kind::Race || st.kind == Kind::Failed) {
        const sm2pages::Result &r = st.result;
        s.page = Page::Result;
        s.result_kind = st.kind == Kind::Race ? 1 : st.kind == Kind::Failed ? 2 : 0;
        s.result_title = U(r.title);
        std::wstring sub = U(r.subtitle);
        // Hide subtitle when it duplicates the title (e.g. EN "MISSION COMPLETE" / "MISSION COMPLETE").
        auto norm = [](const std::wstring &w) {
            size_t a = 0, b = w.size();
            while (a < b && iswspace(w[a])) a++;
            while (b > a && iswspace(w[b - 1])) b--;
            std::wstring out;
            for (size_t i = a; i < b; i++) out += (wchar_t)towupper(w[i]);
            return out;
        };
        if (!sub.empty() && norm(sub) == norm(r.title)) sub.clear();
        s.result_subtitle = std::move(sub);
        s.result_total_label = r.total_label;
        s.result_total_value = r.total_value;
        s.result_banner = r.banner;
        const unsigned ar = (r.accent_argb >> 16) & 0xFF, ag = (r.accent_argb >> 8) & 0xFF;
        s.result_banner_warn = (st.kind == Kind::Race && !r.banner.empty() && r.accent_argb != 0 && ar > ag);
        s.result_lines.clear();
        for (const sm2pages::Line &l : r.lines) s.result_lines.push_back({U(l.label), U(l.value), l.style});
        s.result_choices = r.choices;
        for (auto &answer:s.result_choices) answer=untag(answer,mode,true);
        if (st.kind == Kind::Result && s.result_choices.empty()) s.result_choices = {T(L"\x7EE7\x7EED", L"Continue")}; // 继续
        s.result_sel = s.result_choices.empty() ? -1 : std::clamp(r.selected, 0, (int)s.result_choices.size() - 1);
    } else {
        const sm2pages::Message &g = st.message;
        s.page = st.kind == Kind::Cinema ? Page::Cinema : Page::Message;
        s.msg_answers = g.answers;
        for (auto &answer:s.msg_answers) answer=untag(answer,mode,true);
        const int slot = sm2progress::transaction_slot();
        s.msg_title = slot < 0 ? L"" : T(L"存档位 ", L"Save slot ") + std::to_wstring(slot + 1);
        if (slot >= 0 && g_cfg.background) logf("[progress] dialog slot %d (serial %u)", slot + 1, st.serial);
        s.msg_text = untag(g.answers.empty() ? busy_text(g.text) : g.text, mode, true);
        if (g_cfg.background && s.msg_text!=g.text) logf("[page-bind] %s",narrow(s.msg_text).c_str());
        s.msg_sel = std::clamp(g.selected, 0, std::max(0, (int)g.answers.size() - 1));
    }
}

void native_command(Menu &m, Cmd c)
{
    MenuState &s = m.s;
    const bool move = c == cLeft || c == cRight || c == cUp || c == cDown, back = c == cLeft || c == cUp;
    auto cycle = [&](int &v, int n) {
        if (n < 2) return false;
        v = (v + (back ? n - 1 : 1)) % n;
        native_select(v);
        return true;
    };
    if (s.page == Page::Shop) {
        if (s.shop_asking) {
            if (move) cycle(s.shop_answer, (int)s.shop_answers.size());
            else if (c == cOk) native_confirm();
            else if (c == cBack || c == cClose) native_back();
            return;
        }
        const int n = (int)s.shop_items.size(), cols = std::max(1, m.hit.shop_cols);
        int sel = s.shop_sel;
        if (c == cLeft) sel--;
        else if (c == cRight) sel++;
        else if (c == cUp) sel -= cols;
        else if (c == cDown) sel += cols;
        else if (c == cOk) {
            if (n && s.shop_items[s.shop_sel].status == 0) native_confirm();
            return;
        } else if (c == cBack || c == cClose) {
            native_back();
            return;
        } else return;
        sel = std::clamp(sel, 0, std::max(0, n - 1));
        if (sel != s.shop_sel) {
            s.shop_sel = sel;
            native_select(sel);
        }
        return;
    }
    if (s.page == Page::Result) {
        if (s.result_kind == 1 && s.result_choices.empty()) return; // race entrance wait before "OK" appears
        if (move) cycle(s.result_sel, (int)s.result_choices.size());
        else if (c == cOk || c == cClose) native_confirm();
        return;
    }
    // a message box: nothing to do while the game is busy
    const int k = (int)s.msg_answers.size();
    if (!k) return;
    if (move) cycle(s.msg_sel, k);
    else if (c == cOk) native_confirm();
    else if ((c == cBack || c == cClose) && (k > 1 || s.page == Page::Cinema)) native_back();
}

void command(Menu &m, Cmd c)
{
    MenuState &s = m.s;
    m.dirty = true;
    if (s.page == Page::Bindings) { bindings_command(m, c); return; }
    if (s.page == Page::Guide) {
        if (c == cBack || c == cClose) s.page = Page::Options;
        else if (c == cLeft || c == cTabPrev) m.guide_override = (s.guide_device + 2) % 3;
        else if (c == cRight || c == cTabNext) m.guide_override = (s.guide_device + 1) % 3;
        refresh_guide(m);
        return;
    }
    if (native_page(s.page)) {
        native_command(m, c);
        return;
    }
    if (s.page == Page::Progress) {
        progress_command(m, c);
        return;
    }
    if (s.page == Page::Title) {
        int n = (int)s.items.size();
        if (c == cUp) s.hover = (s.hover - 1 + n) % n;
        else if (c == cDown) s.hover = (s.hover + 1) % n;
        else if (c == cOk) pause_choose(m, s.hover);
        else if (c == cClose) pause_choose(m, 0); // START on the title: start
        return;
    }
    if (s.page == Page::Confirm) {
        if (c == cLeft || c == cRight || c == cUp || c == cDown) s.confirm_hover ^= 1;
        else if (c == cOk) {
            if (s.confirm_hover == 0) {
                m.quit = true;
                m.closing = true;
            } else s.page = s.under;
        } else if (c == cBack) s.page = s.under;
        return;
    }
    if (s.page == Page::Pause) {
        int n = (int)s.items.size();
        if (c == cUp) s.hover = (s.hover - 1 + n) % n;
        else if (c == cDown) s.hover = (s.hover + 1) % n;
        else if (c == cOk) pause_choose(m, s.hover);
        else if (c == cBack || c == cClose) m.closing = true;
        return;
    }
    // options
    if (c == cUp) move_row(m, -1);
    else if (c == cDown) move_row(m, 1);
    else if (c == cLeft) step(m, -1);
    else if (c == cRight) step(m, 1);
    else if (c == cOk) activate(m);
    else if (c == cTabPrev) set_tab(m, s.tab - 1);
    else if (c == cTabNext) set_tab(m, s.tab + 1);
    else if (c == cReset) reset_tab(m);
    else if (c == cBack) {
        s.page = m.title ? Page::Title : Page::Pause;
        m.drag = -1;
    } else if (c == cClose) {
        if (m.title) s.page = Page::Title, m.drag = -1;
        else m.closing = true;
    }
}

// ---------------------------------------------------------------- input
std::string g_shot; // tests: a screenshot to save once this frame is drawn

struct Input {
    bool prev[256] = {};
    WORD pad_prev = 0;
    int stick_prev = 0;               // -1 up / +1 down / -2 left / +2 right
    Cmd held = cNone;                 // repeating
    ULONGLONG held_next = 0;
    float mx = -1, my = -1;
    bool lmb = false, rmb = false;

    void init()
    {
        for (int k = 1; k < 256; k++) prev[k] = key(k);
        pad_prev = read_pads().buttons;
        lmb = key(VK_LBUTTON);
        rmb = key(VK_RBUTTON);
        host3d::menu_wheel_take();
    }
};

// The pointer in canvas pixels (the canvas covers the client area); false when outside it or not focused.
bool pointer(float cw, float ch, float *x, float *y)
{
    HWND h = host3d::window();
    if (!h || !focused()) return false;
    POINT p;
    RECT r;
    if (!host3d::mouse_screen_point(&p) || !ScreenToClient(h, &p) || !GetClientRect(h, &r) || r.right <= 0 || r.bottom <= 0) return false;
    *x = p.x * cw / r.right;
    *y = p.y * ch / r.bottom;
    return p.x >= 0 && p.y >= 0 && p.x < r.right && p.y < r.bottom;
}

void slider_to(Menu &m, int row, float x)
{
    if (row < 0 || row >= (int)m.hit.left.size()) return;
    const Box &b = m.hit.left[row];
    float slack = b.h * 10 / 32; // menu_pages slider(): the box is the track +-10 u, 32 u high
    float t = std::clamp((x - b.x - slack) / std::max(1.0f, b.w - 2 * slack), 0.0f, 1.0f);
    Opt &o = m.tabs[m.s.tab].opts[row];
    if (o.set) o.set(o.row.vmin + t * (o.row.vmax - o.row.vmin));
    refresh(m);
}

int answer_at(const Menu &m, float x, float y)
{
    for (size_t i = 0; i < m.hit.answers.size(); i++)
        if (m.hit.answers[i].hit(x, y)) return (int)i;
    return -1;
}

// The game's pages: the pointer over an answer chooses it (the game's selection follows); over a shop tile it only
// lights the tile (a click chooses it, so passing over the tiles on the way to Buy leaves the chosen upgrade alone).
void native_hover(Menu &m, float x, float y)
{
    MenuState &s = m.s;
    const int h = answer_at(m, x, y);
    auto choose = [&](int &sel, int n) {
        if (h < 0 || h == sel || n < 2) return;
        sel = h;
        native_select(h);
        m.dirty = true;
    };
    if (s.page == Page::Shop) {
        if (s.shop_asking) {
            choose(s.shop_answer, (int)s.shop_answers.size());
            return;
        }
        int th = -1;
        for (size_t i = 0; i < m.hit.shop_tiles.size(); i++)
            if (m.hit.shop_tiles[i].w > 0 && m.hit.shop_tiles[i].hit(x, y)) th = (int)i;
        if (th != s.shop_hover) s.shop_hover = th, m.dirty = true;
        const bool bh = m.hit.buy.w > 0 && m.hit.buy.hit(x, y);
        if (bh != s.buy_hover) s.buy_hover = bh, m.dirty = true;
        return;
    }
    if (s.page == Page::Result) choose(s.result_sel, (int)s.result_choices.size());
    else choose(s.msg_sel, (int)s.msg_answers.size());
}

void native_click(Menu &m, float x, float y)
{
    MenuState &s = m.s;
    const int h = answer_at(m, x, y);
    if (s.page == Page::Shop) {
        if (s.shop_asking) {
            if (h < 0) return;
            if (h != s.shop_answer) native_select(h);
            s.shop_answer = h;
            native_confirm();
            return;
        }
        if (m.hit.buy.w > 0 && m.hit.buy.hit(x, y)) {
            native_command(m, cOk);
            return;
        }
        for (size_t i = 0; i < m.hit.shop_tiles.size(); i++)
            if (m.hit.shop_tiles[i].w > 0 && m.hit.shop_tiles[i].hit(x, y) && (int)i != s.shop_sel) {
                s.shop_sel = (int)i;
                native_select((int)i);
                return;
            }
        return;
    }
    if (h < 0) return;
    int &sel = s.page == Page::Result ? s.result_sel : s.msg_sel;
    const int n = (int)(s.page == Page::Result ? s.result_choices.size() : s.msg_answers.size());
    if (h != sel && n > 1) native_select(h);
    sel = h;
    native_confirm();
}

bool binding_cell(Menu &m, float x, float y)
{
    auto &b = m.s.bindings;
    for (int r = 0; r < int(m.hit.left.size()) && r < int(b.rows.size()); ++r) {
        const int slot = m.hit.left[r].hit(x,y) ? 0 : !b.pad && m.hit.right[r].hit(x,y) ? 1 : -1;
        if (slot >= 0) {
            if (b.row != r || b.slot != slot) m.dirty = true;
            b.row = r; b.slot = slot;
            return true;
        }
    }
    return false;
}

void mouse_hover(Menu &m)
{
    MenuState &s = m.s;
    float x = s.mouse_x, y = s.mouse_y;
    if (x < 0) return;
    if (s.page == Page::Guide) return;
    if (s.page == Page::Bindings) {
        if (!s.bindings.listening) binding_cell(m, x, y);
        return;
    }
    if (native_page(s.page)) {
        native_hover(m, x, y);
        return;
    }
    if (s.page == Page::Confirm) {
        int h = m.hit.ok.hit(x, y) ? 0 : m.hit.cancel.hit(x, y) ? 1 : -1;
        if (h >= 0 && h != s.confirm_hover) s.confirm_hover = h, m.dirty = true;
        return;
    }
    if (s.page == Page::Pause || s.page == Page::Title) {
        for (size_t i = 0; i < m.hit.items.size(); i++)
            if (m.hit.items[i].hit(x, y) && (int)i != s.hover) s.hover = (int)i, m.dirty = true;
        return;
    }
    if (s.page == Page::Progress) {
        int th = -1;
        for (size_t i = 0; i < m.hit.tabs.size(); i++)
            if (m.hit.tabs[i].hit(x, y)) th = (int)i;
        if (th != s.prog_tab_hover) s.prog_tab_hover = th, m.dirty = true;
        if (s.prog_tab == 1) {
            int gh = -1;
            for (size_t i = 0; i < m.hit.groups.size(); i++)
                if (m.hit.groups[i].hit(x, y)) gh = (int)i;
            if (gh != s.group_hover) s.group_hover = gh, m.dirty = true;
        } else if (s.prog_tab == 2) {
            int b = m.hit.slot_save.hit(x, y) ? 0 : m.hit.slot_load.hit(x, y) ? 1 : s.newgame_hover ? -1 : s.slot_button;
            bool ng = m.hit.newgame.hit(x, y);
            if (ng) b = -1;
            else if (b < 0) b = 0;
            if (b != s.slot_button || ng != s.newgame_hover) s.slot_button = b, s.newgame_hover = ng, m.dirty = true;
        }
        return;
    }
    int th = -1;
    for (size_t i = 0; i < m.hit.tabs.size(); i++)
        if (m.hit.tabs[i].hit(x, y)) th = (int)i;
    if (th != s.tab_hover) s.tab_hover = th, m.dirty = true;
    for (size_t i = 0; i < m.hit.rows.size(); i++)
        if (m.hit.rows[i].w > 0 && m.hit.rows[i].hit(x, y) && (int)i != s.row) s.row = (int)i, m.dirty = true;
    bool rh = m.hit.reset.hit(x, y);
    if (rh != s.reset_hover) s.reset_hover = rh, m.dirty = true;
}

void mouse_click(Menu &m)
{
    MenuState &s = m.s;
    float x = s.mouse_x, y = s.mouse_y;
    m.dirty = true;
    if (s.page == Page::Guide) {
        if (m.hit.back.hit(x,y)) { command(m,cBack); return; }
        for (int i=0; i<int(m.hit.tabs.size()); ++i)
            if (m.hit.tabs[i].hit(x,y)) { m.guide_override=i; refresh_guide(m); break; }
        return;
    }
    if (s.page == Page::Bindings) {
        if (s.bindings.listening) return;
        if (m.hit.back.hit(x,y)) { bindings_command(m, cBack); return; }
        if (m.hit.reset.hit(x,y)) { bindings_command(m, cReset); return; }
        for (int i = 0; i < int(m.hit.tabs.size()) && i < int(s.bindings.groups.size()); ++i)
            if (m.hit.tabs[i].hit(x,y)) { select_binding_group(m, i); return; }
        if (binding_cell(m, x, y)) listen_binding(m);
        return;
    }
    if (native_page(s.page)) {
        native_click(m, x, y);
        return;
    }
    if (s.page == Page::Confirm) {
        if (m.hit.ok.hit(x, y)) {
            s.confirm_hover = 0;
            command(m, cOk);
        } else if (m.hit.cancel.hit(x, y)) {
            s.confirm_hover = 1;
            command(m, cOk);
        }
        return;
    }
    if (s.page == Page::Pause || s.page == Page::Title) {
        for (size_t i = 0; i < m.hit.items.size(); i++)
            if (m.hit.items[i].hit(x, y)) {
                s.hover = (int)i;
                pause_choose(m, (int)i);
                return;
            }
        return;
    }
    if (s.page == Page::Progress) {
        for (size_t i = 0; i < m.hit.tabs.size(); i++)
            if (m.hit.tabs[i].hit(x, y)) {
                open_progress(m, (int)i);
                return;
            }
        if (s.prog_tab == 1) {
            for (size_t i = 0; i < m.hit.groups.size(); i++)
                if (m.hit.groups[i].hit(x, y)) {
                    s.group = (int)i;
                    s.line_scroll = 0;
                    return;
                }
        } else if (s.prog_tab == 2) {
            if (m.hit.slot_save.hit(x, y)) save_action(m, sm2progress::kSave);
            else if (m.hit.slot_load.hit(x, y)) save_action(m, sm2progress::kLoad);
            else if (m.hit.newgame.hit(x, y)) save_action(m, sm2progress::kNewGame);
            else
                for (size_t i = 0; i < m.hit.slots.size(); i++)
                    if (m.hit.slots[i].hit(x, y)) {
                        s.slot = (int)i;
                        s.newgame_hover = false;
                        if (s.slot_button < 0) s.slot_button = 0;
                        return;
                    }
        }
        return;
    }
    for (size_t i = 0; i < m.hit.tabs.size(); i++)
        if (m.hit.tabs[i].hit(x, y)) {
            set_tab(m, (int)i);
            return;
        }
    if (m.hit.reset.hit(x, y)) {
        reset_tab(m);
        return;
    }
    for (size_t i = 0; i < m.hit.rows.size(); i++) {
        if (!m.hit.rows[i].hit(x, y) || !selectable(m, (int)i)) continue;
        s.row = (int)i;
        const OptionRow &r = m.s.tabs[s.tab].rows[i];
        if (r.kind == OptionRow::Slider) {
            if (m.hit.left[i].hit(x, y)) {
                m.drag = (int)i;
                slider_to(m, (int)i, x);
            }
        } else if (r.kind == OptionRow::Choice) {
            if (m.hit.left[i].hit(x, y)) step(m, -1);
            else step(m, 1);
        } else activate(m);
        return;
    }
}

void poll_binding_capture(Menu &m, const Pad &p, int wheel)
{
    if (!g_cfg.background && !focused()) { capture_binding(m, false, VK_ESCAPE); return; }
    int pressed = 0;
    bool any = p.buttons != 0;
    for (int k = 1; k < 256; ++k) {
        if (k == VK_CONTROL || k == VK_SHIFT || k == VK_MENU || k == sm2keys::kWheelUp || k == sm2keys::kWheelDown) continue;
        const bool down = key(k);
        if (down && !m.capture_keys[k] && !pressed) pressed = k;
        m.capture_keys[k] = down;
        any |= down;
    }
    const WORD fresh = p.buttons & ~m.capture_pad;
    m.capture_pad = p.buttons;
    if (!m.capture_armed) { m.capture_armed = !any; return; }
    if (pressed) capture_binding(m, false, pressed);
    else if (wheel) capture_binding(m, false, wheel > 0 ? sm2keys::kWheelUp : sm2keys::kWheelDown);
    else for (int k = 0; k < sm2pad::kPhys; ++k) {
        if (fresh & sm2pad::phys_bit(k)) { capture_binding(m, true, k); break; }
    }
}

// What the keyboard, the controllers, the mouse and the script asked for this frame.
void poll(Menu &m, Input &in, float cw, float ch)
{
    std::vector<Cmd> cmds;
    MenuState &s = m.s;
    const ULONGLONG now = GetTickCount64();
    const bool was_listening = s.page == Page::Bindings && s.bindings.listening;
    // keyboard
    auto pressed = [&](int vk) {
        bool d = key(vk);
        bool p = d && !in.prev[vk];
        in.prev[vk] = d;
        return p;
    };
    struct K { int vk; Cmd c; };
    static const K keys[] = {{VK_UP, cUp},       {'W', cUp},         {VK_DOWN, cDown},     {'S', cDown},
                             {VK_LEFT, cLeft},   {'A', cLeft},       {VK_RIGHT, cRight},   {'D', cRight},
                             {VK_RETURN, cOk},   {VK_SPACE, cOk},    {VK_ESCAPE, cBack},   {VK_BACK, cBack},
                             {'Q', cTabPrev},    {'E', cTabNext},    {VK_TAB, cTabNext}};
    bool any_key = false;
    for (const K &k : keys)
        if (pressed(k.vk)) {
            cmds.push_back(s.page == Page::Bindings && k.vk == VK_BACK ? cClear : k.c);
            any_key = true;
            if (k.c <= cRight) {
                in.held = k.c;
                in.held_next = now + 380;
            }
        }
    if (s.page == Page::Bindings && pressed(VK_DELETE)) cmds.push_back(cClear);
    // controllers
    Pad p = read_pads();
    WORD b = p.buttons, nb = b & ~in.pad_prev;
    in.pad_prev = b;
    int stick = p.ly > 16000 ? -1 : p.ly < -16000 ? 1 : p.lx < -16000 ? -2 : p.lx > 16000 ? 2 : 0;
    bool stick_new = stick && stick != in.stick_prev;
    in.stick_prev = stick;
    struct P { WORD bit; Cmd c; };
    static const P pads[] = {{XINPUT_GAMEPAD_DPAD_UP, cUp},          {XINPUT_GAMEPAD_DPAD_DOWN, cDown},
                             {XINPUT_GAMEPAD_DPAD_LEFT, cLeft},      {XINPUT_GAMEPAD_DPAD_RIGHT, cRight},
                             {XINPUT_GAMEPAD_A, cOk},                {XINPUT_GAMEPAD_B, cBack},
                             {XINPUT_GAMEPAD_START, cClose},         {XINPUT_GAMEPAD_LEFT_SHOULDER, cTabPrev},
                             {XINPUT_GAMEPAD_RIGHT_SHOULDER, cTabNext}, {XINPUT_GAMEPAD_Y, cReset}};
    bool any_pad = false;
    for (const P &q : pads)
        if (nb & q.bit) {
            cmds.push_back(q.c);
            any_pad = true;
            if (q.c <= cRight) {
                in.held = q.c;
                in.held_next = now + 380;
            }
        }
    if (stick_new) {
        Cmd c = stick == -1 ? cUp : stick == 1 ? cDown : stick == -2 ? cLeft : cRight;
        cmds.push_back(c);
        any_pad = true;
        in.held = c;
        in.held_next = now + 380;
    }
    // repeat while a direction stays down
    if (in.held != cNone) {
        bool down = false;
        switch (in.held) {
        case cUp: down = key(VK_UP) || key('W') || (b & XINPUT_GAMEPAD_DPAD_UP) || stick == -1; break;
        case cDown: down = key(VK_DOWN) || key('S') || (b & XINPUT_GAMEPAD_DPAD_DOWN) || stick == 1; break;
        case cLeft: down = key(VK_LEFT) || key('A') || (b & XINPUT_GAMEPAD_DPAD_LEFT) || stick == -2; break;
        case cRight: down = key(VK_RIGHT) || key('D') || (b & XINPUT_GAMEPAD_DPAD_RIGHT) || stick == 2; break;
        default: break;
        }
        if (!down) in.held = cNone;
        else if (now >= in.held_next) {
            cmds.push_back(in.held);
            in.held_next = now + 70;
        }
    }
    // mouse
    float mx, my;
    bool inside = pointer(cw, ch, &mx, &my);
    bool lmb = key(VK_LBUTTON), rmb = key(VK_RBUTTON);
    bool lclick = lmb && !in.lmb, rclick = rmb && !in.rmb;
    in.lmb = lmb;
    in.rmb = rmb;
    int wheel = host3d::menu_wheel_take();
    if (s.page == Page::Bindings && s.bindings.pad && (p.xinput || p.ps)) {
        const bool ps = !p.xinput || (p.ps && (nb ? (nb & p.ps_buttons) != 0 : s.bindings.playstation));
        if (ps != s.bindings.playstation) { s.bindings.playstation = ps; refresh_bindings(m); }
    }
    if (was_listening) {
        poll_binding_capture(m, p, wheel);
        cmds.clear();
        in.held = cNone;
        lclick = rclick = false;
        wheel = 0;
    }
    if (!was_listening && inside && (std::fabs(mx - in.mx) > 2 || std::fabs(my - in.my) > 2 || lclick || rclick || wheel)) {
        in.mx = mx;
        in.my = my;
        sm2prompt::keyboard();
        if (s.device != Device::KeyboardMouse) m.dirty = true;
        s.device = Device::KeyboardMouse;
        s.mouse_x = mx;
        s.mouse_y = my;
        mouse_hover(m);
    }
    if (any_pad) sm2prompt::menu_pad(p.ps && (!p.xinput || (nb & p.ps_buttons) || (stick_new && p.ps_stick)));
    else if (any_key) sm2prompt::keyboard();
    if (any_pad && s.device != Device::Gamepad) {
        s.device = Device::Gamepad;
        m.dirty = true;
    } else if (any_key && s.device != Device::KeyboardMouse) {
        s.device = Device::KeyboardMouse;
        m.dirty = true;
    }
    // scripted steps (tests)
    bool shot = false;
    for (const Step &st : script_due()) {
        const std::string &w = st.what;
        if (w == "up") command(m, cUp);
        else if (w == "down") command(m, cDown);
        else if (w == "left") command(m, cLeft);
        else if (w == "right") command(m, cRight);
        else if (w == "ok") command(m, cOk);
        else if (w == "back") command(m, cBack);
        else if (w == "close") command(m, cClose);
        else if (w == "tab+") command(m, cTabNext);
        else if (w == "tab-") command(m, cTabPrev);
        else if (w == "reset") command(m, cReset);
        else if (g_cfg.background && s.page == Page::Bindings && w == "key") {
            const int vk = st.argument == "Alt" ? VK_LMENU : sm2keys::parse_key(st.argument);
            if (s.bindings.listening) capture_binding(m, false, vk);
            else if (vk == VK_DELETE || vk == VK_BACK) command(m, cClear);
            else if (vk == VK_ESCAPE) command(m, cBack);
        } else if (g_cfg.background && s.page == Page::Bindings && w == "button") {
            for (int k = 0; k < sm2pad::kPhys; ++k)
                if (st.argument == sm2pad::phys_ini(k)) { capture_binding(m, true, k); break; }
        }
        else if (w == "pad" || w == "ps") { sm2prompt::menu_pad(w == "ps"); s.device = Device::Gamepad; m.dirty = true; }
        else if (w == "mouse") { sm2prompt::keyboard(); s.device = Device::KeyboardMouse; m.dirty = true; }
        else if (w == "move" || w == "click") {
            float k = ch / 1080.0f;
            s.device = Device::KeyboardMouse;
            s.mouse_x = st.x * k;
            s.mouse_y = st.y * k;
            in.mx = s.mouse_x;
            in.my = s.mouse_y;
            mouse_hover(m);
            m.dirty = true;
            if (w == "click") mouse_click(m);
        } else if (w == "shot") shot = true;
    }
    if (!m.source_goals.empty() || !m.source_todo.empty()) refresh_progress_hints(m);
    if (s.page == Page::Guide) refresh_guide(m);
    const auto hints = sm2prompt::display_mode();
    const bool pad_hints = hints != sm2prompt::Mode::Keyboard, ps_hints = hints == sm2prompt::Mode::PlayStation;
    if (s.pad_hints != int(pad_hints) || s.ps_hints != ps_hints) {
        s.pad_hints = pad_hints; s.ps_hints = ps_hints; m.dirty = true;
    }
    if (shot) m.dirty = true; // drawn this frame
    // the mouse acts
    if (inside && s.device == Device::KeyboardMouse) {
        if (lclick) mouse_click(m);
        if (rclick) command(m, cBack);
        if (wheel && s.page == Page::Bindings && !s.bindings.listening)
            command(m, wheel > 0 ? cUp : cDown);
        if (wheel && s.page == Page::Options && m.hit.overflow && m.drag < 0) {
            // a tab longer than the page: the wheel scrolls it (and leaves values alone); the row under the pointer
            // is found again once the scrolled page is drawn and the wheel has stopped
            s.scroll = std::max(0, s.scroll - wheel);
            s.row = -1;
            m.dirty = true;
            m.rehover = true;
        } else if (m.rehover && !wheel && !m.dirty) {
            m.rehover = false;
            mouse_hover(m);
        } else if (wheel && s.page == Page::Options && selectable(m, s.row)) {
            const OptionRow &r = s.tabs[s.tab].rows[s.row];
            if (r.kind == OptionRow::Slider || r.kind == OptionRow::Choice) step(m, wheel > 0 ? 1 : -1);
        } else if (wheel && (s.page == Page::Pause || s.page == Page::Title)) command(m, wheel > 0 ? cUp : cDown);
        else if (wheel && s.page == Page::Progress && s.prog_tab == 1) {
            s.line_scroll = std::max(0, m.hit.line_scroll - wheel); // the lines of the group, one per notch
            m.dirty = true;
        } else if (wheel && s.page == Page::Progress && s.prog_tab == 2) command(m, wheel > 0 ? cUp : cDown);
        else if (wheel && s.page == Page::Shop && !s.shop_asking) command(m, wheel > 0 ? cUp : cDown); // a row of tiles
    }
    if (m.drag >= 0) {
        if (!lmb) m.drag = -1;
        else if (inside) slider_to(m, m.drag, mx);
    }
    for (Cmd c : cmds) {
        if (m.closing) break;
        command(m, c);
    }
    if (shot) {
        static int n;
        char tag[32];
        snprintf(tag, sizeof tag, "menu_%02d", n++);
        g_shot = tag; // saved by run() once this frame is drawn
    }
}

// ---------------------------------------------------------------- drawing
Canvas &g_canvas = *new Canvas, &g_cursor_canvas = *new Canvas; // never destroyed (no COM release at unload)
IDirect3DTexture9 *g_tex, *g_cursor_tex;
int g_tex_w, g_tex_h, g_cursor_px;
std::vector<uint8_t> g_back; // the frozen frame (BGRA), the backdrop
int g_back_w, g_back_h;

void release_textures()
{
    if (g_tex) g_tex->Release();
    if (g_cursor_tex) g_cursor_tex->Release();
    g_tex = g_cursor_tex = nullptr;
    g_tex_w = g_tex_h = g_cursor_px = 0;
}

IDirect3DTexture9 *make_texture(int w, int h)
{
    IDirect3DTexture9 *t = nullptr;
    DWORD usage = host3d::is_ex() ? D3DUSAGE_DYNAMIC : 0;
    D3DPOOL pool = host3d::is_ex() ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
    if (FAILED(host3d::dev()->CreateTexture(w, h, 1, usage, D3DFMT_A8R8G8B8, pool, &t, nullptr))) return nullptr;
    return t;
}

bool upload(Canvas &c, IDirect3DTexture9 *t)
{
    std::vector<uint8_t> px;
    int stride = 0;
    if (!c.read_pixels(px, stride)) return false;
    D3DLOCKED_RECT lr;
    if (FAILED(t->LockRect(0, &lr, nullptr, host3d::is_ex() ? D3DLOCK_DISCARD : 0))) return false;
    for (int y = 0; y < c.height(); y++) memcpy((uint8_t *)lr.pBits + y * lr.Pitch, px.data() + y * stride, (size_t)c.width() * 4);
    t->UnlockRect(0);
    return true;
}

// The game's picture as it is now (call between ov::begin and ov::end, after recompose): the backdrop.
void grab_backdrop()
{
    IDirect3DDevice9 *d = host3d::dev();
    IDirect3DSurface9 *rt = nullptr, *sys = nullptr;
    g_back.clear();
    if (FAILED(d->GetRenderTarget(0, &rt))) return;
    D3DSURFACE_DESC desc;
    rt->GetDesc(&desc);
    RECT frame, pic;
    host3d::frame_layout(&frame, &pic);
    if ((desc.Format == D3DFMT_X8R8G8B8 || desc.Format == D3DFMT_A8R8G8B8) && desc.MultiSampleType == D3DMULTISAMPLE_NONE &&
        SUCCEEDED(d->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(d->GetRenderTargetData(rt, sys))) {
        D3DLOCKED_RECT lr;
        int x0 = std::max(0L, pic.left), y0 = std::max(0L, pic.top);
        int w = std::min((int)desc.Width, (int)pic.right) - x0, h = std::min((int)desc.Height, (int)pic.bottom) - y0;
        if (w > 0 && h > 0 && SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            g_back.resize((size_t)w * h * 4);
            for (int y = 0; y < h; y++) {
                const uint8_t *src = (const uint8_t *)lr.pBits + (size_t)(y0 + y) * lr.Pitch + (size_t)x0 * 4;
                uint8_t *dst = g_back.data() + (size_t)y * w * 4;
                memcpy(dst, src, (size_t)w * 4);
                for (int x = 0; x < w; x++) dst[x * 4 + 3] = 255;
            }
            sys->UnlockRect();
            g_back_w = w;
            g_back_h = h;
        }
    }
    if (sys) sys->Release();
    rt->Release();
}

struct V {
    float x, y, z, rhw;
    DWORD c;
    float u, v;
};

void quad(IDirect3DTexture9 *t, float x, float y, float w, float h, float a, bool premultiplied)
{
    IDirect3DDevice9 *d = host3d::dev();
    int k = std::clamp((int)std::lround(a * 255), 0, 255);
    DWORD c = premultiplied ? D3DCOLOR_ARGB(k, k, k, k) : D3DCOLOR_ARGB(k, 255, 255, 255);
    d->SetRenderState(D3DRS_SRCBLEND, premultiplied ? D3DBLEND_ONE : D3DBLEND_SRCALPHA);
    d->SetTexture(0, t);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    V q[4] = {{x - 0.5f, y - 0.5f, 0, 1, c, 0, 0}, {x + w - 0.5f, y - 0.5f, 0, 1, c, 1, 0},
              {x - 0.5f, y + h - 0.5f, 0, 1, c, 0, 1}, {x + w - 0.5f, y + h - 0.5f, 0, 1, c, 1, 1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    d->SetTexture(0, nullptr);
}

float ease_out(float t) { return 1 - (1 - t) * (1 - t) * (1 - t); }

// The game's x87 and SSE modes (seen: rounding that turned 1.20 into 1.19) are not the C runtime's. The menu's
// arithmetic, printf, Direct2D and DirectWrite run with the defaults; the game gets its own back before any of its
// code runs again.
struct HostFpu {
    unsigned short x87 = 0;
    unsigned int sse = 0;
    bool saved = false;
    void enter()
    {
        unsigned short cw, def = 0x027F; // 53-bit precision, round to nearest, exceptions masked
        __asm fnstcw cw
        __asm fldcw def
        x87 = cw;
        sse = _mm_getcsr();
        _mm_setcsr(0x1F80);
        saved = true;
        static bool logged;
        if (!logged) logf("[menu] the game's floating-point modes: x87 0x%04x, MXCSR 0x%08x", x87, sse);
        logged = true;
    }
    void restore()
    {
        if (!saved) return;
        unsigned short cw = x87;
        __asm fldcw cw
        _mm_setcsr(sse);
        saved = false;
    }
    ~HostFpu() { restore(); }
};

// ---------------------------------------------------------------- the modal loop (game thread, in D3DDevice_Swap)
void run()
{
    HostFpu fpu;
    fpu.enter();
    g_open = true;
    timing_pause(true);
    stop_rumble();
    static const bool com = (CoInitializeEx(nullptr, COINIT_MULTITHREADED), true); // WIC (the canvas); kept for the thread
    (void)com;
    Menu m;
    build(m);
    Input in;
    in.init();
    host3d::follow_capture(false); // the pointer is free while the menu is open; gameplay takes it back
    host3d::set_menu_mode(true);
    host3d::set_cursor_hidden(true); // the menu draws its own pointer
    audio_out::set_volume(g_cfg.volume * 0.35f);
    logf("[menu] opened (%s)", english() ? "English" : "Chinese");

    // the frozen picture
    xd3d::ov::recompose();
    int W = 0, H = 0;
    if (xd3d::ov::begin(&W, &H)) {
        grab_backdrop();
        xd3d::ov::end();
    }
    int cw = 0, ch = 0;
    LARGE_INTEGER f, last;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&last);
    double render_ms_total = 0;
    int renders = 0;
    unsigned test_tick = 0;
    float shown_gamma = g_cfg.gamma; // brightness and FXAA change the game's picture: the backdrop follows
    int shown_aa = g_cfg.aa ? g_cfg.aa_method : 0; // the backdrop is grabbed again when the AA changes
    ULONGLONG regrabbed = 0;
    const int blur = (int)std::lround(28 * g_back_h / 1080.0f); // px of the backdrop
    for (;;) {
        if (sm2ui::window_test::enabled()) sm2ui::window_test::menu_tick(++test_tick);
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        float dt = std::min(0.1f, (float)(now.QuadPart - last.QuadPart) / f.QuadPart);
        last = now;
        // the canvas follows the window (at most 1440 lines; the texture is stretched beyond that)
        RECT frame, pic;
        host3d::frame_layout(&frame, &pic);
        int fw = frame.right, fh = frame.bottom;
        if (fw <= 0 || fh <= 0) break;
        float k = fh > 1440 ? 1440.0f / fh : 1.0f;
        int nw = std::max(320, (int)std::lround(fw * k)), nh = std::max(240, (int)std::lround(fh * k));
        if (nw != cw || nh != ch) {
            cw = nw;
            ch = nh;
            if (!g_canvas.init(cw, ch)) {
                logf("[menu] the canvas (%dx%d) could not be made", cw, ch);
                break;
            }
            if (!g_back.empty()) g_canvas.set_backdrop(g_back.data(), g_back_w, g_back_h, g_back_w * 4, blur);
            if (g_tex && (g_tex_w != cw || g_tex_h != ch)) {
                g_tex->Release();
                g_tex = nullptr;
            }
            if (!g_tex) {
                g_tex = make_texture(cw, ch);
                g_tex_w = cw;
                g_tex_h = ch;
            }
            // the pointer: drawn once at this scale
            float u = g_canvas.u();
            int cp = (int)std::ceil(40 * u);
            if (cp != g_cursor_px) {
                if (g_cursor_tex) g_cursor_tex->Release();
                g_cursor_tex = nullptr;
                g_cursor_px = cp;
                if (g_cursor_canvas.init(cp, cp)) {
                    g_cursor_canvas.set_unit(u);
                    g_cursor_canvas.begin();
                    g_cursor_canvas.clear(rgb(0, 0));
                    draw_cursor(g_cursor_canvas, 2 * u, 2 * u, u);
                    g_cursor_canvas.end();
                    g_cursor_tex = make_texture(cp, cp);
                    if (g_cursor_tex && !upload(g_cursor_canvas, g_cursor_tex)) {
                        g_cursor_tex->Release();
                        g_cursor_tex = nullptr;
                    }
                }
            }
            m.dirty = true;
        }
        if (!g_tex) {
            logf("[menu] no texture for the menu");
            break;
        }
        poll(m, in, (float)cw, (float)ch);
        if (exit_requested()) break;
        float target = m.closing ? 0.0f : 1.0f;
        if (m.anim != target) {
            m.anim = m.closing ? std::max(0.0f, m.anim - dt / 0.16f) : std::min(1.0f, m.anim + dt / 0.22f);
            m.dirty = true;
        }
        m.s.open = m.anim;
        // volume: the sound page plays it as set, the rest quieter
        audio_out::set_volume(g_cfg.volume * (m.s.page == Page::Options && m.s.tab == 2 ? 1.0f : 0.35f));
        if (m.dirty) {
            LARGE_INTEGER r0, r1;
            QueryPerformanceCounter(&r0);
            m.s.cursor = false;
            m.hit = HitMap();
            draw(g_canvas, m.s, m.hit);
            m.s.scroll = m.hit.scroll; // a long options tab: where its list now starts
            upload(g_canvas, g_tex);
            QueryPerformanceCounter(&r1);
            double ms = (r1.QuadPart - r0.QuadPart) * 1000.0 / f.QuadPart;
            render_ms_total += ms;
            if (renders++ == 0) logf("[menu] first page drawn in %.1f ms (%dx%d)", ms, cw, ch);
            m.dirty = false;
        }
        xd3d::ov::recompose();
        int ow, oh;
        if (xd3d::ov::begin(&ow, &oh)) {
            // the back buffer holds the game's picture as the output pass makes it now
            const int aa_now = g_cfg.aa ? g_cfg.aa_method : 0;
            if ((g_cfg.gamma != shown_gamma || aa_now != shown_aa) && GetTickCount64() - regrabbed >= 120) {
                shown_gamma = g_cfg.gamma;
                shown_aa = aa_now;
                regrabbed = GetTickCount64();
                grab_backdrop();
                if (!g_back.empty()) g_canvas.set_backdrop(g_back.data(), g_back_w, g_back_h, g_back_w * 4, blur);
                m.dirty = true; // drawn with the new backdrop on the next pass
            }
            float a = ease_out(m.anim);
            quad(g_tex, 0, 0, (float)ow, (float)oh, a, true);
            if (g_cursor_tex && m.s.device == Device::KeyboardMouse && m.s.mouse_x >= 0 && !m.closing) {
                float sx = (float)ow / cw, sy = (float)oh / ch;
                quad(g_cursor_tex, m.s.mouse_x * sx - 2 * g_canvas.u() * sx, m.s.mouse_y * sy - 2 * g_canvas.u() * sy,
                     g_cursor_px * sx, g_cursor_px * sy, a, true);
            }
            xd3d::ov::end();
        }
        if (!g_shot.empty()) {
            xd3d::screenshot_now(g_shot.c_str());
            g_shot.clear();
        }
        if (!xd3d::ov::present()) break;
        if (m.closing && m.anim <= 0) break;
        LARGE_INTEGER t2;
        QueryPerformanceCounter(&t2);
        double ms = (t2.QuadPart - now.QuadPart) * 1000.0 / f.QuadPart;
        if (ms < 15.0) Sleep((DWORD)(15.0 - ms));
    }
    if (renders) logf("[menu] %d pages drawn, %.1f ms on average", renders, render_ms_total / renders);
    release_textures();
    g_back.clear();
    g_back.shrink_to_fit();
    audio_out::set_volume(g_cfg.volume);
    host3d::set_cursor_hidden(false);
    host3d::set_menu_mode(false);
    host3d::menu_wheel_take();
    host3d::free_wheel_take();
    g_release_deadline = GetTickCount64() + 2000;
    g_release_wait = true;
    g_open = false;
    timing_pause(false);
    xd3d::ov::recompose(); // the game's own frame again for whatever presents next
    fpu.restore();         // the game's code may run from here on
    if (m.quit) {
        logf("[menu] quit");
        request_exit(0, "pause menu: quit");
        return;
    }
    logf("[menu] closed");
    if (m.game_page >= 0 && !exit_requested()) open_game_page(m.game_page);
    if (m.hand_action >= 0 && m.game_page == kSaveLoad && !exit_requested()) sm2progress::hand_over(m.hand_action, m.hand_slot);
    if (m.map && !exit_requested()) {
        logf("[menu] the game's map: Back for the game once the menu's keys are let go");
        g_map_until = 0;
        g_map_press = true;
    }
}

// ---------------------------------------------------------------- the title (game thread, every frame)
// Over the game's title screen ("press START": sm2ui::native page -2) the port's menu is drawn every frame while the
// game keeps running (its title music streams on): the game's controls are held back (blocking()) and the menu reads
// the keys itself. Start presses the game's own START on its title (the game then reads the save, or starts a new
// game with the name page); Options is the port's options page; Quit asks first. Once started, the menu stays away
// until the title page comes back.
// The same overlay redraws the game's own pages of batch 2 (shop, results, message boxes: sm2_pages.h) while the game
// keeps its page up underneath: the overlay shows what the page reads every frame and drives it with the page's own
// actions; it goes when the game's page goes.
struct TitleMenu {
    Menu m;
    Input in;
    bool on = false;   // drawn, holding the controls
    bool seen = false; // the page was up last frame (the menu opens once per appearance)
    int cw = 0, ch = 0;
    IDirect3DDevice9 *dev = nullptr;
    float last_a = 0;  // what the in-between frames redraw
    int mode = 0;      // 0 title, 1 native dialog or shop, 2 replaced gameplay tab
    sm2ui::native::Page underlying{};
    uint32_t serial = 0;      // mode 1: the page instance shown (opened once per instance)
    sm2pages::State st;       // mode 1: what the game's page shows this frame (its icons are valid this frame only)
    ULONGLONG busy_next = 0;  // mode 1: the busy marker's next redraw
};
TitleMenu *g_title;
std::atomic<bool> g_title_on{false};
void drop_icons();

void build_title(Menu &m)
{
    MenuState &s = m.s;
    m.title = true;
    s.page = Page::Title;
    s.english = english();
    const bool saved = sm2progress::has_save();
    struct Item { Act a; std::wstring label, note; bool danger, gap; };
    const Item items[] = {
        {aResume, T(L"\x5F00\x59CB\x6E38\x620F", L"Start"), // 开始游戏
         saved ? T(L"\x8BFB\x53D6\x5B58\x6863\xFF0C\x56DE\x5230\x57CE\x5E02", L"Load your save and go back to the city") // 读取存档，回到城市
               : T(L"\x5F00\x59CB\x65B0\x6E38\x620F\xFF08\x5148\x8F93\x5165\x540D\x5B57\xFF09", L"Start a new game (enter a name first)"), // 开始新游戏（先输入名字）
         false, false},
        {aOptions, T(L"\x9009\x9879", L"Options"), T(L"\x753B\x9762\x3001\x58F0\x97F3\x4E0E\x64CD\x4F5C", L"Display, sound and controls"), // 选项 / 画面、声音与操作
         false, false},
        {aQuit, T(L"\x9000\x51FA\x6E38\x620F", L"Quit game"), T(L"\x5173\x95ED\x6E38\x620F", L"Close the game"), true, true}, // 退出游戏 / 关闭游戏
    };
    for (const Item &it : items) {
        PauseItem p;
        p.label = it.label;
        p.note = it.note;
        p.sub = it.a == aOptions;
        p.danger = it.danger;
        p.gap_before = it.gap;
        s.items.push_back(p);
        m.acts.push_back(it.a);
    }
    s.hover = 0;
    s.version = T(L"\x7B80\x4F53\x4E2D\x6587\x7248 \x00B7 PC \x79FB\x690D ", L"PC port ") + widen(SM2_VERSION); // 简体中文版 · PC 移植
    // the Chinese build's credit line (the patch draws it on the title; the menu's band covers that part)
    if (!english()) s.credit = L"\x7B80\x4F53\x4E2D\x6587\x7248\x7531\x6708\x6D77\x6C49\x5316\x7EC4\x53D1\x5E03\x3000\x7981\x6B62\x76D7\x5356";
    // 简体中文版由月海汉化组发布　禁止盗卖
    m.tabs = build_tabs(m);
    refresh(m);
    s.tab = 0;
    s.row = -1;
}

bool replaced_tab(const sm2ui::native::Page &p)
{
    constexpr uintptr_t types[] = {0x46DEE8, 0x46E110, 0x46DFA0, 0x46E3F0, 0x46E058, 0x46E1C8, 0x46E4A8};
    return !p.front && p.id >= 0 && p.id < int(std::size(types)) && p.object &&
        *reinterpret_cast<const uintptr_t *>(p.object) == types[p.id];
}

void build_game_tab(Menu &m, const sm2ui::native::Page &p)
{
    build(m);
    auto &s = m.s;
    if (p.id == 2 || p.id == 4) {
        s.page = Page::Options;
        set_tab(m, p.id == 4 ? 3 : 0);
        if (p.id == 4) open_guide(m);
    } else {
        open_progress(m, p.id == 3 || p.id == 6 ? 2 : p.id == 0 ? 0 : 1);
        if (s.prog_tab == 2) {
            int slot = p.id == 6 ? sm2ui::native::selection(p) : s.slot;
            int action = p.id == 6 ? *reinterpret_cast<const int *>(p.object + 228) : sm2ui::native::selection(p);
            bool timed_out = false;
            sm2progress::take_return(slot, action, timed_out);
            s.slot = std::clamp(slot, 0, 2);
            s.slot_button = action == sm2progress::kLoad ? 1 : 0;
            s.newgame_hover = action == sm2progress::kNewGame;
            if (timed_out) {
                s.save_note = T(L"存档页未能打开，请重试。", L"The save page did not open. Please retry.");
                s.save_note_ok = false;
            }
        }
    }
    m.anim = 1;
    if (g_cfg.background) logf("[menu-route] native=%d page=%d slot=%d button=%d", p.id, int(s.page), s.slot+1, s.slot_button);
}

void finish_game_tab(const Menu &m, const sm2ui::native::Page &p)
{
    namespace nat = sm2ui::native;
    if (!replaced_tab(p) || nat::current() != p) return;
    if (m.hand_action >= 0) {
        if (p.id != 3 && p.id != 6) {
            if (p.id == 4 || p.id == 5) nat::button(p, nat::B);
            nat::confirm(nat::current(), {nat::Kind::Tab, kSaveLoad});
        }
        sm2progress::hand_over(m.hand_action, m.hand_slot);
        return;
    }
    // The same close used by native START on both a tab and its child page.
    reinterpret_cast<char(__thiscall *)(uintptr_t)>(0x1DCE30)(p.system);
    if (m.map) { g_map_until = 0; g_map_press = true; }
}

bool g_front_armed, g_front_left; // front_cover_frame: between the title's START and the game

void title_open(int mode, const sm2pages::State &st, const sm2ui::native::Page &p)
{
    if (!g_title) g_title = new TitleMenu; // kept: a Canvas is never destroyed (no COM release at unload)
    TitleMenu &t = *g_title;
    t.m = Menu();
    t.mode = mode;
    t.underlying = p;
    t.serial = st.serial;
    t.st = st;
    t.busy_next = 0;
    g_native_ops.clear();
    if (mode == 0) build_title(t.m);
    else if (mode == 2) build_game_tab(t.m,p);
    else {
        t.m.native = true;
        t.m.s.english = english();
        apply_native(t.m, st);
        if (st.kind == sm2pages::Kind::Cinema || p.id == 7) t.m.anim = 1;
    }
    t.in = Input();
    t.in.init();
    t.cw = t.ch = 0;
    t.on = true;
    g_title_on = true;
    static const bool com = (CoInitializeEx(nullptr, COINIT_MULTITHREADED), true);
    (void)com;
    host3d::follow_capture(false);
    host3d::set_menu_mode(true);
    host3d::set_cursor_hidden(true);
    // the picture under the menu: the side bars of a wide window show it blurred
    xd3d::ov::recompose();
    int W = 0, H = 0;
    if (xd3d::ov::begin(&W, &H)) {
        if (g_front_armed) draw_front_backdrop(W, H); // the front end after START: the port's backdrop, not its art
        grab_backdrop();
        xd3d::ov::end();
    }
    if (mode == 0) logf("[menu] the title: the port's menu (%s)", english() ? "English" : "Chinese");
    else logf("[menu] the game's page (kind %d, serial %u): the port's page (%s)", (int)st.kind, st.serial, english() ? "English" : "Chinese");
}

void title_close()
{
    TitleMenu &t = *g_title;
    t.on = false;
    drop_icons();
    release_textures();
    g_back.clear();
    g_back.shrink_to_fit();
    audio_out::set_volume(g_cfg.volume);
    host3d::set_cursor_hidden(false);
    host3d::set_menu_mode(false);
    host3d::menu_wheel_take();
    host3d::free_wheel_take();
    g_release_deadline = GetTickCount64() + 2000;
    g_release_wait = true;
    g_title_on = false;
}

// a part of a texture with straight alpha (the game's icons)
void quad_uv(IDirect3DTexture9 *t, float x, float y, float w, float h, float u0, float v0, float u1, float v1, float a)
{
    IDirect3DDevice9 *d = host3d::dev();
    const int k = std::clamp((int)std::lround(a * 255), 0, 255);
    const DWORD c = D3DCOLOR_ARGB(k, 255, 255, 255);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetTexture(0, t);
    d->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_MODULATE);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1);
    V q[4] = {{x - 0.5f, y - 0.5f, 0, 1, c, u0, v0}, {x + w - 0.5f, y - 0.5f, 0, 1, c, u1, v0},
              {x - 0.5f, y + h - 0.5f, 0, 1, c, u0, v1}, {x + w - 0.5f, y + h - 0.5f, 0, 1, c, u1, v1}};
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    d->SetTexture(0, nullptr);
}

// The shop's icons are the game's own textures: held (AddRef) from one game frame to the next so the in-between
// frames can draw them too.
struct HeldIcon {
    IDirect3DTexture9 *tex = nullptr;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
};
std::vector<HeldIcon> g_icons; // index = shop item; the last = the big one

void drop_icons()
{
    for (HeldIcon &h : g_icons)
        if (h.tex) h.tex->Release();
    g_icons.clear();
}

void hold_icons(const TitleMenu &t)
{
    drop_icons();
    if (t.mode != 1 || t.st.kind != sm2pages::Kind::Shop || t.m.s.page != Page::Shop) return;
    const std::vector<sm2pages::ShopItem> &items = t.st.shop.items;
    const int n = (int)items.size();
    if ((int)t.m.hit.icons.size() != n + 1) return;
    g_icons.assign(n + 1, HeldIcon{});
    auto take = [&](int slot, int item) {
        if (item < 0 || item >= n || !items[item].icon) return;
        const sm2pages::ShopItem &it = items[item];
        g_icons[slot] = HeldIcon{it.icon, it.u0, it.v0, it.u1, it.v1};
        it.icon->AddRef();
    };
    for (int i = 0; i < n; i++)
        if (t.m.hit.icons[i].w > 0) take(i, i);
    take(n, t.m.hit.icon_big);
}

void title_quad(TitleMenu &t, float a)
{
    int ow, oh;
    if (!g_tex || !xd3d::ov::begin(&ow, &oh)) return;
    quad(g_tex, 0, 0, (float)ow, (float)oh, a, true);
    if (t.mode == 1 && !g_icons.empty() && g_icons.size() == t.m.hit.icons.size()) {
        const float sx = (float)ow / t.cw, sy = (float)oh / t.ch;
        for (size_t i = 0; i < g_icons.size(); i++) {
            const HeldIcon &h = g_icons[i];
            const Box &b = t.m.hit.icons[i];
            if (!h.tex || b.w <= 0) continue;
            const bool dim = i + 1 < g_icons.size() && i < t.m.s.shop_items.size() && t.m.s.shop_items[i].status == 3;
            quad_uv(h.tex, b.x * sx, b.y * sy, b.w * sx, b.h * sy, h.u0, h.v0, h.u1, h.v1, a * (dim ? 0.55f : 1.0f));
        }
    }
    if (g_cursor_tex && t.m.s.device == Device::KeyboardMouse && t.m.s.mouse_x >= 0 && !t.m.closing) {
        float sx = (float)ow / t.cw, sy = (float)oh / t.ch;
        quad(g_cursor_tex, t.m.s.mouse_x * sx - 2 * g_canvas.u() * sx, t.m.s.mouse_y * sy - 2 * g_canvas.u() * sy,
             g_cursor_px * sx, g_cursor_px * sy, a, true);
    }
    xd3d::ov::end();
}

// The game's front end between the title's START and the game (the boot save pages, the name page, the swing
// question) shows its own backdrop art between its pages and while one changes. From the hand-off of START until the
// front end goes (the game loads) or comes back to the title, those gaps get the port's plain backdrop; the pages the
// port does not redraw stay the game's.
void front_cover_frame()
{
    const sm2ui::native::Front f = sm2ui::native::front();
    bool cover = false;
    if (f.state < 0 || !g_cfg.pages_menu) g_front_armed = false;
    else if (g_front_armed) {
        if (f.state != 3) g_front_left = true;
        else if (g_front_left) g_front_armed = false; // back on the title
        if (g_front_armed) {
            const sm2ui::native::Page p = sm2ui::native::current();
            cover = !p.object || p.id == -2; // a gap, or the title until the front end moves on
        }
    }
    if (g_cfg.background) { // tests: what the front end shows, logged when it changes
        static sm2ui::native::Front last{-2, -2, 0};
        static bool last_cover;
        if (f.state != last.state || f.id != last.id || f.vt != last.vt || cover != last_cover)
            logf("[menu] front end state=%d page=%d vt=%08x cover=%d frame=%u", f.state, f.id, (unsigned)f.vt, (int)cover,
                 g_frame_count.load());
        last = f;
        last_cover = cover;
    }
    if (!cover) return;
    int ow = 0, oh = 0;
    HostFpu fpu;
    fpu.enter();
    if (xd3d::ov::begin(&ow, &oh)) {
        draw_front_backdrop(ow, oh);
        xd3d::ov::end();
    }
    fpu.restore();
}

void title_frame()
{
    sm2ui::native::Page p = sm2ui::native::current();
    const bool live = !exit_requested();
    const bool title_up = g_cfg.title_menu && live && p.id == -2 && p.object;
    sm2pages::State st;
    bool page_up = false;
    if (!title_up && g_cfg.pages_menu && live) {
        HostFpu fpu; // the game's texts decoded and formatted with the C runtime's modes
        fpu.enter();
        page_up = sm2pages::read(st) && st.kind != sm2pages::Kind::None;
        if (g_cfg.background) sm2pages::trace(st); // tests: what the page shows, logged when it changes
    }
    const bool tab_up = live && g_cfg.pages_menu && replaced_tab(p) && !sm2progress::navigating();
    const int want = title_up ? 0 : page_up ? 1 : tab_up ? 2 : -1;
    if (g_title && g_title->on && g_title->mode != want) {
        if (g_title->mode == 1) logf("[menu] the game's page went: the port's page too");
        title_close();
    }
    if (want < 0) {
        if (g_title) g_title->seen = false;
        return;
    }
    // another of the game's pages: opened anew. The shop's buy question is the same page in another mode (serial).
    const bool another = g_title && ((want == 2 && g_title->underlying != p) ||
        (want == 1 && g_title->serial != st.serial &&
         !(st.kind == sm2pages::Kind::Shop && g_title->st.kind == sm2pages::Kind::Shop)));
    if (g_title && want == 1 && !another) g_title->serial = st.serial;
    if (!g_title || !g_title->seen || g_title->mode != want || another) {
        if (g_title && g_title->on) title_close(); // another of the game's pages: opened anew (its own backdrop)
        HostFpu open_fpu;
        open_fpu.enter();
        title_open(want, st, p);
        g_title->seen = true;
    }
    TitleMenu &t = *g_title;
    if (!t.on) return;
    Menu &m = t.m;
    HostFpu fpu;
    fpu.enter();
    if (t.mode == 1) {
        t.st = st;
        apply_native(m, st); // the game's page as it is now (its own timers and answers move it on too)
    }
    static LARGE_INTEGER f, last;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = last.QuadPart ? std::min(0.1f, (float)(now.QuadPart - last.QuadPart) / f.QuadPart) : 0.016f;
    last = now;
    RECT frame, pic;
    host3d::frame_layout(&frame, &pic);
    int fw = frame.right, fh = frame.bottom;
    if (fw <= 0 || fh <= 0) return;
    float k = fh > 1440 ? 1440.0f / fh : 1.0f;
    int nw = std::max(320, (int)std::lround(fw * k)), nh = std::max(240, (int)std::lround(fh * k));
    if (nw != t.cw || nh != t.ch || host3d::dev() != t.dev) {
        if (host3d::dev() != t.dev) release_textures();
        t.dev = host3d::dev();
        t.cw = nw;
        t.ch = nh;
        if (!g_canvas.init(t.cw, t.ch)) {
            logf("[menu] the canvas (%dx%d) could not be made; the game's own page stays", t.cw, t.ch);
            title_close();
            return;
        }
        const int blur = (int)std::lround(28 * std::max(1, g_back_h) / 1080.0f);
        if (!g_back.empty()) g_canvas.set_backdrop(g_back.data(), g_back_w, g_back_h, g_back_w * 4, blur);
        if (g_tex && (g_tex_w != t.cw || g_tex_h != t.ch)) {
            g_tex->Release();
            g_tex = nullptr;
        }
        if (!g_tex) {
            g_tex = make_texture(t.cw, t.ch);
            g_tex_w = t.cw;
            g_tex_h = t.ch;
        }
        float u = g_canvas.u();
        int cp = (int)std::ceil(40 * u);
        if (cp != g_cursor_px || !g_cursor_tex) {
            if (g_cursor_tex) g_cursor_tex->Release();
            g_cursor_tex = nullptr;
            g_cursor_px = cp;
            if (g_cursor_canvas.init(cp, cp)) {
                g_cursor_canvas.set_unit(u);
                g_cursor_canvas.begin();
                g_cursor_canvas.clear(rgb(0, 0));
                draw_cursor(g_cursor_canvas, 2 * u, 2 * u, u);
                g_cursor_canvas.end();
                g_cursor_tex = make_texture(cp, cp);
                if (g_cursor_tex && !upload(g_cursor_canvas, g_cursor_tex)) {
                    g_cursor_tex->Release();
                    g_cursor_tex = nullptr;
                }
            }
        }
        m.dirty = true;
    }
    if (!g_tex) return;
    if (!m.closing) poll(m, t.in, (float)t.cw, (float)t.ch);
    float target = m.closing ? 0.0f : 1.0f;
    if (m.anim != target) {
        m.anim = m.closing ? std::max(0.0f, m.anim - dt / 0.16f) : std::min(1.0f, m.anim + dt / 0.22f);
        m.dirty = true;
    }
    m.s.open = m.anim;
    audio_out::set_volume(g_cfg.volume); // the title's music as set (the options' sound page plays it too)
    if (t.mode == 1 && m.s.page == Page::Message && m.s.msg_answers.empty()) {
        // the game is busy: the marker turns (redrawn about 15 times a second, not every frame)
        m.s.busy_phase = std::fmod(m.s.busy_phase + dt * 0.9f, 1.0f);
        const ULONGLONG ms = GetTickCount64();
        if (ms >= t.busy_next) {
            t.busy_next = ms + 66;
            m.dirty = true;
        }
    }
    if (m.closing && m.anim <= 0) {
        const bool quit = m.quit, start = m.title_start;
        title_close();
        fpu.restore();
        if (quit) {
            logf("[menu] quit (title)");
            request_exit(0, "title menu: quit");
        } else if (t.mode == 2) {
            finish_game_tab(m, p);
            t.seen = false;
        } else if (start) {
            sm2ui::native::Page now = sm2ui::native::current();
            logf("[menu] the title: the game's own START");
            if (now.id == -2 && now.object) {
                sm2ui::native::confirm(now, sm2ui::native::Hit{sm2ui::native::Kind::Title, sm2ui::native::Start, 20, 32, 620, 460});
                g_front_armed = true; // the front end's own backdrop is covered until a page of it or the game
                g_front_left = false;
            }
        }
        return;
    }
    if (m.dirty) {
        m.s.cursor = false;
        m.hit = HitMap();
        draw(g_canvas, m.s, m.hit);
        m.s.scroll = m.hit.scroll;
        m.s.line_scroll = m.hit.line_scroll;
        m.s.shop_scroll = m.hit.shop_scroll; // the shop: where its tiles now start
        upload(g_canvas, g_tex);
        m.dirty = false;
    }
    hold_icons(t); // this frame's textures of the game (the shop's icons), kept for the in-between frames
    t.last_a = ease_out(m.anim);
    title_quad(t, t.last_a);
    if (!g_shot.empty()) {
        xd3d::screenshot_now(g_shot.c_str());
        g_shot.clear();
    }
    fpu.restore();
    if (!g_native_ops.empty()) {
        native_run_ops();    // the game's page acts on what was pressed (the game's modes)
        m.native_key.clear(); // and the next frame shows what it did (a page busy with its own animation ignores keys)
    }
}

// Replaces the call at 0x1EED96 (ECX = the game object; sub_26ACA0 is __thiscall with no stack arguments).
uint8_t __fastcall start_pressed(uint8_t *game, void *)
{
    if (pause_screen_allowed(game)) {
        if (!g_open_request.exchange(true)) logf("[menu] START in gameplay: the port's pause menu");
        return 0;
    }
    return reinterpret_cast<uint8_t(__thiscall *)(uint8_t *)>(kPauseGame)(game);
}

char __fastcall draw_game_page(uintptr_t ui, void *)
{
    const int id = *reinterpret_cast<const int *>(ui + 24);
    if (id >= 0 && g_cfg.pages_menu) {
        const auto p = sm2ui::native::current();
        const bool nested = p.id == 12 && id >= 0 && id <= 7;
        if (p.system == ui && (replaced_tab(p) || (p.id == 7 && p.mode >= 0 && p.mode <= 6) ||
            (nested && sm2pages::covered()) || (p.id == 13 && sm2pages::cinema_list()))) {
            if (g_cfg.background) {
                static int previous = -1;
                static unsigned last = ~0u;
                const unsigned frame = g_frame_count.load();
                if (id != previous || frame-last>1) logf("[menu-route] suppressed original draw page=%d frame=%u",id,frame);
                previous=id; last=frame;
            }
            return 0;
        }
    }
    return reinterpret_cast<char(__thiscall *)(uintptr_t)>(0x1EA310)(ui);
}

} // namespace

void install()
{
    g_boot.fps60 = g_cfg.fps60;
    g_boot.widescreen = g_cfg.widescreen;
    g_boot.mouse_look = g_cfg.mouse_look;
    g_boot.speakers = g_cfg.speakers;
    g_boot.lang = g_cfg.game_language;
    if (!g_cfg.port_menu) {
        logf("[menu] pause_menu = game: START opens the game's own pause screen");
        return;
    }
    uint8_t *p = reinterpret_cast<uint8_t *>((uintptr_t)xbe_va(kStartCall));
    int32_t rel;
    memcpy(&rel, p + 1, 4);
    if (p[0] != 0xE8 || (uintptr_t)(p + 5 + rel) != (uintptr_t)xbe_va(kPauseGame)) {
        logf("[menu] 0x%08x is not the START check of this build; the game's own pause screen stays", (unsigned)kStartCall);
        return;
    }
    int32_t to = (int32_t)(reinterpret_cast<uintptr_t>(&start_pressed) - (uintptr_t)(p + 5));
    memcpy(p + 1, &to, 4);
    auto *draw_slot = reinterpret_cast<uintptr_t *>(xbe_va(0x46F3D8 + 28));
    if (g_cfg.pages_menu && *draw_slot == 0x1EA310) {
        DWORD old;
        if (VirtualProtect(draw_slot, sizeof(*draw_slot), PAGE_READWRITE, &old)) {
            *draw_slot = reinterpret_cast<uintptr_t>(&draw_game_page);
            VirtualProtect(draw_slot, sizeof(*draw_slot), old, &old);
            logf("[menu-route] original tab, slot and cinema draw interception active");
        }
    }
    FlushInstructionCache(GetCurrentProcess(), p, 5);
    g_installed = true;
    logf("[menu] START in gameplay opens the port's pause menu");
}

// ---------------------------------------------------------------- batch 3: PC-rendered subtitles, tutorial card & loading screen
bool batch3_active() { return g_cfg.batch3_ui && (g_cfg.background || g_cfg.port_menu); }

sm2prompt::Mode batch3_prompt_mode()
{
    return sm2prompt::display_mode();
}

std::wstring keycap_label(uint16_t vk)
{
    if (!vk) return T(L"未绑定", L"Unbound");
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::wstring(1, (wchar_t)vk);
    if (vk >= VK_F1 && vk <= VK_F12) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Num" + std::to_wstring(vk - VK_NUMPAD0);
    switch (vk) {
    case VK_SPACE: return L"Space";
    case VK_RETURN: return L"Enter";
    case VK_ESCAPE: return L"Esc";
    case VK_TAB: return L"Tab";
    case VK_BACK: return L"Bksp";
    case VK_LSHIFT: return L"Shift";
    case VK_RSHIFT: return L"RShift";
    case VK_LCONTROL: return L"Ctrl";
    case VK_RCONTROL: return L"RCtrl";
    case VK_UP: return L"\x2191";
    case VK_DOWN: return L"\x2193";
    case VK_LEFT: return L"\x2190";
    case VK_RIGHT: return L"\x2192";
    case VK_XBUTTON1: return L"MB4";
    case VK_XBUTTON2: return L"MB5";
    default: return widen(sm2keys::ini_name(vk));
    }
}

TutorialToken vk_to_token(uint16_t vk)
{
    if (vk == VK_LBUTTON) return {TutorialToken::Mouse, L"", 0, 0};
    if (vk == VK_RBUTTON) return {TutorialToken::Mouse, L"", 1, 0};
    if (vk == VK_MBUTTON) return {TutorialToken::Mouse, L"", 2, 0};
    if (vk == sm2keys::kWheelUp) return {TutorialToken::Key, T(L"\x6EDA\x8F6E \x2191", L"Wheel \x2191"), 0, 0};
    if (vk == sm2keys::kWheelDown) return {TutorialToken::Key, T(L"\x6EDA\x8F6E \x2193", L"Wheel \x2193"), 0, 0};
    return {TutorialToken::Key, keycap_label(vk), 0, 0};
}

TutorialToken glyph_to_token(char glyph, sm2prompt::Mode mode, int explicit_action = -1)
{
    constexpr int kFirst = '!', kLast = '1';

    static constexpr sm2keys::Input kMoves[] = {sm2keys::MoveUp, sm2keys::MoveDown, sm2keys::MoveLeft, sm2keys::MoveRight};
    const int c = (unsigned char)glyph;
    if (c < kFirst || c > kLast) return {TutorialToken::Key, L"?", 0, 0};
    const int a = explicit_action < 0 ? sm2control::glyph_action(glyph,mode!=sm2prompt::Mode::Original) : explicit_action;
    if (mode == sm2prompt::Mode::Keyboard) {
        auto primary = [](sm2keys::Input in) -> uint16_t {
            const auto keys = key_bindings();
            const auto &sl = keys.k[in];
            return sl[0] ? sl[0] : sl[1];
        };
        if (a >= 0) {
            const sm2keys::Input in = explicit_action < 0 && a >= sm2pad::PadUp ? kMoves[a - sm2pad::PadUp] : pad_keys[a];
            return vk_to_token(primary(in));
        }
        const std::wstring ku = keycap_label(primary(sm2keys::MoveUp)), kd = keycap_label(primary(sm2keys::MoveDown));
        const std::wstring kl = keycap_label(primary(sm2keys::MoveLeft)), kr = keycap_label(primary(sm2keys::MoveRight));
        if (c == '.') return {TutorialToken::Key, kl + L"/" + kr, 0, 0};
        if (c == '/') return {TutorialToken::Key, ku + L"/" + kd, 0, 0};
        if (ku == L"W" && kl == L"A" && kd == L"S" && kr == L"D") return {TutorialToken::Key, L"WASD", 0, 0};
        return {TutorialToken::Key, ku + kl + kd + kr, 0, 0};
    }
    const bool ps = (mode == sm2prompt::Mode::PlayStation);
    if (explicit_action < 0 && (a < 0 || a >= sm2pad::PadUp)) {
        const wchar_t *stk = ps ? L"L" : L"LS";
        if (a == sm2pad::PadUp) return {TutorialToken::PadShoulder, std::wstring(stk) + L" \x2191", 0, 0};
        if (a == sm2pad::PadDown) return {TutorialToken::PadShoulder, std::wstring(stk) + L" \x2193", 0, 0};
        if (a == sm2pad::PadLeft) return {TutorialToken::PadShoulder, std::wstring(stk) + L" \x2190", 0, 0};
        if (a == sm2pad::PadRight) return {TutorialToken::PadShoulder, std::wstring(stk) + L" \x2192", 0, 0};
        if (c == '.') return {TutorialToken::PadShoulder, std::wstring(stk) + L" \x2190\x2192", 0, 0};
        if (c == '/') return {TutorialToken::PadShoulder, std::wstring(stk) + L" \x2191\x2193", 0, 0};
        return {TutorialToken::PadShoulder, stk, 0, 0};
    }
    const unsigned p = mode == sm2prompt::Mode::Original ? sm2pad::info(a).def : pad_map().src[a];
    if (p <= sm2pad::pY) {
        if (ps) {
            static constexpr const wchar_t *kPsFace[] = {L"\x00D7", L"\x25CB", L"\x25A1", L"\x25B3"};
            static constexpr uint32_t kPsCol[] = {0x6B8EE6, 0xE8635A, 0xE579B5, 0x45C5A3};
            return {TutorialToken::PadFace, kPsFace[p], 0, kPsCol[p]};
        }
        static constexpr const wchar_t *kXbFace[] = {L"A", L"B", L"X", L"Y"};
        return {TutorialToken::PadFace, kXbFace[p], 0, 0};
    }
    static constexpr const wchar_t *kXbSh[] = {
        L"A", L"B", L"X", L"Y", L"LB", L"RB", L"LT", L"RT", L"VIEW", L"MENU", L"L3", L"R3",
        L"\x2191", L"\x2193", L"\x2190", L"\x2192",
    };
    static constexpr const wchar_t *kPsSh[] = {
        L"\x00D7", L"\x25CB", L"\x25A1", L"\x25B3", L"L1", L"R1", L"L2", L"R2", L"CREATE", L"OPTIONS", L"L3", L"R3",
        L"\x2191", L"\x2193", L"\x2190", L"\x2192",
    };
    return {TutorialToken::PadShoulder, (p < sm2pad::kPhys ? (ps ? kPsSh[p] : kXbSh[p]) : L"?"), 0, 0};
}

std::vector<TutorialToken> build_tutorial_tokens(const sm2batch3::TutorialState &tut, sm2prompt::Mode mode)
{
    std::vector<TutorialToken> out;
    out.reserve(tut.spans.size());
    for (const sm2batch3::TutorialSpan &sp : tut.spans) {
        if (sp.kind == sm2batch3::TutorialSpan::Kind::Text) {
            if (!sp.text.empty()) out.push_back({TutorialToken::Text, sp.text, 0, 0});
        } else if (sp.kind == sm2batch3::TutorialSpan::Kind::Newline) {
            out.push_back({TutorialToken::Newline, L"", 0, 0});
        } else if (sp.kind == sm2batch3::TutorialSpan::Kind::Action) {
            if (sp.glyph>=sm2control::MoveStick) out.push_back({mode==sm2prompt::Mode::Keyboard ? TutorialToken::Key : TutorialToken::PadShoulder,action_label(sp.glyph,mode)});
            else out.push_back(glyph_to_token('!', mode, sp.glyph));
        } else if (sp.kind == sm2batch3::TutorialSpan::Kind::Button) {
            out.push_back(glyph_to_token(sp.glyph, mode));
        }
    }
    return out;
}

struct TutOverlay {
    Canvas &canvas = *new Canvas; // never destroyed (no COM release at unload)
    IDirect3DTexture9 *tex = nullptr;
    IDirect3DDevice9 *dev = nullptr;
    int tex_w = 0, tex_h = 0;
    uint32_t serial = 0;
    sm2prompt::Mode mode = sm2prompt::Mode::Original;
    bool en = false;
    sm2keys::Bindings keys;
    sm2pad::Map pad;
    float u = 0;
    bool active = false;
    float alpha = 1.0f;
    float dx = 0, dy = 0, dw = 0, dh = 0;
};
TutOverlay *g_tut_ov;

void tut_overlay_draw()
{
    if (!g_tut_ov || !g_tut_ov->active || !g_tut_ov->tex || g_tut_ov->alpha <= 0.01f) return;
    int ow = 0, oh = 0;
    if (!xd3d::ov::begin(&ow, &oh)) return;
    quad(g_tut_ov->tex, g_tut_ov->dx, g_tut_ov->dy, g_tut_ov->dw, g_tut_ov->dh, g_tut_ov->alpha, true);
    xd3d::ov::end();
}

float tut_overlay_frame(const sm2batch3::TutorialState &tut)
{
    if (!batch3_active() || g_title_on || g_open || exit_requested() || !tut.visible || tut.alpha <= 0.01f || tut.spans.empty()) {
        if (g_tut_ov) g_tut_ov->active = false;
        return 0.0f;
    }
    RECT frame{}, pic{};
    host3d::frame_layout(&frame, &pic);
    const float pw = (float)(pic.right - pic.left), ph = (float)(pic.bottom - pic.top);
    if (pw <= 0 || ph <= 0) return 0.0f;
    if (!g_tut_ov) g_tut_ov = new TutOverlay;
    TutOverlay &ov = *g_tut_ov;
    const float u = ph / 1080.0f;
    const sm2prompt::Mode mode = batch3_prompt_mode();
    const bool en = english();
    IDirect3DDevice9 *d = host3d::dev();
    const bool changed = !ov.tex || ov.dev != d || ov.serial != tut.serial || ov.mode != mode || ov.en != en ||
                         !(ov.keys == key_bindings()) || std::memcmp(ov.pad.src, pad_map().src, sizeof(ov.pad.src)) != 0 ||
                         std::fabs(ov.u - u) > 0.002f;
    if (changed) {
        HostFpu fpu;
        fpu.enter();
        static const bool com = (CoInitializeEx(nullptr, COINIT_MULTITHREADED), true);
        (void)com;
        if (!ov.canvas.init(std::max(64, (int)std::ceil(pw)), std::max(64, (int)std::ceil(260 * u)))) return 0.0f;
        ov.canvas.set_unit(u);
        TutorialCardState st;
        st.tokens = build_tutorial_tokens(tut, mode);
        if (g_cfg.background && !g_cfg.text_log.empty()) {
            std::wstring resolved;
            for (const auto &token:st.tokens) {
                resolved += token.kind==TutorialToken::Text ? token.label : token.kind==TutorialToken::Mouse ?
                    L"[Mouse"+std::to_wstring(token.mouse_which+1)+L"]" : L"["+token.label+L"]";
            }
            logf("[tutorial-bind] frame=%u device=%s %s",g_frame_count.load()+1,sm2prompt::names[(int)mode],narrow(resolved).c_str());
        }
        st.english = en;
        st.full_frame = false;
        int cw = 0, ch = 0;
        measure_tutorial_card(ov.canvas, st, pw - 80.0f * u, cw, ch);
        if (cw <= 0 || ch <= 0 || !ov.canvas.init(cw, ch)) return 0.0f;
        ov.canvas.set_unit(u);
        draw_tutorial_card(ov.canvas, st);
        if (ov.tex && (ov.tex_w != cw || ov.tex_h != ch || ov.dev != d)) {
            ov.tex->Release();
            ov.tex = nullptr;
        }
        if (!ov.tex) ov.tex = make_texture(cw, ch);
        if (!ov.tex || !upload(ov.canvas, ov.tex)) {
            if (ov.tex) ov.tex->Release();
            ov.tex = nullptr;
            ov.active = false;
            return 0.0f;
        }
        ov.dev = d;
        ov.tex_w = cw;
        ov.tex_h = ch;
        ov.serial = tut.serial;
        ov.mode = mode;
        ov.en = en;
        ov.keys = key_bindings();
        ov.pad = pad_map();
        ov.u = u;
    }
    const float margin_b = 42.0f * u;
    ov.dx = std::round(pic.left + (pw - ov.tex_w) * 0.5f);
    ov.dy = std::round((float)pic.bottom - margin_b - ov.tex_h + 8.0f * u);
    ov.dw = (float)ov.tex_w;
    ov.dh = (float)ov.tex_h;
    ov.alpha = std::clamp(tut.alpha, 0.0f, 1.0f);
    ov.active = true;
    tut_overlay_draw();
    // Visual top of the card from pic.bottom so subtitles lift cleanly above it.
    return tut.alpha > 0.05f ? std::max(0.0f, (float)pic.bottom - (ov.dy + 8.0f * u)) : 0.0f;
}

struct LoadingOverlay {
    Canvas &canvas = *new Canvas; // never destroyed (no COM release at unload)
    IDirect3DTexture9 *tex = nullptr;
    IDirect3DDevice9 *dev = nullptr;
    int cw = 0, ch = 0;
    uint32_t serial = 0;
    std::wstring caption, subtitle;
    float progress = -1.0f;
    bool en = false;
    ULONGLONG start_ms = 0, next_ms = 0;
    bool active = false;
};
LoadingOverlay *g_load_ov;

void loading_overlay_clear()
{
    if (!g_load_ov) return;
    g_load_ov->active = false;
    if (g_load_ov->tex) {
        g_load_ov->tex->Release();
        g_load_ov->tex = nullptr;
    }
    g_load_ov->cw = g_load_ov->ch = 0;
}

void loading_overlay_draw()
{
    if (!g_load_ov || !g_load_ov->active || !g_load_ov->tex) return;
    int ow = 0, oh = 0;
    if (!xd3d::ov::begin(&ow, &oh)) return;
    quad(g_load_ov->tex, 0, 0, (float)ow, (float)oh, 1.0f, true);
    xd3d::ov::end();
}

void loading_overlay_frame(const sm2batch3::LoadingState &load)
{
    if (!batch3_active() || g_title_on || g_open || exit_requested() || !load.active) {
        loading_overlay_clear();
        return;
    }
    RECT frame{}, pic{};
    host3d::frame_layout(&frame, &pic);
    const int fw = frame.right, fh = frame.bottom;
    if (fw <= 0 || fh <= 0) return;
    const float k = fh > 1440 ? 1440.0f / fh : 1.0f;
    const int nw = std::max(320, (int)std::lround(fw * k)), nh = std::max(240, (int)std::lround(fh * k));
    if (!g_load_ov) g_load_ov = new LoadingOverlay;
    LoadingOverlay &ov = *g_load_ov;
    IDirect3DDevice9 *d = host3d::dev();
    const bool en = english();
    const ULONGLONG now = GetTickCount64();
    if (!ov.active || ov.serial != load.serial) ov.start_ms = now, ov.next_ms = 0;
    const bool changed = !ov.tex || ov.dev != d || ov.cw != nw || ov.ch != nh || ov.serial != load.serial ||
                         ov.caption != load.caption || ov.subtitle != load.subtitle || ov.en != en ||
                         std::fabs(ov.progress - load.progress) > 0.005f || now >= ov.next_ms;
    if (changed) {
        HostFpu fpu;
        fpu.enter();
        static const bool com = (CoInitializeEx(nullptr, COINIT_MULTITHREADED), true);
        (void)com;
        if (!ov.canvas.init(nw, nh)) return;
        LoadingUiState st;
        st.caption = load.caption;
        st.subtitle = load.subtitle;
        st.progress = load.progress;
        st.phase = std::fmod((float)(now - ov.start_ms) / 1100.0f, 1.0f);
        st.english = en;
        draw_loading_screen(ov.canvas, st);
        if (ov.tex && (ov.cw != nw || ov.ch != nh || ov.dev != d)) {
            ov.tex->Release();
            ov.tex = nullptr;
        }
        if (!ov.tex) ov.tex = make_texture(nw, nh);
        if (!ov.tex || !upload(ov.canvas, ov.tex)) {
            loading_overlay_clear();
            return;
        }
        ov.dev = d;
        ov.cw = nw;
        ov.ch = nh;
        ov.serial = load.serial;
        ov.caption = load.caption;
        ov.subtitle = load.subtitle;
        ov.progress = load.progress;
        ov.en = en;
        ov.next_ms = now + 66; // ~15 fps spinner redraw
    }
    ov.active = true;
    loading_overlay_draw();
}

struct SubOverlay {
    Canvas &canvas = *new Canvas; // never destroyed (no COM release at unload)
    IDirect3DTexture9 *tex = nullptr;
    IDirect3DDevice9 *dev = nullptr;
    int tex_w = 0, tex_h = 0;
    std::vector<std::wstring> lines;
    uint32_t cue_bindings=0;
    sm2prompt::Mode cue_mode=sm2prompt::Mode::Original;
    bool tutorial_voice=false;
    int bg = -1, size = -1;
    float caption_width = 0;
    float u = 0;
    bool active = false;
    float dx = 0, dy = 0, dw = 0, dh = 0;
};
SubOverlay *g_sub_ov;

void sub_overlay_draw()
{
    if (!g_sub_ov || !g_sub_ov->active || !g_sub_ov->tex) return;
    int ow = 0, oh = 0;
    if (!xd3d::ov::begin(&ow, &oh)) return;
    quad(g_sub_ov->tex, g_sub_ov->dx, g_sub_ov->dy, g_sub_ov->dw, g_sub_ov->dh, 1.0f, true);
    xd3d::ov::end();
}

void sub_overlay_frame(float extra_lift_px, bool tut_handled)
{
    if (!g_cfg.sub_modern || ((g_title_on || g_open) && !sm2pages::playing_film()) || exit_requested()) {
        if (g_sub_ov) g_sub_ov->active = false;
        return;
    }
    sm2subs::Frame sf;
    if (!sm2subs::current_frame(sf) || sf.lines.empty()) {
        if (g_sub_ov) g_sub_ov->active = false;
        return;
    }
    RECT frame{}, pic{};
    host3d::frame_layout(&frame, &pic);
    const float pw = (float)(pic.right - pic.left), ph = (float)(pic.bottom - pic.top);
    if (pw <= 0 || ph <= 0) return;
    if (!g_sub_ov) g_sub_ov = new SubOverlay;
    SubOverlay &ov = *g_sub_ov;
    const float u = ph / 1080.0f;
    // SKIP sits inside the centred 4:3 HUD even on widescreen. Leave room
    // for the wide keyboard keycap as well as the controller button.
    float max_w = pw * 0.90f;
    if (sf.english && sm2ui::native::current().skip()) max_w = std::min(max_w, 700.0f * u);
    IDirect3DDevice9 *d = host3d::dev();
    const auto cue_mode=sm2prompt::display_mode();
    const auto cue_bindings=binding_revision();
    const bool changed = !ov.tex || ov.dev != d || ov.lines != sf.lines || ov.bg != g_cfg.sub_bg ||
                         ov.tutorial_voice!=sf.tutorial_voice || (sf.tutorial_voice && (ov.cue_mode!=cue_mode || ov.cue_bindings!=cue_bindings)) ||
                         ov.caption_width != max_w || ov.size != g_cfg.sub_size || std::fabs(ov.u - u) > 0.002f;
    if (changed) {
        HostFpu fpu;
        fpu.enter();
        static const bool com = (CoInitializeEx(nullptr, COINIT_MULTITHREADED), true);
        (void)com;
        if (!ov.canvas.init(std::max(64, (int)std::ceil(pw)), std::max(64, (int)std::ceil(160 * u)))) return;
        ov.canvas.set_unit(u);
        SubtitleState st;
        st.lines = sf.lines;
        if (sf.tutorial_voice && cue_mode!=sm2prompt::Mode::Original) {
            auto label = [&](int action,const char *tag) -> std::wstring {
                if (tag) {
                    char glyph=0;
                    if (!sm2control::resolve_tag(tag,std::strlen(tag),glyph)) return {};
                    action=sm2control::glyph_action(glyph,cue_mode!=sm2prompt::Mode::Original);
                }
                return action_label(action,cue_mode);
            };
            if (sf.english) st.lines.front() = sm2control::spoken_english(sf.lines.front(), label);
            else st.lines = sm2control::spoken_lines(sf.lines, label);
        }
        st.bg = g_cfg.sub_bg;
        st.size = g_cfg.sub_size;
        st.pos = g_cfg.sub_pos;
        st.full_frame = false;
        if (sf.english) wrap_english_caption(ov.canvas, st, max_w);
        int cw = 0, ch = 0;
        measure_subtitles(ov.canvas, st, max_w, cw, ch);
        if (cw <= 0 || ch <= 0 || !ov.canvas.init(cw, ch)) return;
        ov.canvas.set_unit(u);
        draw_subtitles(ov.canvas, st);
        if (ov.tex && (ov.tex_w != cw || ov.tex_h != ch || ov.dev != d)) {
            ov.tex->Release();
            ov.tex = nullptr;
        }
        if (!ov.tex) ov.tex = make_texture(cw, ch);
        if (!ov.tex || !upload(ov.canvas, ov.tex)) {
            if (ov.tex) ov.tex->Release();
            ov.tex = nullptr;
            ov.active = false;
            return;
        }
        ov.dev = d;
        ov.tex_w = cw;
        ov.tex_h = ch;
        ov.lines = sf.lines;
        ov.tutorial_voice=sf.tutorial_voice; ov.cue_mode=cue_mode; ov.cue_bindings=cue_bindings;
        ov.bg = g_cfg.sub_bg;
        ov.caption_width = max_w;
        ov.size = g_cfg.sub_size;
        ov.u = u;
        if (g_cfg.background && sf.english)
            logf("[subs-en] draw frame=%u lines=%zu box=%dx%d picture=%dx%d tutorial=%d",
                 g_frame_count.load(), st.lines.size(), cw, ch, int(pw), int(ph), int(sf.tutorial_voice));
    }
    float bottom_y = (float)pic.bottom - subtitle_bottom_u(g_cfg.sub_pos) * u;
    if (extra_lift_px > 0.0f) bottom_y = std::min(bottom_y, (float)pic.bottom - extra_lift_px - 16.0f * u);
    else if (!tut_handled && sf.native_tut_top > 0.0f) {
        const float tut_top_px = (float)pic.top + (sf.native_tut_top / 480.0f) * ph;
        bottom_y = std::min(bottom_y, tut_top_px - 14.0f * u);
    }
    ov.dx = std::round(pic.left + (pw - ov.tex_w) * 0.5f);
    ov.dy = std::round(std::max((float)pic.top + 8.0f * u, bottom_y - ov.tex_h));
    ov.dw = (float)ov.tex_w;
    ov.dh = (float)ov.tex_h;
    ov.active = true;
    sub_overlay_draw();
}

void on_swap()
{
    sm2subs::english::tick();
    if (sm2pages::playing_film()) {
        sub_overlay_frame(0, true);
        return;
    }
    if (!g_first_swap) g_first_swap = GetTickCount64();
    sm2progress::tick(); // a hand-over to the game's save page under way
    if (g_cfg.port_menu && !exit_requested()) front_cover_frame();
    if (g_cfg.port_menu && (g_cfg.title_menu || g_cfg.pages_menu) && !exit_requested())
        title_frame(); // the title or one of the game's pages: reads its own script steps while it is up
    if (g_title_on) {
        loading_overlay_clear();
        if (g_tut_ov) g_tut_ov->active = false;
        if (g_sub_ov) g_sub_ov->active = false;
        return;
    }
    for (const Step &st : script_due()) {
        if (st.what == "open") g_open_request = true;
        else logf("[menu] script step \"%s\" at %.1f s: the menu is not open", st.what.c_str(), st.at);
    }
    if (g_open_request.exchange(false) && !exit_requested()) {
        loading_overlay_clear();
        if (g_tut_ov) g_tut_ov->active = false;
        if (g_sub_ov) g_sub_ov->active = false;
        run();
    }
    if (exit_requested()) return;
    const bool b3 = batch3_active();
    sm2batch3::TutorialState tut;
    sm2batch3::LoadingState load;
    if (b3) {
        HostFpu fpu;
        fpu.enter();
        sm2batch3::read_tutorial(tut);
        sm2batch3::read_loading(load);
        if (g_cfg.background) sm2batch3::trace(tut, load);
    }
    if (b3 && load.active) {
        if (g_tut_ov) g_tut_ov->active = false;
        if (g_sub_ov) g_sub_ov->active = false;
        loading_overlay_frame(load);
    } else {
        loading_overlay_clear();
        const float tut_lift = tut_overlay_frame(tut);
        sub_overlay_frame(tut_lift, b3);
    }
}

void draw_between()
{
    if (sm2pages::playing_film()) {
        sub_overlay_draw();
        return;
    }
    if (g_title_on && g_title && g_title->on) {
        HostFpu fpu;
        fpu.enter();
        title_quad(*g_title, g_title->last_a);
        return;
    }
    if (g_load_ov && g_load_ov->active) {
        loading_overlay_draw();
        return;
    }
    tut_overlay_draw();
    sub_overlay_draw();
}

bool draw_map_bars(int category, bool expanded)
{
    if (category<0 || category>=sm2map::cells || !g_cfg.port_menu || sm2prompt::display_mode()==sm2prompt::Mode::Original) return false;
    RECT rect{}, pic{}; host3d::frame_layout(&rect,&pic);
    const int w=pic.right-pic.left, h=pic.bottom-pic.top;
    if (w<=0 || h<=0) return false;
    const float k=h/480.f;
    const float kx=float(w)/(g_cfg.widescreen ? 640.f*4/3 : 640.f);
    const float bottom_top=expanded ? sm2map::detail : sm2map::foot;
    static IDirect3DTexture9 *readout_tex;
    static IDirect3DDevice9 *readout_device;
    static int readout_w,readout_h,old_altitude=-1,old_minute=-1;
    struct Strip { IDirect3DTexture9 *tex=nullptr; int h=0; };
    static Strip strips[2];
    static Canvas &c=*new Canvas;
    static IDirect3DDevice9 *device;
    static int width, height, selection=-1;
    static bool open, en, wide;
    static uint32_t revision;
    static sm2prompt::Mode old_mode;
    const auto mode=sm2prompt::display_mode();
    auto *dev=host3d::dev();
    const sm2map::Readout info=sm2map::readout();
    const int rw=int(std::ceil(101*k)), rh=int(std::ceil(23*k));
    if (readout_tex && (rw!=readout_w || rh!=readout_h || readout_device!=dev)) {
        readout_tex->Release(); readout_tex=nullptr;
    }
    if (!readout_tex || old_altitude!=info.altitude || old_minute!=info.minute) {
        HostFpu fpu; fpu.enter();
        if (!c.init(rw,rh)) return false;
        c.begin(); c.clear(rgb(0x101B2B));
        c.fill_rect(0,0,2*k,float(rh),rgb(0xFFD62A));
        c.fill_rect(53*k,6*k,1*k,11*k,rgb(0x455771));
        wchar_t altitude[24],clock[16];
        swprintf_s(altitude,L"%d m",info.altitude);
        swprintf_s(clock,L"%02d:%02d",info.minute/60,info.minute%60);
        c.text_mid(altitude,27*k,rh*.5f,10*k,700,rgb(0xFFDA45),Center);
        c.text_mid(clock,77*k,rh*.5f,10*k,600,rgb(0xECF1FC),Center);
        c.end();
        if (!readout_tex) readout_tex=make_texture(rw,rh);
        if (!readout_tex || !upload(c,readout_tex)) {
            if (readout_tex) { readout_tex->Release(); readout_tex=nullptr; }
            return false;
        }
        old_altitude=info.altitude; old_minute=info.minute;
        readout_w=rw; readout_h=rh; readout_device=dev;
    }
    if (width!=w || height!=h || device!=dev || selection!=category || open!=expanded || en!=english() ||
        revision!=binding_revision() || wide!=g_cfg.widescreen || old_mode!=mode || !strips[0].tex || !strips[1].tex) {
        HostFpu fpu; fpu.enter();
        const bool kb=mode==sm2prompt::Mode::Keyboard;
        for (int band=0;band<2;++band) {
            Strip &bar=strips[band];
            const float y0=band ? bottom_top : sm2map::top, y1=band ? sm2map::foot_end : sm2map::top_end;
            const int bh=int(std::ceil((y1-y0)*k));
            if (bar.tex && (width!=w || device!=dev || bar.h!=bh)) { bar.tex->Release(); bar.tex=nullptr; }
            if (!c.init(w,bh)) return false;
            c.begin(); c.clear(rgb(0x101B2B));
            for (int i=0;i<sm2map::cells;++i) {
                const auto hit=sm2map::cell(!band,i);
                float x=w*.5f+(hit.l-320)*kx, cw=(hit.r-hit.l)*kx, y=(hit.t-y0)*k, ch=(hit.b-hit.t)*k;
                const bool on=!band && i==category;
                if (on) { c.fill_rect(x,y,cw,ch,rgb(0x20334B)); c.fill_rect(x,y+ch-2*k,cw,2*k,rgb(0xFFD62A)); }
                std::wstring label;
                if (!band) label=sm2text::text(sm2map::category_text[i]);
                else if (i==0) label=(kb ? L"F1" : action_label(sm2pad::Attack,mode))+L"  "+(expanded ? T(L"收起  ▾",L"Hide  ▾") : T(L"操作  ▴",L"Controls  ▴"));
                else if (i==1) label=(kb ? T(L"滚轮↑",L"Wheel ↑") : action_label(sm2pad::Jump,mode)) + T(L"  放大",L"  Zoom in");
                else if (i==2) label=(kb ? T(L"滚轮↓",L"Wheel ↓") : action_label(sm2pad::Web,mode)) + T(L"  缩小",L"  Zoom out");
                else label=(kb ? T(L"右键",L"RMB") : action_label(sm2pad::Counter,mode)) + T(L"  返回",L"  Resume");
                const float px=(band?10.2f:12.f)*k;
                const float ink=std::min(px,px*(cw-10*k)/std::max(1.f,c.text_width(label,px,on?700:600)));
                c.text_mid(label,x+cw*.5f,y+ch*.5f,ink,on?700:600,rgb(on?0xFFDA45:0xECF1FC),Center);
            }
            if (band && expanded) {
                const auto help=kb ? T(L"按住左键拖动地图    点击上方分类切换地标",L"Drag to pan     Click a category to filter landmarks")
                    : L"LS  "+T(L"移动",L"Pan")+L"      "+action_label(sm2pad::Modifier,mode)+L" / "+action_label(sm2pad::Swing,mode)+T(L"  切换分类",L"  Change category");
                c.text_mid(help,w*.5f,13*k,10.4f*k,500,rgb(0xCDDCF4),Center);
            }
            c.end();
            if (!bar.tex) bar.tex=make_texture(w,bh);
            if (!bar.tex || !upload(c,bar.tex)) { if (bar.tex) {bar.tex->Release(); bar.tex=nullptr;} return false; }
            bar.h=bh;
        }
        width=w; height=h; selection=category; open=expanded; device=dev; en=english();
        revision=binding_revision(); old_mode=mode; wide=g_cfg.widescreen;
    }
    quad(strips[0].tex,float(pic.left),pic.top+sm2map::top*k,float(w),float(strips[0].h),1,true);
    quad(strips[1].tex,float(pic.left),pic.top+bottom_top*k,float(w),float(strips[1].h),1,true);
    quad(readout_tex,pic.left+62*k,pic.top+(bottom_top-40.5f)*k,float(rw),float(rh),1,true);
    return true;
}

void draw_pointer(float x, float y, int ov_h, float alpha)
{
    static Canvas &canvas = *new Canvas; // never destroyed (no COM release at unload)
    static IDirect3DTexture9 *tex;
    static IDirect3DDevice9 *tex_dev;
    static int tex_px;
    if (ov_h <= 0 || alpha <= 0) return;
    float u = ov_h / 1080.0f;
    int cp = (int)std::ceil(40 * u);
    IDirect3DDevice9 *d = host3d::dev();
    if (tex && (cp != tex_px || d != tex_dev)) {
        tex->Release();
        tex = nullptr;
    }
    if (!tex) {
        HostFpu fpu; // Direct2D draws it: the C runtime's rounding, the game's back on return
        fpu.enter();
        if (!canvas.init(cp, cp)) return;
        canvas.set_unit(u);
        canvas.begin();
        canvas.clear(rgb(0, 0));
        draw_cursor(canvas, 2 * u, 2 * u, u);
        canvas.end();
        tex = make_texture(cp, cp);
        if (tex && !upload(canvas, tex)) {
            tex->Release();
            tex = nullptr;
        }
        if (!tex) return;
        tex_px = cp;
        tex_dev = d;
    }
    quad(tex, x - 2 * u, y - 2 * u, (float)cp, (float)cp, std::min(alpha, 1.0f), true);
}

namespace {
bool same(const NameState &a, const NameState &b)
{
    return a.text == b.text && a.selected == b.selected && a.pad == b.pad && a.ps == b.ps &&
           a.grid_selection == b.grid_selection && a.grid_mask == b.grid_mask && a.pad_keys == b.pad_keys &&
           a.back == b.back && a.length == b.length && a.limit == b.limit && a.notice == b.notice &&
           a.hover == b.hover && a.english == b.english;
}

// a whole-frame canvas like the port's other pages (at most 1440 lines; the texture is stretched beyond that)
void frame_canvas_size(int ow, int oh, int &w, int &h)
{
    const float k = oh > 1440 ? 1440.0f / oh : 1.0f;
    w = std::max(320, (int)std::lround(ow * k));
    h = std::max(240, (int)std::lround(oh * k));
}
} // namespace

void draw_name_box(const NameState &state, NameHit &hit, bool caret_on, int ow, int oh)
{
    static Canvas &canvas = *new Canvas; // never destroyed (no COM release at unload)
    static IDirect3DTexture9 *tex, *caret;
    static IDirect3DDevice9 *tex_dev;
    static int tex_w, tex_h;
    static NameState drawn;
    static NameHit drawn_hit;
    if (ow <= 0 || oh <= 0) return;
    int w = 0, h = 0;
    frame_canvas_size(ow, oh, w, h);
    NameState s = state;
    s.english = english();
    IDirect3DDevice9 *d = host3d::dev();
    if (tex && (w != tex_w || h != tex_h || d != tex_dev)) {
        tex->Release();
        tex = nullptr;
        if (caret) caret->Release();
        caret = nullptr;
    }
    if (!tex || !same(s, drawn)) {
        HostFpu fpu; // Direct2D draws it: the C runtime's rounding, the game's back on return
        fpu.enter();
        if (!canvas.init(w, h)) return;
        canvas.set_unit(h / 1080.0f); // the same canvas draws the caret's 4 x 4 swatch
        drawn_hit = NameHit();
        draw_name(canvas, s, drawn_hit);
        if (!tex) tex = make_texture(w, h);
        if (tex && !upload(canvas, tex)) {
            tex->Release();
            tex = nullptr;
        }
        if (!tex) return;
        for (Box &b : drawn_hit.cells) b = Box{b.x / w, b.y / h, b.w / w, b.h / h};
        if (!caret && canvas.init(4, 4)) {
            canvas.begin();
            canvas.clear(rgb(0xFFD62A));
            canvas.end();
            caret = make_texture(4, 4);
            if (caret && !upload(canvas, caret)) {
                caret->Release();
                caret = nullptr;
            }
        }
        tex_w = w;
        tex_h = h;
        tex_dev = d;
        drawn = s;
    }
    quad(tex, 0, 0, (float)ow, (float)oh, 1.0f, true);
    if (caret && caret_on && drawn_hit.caret) {
        const float sx = (float)ow / tex_w, sy = (float)oh / tex_h;
        quad(caret, std::round(drawn_hit.caret_x * sx), std::round(drawn_hit.caret_y * sy),
             std::max(2.0f, std::round(drawn_hit.caret_w * sx)), std::round(drawn_hit.caret_h * sy), 1.0f, true);
    }
    hit = drawn_hit;
}

void draw_front_backdrop(int ow, int oh)
{
    static Canvas &canvas = *new Canvas; // never destroyed (no COM release at unload)
    static IDirect3DTexture9 *tex;
    static IDirect3DDevice9 *tex_dev;
    static int tex_w, tex_h;
    if (ow <= 0 || oh <= 0) return;
    int w = 0, h = 0;
    frame_canvas_size(ow, oh, w, h);
    IDirect3DDevice9 *d = host3d::dev();
    if (tex && (w != tex_w || h != tex_h || d != tex_dev)) {
        tex->Release();
        tex = nullptr;
    }
    if (!tex) {
        HostFpu fpu;
        fpu.enter();
        if (!canvas.init(w, h)) return;
        draw_page_backdrop(canvas);
        tex = make_texture(w, h);
        if (tex && !upload(canvas, tex)) {
            tex->Release();
            tex = nullptr;
        }
        if (!tex) return;
        tex_w = w;
        tex_h = h;
        tex_dev = d;
    }
    quad(tex, 0, 0, (float)ow, (float)oh, 1.0f, true);
}

bool modal() { return g_open; }

bool blocking()
{
    if (sm2pages::playing_film()) {
        if (g_wait_film_release && menu_keys_down()) return true;
        g_wait_film_release = false;
        return false;
    }
    if (g_open || g_title_on) return true;
    if (g_release_wait) {
        if (GetTickCount64() < g_release_deadline && menu_keys_down()) return true;
        g_release_wait = false;
    }
    return false;
}

bool map_press()
{
    if (!g_map_press) return false;
    ULONGLONG now = GetTickCount64();
    if (!g_map_until) g_map_until = now + 250; // a press the game's input polling cannot miss, at 30 or 60 fps
    if (now < g_map_until) return true;
    g_map_press = false;
    return false;
}

bool parse_script(const std::wstring &spec)
{
    std::string s = narrow(spec);
    std::vector<Step> out;
    size_t pos = 0;
    while (pos < s.size()) {
        size_t comma = s.find(',', pos);
        std::string item = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        pos = comma == std::string::npos ? s.size() : comma + 1;
        size_t c1 = item.find(':');
        if (c1 == std::string::npos) return false;
        Step st;
        st.at = atof(item.c_str());
        std::string rest = item.substr(c1 + 1);
        size_t c2 = rest.find(':');
        st.what = rest.substr(0, c2);
        if (st.what == "key" || st.what == "button") {
            if (c2 == std::string::npos || c2 + 1 == rest.size()) return false;
            st.argument = rest.substr(c2 + 1);
        } else if (c2 != std::string::npos) {
            size_t c3 = rest.find(':', c2 + 1);
            if (c3 == std::string::npos) return false;
            st.x = (float)atof(rest.c_str() + c2 + 1);
            st.y = (float)atof(rest.c_str() + c3 + 1);
        }
        out.push_back(st);
    }
    std::stable_sort(out.begin(), out.end(), [](const Step &a, const Step &b) { return a.at < b.at; });
    std::lock_guard<std::mutex> lk(g_script_lock);
    g_script = out;
    g_script_next = 0;
    return true;
}


// ---------------------------------------------------------------- the corner display
// fps_overlay: frames shown per second and the mean frame time over the last half second; notice(): a line for
// 2.5 s (the screenshot's name). One small canvas, redrawn only when its text changes.
namespace {
struct Osd {
    Canvas canvas;
    IDirect3DTexture9 *tex = nullptr;
    IDirect3DDevice9 *dev = nullptr;
    int w = 0, h = 0;
    std::wstring shown;
    float u = 0;
};
Osd *g_osd;
std::mutex g_notice_mx;
std::wstring g_notice_zh, g_notice_en; // guarded by g_notice_mx
ULONGLONG g_notice_until = 0;
LARGE_INTEGER g_fps_t0;
int g_fps_frames = 0;
std::wstring g_fps_text;
} // namespace

void notice(const std::wstring &zh, const std::wstring &en)
{
    std::lock_guard<std::mutex> l(g_notice_mx);
    g_notice_zh = zh;
    g_notice_en = en;
    g_notice_until = GetTickCount64() + 2500;
}

void osd_frame()
{
    HostFpu fpu; // the game's rounding mode turns 29.97 into "29"
    fpu.enter();
    if (g_cfg.fps_overlay) {
        LARGE_INTEGER now, f;
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&f);
        if (!g_fps_t0.QuadPart) g_fps_t0 = now;
        g_fps_frames++;
        double s = (double)(now.QuadPart - g_fps_t0.QuadPart) / f.QuadPart;
        if (s >= 0.5) {
            wchar_t b[48];
            swprintf(b, 48, L"%.0f FPS  %.1f ms", g_fps_frames / s, s * 1000.0 / g_fps_frames);
            g_fps_text = b;
            g_fps_t0 = now;
            g_fps_frames = 0;
        }
    }
    std::wstring note;
    {
        std::lock_guard<std::mutex> l(g_notice_mx);
        if (GetTickCount64() < g_notice_until) note = english() ? g_notice_en : g_notice_zh;
    }
    std::wstring fps = g_cfg.fps_overlay ? g_fps_text : L"";
    if (fps.empty() && note.empty()) return;
    RECT frame{}, pic{};
    host3d::frame_layout(&frame, &pic);
    const float ph = (float)(pic.bottom - pic.top);
    if (ph <= 0) return;
    if (!g_osd) g_osd = new Osd;
    Osd &o = *g_osd;
    const float u = ph / 1080.0f;
    IDirect3DDevice9 *d = host3d::dev();
    const std::wstring key = fps + L"\n" + note;
    if (!o.tex || o.dev != d || o.shown != key || std::fabs(o.u - u) > 0.002f) {
        static const bool com = (CoInitializeEx(nullptr, COINIT_MULTITHREADED), true);
        (void)com;
        if (!o.canvas.init(64, 64)) return;
        o.canvas.set_unit(u);
        const float px = 22 * u, pad = 10 * u, gap = 4 * u;
        const float lh = o.canvas.line_height(px, 600, Digits), lhn = o.canvas.line_height(px, 500, Sans);
        float tw = std::max(fps.empty() ? 0.0f : o.canvas.text_width(fps, px, 600, Digits),
                            note.empty() ? 0.0f : o.canvas.text_width(note, px, 500, Sans));
        int cw = (int)std::ceil(tw + 2 * pad), ch = (int)std::ceil(2 * pad + (fps.empty() ? 0 : lh) +
                                                                    (note.empty() ? 0 : lhn) + (fps.empty() || note.empty() ? 0 : gap));
        if (!o.canvas.init(cw, ch)) return;
        o.canvas.set_unit(u);
        o.canvas.begin();
        o.canvas.clear(rgb(0, 0.0f));
        o.canvas.round_rect(0, 0, (float)cw, (float)ch, 8 * u, rgb(0x000000, 0.55f), rgb(0xFFFFFF, 0.12f), 1);
        float y = pad;
        if (!fps.empty()) { o.canvas.text(fps, pad, y, px, 600, rgb(0xFFFFFF), Left, Digits); y += lh + gap; }
        if (!note.empty()) o.canvas.text(note, pad, y, px, 500, rgb(0xFFFFFF, 0.92f), Left, Sans);
        o.canvas.end();
        if (o.tex && (o.w != cw || o.h != ch || o.dev != d)) {
            o.tex->Release();
            o.tex = nullptr;
        }
        if (!o.tex) o.tex = make_texture(cw, ch);
        if (!o.tex || !upload(o.canvas, o.tex)) {
            if (o.tex) o.tex->Release();
            o.tex = nullptr;
            return;
        }
        o.dev = d;
        o.w = cw;
        o.h = ch;
        o.shown = key;
        o.u = u;
    }
    const float x = std::round(pic.left + 16 * u), y = std::round(pic.top + 16 * u);
    fpu.restore(); // the game's modes again for the drawing it shares the device with
    int ow = 0, oh = 0;
    if (!xd3d::ov::begin(&ow, &oh)) return;
    quad(o.tex, x, y, (float)o.w, (float)o.h, 1.0f, true);
    xd3d::ov::end();
}

} // namespace sm2menu
