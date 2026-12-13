// Spider-Man 2 (World build) game patches, in memory only, applied before the XBE entry point runs.
// Addresses and reasons: PC移植_方案与进度.md, sections 一 and 五 (static analysis in work/ida/default.xbe.i64).
//
//  * 60 fps: the game's own frame lock. 0x28E1E5 calls sub_34ED50(dword_4BF938); retail data holds 1 = D3D present
//    interval TWO and NGL rate 29.97. 0 selects interval ONE and 59.94: the engine's own 60 fps mode. The game steps by
//    the wall clock (main loop sub_2BCC50: dt from GetTickCount), so no interpolation and no halved constants are
//    needed. The attract demo (sub_20BAC0) switches to 30 and back to dword_4BF938 by itself.
//  * 16:9: 0x28E0D3 pushes the mask of video modes the game registers (sub_34EFB0): 0x13 = NTSC 4:3, PAL 4:3,
//    480P 4:3. Adding 4 registers "NTSC (640x480) 16x9"; with the EEPROM widescreen bit (kernel/k_misc.cpp) sub_34F660
//    picks it, D3D gets the widescreen present flag and NGL scene setup (sub_3449B0) uses aspect 16/9 instead of 4/3.
//  * Fast loading: the game's stream thread (loop 0x38DF30) issues a 128 KB asynchronous read, then, while any read
//    is still pending, sleeps 30 ms without waking for the completion (0x38DF79: push 1Eh; call Sleep 0x390521) and
//    yields. On the Xbox the DVD took that long anyway; on a PC the data is there at once and each chunk still waited
//    63-95 ms (about 1.3-2 MB/s, kernel trace 2026-12-07). The call goes to stream_sleep, an alertable SleepEx
//    (XAPI 0x3904BD): the read's completion APC wakes it, as an alertable wait would on the Xbox. No busy polling.
//    That alone did not help while the game thread was busy loading: both threads share one CPU (pin_to_one_cpu) at
//    the same priority (the game never sets one), so the woken stream thread waited for the game thread's time slice
//    to end (31 ms; up to 94 ms for the foreground window), and its NtYieldExecution after the sleep handed the CPU
//    back for another slice: two slices per 128 KB chunk (bench 2026-12-07: still 16-18 reads/s during the boot load).
//    stream_sleep therefore also runs the stream thread one priority step above its own (the game thread's) level.
//    It only does bookkeeping (sub_38DE10: pick a request, issue the next read, mark completions; no decompression),
//    and between reads it sleeps, so the game thread keeps the CPU. The yield then has no equal-priority thread to
//    hand the CPU to. Reads from the PC's file cache complete before the sleep starts (their APC runs in the game's
//    own SleepEx(0, TRUE) poll), so a completion since the last sleep skips that sleep once (kio_apcs_this_thread).
//    fast_loading = 0 keeps the original 30 ms wait and priority; it is read on every call, so the menu switch takes
//    effect at once.
#include "sm2_patches.h"

#include "common.h"
#include "sm2_camera.h"
#include "xbe.h"
#include "sm2_menu.h"
#include "sm2_hud.h"
#include "sm2_city_map.h"
#include "sm2_subtitles.h"
#include "sm2_batch3.h"

#include <cstring>

namespace {

bool poke(uint32_t ntsc_va, const void *expect, const void *value, size_t n, const char *what)
{
    uint8_t *p = (uint8_t *)(uintptr_t)xbe_va(ntsc_va);
    if (memcmp(p, expect, n)) {
        logf("sm2: %s: 0x%08x does not match this build; not patched", what, ntsc_va);
        return false;
    }
    memcpy(p, value, n);
    FlushInstructionCache(GetCurrentProcess(), p, n);
    return true;
}

typedef uint32_t(__stdcall *pfn_sleep_ex)(uint32_t ms, int alertable);

uint32_t __stdcall stream_sleep(uint32_t ms) // replaces Sleep(ms) at 0x38DF7B (stdcall, 1 argument, like Sleep)
{
    // only the stream thread gets here: its own priority as created, and the one currently set
    static int s_base = THREAD_PRIORITY_ERROR_RETURN, s_set = THREAD_PRIORITY_ERROR_RETURN;
    static uint32_t s_apcs;
    if (s_base == THREAD_PRIORITY_ERROR_RETURN) s_base = s_set = GetThreadPriority(GetCurrentThread());
    bool fast = g_cfg.fast_loading;
    int want = fast && s_base < THREAD_PRIORITY_HIGHEST ? s_base + 1 : s_base;
    if (want != s_set && SetThreadPriority(GetCurrentThread(), want)) {
        if (s_set == s_base) logf("sm2: fast loading: stream thread priority %d -> %d", s_base, want);
        s_set = want;
    }
    // A read from the PC's file cache completes at once, and its completion routine already ran in the game's own
    // SleepEx(0, TRUE) right after the read was issued (sub_38DE10), before this sleep: nothing would wake it for
    // 30 ms. When a completion ran since the last sleep, the loop goes round again at once to issue the next read.
    // Each such pass needs a new completion, so it never spins.
    uint32_t apcs = kio_apcs_this_thread();
    if (fast && apcs != s_apcs) ms = 0;
    s_apcs = apcs;
    return ((pfn_sleep_ex)(uintptr_t)xbe_va(0x003904BD))(ms, fast ? 1 : 0);
}

void install_fast_loading()
{
    uint8_t *p = (uint8_t *)(uintptr_t)xbe_va(0x0038DF79);
    int32_t rel;
    memcpy(&rel, p + 3, 4);
    if (p[0] != 0x6A || p[1] != 0x1E || p[2] != 0xE8 || xbe_va(0x0038DF7B) + 5 + rel != xbe_va(0x00390521)) {
        logf("sm2: fast loading: the stream thread's Sleep(30) at 0x0038DF79 does not match this build; not patched");
        return;
    }
    rel = (int32_t)((uintptr_t)&stream_sleep - (xbe_va(0x0038DF7B) + 5));
    memcpy(p + 3, &rel, 4);
    FlushInstructionCache(GetCurrentProcess(), p, 7);
    logf("sm2: fast loading: the stream thread wakes when a read completes (%s)", g_cfg.fast_loading ? "on" : "off for now");
}

} // namespace

// The game's full-screen motion blur (0x25BD10, strength from scripts and the hero's state in sub_25BB90) is skipped
// while developer flag 86 (DISABLE_FULLSCREEN_BLUR) is set: options object dword_501450, flags at +4+i, read every
// frame. motion_blur = 0 sets it; 1 puts back what game.ini had (retail: 0, the blur on). Called at each Swap.
void sm2_effects_frame()
{
    static uint32_t s_obj;
    static uint8_t s_ini;
    const uint32_t obj = *(const uint32_t *)(uintptr_t)xbe_va(0x00501450);
    if (!obj) return;
    uint8_t *flag = (uint8_t *)(uintptr_t)(obj + 4 + 86);
    if (obj != s_obj) {
        s_obj = obj;
        s_ini = *flag;
    }
    const uint8_t want = g_cfg.motion_blur ? s_ini : 1;
    if (*flag != want) {
        *flag = want;
        logf("sm2: full-screen motion blur %s", want ? "off (DISABLE_FULLSCREEN_BLUR set)" : "on (as the original)");
    }
}

void install_sm2_patches()
{
    install_fast_loading();
    sm2prompt::install();
    sm2menu::install(); // START in gameplay: the port's pause menu (sm2_menu.cpp)
    if (g_cfg.game_language == "en" && g_cfg.game_override.empty()) sm2subs::english::install();
    else if (g_cfg.game_language.rfind("zh", 0) == 0) sm2subs::install();
    if (g_cfg.batch3_ui && (g_cfg.background || g_cfg.port_menu)) {
        if (sm2batch3::install()) {
            sm2batch3::set_hide_native_tutorial(true);
            sm2batch3::set_hide_native_loading(true);
        }
    }
    if (g_cfg.mouse_look || g_cfg.mouse_trace) sm2mouse::install();
    sm2camera::install();
    sm2map::install();
    if (g_cfg.fps60) {
        const uint32_t was = 1, now = 0;
        if (poke(0x004BF938, &was, &now, 4, "60 fps frame lock")) logf("sm2: 60 fps: the game's frame lock set to 59.94 Hz (present interval ONE)");
    }
    if (g_cfg.widescreen) {
        const uint8_t was[2] = {0x6A, 0x13}, now[2] = {0x6A, 0x17};
        if (poke(0x0028E0D3, was, now, 2, "16:9 video mode")) {
            sm2hud::install();
            logf("sm2: 16:9: the game's NTSC 16x9 video mode registered (scene aspect 16/9, widescreen present flag)");
        }
    }
}
