// Shared declarations for blackrt.dll: config, logging, shutdown, symbols.
#pragma once

#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>
#include "sm2_camera.h"
#include "sm2_mousecam.h"
#include "sm2_prompts.h"

typedef LONG NTSTATUS;

// NTSTATUS values used by the HLE kernel (Xbox uses the NT values).
constexpr NTSTATUS XSTATUS_SUCCESS = 0x00000000;
constexpr NTSTATUS XSTATUS_ALERTED = 0x00000101;
constexpr NTSTATUS XSTATUS_TIMEOUT = 0x00000102;
constexpr NTSTATUS XSTATUS_PENDING = 0x00000103;
constexpr NTSTATUS XSTATUS_USER_APC = 0x000000C0;
constexpr NTSTATUS XSTATUS_NO_MORE_FILES = (NTSTATUS)0x80000006;
constexpr NTSTATUS XSTATUS_UNSUCCESSFUL = (NTSTATUS)0xC0000001;
constexpr NTSTATUS XSTATUS_NOT_IMPLEMENTED = (NTSTATUS)0xC0000002;
constexpr NTSTATUS XSTATUS_INVALID_HANDLE = (NTSTATUS)0xC0000008;
constexpr NTSTATUS XSTATUS_INVALID_PARAMETER = (NTSTATUS)0xC000000D;
constexpr NTSTATUS XSTATUS_NO_MEMORY = (NTSTATUS)0xC0000017;
constexpr NTSTATUS XSTATUS_ACCESS_DENIED = (NTSTATUS)0xC0000022;
constexpr NTSTATUS XSTATUS_BUFFER_TOO_SMALL = (NTSTATUS)0xC0000023;
constexpr NTSTATUS XSTATUS_OBJECT_TYPE_MISMATCH = (NTSTATUS)0xC0000024;
constexpr NTSTATUS XSTATUS_OBJECT_NAME_INVALID = (NTSTATUS)0xC0000033;
constexpr NTSTATUS XSTATUS_OBJECT_NAME_NOT_FOUND = (NTSTATUS)0xC0000034;
constexpr NTSTATUS XSTATUS_OBJECT_NAME_COLLISION = (NTSTATUS)0xC0000035;
constexpr NTSTATUS XSTATUS_OBJECT_PATH_NOT_FOUND = (NTSTATUS)0xC000003A;
constexpr NTSTATUS XSTATUS_NOT_SUPPORTED = (NTSTATUS)0xC00000BB;
constexpr NTSTATUS XSTATUS_INVALID_DEVICE_REQUEST = (NTSTATUS)0xC0000010;

#define NT_OK(s) ((NTSTATUS)(s) >= 0)

struct Config {
    std::wstring xbe_path;     // game\default.xbe
    std::wstring game_dir;     // directory holding default.xbe = \Device\CdRom0
    std::wstring port_dir;     // sm2.exe's folder: the port's own files (savedata, sm2.ini, sm2.log, cache, perf)
    std::wstring hdd_dir;      // host folder backing \Device\Harddisk0\PartitionN (default port_dir\savedata)
    std::wstring log_path;     // default port_dir\sm2.log
    std::wstring symbols_path; // optional functions.csv for crash reports
    std::wstring screenshot_dir; // --screenshot: PNG frames go here
    bool trace = false;        // log every kernel call, not just the first of each kind
    bool movie_trace = false;  // --movie-trace: player, audio, file and movie-surface progress
    bool verbose = false;      // --verbose: the whole log on the console too (default: only logc lines)
    bool strict = false;       // stop at the first call to an unimplemented kernel function
    bool multicore = false;    // default: pin to one CPU like the Xbox
    int game_cpu = -1;         // --game-cpu N: the logical CPU for the game threads (default: first CPU of the last core)
    bool skip_videos = false;  // dev: unskippable videos are replaced by the 9-second logo video
    uint32_t shot_every = 60;  // --screenshot cadence in frames
    uint32_t shot_start = 0;   // --shot-start: no cadence screenshots before this many seconds
    unsigned debug_frame_end = 0; // --debug-frame N-M: last frame of a traced range (0 = single frame)
    float gamma = 1.0f;        // output gamma applied when presenting (F7/F8 adjust it live)
    float scale = 3.0f;        // render resolution = Xbox resolution x scale (any factor, e.g. 2.25 = 1080 lines)
    int render_w = 0, render_h = 0; // --resolution WxH or H: the picture's render size instead of a scale
    bool render_native = false;     // --resolution native: render at the window's (or screen's) size
    float render_factor = 1.0f;     // with native: render at this multiple of the window
    std::wstring rescale_at;        // tests: --rescale-at "S:factor,..." = native at that factor from S seconds
    int window_w = 0, window_h = 0; // window client size; 0 = fit the screen
    // 16:9 (ini widescreen, --widescreen): the game's 640x480 buffers shown 16:9 (anamorphic host targets, 16:9
    // window, EEPROM widescreen bit) with the cameras widened and the 2D narrowed back to shape (d3d/widescreen.cpp).
    bool widescreen = false;   // default: the original 4:3 picture
    int widescreen_next = -1;  // the in-game menu's choice for the next start (saved to sm2.ini); -1 = unchanged
    bool ws_audit = false;     // --ws-audit: log every kind of 2D draw / camera / 3D target and the 16:9 decision
    unsigned photo_test = 0;   // --photo-test N (tests): at frame N run the game's photo capture (with --debug-frame N)
    bool rt_sync = true;       // render targets read back when the CPU touches their memory (d3d/rt_sync.h); --no-rt-sync
    bool rt_sync_test = false; // --rt-sync-test (tests, with --photo-test N): the photo's memory read/written by the CPU
    bool fullscreen = false;   // --fullscreen: start borderless fullscreen
    bool timer_vblank = false; // --timer-vblank: free-running 59.94 Hz vblank instead of following the display
    bool display_vblank = false; // --display-vblank (tests): follow the display even with --background
    bool effects_native = false; // the small effect buffers at their Xbox size (ini effectsnative); default: render scale
    bool seam_fill = true;     // fill hairline cracks between geometry pieces (ini seamfill, --no-seamfill)
    int anisotropy = 8;        // anisotropic filtering of the game's textures: 0 (off) 2 4 8 16 (ini anisotropy, --anisotropy N)
    bool known_build = false;  // the XBE is the Japanese build the address tables were made for
    bool supported_build = false;
    std::wstring game_override; // --game-override: files there replace the game's of the same relative path
    // Tests (sm2_testlog.cpp, tools/regress.py). All off unless given; none changes how the game runs.
    std::wstring game_ini;      // --game-ini FILE: replaces the disc's data\game.ini (also with a language folder in use)
    unsigned hang_s = 10;       // --hang S: no frame for S seconds (3x before the first) is logged as a hang; 0 = off
    bool hang_exit = false;     // --hang-exit: and the run stops with exit code 6
    std::wstring text_log;      // --text-log FILE: each string the game draws, the frame it appears and disappears
    std::wstring coverage;      // --coverage FILE: at the exit, the calls of each replaced library and kernel function
    std::wstring press_file;    // --press-file (tests): presses and screenshot requests appended by a driver
    int cpu_priority = 1;      // ini cpu_priority, --cpu-priority N: 0 normal, 1 above normal (default), 2 high: the process class
    bool fast_loading = true; // ini fast_loading, --(no-)fast-loading: the stream thread wakes on read completion (sm2_patches.cpp)
    bool fps60 = false;        // ini fps60, --60fps: the game's own 59.94 Hz frame lock (sm2_patches.cpp)
    bool reverb = true;        // mix the I3DL2 reverb send (--no-reverb to compare)
    float reverb_gain = 1.0f;  // --reverb-gain: overall reverb level
    int speakers = 2;          // --speakers: 2 stereo (default, any device), 6 5.1 (real surround speakers only); from the start
    bool background = false;   // --background (tests): window minimised without focus, audio muted
    bool splash = false;       // --splash (tests): the credits card before the game also with --background
    std::wstring wav_path;     // --wav: record the mixer output (16-bit stereo 48 kHz)
    std::wstring rawvideo;     // --rawvideo: the shown picture as raw BGRX frames (from --shot-start, --clip-seconds)
    uint32_t clip_seconds = 4;
    // Output gain after the game's gamma ramp (F5/F6 adjust it live). The ramp (d3d/device.cpp, ramp_texture)
    // already doubles the framebuffer like the Xbox's video DAC did (BLACK's art uses 0x80 = full brightness).
    float gain = 1.0f;
    bool ramp = true;          // apply the game's gamma ramp (fades, brightness); --no-ramp = identity
    bool aa = true;            // post-process anti-aliasing on the final picture (--no-aa; aa_method: FXAA or SMAA)
    int aa_method = 2;         // ini aa_method, --aa fxaa|smaa: 1 FXAA, 2 SMAA-style morphological (d3d/device.cpp)
    bool motion_blur = true;   // ini motion_blur, --no-motion-blur: the game's full-screen blur (off = game.ini flag 86)
    bool dof = false;          // ini dof, --dof: depth of field before the HUD (d3d/device.cpp)
    bool info_only = false;    // print XBE info and exit
    bool force = false;        // run even if the XBE is not the build the address tables were made for
    bool mouse_look = false;
    bool ui_mouse = true;      // native menus and keyboard name entry
    sm2prompt::Mode prompt_icons = sm2prompt::Mode::Auto;
    // 16:9 HUD layout (ini hud_edge / hud_scale / hud_show; no effect in 4:3): the corner widgets move from the 4:3
    // centre (hud_edge 0, the original) to the 16:9 edges (1), at hud_scale times their size; hud_show = 0 hides them
    float hud_edge = 1.0f;  // 0..1
    float hud_scale = 1.0f; // 0.7..1.3
    bool hud_show = true;
    std::wstring test_bindings; // explicit background fixture, bind_ and padmap_ only
    sm2mouse::Tuning mouse_camera;
    bool crosshair = true;
    bool web_aim_crosshair = true;
    // Camera framing in the ordinary follow, swing and crawl views (ini cam_framing / cam_distance). Cutscenes and the
    // lock-on camera keep the game's own framing. 0 = original (looks at the waist), 1 = raised (look point above the
    // head, Spider-Man in the lower third), 2 = over the right shoulder; cam_distance multiplies the follow distance.
    int cam_framing = 1;       // 0..2
    float cam_distance = 1.0f; // 0.8..1.5
    sm2camera::Options camera_options;
    bool mouse_trace = false;
    bool web_shots = false; // opt-in test captures of the three reticle states
    bool mouse_invert = false; // mouse up looks down
    // controllers (input/xinput.cpp; the game has its own invert and vibration options)
    float pad_deadzone = 0.0f;   // radial dead zone of both sticks, 0..0.3 of full travel (0 = only the game's own)
    float pad_rs_sens = 1.0f;    // right stick (camera) sensitivity 0.5..2.0: the stick's travel scaled, clamped
    bool toggle_sprint = false;  // LT (sprint / modifier): one press starts, the next stops (keyboard and controller)
    bool toggle_swing = false;   // RT (swing): the same
    bool mute_unfocused = false; // silence while another window is in front (audio/output.cpp)
    bool fps_overlay = false;    // frame rate in the picture's corner (sm2_menu.cpp osd_frame)
    std::string game_language = "en";
    std::string game_path;     // sm2.ini game_path (UTF-8): the folder the launcher's setup chose (main.cpp)
    float volume = 1.0f;          // master volume 0..1
    bool startup_menu = false;    // disabled for SM2 PC port milestone 1
    bool port_menu = true;        // ini pause_menu = port | game, --pause-menu: START in gameplay opens the port's pause menu (sm2_menu.cpp)
    bool title_menu = true;       // with port_menu: the port's menu over the game's title (--background: only with --title-menu)
    bool pages_menu = true;       // with port_menu: the port's pages over the game's shop, results and message boxes (--background: only with --pages-menu)
    // Batch 3 UI: PC-rendered Chinese subtitles (backdrop/size/position) and redrawn tutorial card / loading screen.
    // All off by default in --background so 4:3 r1 baselines stay untouched unless opted in with --sub-modern / --batch3-ui.
    int sub_bg = 1;               // ini sub_bg: 0 off (outline/shadow), 1 translucent box, 2 dark box
    int sub_size = 1;             // ini sub_size: 0 small, 1 standard, 2 large
    int sub_pos = 1;              // ini sub_pos: 0 low, 1 standard, 2 high
    bool sub_modern = true;       // PC Direct2D subtitle renderer (--background: only with --sub-modern)
    bool batch3_ui = true;        // PC Direct2D tutorial card & loading screen (--background: only with --batch3-ui)
    unsigned timeout_s = 0;    // exit after N seconds (0 = never)
    float speed = 1.0f;        // tests: --speed N runs the emulated vblank (the game's frame clock) N times faster
    uint32_t watch[4] = {};    // --watch: hardware write breakpoints (Xbox addresses)
    int watch_count = 0;
    uint32_t probe[16] = {};   // --probe: log each time execution reaches these addresses
    int probe_count = 0;
    uint32_t probe_str_mask = 0; // --probe-str: these probes log the C string their first argument points to
    unsigned debug_draws = 0;  // --debug-draws: describe the first N draws
    unsigned debug_frame = 0;  // --debug-frame: describe every draw of this frame
    std::wstring press_script; // --press: "frame:button,frame:button" scripted controller input
    std::wstring perf_at;      // --perf-at S:D: record performance for D seconds from S seconds after the first frame
    std::wstring uv_log;       // --uv-log FILE: the texels each 2D sprite samples (for texture audits)
    std::wstring memdump;      // --memdump [*]ADDR:SIZE:F1,F2,...: raw memory to the --screenshot dir at those frames
    unsigned watch_pad = 0;    // --watch-pad N: from frame N, log game code that reads the right stick (DR3)
    uint32_t watch_read = 0;   // --watch-read [w][*]ADDR[+OFF]: with --watch-pad, watch these 4 bytes instead
    uint32_t watch_read_off = 0; // (* = ADDR holds a pointer, read when the watch starts; w = writes only)
    bool watch_read_deref = false, watch_write_only = false;
};
extern Config g_cfg;
extern DWORD_PTR g_game_cpu; // affinity of the threads that run game code (0 = any, --multicore)
extern uint32_t g_pad_watch; // address DR3 watches for --watch-pad (input/xinput.cpp), 0 = off
extern std::atomic<uint32_t> g_frame_count; // frames presented so far (d3d/device.cpp)

// Logging: every line goes to the log file and the console, prefixed with time and host thread id.
void log_init(const std::wstring &path);
void logf(const char *fmt, ...); // the log file (and the console with --verbose)
void logv(const char *fmt, va_list ap);
void logc(const char *fmt, ...); // the log file and the console: startup, setup errors, exit, crashes
[[noreturn]] void fatal(const char *fmt, ...);
std::string narrow(const std::wstring &w);
std::wstring widen(const std::string &s);
std::string sha256_hex(const void *data, size_t size);
std::wstring host_full_path(const std::wstring &p); // absolute (kernel/k_file.cpp)

// Request process exit; the host main thread performs it.
void request_exit(int code, const char *why);
bool exit_requested();

// Test logs (sm2_testlog.cpp): --text-log and --coverage. Install before the game starts; frame from D3DDevice_Swap;
// finish at the exit (writes what is still open).
void testlog_install();
void testlog_frame(uint32_t frame);
void testlog_finish();
uint32_t *coverage_slot(const char *name); // a counter for one replaced library function (d3d/dispatch.cpp thunks)
// Test actions inside the game (sm2_gamedo.cpp): --game-do, --game-watch. Frame from D3DDevice_Swap (game thread).
bool gamedo_parse(const std::wstring &spec);
bool gamewatch_parse(const std::wstring &spec);
void gamedo_frame(uint32_t frame);
void sm2_effects_frame(); // sm2_patches.cpp: motion_blur -> the game's flag 86, at each Swap
void splash_first_swap(); // sm2_splash.cpp: the translation group's credits card, from the game's first D3DDevice_Swap
bool kextra_init();        // kernel/k_extra.cpp: the KeTickCount clock
uint32_t kio_apcs_this_thread(); // kernel/k_extra.cpp: I/O completion routines run on this thread so far

// Address -> "name+off" using functions.csv if it was loaded (crash reports and hook logs).
void symbols_load(const std::wstring &csv_path);
std::string sym_name(uint32_t addr);
bool sym_function(uint32_t addr, std::string *name, uint32_t *start); // the function containing addr, if known

// Call counts for --coverage (sm2_testlog.cpp). Constant-initialised, so a function-local static one needs no guard;
// it joins the list at its first count.
struct CallCounter {
    const char *name;
    std::atomic<uint32_t> n;
    CallCounter *next;
};
void call_counter_register(CallCounter *c);
inline void call_counter_hit(CallCounter &c)
{
    if (c.n.fetch_add(1, std::memory_order_relaxed) == 0) call_counter_register(&c);
}

// Kernel call tracing: first call of each function is always logged; with --trace every call. Counted for --coverage.
#define KTRACE(fmt, ...)                                                                    \
    do {                                                                                    \
        static CallCounter s_cc_{__func__, {0}, nullptr};                                   \
        call_counter_hit(s_cc_);                                                            \
        static std::atomic<bool> s_seen_{false};                                            \
        if (g_cfg.trace || !s_seen_.exchange(true))                                         \
            logf("[k] %s(" fmt ")%s", __func__, ##__VA_ARGS__, g_cfg.trace ? "" : "  <first call>"); \
    } while (0)

// One-shot note about a partially implemented path.
#define KNOTE_ONCE(fmt, ...)                                     \
    do {                                                         \
        static std::atomic<bool> s_noted_{false};                \
        if (!s_noted_.exchange(true)) logf("[k] note: " fmt, ##__VA_ARGS__); \
    } while (0)
