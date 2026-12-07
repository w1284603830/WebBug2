// The Xbox time-stamp counter. XAPI's QueryPerformanceCounter is a bare `rdtsc` and its
// QueryPerformanceFrequency a constant 733,333,333 Hz (the Xbox CPU clock); the game's own timer helpers
// make the same assumption. On a PC `rdtsc` ticks at the host clock (3-5 GHz), so everything the game
// times in seconds (fades, blur ramps) ran several times too fast. These patches return a 733.33 MHz
// counter derived from the host performance counter instead. The game's calibrated timer (FUN_00180c00,
// which measures raw `rdtsc` against QueryPerformanceCounter) then calibrates itself correctly.
#include "timing.h"

#include <atomic>

#include "common.h"
#include "xbe.h"

#include <cmath>
#include <cstring>

namespace {

constexpr uint64_t XBOX_TSC_HZ = 733333333;

uint64_t host_frequency()
{
    static const uint64_t frequency = [] {
        LARGE_INTEGER value;
        QueryPerformanceFrequency(&value);
        return static_cast<uint64_t>(value.QuadPart);
    }();
    return frequency;
}

uint64_t to_xbox_ticks(uint64_t host_ticks)
{
    const uint64_t hz = host_frequency();
    return host_ticks / hz * XBOX_TSC_HZ + host_ticks % hz * XBOX_TSC_HZ / hz;
}

std::atomic<bool> g_clock_paused{false}, g_clock_resync{false}; // timing_pause (the port's pause menu)

// The gameplay clock limits steps after a host sleep or debugger break. While the port's pause menu is open it stands
// still, and the time the menu was open never reaches the game (no long first step after it closes).
uint64_t xbox_tsc()
{
    const int64_t freq = (int64_t)host_frequency();
    static SRWLOCK lock = SRWLOCK_INIT;
    static int64_t last_host, game; // host counts
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    AcquireSRWLockExclusive(&lock);
    if (!last_host) game = last_host = now.QuadPart;
    if (g_clock_resync.exchange(false)) last_host = now.QuadPart;
    int64_t step = now.QuadPart - last_host;
    if (step > 0) {
        if (!g_clock_paused) game += step < freq ? step : freq;
        last_host = now.QuadPart;
    }
    uint64_t t = (uint64_t)game;
    ReleaseSRWLockExclusive(&lock);
    if (step > 2 * freq)
        logf("timing: the clock jumped %.1f s (the PC slept?); the game sees 1 s", (double)step / freq);
    return to_xbox_ticks(t);
}

// XAPI QueryPerformanceCounter (0x232da), stdcall
BOOL __stdcall xapi_QueryPerformanceCounter(LARGE_INTEGER *p)
{
    p->QuadPart = (LONGLONG)xbox_tsc();
    return TRUE;
}

BOOL __stdcall xmv_QueryPerformanceCounter(LARGE_INTEGER *p)
{
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    p->QuadPart = (LONGLONG)to_xbox_ticks((uint64_t)now.QuadPart);
    return TRUE;
}

struct Patch {
    uint32_t addr;
    uint8_t expect[6];
    size_t expect_len;
    const void *target;
    const char *what;
};

bool patch(const Patch &p)
{
    uint32_t addr = xbe_va(p.addr);
    auto *code = (uint8_t *)(uintptr_t)addr;
    if (memcmp(code, p.expect, p.expect_len) != 0) {
        logf("timing: %s at 0x%08x does not match this build; not patched", p.what, addr);
        return false;
    }
    code[0] = 0xE9;
    int32_t rel = (int32_t)((uintptr_t)p.target - (addr + 5));
    memcpy(code + 1, &rel, 4);
    return true;
}

} // namespace

void timing_pause(bool on)
{
    g_clock_paused = on;
    if (!on) g_clock_resync = true;
}

extern "C" uint64_t __cdecl sm2_xbox_tsc() { return xbox_tsc(); }

// Replaces `0F 31 89 44 24 0C` (rdtsc; mov [esp+0xc], eax) at 0x0034EC6C with `call sm2_rdtsc_thunk; nop`.
// Stores low 32 bits into caller's [esp+0xc] (= [esp+0x10] here) and leaves high 32 bits in edx for 0x0034EC72.
__declspec(naked) void sm2_rdtsc_thunk()
{
    __asm {
        push ecx
        call sm2_xbox_tsc
        pop ecx
        mov [esp + 0x10], eax
        ret
    }
}

void install_sm2_timing_patches()
{
    const Patch p = {0x00390ACC, {0x8B, 0x4C, 0x24, 0x04, 0x0F, 0x31}, 6, (const void *)&xapi_QueryPerformanceCounter,
                     "QueryPerformanceCounter"};
    bool ok = patch(p);
    logf("timing: SM2 QueryPerformanceCounter %s 733.33 MHz (host QPC based)", ok ? "now ticks at" : "NOT patched to");

    // XMV callers of QueryPerformanceCounter: use unclamped host clock so long audio packets don't clamp to 1s.
    const uint32_t calls[] = {0x0040FCED, 0x004103A9};
    bool xmv_ok = true;
    for (uint32_t site : calls) {
        const auto *code = reinterpret_cast<const uint8_t *>(xbe_va(site));
        uint32_t relative;
        memcpy(&relative, code + 1, sizeof relative);
        if (code[0] != 0xE8 || xbe_va(site) + 5 + relative != xbe_va(p.addr)) {
            logf("timing: SM2 XMV clock call at 0x%08x does not match this build", site);
            xmv_ok = false;
            break;
        }
    }
    if (xmv_ok) {
        for (uint32_t site : calls) {
            const uint32_t addr = xbe_va(site);
            auto *code = reinterpret_cast<uint8_t *>(addr);
            const uint32_t relative = (uint32_t)(reinterpret_cast<uintptr_t>(&xmv_QueryPerformanceCounter) - (addr + 5));
            memcpy(code + 1, &relative, sizeof relative);
            FlushInstructionCache(GetCurrentProcess(), code, 5);
        }
        logf("timing: SM2 XMV clock calls use the continuous host clock");
    }

    // Bare rdtsc in SM2 frame timer at 0x0034EC6C (rdtsc; mov [esp+0xc], eax).
    static const uint8_t rdtsc_expect[6] = {0x0F, 0x31, 0x89, 0x44, 0x24, 0x0C};
    const uint32_t rdtsc_va = xbe_va(0x0034EC6C);
    auto *rc = reinterpret_cast<uint8_t *>(rdtsc_va);
    if (memcmp(rc, rdtsc_expect, 6) == 0) {
        rc[0] = 0xE8;
        int32_t rel = (int32_t)(reinterpret_cast<uintptr_t>(&sm2_rdtsc_thunk) - (rdtsc_va + 5));
        memcpy(rc + 1, &rel, 4);
        rc[5] = 0x90;
        FlushInstructionCache(GetCurrentProcess(), rc, 6);
        logf("timing: SM2 frame timer bare rdtsc at 0x%08x patched to 733.33 MHz", rdtsc_va);
    } else {
        logf("timing: SM2 bare rdtsc at 0x%08x does not match this build; not patched", rdtsc_va);
    }
}
