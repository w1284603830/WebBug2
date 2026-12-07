// HLE replacement for the Xbox input library (XPP section: USB host controller + XID gamepads).
// Spider-Man 2 (World, XDK 5849): port 0 is fed by PC XInput controllers, --press/--press-file scripts,
// and the keyboard and mouse (bindings from sm2.ini, mouse look) when the game window has focus.
#include "audio/output.h"
#include "d3d/dispatch.h"
#include "d3d/draw.h"
#include "d3d/host.h"
#include "input/gamepads.h"
#include "settings.h"
#include "sm2_menu.h"
#include "sm2_uimouse.h"
#include "sm2_uimouse_native.h"
#include "sm2_webaim.h"
#include "sm2_game_options.h"
#include "xbe.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

uint32_t g_pad_watch;

namespace sm2mouse {
namespace {
struct MouseEvent {
    uint32_t frame;
    int dx, dy, buttons, wheel;
};
std::vector<MouseEvent> events;
size_t next_event;
uint32_t button_frame = ~0u;
int frame_buttons;

template <typename T> bool integer(std::string_view &s, T &v)
{
    if (!s.empty() && s.front() == '+') {
        s.remove_prefix(1);
        if (s.empty() || s.front() < '0' || s.front() > '9') return false;
    }
    auto r = std::from_chars(s.data(), s.data() + s.size(), v);
    if (r.ec != std::errc()) return false;
    s.remove_prefix(r.ptr - s.data());
    return true;
}

bool take(std::string_view &s, char c)
{
    if (s.empty() || s.front() != c) return false;
    s.remove_prefix(1);
    return true;
}
}

bool parse_script(const std::wstring &spec)
{
    const std::string storage = narrow(spec);
    std::string_view s(storage);
    if (s.empty()) return false;
    std::vector<MouseEvent> parsed;
    do {
        MouseEvent e{};
        if (!integer(s, e.frame) || !take(s, ':') || !integer(s, e.dx) || !take(s, ',') || !integer(s, e.dy)) return false;
        if (take(s, ',')) {
            if (!integer(s, e.buttons) || e.buttons < 0 || e.buttons > 31) return false;
            if (take(s, ',') && !integer(s, e.wheel)) return false;
        }
        if (!s.empty() && s.front() != ';') return false;
        parsed.push_back(e);
    } while (take(s, ';'));
    events.insert(events.end(), parsed.begin(), parsed.end());
    std::stable_sort(events.begin()+next_event, events.end(), [](const auto &a, const auto &b) { return a.frame < b.frame; });
    return true;
}

// Travel and wheel are impulses. Buttons are a level across *all* pad polls in the named Present frame.
static void sample_script(uint32_t frame, int64_t &dx, int64_t &dy, int &buttons, int &wheel)
{
    if (button_frame != frame) { button_frame = frame; frame_buttons = 0; }
    int64_t notches = wheel;
    while (next_event < events.size() && events[next_event].frame <= frame) {
        const MouseEvent &e = events[next_event++];
        if (e.frame != frame) continue;
        dx += e.dx;
        dy += e.dy;
        frame_buttons |= e.buttons;
        notches += e.wheel;
        if (g_cfg.mouse_trace)
            logf("[mouse-input] frame=%u dx=%d dy=%d buttons=%d wheel=%d", frame, e.dx, e.dy, e.buttons, e.wheel);
    }
    buttons |= frame_buttons;
    wheel = (int)std::clamp<int64_t>(notches, -3, 3);
}
}

namespace xinput {
namespace {

constexpr uintptr_t kSm2DeviceTypeGamepad = 0x004444F4u;

#pragma pack(push, 1)
struct XGamepad { // Xbox XINPUT_GAMEPAD
    uint16_t wButtons;
    uint8_t bAnalogButtons[8]; // A B X Y BLACK WHITE LTRIGGER RTRIGGER
    int16_t sThumbLX, sThumbLY, sThumbRX, sThumbRY;
};
struct XState {
    uint32_t dwPacketNumber;
    XGamepad Gamepad;
};
#pragma pack(pop)

// PC XInput (loaded dynamically)
struct PcGamepad {
    WORD wButtons;
    BYTE bLeftTrigger, bRightTrigger;
    SHORT sThumbLX, sThumbLY, sThumbRX, sThumbRY;
};
struct PcState {
    DWORD dwPacketNumber;
    PcGamepad Gamepad;
};
struct PcVibration {
    WORD wLeftMotorSpeed, wRightMotorSpeed;
};
typedef DWORD(WINAPI *PFN_GetState)(DWORD, PcState *);
typedef DWORD(WINAPI *PFN_SetState)(DWORD, PcVibration *);
PFN_GetState g_pc_get;
PFN_SetState g_pc_set;

struct Device {
    uint32_t magic;
    uint32_t port;
    uint32_t packet;
    XGamepad last;
};
constexpr uint32_t DEV_MAGIC = 0x44495858; // 'XXID'

bool g_reported_insertion;

void load_xinput()
{
    static bool tried;
    if (tried) return;
    tried = true;
    HMODULE m = LoadLibraryW(L"xinput1_4.dll");
    if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
    if (m) {
        g_pc_get = (PFN_GetState)GetProcAddress(m, "XInputGetState");
        g_pc_set = (PFN_SetState)GetProcAddress(m, "XInputSetState");
    }
    logf("[input] PC XInput %s; keyboard and mouse bindings active when focused (mouse look %s)%s",
         g_pc_get ? "loaded" : "not available", g_cfg.mouse_look ? "on" : "off",
         pad_map().is_default() ? "" : "; controller buttons remapped (padmap_)");
    gamepads::start([](const char *t) { logf("%s", t); });
}

struct Press {
    uint32_t frame; // or milliseconds when timed
    bool timed;
    std::string button;
    uint32_t hold_ms;
    bool prompt_reported=false;
};
std::vector<Press> g_presses;
ULONGLONG g_first_poll_ms;

void parse_presses()
{
    static bool done;
    if (done) return;
    done = true;
    std::string s = narrow(g_cfg.press_script);
    size_t pos = 0;
    while (pos < s.size()) {
        size_t comma = s.find(',', pos);
        std::string item = s.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
        size_t colon = item.find(':');
        if (colon != std::string::npos) {
            bool timed = colon > 0 && item[colon - 1] == 's';
            uint32_t at = timed ? (uint32_t)(atof(item.c_str()) * 1000.0) : (uint32_t)atoi(item.c_str());
            std::string b = item.substr(colon + 1);
            size_t star = b.find('*');
            uint32_t hold = 300;
            if (star != std::string::npos) {
                hold = (uint32_t)atoi(b.c_str() + star + 1);
                b.resize(star);
            }
            g_presses.push_back({at, timed, b, hold});
        }
        if (comma == std::string::npos) break;
        pos = comma + 1;
    }
    if (!g_presses.empty()) logf("[input] %zu scripted presses", g_presses.size());
}

void read_press_file(uint32_t now_ms)
{
    static ULONGLONG next_check;
    static long long pos;
    static uint32_t queue_end;
    if (g_cfg.press_file.empty() || GetTickCount64() < next_check) return;
    next_check = GetTickCount64() + 50;
    HANDLE h = CreateFileW(g_cfg.press_file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size = {};
    GetFileSizeEx(h, &size);
    if (size.QuadPart > pos) {
        std::string buf((size_t)(size.QuadPart - pos), '\0');
        LARGE_INTEGER p;
        p.QuadPart = pos;
        SetFilePointerEx(h, p, nullptr, FILE_BEGIN);
        DWORD got = 0;
        ReadFile(h, buf.data(), (DWORD)buf.size(), &got, nullptr);
        buf.resize(got);
        size_t last = buf.rfind('\n');
        if (last != std::string::npos) {
            pos += (long long)last + 1;
            uint32_t at = std::max(now_ms, queue_end);
            static uint32_t prev_at, prev_end;
            for (size_t s = 0; s <= last;) {
                size_t e = buf.find('\n', s);
                std::string line = buf.substr(s, e - s);
                s = e + 1;
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (line.empty()) continue;
                if (g_cfg.background && line.rfind("mouse:", 0) == 0) {
                    std::string event = std::to_string(g_frame_count.load()) + ":" + line.substr(6);
                    if (sm2mouse::parse_script(widen(event))) logf("[mouse-feed] %s", event.c_str());
                    continue;
                }
                if (line.rfind("shot:", 0) == 0) {
                    xd3d::request_screenshot(line.substr(5).c_str());
                    continue;
                }
                if (line == "f12") { // the player's screenshot key (screenshots folder, with the corner notice)
                    xd3d::request_user_screenshot();
                    continue;
                }
                if (line == "debug") {
                    g_cfg.debug_frame = g_frame_count.load() + 2;
                    g_cfg.debug_frame_end = 0;
                    logf("[input] debug frame %u requested", g_cfg.debug_frame);
                    continue;
                }
                if (line.rfind("speed:", 0) == 0) {
                    float v = (float)atof(line.c_str() + 6);
                    if (v >= 0.25f && v <= 16.0f) g_cfg.speed = v;
                    logf("[input] test speed x%.2f", g_cfg.speed);
                    continue;
                }
                if (line == "reset") {
                    xd3d::request_device_reset();
                    continue;
                }
                if (line == "audio-lost") {
                    audio_out::simulate_lost();
                    continue;
                }
                bool with_prev = line[0] == '+';
                uint32_t offset = 0;
                if (with_prev) {
                    line.erase(0, 1);
                    size_t digits = 0;
                    while (digits < line.size() && isdigit((unsigned char)line[digits])) digits++;
                    if (digits && digits < line.size() && line[digits] == ':') {
                        offset = (uint32_t)atoi(line.c_str());
                        line.erase(0, digits + 1);
                    }
                }
                uint32_t hold = 150;
                size_t star = line.find('*');
                if (star != std::string::npos) {
                    hold = (uint32_t)atoi(line.c_str() + star + 1);
                    line.resize(star);
                }
                uint32_t start = with_prev ? prev_at + offset : at;
                g_presses.push_back({start, true, line, hold});
                logf("[input] press-file '%s' at %u ms", line.c_str(), start);
                prev_at = start;
                prev_end = with_prev ? std::max(prev_end, start + std::max(250u, hold + 100)) : start + std::max(250u, hold + 100);
                at = std::max(at, prev_end);
            }
            queue_end = at;
        }
    }
    CloseHandle(h);
}

void apply_presses(XGamepad &g)
{
    parse_presses();
    uint32_t f = g_frame_count;
    if (!g_first_poll_ms) g_first_poll_ms = GetTickCount64();
    uint32_t ms = (uint32_t)(GetTickCount64() - g_first_poll_ms);
    read_press_file(ms);
    for (Press &p : g_presses) {
        if (p.timed ? (ms < p.frame || ms >= p.frame + p.hold_ms) : (f < p.frame || f >= p.frame + 10)) continue;
        const std::string &b = p.button;
        bool intent=true;
        if (b.size() > 3 && (b[0] == 'l' || b[0] == 'r') && (b[1] == 'x' || b[1] == 'y') && (b[2] == '+' || b[2] == '-')) {
            int16_t v = (int16_t)std::clamp(atoi(b.c_str() + 2) * 32767 / 100, -32767, 32767);
            int16_t &axis = b[0] == 'l' ? (b[1] == 'x' ? g.sThumbLX : g.sThumbLY) : (b[1] == 'x' ? g.sThumbRX : g.sThumbRY);
            axis = v;
            intent=std::abs((int)v)>10000;
        } else if (b == "up") g.wButtons |= 0x01;
        else if (b == "down") g.wButtons |= 0x02;
        else if (b == "left") g.wButtons |= 0x04;
        else if (b == "right") g.wButtons |= 0x08;
        else if (b == "start") g.wButtons |= 0x10;
        else if (b == "back") g.wButtons |= 0x20;
        else if (b == "lthumb") g.wButtons |= 0x40;
        else if (b == "rthumb") g.wButtons |= 0x80;
        else if (b == "a") g.bAnalogButtons[0] = 255;
        else if (b == "b") g.bAnalogButtons[1] = 255;
        else if (b == "x") g.bAnalogButtons[2] = 255;
        else if (b == "y") g.bAnalogButtons[3] = 255;
        else if (b == "black") g.bAnalogButtons[4] = 255;
        else if (b == "white") g.bAnalogButtons[5] = 255;
        else if (b == "lt") g.bAnalogButtons[6] = 255;
        else if (b == "rt") g.bAnalogButtons[7] = 255;
        else intent=false;
        if (g_cfg.background && intent && !p.prompt_reported) {
            sm2prompt::scripted_pad_press();
            sm2ui::controller(true, true);
            p.prompt_reported=true;
        }
        static uint32_t logged_frame = ~0u;
        if (logged_frame != p.frame) {
            logged_frame = p.frame;
            logf("[input] scripted press '%s' at frame %u", b.c_str(), f);
        }
    }
}

uint8_t max8(uint8_t a, uint8_t b) { return a > b ? a : b; }

void merge_stick(int16_t &x, int16_t &y, int16_t px, int16_t py)
{
    if ((int64_t)px * px + (int64_t)py * py > (int64_t)x * x + (int64_t)y * y) {
        x = px;
        y = py;
    }
}

// ---------------------------------------------------------------- keyboard and mouse (sm2_keys.h, sm2.ini bind_ lines)
// Held keys press the pad inputs they are bound to. Mouse buttons count while the mouse is captured, or while the
// cursor is over the picture of the window in front. The wheel holds its input for 4 polls per notch.
// Raw travel feeds the game-thread camera. Only bindings and controllers populate the Xbox sticks.
int g_wheel_up_polls, g_wheel_down_polls;

bool key_down(uint16_t vk, int buttons, bool front)
{
    if (!vk || sm2ui::consumes_key(vk)) return false;
    if (vk == sm2keys::kWheelUp) return g_wheel_up_polls > 0;
    if (vk == sm2keys::kWheelDown) return g_wheel_down_polls > 0;
    if (int bit = sm2keys::mouse_bit(vk)) return (buttons & bit) != 0;
    return front && host3d::mouse_key_down(vk);
}

int16_t stick_from(float v)
{
    return (int16_t)std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f);
}

void apply_keyboard_mouse(XGamepad &g, bool gameplay)
{
    bool front = host3d::mouse_foreground();
    bool alt = front && host3d::mouse_key_down(VK_MENU);
    const bool native_ui = sm2ui::active();
    const bool playing = front && !native_ui && gameplay;
    host3d::follow_capture(g_cfg.mouse_look && playing && !alt);
    const bool scripted = !sm2mouse::events.empty();
    const uint32_t frame = g_frame_count.load();
    if (!front && !scripted) {
        if (g_cfg.mouse_look) sm2web::input(false, g.bAnalogButtons[3] > 30, g.bAnalogButtons[6] > 30,
                                            false, g.bAnalogButtons[2] > 30);
        if (g_cfg.mouse_look) sm2mouse::poll(frame, 0, 0, false, false);
        return;
    }
    bool captured = front && host3d::mouse_captured();
    int raw_x = 0, raw_y = 0, wheel = 0, buttons = 0;
    if (captured) {
        host3d::mouse_take(&raw_x, &raw_y, &wheel);
        buttons = host3d::mouse_buttons();
    } else if (front && !native_ui && (playing || !g_cfg.ui_mouse)) {
        wheel = host3d::free_wheel_take();
        float px, py;
        if (host3d::cursor_in_picture(&px, &py)) {
            for (auto key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2})
                if (host3d::mouse_key_down(key)) buttons |= sm2keys::mouse_bit((uint16_t)key);
        }
    }
    if (front && (raw_x || raw_y || buttons || wheel)) sm2ui::host_mouse_used();
    int64_t dx = raw_x, dy = raw_y;
    if (scripted) sm2mouse::sample_script(frame, dx, dy, buttons, wheel);
    if (g_cfg.background && scripted) {
        static int prev_buttons;
        if ((buttons & ~prev_buttons) || wheel) sm2prompt::keyboard();
        if (dx || dy) sm2prompt::mouse_motion((long)dx,(long)dy);
        prev_buttons=buttons;
    }
    if (native_ui || (front && !playing && !scripted && g_cfg.ui_mouse)) {
        if (front) host3d::free_wheel_take();
        dx = dy = buttons = wheel = 0;
        g_wheel_up_polls = g_wheel_down_polls = 0;
    }
    if (wheel > 0) g_wheel_up_polls = 4 * std::min(wheel, 3);
    else if (wheel < 0) g_wheel_down_polls = -4 * std::max(wheel, -3);

    const sm2keys::Bindings &kb = key_bindings();
    bool on[sm2keys::kCount];
    for (int i = 0; i < sm2keys::kCount; i++)
        on[i] = key_down(kb.k[i][0], buttons, front) || key_down(kb.k[i][1], buttons, front);
    if (g_wheel_up_polls > 0) g_wheel_up_polls--;
    if (g_wheel_down_polls > 0) g_wheel_down_polls--;

    using namespace sm2keys;
    if (g_cfg.mouse_look) sm2web::input(on[Web], g.bAnalogButtons[3] > 30, on[Modifier] || g.bAnalogButtons[6] > 30,
                                        on[Attack], g.bAnalogButtons[2] > 30);
    if (on[PadUp]) g.wButtons |= 0x01;
    if (on[PadDown]) g.wButtons |= 0x02;
    if (on[PadLeft]) g.wButtons |= 0x04;
    if (on[PadRight]) g.wButtons |= 0x08;
    if (on[Start] || (playing && g_cfg.port_menu && !kb.k[Start][0] && !kb.k[Start][1] && key_down(VK_ESCAPE, buttons, front)))
        g.wButtons |= 0x10;
    if (on[Back]) g.wButtons |= 0x20;
    if (on[LThumb]) g.wButtons |= 0x40;
    if (on[RThumb]) g.wButtons |= 0x80;
    if (on[Jump]) g.bAnalogButtons[0] = 255;     // A
    if (on[Counter]) g.bAnalogButtons[1] = 255;  // B
    if (on[Attack]) g.bAnalogButtons[2] = 255;   // X
    if (on[Web]) g.bAnalogButtons[3] = 255;      // Y
    if (on[Black]) g.bAnalogButtons[4] = 255;
    if (on[White]) g.bAnalogButtons[5] = 255;
    if (on[Modifier]) g.bAnalogButtons[6] = 255; // left trigger
    if (on[Swing]) g.bAnalogButtons[7] = 255;    // right trigger
    auto keys_stick = [&](int up, int down, int left, int right, int16_t &x, int16_t &y) {
        int mx = (on[right] ? 1 : 0) - (on[left] ? 1 : 0), my = (on[up] ? 1 : 0) - (on[down] ? 1 : 0);
        if (!mx && !my) return;
        float f = (mx && my) ? 0.7071f : 1.0f;
        merge_stick(x, y, stick_from(mx * f), stick_from(my * f));
    };
    keys_stick(MoveUp, MoveDown, MoveLeft, MoveRight, g.sThumbLX, g.sThumbLY);
    keys_stick(LookDown, LookUp, LookLeft, LookRight, g.sThumbRX, g.sThumbRY);
    if (g_cfg.mouse_trace && (buttons || wheel)) {
        static uint32_t last = ~0u;
        if (last != frame) {
            last = frame;
            logf("[mouse-bind] frame=%u buttons=%d wheel=%d pad=%04x A=%u B=%u X=%u Y=%u",
                 frame, buttons, wheel, g.wButtons, g.bAnalogButtons[0], g.bAnalogButtons[1], g.bAnalogButtons[2], g.bAnalogButtons[3]);
        }
    }
    if (g_cfg.mouse_look) {
        constexpr int kStickIntent = 6553; // about 20%; the native manual-input flag is checked too
        bool stick = (int64_t)g.sThumbRX * g.sThumbRX + (int64_t)g.sThumbRY * g.sThumbRY > kStickIntent * kStickIntent;
        sm2mouse::poll(frame, dx, dy, !native_ui && ((playing && captured && !alt) || scripted), stick);
    }
}

// Every controller (XInput pads 0-3 and PlayStation controllers) is merged into one physical pad (buttons OR'd, the
// larger trigger, the stick pushed further), then sm2.ini's padmap_ table turns its buttons into the game's inputs.
void apply_game_layout(XGamepad &g)
{
    if (!g_cfg.known_build) return;
    const unsigned flags = sm2options::layout_flags();
    const unsigned profile = flags | (unsigned(sm2options::read(sm2options::EasySwing)) << 2);
    static unsigned previous = ~0u, wait_for_release = 0;
    unsigned changed = previous == ~0u ? 0 : previous ^ profile;
    previous = profile;
    uint8_t logical[8];
    memcpy(logical,g.bAnalogButtons,sizeof(logical));
    for (int a=sm2pad::Jump; a<=sm2pad::Modifier; ++a) {
        int slot = sm2pad::info(a).analog;
        uint8_t pressure = logical[slot];
        const unsigned bit = 1u << a;
        bool remapped = sm2options::permute_action(a,flags) != sm2options::permute_action(a,flags ^ (changed & 3));
        if ((remapped || ((changed & 4) && a == sm2pad::Swing)) && pressure > 30) wait_for_release |= bit;
        if (pressure <= 30) wait_for_release &= ~bit;
        int target = sm2pad::info(sm2options::permute_action(a,flags)).analog;
        g.bAnalogButtons[target] = (wait_for_release & bit) ? 0 : pressure;
    }
    if (g_cfg.mouse_trace && (changed || logical[7] || logical[2] || logical[3] || logical[0])) {
        static unsigned last = ~0u;
        unsigned frame = g_frame_count.load();
        if (frame != last) {
            last = frame;
            logf("[swing-input] frame=%u profile=%u held=%u logical=%u,%u,%u,%u guest=%u,%u,%u,%u,%u,%u",
                 frame,profile,wait_for_release,logical[0],logical[2],logical[3],logical[7],
                 g.bAnalogButtons[0],g.bAnalogButtons[1],g.bAnalogButtons[2],g.bAnalogButtons[3],
                 g.bAnalogButtons[6],g.bAnalogButtons[7]);
        }
    }
}

// The controllers' sticks as the player set them (pad_deadzone, pad_rs_sens): a radial dead zone rescaled so the
// travel past it still reaches full, then the right stick's travel times its sensitivity (clamped to full). The
// keyboard's sticks come later and are not changed.
void shape_stick(int16_t &x, int16_t &y, float dead, float gain)
{
    if (dead <= 0.0f && gain == 1.0f) return;
    float fx = x / 32767.0f, fy = y / 32767.0f;
    float m = std::sqrt(fx * fx + fy * fy);
    if (m <= dead || m <= 0.0f) { x = y = 0; return; }
    float k = std::min(1.0f, (m - dead) / (1.0f - dead) * gain) / m;
    float nx = fx * k, ny = fy * k, nm = std::sqrt(nx * nx + ny * ny);
    if (nm > 1.0f) { nx /= nm; ny /= nm; }
    x = (int16_t)std::lround(std::clamp(nx, -1.0f, 1.0f) * 32767.0f);
    y = (int16_t)std::lround(std::clamp(ny, -1.0f, 1.0f) * 32767.0f);
}

// toggle_sprint / toggle_swing: the trigger the game reads is latched on by one press and off by the next. Off again
// whenever the game is not in play (a menu, the title, a page of its own: there the trigger passes as it is), so
// nothing stays held behind a menu.
void apply_toggles(XGamepad &g, bool gameplay)
{
    static bool latched[2], was[2];
    const int act[2] = {sm2pad::Modifier, sm2pad::Swing};
    const bool on[2] = {g_cfg.toggle_sprint, g_cfg.toggle_swing};
    for (int i = 0; i < 2; i++) {
        int a = sm2pad::info(act[i]).analog;
        if (!on[i] || a < 0) { latched[i] = was[i] = false; continue; }
        bool down = g.bAnalogButtons[a] > 30;
        bool edge = down && !was[i];
        was[i] = down;
        if (!gameplay) { latched[i] = false; continue; } // menus read the trigger as it is
        if (edge) latched[i] = !latched[i];
        g.bAnalogButtons[a] = latched[i] ? 255 : 0;
    }
}

void read_pad(uint32_t port, XGamepad &g)
{
    memset(&g, 0, sizeof g);
    if (port != 0) return;
    static uint32_t polls, absent[4];
    polls++;
    uint16_t phys = 0;
    uint8_t lt = 0, rt = 0;
    int16_t lx = 0, ly = 0, rx = 0, ry = 0;
    bool track=!g_cfg.background && GetForegroundWindow()==host3d::window();
    for (DWORD i = 0; g_pc_get && i < 4; i++) {
        if (absent[i] && polls - absent[i] < 120) continue;
        PcState pc = {};
        if (g_pc_get(i, &pc) != ERROR_SUCCESS) {
            absent[i] = polls;
            if (track) sm2prompt::controller(sm2prompt::Mode::Xbox,i,0,0,0,0,0,0,0);
            continue;
        }
        absent[i] = 0;
        const PcGamepad &p = pc.Gamepad;
        if (track) sm2prompt::controller(sm2prompt::Mode::Xbox,i,p.wButtons,p.bLeftTrigger,p.bRightTrigger,
                                         p.sThumbLX,p.sThumbLY,p.sThumbRX,p.sThumbRY);
        phys |= p.wButtons & 0xF3FF; // 0x0400 / 0x0800 are free in XInput: the triggers below
        lt = max8(lt, p.bLeftTrigger);
        rt = max8(rt, p.bRightTrigger);
        merge_stick(lx, ly, p.sThumbLX, p.sThumbLY);
        merge_stick(rx, ry, p.sThumbRX, p.sThumbRY);
    }
    // other controllers (SDL3 or PlayStation over HID): PlayStation ones show PlayStation prompts in slots 0-3,
    // the rest (Nintendo, generic) Xbox prompts in slots 4-7, after XInput's four
    gamepads::State ps[4];
    int nps = gamepads::poll(ps, 4), n_ps = 0, n_other = 0;
    for (int i = 0; i < nps; i++) {
        const auto &p=ps[i];
        const bool play = gamepads::playstation(p.kind);
        if (track) sm2prompt::controller(play ? sm2prompt::Mode::PlayStation : sm2prompt::Mode::Xbox,
                                         play ? n_ps++ : 4 + n_other++, p.buttons, p.lt, p.rt, p.lx, p.ly, p.rx, p.ry);
        phys |= ps[i].buttons;
        lt = max8(lt, ps[i].lt);
        rt = max8(rt, ps[i].rt);
        merge_stick(lx, ly, ps[i].lx, ps[i].ly);
        merge_stick(rx, ry, ps[i].rx, ps[i].ry);
    }
    if (track) {
        for (int i = n_ps; i < 4; ++i) sm2prompt::controller(sm2prompt::Mode::PlayStation, i, 0, 0, 0, 0, 0, 0, 0);
        for (int i = n_other; i < 4; ++i) sm2prompt::controller(sm2prompt::Mode::Xbox, 4 + i, 0, 0, 0, 0, 0, 0, 0);
    }
    if (lt > 30) phys |= 0x0400;
    if (rt > 30) phys |= 0x0800;
    sm2ui::controller(phys || abs(lx) > 9000 || abs(ly) > 9000 || abs(rx) > 9000 || abs(ry) > 9000,
                      nps > 0 || (g_pc_get && (!absent[0] || !absent[1] || !absent[2] || !absent[3])));
    const sm2pad::Map &m = pad_map();
    sm2ui::map_pad_legend((phys & sm2pad::phys_bit(m.src[sm2pad::Attack])) != 0);
    for (int a = 0; a < sm2pad::kActions; a++) {
        int p = m.src[a];
        uint8_t v = p == sm2pad::pLT ? lt : p == sm2pad::pRT ? rt : (phys & sm2pad::phys_bit(p)) ? 255 : 0;
        const sm2pad::Info &in = sm2pad::info(a);
        if (in.analog >= 0) g.bAnalogButtons[in.analog] = max8(g.bAnalogButtons[in.analog], v);
        else if (v > 30) g.wButtons |= in.bit;
    }
    shape_stick(lx, ly, g_cfg.pad_deadzone, 1.0f);
    shape_stick(rx, ry, g_cfg.pad_deadzone, g_cfg.pad_rs_sens);
    g.sThumbLX = lx;
    g.sThumbLY = ly;
    g.sThumbRX = rx;
    g.sThumbRY = ry;
    apply_presses(g);
    const bool gameplay = sm2ui::native::gameplay_mouse_allowed();
    apply_keyboard_mouse(g,gameplay);
    // The front end and its synthetic map controls use fixed Xbox button codes.
    if (gameplay) apply_game_layout(g);
    if (uint32_t map = sm2ui::map_buttons()) {
        g.wButtons |= (uint16_t)map;
        for (int i=0;i<8;i++) if (map & (0x10000u << i)) g.bAnalogButtons[i]=255;
    }
    apply_toggles(g, gameplay && !sm2ui::active());
}

} // namespace

void __stdcall XInitDevices(uint32_t dwPreallocTypeCount, void *PreallocTypes)
{
    DTRACE("%u, %p", dwPreallocTypeCount, PreallocTypes);
    load_xinput();
}

uint32_t __stdcall XGetDevices(void *DeviceType)
{
    DTRACE("%p", DeviceType);
    if ((uintptr_t)DeviceType == kSm2DeviceTypeGamepad) return 1u; // port 0 gamepad connected
    return 0u;
}

BOOL __stdcall XGetDeviceChanges(void *DeviceType, uint32_t *pdwInsertions, uint32_t *pdwRemovals)
{
    DTRACE("%p", DeviceType);
    if (pdwInsertions) *pdwInsertions = 0;
    if (pdwRemovals) *pdwRemovals = 0;
    if ((uintptr_t)DeviceType == kSm2DeviceTypeGamepad && !g_reported_insertion) {
        g_reported_insertion = true;
        if (pdwInsertions) *pdwInsertions = 1u;
        return TRUE;
    }
    return FALSE;
}

HANDLE __stdcall XInputOpen(void *DeviceType, uint32_t dwPort, uint32_t dwSlot, void *pPollingParameters)
{
    auto *d = new Device();
    memset(d, 0, sizeof *d);
    d->magic = DEV_MAGIC;
    d->port = dwPort;
    logf("[input] XInputOpen(type %p, port %u, slot %u) -> %p", DeviceType, dwPort, dwSlot, d);
    return d;
}

void __stdcall XInputClose(Device *h)
{
    DTRACE("%p", h);
    if (h && h->magic == DEV_MAGIC) h->magic = 0;
}

uint32_t __stdcall XInputGetState(Device *h, XState *pState)
{
    if (!h || h->magic != DEV_MAGIC) return ERROR_DEVICE_NOT_CONNECTED;
    static std::atomic<uint32_t> polls{0};
    if ((++polls % 600) == 1) logf("[input] XInputGetState poll #%u (frame %u)", polls.load(), g_frame_count.load());
    XGamepad g;
    read_pad(h->port, g);
    if (sm2menu::blocking()) memset(&g, 0, sizeof g); // the port's pause menu has the input (sm2_menu.cpp)
    else if (sm2menu::map_press()) g.wButtons |= 0x20; // its Map item: Back opens the game's map screen
    if (memcmp(&g, &h->last, sizeof g)) {
        h->last = g;
        h->packet++;
    }
    pState->dwPacketNumber = h->packet;
    pState->Gamepad = g;
    return ERROR_SUCCESS;
}

uint32_t __stdcall XInputGetCapabilities(Device *h, uint8_t *pCaps)
{
    DTRACE("%p, %p", h, pCaps);
    if (!h || h->magic != DEV_MAGIC) return ERROR_DEVICE_NOT_CONNECTED;
    memset(pCaps, 0, 2 + 18 + 4);
    pCaps[0] = 1; // XINPUT_DEVSUBTYPE_GC_GAMEPAD
    memset(pCaps + 2, 0xFF, 18 + 4);
    return ERROR_SUCCESS;
}

uint32_t __stdcall XInputSetState(Device *h, uint8_t *pFeedback)
{
    if (!h || h->magic != DEV_MAGIC) return ERROR_DEVICE_NOT_CONNECTED;
    PcVibration v = {*(uint16_t *)(pFeedback + 68), *(uint16_t *)(pFeedback + 70)};
    for (DWORD i = 0; g_pc_set && h->port == 0 && i < 4; i++) g_pc_set(i, &v);
    if (h->port == 0) gamepads::rumble((uint8_t)(v.wLeftMotorSpeed >> 8), (uint8_t)(v.wRightMotorSpeed >> 8));
    *(uint32_t *)pFeedback = ERROR_SUCCESS;
    if (HANDLE ev = *(HANDLE *)(pFeedback + 4)) SetEvent(ev);
    return ERROR_IO_PENDING;
}

uint32_t __stdcall XMountMUA(uint32_t dwPort, uint32_t dwSlot, char *pchDrive)
{
    DTRACE("%u, %u, %p", dwPort, dwSlot, pchDrive);
    return ERROR_DEVICE_NOT_CONNECTED;
}

uint32_t __stdcall XUnmountMU(uint32_t dwPort, uint32_t dwSlot)
{
    DTRACE("%u, %u", dwPort, dwSlot);
    return ERROR_SUCCESS;
}

#define H(addr, fn, params, ret) {addr, #fn, (void *)&fn, params, ret}

static const xd3d::Hle kTable[] = {
    // Spider-Man 2 (World, XAPI 5849): audited in notes/sm2-sdk-audit.txt
    H(0x00444937, XInitDevices, "s s", false),
    H(0x004456D8, XInitDevices, "s s", false), // jmp thunk to XInitDevices
    H(0x004456DD, XGetDevices, "s", true),
    H(0x004456FF, XGetDeviceChanges, "s s s", true),
    H(0x004453D6, XInputOpen, "s s s s", true),
    H(0x0044542C, XInputClose, "s", false),
    H(0x00445438, XInputGetCapabilities, "s s", true),
    H(0x00445610, XInputGetState, "s s", true),
    H(0x00445683, XInputSetState, "s s", true),
    H(0x00445C21, XMountMUA, "s s s", true),
    H(0x00445D53, XUnmountMU, "s s", true),
};

} // namespace xinput

namespace xd3d {
const Hle *hle_input_table(size_t *count)
{
    *count = sizeof xinput::kTable / sizeof xinput::kTable[0];
    return xinput::kTable;
}
} // namespace xd3d
