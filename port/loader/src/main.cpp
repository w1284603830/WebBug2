// blackrt.dll entry: BlackMain is called by black.exe (the address-space stub) and never returns.
#include "common.h"

#include <algorithm>
#include <vector>

#include "d3d/dispatch.h"
#include "hooks.h"
#include "image.h"
#include "timing.h"
#include "settings.h"
#include "sm2_patches.h"
#include "sm2_menu.h"
#include "sm2_uimouse.h"
#include "sm2_uimouse_test.h"
#include "audio/output.h"
#include "input/gamepads.h"
#include "sm2_ini.h"
#include "kernel/ktable.h"
#include "d3d/compiler.h"
#include "kernel/xboxkrnl.h"
#include "xbe.h"
#include "xthread.h"

#include <bcrypt.h>
#include <psapi.h>
#include <shellapi.h>

namespace {

// The build the address tables (D3D/DSound/XPP hook lists, expected fs patch count) were made for.
// Spider-Man 2 (World, Treyarch 2004-05-18), default.xbe.
const char kKnownXbeSha256[] = "e8353bf6d975b281a77c5f41f49bb9a05e9e82db93bfa8ba73af0c424a4313af";
std::string g_lang_xbe_sha256; // a language folder's patched XBE (made from the World build): its expected hash
constexpr int kKnownFsPatchCount = 34; // Spider-Man 2 (World): 34 fs-relative instructions

HANDLE g_exit_event;
std::atomic<int> g_exit_code{-1};
std::atomic<bool> g_restart_requested; // the in-game menu asked for a restart (language change)
Xbe g_xbe;

// black.exe is a Windows-subsystem program, so a double-click shows only the game window. Started from a command
// prompt it attaches to that console for the short summary (logc lines, --help, --info); output redirected to a file
// or pipe by the parent stays there. False when there is nowhere to print.
bool console_init()
{
    if (_fileno(stdout) >= 0) return true; // the parent passed a file or pipe
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return false;
    FILE *f = nullptr;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
    fputs("\n", stdout); // the prompt does not wait for a windowed program: start below it
    return true;
}

bool g_console;

void usage()
{
    static const char kUsage[] =
           "Spider-Man 2 PC port " SM2_VERSION "\n"
           "usage: sm2.exe [options] [path\\to\\default.xbe | game folder]\n"
           "Settings are kept in sm2.ini; options override it.\n"
           "  --fullscreen      start in borderless fullscreen (Alt+Enter switches while playing)\n"
           "  --window WxH      window client size (default: largest 4:3 size that fits the screen)\n"
           "  --scale K         render at K x the Xbox resolution, 0.5-8 (default 3 = 1920x1440)\n"
           "  --resolution R    render size instead of --scale: WxH, H (width from the aspect) or native (the window)\n"
           "  --gamma G         output gamma after the game's ramp (default 1.0; >1 brighter)\n"
           "  --gain K          output gain after the game's gamma ramp (default 1.0)\n"
           "  --no-aa           no anti-aliasing; --aa smaa|fxaa: the method (default smaa)\n"
           "  --no-motion-blur  without the game's full-screen motion blur\n"
           "  --fps-overlay     frame rate in the picture's corner (ini fps_overlay; F12 saves a screenshot)\n"
           "  --hud-edge F --hud-scale F --hud-show 0|1   16:9 HUD position (0..1), size (0.7..1.3), visibility\n"
           "  --cam-framing original|raised|shoulder   follow camera framing (default raised)\n"
           "  --cam-distance F   follow distance multiplier, 0.80-1.50 (default 1.00)\n"
           "  --cam-view DEG --cam-projection auto|native|horplus   4:3 equivalent view, 75-110 (90)\n"
           "  --crosshair-y PCT --cam-face 0|1  aim height (40); face crosshair on attacks and web shots (1)\n"
           "  --cam-raised-distance F --cam-target-up M --cam-height M   raised profile overrides\n"
           "  --no-seamfill     do not fill hairline cracks between geometry pieces\n"
           "  --anisotropy <n>  anisotropic filtering of the game's textures: 0 (off), 2, 4, 8 (default) or 16\n"
           "  --no-ramp         ignore the game's gamma ramp\n"
           "  --speakers M      stereo (default) or 5.1\n"
           "  --no-reverb       do not mix the room reverb; --reverb-gain K: its level (default 1.0)\n"
           "  --hdd <dir>       host folder for the Xbox hard disk (saved games; default savedata next to sm2.exe)\n"
           "  --log <file>      log file (default sm2.log next to sm2.exe)\n"
           "  --verbose         print the whole log on the console too\n"
           "tests and debugging:\n"
           "  --info            print the XBE structure and exit\n"
           "  --background      start minimised without focus, audio muted, sm2.ini neither read nor written\n"
           "  --splash          show the credits card before the game also with --background (with --screenshot:\n"
           "                    splash_in/hold/out.png)\n"
           "  --pause-menu port|game  START in gameplay opens the port's pause menu (default; --background: game) or the game's own\n"
           "  --menu-script \"S:step,...\" (tests) the port's pause menu, S seconds after the first frame: open close up\n"
           "                    down left right ok back tab+ tab- reset pad mouse move:X:Y click:X:Y shot (menu_NN.png)\n"
           "  --title-menu      (tests) the port's menu over the game's title also with --background (the script's\n"
           "                    steps go to it while it is up; the game's buttons are held back)\n"
           "  --pages-menu      (tests) the port's pages over the game's shop, results and message boxes also with\n"
           "                    --background (the script's steps go to them while one is up)\n"
           "  --timeout <sec>   exit after this many seconds\n"
           "  --press F:btn,... controller buttons for 10 frames, or 2s:a*300 for a timed press in ms\n"
           "  --mouse \"F:dx,dy[,buttons[,wheel]];...\" raw counts once at Present frame F, like --press\n"
           "                    button mask for that frame: L=1 R=2 M=4 X1=8 X2=16; wheel in notches\n"
           "  --mouse-look | --mouse-look-off   enable or disable direct mouse camera (also in background)\n"
           "  --ui-mouse-enabled 1|0  mouse on native menus and keyboard name entry (default 1)\n"
           "  --test-ui-window FILE   hidden foreground-input test, client pixels (requires --background)\n"
           "  --ui-mouse \"F:move:X:Y;F:click:X:Y;F:rclick;F:wheel:N;F:type:TEXT;F:backspace;F:enter\"\n"
           "                    native UI test at Present F, 1080-line canvas; down:X:Y / move:X:Y / up drag the map\n"
           "  --mouse-angle-scale N | --mouse-invert   angular sensitivity multiplier or invert vertical look\n"
           "  --mouse-recenter off|delayed|original    delayed waits for idle mouse and continuous travel\n"
           "  --crosshair 1|0   show the mouse reticle (default 1)\n"
           "  --prompt-icons auto|keyboard|playstation|xbox|original  device prompts (background default: original)\n"
           "  --test-bindings FILE   background-only keyboard/controller binding fixture\n"
           "  --web-aim crosshair|game   mouse web targeting (default crosshair)\n"
           "  --mouse-trace     log mouse input, camera, web selection, shot endpoints and reticle state\n"
           "  --web-shots       save normal, target and firing frames in --screenshot (tests)\n"
           "  --press-file <f>  scripted controller/screenshot commands; background mouse:dx,dy[,mask] appends a raw event\n"
           "                    (f12 = the player's screenshot key)\n"
           "  --screenshot <dir> save frames as PNG; --shot-every N frames (default 60), --shot-start S seconds\n"
           "  --game-override <dir> files there replace the game's of the same relative path\n"
           "  --game-ini <file> (tests) replaces the game's data\\game.ini (its developer options), also with --lang\n"
           "  --hang <sec>      watchdog: no frame for this long (3x before the first) is logged as a hang with every\n"
           "                    thread's state (default 10, 0 = off); --hang-exit (tests): then stop with exit code 6\n"
           "  --text-log <file> (tests) each string the game draws: the frame it appears and the frame it is gone\n"
           "  --coverage <file> (tests) at the exit, the calls of each replaced library function and kernel function\n"
           "  --game-do \"F:cmd;...\" (tests) at frame F: pos | warp X Y Z | get NAME[*N] | set NAME V | call NAME(ARGS) V..\n"
           "  --game-watch \"NAME[*N],...\" (tests) log those script globals (or pos) whenever they change\n"
           "  --symbols <csv>   functions.csv for names in logs\n"
           "  --trace           log every kernel call; --trace-d3d: every D3D call\n"
           "  --debug-draws <n> describe the first n draws; --debug-frame <f> describe every draw of frame f\n"
           "  --strict          stop at the first call to an unimplemented kernel function\n"
           "  --multicore       do not pin the process to one CPU; --game-cpu N: run the game threads on CPU N\n"
           "  --perf-at S:D     record performance for D seconds from S seconds after the first frame (perf\\)\n"
           "  --timer-vblank    vblank from a 59.94 Hz timer instead of the display's refresh\n"
           "  --force           run an XBE other than the known World build\n";
    if (g_console) fputs(kUsage, stdout);
    else if (!g_cfg.background) MessageBoxW(nullptr, widen(kUsage).c_str(), L"Spider-Man 2 - command-line options", MB_OK);
}

// sm2.ini's game_path, read before the other settings (they load once the game is found): absolute, or relative to
// the port folder; empty when unset.
std::wstring ini_game_path(const std::wstring &port_dir)
{
    FILE *f = nullptr;
    if (_wfopen_s(&f, (port_dir + L"\\sm2.ini").c_str(), L"r") || !f) return {};
    std::string v;
    char line[2048];
    while (fgets(line, sizeof line, f))
        if (sm2ini::game_path_line(line, v)) break;
    fclose(f);
    if (v.empty()) return {};
    std::wstring w = widen(v);
    bool absolute = w.size() >= 2 && (w[1] == L':' || (w[0] == L'\\' && w[1] == L'\\'));
    return absolute ? w : port_dir + L"\\" + w;
}

bool parse_args()
{
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring target;
    bool pause_menu_given = false; // --pause-menu / --menu-script
    bool title_menu_given = false; // --title-menu
    bool pages_menu_given = false; // --pages-menu
    bool sub_modern_given = false; // --sub-modern
    bool batch3_ui_given = false;  // --batch3-ui
    bool ui_script_given = false;
    bool prompt_icons_given = false;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        auto next = [&](std::wstring &out) {
            if (i + 1 >= argc) return false;
            out = argv[++i];
            return true;
        };
        if (a == L"--info") g_cfg.info_only = true;
        else if (a == L"--trace") g_cfg.trace = true;
        else if (a == L"--movie-trace") g_cfg.movie_trace = true;
        else if (a == L"--verbose") g_cfg.verbose = true;
        else if (a == L"--trace-d3d") g_trace_d3d = true;
        else if (a == L"--screenshot") { if (!next(g_cfg.screenshot_dir)) return false; }
        else if (a == L"--watch") {
            std::wstring v;
            if (!next(v) || g_cfg.watch_count >= 4) return false;
            g_cfg.watch[g_cfg.watch_count++] = (uint32_t)wcstoul(v.c_str(), nullptr, 16);
        } else if (a == L"--debug-frame") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.debug_frame = (unsigned)_wtoi(v.c_str());
            size_t dash = v.find(L'-');
            if (dash != std::wstring::npos) g_cfg.debug_frame_end = (unsigned)_wtoi(v.c_str() + dash + 1);
        } else if (a == L"--no-rt-sync") {
            g_cfg.rt_sync = false;
        } else if (a == L"--rt-sync-test") {
            g_cfg.rt_sync_test = true;
        } else if (a == L"--photo-test") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.photo_test = (unsigned)_wtoi(v.c_str());
        } else if (a == L"--watch-read") {
            std::wstring v;
            if (!next(v)) return false;
            const wchar_t *q = v.c_str();
            if (*q == L'w') { g_cfg.watch_write_only = true; q++; }
            if (*q == L'*') { g_cfg.watch_read_deref = true; q++; }
            wchar_t *end = nullptr;
            g_cfg.watch_read = (uint32_t)wcstoul(q, &end, 16);
            if (end && *end == L'+') g_cfg.watch_read_off = (uint32_t)wcstoul(end + 1, nullptr, 16);
        } else if (a == L"--watch-pad") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.watch_pad = (unsigned)_wtoi(v.c_str());
        } else if (a == L"--memdump") {
            if (!next(g_cfg.memdump)) return false;
        } else if (a == L"--uv-log") {
            if (!next(g_cfg.uv_log)) return false;
        } else if (a == L"--press") {
            if (!next(g_cfg.press_script)) return false;
        } else if (a == L"--debug-draws") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.debug_draws = (unsigned)_wtoi(v.c_str());
        } else if (a == L"--probe") {
            std::wstring v;
            if (!next(v) || g_cfg.probe_count >= 16) return false;
            g_cfg.probe[g_cfg.probe_count++] = (uint32_t)wcstoul(v.c_str(), nullptr, 16);
        } else if (a == L"--probe-str") {
            std::wstring v;
            if (!next(v) || g_cfg.probe_count >= 16) return false;
            g_cfg.probe_str_mask |= 1u << g_cfg.probe_count;
            g_cfg.probe[g_cfg.probe_count++] = (uint32_t)wcstoul(v.c_str(), nullptr, 16);
        }
        else if (a == L"--strict") g_cfg.strict = true;
        else if (a == L"--multicore") g_cfg.multicore = true;
        else if (a == L"--game-cpu") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.game_cpu = _wtoi(v.c_str());
        }
        else if (a == L"--skip-videos") g_cfg.skip_videos = true;
        else if (a == L"--fullscreen") { g_cfg.fullscreen = true; settings_mark_cli("fullscreen"); }
        else if (a == L"--widescreen") { g_cfg.widescreen = true; settings_mark_cli("widescreen"); }
        // Flags of Fatal Frame II features removed on 2026-12-07 (frame interpolation, foreign saves): accepted and
        // ignored, so older test scripts keep running.
        else if (a == L"--frame-interp" || a == L"--no-frame-interp" || a == L"--strict-saves") {}
        else if (a == L"--interp-dump") {
            std::wstring v;
            if (!next(v)) return false;
        }
        else if (a == L"--cpu-priority") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.cpu_priority = std::clamp(_wtoi(v.c_str()), 0, 2);
            settings_mark_cli("cpu_priority");
        }
        else if (a == L"--fast-loading") { g_cfg.fast_loading = true; settings_mark_cli("fast_loading"); }
        else if (a == L"--no-fast-loading") { g_cfg.fast_loading = false; settings_mark_cli("fast_loading"); }
        else if (a == L"--60fps") { g_cfg.fps60 = true; settings_mark_cli("fps60"); }
        else if (a == L"--30fps") { g_cfg.fps60 = false; settings_mark_cli("fps60"); }
        else if (a == L"--no-widescreen") { g_cfg.widescreen = false; settings_mark_cli("widescreen"); }
        else if (a == L"--ws-audit") g_cfg.ws_audit = true;
        else if (a == L"--no-reverb") { g_cfg.reverb = false; settings_mark_cli("reverb"); }
        else if (a == L"--no-ramp") g_cfg.ramp = false;
        else if (a == L"--no-aa") { g_cfg.aa = false; settings_mark_cli("aa"); }
        else if (a == L"--aa") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.aa = true;
            g_cfg.aa_method = v == L"fxaa" ? 1 : 2;
            settings_mark_cli("aa");
            settings_mark_cli("aa_method");
        }
        else if (a == L"--no-motion-blur") { g_cfg.motion_blur = false; settings_mark_cli("motion_blur"); }
        else if (a == L"--motion-blur") { g_cfg.motion_blur = true; settings_mark_cli("motion_blur"); }
        else if (a == L"--fps-overlay") { g_cfg.fps_overlay = true; settings_mark_cli("fps_overlay"); }
        else if (a == L"--no-seamfill") { g_cfg.seam_fill = false; settings_mark_cli("seamfill"); }
        else if (a == L"--anisotropy") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.anisotropy = sm2ini::snap_anisotropy(_wtoi(v.c_str()));
            settings_mark_cli("anisotropy");
        }
        else if (a == L"--rescale-at") { if (!next(g_cfg.rescale_at)) return false; }
        else if (a == L"--speakers") {
            settings_mark_cli("speakers");
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.speakers = v == L"5.1" ? 6 : 2;
        }
        else if (a == L"--reverb-gain") {
            settings_mark_cli("reverb_gain");
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.reverb_gain = (float)_wtof(v.c_str());
            if (g_cfg.reverb_gain < 0.0f || g_cfg.reverb_gain > 8.0f) g_cfg.reverb_gain = 1.0f;
        }
        else if (a == L"--background") g_cfg.background = true;
        else if (a == L"--splash") g_cfg.splash = true;
        else if (a == L"--pause-menu") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.port_menu = v != L"game";
            pause_menu_given = true;
            settings_mark_cli("pause_menu");
        } else if (a == L"--menu-script") {
            std::wstring v;
            if (!next(v) || !sm2menu::parse_script(v)) return false;
            g_cfg.port_menu = pause_menu_given = true;
        } else if (a == L"--title-menu") title_menu_given = true;
        else if (a == L"--pages-menu") pages_menu_given = true;
        else if (a == L"--sub-modern") sub_modern_given = true;
        else if (a == L"--batch3-ui") batch3_ui_given = true;
        else if (a == L"--sub-bg") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.sub_bg = std::clamp(_wtoi(v.c_str()), 0, 2);
            settings_mark_cli("sub_bg");
        } else if (a == L"--sub-size") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.sub_size = std::clamp(_wtoi(v.c_str()), 0, 2);
            settings_mark_cli("sub_size");
        } else if (a == L"--sub-pos") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.sub_pos = std::clamp(_wtoi(v.c_str()), 0, 2);
            settings_mark_cli("sub_pos");
        }
        else if (a == L"--wav") { if (!next(g_cfg.wav_path)) return false; }
        else if (a == L"--rawvideo") { if (!next(g_cfg.rawvideo)) return false; }
        else if (a == L"--clip-seconds") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.clip_seconds = (uint32_t)_wtoi(v.c_str());
        }
        else if (a == L"--game-override") {
            if (!next(g_cfg.game_override)) return false;
        } else if (a == L"--game-ini") {
            if (!next(g_cfg.game_ini)) return false;
        } else if (a == L"--text-log") {
            if (!next(g_cfg.text_log)) return false;
        } else if (a == L"--coverage") {
            if (!next(g_cfg.coverage)) return false;
        } else if (a == L"--game-do") {
            std::wstring v;
            if (!next(v) || !gamedo_parse(v)) return false;
        } else if (a == L"--game-watch") {
            std::wstring v;
            if (!next(v) || !gamewatch_parse(v)) return false;
        } else if (a == L"--hang") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.hang_s = (unsigned)_wtoi(v.c_str());
        } else if (a == L"--hang-exit") {
            g_cfg.hang_exit = true;
        } else if (a == L"--press-file") {
            if (!next(g_cfg.press_file)) return false;
        }
        else if (a == L"--timer-vblank") g_cfg.timer_vblank = true;
        else if (a == L"--display-vblank") g_cfg.display_vblank = true;
        else if (a == L"--perf-at") {
            if (!next(g_cfg.perf_at)) return false;
        }
        else if (a == L"--gamma") {
            settings_mark_cli("gamma");
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.gamma = (float)_wtof(v.c_str());
            if (g_cfg.gamma < 0.2f || g_cfg.gamma > 5.0f) g_cfg.gamma = 1.0f;
        } else if (a == L"--scale") {
            settings_mark_cli("render");
            settings_mark_cli("scale");
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.scale = (float)_wtof(v.c_str());
            if (g_cfg.scale < 0.5f || g_cfg.scale > 8.0f) g_cfg.scale = 3.0f;
        } else if (a == L"--resolution") {
            settings_mark_cli("render");
            std::wstring v;
            if (!next(v)) return false;
            if (v == L"native") g_cfg.render_native = true;
            else {
                size_t x = v.find_first_of(L"xX");
                if (x == std::wstring::npos) g_cfg.render_h = _wtoi(v.c_str()); // height only: width from the aspect
                else {
                    g_cfg.render_w = _wtoi(v.c_str());
                    g_cfg.render_h = _wtoi(v.c_str() + x + 1);
                }
                if (g_cfg.render_h < 240 || g_cfg.render_h > 8192) g_cfg.render_w = g_cfg.render_h = 0;
            }
        } else if (a == L"--window") {
            settings_mark_cli("window");
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.window_w = _wtoi(v.c_str());
            size_t x = v.find_first_of(L"xX");
            g_cfg.window_h = x == std::wstring::npos ? 0 : _wtoi(v.c_str() + x + 1); // 0: from the aspect
        } else if (a == L"--gain") {
            settings_mark_cli("gain");
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.gain = (float)_wtof(v.c_str());
            if (g_cfg.gain < 0.2f || g_cfg.gain > 5.0f) g_cfg.gain = 1.0f;
        } else if (a == L"--shot-every") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.shot_every = _wtoi(v.c_str()) > 0 ? (uint32_t)_wtoi(v.c_str()) : 60;
        } else if (a == L"--shot-start") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.shot_start = (uint32_t)_wtoi(v.c_str());
        }
        else if (a == L"--force") g_cfg.force = true;
        else if (a == L"--ui-mouse-enabled") {
            std::wstring v;
            if (!next(v) || (v != L"0" && v != L"1")) return false;
            g_cfg.ui_mouse = v == L"1";
            settings_mark_cli("ui_mouse");
        } else if (a == L"--test-ui-window") {
            std::wstring v;
            if (!next(v) || !sm2ui::window_test::load(v)) return false;
        } else if (a == L"--ui-mouse") {
            std::wstring v;
            if (!next(v) || !sm2ui::parse_script(v)) return false;
            ui_script_given = true;
        } else if (a == L"--mouse") {
            std::wstring v;
            if (!next(v) || !sm2mouse::parse_script(v)) return false;
        } else if (a == L"--mouse-look" || a == L"--mouse-look-off") {
            g_cfg.mouse_look = a == L"--mouse-look"; settings_mark_cli("mouse_look");
        } else if (a == L"--prompt-icons") {
            std::wstring v;
            if (!next(v) || !sm2prompt::parse(narrow(v).c_str(), g_cfg.prompt_icons)) return false;
            prompt_icons_given = true;
            settings_mark_cli("prompt_icons");
        } else if (a == L"--cam-framing") {
            std::wstring v;
            if (!next(v) || !sm2camera::parse_framing(narrow(v), g_cfg.cam_framing)) return false;
            settings_mark_cli("cam_framing");
        } else if (a == L"--cam-distance") {
            std::wstring v;
            if (!next(v) || !sm2ini::camera_number(narrow(v).c_str(), sm2camera::kMinDistance,
                                                     sm2camera::kMaxDistance, g_cfg.cam_distance)) return false;
            settings_mark_cli("cam_distance");
        } else if (a == L"--cam-trace") {
            sm2camera::enable_trace();
        } else if (a == L"--cam-view" || a == L"--cam-projection" || a == L"--crosshair-y" ||
                   a == L"--cam-face" || a == L"--cam-turn-speed") {
            std::wstring v;
            if (!next(v)) return false;
            auto word = narrow(v);
            auto &c = g_cfg.camera_options;
            if (a == L"--cam-view" && !sm2ini::camera_number(word.c_str(), 75, 110, c.view)) return false;
            if (a == L"--cam-projection" && !sm2camera::parse_projection(word, c.projection)) return false;
            if (a == L"--crosshair-y" && !sm2ini::camera_number(word.c_str(), 20, 70, c.crosshair_y)) return false;
            if (a == L"--cam-turn-speed" && !sm2ini::camera_number(word.c_str(), 90, 1440, c.turn_speed)) return false;
            if (a == L"--cam-face") {
                if (word != "0" && word != "1") return false;
                c.face = word == "1";
            }
            std::string key = narrow(a.substr(2));
            std::replace(key.begin(), key.end(), '-', '_');
            settings_mark_cli(key.c_str());
        } else if (a.starts_with(L"--cam-")) {
            std::wstring v;
            if (!next(v) || !sm2camera::parameter(a, v.c_str())) return false;
        } else if (a == L"--hud-edge" || a == L"--hud-scale") {
            std::wstring v;
            if (!next(v)) return false;
            const bool edge = a == L"--hud-edge";
            if (!sm2ini::camera_number(narrow(v).c_str(), edge ? 0.0f : 0.7f, edge ? 1.0f : 1.3f,
                                         edge ? g_cfg.hud_edge : g_cfg.hud_scale)) return false;
            settings_mark_cli(edge ? "hud_edge" : "hud_scale");
        } else if (a == L"--hud-show") {
            std::wstring v;
            if (!next(v) || (v != L"0" && v != L"1")) return false;
            g_cfg.hud_show = v == L"1";
            settings_mark_cli("hud_show");
        } else if (a == L"--test-bindings") {
            if (!next(g_cfg.test_bindings)) return false;
        } else if (a == L"--crosshair" || a == L"--web-aim") {
            std::wstring v;
            if (!next(v)) return false;
            if (a == L"--crosshair") {
                if (v != L"0" && v != L"1") return false;
                g_cfg.crosshair = v == L"1";
                settings_mark_cli("crosshair");
            } else {
                if (v != L"crosshair" && v != L"game") return false;
                g_cfg.web_aim_crosshair = v == L"crosshair";
                settings_mark_cli("web_aim");
            }
        } else if (a == L"--mouse-recenter") {
            std::wstring v;
            if (!next(v) || !sm2mouse::parse_mode(narrow(v), g_cfg.mouse_camera.recenter)) return false;
            settings_mark_cli("mouse_recenter");
        } else if (a == L"--mouse-angle-scale") {
            std::wstring v;
            if (!next(v) || !sm2ini::camera_number(narrow(v).c_str(), 0.1f, 6.0f, g_cfg.mouse_camera.scale)) return false;
            settings_mark_cli("mouse_angle_scale");
        } else if (a == L"--mouse-invert") { g_cfg.mouse_invert = true; settings_mark_cli("mouse_invert"); }
        else if (a == L"--mouse-trace") g_cfg.mouse_trace = true;
        else if (a == L"--web-shots") g_cfg.web_shots = true;
        else if (a == L"--no-startup-menu") { g_cfg.startup_menu = false; settings_mark_cli("startup_menu"); }
        else if (a == L"--lang") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.game_language = narrow(v);
            settings_mark_cli("game_language");
        }
        else if (a == L"--hdd") { if (!next(g_cfg.hdd_dir)) return false; }
        else if (a == L"--log") { if (!next(g_cfg.log_path)) return false; }
        else if (a == L"--symbols") { if (!next(g_cfg.symbols_path)) return false; }
        else if (a == L"--speed") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.speed = (float)_wtof(v.c_str());
            if (!(g_cfg.speed >= 0.25f && g_cfg.speed <= 16.0f)) g_cfg.speed = 1.0f;
        }
        else if (a == L"--timeout") {
            std::wstring v;
            if (!next(v)) return false;
            g_cfg.timeout_s = (unsigned)_wtoi(v.c_str());
        } else if (a == L"--help" || a == L"-h" || a == L"/?") return false;
        else if (!a.empty() && a[0] == L'-') return false;
        else target = a;
    }
    LocalFree(argv);
    // test runs keep the game's own pause screen (the regression baselines) unless they ask for the port's menu
    if (g_cfg.background && !pause_menu_given) g_cfg.port_menu = false;
    // the title's menu holds the game's buttons back: test runs press START on the title themselves unless they ask for it
    if (g_cfg.background && !title_menu_given) g_cfg.title_menu = false;
    if (title_menu_given) g_cfg.port_menu = g_cfg.title_menu = true;
    if (g_cfg.background && !pages_menu_given) g_cfg.pages_menu = false;
    if (pages_menu_given) g_cfg.port_menu = g_cfg.pages_menu = true;
    if (g_cfg.background && !sub_modern_given) g_cfg.sub_modern = false;
    if (sub_modern_given) g_cfg.sub_modern = true;
    if (g_cfg.background && !batch3_ui_given) g_cfg.batch3_ui = false;
    if (batch3_ui_given) g_cfg.batch3_ui = true;
    if (g_cfg.background && !prompt_icons_given) g_cfg.prompt_icons = sm2prompt::Mode::Original;
    if (!g_cfg.background && !g_cfg.test_bindings.empty()) return false;
    if (sm2ui::window_test::enabled() && (!g_cfg.background || g_cfg.fullscreen || ui_script_given)) return false;
    // The port keeps its own files beside sm2.exe (sm2.ini, sm2.log, savedata, lang).
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring exe_path(exe, n);
    g_cfg.port_dir = exe_path.substr(0, exe_path.find_last_of(L"\\/"));
    // No game on the command line: the folder the launcher's setup chose (sm2.ini game_path), else game\ beside
    // sm2.exe or above it. Test runs (--background) read only this line of sm2.ini: where the game is.
    if (target.empty()) {
        std::wstring dir = ini_game_path(g_cfg.port_dir);
        if (!dir.empty() && GetFileAttributesW((dir + L"\\default.xbe").c_str()) != INVALID_FILE_ATTRIBUTES)
            target = dir + L"\\default.xbe";
    }
    if (target.empty()) target = L"game\\default.xbe";
    // Started from a shortcut or another folder: if a relative game path is not found here, look for it
    // from black.exe's own folder upwards (port -> the folder with game; work\run -> work -> project root) and make
    // that folder current, so relative paths given on the command line (--hdd, --log) and notes\ resolve against it.
    bool relative = !(target.size() >= 2 && (target[1] == L':' || (target[0] == L'\\' && target[1] == L'\\')));
    if (relative && GetFileAttributesW(target.c_str()) == INVALID_FILE_ATTRIBUTES) {
        std::wstring dir = exe_path;
        for (int up = 0; up < 4; up++) {
            size_t cut = dir.find_last_of(L"\\/");
            if (cut == std::wstring::npos) break;
            dir.resize(cut);
            if (GetFileAttributesW((dir + L"\\" + target).c_str()) != INVALID_FILE_ATTRIBUTES) {
                SetCurrentDirectoryW(dir.c_str());
                break;
            }
        }
    }
    DWORD attr = GetFileAttributesW(target.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) target += L"\\default.xbe";
    g_cfg.xbe_path = target;
    size_t slash = target.find_last_of(L"\\/");
    g_cfg.game_dir = slash == std::wstring::npos ? L"." : target.substr(0, slash);
    if (g_cfg.hdd_dir.empty()) g_cfg.hdd_dir = g_cfg.port_dir + L"\\savedata";
    if (g_cfg.log_path.empty()) g_cfg.log_path = g_cfg.port_dir + L"\\sm2.log";
    settings_load(); // sm2.ini in the port folder; flags given above keep their values
    if (!g_cfg.background) g_cfg.port_menu = g_cfg.pages_menu = true;
    audio_out::set_volume(g_cfg.volume); // the master volume the launcher sets (sm2.ini volume)
    if (g_cfg.game_language != "en" && g_cfg.game_override.empty()) {
        std::wstring dir = g_cfg.port_dir + L"\\lang\\" + widen(g_cfg.game_language);
        DWORD da = GetFileAttributesW(dir.c_str());
        if (da != INVALID_FILE_ATTRIBUTES && (da & FILE_ATTRIBUTE_DIRECTORY)) g_cfg.game_override = dir;
        else g_cfg.game_language = "en";
    }
    // A language folder can bring its own patched default.xbe (the Chinese build, tools/build_zh.py): used when its
    // manifest.json says it was made from the World build these address tables fit; its hash is checked at load.
    if (!g_cfg.game_override.empty()) {
        std::wstring lx = g_cfg.game_override + L"\\default.xbe", man = g_cfg.game_override + L"\\manifest.json";
        FILE *mf = nullptr;
        if (GetFileAttributesW(lx.c_str()) != INVALID_FILE_ATTRIBUTES && !_wfopen_s(&mf, man.c_str(), L"rb") && mf) {
            std::string text;
            char buf[512];
            size_t got;
            while ((got = fread(buf, 1, sizeof buf, mf)) > 0) text.append(buf, got);
            fclose(mf);
            auto field = [&](const char *key) {
                size_t k = text.find(std::string("\"") + key + "\"");
                if (k == std::string::npos) return std::string();
                size_t a = text.find('"', text.find(':', k) + 1), b = a == std::string::npos ? a : text.find('"', a + 1);
                return a == std::string::npos || b == std::string::npos ? std::string() : text.substr(a + 1, b - a - 1);
            };
            if (field("base_xbe_sha256") == kKnownXbeSha256 && field("xbe_sha256").size() == 64) {
                g_lang_xbe_sha256 = field("xbe_sha256");
                g_cfg.xbe_path = lx;
            }
        }
    }
    if (g_cfg.symbols_path.empty() && GetFileAttributesW(L"notes\\functions.csv") != INVALID_FILE_ATTRIBUTES)
        g_cfg.symbols_path = L"notes\\functions.csv";
    return true;
}

} // namespace

// BCryptHash in one call is Windows 10 only.
std::string sha256_hex(const void *data, size_t size)
{
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    uint8_t digest[32] = {};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return "?";
    bool ok = BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0 &&
              size <= MAXDWORD && BCryptHashData(h, (PUCHAR)data, (ULONG)size, 0) == 0 && BCryptFinishHash(h, digest, 32, 0) == 0;
    if (h) BCryptDestroyHash(h);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) return "?";
    char hex[65];
    for (int i = 0; i < 32; i++) snprintf(hex + i * 2, 3, "%02x", digest[i]);
    return hex;
}

namespace {
// Threads that run game code share one CPU like the single-core Xbox (XAPI/DSound code assumes it); every
// Xbox thread takes this mask in xthread_bind. Host threads (audio mixer and XAudio2, the graphics driver,
// the window) stay free to use the other CPUs, so the game keeping its core busy at 60 fps does not starve
// the sound.
void pin_to_one_cpu()
{
    DWORD_PTR proc = 0, sys = 0;
    GetProcessAffinityMask(GetCurrentProcess(), &proc, &sys);
    // Physical cores (logical CPU masks); hyperthreads of one core share it.
    std::vector<DWORD_PTR> cores;
    DWORD len = 0;
    GetLogicalProcessorInformation(nullptr, &len);
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> info(len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION) + 1);
    if (len && GetLogicalProcessorInformation(info.data(), &len))
        for (DWORD i = 0; i < len / sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION); i++)
            if (info[i].Relationship == RelationProcessorCore && (info[i].ProcessorMask & proc)) cores.push_back(info[i].ProcessorMask & proc);
    DWORD_PTR one = 0, core = 0;
    if (g_cfg.game_cpu >= 0 && g_cfg.game_cpu < (int)(8 * sizeof(DWORD_PTR)) && (proc & ((DWORD_PTR)1 << g_cfg.game_cpu))) {
        one = (DWORD_PTR)1 << g_cfg.game_cpu;
        for (DWORD_PTR c : cores)
            if (c & one) core = c;
    } else if (cores.size() > 1) { // the last core: CPU 0 takes most interrupts and is where Windows puts work first
        core = cores.back();
        one = core & (~core + 1);
    }
    if (!one) one = proc & (~proc + 1); // lowest available CPU
    if (!one) return;
    g_game_cpu = one;
    SetThreadAffinityMask(GetCurrentThread(), one);
    // Keep the core's other hyperthread free: threads created from now on (driver, audio) use the other cores.
    DWORD_PTR sibling = core & ~one;
    if (sibling && (proc & ~core)) SetProcessAffinityMask(GetCurrentProcess(), proc & ~sibling);
    logf("cpu: game threads pinned to CPU mask 0x%lx like the single-core Xbox%s; host threads use the others; --game-cpu N to "
         "choose, --multicore to disable", (unsigned long)one, sibling && (proc & ~core) ? " (its hyperthread sibling left idle)" : "");
}

// Sample on the watchdog thread, never in Swap. The Xbox allocator needs addresses
// below 2 GiB even when the host process has more virtual address space available.
void log_resources(uint32_t frame)
{
    PROCESS_MEMORY_COUNTERS_EX m{};
    DWORD handles = 0;
    HANDLE process = GetCurrentProcess();
    if (!GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS *>(&m), sizeof m) ||
        !GetProcessHandleCount(process, &handles)) return;
    constexpr uintptr_t limit = 0x80000000u;
    uintptr_t free_low = 0, largest = 0;
    for (uintptr_t p = 0; p < limit;) {
        MEMORY_BASIC_INFORMATION info{};
        if (!VirtualQuery(reinterpret_cast<void *>(p), &info, sizeof info) || !info.RegionSize) break;
        const uintptr_t bytes = std::min<uintptr_t>(info.RegionSize, limit - p);
        if (info.State == MEM_FREE) {
            free_low += bytes;
            largest = std::max(largest, bytes);
        }
        p += bytes;
    }
    logf("[resources] frame=%u private_kib=%zu working_set_kib=%zu low_free_kib=%zu largest_low_kib=%zu handles=%lu",
         frame, m.PrivateUsage >> 10, m.WorkingSetSize >> 10, free_low >> 10, largest >> 10, handles);
}

// The host main thread after starting the game: wait for the exit or --timeout, and watch for hangs (from OTOGI 2's
// port). A hang is no frame presented for --hang seconds, three times that before the first frame (with the game's
// NO_LOAD_SCREEN option the first load shows nothing for about 12 s). The game presents during loading screens and
// movies too, so a long gap means a thread stuck in a loop or a wait. The report says where every thread is; with
// --hang-exit (tests) the run then stops with exit code 6, otherwise the watch goes on and logs when frames resume. A
// hang that keeps presenting (a loading screen that never ends) is not one: tools/regress.py looks at the pictures.
// The longest gap of the run is logged at the exit, to keep the limit honest.
void wait_and_watch()
{
    const ULONGLONG start = GetTickCount64();
    const ULONGLONG deadline = g_cfg.timeout_s ? start + g_cfg.timeout_s * 1000ull : ~0ull;
    uint32_t last_frame = g_frame_count.load();
    ULONGLONG last_change = start, worst = 0;
    ULONGLONG next_sample = start + 10000;
    uint32_t worst_frame = 0;
    bool hung = false;
    for (;;) {
        ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            request_exit(5, "timeout");
            dump_threads();
            break;
        }
        if (WaitForSingleObject(g_exit_event, (DWORD)std::min<ULONGLONG>(250, deadline - now)) == WAIT_OBJECT_0) break;
        now = GetTickCount64();
        uint32_t f = g_frame_count.load();
        if (now >= next_sample) {
            next_sample = now + 60000;
            log_resources(f);
        }
        if (sm2menu::modal()) { // the port's pause menu holds the game in D3DDevice_Swap: not a hang
            last_change = now;
            continue;
        }
        if (f != last_frame) {
            ULONGLONG gap = now - last_change;
            if (last_frame && gap > worst) {
                worst = gap;
                worst_frame = f;
            }
            if (hung) logc("watchdog: frames again after %.1f s without one (frame %u)", gap / 1000.0, f);
            hung = false;
            last_frame = f;
            last_change = now;
            continue;
        }
        ULONGLONG limit = g_cfg.hang_s * 1000ull * (last_frame ? 1 : 3);
        if (hung || !g_cfg.hang_s || now - last_change < limit) continue;
        hung = true;
        logc("watchdog: HANG - no frame for %.1f s (last frame %u, %.1f s into the run); thread states in the log",
             (now - last_change) / 1000.0, last_frame, (last_change - start) / 1000.0);
        dump_threads();
        if (g_cfg.hang_exit) {
            request_exit(6, "hang (watchdog)");
            break;
        }
    }
    ULONGLONG open = GetTickCount64() - last_change; // a gap still open at the exit counts too
    if (last_frame && open > worst && !hung) {
        worst = open;
        worst_frame = 0;
    }
    logf("watchdog: longest time without a frame %.2f s%s (limit %u s)", worst / 1000.0,
         worst_frame ? (" (before frame " + std::to_string(worst_frame) + ")").c_str() : " (at the exit)", g_cfg.hang_s);
}

} // namespace

void request_exit(int code, const char *why)
{
    int expected = -1;
    if (g_exit_code.compare_exchange_strong(expected, code)) logc("exit requested: %s (code %d)", why, code);
    if (g_exit_event) SetEvent(g_exit_event);
}

bool exit_requested() { return g_exit_code.load() >= 0; }

void request_restart()
{
    g_restart_requested = true;
    request_exit(0, "restart from the in-game menu");
}

namespace {

bool g_image_mapped; // once true, black.exe's code is gone and BlackMain must not return

// Setup errors a player can fix (no game files, another build): started by a double-click, the console closes with
// the process, so they also get a message box.
void startup_error(const std::string &text)
{
    logc("%s", text.c_str());
    if (!g_cfg.background) MessageBoxW(nullptr, widen(text).c_str(), L"Spider-Man 2 can't start", MB_OK | MB_ICONERROR);
}

int run(void *reserve, unsigned reserve_size)
{
    if (!parse_args()) {
        usage();
        return 2;
    }
    if (g_cfg.info_only) {
        std::string err;
        if (!g_xbe.load(g_cfg.xbe_path, err)) {
            fprintf(stderr, "%s: %s\n", narrow(g_cfg.xbe_path).c_str(), err.c_str());
            return 1;
        }
        printf("File            %s\n", narrow(g_cfg.xbe_path).c_str());
        g_xbe.print_info(&kernel_export_name);
        return 0;
    }

    log_init(g_cfg.log_path);
    g_exit_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    logc("SM2 loader " SM2_VERSION " (sm2rt) - XBE %s, hdd %s, log %s%s%s", narrow(g_cfg.xbe_path).c_str(), narrow(g_cfg.hdd_dir).c_str(),
         narrow(g_cfg.log_path).c_str(), g_cfg.trace ? ", trace" : "", g_cfg.strict ? ", strict" : "");
    logf("address-space stub: reserve %p + 0x%x", reserve, reserve_size);

    std::string err;
    if (!g_xbe.load(g_cfg.xbe_path, err)) {
        wchar_t full[MAX_PATH];
        if (!GetFullPathNameW(g_cfg.xbe_path.c_str(), MAX_PATH, full, nullptr)) wcscpy_s(full, g_cfg.xbe_path.c_str());
        startup_error("cannot load " + narrow(full) + ": " + err + "\n\nPut sm2.exe and sm2rt.dll next to the folder that "
                      "holds the game's files (game\\default.xbe), or give that folder on the command line.");
        return 1;
    }
    std::string title = narrow(g_xbe.title);
    logf("xbe: '%s' title id %08X, base 0x%08x size 0x%x entry 0x%08x, %zu sections, %zu kernel imports", title.c_str(),
         g_xbe.title_id, g_xbe.base, g_xbe.size_of_image, g_xbe.entry, g_xbe.sections.size(), g_xbe.kernel_imports().size());
    std::string hash = sha256_hex(g_xbe.data.data(),g_xbe.data.size());
    bool lang_build = !g_lang_xbe_sha256.empty() && hash == g_lang_xbe_sha256;
    bool known_build = hash == kKnownXbeSha256 || lang_build;
    bool supported_build = known_build;
    g_cfg.known_build = known_build;
    g_cfg.supported_build = supported_build;
    logc("xbe: sha256 %s (%s)", hash.c_str(),
         lang_build ? "the language folder's patched build, made from the World build" : known_build ? "the supported World build" : "UNKNOWN build");
    if (!g_lang_xbe_sha256.empty() && !lang_build)
        logc("xbe: the language folder's default.xbe does not match its manifest.json");
    if (!supported_build && !g_cfg.force) {
        startup_error("This default.xbe is not the supported Spider-Man 2 build (its SHA-256 is " + hash +
                      "). Pass --force to try another build without build-specific hooks.");
        return 1;
    }

    if (!xd3d::compiler_load()) { // Windows 8.1 and newer include it; Windows 8.0 does not (d3d/compiler.cpp)
        startup_error("The Direct3D shader compiler (d3dcompiler_47.dll) is missing. Windows 8.1 and newer include it; on "
                      "Windows 8, install the DirectX End-User Runtime (June 2010) from Microsoft, or update to Windows 8.1.");
        return 1;
    }

    if (!g_cfg.symbols_path.empty()) symbols_load(g_cfg.symbols_path);
    if (!g_cfg.multicore) pin_to_one_cpu();
    // The game threads share one CPU (pin_to_one_cpu); another program's thread on that CPU stops the whole game
    // (35% of the slowest frames' samples were "blocked" with a background program using ~2.6 cores, 2026-12-06).
    // A higher priority class makes Windows run them elsewhere. The game's own thread priorities keep their order.
    {
        static const DWORD kClass[3] = {NORMAL_PRIORITY_CLASS, ABOVE_NORMAL_PRIORITY_CLASS, HIGH_PRIORITY_CLASS};
        static const char *const kName[3] = {"normal", "above normal", "high"};
        BOOL ok = SetPriorityClass(GetCurrentProcess(), kClass[g_cfg.cpu_priority]);
        logf("cpu: process priority %s%s", kName[g_cfg.cpu_priority], ok ? "" : " (refused)");
    }
    if (!kmem_init()) return 1;
    if (!xthread_init_slots()) return 1;
    g_image_mapped = true; // set before mapping: a partial copy also destroys the stub
    if (!image_map(g_xbe)) return 1;
    int patched = patch_fs_accesses(g_xbe);
    if (known_build && patched != kKnownFsPatchCount)
        logf("warning: expected %d fs patches for Spider-Man 2, made %d", kKnownFsPatchCount, patched);
    if (!kernel_resolve_thunks(g_xbe)) return 1;
    if (!kfile_init()) return 1;
    install_crash_handlers();
    install_probes();
    testlog_install(); // --text-log (tests)
    sm2ui::install();
    if (supported_build && !xd3d::install_d3d_hooks()) return 1;
    if (supported_build) install_sm2_timing_patches();
    if (supported_build) install_sm2_patches();

    kextra_init();
    if (!kdpc_init()) {
        logf("could not start the kernel DPC/timer thread");
        return 1;
    }

    logf("starting XBE entry point 0x%08x", g_xbe.entry);
    HANDLE boot = nullptr;
    if (!NT_OK(kthread_create(&boot, nullptr, g_xbe.stack_commit, 0, g_xbe.entry, 0, 0, false, "boot", true))) {
        logf("could not create the boot thread");
        return 1;
    }

    wait_and_watch();
    return g_exit_code.load();
}

} // namespace

extern "C" __declspec(dllexport) int __cdecl BlackMain(void *reserve, unsigned reserve_size)
{
    g_console = console_init();
    int code = run(reserve, reserve_size);
    if (!g_image_mapped) return code; // --info, bad arguments, or failure before the stub was overwritten
    testlog_finish(); // --text-log, --coverage (tests)
    logc("exiting with code %d", code);
    fflush(stdout);
    if (g_restart_requested) {
        // the same command line without --lang X and --(no-)widescreen (the menu's choices are in sm2.ini)
        int n = 0;
        LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &n);
        std::wstring cmd;
        for (int i = 0; argv && i < n; i++) {
            if (!wcscmp(argv[i], L"--lang") && i + 1 < n) { i++; continue; }
            if (g_cfg.widescreen_next >= 0 && (!wcscmp(argv[i], L"--widescreen") || !wcscmp(argv[i], L"--no-widescreen"))) continue;
            if (!cmd.empty()) cmd += L' ';
            cmd += L'"' + std::wstring(argv[i]) + L'"';
        }
        if (argv) LocalFree(argv);
        STARTUPINFOW si = {sizeof si};
        PROCESS_INFORMATION pi = {};
        if (CreateProcessW(nullptr, &cmd[0], nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    gamepads::shutdown(); // rumble off: TerminateProcess runs no exit handlers
    // The caller's code has been replaced by the XBE, and game threads may hold locks: terminate here.
    TerminateProcess(GetCurrentProcess(), (UINT)code);
    for (;;) Sleep(INFINITE);
}
