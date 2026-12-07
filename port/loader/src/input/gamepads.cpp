// Controllers other than Xbox ones: SDL3 when SDL3.dll is beside the program, else PlayStation pads over HID
// (see gamepads.h). All SDL calls happen on one background thread; the game's input thread only copies the latest
// state out under a lock.
#include "gamepads.h"
#include "ps_pad.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#if SM2_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

namespace gamepads {

const char *kind_name(int kind)
{
    switch (kind) {
    case kPS3: return "PS3";
    case kPS4: return "PS4";
    case kPS5: return "PS5";
    case kNintendo: return "Switch";
    default: return "controller";
    }
}

namespace {

void (*g_log)(const char *) = nullptr;
std::atomic<int> g_mode{0}; // 0 not started, 1 HID (ps_pad), 2 SDL
char g_backend[32] = "";

void say(const char *fmt, ...)
{
    if (!g_log) return;
    char b[320];
    va_list a;
    va_start(a, fmt);
    vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    g_log(b);
}

void start_hid()
{
    strcpy_s(g_backend, "HID");
    pspad::start(g_log);
    g_mode = 1;
}

#if SM2_HAVE_SDL3

int sdl_version_guarded()
{
    __try {
        return SDL_GetVersion();
    } __except (EXCEPTION_EXECUTE_HANDLER) { // the delay-load stub found a DLL without the export
        return 0;
    }
}

// SDL3.dll beside this module (sm2rt.dll or SM2Launcher.exe), loaded by full path: the delay-load stubs then bind to
// it by name. Needs 3.2 or later (the calls below).
bool load_sdl()
{
    static int state; // 0 not tried, 1 usable, -1 not
    if (state) return state > 0;
    state = -1;
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&load_sdl), &self)) return false;
    wchar_t path[MAX_PATH];
    DWORD n = GetModuleFileNameW(self, path, MAX_PATH);
    wchar_t *slash = n && n < MAX_PATH ? wcsrchr(path, L'\\') : nullptr;
    if (!slash || slash + 10 >= path + MAX_PATH) return false;
    wcscpy_s(slash + 1, (size_t)(path + MAX_PATH - (slash + 1)), L"SDL3.dll");
    if (!LoadLibraryExW(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) return false;
    int v = sdl_version_guarded();
    if (v < SDL_VERSIONNUM(3, 2, 0)) return false;
    snprintf(g_backend, sizeof g_backend, "SDL %d.%d.%d", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v),
             SDL_VERSIONNUM_MICRO(v));
    state = 1;
    return true;
}

// 0 = an Xbox-type pad, left to XInput
int kind_of(SDL_GamepadType t)
{
    switch (t) {
    case SDL_GAMEPAD_TYPE_XBOX360:
    case SDL_GAMEPAD_TYPE_XBOXONE: return 0;
    case SDL_GAMEPAD_TYPE_PS3: return kPS3;
    case SDL_GAMEPAD_TYPE_PS4: return kPS4;
    case SDL_GAMEPAD_TYPE_PS5: return kPS5;
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
    case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
    case SDL_GAMEPAD_TYPE_GAMECUBE: return kNintendo;
    default: return kOther;
    }
}

int16_t up_positive(Sint16 v) { return v == -32768 ? (int16_t)32767 : (int16_t)-v; } // SDL: down = positive
uint8_t trigger(Sint16 v) { return v <= 0 ? 0 : (uint8_t)((v * 255 + 16383) / 32767); }

State read_pad(SDL_Gamepad *g, int kind)
{
    static const struct {
        SDL_GamepadButton b;
        uint16_t bit;
    } kButtons[] = {
        {SDL_GAMEPAD_BUTTON_DPAD_UP, 0x0001},       {SDL_GAMEPAD_BUTTON_DPAD_DOWN, 0x0002},
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT, 0x0004},     {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, 0x0008},
        {SDL_GAMEPAD_BUTTON_START, 0x0010},         {SDL_GAMEPAD_BUTTON_BACK, 0x0020},
        {SDL_GAMEPAD_BUTTON_TOUCHPAD, 0x0020},      {SDL_GAMEPAD_BUTTON_LEFT_STICK, 0x0040},
        {SDL_GAMEPAD_BUTTON_RIGHT_STICK, 0x0080},   {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, 0x0100},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, 0x0200}, {SDL_GAMEPAD_BUTTON_SOUTH, 0x1000},
        {SDL_GAMEPAD_BUTTON_EAST, 0x2000},          {SDL_GAMEPAD_BUTTON_WEST, 0x4000},
        {SDL_GAMEPAD_BUTTON_NORTH, 0x8000},
    };
    State s;
    s.kind = kind;
    s.bluetooth = SDL_GetGamepadConnectionState(g) == SDL_JOYSTICK_CONNECTION_WIRELESS;
    for (const auto &m : kButtons)
        if (SDL_GetGamepadButton(g, m.b)) s.buttons |= m.bit;
    s.lx = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
    s.ly = up_positive(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY));
    s.rx = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTX);
    s.ry = up_positive(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHTY));
    s.lt = trigger(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFT_TRIGGER));
    s.rt = trigger(SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER));
    return s;
}

// want = strong << 8 | weak (0..255 each): strong = low-frequency motor, weak = high-frequency
void send_rumble(SDL_Gamepad *g, uint32_t want, Uint32 ms)
{
    SDL_RumbleGamepad(g, (Uint16)(((want >> 8) & 0xFF) * 257), (Uint16)((want & 0xFF) * 257), ms);
}

struct Pad {
    SDL_JoystickID id;
    SDL_Gamepad *g;
    int kind;
};
constexpr int kMaxPads = 8;
std::mutex g_mu; // g_state, g_count
State g_state[kMaxPads];
int g_count;
std::atomic<uint32_t> g_want{0};
std::atomic<bool> g_stop{false};
HANDLE g_wake, g_done;

const char *link_name(SDL_Gamepad *g)
{
    switch (SDL_GetGamepadConnectionState(g)) {
    case SDL_JOYSTICK_CONNECTION_WIRED: return "USB";
    case SDL_JOYSTICK_CONNECTION_WIRELESS: return "wireless";
    default: return "link unknown";
    }
}

void open_pad(std::vector<Pad> &pads, SDL_JoystickID id)
{
    for (const Pad &p : pads)
        if (p.id == id) return;
    int kind = kind_of(SDL_GetGamepadTypeForID(id));
    if (!kind) return;
    SDL_Gamepad *g = SDL_OpenGamepad(id);
    if (!g) {
        say("[input] %s: cannot open a controller: %s", g_backend, SDL_GetError());
        return;
    }
    pads.push_back({id, g, kind});
    const char *name = SDL_GetGamepadName(g);
    say("[input] controller connected: %s (%s, %s)", name ? name : "?", kind_name(kind), link_name(g));
}

void sdl_thread()
{
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1"); // like XInput: read whatever window is in front
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        say("[input] %s: init failed (%s); PlayStation 4/5 controllers over HID instead", g_backend, SDL_GetError());
        start_hid();
        SetEvent(g_done);
        return;
    }
    // the state is read directly: no input events to queue
    for (Uint32 t : {SDL_EVENT_JOYSTICK_AXIS_MOTION, SDL_EVENT_JOYSTICK_BUTTON_DOWN, SDL_EVENT_JOYSTICK_BUTTON_UP,
                     SDL_EVENT_JOYSTICK_HAT_MOTION, SDL_EVENT_JOYSTICK_BALL_MOTION, SDL_EVENT_GAMEPAD_AXIS_MOTION,
                     SDL_EVENT_GAMEPAD_BUTTON_DOWN, SDL_EVENT_GAMEPAD_BUTTON_UP, SDL_EVENT_GAMEPAD_TOUCHPAD_DOWN,
                     SDL_EVENT_GAMEPAD_TOUCHPAD_MOTION, SDL_EVENT_GAMEPAD_TOUCHPAD_UP, SDL_EVENT_GAMEPAD_SENSOR_UPDATE})
        SDL_SetEventEnabled(t, false);
    std::vector<Pad> pads;
    int n = 0;
    if (SDL_JoystickID *ids = SDL_GetGamepads(&n)) {
        for (int i = 0; i < n; i++) open_pad(pads, ids[i]);
        SDL_free(ids);
    }
    uint32_t sent = 0;
    ULONGLONG sent_at = 0;
    while (!g_stop.load()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) { // also pumps device changes and input
            if (e.type == SDL_EVENT_GAMEPAD_ADDED) {
                open_pad(pads, e.gdevice.which);
            } else if (e.type == SDL_EVENT_GAMEPAD_REMOVED) {
                for (size_t k = 0; k < pads.size(); k++) {
                    if (pads[k].id != e.gdevice.which) continue;
                    say("[input] controller disconnected (%s)", kind_name(pads[k].kind));
                    SDL_CloseGamepad(pads[k].g);
                    pads.erase(pads.begin() + (ptrdiff_t)k);
                    break;
                }
            }
        }
        State s[kMaxPads];
        int c = 0;
        for (const Pad &p : pads)
            if (c < kMaxPads) s[c++] = read_pad(p.g, p.kind);
        {
            std::lock_guard<std::mutex> l(g_mu);
            std::copy(s, s + c, g_state);
            g_count = c;
        }
        uint32_t want = g_want.load();
        ULONGLONG now = GetTickCount64();
        if (want != sent || (want && now - sent_at > 1000)) { // a running effect is renewed before it runs out
            for (const Pad &p : pads) send_rumble(p.g, want, want ? 2000 : 0);
            sent = want;
            sent_at = now;
        }
        WaitForSingleObject(g_wake, 4);
    }
    for (const Pad &p : pads) {
        if (sent) send_rumble(p.g, 0, 0);
        SDL_CloseGamepad(p.g);
    }
    SDL_Quit();
    SetEvent(g_done);
}

#endif // SM2_HAVE_SDL3

} // namespace

void start(void (*log)(const char *text))
{
    static std::once_flag once;
    std::call_once(once, [log] {
        g_log = log;
#if SM2_HAVE_SDL3
        if (load_sdl()) {
            g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            g_mode = 2;
            say("[input] controllers other than Xbox: %s (PlayStation, Nintendo and others; hot-plug, rumble)",
                g_backend);
            std::thread(sdl_thread).detach();
            return;
        }
        say("[input] SDL3.dll not found beside the program: PlayStation 4/5 controllers over HID only");
#endif
        start_hid();
    });
}

int poll(State *out, int max)
{
    int mode = g_mode.load();
#if SM2_HAVE_SDL3
    if (mode == 2) {
        std::lock_guard<std::mutex> l(g_mu);
        int c = std::min(g_count, max);
        std::copy(g_state, g_state + c, out);
        return c;
    }
#endif
    if (mode != 1) return 0;
    pspad::State ps[8];
    int n = pspad::poll(ps, std::min(max, 8));
    for (int i = 0; i < n; i++) {
        State &s = out[i];
        s.kind = ps[i].kind == 5 ? kPS5 : kPS4;
        s.bluetooth = ps[i].bluetooth;
        s.buttons = ps[i].buttons;
        s.lt = ps[i].lt;
        s.rt = ps[i].rt;
        s.lx = ps[i].lx;
        s.ly = ps[i].ly;
        s.rx = ps[i].rx;
        s.ry = ps[i].ry;
    }
    return n;
}

void rumble(uint8_t strong, uint8_t weak)
{
    int mode = g_mode.load();
#if SM2_HAVE_SDL3
    if (mode == 2) {
        uint32_t want = (uint32_t)strong << 8 | weak;
        if (g_want.exchange(want) != want) SetEvent(g_wake);
        return;
    }
#endif
    if (mode == 1) pspad::rumble(strong, weak);
}

void shutdown()
{
    int mode = g_mode.load();
#if SM2_HAVE_SDL3
    if (mode == 2) {
        g_stop = true;
        SetEvent(g_wake);
        WaitForSingleObject(g_done, 500);
        return;
    }
#endif
    if (mode == 1) pspad::motors_off();
}

const char *backend() { return g_backend; }

bool selftest(std::string &report)
{
#if SM2_HAVE_SDL3
    bool all = true;
    auto check = [&](bool ok, const char *fmt, ...) {
        char b[320];
        va_list a;
        va_start(a, fmt);
        vsnprintf(b, sizeof b, fmt, a);
        va_end(a);
        report += ok ? "ok   " : "FAIL ";
        report += b;
        report += '\n';
        all = all && ok;
    };
    if (!load_sdl()) {
        check(false, "SDL3.dll beside the program (3.2 or later)");
        return false;
    }
    check(true, "loaded %s", g_backend);
    if (g_mode.load() == 2) {
        check(false, "the SDL thread is already running: run the self-test on its own");
        return false;
    }
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_Init(SDL_INIT_GAMEPAD)) {
        check(false, "SDL_Init: %s", SDL_GetError());
        return false;
    }
    struct Rumble {
        Uint16 low = 0, high = 0;
        int calls = 0;
    };
    static const struct {
        const char *name;
        Uint16 vid, pid;
        int kind;
    } kCases[] = {
        {"DualSense", 0x054C, 0x0CE6, kPS5},  {"DualShock 4", 0x054C, 0x09CC, kPS4},
        {"Switch Pro", 0x057E, 0x2009, kNintendo}, {"generic", 0x1209, 0x0001, kOther},
        {"Xbox 360", 0x045E, 0x028E, 0},
    };
    for (const auto &c : kCases) {
        Rumble rum;
        SDL_VirtualJoystickDesc d;
        SDL_INIT_INTERFACE(&d);
        d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
        d.vendor_id = c.vid;
        d.product_id = c.pid;
        d.naxes = SDL_GAMEPAD_AXIS_COUNT;
        d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
        d.name = c.name;
        d.userdata = &rum;
        d.Rumble = [](void *u, Uint16 low, Uint16 high) -> bool {
            Rumble *r = static_cast<Rumble *>(u);
            r->low = low;
            r->high = high;
            r->calls++;
            return true;
        };
        SDL_JoystickID id = SDL_AttachVirtualJoystick(&d);
        if (!id) {
            check(false, "%s: attach: %s", c.name, SDL_GetError());
            continue;
        }
        int kind = kind_of(SDL_GetGamepadTypeForID(id));
        check(kind == c.kind, "%s: type %d -> %s%s", c.name, (int)SDL_GetGamepadTypeForID(id),
              kind ? kind_name(kind) : "left to XInput", kind == c.kind ? "" : " (unexpected)");
        if (kind) {
            SDL_Gamepad *g = SDL_OpenGamepad(id);
            SDL_Joystick *j = g ? SDL_GetGamepadJoystick(g) : nullptr;
            if (j) {
                SDL_SetJoystickVirtualButton(j, SDL_GAMEPAD_BUTTON_SOUTH, true);
                SDL_SetJoystickVirtualButton(j, SDL_GAMEPAD_BUTTON_START, true);
                SDL_SetJoystickVirtualButton(j, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
                SDL_SetJoystickVirtualButton(j, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, true);
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTX, 12000);
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFTY, -32768); // pushed all the way up
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHTY, 20000); // pulled down
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, -32768);
                SDL_SetJoystickVirtualAxis(j, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 32767);
                SDL_UpdateGamepads();
                State s = read_pad(g, kind);
                const uint16_t want = 0x1000 | 0x0010 | 0x0004 | 0x0200; // A, START, d-pad left, RB
                check(s.buttons == want && s.lx == 12000 && s.ly == 32767 && s.ry == -20000 && s.lt == 0 && s.rt == 255,
                      "%s: buttons %04X (want %04X), lx %d ly %d ry %d, lt %u rt %u", c.name, s.buttons, want, s.lx,
                      s.ly, s.ry, s.lt, s.rt);
                send_rumble(g, 200u << 8 | 50u, 2000);
                SDL_UpdateGamepads();
                check(rum.calls > 0 && rum.low == 200 * 257 && rum.high == 50 * 257,
                      "%s: rumble low %u high %u (want %u %u, %d calls)", c.name, rum.low, rum.high, 200 * 257,
                      50 * 257, rum.calls);
            } else {
                check(false, "%s: open: %s", c.name, SDL_GetError());
            }
            if (g) SDL_CloseGamepad(g);
        }
        SDL_DetachVirtualJoystick(id);
    }
    SDL_Quit();
    return all;
#else
    report += "FAIL built without SDL3 (CMake SM2_SDL3=OFF)\n";
    return false;
#endif
}

} // namespace gamepads
