// SM2Launcher.exe: the launcher of the Spider-Man 2 PC port.
//
// Edits sm2.ini (the file the loader's settings.cpp reads; shared keys in sm2_ini.h) and starts sm2.exe.
// Look: one warm-gray (light) or obsidian (dark) canvas, black and white components, one accent (#D4201A).
// Motion: every animated value is a damped spring (no bouncy easing, at most a tiny overshoot). Tabs, segmented
// choices and toggle knobs ride two springs, one per edge, so the leading edge stretches ahead of the trailing one.
// Sliders are direct manipulation: while held the value is the pointer; past either end the track stretches and on
// release everything springs back. The status pill at the top is one shape that becomes a toast or a command palette;
// the start button is one shape that becomes a loader and a check. Drawn with Direct2D / DirectWrite; mouse,
// keyboard and XInput controllers all work. Nothing from the game is embedded: the cover column is drawn in code
// (cover_spider.inc: a spider lowering itself on a thread, which can be hovered, clicked and dragged, over the title).
//
// Settings whose game side is not written yet are shown but disabled ("开发中"); flip the kReady* flags below when the
// loader supports them.
#include "../src/input/gamepads.h"
#include "../src/sm2_keys.h"
#include "../src/sm2_padmap.h"
#include "../src/sm2_ini.h"

#include <windows.h>
#include <windowsx.h>
#include <bcrypt.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <winhttp.h>

#include "gamesetup.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifndef SM2_VERSION_W
#define SM2_VERSION_W L"0.4.4"
#endif

namespace {

// features whose game side is not done yet: shown, disabled
constexpr bool kReadyFps60 = true, kReadyWidescreen = true, kReadyMouse = true, kReadyKeys = true,
               kReadyLanguage = true;

// ================================================================ paths, files, settings
std::wstring g_dir; // the launcher's folder = the port folder (sm2.exe, sm2rt.dll, sm2.ini)
bool g_dry = false; // --shot / --film: never write sm2.ini, never start the game

bool exists(const std::wstring &p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

struct Settings {
    // the shared keys (sm2_ini.h): the same member names as the loader's Config
    std::string game_language = "en";
    std::string game_path;     // UTF-8; empty = game\ beside the program or above it
    bool render_native = false;
    int render_h = 0, render_w = 0;
    float render_factor = 1.0f, scale = 3.0f;
    int window_w = 0, window_h = 0;
    bool widescreen = false;
    bool fullscreen = false, aa = true, seam_fill = true, effects_native = false;
    int aa_method = 2;         // 1 FXAA, 2 SMAA
    bool motion_blur = true;
    int anisotropy = 8;
    bool fps60 = false;        // the game's own 60 fps mode
    bool fast_loading = true;  // the stream thread wakes on read completion
    int cpu_priority = 1;      // 0 normal, 1 above normal, 2 high
    float gamma = 1.0f, gain = 1.0f, volume = 1.0f, reverb_gain = 1.0f;
    bool reverb = true;
    int speakers = 2;
    bool startup_menu = true;
    bool mouse_look = false;
    bool ui_mouse = true;
    sm2prompt::Mode prompt_icons = sm2prompt::Mode::Auto;
    float hud_edge = 1.0f, hud_scale = 1.0f; // 16:9 HUD layout (common.h)
    bool hud_show = true;
    int sub_bg = 1, sub_size = 1, sub_pos = 1; // subtitle style (common.h)
    sm2mouse::Tuning mouse_camera;
    bool crosshair = true, web_aim_crosshair = true;
    int cam_framing = 1; float cam_distance = 1.0f; // camera framing (common.h)
    sm2camera::Options camera_options;
    bool mouse_invert = false;
    float pad_deadzone = 0.0f, pad_rs_sens = 1.0f; // controllers (common.h)
    bool toggle_sprint = false, toggle_swing = false;
    bool mute_unfocused = false, fps_overlay = false;
    sm2keys::Bindings keys;    // bind_ lines (the loader reads them; sm2_keys.h)
    sm2pad::Map pad;           // padmap_ lines (controller buttons; sm2_padmap.h)
    // the launcher's own (kept by the loader as unknown lines)
    bool close_after = true;
    bool light = false;   // launcher_theme
    std::string ui_language = "auto"; // launcher_language: auto (the Windows display language), zh-Hans, en
    int fs_height = 0;    // fullscreen output: 0 = the desktop's mode, else a display mode of this height
    int internal = 5;     // index into kScales (0 = follow the output)
    bool update_check = true;    // 自动检查更新 (files_tools.inc): at most once a day
    long long update_last = 0;   // unix time of the last answer from GitHub
    std::string update_latest;   // the newest release tag it reported
    std::vector<std::string> other;
};
Settings g_set;

const float kScales[] = {0, 1.0f, 1.5f, 2.0f, 2.25f, 3.0f, 4.0f};
constexpr int kScaleCount = 7;

std::wstring ini_path() { return g_dir + L"\\sm2.ini"; }

int nearest_scale(float s)
{
    int best = 1;
    for (int i = 1; i < kScaleCount; i++)
        if (std::fabs(kScales[i] - s) < std::fabs(kScales[best] - s)) best = i;
    return best;
}

void load_settings()
{
    g_set = Settings();
    FILE *f = nullptr;
    if (!_wfopen_s(&f, ini_path().c_str(), L"r") && f) {
        char line[2048];
        while (fgets(line, sizeof line, f)) {
            char key[64] = "", val[256] = "";
            if (sm2ini::game_path_line(line, g_set.game_path)) continue;
            if (line[0] == '#' || sscanf_s(line, " %63[^= ] = %255s", key, (unsigned)sizeof key, val, (unsigned)sizeof val) != 2) continue;
            std::string k = key;
            Settings &s = g_set;
            if (sm2ini::parse(s, k, val)) {}
            else if (s.keys.parse(k, val)) {}
            else if (s.pad.parse(k, val)) {}
            else if (k == "launcher_close") s.close_after = atof(val) != 0;
            else if (k == "launcher_theme") s.light = !strcmp(val, "light");
            else if (k == "launcher_language") { if (!strcmp(val, "zh-Hans") || !strcmp(val, "en") || !strcmp(val, "auto")) s.ui_language = val; }
            else if (k == "launcher_fs_height") s.fs_height = std::clamp(atoi(val), 0, 8192);
            else if (k == "launcher_update_check") s.update_check = atoi(val) != 0;
            else if (k == "launcher_update_last") s.update_last = _atoi64(val);
            else if (k == "launcher_update_latest") s.update_latest = val;
            else if (!sm2ini::obsolete(k)) s.other.push_back(k + " = " + val);
        }
        fclose(f);
    }
    Settings &s = g_set;
    if (s.render_native) s.internal = 0;
    else if (s.render_h > 0) {
        if (s.fullscreen) { s.fs_height = s.render_h; s.internal = nearest_scale(s.scale); }
        else s.internal = nearest_scale(s.render_h / 480.0f);
    } else s.internal = nearest_scale(s.scale);
}

bool save_settings()
{
    if (g_dry) return true;
    Settings s = g_set;
    // the render line: a fullscreen display mode renders at its height; else native or a scale
    s.render_w = 0;
    if (s.fullscreen && s.fs_height > 0) { s.render_native = false; s.render_h = s.fs_height; }
    else if (s.internal == 0) { s.render_native = true; s.render_h = 0; s.render_factor = 1.0f; }
    else { s.render_native = false; s.render_h = 0; s.scale = kScales[s.internal]; }
    FILE *f = nullptr;
    if (_wfopen_s(&f, ini_path().c_str(), L"w") || !f) return false;
    sm2ini::write(f, s, s.window_w, s.window_h, s.widescreen);
    s.keys.write(f);
    s.pad.write(f);
    fprintf(f, "# SM2Launcher.exe\n");
    fprintf(f, "launcher_close = %d\nlauncher_theme = %s\nlauncher_fs_height = %d\n", s.close_after ? 1 : 0,
            s.light ? "light" : "dark", s.fs_height);
    fprintf(f, "# the launcher's language: auto (as Windows), zh-Hans or en\nlauncher_language = %s\n", s.ui_language.c_str());
    fprintf(f, "# update check (GitHub releases): 1 = by itself at most once a day; the last answer\n");
    fprintf(f, "launcher_update_check = %d\nlauncher_update_last = %lld\n", s.update_check ? 1 : 0, s.update_last);
    if (!s.update_latest.empty()) fprintf(f, "launcher_update_latest = %s\n", s.update_latest.c_str());
    if (!s.other.empty()) {
        fprintf(f, "# other settings (kept as they are)\n");
        for (const std::string &l : s.other) fprintf(f, "%s\n", l.c_str());
    }
    fclose(f);
    return true;
}

// ---------------------------------------------------------------- the display
struct Mon {
    int desk_w = 1920, desk_h = 1080;   // the monitor's desktop mode
    int work_w = 1920, work_h = 1040;   // its work area
    std::vector<int> heights;           // display modes in the desktop's shape (ascending, below the desktop's)
} g_mon;

void read_monitor(HMONITOR m)
{
    MONITORINFOEXW mi;
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(m, &mi)) return;
    g_mon.work_w = mi.rcWork.right - mi.rcWork.left;
    g_mon.work_h = mi.rcWork.bottom - mi.rcWork.top;
    DEVMODEW dm = {};
    dm.dmSize = sizeof dm;
    if (EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &dm) && dm.dmPelsWidth) {
        g_mon.desk_w = (int)dm.dmPelsWidth;
        g_mon.desk_h = (int)dm.dmPelsHeight;
    } else {
        g_mon.desk_w = mi.rcMonitor.right - mi.rcMonitor.left;
        g_mon.desk_h = mi.rcMonitor.bottom - mi.rcMonitor.top;
    }
    float aspect = (float)g_mon.desk_w / g_mon.desk_h;
    std::vector<int> hs;
    for (DWORD i = 0;; i++) {
        DEVMODEW d = {};
        d.dmSize = sizeof d;
        if (!EnumDisplaySettingsW(mi.szDevice, i, &d)) break;
        if (d.dmBitsPerPel != 32 || d.dmPelsHeight < 480 || (int)d.dmPelsHeight >= g_mon.desk_h) continue;
        if (std::fabs((float)d.dmPelsWidth / d.dmPelsHeight - aspect) > 0.02f) continue;
        if (std::find(hs.begin(), hs.end(), (int)d.dmPelsHeight) == hs.end()) hs.push_back((int)d.dmPelsHeight);
    }
    std::sort(hs.begin(), hs.end());
    g_mon.heights = hs;
}

// the output resolution slider's stops: windowed = window sizes that fit (0 = auto), fullscreen = display modes
struct OutStop {
    int w, h;
    bool automatic;
};
std::vector<OutStop> out_stops()
{
    std::vector<OutStop> v;
    if (g_set.fullscreen) {
        float aspect = (float)g_mon.desk_w / g_mon.desk_h;
        for (int h : g_mon.heights) v.push_back({(int)std::lround(h * aspect), h, false});
        v.push_back({g_mon.desk_w, g_mon.desk_h, true});
    } else {
        for (int i = 1; i < sm2ini::kWindowCount; i++) {
            const int *wh = sm2ini::kWindows43[i];
            if (wh[0] <= g_mon.work_w && wh[1] + 40 <= g_mon.work_h) v.push_back({wh[0], wh[1], false});
        }
        int ah = g_mon.work_h - 40, aw = ah * 4 / 3; // auto: the largest 4:3 that fits
        if (aw > g_mon.work_w) { aw = g_mon.work_w; ah = aw * 3 / 4; }
        v.push_back({aw, ah, true});
    }
    return v;
}
int out_index(const std::vector<OutStop> &v)
{
    if (g_set.fullscreen) {
        for (int i = 0; i < (int)v.size(); i++)
            if (!v[i].automatic && v[i].h == g_set.fs_height) return i;
        return (int)v.size() - 1;
    }
    for (int i = 0; i < (int)v.size(); i++)
        if (!v[i].automatic && v[i].w == g_set.window_w && v[i].h == g_set.window_h) return i;
    return (int)v.size() - 1;
}
void set_out_index(const std::vector<OutStop> &v, int i)
{
    i = std::clamp(i, 0, (int)v.size() - 1);
    if (g_set.fullscreen) g_set.fs_height = v[i].automatic ? 0 : v[i].h;
    else if (v[i].automatic) g_set.window_w = g_set.window_h = 0;
    else { g_set.window_w = v[i].w; g_set.window_h = v[i].h; }
}
bool internal_locked() { return g_set.fullscreen && g_set.fs_height > 0; }

// ---------------------------------------------------------------- game files and the XBE check
enum XbeState { kXbeChecking, kXbeOk, kXbeUnknown, kXbeMissing };
std::atomic<int> g_xbe{kXbeChecking};
std::wstring g_xbe_path;
bool g_exe_ok;
bool g_english_subs_available;

std::wstring find_xbe()
{
    // as the loader: sm2.ini game_path (absolute or relative to this folder), else game\default.xbe beside sm2.exe
    // and up to 4 folders above it
    if (!g_set.game_path.empty()) {
        std::wstring gp = setup::from_utf8(g_set.game_path);
        bool absolute = gp.size() >= 2 && (gp[1] == L':' || (gp[0] == L'\\' && gp[1] == L'\\'));
        std::wstring p = (absolute ? gp : g_dir + L"\\" + gp) + L"\\default.xbe";
        if (exists(p)) return p;
    }
    std::wstring dir = g_dir;
    for (int up = 0; up <= 4; up++) {
        std::wstring p = dir + L"\\game\\default.xbe";
        if (exists(p)) return p;
        size_t cut = dir.find_last_of(L"\\/");
        if (cut == std::wstring::npos) break;
        dir.resize(cut);
    }
    return L"";
}

void check_files()
{
    g_exe_ok = exists(g_dir + L"\\sm2.exe") && exists(g_dir + L"\\sm2rt.dll");
    g_english_subs_available = exists(g_dir + L"\\lang\\en\\SUBS_EN.bin") || setup::english_needed(g_dir);
    g_xbe_path = find_xbe();
    if (g_xbe_path.empty()) { g_xbe = kXbeMissing; return; }
    std::wstring path = g_xbe_path;
    std::thread([path]() {
        static const char kWorld[] = "e8353bf6d975b281a77c5f41f49bb9a05e9e82db93bfa8ba73af0c424a4313af";
        HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (f == INVALID_HANDLE_VALUE) { g_xbe = kXbeMissing; return; }
        BCRYPT_ALG_HANDLE alg = nullptr;
        BCRYPT_HASH_HANDLE h = nullptr;
        unsigned char dig[32] = {};
        bool ok = BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0 &&
                  BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) >= 0;
        std::vector<unsigned char> buf(1 << 20);
        DWORD got = 0;
        while (ok && ReadFile(f, buf.data(), (DWORD)buf.size(), &got, nullptr) && got) ok = BCryptHashData(h, buf.data(), got, 0) >= 0;
        if (ok) ok = BCryptFinishHash(h, dig, 32, 0) >= 0;
        if (h) BCryptDestroyHash(h);
        if (alg) BCryptCloseAlgorithmProvider(alg, 0);
        CloseHandle(f);
        char hex[65];
        for (int i = 0; i < 32; i++) sprintf_s(hex + 2 * i, 3, "%02x", dig[i]);
        g_xbe = ok && !strcmp(hex, kWorld) ? kXbeOk : kXbeUnknown;
    }).detach();
}

// ================================================================ springs
// A damped spring toward a target, integrated in small steps (stable at any refresh rate). zeta < 1 gives at most a
// tiny overshoot; the defaults never bounce visibly.
struct Spring {
    float x = 0, v = 0, t = 0, w = 22, z = 0.9f;
    Spring(float val = 0, float omega = 22, float zeta = 0.9f) : x(val), t(val), w(omega), z(zeta) {}
    void snap(float val) { x = t = val; v = 0; }
    void to(float val) { t = val; }
    bool active() const { return std::fabs(x - t) > 1e-3f || std::fabs(v) > 1e-3f; }
    float step(float dt)
    {
        if (!active()) { x = t; v = 0; return x; }
        int n = std::max(1, (int)std::ceil(dt / 0.004f));
        float h = dt / n;
        for (int i = 0; i < n; i++) {
            float a = -w * w * (x - t) - 2 * z * w * v;
            v += a * h;
            x += v * h;
        }
        return x;
    }
};
std::vector<Spring *> g_springs; // every live spring, stepped once per frame
bool g_anim;                    // something moved this frame: draw another

Spring *spring(float val, float omega = 22, float zeta = 0.9f)
{
    Spring *s = new Spring(val, omega, zeta);
    g_springs.push_back(s);
    return s;
}

// Two edges, one spring each: the edge in the direction of travel is fast, the other slow, so the bar stretches.
struct Liquid {
    Spring *l, *r;
    bool init = false;
    Liquid() : l(spring(0)), r(spring(0)) {}
    void aim(float nl, float nr)
    {
        if (!init) { l->snap(nl); r->snap(nr); init = true; return; }
        if (std::fabs(nl - l->t) < 0.01f && std::fabs(nr - r->t) < 0.01f) return;
        bool right = nl > l->t;
        l->w = right ? 13.5f : 27.0f;
        r->w = right ? 27.0f : 13.5f;
        l->z = r->z = 0.9f;
        l->to(nl);
        r->to(nr);
    }
};

// closed-form step response of a critically damped spring: 0 -> 1 for t >= 0
float settle(float t, float omega = 16)
{
    if (t <= 0) return 0;
    return 1 - (1 + omega * t) * std::exp(-omega * t);
}

double g_time; // seconds since start (frame time)

// ================================================================ theme
struct Pal {
    D2D1_COLOR_F bg, surface, surface2, fg, muted, hair, hair_s, toggle_off, tab_ind, tab_text_on, knob, chip;
};
D2D1_COLOR_F rgba(int r, int g, int b, float a = 1.0f) { return D2D1::ColorF(r / 255.0f, g / 255.0f, b / 255.0f, a); }
D2D1_COLOR_F mix(D2D1_COLOR_F a, D2D1_COLOR_F b, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    return D2D1::ColorF(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}
D2D1_COLOR_F alpha(D2D1_COLOR_F c, float a) { return D2D1::ColorF(c.r, c.g, c.b, c.a * a); }

const Pal kDark = {rgba(15, 15, 17),        rgba(23, 23, 26),        rgba(31, 31, 36),  rgba(245, 245, 247),
                   rgba(138, 138, 147),     rgba(255, 255, 255, 0.08f), rgba(255, 255, 255, 0.15f), rgba(52, 52, 60),
                   rgba(44, 44, 50),        rgba(245, 245, 247),     rgba(255, 255, 255), rgba(255, 255, 255, 0.06f)};
const Pal kLight = {rgba(243, 242, 239),    rgba(255, 255, 255),     rgba(233, 231, 226), rgba(17, 17, 19),
                    rgba(108, 107, 102),    rgba(17, 17, 19, 0.09f), rgba(17, 17, 19, 0.16f), rgba(208, 205, 198),
                    rgba(17, 17, 19),       rgba(255, 255, 255),     rgba(255, 255, 255), rgba(17, 17, 19, 0.05f)};
const D2D1_COLOR_F kAccent = rgba(212, 32, 26), kGreen = rgba(22, 146, 78), kWhite = rgba(255, 255, 255);
Pal C;            // this frame's palette
Spring *g_theme;  // 0 dark .. 1 light (drives the circular reveal)
float g_tt = 0;   // the theme of the pass being drawn

void blend_palette()
{
    float t = g_theme->x;
    const D2D1_COLOR_F *a = &kDark.bg, *b = &kLight.bg;
    D2D1_COLOR_F *o = &C.bg;
    for (int i = 0; i < (int)(sizeof(Pal) / sizeof(D2D1_COLOR_F)); i++) o[i] = mix(a[i], b[i], t);
}

// ================================================================ Direct2D
ID2D1Factory *g_d2d;
IDWriteFactory *g_dw;
IWICImagingFactory *g_wic;
ID2D1RenderTarget *g_rt;          // the window's (HwndRenderTarget) or a WIC bitmap's (--shot / --film)
ID2D1HwndRenderTarget *g_hrt;
ID2D1DeviceContext *g_dc;         // the same target as a device context when available (cubic image scaling)
ID2D1SolidColorBrush *g_brush;
ID2D1StrokeStyle *g_round;
HWND g_hwnd;
float g_dpi = 96.0f;
float g_alpha = 1.0f; // multiplies every colour drawn (fades of whole groups)

template <class T> void release(T *&p)
{
    if (p) { p->Release(); p = nullptr; }
}

void brush(D2D1_COLOR_F c)
{
    c.a *= g_alpha;
    g_brush->SetColor(c);
}

void target_created()
{
    g_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    g_rt->CreateSolidColorBrush(rgba(255, 255, 255), &g_brush);
    g_rt->QueryInterface(__uuidof(ID2D1DeviceContext), (void **)&g_dc);
}

bool create_target()
{
    if (g_rt) return true;
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties();
    rp.dpiX = rp.dpiY = g_dpi;
    if (FAILED(g_d2d->CreateHwndRenderTarget(rp, D2D1::HwndRenderTargetProperties(g_hwnd, D2D1::SizeU(rc.right, rc.bottom)), &g_hrt)))
        return false;
    g_rt = g_hrt;
    g_rt->AddRef();
    target_created();
    return true;
}

ID2D1Layer *g_layer_fwd();
void cover_discard(); // cover_spider.inc: its brushes' stop collections
void discard_target()
{
    if (ID2D1Layer *l = g_layer_fwd()) l->Release();
    cover_discard();
    release(g_brush);
    release(g_dc);
    release(g_hrt);
    release(g_rt);
}

// ---------------------------------------------------------------- text
const wchar_t *kUi = L"Microsoft YaHei UI";
const wchar_t *kNum = L"Bahnschrift";
std::map<std::wstring, IDWriteTextFormat *> g_formats;

IDWriteTextFormat *fmt(float size, int weight = 400, const wchar_t *face = nullptr)
{
    if (!face) face = kUi;
    wchar_t key[160];
    swprintf(key, 160, L"%s|%.2f|%d", face, size, weight);
    auto it = g_formats.find(key);
    if (it != g_formats.end()) return it->second;
    IDWriteTextFormat *f = nullptr;
    g_dw->CreateTextFormat(face, nullptr, (DWRITE_FONT_WEIGHT)weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                           L"zh-cn", &f);
    if (f) f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    g_formats[key] = f;
    return f;
}

float text_w(const std::wstring &s, IDWriteTextFormat *f)
{
    if (s.empty() || !f) return 0;
    IDWriteTextLayout *l = nullptr;
    g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), f, 4000, 200, &l);
    if (!l) return 0;
    DWRITE_TEXT_METRICS m = {};
    l->GetMetrics(&m);
    l->Release();
    return m.widthIncludingTrailingWhitespace;
}

// the largest size from `size` down to `min_size` (0.5 steps) at which s, wrapped to width w, fits in height h
IDWriteTextFormat *fmt_fit(const std::wstring &s, float w, float h, float size, float min_size)
{
    static std::map<std::wstring, float> cache; // the footer hint asks every frame
    wchar_t key[48];
    swprintf(key, 48, L"|%.1f|%.1f|%.1f|%.1f", w, h, size, min_size);
    const std::wstring k = s + key;
    auto it = cache.find(k);
    if (it != cache.end()) return fmt(it->second);
    for (; size > min_size; size -= 0.5f) {
        IDWriteTextLayout *l = nullptr;
        g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), fmt(size), w, 4000, &l);
        if (!l) break;
        l->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        DWRITE_TEXT_METRICS m = {};
        l->GetMetrics(&m);
        l->Release();
        if (m.height <= h) break;
    }
    if (cache.size() > 64) cache.clear();
    cache[k] = size;
    return fmt(size);
}

std::set<std::wstring> *g_drawn; // --dump-text: every string drawn in an offline run

// align: 0 left, 1 centre, 2 right inside r; vertically centred in r
void text(const std::wstring &s, D2D1_RECT_F r, IDWriteTextFormat *f, D2D1_COLOR_F c, int align = 0, bool wrap = false)
{
    if (s.empty() || !f || c.a * g_alpha <= 0.003f) return;
    if (g_drawn) g_drawn->insert(s);
    f->SetTextAlignment(align == 1 ? DWRITE_TEXT_ALIGNMENT_CENTER : align == 2 ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    brush(c);
    g_rt->DrawText(s.c_str(), (UINT32)s.size(), f, r, g_brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

// Text entering or leaving: b (0..1) smears it a little (a cheap short blur) and dy moves it.
void text_fx(const std::wstring &s, D2D1_RECT_F r, IDWriteTextFormat *f, D2D1_COLOR_F c, int align, float a, float b, float dy = 0)
{
    if (a <= 0.003f) return;
    r.top += dy;
    r.bottom += dy;
    if (b > 0.02f) {
        const float o[4][2] = {{-1.6f, 0}, {1.6f, 0}, {0, -1.0f}, {0, 1.0f}};
        for (auto &k : o) {
            D2D1_RECT_F q = D2D1::RectF(r.left + k[0] * b, r.top + k[1] * b, r.right + k[0] * b, r.bottom + k[1] * b);
            text(s, q, f, alpha(c, a * b * 0.22f), align);
        }
    }
    text(s, r, f, alpha(c, a * (1 - 0.55f * b)), align);
}

// ---------------------------------------------------------------- shapes and icons
D2D1_RECT_F rect(float x, float y, float w, float h) { return D2D1::RectF(x, y, x + w, y + h); }
void fill_rr(D2D1_RECT_F r, float rad, D2D1_COLOR_F c)
{
    brush(c);
    g_rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g_brush);
}
void stroke_rr(D2D1_RECT_F r, float rad, D2D1_COLOR_F c, float wdt = 1.0f)
{
    brush(c);
    D2D1_RECT_F q = D2D1::RectF(r.left + wdt / 2, r.top + wdt / 2, r.right - wdt / 2, r.bottom - wdt / 2);
    g_rt->DrawRoundedRectangle(D2D1::RoundedRect(q, std::max(0.0f, rad - wdt / 2), std::max(0.0f, rad - wdt / 2)), g_brush, wdt);
}
void line(float x0, float y0, float x1, float y1, D2D1_COLOR_F c, float wdt = 1.6f)
{
    brush(c);
    g_rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), g_brush, wdt, g_round);
}
void circle(float x, float y, float r, D2D1_COLOR_F c)
{
    brush(c);
    g_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), g_brush);
}
void ring(float x, float y, float r, D2D1_COLOR_F c, float wdt = 1.6f)
{
    brush(c);
    g_rt->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), g_brush, wdt);
}

// all icons share one stroke width (1.6 DIP) and round caps
constexpr float kStroke = 1.6f;
void icon_play(float cx, float cy, float s, D2D1_COLOR_F c)
{
    ID2D1PathGeometry *g = nullptr;
    g_d2d->CreatePathGeometry(&g);
    ID2D1GeometrySink *k = nullptr;
    g->Open(&k);
    k->BeginFigure(D2D1::Point2F(cx - s * 0.35f, cy - s * 0.45f), D2D1_FIGURE_BEGIN_FILLED);
    k->AddLine(D2D1::Point2F(cx + s * 0.5f, cy));
    k->AddLine(D2D1::Point2F(cx - s * 0.35f, cy + s * 0.45f));
    k->EndFigure(D2D1_FIGURE_END_CLOSED);
    k->Close();
    k->Release();
    brush(c);
    g_rt->FillGeometry(g, g_brush);
    g_rt->DrawGeometry(g, g_brush, kStroke * 0.8f, g_round);
    g->Release();
}
void icon_check(float cx, float cy, float s, D2D1_COLOR_F c, float progress = 1.0f)
{
    // drawn as two strokes; progress 0..1 draws it from the left
    float p1 = std::clamp(progress / 0.4f, 0.0f, 1.0f), p2 = std::clamp((progress - 0.4f) / 0.6f, 0.0f, 1.0f);
    float ax = cx - s * 0.42f, ay = cy + s * 0.02f, bx = cx - s * 0.12f, by = cy + s * 0.32f, ex = cx + s * 0.45f, ey = cy - s * 0.32f;
    if (p1 > 0) line(ax, ay, ax + (bx - ax) * p1, ay + (by - ay) * p1, c, kStroke * 1.15f);
    if (p2 > 0) line(bx, by, bx + (ex - bx) * p2, by + (ey - by) * p2, c, kStroke * 1.15f);
}
void icon_x(float cx, float cy, float s, D2D1_COLOR_F c)
{
    line(cx - s / 2, cy - s / 2, cx + s / 2, cy + s / 2, c, kStroke);
    line(cx + s / 2, cy - s / 2, cx - s / 2, cy + s / 2, c, kStroke);
}
void icon_chevron(float cx, float cy, float s, D2D1_COLOR_F c)
{
    line(cx - s * 0.2f, cy - s * 0.45f, cx + s * 0.25f, cy, c, kStroke);
    line(cx + s * 0.25f, cy, cx - s * 0.2f, cy + s * 0.45f, c, kStroke);
}
void icon_search(float cx, float cy, float s, D2D1_COLOR_F c)
{
    ring(cx - s * 0.08f, cy - s * 0.08f, s * 0.32f, c, kStroke);
    line(cx + s * 0.17f, cy + s * 0.17f, cx + s * 0.45f, cy + s * 0.45f, c, kStroke);
}
void arc(float cx, float cy, float r, float a0, float sweep, D2D1_COLOR_F c, float wdt)
{
    ID2D1PathGeometry *g = nullptr;
    g_d2d->CreatePathGeometry(&g);
    ID2D1GeometrySink *k = nullptr;
    g->Open(&k);
    k->BeginFigure(D2D1::Point2F(cx + r * std::cos(a0), cy + r * std::sin(a0)), D2D1_FIGURE_BEGIN_HOLLOW);
    float a1 = a0 + sweep;
    k->AddArc(D2D1::ArcSegment(D2D1::Point2F(cx + r * std::cos(a1), cy + r * std::sin(a1)), D2D1::SizeF(r, r), 0,
                               D2D1_SWEEP_DIRECTION_CLOCKWISE, sweep > 3.14159f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    k->EndFigure(D2D1_FIGURE_END_OPEN);
    k->Close();
    k->Release();
    brush(c);
    g_rt->DrawGeometry(g, g_brush, wdt, g_round);
    g->Release();
}
// sun (t = 0) morphing into a moon (t = 1): the rays draw in, a second disc slides over the sun
void icon_theme(float cx, float cy, float s, float t, D2D1_COLOR_F c, D2D1_COLOR_F bg)
{
    float r = s * (0.24f + 0.1f * t);
    circle(cx, cy, r, c);
    float off = (1 - t) * s * 0.7f;
    circle(cx + r * 0.55f + off, cy - r * 0.45f - off * 0.6f, r * 0.85f, alpha(bg, std::min(1.0f, t * 3)));
    float ray = 1 - t;
    for (int i = 0; i < 8; i++) {
        float a = i * 3.14159265f / 4;
        float r0 = s * 0.36f, r1 = s * (0.36f + 0.12f * ray);
        if (ray > 0.02f) line(cx + std::cos(a) * r0, cy + std::sin(a) * r0, cx + std::cos(a) * r1, cy + std::sin(a) * r1, alpha(c, ray), kStroke);
    }
}

// ================================================================ the model: pages and rows
enum Kind { kSeg, kToggle, kSlider, kAction, kInfo };
struct Row {
    int id;
    Kind kind;
    std::wstring label, sub, hint; // sub: under the label; hint: the footer while the row is focused
    bool ready = true;             // false: the game side is not done ("开发中")
    bool locked = false;           // decided by another setting (shown dimmed, no chip)
    // seg
    std::vector<std::wstring> opts;
    std::function<int()> get;
    std::function<void(int)> set;
    // slider: n stops (discrete) or a continuous range; frac() <-> value
    int stops = 0;                 // > 1: discrete
    std::function<float()> frac;   // 0..1 now
    std::function<void(float)> set_frac;
    std::function<std::wstring(float)> show; // the value text for a fraction
    float step_frac = 0.05f;       // keyboard step (continuous)
    // action / info
    std::function<void()> act;
    std::function<std::wstring()> info;
    std::wstring chip;             // the small label after the title (default 开发中 for !ready)
};

struct RowAnim {
    Spring *hover = spring(0, 26, 0.95f);
    Spring *dim = spring(1, 18, 0.95f);      // 1 enabled .. 0 disabled
    Liquid liq;                              // seg indicator / toggle knob edges
    Spring *on = spring(0, 18, 0.92f);       // toggle colour
    Spring *disp = spring(0, 22, 0.9f);      // slider fraction shown
    Spring *stretch = spring(0, 18, 0.85f);  // slider over-drag (-1..1)
    Spring *grab = spring(0, 24, 0.9f);      // slider knob grown while held / hovered
    Spring *nudge = spring(0, 26, 0.9f);     // action chevron
    Spring *press = spring(0, 32, 0.9f);     // pressed: the row gives a little
    bool init = false;
    double confirm_until = 0;                // reset row: second press within this time confirms
};
std::map<int, RowAnim *> g_ra;
RowAnim &ra(int id)
{
    RowAnim *&p = g_ra[id];
    if (!p) p = new RowAnim();
    return *p;
}

void toast(const std::wstring &s, bool good = true);
double g_saved_at = -10; // the saved flash in the footer
void changed()
{
    save_settings();
    g_saved_at = g_time;
}
void launch();
void reset_defaults();
void keys_open();  // keys_panel.inc
void keys_close();
bool keys_on_key(WPARAM wp);
bool g_keys_open = false; // the key panel (操作 > 键盘按键设置) is open
void padp_open();         // pad_panel.inc
void padp_close();
bool padp_on_key(WPARAM wp);
bool padp_poll_capture();
bool g_padp_open = false; // the controller panel (操作 > 手柄按键设置) is open
std::wstring pads_text(); // "Xbox · PS5" (the controllers section)
void open_folder(const std::wstring &d);

std::wstring wxh(int w, int h)
{
    wchar_t b[32];
    swprintf(b, 32, L"%d×%d", w, h);
    return b;
}
std::wstring fmt2(const wchar_t *f, float v)
{
    wchar_t b[32];
    swprintf(b, 32, f, v);
    return b;
}
int g_pads; // XInput controllers connected

// 画面: window, frame rate and HUD; 画质: rendering quality; 操作: input devices and bindings; 镜头: camera and aiming.
// Split so that every page's rows fit at the full row height (two lines, sliders below their label).
enum Page { kDisplay, kQuality, kControls, kCamera, kAudio, kSystem, kFiles, kPageCount };
const wchar_t *kPageNames[kPageCount][2] = {{T(L"画面", L"Display"), L"Display"}, {T(L"画质", L"Quality"), L"Quality"}, {T(L"操作", L"Controls"), L"Controls"},
                                           {T(L"镜头", L"Camera"), L"Camera"},  {T(L"音频", L"Audio"), L"Audio"},   {T(L"系统", L"System"), L"System"},
                                           {T(L"文件", L"Files"), L"Files"}};
void setup_open(bool first); // setup_panel.inc
bool setup_on_key(WPARAM wp);
extern bool g_setup_open;
void backup_saves();          // files_tools.inc
void restore_saves();
std::wstring backups_sub();
bool up_available();
bool up_managed();
void update_action();
std::wstring update_sub();
void make_report();

std::vector<Row> make_rows(int page)
{
    std::vector<Row> v;
    auto seg = [&](int id, const wchar_t *label, const wchar_t *sub, const wchar_t *hint, std::vector<std::wstring> opts,
                   std::function<int()> get, std::function<void(int)> set, bool ready = true) {
        Row r;
        r.id = id; r.kind = kSeg; r.label = label; r.sub = sub; r.hint = hint; r.opts = opts; r.get = get; r.set = set; r.ready = ready;
        v.push_back(r);
    };
    auto toggle = [&](int id, const wchar_t *label, const wchar_t *sub, const wchar_t *hint, bool *b, bool ready = true) {
        Row r;
        r.id = id; r.kind = kToggle; r.label = label; r.sub = sub; r.hint = hint; r.ready = ready;
        r.get = [b]() { return *b ? 1 : 0; };
        r.set = [b](int x) { *b = x != 0; changed(); };
        v.push_back(r);
    };
    auto range = [&](int id, const wchar_t *label, const wchar_t *hint, float *val, float lo, float hi, float stepv,
                     std::function<std::wstring(float)> show, bool ready = true) {
        Row r;
        r.id = id; r.kind = kSlider; r.label = label; r.hint = hint; r.ready = ready;
        r.frac = [=]() { return std::clamp((*val - lo) / (hi - lo), 0.0f, 1.0f); };
        r.set_frac = [=](float f) { *val = std::clamp(std::round((lo + f * (hi - lo)) / stepv) * stepv, lo, hi); changed(); };
        r.show = [=](float f) { return show(std::clamp(std::round((lo + f * (hi - lo)) / stepv) * stepv, lo, hi)); };
        r.step_frac = stepv / (hi - lo);
        v.push_back(r);
    };
    switch (page) {
    case kDisplay: {
        seg(0, T(L"显示模式", L"Display mode"), T(L"游戏中按 Alt+Enter 也能切换", L"Alt+Enter also switches in game"), T(L"窗口：可以拖动和缩放的窗口。全屏：无边框全屏，铺满显示器。", L"Window: a window you can move and resize. Fullscreen: borderless, fills the monitor."),
            {T(L"窗口", L"Window"), T(L"全屏", L"Fullscreen")}, []() { return g_set.fullscreen ? 1 : 0; },
            [](int i) { g_set.fullscreen = i == 1; changed(); });
        {
            Row r;
            r.id = 1; r.kind = kSlider; r.label = g_set.fullscreen ? T(L"输出分辨率（显示模式）", L"Output resolution (display mode)") : T(L"输出分辨率（窗口大小）", L"Output resolution (window size)");
            r.hint = g_set.fullscreen ? T(L"全屏时显示器使用的分辨率。最右边＝保持桌面分辨率；选更低的分辨率时，显示器会切换到这个模式，游戏也按这个高度渲染。", L"The monitor's resolution in fullscreen. Far right = keep the desktop resolution; a lower one switches the monitor to that mode, and the game renders at its height.")
                                      : T(L"窗口模式下的画面大小（4:3）。只列出放得进屏幕的尺寸；最右边＝自动，取屏幕放得下的最大尺寸。", L"The picture size in a window (4:3). Only sizes that fit the screen are listed; far right = auto, the largest that fits.");
            std::vector<OutStop> st = out_stops();
            r.stops = (int)st.size();
            r.frac = [st]() { return st.size() > 1 ? out_index(st) / (float)(st.size() - 1) : 1.0f; };
            r.set_frac = [st](float f) { set_out_index(st, (int)std::lround(f * (st.size() - 1))); changed(); };
            r.show = [st](float f) {
                const OutStop &o = st[std::clamp((int)std::lround(f * (st.size() - 1)), 0, (int)st.size() - 1)];
                std::wstring s = wxh(o.w, o.h);
                if (o.automatic) s = (g_set.fullscreen ? T(L"桌面 · ", L"Desktop · ") : T(L"自动 · ", L"Auto · ")) + s;
                return s;
            };
            v.push_back(r);
        }
        seg(3, T(L"帧率", L"Frame rate"), T(L"引擎自带 60 帧模式，不插帧", L"The engine's own 60 fps mode, no interpolation"), T(L"零售版锁 30 帧；引擎按真实时间步进，60 帧是它自带的模式。接入后在这里开放。", L"The retail game is locked to 30 fps; the engine steps by real time, and 60 fps is its own mode. Opens here once hooked up."),
            {L"30", L"60"}, []() { return g_set.fps60 ? 1 : 0; }, [](int i) { g_set.fps60 = i == 1; changed(); }, kReadyFps60);
        toggle(4, T(L"16:9 宽屏", L"16:9 widescreen"), T(L"使用游戏自带的宽屏模式", L"Uses the game's own widescreen mode"), T(L"游戏本身有 16:9 显示模式（Xbox 宽屏设定）。接入并检查 HUD 后在这里开放。", L"The game has its own 16:9 mode (the Xbox widescreen setting). Opens here once hooked up and the HUD is checked."),
               &g_set.widescreen, kReadyWidescreen);
        range(7, T(L"亮度", L"Brightness"), T(L"画面输出的伽玛值。1.00＝原版。", L"Output gamma. 1.00 = original."), &g_set.gamma, 0.5f, 2.0f, 0.05f,
              [](float x) { return fmt2(L"%.2f", x); });
        // the 16:9 HUD layout (common.h hud_*; the game's pause menu has the same three rows)
        range(47, T(L"HUD 位置", L"HUD position"), T(L"16:9 时血量、小地图等 HUD 离画面边缘多近。0%＝原版位置（中间 4:3 范围），100%＝贴齐画面边缘。4:3 时不起作用。", L"How close the HUD (health, minimap...) sits to the screen edges in 16:9. 0% = its original place (the 4:3 area in the middle), 100% = at the edges. No effect in 4:3."),
              &g_set.hud_edge, 0.0f, 1.0f, 0.1f, [](float x) { return fmt2(L"%.0f%%", x * 100); });
        range(48, T(L"HUD 大小", L"HUD size"), T(L"16:9 时血量、小地图等 HUD 的大小。100%＝原版大小。4:3 时不起作用。", L"The size of the HUD (health, minimap...) in 16:9. 100% = the original size. No effect in 4:3."), &g_set.hud_scale, 0.7f, 1.3f,
              0.05f, [](float x) { return fmt2(L"%.0f%%", x * 100); });
        toggle(49, T(L"显示 HUD", L"Show HUD"), T(L"16:9 时的血量、小地图与标记", L"Health, minimap and markers in 16:9"),
               T(L"关：16:9 时隐藏血量、小地图、计数与目标标记；锁定框、教学、提示与字幕照常显示。4:3 时不起作用。", L"Off: in 16:9, hides health, the minimap, counters and objective markers; lock-on, tutorials, prompts and subtitles still show. No effect in 4:3."), &g_set.hud_show);
        break;
    }
    case kQuality:
        {
            Row r;
            r.id = 2; r.kind = kSlider; r.label = T(L"内部渲染分辨率", L"Render resolution");
            r.hint = T(L"游戏画面的渲染分辨率（Xbox 原版 640×480）。越高越清晰，也越吃显卡。最左边＝跟随输出分辨率。", L"The resolution the game renders at (the Xbox used 640×480). Higher is sharper and heavier on the GPU. Far left = follow the output resolution.");
            r.stops = kScaleCount;
            r.locked = internal_locked();
            r.frac = []() { return internal_locked() ? 1.0f : g_set.internal / (float)(kScaleCount - 1); };
            r.set_frac = [](float f) { g_set.internal = std::clamp((int)std::lround(f * (kScaleCount - 1)), 0, kScaleCount - 1); changed(); };
            r.show = [](float f) -> std::wstring {
                if (internal_locked()) return T(L"等于输出 · ", L"Same as output · ") + wxh(g_set.fs_height * 4 / 3, g_set.fs_height);
                int i = std::clamp((int)std::lround(f * (kScaleCount - 1)), 0, kScaleCount - 1);
                if (i == 0) return T(L"跟随输出", L"Follow output");
                wchar_t b[48];
                swprintf(b, 48, L"%g× · %s", kScales[i], wxh((int)std::lround(640 * kScales[i]), (int)std::lround(480 * kScales[i])).c_str());
                return b;
            };
            v.push_back(r);
        }
        seg(5, T(L"抗锯齿", L"Anti-aliasing"), T(L"柔化边缘锯齿", L"Smooths jagged edges"),
            T(L"在最终画面上做后处理抗锯齿。SMAA 按边缘形状混合，文字与贴图保持清晰；FXAA 柔化所有高对比边缘，画面稍软。", L"Post-process anti-aliasing on the final picture. SMAA follows the shape of edges and keeps text and textures sharp; FXAA softens every high-contrast edge, a little blurrier."),
            {T(L"关", L"Off"), L"FXAA", L"SMAA"}, []() { return g_set.aa ? (g_set.aa_method == 1 ? 1 : 2) : 0; },
            [](int i) {
                g_set.aa = i != 0;
                if (i) g_set.aa_method = i;
                changed();
            });
        seg(6, T(L"各向异性过滤", L"Anisotropic filtering"), T(L"斜看的地面更清晰", L"Sharper ground at slanted angles"), T(L"斜看的地面与墙面贴图更清晰、移动时较少闪烁。关＝与 Xbox 相同。", L"Ground and walls seen at a slant look sharper and shimmer less. Off = as on the Xbox."),
            {T(L"关", L"Off"), L"2×", L"4×", L"8×", L"16×"},
            []() {
                for (int i = 0; i < 5; i++)
                    if (sm2ini::kAnisotropy[i] == g_set.anisotropy) return i;
                return 3;
            },
            [](int i) { g_set.anisotropy = sm2ini::kAnisotropy[i]; changed(); });
        toggle(53, T(L"运动模糊", L"Motion blur"), T(L"游戏自带的全屏运动模糊", L"The game's own full-screen motion blur"), T(L"高速移动和部分剧情时出现的全屏运动模糊。开＝原版。", L"Full-screen blur at high speed and in some cutscenes. On = original."), &g_set.motion_blur);
        toggle(63, T(L"显示帧率", L"Show frame rate"), T(L"画面左上角显示 FPS 与帧时间", L"FPS and frame time in the top-left corner"), T(L"每半秒更新一次：每秒画面数与平均每帧毫秒数。截图（F12）里不会出现。", L"Updates every half second: frames per second and average milliseconds per frame. Not in screenshots (F12)."),
               &g_set.fps_overlay);
        break;
    case kControls: {
        toggle(45, T(L"游戏界面鼠标", L"Mouse in game menus"), L"", T(L"用鼠标操作游戏原有菜单，在起名画面可直接打字。", L"Use the mouse in the game's own menus, and type directly on the name entry screen."), &g_set.ui_mouse);
        Row pm;
        pm.id = 15; pm.kind = kAction; pm.label = T(L"手柄按键设置", L"Controller bindings");
        const bool sdl = !strncmp(gamepads::backend(), "SDL", 3);
        pm.sub = g_pads ? T(L"已连接：", L"Connected: ") + pads_text() + T(L" · 改每个动作用哪个键", L" · choose the button for each action")
                        : std::wstring(sdl ? T(L"Xbox、PlayStation、Switch Pro 等手柄（USB 或蓝牙），插上就能用", L"Xbox, PlayStation, Switch Pro and more · USB or Bluetooth")
                                           : T(L"Xbox / PS4 / PS5 手柄（USB 或蓝牙），插上就能用", L"Xbox / PS4 / PS5 controllers · USB or Bluetooth"));
        pm.hint = T(L"所有手柄共用一套设置，默认与 Xbox 原版相同，按位置对应：下方的键＝A（PS 的 ×、Switch 的 B），右＝B，左＝X，上＝Y；"
                  L"L1 / R1 对应白键 / 黑键，Options / ＋＝START，Share / Create / －或触控板＝BACK。都会震动。", L"One layout for all controllers, matched by position: bottom = A (× on PS, B on Switch), right = B, left = X, top = Y; L1 / R1 = White / Black, Options / + = START, Share / Create / − / touchpad = BACK. All rumble.");
        pm.act = []() { padp_open(); };
        v.push_back(pm);
        Row k;
        k.id = 14; k.kind = kAction; k.label = T(L"键盘按键设置", L"Keyboard bindings"); k.sub = T(L"每个动作可绑定两个按键（含鼠标键、滚轮）", L"Two keys per action (mouse buttons and the wheel too)"); k.ready = kReadyKeys;
        k.hint = T(L"默认参考现代蜘蛛侠：WASD 移动、空格跳跃、左键或 E 攻击、右键或 F 蛛丝、左 Ctrl 闪避/吸附、左 Shift 冲刺、鼠标侧键 1 或 C 摆荡、Q 蜘蛛反射、中键锁定视角、Z 视角复位、R 观察、Tab 地图、Esc 暂停。", L"Modern-style defaults: WASD move, Space jump, left click / E attack, right click / F web, Left Ctrl dodge, Left Shift sprint, Mouse 4 / C swing, Q reflexes, wheel click lock camera, Z centre, R look, Tab map, Esc pause.");
        k.act = []() { keys_open(); };
        v.push_back(k);
        seg(61, T(L"按一下切换", L"Toggle instead of hold"), T(L"冲刺（LT）、摆荡（RT）不用一直按住", L"No need to hold sprint (LT) or swing (RT)"),
            T(L"选中的动作按一下开始、再按一下停止，键鼠与手柄都适用。打开菜单或进入游戏自己的页面时自动放开。关＝原版（按住）。", L"The chosen actions start with one press and stop with the next, on keyboard and controller; released when a menu or game page opens. Off = original (hold)."),
            {T(L"关", L"Off"), T(L"冲刺", L"Sprint"), T(L"摆荡", L"Swing"), T(L"两者", L"Both")}, []() { return (g_set.toggle_sprint ? 1 : 0) + (g_set.toggle_swing ? 2 : 0); },
            [](int i) { g_set.toggle_sprint = (i & 1) != 0; g_set.toggle_swing = (i & 2) != 0; changed(); });
        seg(46, T(L"按键提示", L"Button prompts"), T(L"游戏提示里显示哪种设备的按键", L"Which device's buttons the game's prompts show"),
            T(L"自动：跟着最后用的设备切换，键鼠显示你绑定的键，PS 与 Xbox 手柄显示各自的按钮。原版：保留游戏原来的初代 Xbox 按钮图示。", L"Auto: follows the device you used last: your keys for keyboard and mouse, each controller's own buttons for PS and Xbox. Original: the game's original Xbox pictures."),
            {T(L"自动", L"Auto"), T(L"键鼠", L"Keyboard"), L"PS", L"Xbox", T(L"原版", L"Original")}, []() { return static_cast<int>(g_set.prompt_icons); },
            [](int i) { g_set.prompt_icons = static_cast<sm2prompt::Mode>(i); changed(); });
        toggle(11, T(L"鼠标视角", L"Mouse camera"), T(L"鼠标直接转动镜头", L"The mouse turns the camera"),
               T(L"游戏窗口在前台时由鼠标转动镜头（隐藏光标）。按住 Alt 可暂时放开鼠标，切到别的窗口也会自动放开。", L"While the game is in front, the mouse turns the camera (cursor hidden). Hold Alt to free the mouse; switching windows frees it too."),
               &g_set.mouse_look, kReadyMouse);
        range(12, T(L"鼠标灵敏度", L"Mouse sensitivity"), T(L"1 倍时每 1000 个鼠标计数转约 46°。", L"At 1x, 1000 mouse counts turn about 46 degrees."), &g_set.mouse_camera.scale, 0.1f, 6.0f, 0.05f,
              [](float x) { return fmt2(L"%.2f×", x); }, kReadyMouse);
        toggle(13, T(L"鼠标上下反转", L"Invert mouse"), T(L"向上移动鼠标时镜头向下", L"Moving the mouse up looks down"), T(L"打开后，鼠标往上移时镜头向下（飞行游戏的习惯）。", L"On: moving the mouse up turns the camera down (as in flight games)."), &g_set.mouse_invert, kReadyMouse);
        break;
    }
    case kCamera:
        seg(50, T(L"镜头构图", L"Camera framing"), T(L"跑动、摆荡、爬墙时的镜头", L"The camera when running, swinging and climbing"),
            T(L"原版：镜头看腰部，准星落在主角身上。抬高：看向头顶上方，主角在画面下方，准星指向前方。越肩：再往右偏，主角在左边，准星最不会被挡。剧情和战斗锁定始终用原版镜头。", L"Original: aims at the waist, the crosshair sits on Spider-Man. Raised: aims above his head, the crosshair points ahead. Over the shoulder: also shifted right, so he rarely blocks it. Cutscenes and lock-on use the original."),
            {T(L"原版", L"Original"), T(L"抬高", L"Raised"), T(L"越肩", L"Over the shoulder")}, []() { return g_set.cam_framing; },
            [](int i) { g_set.cam_framing = i; changed(); });
        range(51, T(L"镜头距离", L"Camera distance"), T(L"100% 为当前构图的预设距离。贴墙时会自动拉近。", L"100% uses the preset distance. The camera moves in near walls."), &g_set.cam_distance, 0.8f, 1.5f, 0.05f,
              [](float x) { return fmt2(L"%.0f%%", x * 100); });
        range(52, T(L"视野", L"Field of view"), T(L"按 4:3 等效水平角度调整；宽屏向两侧扩展视野。", L"Set as the 4:3 horizontal angle; widescreen extends the view to the sides."), &g_set.camera_options.view,
              75, 110, 1, [](float x) { return fmt2(L"%.0f°", x); });
        seg(16, T(L"镜头自动回正", L"Camera recentring"), L"", T(L"鼠标停下、角色持续奔跑或摆荡后，镜头慢慢转回身后。右摇杆沿用原版。", L"After the mouse stops while you keep running or swinging, the camera slowly turns back behind you. The right stick works as in the original."),
            {T(L"关", L"Off"), T(L"奔跑后缓慢回正", L"After running"), T(L"原版", L"Original")}, []() { return static_cast<int>(g_set.mouse_camera.recenter); },
            [](int i) { g_set.mouse_camera.recenter = static_cast<sm2mouse::Recenter>(i); changed(); }, kReadyMouse);
        toggle(18, T(L"屏幕准星", L"On-screen crosshair"), L"", T(L"用鼠标转动镜头时显示准星。", L"Shows a crosshair while the mouse turns the camera."), &g_set.crosshair, kReadyMouse);
        seg(19, T(L"蛛网瞄准", L"Web aiming"), L"", T(L"鼠标控制镜头时，右键和 F 使用这个选项。手柄沿用游戏的瞄准。", L"Used by right click and F while the mouse controls the camera. Controllers keep the game's own aiming."),
            {T(L"准星", L"Crosshair"), T(L"原版", L"Original")}, []() { return g_set.web_aim_crosshair ? 0 : 1; },
            [](int i) { g_set.web_aim_crosshair = i == 0; changed(); }, kReadyMouse);
        range(65, T(L"右摇杆灵敏度", L"Right stick sensitivity"), T(L"手柄转动镜头的速度。100%＝原版；高于 100% 时摇杆不用推到底就到最快。上下、左右反转在游戏自己的选项里。", L"Controller camera speed. 100% = original; above 100%, full speed comes before the stick is pushed all the way. Inverting the axes is in the game's own options."),
              &g_set.pad_rs_sens, 0.5f, 2.0f, 0.05f, [](float x) { return fmt2(L"%.0f%%", x * 100); });
        range(66, T(L"摇杆死区", L"Stick dead zone"), T(L"摇杆回中后仍有微小漂移时调高。0%＝只用游戏自带的死区；左右摇杆都适用。", L"Raise it if a centred stick still drifts slightly. 0% = only the game's own dead zone; applies to both sticks."),
              &g_set.pad_deadzone, 0.0f, 0.3f, 0.01f, [](float x) { return x <= 0.001f ? std::wstring(T(L"游戏自带", L"Game's own")) : fmt2(L"%.0f%%", x * 100); });
        break;
    case kAudio:
        range(20, T(L"主音量", L"Master volume"), T(L"游戏的整体音量。", L"The game's overall volume."), &g_set.volume, 0.0f, 1.0f, 0.01f,
              [](float x) { return std::to_wstring((int)std::lround(x * 100)) + L"%"; });
        toggle(21, T(L"混响", L"Reverb"), T(L"重现 Xbox 的房间混响（I3DL2）", L"Recreates the Xbox room reverb (I3DL2)"), T(L"按游戏的设定重现 Xbox 的房间混响效果。", L"The Xbox's room reverb, as the game sets it."), &g_set.reverb);
        range(22, T(L"混响强度", L"Reverb level"), T(L"混响的音量。100%＝原版。", L"The reverb's volume. 100% = original."), &g_set.reverb_gain, 0.0f, 2.0f, 0.05f,
              [](float x) { return std::to_wstring((int)std::lround(x * 100)) + L"%"; });
        seg(23, T(L"扬声器", L"Speakers"), T(L"耳机、电视选立体声", L"Stereo for headphones and TVs"), T(L"立体声：耳机、音箱、电视都能听到全部声音（建议）。5.1：只有真的接了 5.1 环绕音箱时才选。", L"Stereo: headphones, speakers and TVs play every sound (recommended). 5.1: only with real 5.1 surround speakers connected."),
            {T(L"立体声", L"Stereo"), L"5.1"}, []() { return g_set.speakers == 6 ? 1 : 0; },
            [](int i) { g_set.speakers = i ? 6 : 2; changed(); });
        toggle(64, T(L"切到别的窗口时静音", L"Mute in the background"), T(L"游戏不在前台时没有声音", L"No sound when the game is not in front"), T(L"切换到其他视窗或最小化时静音，回到游戏后恢复。", L"Muted when you switch to another window or minimise; restored when you come back."), &g_set.mute_unfocused);
        break;
    case kSystem: {
        seg(30, T(L"游戏语言", L"Game language"), T(L"简体中文在「文件」页安装", L"Simplified Chinese is installed on the Files page"), T(L"简体中文版在「文件 › 游戏文件与简体中文版」里由语言补丁生成（lang\\zh-Hans）。", L"The Simplified Chinese version is built from the language patch under “Files › Game files & Simplified Chinese” (lang\\zh-Hans)."),
            {L"简体中文", L"English"}, []() { return g_set.game_language == "zh-Hans" ? 0 : 1; },
            [](int i) { g_set.game_language = i == 0 ? "zh-Hans" : "en"; changed(); }, kReadyLanguage);
        const bool missing = g_set.game_language == "en" && !g_english_subs_available;
        seg(35, T(L"字幕底框", L"Subtitle backdrop"),
            missing ? T(L"未安装英文字幕", L"English captions not installed") : T(L"字幕的背景样式", L"Subtitle background style"),
            missing ? T(L"从发布包恢复 patches\\en.sm2p，再启动英文版游戏。", L"Restore patches\\en.sm2p from the release and start the game in English.")
                    : T(L"无：透明描边。半透明：柔和深蓝底条（建议）。深色：高对比影院黑底框。", L"Off: outlined text only. Translucent: a soft dark-blue bar (recommended). Dark: a high-contrast black box."),
            {T(L"无", L"Off"), T(L"半透明", L"Translucent"), T(L"深色", L"Dark")}, []() { return g_set.sub_bg; },
            [](int i) { g_set.sub_bg = i; changed(); });
        seg(36, T(L"字幕大小", L"Subtitle size"), T(L"字幕字号", L"Subtitle font size"), T(L"可在游戏暂停菜单里实时预览和调整。", L"Can be previewed and changed live in the game's pause menu."),
            {T(L"小", L"Small"), T(L"标准", L"Standard"), T(L"大", L"Large")}, []() { return g_set.sub_size; },
            [](int i) { g_set.sub_size = i; changed(); });
        seg(37, T(L"字幕位置", L"Subtitle position"), T(L"字幕距画面底部的高度", L"Height above the bottom of the screen"), T(L"出现教学卡时字幕会自动上移避让。", L"Subtitles move up out of the way of tutorial cards."),
            {T(L"偏低", L"Low"), T(L"标准", L"Standard"), T(L"偏高", L"High")}, []() { return g_set.sub_pos; },
            [](int i) { g_set.sub_pos = i; changed(); });
        seg(31, T(L"启动器主题", L"Launcher theme"), T(L"Ctrl+T 一键切换", L"Ctrl+T switches"), T(L"深色：曜石黑。浅色：暖灰。右上角的按钮也能一键切换。", L"Dark: obsidian black. Light: warm grey. The button at the top right switches too."), {T(L"深色", L"Dark"), T(L"浅色", L"Light")},
            []() { return g_set.light ? 1 : 0; },
            [](int i) {
                g_set.light = i == 1;
                g_theme->to(g_set.light ? 1.0f : 0.0f);
                changed();
            });
        seg(39, T(L"启动器语言", L"Launcher language"), T(L"Launcher language", L"启动器语言"), T(L"自动：跟随 Windows 的显示语言（中文系统用简体中文，其他用英文）。游戏的语言在上面的「游戏语言」。", L"Auto: follows the Windows display language (Simplified Chinese on Chinese Windows, English otherwise). The game's language is “Game language” above."),
            {T(L"自动", L"Auto"), L"简体中文", L"English"},
            []() { return g_set.ui_language == "zh-Hans" ? 1 : g_set.ui_language == "en" ? 2 : 0; },
            [](int i) {
                g_set.ui_language = i == 1 ? "zh-Hans" : i == 2 ? "en" : "auto";
                g_ui_en = ui_language_is_english(g_set.ui_language.c_str());
                changed();
            });
        toggle(38, T(L"快速读取", L"Fast loading"), T(L"读取画面与街区载入更快", L"Faster loading screens and city streaming"), T(L"游戏读取光盘数据时，一块数据到了就读下一块，不再像 Xbox 那样每块固定等 30 毫秒。关＝原版行为。", L"When the game reads disc data it asks for the next block as soon as one arrives, instead of waiting a fixed 30 ms per block as on the Xbox. Off = original behaviour."), &g_set.fast_loading);
        toggle(32, T(L"开始游戏后关闭启动器", L"Close the launcher after starting"), T(L"关闭则游戏结束后回到这里", L"Off: come back here after the game"), T(L"关：开始游戏后启动器最小化，游戏结束后自动回来。", L"Off: the launcher minimises when the game starts and comes back when it ends."), &g_set.close_after);
        Row d;
        d.id = 34; d.kind = kAction; d.label = T(L"还原默认设置", L"Restore default settings"); d.sub = T(L"主题与启动器选项保留", L"Keeps the theme and launcher options");
        d.hint = T(L"把画面、操作与音频设置还原成默认值。按两次确认。", L"Resets display, control and audio settings to their defaults. Press twice to confirm.");
        d.act = []() {
            RowAnim &a = ra(34);
            if (g_time < a.confirm_until) { a.confirm_until = 0; reset_defaults(); }
            else a.confirm_until = g_time + 2.5;
        };
        v.push_back(d);
        break;
    }
    case kFiles: {
        Row g;
        g.id = 55; g.kind = kAction; g.label = T(L"游戏文件与简体中文版", L"Game files & Simplified Chinese");
        g.sub = g_xbe == kXbeOk ? T(L"World 版已就绪 · 可安装或更新简体中文版", L"World version ready · install or update Simplified Chinese") : T(L"第一次使用：选择你的光盘镜像（ISO）", L"First run: choose your disc image (ISO)");
        g.hint = T(L"选择你自己的 Spider-Man 2（World）光盘镜像或游戏资料夹，并由语言补丁生成简体中文版。", L"Choose your own Spider-Man 2 (World) disc image or game folder, and build the Simplified Chinese version from the language patch.");
        g.act = []() { setup_open(false); };
        v.push_back(g);
        Row s;
        s.id = 33; s.kind = kAction; s.label = T(L"打开存档文件夹", L"Open the saves folder"); s.sub = T(L"savedata\\  （Xbox 硬盘）", L"savedata\\  (Xbox hard disk)");
        s.hint = T(L"游戏的存档与设置都在 savedata 文件夹里（模拟的 Xbox 硬盘）。", L"The game's saves and settings are in the savedata folder (the emulated Xbox hard disk).");
        s.act = []() { open_folder(g_dir + L"\\savedata"); };
        v.push_back(s);
        Row sh;
        sh.id = 62; sh.kind = kAction; sh.label = T(L"打开截图文件夹", L"Open the screenshots folder"); sh.sub = T(L"游戏中按 F12 截图（screenshots\\）", L"Press F12 in game to take one (screenshots\\)");
        sh.hint = T(L"F12 保存当前画面（输出分辨率，含 HUD），文件名是日期时间。", L"F12 saves the current picture (at the output resolution, with the HUD), named by date and time.");
        sh.act = []() { open_folder(g_dir + L"\\screenshots"); };
        v.push_back(sh);
        Row b;
        b.id = 56; b.kind = kAction; b.label = T(L"备份存档", L"Back up saves"); b.sub = backups_sub();
        b.hint = T(L"把整个 savedata 文件夹复制到 backups\\savedata-日期时间。游戏运行时不能备份。", L"Copies the whole savedata folder to backups\\savedata-date-time. Not while the game is running.");
        b.act = []() { backup_saves(); };
        v.push_back(b);
        Row rs;
        rs.id = 57; rs.kind = kAction; rs.label = T(L"还原存档…", L"Restore saves…"); rs.sub = T(L"从 backups 里选一份备份", L"Pick a backup from backups");
        rs.hint = T(L"选中的备份会取代现在的 savedata；现在的存档先另存一份（before-restore），旧文件夹移到资源回收筒。", L"The chosen backup replaces the current savedata; the current saves are backed up first (before-restore) and the old folder goes to the Recycle Bin.");
        rs.act = []() { restore_saves(); };
        v.push_back(rs);
        Row u;
        u.id = 58; u.kind = kAction; u.label = T(L"检查更新", L"Check for updates"); u.sub = update_sub(); u.ready = up_available() && !up_managed();
        if (up_managed()) u.chip = L"RecompLauncher";
        else if (!u.ready) u.chip = T(L"未设定", L"Not set");
        u.hint = up_managed() ? T(L"这份 WebBug2 由 RecompLauncher 安装，也由它更新，所以启动器不再自己检查。", L"RecompLauncher installed this copy of WebBug2 and updates it, so the launcher doesn't check by itself.")
                 : up_available() ? T(L"向 GitHub 读取最新发布的版本号。有新版本时按下打开下载页；不会自动下载或安装。", L"Reads the latest release number from GitHub. When there is a newer one, press to open the download page; nothing is downloaded or installed automatically.")
                                  : T(L"自行编译的版本没有更新来源：CMake 设 SM2_UPDATE_REPO=owner/repo 后开放。", L"Self-built copies have no update source: set SM2_UPDATE_REPO=owner/repo in CMake to enable it.");
        u.act = []() { update_action(); };
        v.push_back(u);
        toggle(59, T(L"自动检查更新", L"Check for updates automatically"), T(L"每天最多一次，只读取最新版本号", L"At most once a day, reads only the latest version number"),
               T(L"打开后，启动器每天最多向 GitHub 查询一次最新版本号（不传送任何个人资料），有新版本时提示。", L"On: the launcher asks GitHub for the latest version number at most once a day (no personal data is sent) and tells you about a new one."), &g_set.update_check,
               up_available() && !up_managed());
        if (up_managed()) v.back().chip = L"RecompLauncher";
        else if (!up_available()) v.back().chip = T(L"未设定", L"Not set");
        Row rp;
        rp.id = 60; rp.kind = kAction; rp.label = T(L"生成问题报告", L"Make a problem report"); rp.sub = T(L"打包记录、设置与系统信息，回报问题用", L"Packs logs, settings and system info for a bug report");
        rp.hint = T(L"在 reports 文件夹生成压缩包（sm2.log、sm2.ini、崩溃转储与系统信息；路径会隐去），并打开 GitHub 问题页。上传前可以先打开检查。", L"Zips sm2.log, sm2.ini, crash dumps and system info into the reports folder (paths hidden) and opens the GitHub issue page. You can check the zip before uploading.");
        rp.act = []() { make_report(); };
        v.push_back(rp);
        break;
    }
    }
    for (Row &r : v)
        if (!r.ready && r.chip.empty()) r.chip = T(L"开发中", L"In progress");
    return v;
}

// ================================================================ UI state
constexpr float W = 1080, H = 680;      // client size in DIPs
constexpr float CW = 372;                // cover column
constexpr float X0 = CW + 34, X1 = W - 34;
constexpr float TAB_Y = 74, TAB_H = 42;
constexpr float ROW_Y = 134, ROW_H = 50, ROW_GAP = 6;
constexpr float FOOT_Y = H - 88;

int g_page = kDisplay, g_prev_page = -1;
double g_page_t = -10;      // when the page changed
int g_focus = 0;            // row index; rows.size() = the start button
bool g_keyboard = false;    // focus shown (keyboard / controller in use)
float g_mx = -1, g_my = -1; // pointer
bool g_down = false;        // left button held
int g_drag = -1;            // slider row id being dragged
float g_drag_x0 = 0, g_drag_w = 1; // its track
Liquid g_tabs;
Spring *g_focus_x, *g_focus_y, *g_focus_w, *g_focus_h, *g_focus_a;
double g_start_t;           // intro

// the status pill: compact / toast / palette (one shape)
Spring *g_isl_w, *g_isl_h, *g_isl_r, *g_isl_p, *g_isl_toast;
bool g_palette = false;
std::wstring g_query;
int g_pal_sel = 0;
std::wstring g_toast_text;
bool g_toast_good = true;
double g_toast_until = 0;

// the start button (one shape): 0 idle, 1 checking, 2 started, 3 problem, 4 running
int g_launch = 0;
double g_launch_t = 0;
Spring *g_btn_w, *g_btn_r, *g_btn_c, *g_btn_hover, *g_btn_press;
HANDLE g_game = nullptr;
std::wstring g_launch_err;

// cover
Spring *g_par_x, *g_par_y;
// chips on the cover
struct Chip {
    std::wstring text, prev;
    double changed = -10;
    Spring *w = spring(0, 20, 0.9f);
};
Chip g_chips[4];

Spring *g_hover_close, *g_hover_min, *g_hover_theme, *g_hover_isl;

void toast(const std::wstring &s, bool good)
{
    g_toast_text = s;
    g_toast_good = good;
    g_toast_until = g_time + 1.9;
}

void open_folder(const std::wstring &d)
{
    if (!g_dry) SHCreateDirectoryExW(nullptr, d.c_str(), nullptr);
    if (!g_dry) ShellExecuteW(g_hwnd, L"open", d.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    toast(T(L"已打开 ", L"Opened ") + d.substr(d.find_last_of(L"\\/") + 1));
}

void reset_defaults()
{
    Settings keep = g_set;
    g_set = Settings();
    g_set.light = keep.light;
    g_set.ui_language = keep.ui_language;
    g_set.close_after = keep.close_after;
    g_set.game_language = keep.game_language;
    g_set.game_path = keep.game_path;
    g_set.update_check = keep.update_check;
    g_set.update_last = keep.update_last;
    g_set.update_latest = keep.update_latest;
    g_set.other = keep.other;
    changed();
    toast(T(L"已还原默认设置", L"Default settings restored"));
}

void select_page(int p)
{
    p = (p + kPageCount) % kPageCount;
    keys_close();
    padp_close();
    if (p == g_page) return;
    g_prev_page = g_page;
    g_page = p;
    g_page_t = g_time;
    g_focus = 0;
}

void set_theme(bool light)
{
    g_set.light = light;
    g_theme->to(light ? 1.0f : 0.0f);
    changed();
}

// ================================================================ palette commands
struct Cmd {
    std::wstring name, keys, group;
    std::function<void()> run;
};
std::vector<Cmd> commands()
{
    return {
        {T(L"开始游戏", L"Start game"), L"start play kaishi youxi", T(L"游戏", L"Game"), []() { launch(); }},
        {g_set.fullscreen ? T(L"切换到窗口模式", L"Switch to windowed") : T(L"切换到全屏模式", L"Switch to fullscreen"), L"fullscreen window quanping chuangkou", T(L"画面", L"Display"),
         []() { g_set.fullscreen = !g_set.fullscreen; changed(); toast(g_set.fullscreen ? T(L"已切换到全屏", L"Switched to fullscreen") : T(L"已切换到窗口", L"Switched to windowed")); }},
        {g_set.light ? T(L"切换到深色主题", L"Switch to the dark theme") : T(L"切换到浅色主题", L"Switch to the light theme"), L"theme dark light zhuti", T(L"外观", L"Appearance"), []() { set_theme(!g_set.light); }},
        {T(L"打开存档文件夹", L"Open the saves folder"), L"save savedata cundang", T(L"文件", L"Files"), []() { open_folder(g_dir + L"\\savedata"); }},
        {T(L"打开截图文件夹", L"Open the screenshots folder"), L"screenshot jietu f12", T(L"文件", L"Files"), []() { open_folder(g_dir + L"\\screenshots"); }},
        {T(L"打开游戏日志 sm2.log", L"Open the game log sm2.log"), L"log rizhi", T(L"文件", L"Files"),
         []() {
             std::wstring p = g_dir + L"\\sm2.log";
             if (!exists(p)) { toast(T(L"还没有 sm2.log（游戏运行后才有）", L"No sm2.log yet (made when the game runs)"), false); return; }
             if (!g_dry) ShellExecuteW(g_hwnd, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
             toast(T(L"已打开 sm2.log", L"Opened sm2.log"));
         }},
        {T(L"打开启动器所在文件夹", L"Open the launcher's folder"), L"folder dir wenjianjia", T(L"文件", L"Files"), []() { open_folder(g_dir); }},
        {T(L"备份存档", L"Back up saves"), L"backup save beifen cundang", T(L"文件", L"Files"), []() { backup_saves(); }},
        {T(L"检查更新", L"Check for updates"), L"update version gengxin", T(L"文件", L"Files"), []() { update_action(); }},
        {T(L"生成问题报告", L"Make a problem report"), L"report issue bug baogao wenti", T(L"文件", L"Files"), []() { make_report(); }},
        {T(L"还原默认设置", L"Restore default settings"), L"reset default huanyuan", T(L"设置", L"Settings"), []() { reset_defaults(); }},
        {T(L"退出启动器", L"Quit the launcher"), L"quit exit close tuichu", T(L"窗口", L"Window"), []() { if (g_hwnd) PostMessageW(g_hwnd, WM_CLOSE, 0, 0); }},
    };
}
std::vector<Cmd> filtered()
{
    std::vector<Cmd> all = commands(), out;
    std::wstring q = g_query;
    std::transform(q.begin(), q.end(), q.begin(), ::towlower);
    for (Cmd &c : all) {
        std::wstring hay = c.name + L" " + c.keys;
        std::transform(hay.begin(), hay.end(), hay.begin(), ::towlower);
        if (q.empty() || hay.find(q) != std::wstring::npos) out.push_back(c);
    }
    return out;
}
void open_palette()
{
    if (g_palette) return;
    g_palette = true;
    g_query.clear();
    g_pal_sel = 0;
}
void close_palette() { g_palette = false; }
void run_palette()
{
    std::vector<Cmd> f = filtered();
    if (f.empty()) return;
    Cmd c = f[std::clamp(g_pal_sel, 0, (int)f.size() - 1)];
    close_palette();
    c.run();
}

// ================================================================ launching
void launch()
{
    if (g_launch == 1 || g_launch == 2 || g_launch == 4) return;
    g_launch = 1;
    g_launch_t = g_time;
}

// called every frame: advance the start button's story
void launch_tick()
{
    double e = g_time - g_launch_t;
    if (g_launch == 1 && e > 0.75) {
        // checks done while the loader spun: start it or say why not
        g_launch_err.clear();
        if (!g_exe_ok) g_launch_err = T(L"找不到 sm2.exe", L"sm2.exe not found");
        else if (g_xbe == kXbeMissing) { g_launch_err = T(L"还没有游戏文件", L"No game files yet"); select_page(kFiles); setup_open(true); }
        else if (g_xbe == kXbeUnknown) g_launch_err = T(L"不支持的 default.xbe", L"Unsupported default.xbe");
        if (g_launch_err.empty() && !g_dry) {
            save_settings();
            std::wstring exe = g_dir + L"\\sm2.exe", cmd = L"\"" + exe + L"\"";
            STARTUPINFOW si = {sizeof si};
            PROCESS_INFORMATION pi = {};
            if (!CreateProcessW(exe.c_str(), &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, g_dir.c_str(), &si, &pi))
                g_launch_err = T(L"无法启动 sm2.exe", L"Can't start sm2.exe");
            else {
                CloseHandle(pi.hThread);
                g_game = pi.hProcess;
            }
        }
        g_launch = g_launch_err.empty() ? 2 : 3;
        g_launch_t = g_time;
        if (g_launch == 3) toast(g_launch_err, false);
    } else if (g_launch == 2 && e > 1.1) {
        if (g_set.close_after && !g_dry) {
            if (g_game) { CloseHandle(g_game); g_game = nullptr; }
            PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
            g_launch = 4;
        } else {
            g_launch = g_game ? 4 : 0;
            if (g_game && g_hwnd) ShowWindow(g_hwnd, SW_MINIMIZE);
        }
        g_launch_t = g_time;
    } else if (g_launch == 3 && e > 2.4) {
        g_launch = 0;
        g_launch_t = g_time;
    }
}

// ================================================================ controllers
struct XState {
    DWORD packet;
    WORD buttons;
    BYTE lt, rt;
    SHORT lx, ly, rx, ry;
};
typedef DWORD(WINAPI *PFN_XGet)(DWORD, XState *);
PFN_XGet g_xget;

uint16_t g_phys;          // every controller's buttons (XInput layout) + 0x0400 / 0x0800 = LT / RT pulled
int g_npad_x, g_npad_ps, g_npad_ps3, g_npad_ps4, g_npad_ps5, g_npad_sw, g_npad_other;

std::wstring pads_text()
{
    std::wstring t;
    auto add = [&](int n, const wchar_t *name) {
        if (!n) return;
        if (!t.empty()) t += L" · ";
        t += name;
        if (n > 1) t += L" ×" + std::to_wstring(n);
    };
    add(g_npad_x, L"Xbox");
    add(g_npad_ps5, L"PS5");
    add(g_npad_ps4, L"PS4");
    add(g_npad_ps3, L"PS3");
    add(g_npad_sw, L"Switch");
    add(g_npad_other, T(L"其他手柄", L"Other"));
    return t;
}

// all controllers merged: the buttons for the menus (the left stick also moves the focus)
WORD read_pads()
{
    static bool loaded;
    if (!loaded) {
        loaded = true;
        HMODULE m = LoadLibraryW(L"xinput1_4.dll");
        if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
        if (m) g_xget = (PFN_XGet)GetProcAddress(m, "XInputGetState");
    }
    uint16_t phys = 0;
    BYTE lt = 0, rt = 0;
    int lx = 0, ly = 0, nx = 0;
    static ULONGLONG absent[4];
    ULONGLONG now = GetTickCount64();
    auto stick = [&](int x, int y) {
        if (std::abs(x) + std::abs(y) > std::abs(lx) + std::abs(ly)) { lx = x; ly = y; }
    };
    for (DWORD i = 0; g_xget && i < 4; i++) {
        if (absent[i] && now - absent[i] < 1500) continue;
        XState s = {};
        if (g_xget(i, &s) != ERROR_SUCCESS) { absent[i] = now; continue; }
        absent[i] = 0;
        nx++;
        phys |= s.buttons & 0xF3FF;
        lt = std::max(lt, s.lt);
        rt = std::max(rt, s.rt);
        stick(s.lx, s.ly);
    }
    gamepads::State ps[4];
    int nps = gamepads::poll(ps, 4), n3 = 0, n4 = 0, n5 = 0, nsw = 0, nother = 0;
    for (int i = 0; i < nps; i++) {
        switch (ps[i].kind) {
        case gamepads::kPS3: n3++; break;
        case gamepads::kPS4: n4++; break;
        case gamepads::kPS5: n5++; break;
        case gamepads::kNintendo: nsw++; break;
        default: nother++; break;
        }
        phys |= ps[i].buttons;
        lt = std::max(lt, ps[i].lt);
        rt = std::max(rt, ps[i].rt);
        stick(ps[i].lx, ps[i].ly);
    }
    if (lt > 30) phys |= 0x0400;
    if (rt > 30) phys |= 0x0800;
    g_phys = phys;
    g_npad_x = nx;
    g_npad_ps = nps;
    g_npad_ps3 = n3;
    g_npad_ps4 = n4;
    g_npad_ps5 = n5;
    g_npad_sw = nsw;
    g_npad_other = nother;
    g_pads = nx + nps;
    WORD b = phys & 0xF3FF;
    if (ly > 16000) b |= 0x0001;
    if (ly < -16000) b |= 0x0002;
    if (lx < -16000) b |= 0x0004;
    if (lx > 16000) b |= 0x0008;
    return b;
}

// ================================================================ navigation
std::vector<Row> g_rows; // the current page, rebuilt every frame (cheap; values change)

void adjust(Row &r, int d)
{
    if (!r.ready || r.locked) return;
    if (r.kind == kSeg) {
        int i = std::clamp(r.get() + d, 0, (int)r.opts.size() - 1);
        if (i != r.get()) r.set(i);
    } else if (r.kind == kToggle) {
        if ((d > 0) != (r.get() != 0)) r.set(d > 0 ? 1 : 0);
    } else if (r.kind == kSlider) {
        float f = r.frac();
        float st = r.stops > 1 ? 1.0f / (r.stops - 1) : r.step_frac;
        r.set_frac(std::clamp(f + d * st, 0.0f, 1.0f));
    }
}
void activate(Row &r)
{
    if (!r.ready || r.locked) return;
    if (r.kind == kToggle) r.set(r.get() ? 0 : 1);
    else if (r.kind == kSeg) r.set((r.get() + 1) % (int)r.opts.size());
    else if (r.kind == kAction && r.act) r.act();
}

void nav(int dy, int dx, bool enter)
{
    g_keyboard = true;
    int n = (int)g_rows.size();
    if (dy) g_focus = std::clamp(g_focus + dy, 0, n);
    if (g_focus < n) {
        if (dx) adjust(g_rows[g_focus], dx);
        if (enter) activate(g_rows[g_focus]);
    } else if (enter) launch();
}

void pad_poll()
{
    static WORD prev;
    static ULONGLONG repeat_at;
    WORD b = read_pads();
    if (g_padp_open && padp_poll_capture()) { prev = b; return; } // a controller panel slot waits: its button
    ULONGLONG now = GetTickCount64();
    WORD down = b & ~prev;
    if ((b & 0x000F) && (b & 0x000F) == (prev & 0x000F) && now >= repeat_at) {
        down |= b & 0x000F;
        repeat_at = now + 90;
    } else if (down & 0x000F) repeat_at = now + 380;
    prev = b;
    if (!down) return;
    if (g_padp_open && !g_palette) { // the controller panel: d-pad moves, A picks a slot (then press a button), B closes
        if (down & 0x0001) padp_on_key(VK_UP);
        if (down & 0x0002) padp_on_key(VK_DOWN);
        if (down & 0x0004) padp_on_key(VK_LEFT);
        if (down & 0x0008) padp_on_key(VK_RIGHT);
        if (down & 0x1000) padp_on_key(VK_RETURN);
        if (down & 0x2000) padp_on_key(VK_ESCAPE);
        g_keyboard = true;
        return;
    }
    if (g_setup_open && !g_palette) { // the setup panel: B closes it (or cancels its job)
        if (down & 0x2000) setup_on_key(VK_ESCAPE);
        return;
    }
    if (g_keys_open && !g_palette) { // the key panel: d-pad moves, A picks a slot (then press a key), B closes
        if (down & 0x0001) keys_on_key(VK_UP);
        if (down & 0x0002) keys_on_key(VK_DOWN);
        if (down & 0x0004) keys_on_key(VK_LEFT);
        if (down & 0x0008) keys_on_key(VK_RIGHT);
        if (down & 0x1000) keys_on_key(VK_RETURN);
        if (down & 0x2000) keys_on_key(VK_ESCAPE);
        g_keyboard = true;
        return;
    }
    if (g_palette) {
        std::vector<Cmd> f = filtered();
        if (down & 0x0001) g_pal_sel = std::max(0, g_pal_sel - 1);
        if (down & 0x0002) g_pal_sel = std::min((int)f.size() - 1, g_pal_sel + 1);
        if (down & 0x1000) run_palette();
        if (down & 0x2000) close_palette();
        return;
    }
    if (down & 0x0001) nav(-1, 0, false);
    if (down & 0x0002) nav(1, 0, false);
    if (down & 0x0004) nav(0, -1, false);
    if (down & 0x0008) nav(0, 1, false);
    if (down & 0x1000) nav(0, 0, true);                    // A
    if (down & 0x0100) { g_keyboard = true; select_page(g_page - 1); } // LB
    if (down & 0x0200) { g_keyboard = true; select_page(g_page + 1); } // RB
    if (down & 0x0010) launch();                           // START
    if (down & 0x0020) open_palette();                     // BACK
    if (down & 0x8000) set_theme(!g_set.light);            // Y
    if (down & 0x2000) { g_keyboard = true; g_focus = (int)g_rows.size(); } // B: to the start button
}

// ================================================================ hit areas (filled while painting)
struct Hit {
    D2D1_RECT_F r;
    int kind; // 1 tab, 2 row, 3 seg option, 4 slider track, 5 start, 6 close, 7 minimise, 8 theme, 9 island, 10 palette item,
              // 11 the spider on the cover
    int a, b;
};
std::vector<Hit> g_hits;
bool g_nohit = false; // drawing something that must not take clicks (a leaving page, the old theme)
void hit(D2D1_RECT_F r, int kind, int a = 0, int b = 0)
{
    if (!g_nohit) g_hits.push_back({r, kind, a, b});
}
Hit *hit_at(float x, float y)
{
    for (auto it = g_hits.rbegin(); it != g_hits.rend(); ++it)
        if (x >= it->r.left && x < it->r.right && y >= it->r.top && y < it->r.bottom) return &*it;
    return nullptr;
}
bool inside(D2D1_RECT_F r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }

// ================================================================ painting
// A web spun from the top right corner, red (the cover's backdrop; drawn over its dark fill).
void paint_web(float px, float py)
{
    float ox = CW * 0.92f + px, oy = H * 0.18f + py;
    D2D1_COLOR_F red = rgba(170, 22, 26, 0.75f);
    const int spokes = 13;
    float ang[spokes];
    for (int i = 0; i < spokes; i++) ang[i] = 1.45f + i * 0.21f + 0.05f * std::sin(i * 2.3f);
    for (int i = 0; i < spokes; i++) line(ox, oy, ox + std::cos(ang[i]) * 900, oy + std::sin(ang[i]) * 900, alpha(red, 0.55f), 1.2f);
    for (int k = 1; k < 18; k++) {
        float r0 = 26.0f * k * (1 + k * 0.08f);
        for (int i = 0; i + 1 < spokes; i++) {
            float a0 = ang[i], a1 = ang[i + 1], sag = 0.86f;
            D2D1_POINT_2F p0 = D2D1::Point2F(ox + std::cos(a0) * r0, oy + std::sin(a0) * r0);
            D2D1_POINT_2F p1 = D2D1::Point2F(ox + std::cos(a1) * r0, oy + std::sin(a1) * r0);
            D2D1_POINT_2F m = D2D1::Point2F(ox + std::cos((a0 + a1) / 2) * r0 * sag, oy + std::sin((a0 + a1) / 2) * r0 * sag);
            ID2D1PathGeometry *g = nullptr;
            g_d2d->CreatePathGeometry(&g);
            ID2D1GeometrySink *s = nullptr;
            g->Open(&s);
            s->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
            s->AddQuadraticBezier(D2D1::QuadraticBezierSegment(m, p1));
            s->EndFigure(D2D1_FIGURE_END_OPEN);
            s->Close();
            s->Release();
            brush(alpha(red, 0.9f - k * 0.03f));
            g_rt->DrawGeometry(g, g_brush, 1.1f, g_round);
            g->Release();
        }
    }
}

void vgrad(D2D1_RECT_F r, D2D1_COLOR_F a, D2D1_COLOR_F b)
{
    D2D1_GRADIENT_STOP st[2] = {{0, a}, {1, b}};
    st[0].color.a *= g_alpha;
    st[1].color.a *= g_alpha;
    ID2D1GradientStopCollection *sc = nullptr;
    g_rt->CreateGradientStopCollection(st, 2, &sc);
    ID2D1LinearGradientBrush *lb = nullptr;
    if (sc) g_rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.left, r.bottom)), sc, &lb);
    if (lb) g_rt->FillRectangle(r, lb);
    release(lb);
    release(sc);
}

void paint_chip(Chip &c, float x, float y, float h)
{
    IDWriteTextFormat *f = fmt(11.5f, 600, kNum);
    float tw = text_w(c.text, f) + 18;
    if (c.w->x == 0) c.w->snap(tw);
    c.w->to(tw);
    float w = c.w->x;
    fill_rr(rect(x, y, w, h), 6, rgba(12, 12, 14, 0.66f));
    stroke_rr(rect(x, y, w, h), 6, rgba(255, 255, 255, 0.16f));
    g_rt->PushAxisAlignedClip(rect(x, y, w, h), D2D1_ANTIALIAS_MODE_ALIASED);
    float e = settle((float)(g_time - c.changed), 20);
    if (e < 1 && !c.prev.empty()) text_fx(c.prev, rect(x, y, w, h), f, rgba(255, 255, 255, 0.9f), 1, 1 - e, e, -6 * e);
    text_fx(c.text, rect(x, y, w, h), f, rgba(255, 255, 255, 0.9f), 1, e, 1 - e, 6 * (1 - e));
    g_rt->PopAxisAlignedClip();
}

void set_chip(Chip &c, const std::wstring &t)
{
    if (c.text == t) return;
    if (!c.text.empty()) { c.prev = c.text; c.changed = g_time; }
    c.text = t;
}

#include "cover_spider.inc"

void paint_cover()
{
    float t = (float)(g_time - g_start_t);
    float px = g_par_x->x, py = g_par_y->x;
    g_rt->PushAxisAlignedClip(rect(0, 0, CW, H), D2D1_ANTIALIAS_MODE_ALIASED);
    paint_cover_scene(px, py);
    vgrad(rect(0, 0, CW, 110), rgba(10, 10, 12, 0.5f), rgba(10, 10, 12, 0));
    vgrad(rect(0, H * 0.6f, CW, H * 0.4f), rgba(10, 10, 12, 0), rgba(10, 10, 12, 0.9f));
    // the title under the spider (no input), then one line under it
    const float base = 462;
    paint_title(base);
    paint_spider(std::clamp((t - kDropT0) * 5, 0.0f, 1.0f)); // in front of the title when pulled down over it
    float sub = settle(t - kTitleT0 - 0.55f, 11);
    text_fx(T(L"蜘蛛侠 2  ·  Xbox 世界版  ·  PC 原生移植", L"Spider-Man 2  ·  Xbox World version  ·  native PC port"), rect(16, base + 16, CW - 32, 20), fmt(12.5f), rgba(255, 255, 255, 0.7f), 1,
            sub, 1 - sub, 6 * (1 - sub));
    // chips: what this start will look like (centred along the bottom)
    set_chip(g_chips[0], g_set.fps60 && kReadyFps60 ? L"60 FPS" : L"30 FPS");
    set_chip(g_chips[1], g_set.widescreen && kReadyWidescreen ? L"16:9" : L"4:3");
    {
        std::vector<OutStop> st = out_stops();
        const OutStop &o = st[out_index(st)];
        set_chip(g_chips[2], (g_set.fullscreen ? T(L"全屏 ", L"Fullscreen ") : T(L"窗口 ", L"Window ")) + wxh(o.w, o.h));
    }
    set_chip(g_chips[3], g_set.game_language == "zh-Hans" && kReadyLanguage ? L"简体中文" : L"English");
    float total = 0;
    for (int i = 0; i < 4; i++) total += (g_chips[i].w->x > 0 ? g_chips[i].w->x : text_w(g_chips[i].text, fmt(11.5f, 600, kNum)) + 18) + (i ? 6 : 0);
    float cx = (CW - total) / 2;
    for (int i = 0; i < 4; i++) {
        float e = settle(t - kTitleT0 - 0.75f - i * 0.06f, 14);
        float sa2 = g_alpha;
        g_alpha *= e;
        paint_chip(g_chips[i], cx, H - 62 + (1 - e) * 10, 24);
        g_alpha = sa2;
        cx += g_chips[i].w->x + 6;
    }
    text(L"WebBug2 v" SM2_VERSION_W, rect(26, 22, 200, 16), fmt(11, 400, kNum), rgba(255, 255, 255, 0.5f * settle(t, 6)));
    g_rt->PopAxisAlignedClip();
}

// ---------------------------------------------------------------- the status pill (compact / toast / palette)
void paint_island()
{
    bool toasting = g_time < g_toast_until && !g_palette;
    std::wstring compact;
    D2D1_COLOR_F dot;
    switch ((int)g_xbe) {
    case kXbeOk: compact = T(L"World 版 default.xbe · 已校验", L"World default.xbe · verified"); dot = kGreen; break;
    case kXbeChecking: compact = T(L"正在校验 default.xbe…", L"Checking default.xbe…"); dot = rgba(214, 160, 40); break;
    case kXbeUnknown: compact = T(L"default.xbe 不是支持的版本", L"default.xbe is not a supported version"); dot = kAccent; break;
    default: compact = T(L"找不到游戏文件（文件 › 游戏文件）", L"No game files (Files › Game files)"); dot = kAccent; break;
    }
    if (!g_exe_ok) { compact = T(L"找不到 sm2.exe / sm2rt.dll", L"sm2.exe / sm2rt.dll not found"); dot = kAccent; }
    IDWriteTextFormat *f = fmt(12, 600);
    float cw = 26 + text_w(compact, f) + 12 + 46;
    float tw = 40 + text_w(g_toast_text, f) + 20;
    static std::vector<Cmd> cmds; // kept while the palette closes
    if (g_palette) cmds = filtered();
    float ph = 50 + 36.0f * std::max<size_t>(1, cmds.size()) + 10;
    g_isl_w->to(g_palette ? 452 : toasting ? tw : cw);
    g_isl_h->to(g_palette ? ph : 34);
    g_isl_r->to(g_palette ? 14.0f : 17.0f);
    g_isl_p->to(g_palette ? 1.0f : 0.0f);
    g_isl_toast->to(toasting ? 1.0f : 0.0f);
    float x = X0, y = 18, w = g_isl_w->x, h = g_isl_h->x, r = g_isl_r->x;
    D2D1_RECT_F box = rect(x, y, w, h);
    g_hover_isl->to(!g_palette && inside(box, g_mx, g_my) ? 1.0f : 0.0f);
    fill_rr(box, r, mix(C.surface, C.surface2, 0.7f * g_hover_isl->x));
    stroke_rr(box, r, C.hair_s);
    if (!g_palette) hit(box, 9);
    g_rt->PushAxisAlignedClip(box, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    float p = g_isl_p->x, tt = g_isl_toast->x;
    float ca = std::max(0.0f, 1 - p * 2.4f) * (1 - tt), ta = std::max(0.0f, 1 - p * 2.4f) * tt;
    // compact
    if (ca > 0.003f) {
        circle(x + 17, y + 17, 3.6f, alpha(dot, ca));
        text_fx(compact, rect(x + 28, y, w - 28 - 52, 34), f, C.fg, 0, ca, 1 - ca);
        D2D1_RECT_F kb = rect(x + w - 50, y + 8, 40, 18);
        fill_rr(kb, 5, alpha(C.surface2, ca));
        stroke_rr(kb, 5, alpha(C.hair, ca));
        text(L"Ctrl K", kb, fmt(10, 700, kNum), alpha(C.muted, ca), 1);
    }
    // toast
    if (ta > 0.003f) {
        D2D1_COLOR_F ic = g_toast_good ? kGreen : kAccent;
        if (g_toast_good) icon_check(x + 19, y + 17, 11, alpha(ic, ta), settle((float)(g_time - (g_toast_until - 1.9)) - 0.05f, 12));
        else { line(x + 19, y + 11, x + 19, y + 19, alpha(ic, ta), 2); circle(x + 19, y + 23, 1.3f, alpha(ic, ta)); }
        text_fx(g_toast_text, rect(x + 34, y, w - 40, 34), f, C.fg, 0, ta, 1 - ta);
    }
    // palette
    float ma = std::max(0.0f, (p - 0.45f) / 0.55f);
    if (ma > 0.003f) {
        float sa = g_alpha;
        g_alpha *= ma;
        icon_search(x + 22, y + 24, 13, C.muted);
        bool caret = std::fmod(g_time, 1.0) < 0.55;
        std::wstring q = g_query.empty() ? T(L"输入指令筛选…（start / 全屏 / theme / log）", L"Type to filter… (start / fullscreen / theme / log)") : g_query;
        text(q, rect(x + 38, y + 6, w - 100, 36), fmt(13), g_query.empty() ? C.muted : C.fg);
        if (caret) {
            float cxp = x + 38 + text_w(g_query, fmt(13)) + 1;
            line(cxp, y + 16, cxp, y + 32, C.fg, 1.2f);
        }
        D2D1_RECT_F esc = rect(x + w - 50, y + 15, 36, 18);
        fill_rr(esc, 5, C.surface2);
        text(L"Esc", esc, fmt(10, 700, kNum), C.muted, 1);
        line(x + 12, y + 48, x + w - 12, y + 48, C.hair, 1);
        if (cmds.empty()) text(T(L"没有符合的指令", L"No matching command"), rect(x + 22, y + 56, w - 44, 32), fmt(12.5f), C.muted);
        for (int i = 0; i < (int)cmds.size(); i++) {
            float iy = y + 54 + i * 36;
            D2D1_RECT_F ir = rect(x + 8, iy, w - 16, 32);
            if (i == g_pal_sel) fill_rr(ir, 8, C.surface2);
            text(cmds[i].name, rect(ir.left + 14, iy, w - 120, 32), fmt(12.5f, i == g_pal_sel ? 600 : 400), C.fg);
            text(cmds[i].group, rect(ir.right - 90, iy, 76, 32), fmt(11), C.muted, 2);
            hit(ir, 10, i);
        }
        g_alpha = sa;
    }
    g_rt->PopAxisAlignedClip();
}

// ---------------------------------------------------------------- window buttons
void paint_window_buttons()
{
    float y = 18, s = 34;
    float xc = X1 - s, xm = xc - s - 6, xt = xm - s - 14;
    struct B {
        float x;
        int kind;
        Spring *h;
    } bs[3] = {{xt, 8, g_hover_theme}, {xm, 7, g_hover_min}, {xc, 6, g_hover_close}};
    for (B &b : bs) {
        bool hv = inside(rect(b.x, y, s, s), g_mx, g_my);
        b.h->to(hv ? 1.0f : 0.0f);
        D2D1_RECT_F r = rect(b.x, y, s, s);
        D2D1_COLOR_F bg = b.kind == 6 ? alpha(kAccent, b.h->x) : alpha(C.surface2, b.h->x);
        fill_rr(r, 9, bg);
        if (b.kind == 8) stroke_rr(r, 9, C.hair);
        D2D1_COLOR_F ic = b.kind == 6 ? mix(C.muted, kWhite, b.h->x) : mix(C.muted, C.fg, b.h->x);
        float cx = b.x + s / 2, cy = y + s / 2;
        if (b.kind == 6) icon_x(cx, cy, 10, ic);
        else if (b.kind == 7) line(cx - 5, cy, cx + 5, cy, ic, kStroke);
        else {
            g_rt->PushAxisAlignedClip(D2D1::RectF(r.left + 1, r.top + 1, r.right - 1, r.bottom - 1), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            icon_theme(cx, cy, 20, g_tt, ic, mix(C.bg, C.surface2, b.h->x));
            g_rt->PopAxisAlignedClip();
        }
        hit(r, b.kind);
    }
}

// ---------------------------------------------------------------- tabs
void paint_tabs()
{
    D2D1_RECT_F box = rect(X0, TAB_Y, X1 - X0, TAB_H);
    fill_rr(box, 11, C.surface2);
    stroke_rr(box, 11, C.hair);
    float tw = (X1 - X0 - 8) / (float)kPageCount;
    g_tabs.aim(X0 + 4 + g_page * tw, X0 + 4 + (g_page + 1) * tw);
    float l = g_tabs.l->x, r = g_tabs.r->x;
    D2D1_RECT_F ind = D2D1::RectF(l, TAB_Y + 4, std::max(l + 8, r), TAB_Y + TAB_H - 4);
    fill_rr(ind, 8, C.tab_ind);
    stroke_rr(ind, 8, alpha(C.hair_s, 1 - g_tt));
    for (int i = 0; i < kPageCount; i++) {
        float x0 = X0 + 4 + i * tw, x1 = x0 + tw;
        float cover = std::clamp((std::min(x1, r) - std::max(x0, l)) / tw, 0.0f, 1.0f);
        D2D1_COLOR_F c = mix(C.muted, C.tab_text_on, cover);
        if (inside(rect(x0, TAB_Y, tw, TAB_H), g_mx, g_my) && i != g_page) c = mix(c, C.fg, 0.5f);
        text(kPageNames[i][g_ui_en ? 1 : 0], rect(x0, TAB_Y, tw, TAB_H), fmt(13, cover > 0.5f ? 700 : 500), c, 1);
        hit(rect(x0, TAB_Y, tw, TAB_H), 1, i);
    }
}

// ---------------------------------------------------------------- rows
D2D1_RECT_F row_rect(int i, int page = g_page, size_t row_count = 0)
{
    // a page whose rows do not fit at the full height (the system page) shares the space above the footer; below
    // 45 DIPs sliders go on one line (paint_slider)
    float count = (float)std::max<size_t>(1, row_count ? row_count : g_rows.size());
    float avail = FOOT_Y - 12 - ROW_Y;
    float gap = ROW_GAP, h = ROW_H;
    if (count * (ROW_H + ROW_GAP) - ROW_GAP > avail) {
        gap = 4.0f;
        h = std::min(46.0f, std::floor((avail - (count - 1) * gap) / count));
    }
    return rect(X0, ROW_Y + i * (h + gap), X1 - X0, h);
}

void paint_seg(Row &r, RowAnim &a, D2D1_RECT_F rr, bool live)
{
    IDWriteTextFormat *f = fmt(12, 700);
    float pad = 14, h = 30;
    std::vector<float> ws;
    float total = 4;
    for (auto &o : r.opts) {
        float w = std::max(40.0f, text_w(o, f) + pad * 2);
        ws.push_back(w);
        total += w;
    }
    float x = rr.right - 12 - total, y = (rr.top + rr.bottom - h) / 2;
    D2D1_RECT_F box = rect(x, y, total, h);
    fill_rr(box, 9, C.surface2);
    stroke_rr(box, 9, C.hair);
    int sel = r.get();
    float ox = x + 2;
    std::vector<float> xs;
    for (float w : ws) { xs.push_back(ox); ox += w; }
    a.liq.aim(xs[sel], xs[sel] + ws[sel]);
    float l = a.liq.l->x, rgt = a.liq.r->x;
    D2D1_COLOR_F ind = live ? kAccent : mix(C.muted, C.surface2, 0.35f);
    fill_rr(D2D1::RectF(l, y + 2, std::max(l + 8, rgt), y + h - 2), 7, ind);
    for (size_t i = 0; i < ws.size(); i++) {
        float cover = std::clamp((std::min(xs[i] + ws[i], rgt) - std::max(xs[i], l)) / ws[i], 0.0f, 1.0f);
        D2D1_COLOR_F c = mix(C.muted, kWhite, cover);
        text(r.opts[i], rect(xs[i], y, ws[i], h), f, c, 1);
        if (live) hit(rect(xs[i], y, ws[i], h), 3, r.id, (int)i);
    }
}

void paint_toggle(Row &r, RowAnim &a, D2D1_RECT_F rr, bool live)
{
    float w = 46, h = 26, x = rr.right - 12 - w, y = (rr.top + rr.bottom - h) / 2;
    bool on = r.get() != 0;
    // knob edges (relative to the track): leading edge first
    float nl = on ? w - 2 - 20 : 2, nr = on ? w - 2 : 22;
    if (!a.liq.init) { a.liq.l->snap(nl); a.liq.r->snap(nr); a.liq.init = true; a.on->snap(on ? 1.0f : 0.0f); }
    if (std::fabs(nl - a.liq.l->t) > 0.01f) {
        a.liq.l->w = on ? 14.0f : 29.0f;
        a.liq.r->w = on ? 29.0f : 14.0f;
        a.liq.l->to(nl);
        a.liq.r->to(nr);
    }
    a.on->to(on ? 1.0f : 0.0f);
    D2D1_COLOR_F onc = live ? kAccent : mix(C.muted, C.toggle_off, 0.3f);
    D2D1_RECT_F track = rect(x, y, w, h);
    fill_rr(track, h / 2, mix(C.toggle_off, onc, a.on->x));
    float l = a.liq.l->x, rgt = a.liq.r->x;
    D2D1_RECT_F knob = D2D1::RectF(x + l, y + 3, x + std::max(l + 14, rgt), y + h - 3);
    fill_rr(knob, 10, C.knob);
}

void paint_slider(Row &r, RowAnim &a, D2D1_RECT_F rr, bool live, bool held)
{
    // Full-height row: label and value on the first line, the track below. A short row (the controls page shares
    // its height among many rows) has no room below the label: label, track and value go on one line.
    const bool one_line = rr.bottom - rr.top < 45;
    float tx = rr.left + 16, tw = rr.right - 16 - tx, ty = rr.top + 36;
    if (one_line) {
        tx = std::max(rr.left + 200, rr.left + 16 + text_w(r.label, fmt(13.5f, 600)) + 24);
        tw = rr.right - 136 - tx;
        ty = (rr.top + rr.bottom) * 0.5f;
    }
    float f = r.frac();
    if (!a.init) { a.disp->snap(f); a.init = true; }
    if (held) {
        // direct manipulation: the pointer is the value; past an end the track stretches (rubber band)
        float raw = (g_mx - tx) / tw;
        float c = std::clamp(raw, 0.0f, 1.0f);
        a.disp->snap(c);
        float over = raw - c;
        float s = (over > 0 ? 1 : -1) * (1 - std::exp(-std::fabs(over) * 4.0f));
        a.stretch->snap(over == 0 ? 0 : s);
    } else {
        a.disp->to(f);
        a.stretch->to(0);
    }
    bool hv = live && inside(rr, g_mx, g_my);
    a.grab->to(held ? 1.0f : hv ? 0.45f : 0.0f);
    float d = std::clamp(a.disp->x, 0.0f, 1.0f), st = a.stretch->x;
    // the stretched track: grows toward the side being pulled, thins a little
    float grow = std::fabs(st) * 26, thin = 1 - std::fabs(st) * 0.45f;
    float l = tx - (st < 0 ? grow : 0), rgt = tx + tw + (st > 0 ? grow : 0);
    float th = 6 * thin;
    D2D1_RECT_F track = D2D1::RectF(l, ty - th / 2, rgt, ty + th / 2);
    fill_rr(track, th / 2, C.surface2);
    stroke_rr(track, th / 2, C.hair);
    float kx = l + (rgt - l) * d;
    D2D1_COLOR_F fc = live ? kAccent : C.muted;
    fill_rr(D2D1::RectF(l, ty - th / 2, std::max(l + th, kx), ty + th / 2), th / 2, fc);
    // stops: small dots; the one under the knob grows
    if (r.stops > 1 && r.stops <= 12)
        for (int i = 0; i < r.stops; i++) {
            float sf = i / (float)(r.stops - 1), sx = l + (rgt - l) * sf;
            float nearness = std::max(0.0f, 1 - std::fabs(sf - d) / (1.4f / (r.stops - 1)));
            D2D1_COLOR_F dc = sf <= d ? alpha(kWhite, 0.85f) : alpha(C.muted, 0.7f);
            if (!live) dc = alpha(C.muted, 0.5f);
            circle(sx, ty, 1.4f + nearness * 0.8f, dc);
        }
    float kr = 8 + a.grab->x * 2.5f;
    circle(kx, ty, kr, C.knob);
    ring(kx, ty, kr, alpha(C.fg, 0.18f), 1);
    if (live) {
        // one line: only around the track, so a click on the label does not jump the value to an end
        hit(one_line ? D2D1::RectF(tx - 14, rr.top, tx + tw + 14, rr.bottom) : D2D1::RectF(rr.left, rr.top + 22, rr.right, rr.bottom),
            4, r.id);
    }
    // value text: right of the label (one line: right of the track); a discrete slider shows the stop under the knob
    std::wstring val = r.show(r.stops > 1 ? d : (held ? d : f));
    text(val, one_line ? D2D1::RectF(rr.right - 124, rr.top, rr.right - 16, rr.bottom)
                       : D2D1::RectF(rr.left + 160, rr.top + 4, rr.right - 16, rr.top + 26),
         fmt(12.5f, 600, kNum), held ? C.fg : mix(C.fg, C.muted, 0.15f), 2);
}

void paint_row(Row &r, int i, float enter, bool leaving = false, size_t row_count = 0)
{
    RowAnim &a = ra(r.id);
    D2D1_RECT_F rr = row_rect(i, leaving ? g_prev_page : g_page, row_count);
    float dy = leaving ? -(1 - enter) * 8 : (1 - enter) * 10;
    rr.top += dy;
    rr.bottom += dy;
    bool live = r.ready && !r.locked;
    a.dim->to(live ? 1.0f : 0.0f);
    bool held = g_drag == r.id;
    bool hv = !leaving && inside(rr, g_mx, g_my) && !g_palette;
    if (!leaving) {
        a.hover->to(hv || held ? 1.0f : 0.0f);
        a.press->to(hv && g_down && live && g_drag < 0 && r.kind != kSlider ? 1.0f : 0.0f);
    }
    float pr = a.press->x;
    rr = D2D1::RectF(rr.left + pr * 2, rr.top + pr * 1, rr.right - pr * 2, rr.bottom - pr * 1);
    bool nohit = g_nohit;
    if (leaving) g_nohit = true;
    float sa = g_alpha;
    g_alpha *= enter;
    D2D1_COLOR_F bg = mix(C.surface, mix(C.surface, C.surface2, 0.55f), a.hover->x * (live ? 1.0f : 0.4f));
    fill_rr(rr, 12, bg);
    stroke_rr(rr, 12, C.hair);
    hit(rr, 2, i);
    float content = 0.42f + 0.58f * a.dim->x;
    float sa2 = g_alpha;
    g_alpha *= content;
    // label, chip, sub
    IDWriteTextFormat *lf = fmt(13.5f, 600);
    bool slider = r.kind == kSlider;
    bool compact = rr.bottom - rr.top < 45;
    // Too short for two lines (the controls page with 11 rows): the label only; the footer still shows the hint.
    bool one_line = compact && rr.bottom - rr.top < 40;
    float ly = rr.top + (slider ? 4 : 6);
    if (compact) ly = slider || r.sub.empty() || one_line ? (rr.top + rr.bottom) * 0.5f - 11 : rr.top + 2;
    else if (!slider && r.sub.empty()) ly = (rr.top + rr.bottom) * 0.5f - 11;
    text(r.label, D2D1::RectF(rr.left + 16, ly, rr.right - 200, ly + 22), lf, C.fg);
    float lw = text_w(r.label, lf);
    if (!r.chip.empty()) {
        IDWriteTextFormat *cf = fmt(10.5f, 600);
        float cw = text_w(r.chip, cf) + 14;
        D2D1_RECT_F c = rect(rr.left + 16 + lw + 8, ly + 3, cw, 17);
        g_alpha = sa2; // the chip stays readable
        fill_rr(c, 8.5f, C.chip);
        stroke_rr(c, 8.5f, C.hair_s);
        text(r.chip, c, cf, C.muted, 1);
        g_alpha = sa2 * content;
    }
    if (!slider && !r.sub.empty() && !one_line) {
        float y = compact ? rr.bottom - 20 : rr.top + 27;
        text(r.sub, D2D1::RectF(rr.left + 16, y, rr.right - 220, y + 18), fmt(11.5f), C.muted);
    }
    switch (r.kind) {
    case kSeg: paint_seg(r, a, rr, live); break;
    case kToggle: paint_toggle(r, a, rr, live); break;
    case kSlider: paint_slider(r, a, rr, live, held); break;
    case kAction: {
        bool confirm = r.id == 34 && g_time < a.confirm_until;
        a.nudge->to(hv && live ? 1.0f : 0.0f);
        if (confirm) {
            IDWriteTextFormat *cf = fmt(12, 700);
            std::wstring t = T(L"再按一次确认", L"Press again to confirm");
            float w = text_w(t, cf) + 26;
            D2D1_RECT_F b = rect(rr.right - 12 - w, rr.top + 11, w, 28);
            fill_rr(b, 8, kAccent);
            text(t, b, cf, kWhite, 1);
        } else icon_chevron(rr.right - 26 + a.nudge->x * 4, (rr.top + rr.bottom) / 2, 12, mix(C.muted, C.fg, a.nudge->x));
        break;
    }
    case kInfo: {
        std::wstring t = r.info();
        IDWriteTextFormat *f = fmt(12.5f, 600);
        float w = text_w(t, f);
        text(t, D2D1::RectF(rr.right - 16 - w, rr.top, rr.right - 16, rr.bottom), f, C.fg, 2);
        circle(rr.right - 16 - w - 10, (rr.top + rr.bottom) / 2, 3.6f, g_pads ? kGreen : C.muted);
        break;
    }
    }
    g_alpha = sa;
    g_nohit = nohit;
}

#include "keys_panel.inc"
#include "pad_panel.inc"
#include "setup_panel.inc"
#include "files_tools.inc"

void paint_rows()
{
    g_keys_p->to(g_keys_open ? 1.0f : 0.0f);
    g_padp_p->to(g_padp_open ? 1.0f : 0.0f);
    g_setup_p->to(g_setup_open ? 1.0f : 0.0f);
    float kp = g_keys_p->x, pp = g_padp_p->x, sp = g_setup_p->x;
    float sa_rows = g_alpha;
    bool nohit_rows = g_nohit;
    g_alpha *= 1 - std::max({kp, pp, sp});
    if (g_keys_open || g_padp_open || g_setup_open) g_nohit = true;
    double e = g_time - g_page_t;
    // the old page leaves first (fade and smear), then the new rows come in one after another
    if (g_prev_page >= 0 && e < 0.16) {
        std::vector<Row> old = make_rows(g_prev_page);
        float out = (float)(1 - e / 0.16);
        for (int i = 0; i < (int)old.size(); i++) paint_row(old[i], i, out * out, true, old.size());
    }
    float intro = (float)(g_time - g_start_t);
    for (int i = 0; i < (int)g_rows.size(); i++) {
        float t1 = (float)(e - 0.12 - i * 0.028), t2 = intro - 0.15f - i * 0.035f;
        float enter = std::min(settle(t1, 18), settle(t2, 14));
        if (g_prev_page < 0) enter = settle(t2, 14);
        paint_row(g_rows[i], i, enter);
    }
    g_alpha = sa_rows;
    g_nohit = nohit_rows;
    paint_keys(kp);
    paint_padmap(pp);
    paint_setup(sp);
}

// ---------------------------------------------------------------- footer and the start button
void paint_footer()
{
    line(X0, FOOT_Y, X1, FOOT_Y, C.hair, 1);
    // the focused (or hovered) row's description
    std::wstring hint;
    int hi = -1;
    if (!g_keyboard) {
        for (int i = 0; i < (int)g_rows.size(); i++)
            if (inside(row_rect(i), g_mx, g_my)) hi = i;
    } else if (g_focus < (int)g_rows.size()) hi = g_focus;
    if (hi >= 0) {
        hint = g_rows[hi].hint;
        if (!g_rows[hi].ready) hint = g_rows[hi].chip + T(L"：", L": ") + hint;
        else if (g_rows[hi].locked) hint = T(L"全屏选了较低的显示模式时，游戏按显示模式的高度渲染。", L"With a lower fullscreen display mode, the game renders at that mode's height.");
    } else hint = T(L"Tab 切换页面 · ↑↓ 选择 · ←→ 调整 · Enter 开始游戏 · Ctrl+K 快捷指令", L"Tab: next page · ↑↓: select · ←→: adjust · Enter: start · Ctrl+K: commands");
    if (g_keys_open) hint = keys_hint();
    if (g_padp_open) hint = padp_hint();
    if (g_setup_open) hint = setup_hint();
    static std::wstring last;
    static double hint_t = -10;
    static std::wstring prev;
    if (hint != last) { prev = last; last = hint; hint_t = g_time; }
    float he = settle((float)(g_time - hint_t), 22);
    D2D1_RECT_F hr = D2D1::RectF(X0, FOOT_Y + 12, X1 - 230, FOOT_Y + 52);
    if (he < 1) {
        float sa = g_alpha;
        g_alpha *= 1 - he;
        text(prev, D2D1::RectF(hr.left, hr.top - 4 * he, hr.right, hr.bottom), fmt_fit(prev, hr.right - hr.left, hr.bottom - hr.top, 12, 9.5f), C.muted, 0, true);
        g_alpha = sa;
    }
    float sa = g_alpha;
    g_alpha *= he;
    text(last, D2D1::RectF(hr.left, hr.top + 4 * (1 - he), hr.right, hr.bottom), fmt_fit(last, hr.right - hr.left, hr.bottom - hr.top, 12, 9.5f), C.muted, 0, true);
    g_alpha = sa;
    // saved flash
    float sv = (float)(g_time - g_saved_at);
    float sva = sv < 0 ? 0 : sv < 1.4f ? settle(sv, 20) : std::max(0.0f, 1 - (sv - 1.4f) * 3);
    std::wstring saved = T(L"已保存到 sm2.ini", L"Saved to sm2.ini");
    if (sva > 0.003f) {
        icon_check(X0 + 6, FOOT_Y + 64, 9, alpha(kGreen, sva), settle(sv, 12));
        text(saved, rect(X0 + 16, FOOT_Y + 55, 200, 18), fmt(11), alpha(C.muted, sva));
    }

    // the start button: one shape through idle -> loader -> check (or problem) -> running
    float tw = 0, rad = 14;
    D2D1_COLOR_F col = kAccent;
    switch (g_launch) {
    case 0: tw = 196; rad = 14; col = kAccent; break;
    case 1: tw = 56; rad = 28; col = rgba(34, 34, 40); break;
    case 2: tw = 196; rad = 28; col = kGreen; break;
    case 3: tw = 236; rad = 14; col = rgba(34, 34, 40); break;
    case 4: tw = 196; rad = 28; col = rgba(34, 34, 40); break;
    }
    g_btn_w->to(tw);
    g_btn_r->to(rad);
    float bh = 56, bw = g_btn_w->x;
    float bx = X1 - bw, by = FOOT_Y + 16;
    bool hv = inside(rect(bx, by, bw, bh), g_mx, g_my) && !g_palette;
    g_btn_hover->to(hv && g_launch == 0 ? 1.0f : 0.0f);
    g_btn_press->to(hv && g_down && g_launch == 0 ? 1.0f : 0.0f);
    // colour: a spring per change of state through the three colours
    static int last_state = -1;
    static D2D1_COLOR_F from = kAccent, to = kAccent;
    if (g_launch != last_state) {
        from = mix(from, to, g_btn_c->x);
        to = col;
        g_btn_c->snap(0);
        g_btn_c->to(1);
        last_state = g_launch;
    }
    D2D1_COLOR_F bc = mix(from, to, g_btn_c->x);
    bc = mix(bc, kWhite, g_btn_hover->x * 0.08f);
    float sc = 1 - g_btn_press->x * 0.03f;
    D2D1_RECT_F br = D2D1::RectF(bx + bw * (1 - sc) / 2, by + bh * (1 - sc) / 2, bx + bw - bw * (1 - sc) / 2, by + bh - bh * (1 - sc) / 2);
    float rr = std::min(g_btn_r->x, (br.bottom - br.top) / 2);
    fill_rr(br, rr, bc);
    bool focused = g_keyboard && g_focus == (int)g_rows.size();
    if (focused) stroke_rr(D2D1::RectF(br.left - 4, br.top - 4, br.right + 4, br.bottom + 4), rr + 4, alpha(C.fg, 0.45f), 1.5f);
    hit(br, 5);
    g_rt->PushAxisAlignedClip(br, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    double e = g_time - g_launch_t;
    float in = settle((float)e - 0.06f, 18), out = 1 - settle((float)e, 26);
    IDWriteTextFormat *f = fmt(15, 700);
    float cx = (br.left + br.right) / 2, cy = (br.top + br.bottom) / 2;
    auto label = [&](const std::wstring &s, float a, float blur, int ic) {
        if (a <= 0.003f) return;
        float tw2 = text_w(s, f) + (ic ? 22 : 0);
        float x0 = cx - tw2 / 2;
        float sa3 = g_alpha;
        g_alpha *= a;
        if (ic == 1) icon_play(x0 + 6, cy, 12, kWhite);
        if (ic == 2) icon_check(x0 + 7, cy, 13, kWhite, settle((float)e - 0.1f, 10));
        g_alpha = sa3;
        text_fx(s, D2D1::RectF(x0 + (ic ? 22 : 0), br.top, x0 + tw2 + 4, br.bottom), f, kWhite, 0, a, blur);
    };
    static int shown = 0, before = 0;
    if (g_launch != shown) { before = shown; shown = g_launch; }
    auto content = [&](int st, float a, float blur) {
        switch (st) {
        case 0: label(T(L"开始游戏", L"Start game"), a, blur, 1); break;
        case 1: {
            float sa3 = g_alpha;
            g_alpha *= a;
            arc(cx, cy, 10, (float)std::fmod(g_time * 7.0, 6.2832), 4.4f, kWhite, 2.2f);
            g_alpha = sa3;
            break;
        }
        case 2: label(T(L"已启动", L"Started"), a, blur, 2); break;
        case 3: label(g_launch_err.empty() ? T(L"无法启动", L"Can't start") : g_launch_err, a, blur, 0); break;
        case 4: label(T(L"游戏运行中", L"Game running"), a, blur, 0); break;
        }
    };
    if (out > 0.003f && before != shown) content(before, out, 1 - out);
    content(shown, in, 1 - in);
    g_rt->PopAxisAlignedClip();
}

void paint_focus()
{
    // one ring that glides between rows (keyboard / controller only)
    int n = (int)g_rows.size();
    g_focus_a->to(g_keyboard && (g_focus < n || g_keys_open || g_padp_open) && !g_palette && !g_setup_open ? 1.0f : 0.0f);
    if (g_padp_open) {
        D2D1_RECT_F r = pad_slot_rect(g_psel);
        g_focus_x->to(r.left - 3);
        g_focus_y->to(r.top - 3);
        g_focus_w->to(r.right - r.left + 6);
        g_focus_h->to(r.bottom - r.top + 6);
    } else if (g_keys_open) {
        D2D1_RECT_F r = key_slot_rect(g_ksel / 2, g_ksel % 2);
        g_focus_x->to(r.left - 3);
        g_focus_y->to(r.top - 3);
        g_focus_w->to(r.right - r.left + 6);
        g_focus_h->to(r.bottom - r.top + 6);
    } else if (g_focus < n) {
        D2D1_RECT_F r = row_rect(g_focus);
        g_focus_x->to(r.left - 3);
        g_focus_y->to(r.top - 3);
        g_focus_w->to(r.right - r.left + 6);
        g_focus_h->to(r.bottom - r.top + 6);
    }
    if (g_focus_a->x > 0.01f)
        stroke_rr(rect(g_focus_x->x, g_focus_y->x, g_focus_w->x, g_focus_h->x), 15, alpha(C.fg, 0.5f * g_focus_a->x), 1.5f);
}

ID2D1Layer *g_layer;
ID2D1Layer *g_layer_fwd()
{
    ID2D1Layer *l = g_layer;
    g_layer = nullptr;
    return l;
}

void paint_scene();

void paint()
{
    g_hits.clear();
    g_rt->BeginDraw();
    g_rt->SetTransform(D2D1::Matrix3x2F::Identity());
    float to_light = g_set.light ? 1.0f : 0.0f;
    float prog = 1 - std::fabs(g_theme->x - to_light); // 1 = arrived
    if (prog < 0.999f) {
        // the old theme first (no clicks), then the new one inside a circle growing from the theme button
        C = to_light > 0.5f ? kDark : kLight;
        g_tt = 1 - to_light;
        g_nohit = true;
        paint_scene();
        g_nohit = false;
        if (!g_layer) g_rt->CreateLayer(nullptr, &g_layer);
        float bx = X1 - 34 - 34 - 6 - 34 - 14 + 17, by = 18 + 17;
        float rad = std::max(0.0f, std::min(1.0f, prog)) * 1260.0f;
        ID2D1EllipseGeometry *g = nullptr;
        g_d2d->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(bx, by), rad, rad), &g);
        if (g && g_layer) {
            g_rt->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), g), g_layer);
            C = to_light > 0.5f ? kLight : kDark;
            g_tt = to_light;
            paint_scene();
            g_rt->PopLayer();
        }
        release(g);
    } else {
        C = to_light > 0.5f ? kLight : kDark;
        g_tt = to_light;
        paint_scene();
    }
    HRESULT hr = g_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) discard_target();
}

void paint_scene()
{
    g_rt->Clear(C.bg);
    g_rows = make_rows(g_page);
    if (g_focus > (int)g_rows.size()) g_focus = (int)g_rows.size();
    paint_cover();
    line(CW, 0, CW, H, C.hair, 1);
    float intro = settle((float)(g_time - g_start_t) - 0.05f, 12);
    float sa = g_alpha;
    g_alpha *= intro;
    paint_tabs();
    paint_rows();
    paint_focus();
    paint_footer();
    paint_window_buttons();
    if (g_isl_p->x > 0.005f) fill_rr(rect(CW, 0, W - CW, H), 0, alpha(C.bg, 0.6f * std::min(1.0f, g_isl_p->x)));
    paint_island();
    g_alpha = sa;
}

// ================================================================ the frame
double g_last_frame;
LARGE_INTEGER g_qpf;

double now_s()
{
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / g_qpf.QuadPart;
}

void step_all(float dt)
{
    g_anim = false;
    for (Spring *s : g_springs) {
        s->step(dt);
        if (s->active()) g_anim = true;
    }
}

// is anything time-driven (not spring-driven) still moving?
bool timed_motion()
{
    double t = g_time;
    if (t - g_start_t < 2.0 || t - g_page_t < 1.0 || t - g_saved_at < 2.2) return true;
    if (g_launch == 1 || g_launch == 2 || g_launch == 3) return true;
    if (g_palette || t < g_toast_until + 0.5) return true;
    if (g_klisten >= 0 || g_plisten >= 0) return true; // a waiting slot pulses
    for (auto &c : g_chips)
        if (t - c.changed < 0.6) return true;
    for (auto &kv : g_ra)
        if (kv.second->confirm_until > t - 0.3) return true;
    return false;
}

void frame(float dt)
{
    launch_tick();
    cover_step(dt);
    g_par_x->to(g_mx >= 0 && g_mx < CW ? (g_mx / CW - 0.5f) * 14 : 0);
    g_par_y->to(g_mx >= 0 && g_mx < CW ? (g_my / H - 0.5f) * 10 : 0);
    step_all(dt);
    if (g_rt) paint();
    for (Spring *s : g_springs) // targets set while painting start the next frame
        if (s->active()) { g_anim = true; break; }
}

// ================================================================ input
float to_dip(int v) { return v * 96.0f / g_dpi; }

void on_down(float x, float y)
{
    g_mx = x;
    g_my = y;
    g_down = true;
    if (keys_on_mouse(VK_LBUTTON)) return;
    Hit *h = hit_at(x, y);
    if (g_plisten >= 0 && !(h && h->kind == 15)) g_plisten = -1; // a click elsewhere stops the wait
    if (g_palette) {
        if (h && h->kind == 10) { g_pal_sel = h->a; run_palette(); }
        else if (!h || h->kind != 9) close_palette();
        return;
    }
    if (!h) return;
    g_keyboard = false;
    switch (h->kind) {
    case 1: select_page(h->a); break;
    case 2:
        g_focus = h->a;
        if (h->a < (int)g_rows.size()) {
            Row &r = g_rows[h->a];
            if (r.kind == kToggle || r.kind == kAction) activate(r);
        }
        break;
    case 3:
        for (Row &r : g_rows)
            if (r.id == h->a && r.ready && !r.locked && r.get() != h->b) r.set(h->b);
        break;
    case 4:
        g_drag = h->a;
        break;
    case 5: launch(); break;
    case 6: if (g_hwnd) PostMessageW(g_hwnd, WM_CLOSE, 0, 0); break;
    case 7: if (g_hwnd) ShowWindow(g_hwnd, SW_MINIMIZE); break;
    case 8: set_theme(!g_set.light); break;
    case 9: open_palette(); break;
    case 11: cover_grab(x, y); break;
    case 12: keys_listen(h->a * 2 + h->b); break;
    case 13: keys_close(); break;
    case 14: keys_reset(); break;
    case 15: padp_listen(h->a); break;
    case 16: padp_close(); break;
    case 17: padp_reset(); break;
    case 40: setup_close(); break;
    case 41: setup_pick_iso(); break;
    case 42: setup_pick_folder(); break;
    case 43: setup_install(); break;
    case 44: g_sjp.cancel = true; break;
    }
}

void on_up(float x, float y)
{
    g_mx = x;
    g_my = y;
    g_down = false;
    if (cover_grabbed()) cover_release(x, y);
    if (g_drag >= 0) {
        for (Row &r : g_rows)
            if (r.id == g_drag) {
                RowAnim &a = ra(r.id);
                float f = std::clamp(a.disp->x, 0.0f, 1.0f);
                r.set_frac(f); // commits (snaps to a stop); the shown value springs there from where it was
                a.stretch->v = 0;
            }
        g_drag = -1;
    }
}

void on_char(wchar_t c)
{
    if (!g_palette) return;
    if (c == 8) { if (!g_query.empty()) g_query.pop_back(); }
    else if (c >= 32) g_query += c;
    g_pal_sel = 0;
}

bool on_key(WPARAM wp)
{
    if (g_klisten >= 0 && keys_on_key(wp)) return true; // waiting for a key: every key is the answer
    if (g_plisten >= 0 && padp_on_key(wp)) return true; // waiting for a controller button: only Esc counts
    bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
    if (ctrl && wp == 'K') { g_palette ? close_palette() : open_palette(); return true; }
    if (ctrl && wp == 'T') { set_theme(!g_set.light); return true; }
    if (!g_palette && keys_on_key(wp)) return true;
    if (!g_palette && padp_on_key(wp)) return true;
    if (!g_palette && setup_on_key(wp)) return true;
    if (g_palette) {
        std::vector<Cmd> f = filtered();
        if (wp == VK_ESCAPE) close_palette();
        else if (wp == VK_UP) g_pal_sel = std::max(0, g_pal_sel - 1);
        else if (wp == VK_DOWN) g_pal_sel = std::min((int)f.size() - 1, g_pal_sel + 1);
        else if (wp == VK_RETURN) run_palette();
        return true;
    }
    switch (wp) {
    case VK_UP: nav(-1, 0, false); break;
    case VK_DOWN: nav(1, 0, false); break;
    case VK_LEFT: nav(0, -1, false); break;
    case VK_RIGHT: nav(0, 1, false); break;
    case VK_RETURN:
    case VK_SPACE:
        if (g_keyboard || wp == VK_SPACE) nav(0, 0, true);
        else launch();
        break;
    case VK_TAB: g_keyboard = true; select_page(g_page + (shift ? -1 : 1)); break;
    case VK_PRIOR: select_page(g_page - 1); break;
    case VK_NEXT: select_page(g_page + 1); break;
    case VK_ESCAPE: g_keyboard = true; g_focus = (int)g_rows.size(); break;
    default: return false;
    }
    return true;
}

void kick(); // draw now and keep drawing while something moves

LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        if (create_target()) paint();
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_NCHITTEST: {
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h, &p);
        float x = to_dip(p.x), y = to_dip(p.y);
        if (hit_at(x, y)) return HTCLIENT;
        if (x < CW || y < 62) return HTCAPTION; // the art and the top strip move the window
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        g_mx = to_dip(GET_X_LPARAM(lp));
        g_my = to_dip(GET_Y_LPARAM(lp));
        if (g_drag < 0) g_keyboard = false;
        TRACKMOUSEEVENT tme = {sizeof tme, TME_LEAVE, h, 0};
        TrackMouseEvent(&tme);
        kick();
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT && (cover_grabbed() || (g_mx >= 0 && g_mx < CW && hit_at(g_mx, g_my) && hit_at(g_mx, g_my)->kind == 11))) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;
    case WM_MOUSELEAVE:
        if (g_drag < 0 && !cover_grabbed()) g_mx = g_my = -1;
        kick();
        return 0;
    case WM_NCMOUSEMOVE: { // over the art and the top strip (they move the window): still drives the parallax
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h, &p);
        g_mx = to_dip(p.x);
        g_my = to_dip(p.y);
        TRACKMOUSEEVENT tme = {sizeof tme, TME_LEAVE | TME_NONCLIENT, h, 0};
        TrackMouseEvent(&tme);
        kick();
        break;
    }
    case WM_NCMOUSELEAVE:
        if (g_drag < 0 && !cover_grabbed()) g_mx = g_my = -1;
        kick();
        break;
    case WM_LBUTTONDOWN:
        SetCapture(h);
        on_down(to_dip(GET_X_LPARAM(lp)), to_dip(GET_Y_LPARAM(lp)));
        kick();
        return 0;
    case WM_LBUTTONUP:
        ReleaseCapture();
        on_up(to_dip(GET_X_LPARAM(lp)), to_dip(GET_Y_LPARAM(lp)));
        kick();
        return 0;
    case WM_RBUTTONDOWN:
        if (keys_on_mouse(VK_RBUTTON)) kick();
        return 0;
    case WM_MBUTTONDOWN:
        if (keys_on_mouse(VK_MBUTTON)) kick();
        return 0;
    case WM_XBUTTONDOWN:
        if (keys_on_mouse(GET_XBUTTON_WPARAM(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2)) kick();
        return TRUE;
    case WM_MOUSEWHEEL: {
        if (keys_on_mouse(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? sm2keys::kWheelUp : sm2keys::kWheelDown)) { kick(); return 0; }
        // the wheel over a slider or a choice adjusts it
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(h, &p);
        float x = to_dip(p.x), y = to_dip(p.y);
        for (int i = 0; i < (int)g_rows.size(); i++)
            if (inside(row_rect(i), x, y) && (g_rows[i].kind == kSlider || g_rows[i].kind == kSeg))
                adjust(g_rows[i], GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
        kick();
        return 0;
    }
    case WM_CHAR: on_char((wchar_t)wp); kick(); return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (msg == WM_SYSKEYDOWN && wp == VK_F4) break;
        if (on_key(wp)) { kick(); return 0; }
        break;
    case WM_DPICHANGED: {
        g_dpi = (float)HIWORD(wp);
        RECT *r = (RECT *)lp;
        SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        discard_target();
        read_monitor(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST));
        kick();
        return 0;
    }
    case WM_DISPLAYCHANGE: read_monitor(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST)); kick(); return 0;
    case WM_SIZE:
        if (g_hrt) g_hrt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        return 0;
    case WM_CLOSE: if (!g_game) save_settings(); DestroyWindow(h); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool g_kick;
void kick() { g_kick = true; }

// ================================================================ --shot / --film: draw into a PNG without a window
bool save_png(IWICBitmap *bmp, const std::wstring &path)
{
    IWICStream *st = nullptr;
    IWICBitmapEncoder *enc = nullptr;
    IWICBitmapFrameEncode *fr = nullptr;
    bool ok = SUCCEEDED(g_wic->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) &&
              SUCCEEDED(g_wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
              SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
              SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->WriteSource(bmp, nullptr)) && SUCCEEDED(fr->Commit()) &&
              SUCCEEDED(enc->Commit());
    release(fr);
    release(enc);
    release(st);
    return ok;
}

// A scripted run at 60 frames a second; every frame from `from` on (every `every`-th) is saved as dir\fNNNN.png.
// Script: "t:action" items, actions: page=N, focus=N, key=up|down|left|right|enter|tab, move=X,Y, down=X,Y, up=X,Y,
// theme, palette, type=TEXT, launch, toast=TEXT. --shot is the same with one frame at the end. --dump-text FILE lists
// every string drawn (tests: no Chinese left in the English UI).
int offline(const std::wstring &out, bool film, const std::wstring &script, float seconds, float scale, int every,
            const std::wstring &dump)
{
    g_dry = true;
    static std::set<std::wstring> drawn;
    if (!dump.empty()) g_drawn = &drawn;
    IWICBitmap *bmp = nullptr;
    UINT pw = (UINT)std::lround(W * scale), ph = (UINT)std::lround(H * scale);
    if (FAILED(g_wic->CreateBitmap(pw, ph, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, &bmp))) return 2;
    D2D1_RENDER_TARGET_PROPERTIES rp = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f * scale, 96.0f * scale);
    if (FAILED(g_d2d->CreateWicBitmapRenderTarget(bmp, rp, &g_rt))) return 3;
    g_dpi = 96.0f * scale;
    target_created();
    struct Ev {
        float t;
        std::wstring a;
    };
    std::vector<Ev> evs;
    size_t p = 0;
    while (p < script.size()) {
        size_t e = script.find(L';', p);
        if (e == std::wstring::npos) e = script.size();
        std::wstring item = script.substr(p, e - p);
        size_t c = item.find(L':');
        if (c != std::wstring::npos) evs.push_back({(float)_wtof(item.substr(0, c).c_str()), item.substr(c + 1)});
        p = e + 1;
    }
    size_t next = 0;
    int frames = (int)std::lround(seconds * 60);
    int saved = 0;
    for (int fno = 0; fno <= frames; fno++) {
        g_time = fno / 60.0;
        while (next < evs.size() && evs[next].t <= g_time + 1e-6) {
            std::wstring a = evs[next++].a, arg;
            size_t q = a.find(L'=');
            if (q != std::wstring::npos) { arg = a.substr(q + 1); a = a.substr(0, q); }
            float ax = 0, ay = 0;
            swscanf_s(arg.c_str(), L"%f,%f", &ax, &ay);
            if (a == L"page") select_page(_wtoi(arg.c_str()));
            else if (a == L"focus") { g_keyboard = true; g_focus = _wtoi(arg.c_str()); }
            else if (a == L"key") {
                WPARAM k = arg == L"up" ? VK_UP : arg == L"down" ? VK_DOWN : arg == L"left" ? VK_LEFT : arg == L"right" ? VK_RIGHT
                         : arg == L"tab" ? VK_TAB : arg == L"esc" ? VK_ESCAPE : VK_RETURN;
                on_key(k);
            } else if (a == L"move") { g_mx = ax; g_my = ay; }
            else if (a == L"down") on_down(ax, ay);
            else if (a == L"up") on_up(ax, ay);
            else if (a == L"theme") set_theme(!g_set.light);
            else if (a == L"palette") g_palette ? close_palette() : open_palette();
            else if (a == L"setup") g_setup_open ? setup_close() : setup_open(false);
            else if (a == L"type") for (wchar_t ch : arg) on_char(ch);
            else if (a == L"launch") launch();
            else if (a == L"toast") toast(arg);
            else if (a == L"fail") { g_exe_ok = false; }
            else if (a == L"padbtn") { // tests: a controller button pressed while a slot waits
                for (int q = 0; q < sm2pad::kPhys; q++)
                    if (_wcsicmp(arg.c_str(), std::wstring(sm2pad::phys_ini(q), sm2pad::phys_ini(q) + strlen(sm2pad::phys_ini(q))).c_str()) == 0) padp_assign(q);
            }
        }
        frame(fno ? 1 / 60.0f : 0);
        if (film && fno % every == 0) {
            wchar_t name[32];
            swprintf(name, 32, L"\\f%04d.png", fno);
            save_png(bmp, out + name);
            saved++;
        }
    }
    if (!film) save_png(bmp, out);
    discard_target();
    release(bmp);
    if (g_drawn) { // one string a line, UTF-8, line breaks as \n
        if (FILE *f = _wfopen(dump.c_str(), L"wb")) {
            for (const std::wstring &s : *g_drawn) {
                std::wstring one;
                for (wchar_t ch : s) one += ch == L'\n' ? std::wstring(L"\\n") : std::wstring(1, ch);
                std::string u = setup::to_utf8(one);
                fprintf(f, "%s\n", u.c_str());
            }
            fclose(f);
        }
        g_drawn = nullptr;
    }
    return 0;
}

} // namespace

// --setup-extract ISO OUT | --setup-patch PATCH GAME_DIR OUT_DIR [--setup-log FILE]: the setup's two steps without
// the window (gamesetup.h). Exit code 0 = done and verified.
int setup_cli(const std::wstring &cmd, const std::vector<std::wstring> &a, const std::wstring &log)
{
    FILE *f = nullptr;
    if (!log.empty()) _wfopen_s(&f, log.c_str(), L"w, ccs=UTF-8");
    auto say = [&](const std::wstring &s) {
        if (f) { fwprintf(f, L"%s\n", s.c_str()); fflush(f); }
    };
    setup::Progress pr;
    std::wstring err;
    bool ok = false;
    ULONGLONG t0 = GetTickCount64();
    if (cmd == L"extract") {
        setup::Xiso x;
        ok = setup::xiso_open(a[0], x, err);
        if (ok) {
            const setup::XEntry *xbe = x.find(L"default.xbe");
            std::string h = xbe ? setup::xiso_sha256(x, *xbe) : "";
            say(L"partition at " + std::to_wstring(x.base) + L", " + std::to_wstring(x.entries.size()) + L" entries, " +
                std::to_wstring(x.bytes) + L" bytes; default.xbe " + setup::from_utf8(h));
            pr.total = x.bytes;
            ok = setup::xiso_extract(x, a[1], pr, err);
        }
    } else {
        setup::LangPatch p;
        ok = setup::lp_read(a[0], p, err);
        if (ok) {
            say(L"patch " + setup::from_utf8(p.field("language")) + L" " + setup::from_utf8(p.field("version")) + L", " +
                std::to_wstring(p.files.size()) + L" files");
            pr.total = p.work();
            ok = setup::lp_apply(p, a[1], a[2], pr, err);
        }
    }
    say((ok ? L"ok " : L"failed: " + err + L" ") + std::to_wstring(pr.done.load()) + L" bytes, " +
        std::to_wstring((GetTickCount64() - t0) / 1000.0) + L" s");
    if (f) fclose(f);
    return ok ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show)
{
    // options (tests): --shot FILE.png | --film DIR, --script "...", --seconds S, --scale K, --every N, --light, --dir PORTDIR
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring shot, film, script, dump_text, dir_opt, setup_cmd, setup_log, setup_job, setup_job_arg, files_job, files_job_arg, pad_test;
    std::wstring prepare_game; // --prepare --game=PATH: RecompLauncher's setup step (setup_panel.inc prepare_cli)
    bool prepare = false;
    std::vector<std::wstring> setup_args;
    float seconds = 2.5f, scale = 1.0f;
    int every = 2;
    int light = -1;
    std::string ui_lang; // --ui-lang: overrides launcher_language
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        auto val = [&]() { return i + 1 < argc ? std::wstring(argv[++i]) : std::wstring(); };
        if (a == L"--shot") shot = val();
        else if (a == L"--film") film = val();
        else if (a == L"--script") script = val();
        else if (a == L"--dump-text") dump_text = val();
        else if (a == L"--seconds") seconds = (float)_wtof(val().c_str());
        else if (a == L"--scale") scale = (float)_wtof(val().c_str());
        else if (a == L"--every") every = std::max(1, _wtoi(val().c_str()));
        else if (a == L"--light") light = 1;
        else if (a == L"--dark") light = 0;
        else if (a == L"--ui-lang") { std::wstring v = val(); ui_lang = v == L"en" ? "en" : v == L"zh-Hans" || v == L"zh" ? "zh-Hans" : "auto"; }
        else if (a == L"--dir") dir_opt = val();
        else if (a == L"--setup-extract" && i + 2 < argc) { setup_cmd = L"extract"; setup_args = {argv[i + 1], argv[i + 2]}; i += 2; }
        else if (a == L"--setup-patch" && i + 3 < argc) { setup_cmd = L"patch"; setup_args = {argv[i + 1], argv[i + 2], argv[i + 3]}; i += 3; }
        else if (a == L"--setup-log") setup_log = val();
        else if (a == L"--setup-job" && i + 2 < argc) { setup_job = argv[i + 1]; setup_job_arg = argv[i + 2]; i += 2; }
        else if (a == L"--files-job" && i + 2 < argc) { files_job = argv[i + 1]; files_job_arg = argv[i + 2]; i += 2; }
        else if (a == L"--pad-selftest") pad_test = val();
        else if (a == L"--prepare") prepare = true;
        else if (a.rfind(L"--game=", 0) == 0) prepare_game = a.substr(7);
        else if (a == L"--game") prepare_game = val();
    }
    LocalFree(argv);
    g_ui_en = ui_language_is_english(ui_lang.empty() ? "auto" : ui_lang.c_str());
    if (!setup_cmd.empty()) return setup_cli(setup_cmd, setup_args, setup_log);
    if (!pad_test.empty()) { // --pad-selftest LOG: SDL virtual controllers through gamepads.cpp (tests/run_tests.py)
        std::string rep;
        bool ok = gamepads::selftest(rep);
        FILE *pf = nullptr;
        if (!_wfopen_s(&pf, pad_test.c_str(), L"wb") && pf) {
            fwrite(rep.data(), 1, rep.size(), pf);
            fclose(pf);
        }
        return ok ? 0 : 1;
    }
    bool offline_mode = !shot.empty() || !film.empty();

    HANDLE once = nullptr;
    if (!offline_mode && !prepare) {
        once = CreateMutexW(nullptr, TRUE, L"SM2PC.Launcher");
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND other = FindWindowW(L"SM2Launcher", nullptr);
            if (other) { ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
            return 0;
        }
    }
    typedef BOOL(WINAPI * PFN_Ctx)(HANDLE);
    if (auto f = (PFN_Ctx)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext")) f((HANDLE)-4);
    else SetProcessDPIAware();

    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    g_dir.assign(exe, n);
    g_dir.resize(g_dir.find_last_of(L"\\/"));
    if (!dir_opt.empty()) g_dir = dir_opt;
    QueryPerformanceFrequency(&g_qpf);
    load_settings();
    if (light >= 0) g_set.light = light != 0;
    g_ui_en = ui_language_is_english(ui_lang.empty() ? g_set.ui_language.c_str() : ui_lang.c_str());
    if (prepare) return prepare_cli(prepare_game, setup_log);
    check_files();
    if (!setup_job.empty()) return setup_job_cli(setup_job, setup_job_arg, setup_log);
    if (!files_job.empty()) return files_job_cli(files_job, files_job_arg, setup_log);
    gamepads::start(); // controllers other than Xbox: SDL3, or PlayStation ones over HID
    read_monitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_d2d)) ||
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown **)&g_dw))) {
        MessageBoxW(nullptr, L"Direct2D is not available.", L"Spider-Man 2", MB_ICONERROR);
        return 1;
    }
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&g_wic));
    g_d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                         D2D1_LINE_JOIN_ROUND), nullptr, 0, &g_round);

    // springs that live for the whole run
    g_theme = spring(g_set.light ? 1.0f : 0.0f, 7.5f, 1.0f);
    g_focus_x = spring(X0, 30, 0.9f); g_focus_y = spring(ROW_Y, 30, 0.9f);
    g_focus_w = spring(X1 - X0, 30, 0.9f); g_focus_h = spring(ROW_H, 30, 0.9f); g_focus_a = spring(0, 20, 1.0f);
    g_isl_w = spring(260, 20, 0.88f); g_isl_h = spring(34, 20, 0.88f); g_isl_r = spring(17, 20, 0.88f);
    g_isl_p = spring(0, 18, 0.92f); g_isl_toast = spring(0, 18, 0.92f);
    g_btn_w = spring(196, 21, 0.86f); g_btn_r = spring(14, 21, 0.88f); g_btn_c = spring(1, 16, 0.95f);
    g_btn_hover = spring(0, 24, 0.95f); g_btn_press = spring(0, 30, 0.9f);
    g_par_x = spring(0, 6.0f, 1.0f); g_par_y = spring(0, 6.0f, 1.0f);
    cover_init();
    g_keys_p = spring(0, 20, 0.95f);
    g_padp_p = spring(0, 20, 0.95f);
    g_setup_p = spring(0, 20, 0.95f);
    g_hover_close = spring(0, 26, 0.95f); g_hover_min = spring(0, 26, 0.95f); g_hover_theme = spring(0, 26, 0.95f);
    g_hover_isl = spring(0, 26, 0.95f);
    g_start_t = 0;

    if (!offline_mode && g_xbe == kXbeMissing) {
        g_page = kFiles;
        g_rows = make_rows(g_page);
        setup_open(true);
    }
    if (offline_mode) {
        int rc = offline(film.empty() ? shot : film, !film.empty(), script, seconds, scale, every, dump_text);
        CoUninitialize();
        return rc;
    }

    if (up_available() && g_set.update_check && (long long)time(nullptr) - g_set.update_last >= 86400) up_start(false);

    WNDCLASSEXW wc = {sizeof wc};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 16, 16, 0);
    wc.lpszClassName = L"SM2Launcher";
    RegisterClassExW(&wc);

    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    HDC dc = GetDC(nullptr);
    g_dpi = (float)GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    typedef HRESULT(WINAPI * PFN_Dpi)(HMONITOR, int, UINT *, UINT *);
    if (HMODULE sh = LoadLibraryW(L"shcore.dll"))
        if (auto f = (PFN_Dpi)GetProcAddress(sh, "GetDpiForMonitor")) {
            UINT x = 96, y = 96;
            if (SUCCEEDED(f(mon, 0, &x, &y))) g_dpi = (float)x;
        }
    MONITORINFO mi = {sizeof mi};
    GetMonitorInfoW(mon, &mi);
    int ww = (int)std::lround(W * g_dpi / 96), wh = (int)std::lround(H * g_dpi / 96);
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - ww) / 2, y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - wh) / 2;
    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, wc.lpszClassName, L"Spider-Man 2  ·  PC", WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU,
                             x, y, ww, wh, nullptr, nullptr, inst, nullptr);
    MARGINS m = {1, 1, 1, 1};
    DwmExtendFrameIntoClientArea(g_hwnd, &m);
    DWORD corner = 2; // DWMWCP_ROUND (Windows 11; ignored before)
    DwmSetWindowAttribute(g_hwnd, 33, &corner, sizeof corner);
    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);

    // Draw while something moves (EndDraw waits for the display's refresh, so this runs at its rate); idle: sleep
    // until input, waking every 50 ms for the controllers and the game process.
    double t0 = now_s();
    g_last_frame = 0;
    MSG msg;
    bool running = true;
    while (running) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { running = false; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!running) break;
        pad_poll();
        if (up_poll()) g_kick = true;
        if (g_game && WaitForSingleObject(g_game, 0) == WAIT_OBJECT_0) {
            CloseHandle(g_game);
            g_game = nullptr;
            g_launch = 0;
            g_launch_t = g_time;
            load_settings(); // the game may have saved them
            g_ui_en = ui_language_is_english(g_set.ui_language.c_str());
            g_theme->snap(g_set.light ? 1.0f : 0.0f);
            ShowWindow(g_hwnd, SW_RESTORE);
            SetForegroundWindow(g_hwnd);
            g_kick = true;
        }
        double t = now_s() - t0;
        bool moving = g_anim || timed_motion() || g_kick || cover_busy(t);
        if (moving && !IsIconic(g_hwnd) && create_target()) {
            float dt = (float)std::min(0.05, t - g_last_frame);
            g_time = t;
            g_last_frame = t;
            g_kick = false;
            frame(dt);
        } else {
            g_last_frame = t;
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 50, QS_ALLINPUT);
        }
    }
    discard_target();
    release(g_round);
    free_title();
    free_emblem();
    for (auto &f : g_formats)
        if (f.second) f.second->Release();
    release(g_wic);
    release(g_dw);
    release(g_d2d);
    if (g_game) CloseHandle(g_game);
    if (once) CloseHandle(once);
    gamepads::shutdown();
    return 0;
}
