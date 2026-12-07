// PlayStation controllers over HID (see ps_pad.h). Report layouts (the community-documented ones, as used by SDL):
//   DualShock 4, USB report 0x01 and Bluetooth "basic" report 0x01: LX LY RX RY, buttons x3, L2 R2 from byte 1;
//   DualShock 4, Bluetooth report 0x11: the same from byte 3;
//   DualSense, USB report 0x01: LX LY RX RY L2 R2, counter, buttons x3 from byte 1; Bluetooth report 0x31: from byte 2;
//   DualSense, Bluetooth "simple" report 0x01 (until a program switches it to 0x31): the DualShock 4 layout.
// buttons[0]: hat (0 = up, clockwise, 8 = none) | square 0x10 | cross 0x20 | circle 0x40 | triangle 0x80
// buttons[1]: L1 0x01 | R1 0x02 | L2 0x04 | R2 0x08 | Share/Create 0x10 | Options 0x20 | L3 0x40 | R3 0x80
// buttons[2]: PS 0x01 | touchpad click 0x02
// Only Sony's controller product IDs are opened (Sony also makes keyboards, mice and headsets with the same vendor ID),
// and only their gamepad/joystick collection.
// Rumble output reports (as SDL sends them; only the motor bits are enabled, so the light bar stays as it is):
//   DualShock 4, USB 0x05: [1] 0x01 = motors, [4] weak, [5] strong (32 bytes);
//   DualShock 4, Bluetooth 0x11: [1] 0xC4, [3] 0x01, [6] weak, [7] strong (78 bytes);
//   DualSense, USB 0x02: [1] 0x03 (rumble emulation, no audio haptics), [3] weak, [4] strong (48 bytes);
//   DualSense, Bluetooth 0x31: [1] 0x02, [2] 0x03, [4] weak, [5] strong (78 bytes).
// Bluetooth reports end in a CRC-32 of 0xA2 (the output header) and bytes 0..73. Sending one also switches a
// controller to its full input report (0x11 / 0x31), which parse_report reads.
#include "ps_pad.h"

#include <windows.h>
#include <hidsdi.h>
#include <setupapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace pspad {
namespace {

struct Dev {
    std::wstring path;
    HANDLE h = INVALID_HANDLE_VALUE;
    int in_len = 64;
    bool alive = false;
    State st;
    // rumble (guarded by g_wmu): a second handle, so writes never wait behind the reader's blocking ReadFile
    HANDLE wh = INVALID_HANDLE_VALUE;
    int out_len = 0;
    uint32_t sent = 0; // strong << 8 | weak last written (a new controller is idle: nothing is sent until it changes)
};

std::mutex g_wmu; // before g_mu when both are held
std::mutex g_mu;
std::vector<Dev *> g_devs; // kept for the process' life (a handful at most)
void (*g_log)(const char *);
bool g_started;

void say(const char *fmt, const wchar_t *path, int kind, bool bt)
{
    if (!g_log) return;
    char b[512];
    snprintf(b, sizeof b, fmt, kind == 5 ? "DualSense" : "DualShock 4", bt ? "Bluetooth" : "USB", path);
    g_log(b);
}

int16_t axis(uint8_t v, bool invert)
{
    int d = (int)v - 128;
    int r = d * 32767 / 127;
    r = std::clamp(r, -32767, 32767);
    return (int16_t)(invert ? -r : r);
}

void reader(Dev *d)
{
    std::vector<uint8_t> buf((size_t)std::max(d->in_len, 16));
    for (;;) {
        DWORD got = 0;
        if (!ReadFile(d->h, buf.data(), (DWORD)buf.size(), &got, nullptr)) break;
        State s;
        {
            std::lock_guard<std::mutex> g(g_mu);
            s = d->st;
        }
        if (parse_report(s.kind, s.bluetooth, buf.data(), (int)got, s)) {
            std::lock_guard<std::mutex> g(g_mu);
            d->st = s;
        }
    }
    say("[input] PlayStation controller lost: %s (%s) %ls", d->path.c_str(), d->st.kind, d->st.bluetooth);
    std::lock_guard<std::mutex> g(g_mu);
    CloseHandle(d->h);
    d->h = INVALID_HANDLE_VALUE;
    d->alive = false;
}

bool is_bt(const std::wstring &path)
{
    std::wstring p = path;
    for (wchar_t &c : p) c = (wchar_t)towlower(c);
    return p.find(L"00001124-0000-1000-8000-00805f9b34fb") != std::wstring::npos;
}

// One HID interface: is it a PlayStation controller's gamepad collection? Opens it for reading if so.
bool try_open(const std::wstring &path)
{
    HANDLE q = CreateFileW(path.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (q == INVALID_HANDLE_VALUE) return false;
    HIDD_ATTRIBUTES a = {sizeof a};
    int kind = 0, in_len = 64, out_len = 0;
    bool pad = false;
    if (HidD_GetAttributes(q, &a)) kind = kind_of(a.VendorID, a.ProductID);
    if (kind) {
        PHIDP_PREPARSED_DATA pp = nullptr;
        if (HidD_GetPreparsedData(q, &pp)) {
            HIDP_CAPS caps = {};
            if (HidP_GetCaps(pp, &caps) == HIDP_STATUS_SUCCESS) {
                pad = caps.UsagePage == 0x01 && (caps.Usage == 0x05 || caps.Usage == 0x04); // gamepad / joystick
                in_len = caps.InputReportByteLength;
                out_len = caps.OutputReportByteLength;
            }
            HidD_FreePreparsedData(pp);
        }
    }
    CloseHandle(q);
    if (!kind || !pad) return false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true; // a controller, but another program holds it exclusively: try again later
    HANDLE wh = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    Dev *d = nullptr;
    {
        std::lock_guard<std::mutex> w(g_wmu);
        std::lock_guard<std::mutex> g(g_mu);
        for (Dev *e : g_devs)
            if (e->path == path) d = e;
        if (!d) {
            d = new Dev();
            g_devs.push_back(d);
        }
        d->path = path;
        d->h = h;
        d->in_len = in_len;
        if (d->wh != INVALID_HANDLE_VALUE) CloseHandle(d->wh);
        d->wh = wh;
        d->out_len = out_len;
        d->sent = 0;
        d->alive = true;
        d->st = State();
        d->st.kind = kind;
        d->st.bluetooth = is_bt(path);
    }
    say("[input] PlayStation controller found: %s (%s) %ls", path.c_str(), kind, d->st.bluetooth);
    std::thread(reader, d).detach();
    return true;
}

void scan(std::set<std::wstring> &rejected)
{
    GUID hid;
    HidD_GetHidGuid(&hid);
    HDEVINFO set = SetupDiGetClassDevsW(&hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA ifd = {sizeof ifd};
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid, i, &ifd); i++) {
        DWORD need = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &ifd, nullptr, 0, &need, nullptr);
        if (!need) continue;
        std::vector<BYTE> mem(need);
        auto *det = (SP_DEVICE_INTERFACE_DETAIL_DATA_W *)mem.data();
        det->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifd, det, need, nullptr, nullptr)) continue;
        std::wstring path = det->DevicePath;
        if (rejected.count(path)) continue;
        bool open_now = false;
        {
            std::lock_guard<std::mutex> g(g_mu);
            for (Dev *d : g_devs)
                if (d->path == path && d->alive) open_now = true;
        }
        if (open_now) continue;
        if (!try_open(path)) rejected.insert(path); // not a controller: never looked at again
    }
    SetupDiDestroyDeviceInfoList(set);
}

std::atomic<uint32_t> g_want{0}; // strong << 8 | weak
HANDLE g_wake;

// Writes the wanted motor speeds to every connected controller whose last report differs. g_wmu held.
void send_all(uint32_t want)
{
    std::vector<Dev *> todo;
    {
        std::lock_guard<std::mutex> g(g_mu);
        for (Dev *d : g_devs)
            if (d->alive && d->wh != INVALID_HANDLE_VALUE && d->sent != want) todo.push_back(d);
    }
    for (Dev *d : todo) {
        uint8_t r[1024];
        int n = rumble_report(d->st.kind, d->st.bluetooth, (uint8_t)(want >> 8), (uint8_t)want, r, std::min(d->out_len, 1024));
        DWORD put = 0;
        if (n > 0 && !WriteFile(d->wh, r, (DWORD)n, &put, nullptr)) {
            CloseHandle(d->wh); // write access refused or the controller is gone: no more rumble for it
            d->wh = INVALID_HANDLE_VALUE;
        }
        d->sent = want;
    }
}

void writer()
{
    for (;;) {
        WaitForSingleObject(g_wake, 500); // also picks up controllers connected meanwhile
        std::lock_guard<std::mutex> w(g_wmu);
        send_all(g_want.load());
    }
}

// At exit (DLL detach: the other threads are gone): motors off. try_lock, since a thread that was ended while
// holding the lock never releases it.
void stop_at_exit()
{
    if (g_want.load() == 0 || !g_wmu.try_lock()) return;
    send_all(0);
    g_wmu.unlock();
}

} // namespace

int rumble_report(int kind, bool bt, uint8_t strong, uint8_t weak, uint8_t *out, int out_len)
{
    int n = bt ? 78 : kind == 5 ? 48 : 32;
    n = std::max(n, out_len); // Windows wants the device's longest output report length
    memset(out, 0, (size_t)n);
    if (kind == 4 && !bt) { out[0] = 0x05; out[1] = 0x01; out[4] = weak; out[5] = strong; }
    else if (kind == 4) { out[0] = 0x11; out[1] = 0xC4; out[3] = 0x01; out[6] = weak; out[7] = strong; }
    else if (kind == 5 && !bt) { out[0] = 0x02; out[1] = 0x03; out[3] = weak; out[4] = strong; }
    else if (kind == 5) { out[0] = 0x31; out[1] = 0x02; out[2] = 0x03; out[4] = weak; out[5] = strong; }
    else return 0;
    if (bt) {
        uint32_t c = 0xFFFFFFFFu;
        auto step = [&](uint8_t b) {
            c ^= b;
            for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
        };
        step(0xA2);
        for (int i = 0; i < 74; i++) step(out[i]);
        c = ~c;
        memcpy(out + 74, &c, 4);
    }
    return n;
}

void rumble(uint8_t strong, uint8_t weak)
{
    uint32_t want = (uint32_t)strong << 8 | weak;
    static std::once_flag once;
    std::call_once(once, [] {
        g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        std::thread(writer).detach();
        atexit(stop_at_exit);
    });
    if (g_want.exchange(want) != want) SetEvent(g_wake);
}

void motors_off() { stop_at_exit(); }

int kind_of(unsigned vid, unsigned pid)
{
    if (vid != 0x054C) return 0;
    switch (pid) {
    case 0x05C4: // DualShock 4 (first model)
    case 0x09CC: // DualShock 4 (second model)
    case 0x0BA0: // DualShock 4 USB wireless adapter
        return 4;
    case 0x0CE6: // DualSense
    case 0x0DF2: // DualSense Edge
        return 5;
    }
    return 0;
}

bool parse_report(int kind, bool bt, const uint8_t *r, int n, State &s)
{
    if (n < 10 || (kind != 4 && kind != 5)) return false;
    int b;
    bool ds5;
    if (r[0] == 0x01) { b = 1; ds5 = kind == 5 && !bt; }
    else if (r[0] == 0x11 && kind == 4) { b = 3; ds5 = false; }
    else if (r[0] == 0x31 && kind == 5) { b = 2; ds5 = true; }
    else return false;
    if (n < b + (ds5 ? 10 : 9)) return false;
    uint8_t b0, b1, b2, l2, r2;
    if (ds5) { l2 = r[b + 4]; r2 = r[b + 5]; b0 = r[b + 7]; b1 = r[b + 8]; b2 = r[b + 9]; }
    else { b0 = r[b + 4]; b1 = r[b + 5]; b2 = r[b + 6]; l2 = r[b + 7]; r2 = r[b + 8]; }
    static const uint16_t hat[8] = {0x1, 0x1 | 0x8, 0x8, 0x2 | 0x8, 0x2, 0x2 | 0x4, 0x4, 0x1 | 0x4};
    uint16_t m = (b0 & 0x0F) < 8 ? hat[b0 & 0x0F] : 0;
    if (b0 & 0x10) m |= 0x4000; // square   -> X
    if (b0 & 0x20) m |= 0x1000; // cross    -> A
    if (b0 & 0x40) m |= 0x2000; // circle   -> B
    if (b0 & 0x80) m |= 0x8000; // triangle -> Y
    if (b1 & 0x01) m |= 0x0100; // L1 -> LB
    if (b1 & 0x02) m |= 0x0200; // R1 -> RB
    if (b1 & 0x10) m |= 0x0020; // Share / Create -> BACK
    if (b1 & 0x20) m |= 0x0010; // Options -> START
    if (b1 & 0x40) m |= 0x0040; // L3
    if (b1 & 0x80) m |= 0x0080; // R3
    if (b2 & 0x02) m |= 0x0020; // touchpad click -> BACK
    s.buttons = m;
    s.lt = l2;
    s.rt = r2;
    s.lx = axis(r[b], false);
    s.ly = axis(r[b + 1], true);
    s.rx = axis(r[b + 2], false);
    s.ry = axis(r[b + 3], true);
    return true;
}

void start(void (*log)(const char *))
{
    std::lock_guard<std::mutex> g(g_mu);
    if (log) g_log = log;
    if (g_started) return;
    g_started = true;
    std::thread([] {
        std::set<std::wstring> rejected;
        for (;;) {
            scan(rejected);
            Sleep(2000);
        }
    }).detach();
}

int poll(State *out, int max)
{
    std::lock_guard<std::mutex> g(g_mu);
    int n = 0;
    for (Dev *d : g_devs)
        if (d->alive && n < max) out[n++] = d->st;
    return n;
}

} // namespace pspad
