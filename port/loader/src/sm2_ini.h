// sm2.ini, the part the loader (settings.cpp, into Config g_cfg) and the launcher (launcher.cpp, into its Settings)
// share: how each key is read and checked, and the file's layout. Both structs use the same member names, so these
// templates serve both; a key added here reaches the game, the in-game menu and the launcher together.
#pragma once
#include "sm2_camera.h"
#include "sm2_mousecam.h"
#include "sm2_prompts.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace sm2ini {

// The window sizes the launcher offers ({0, 0} = auto: the largest that fits the screen). A size keeps its place
// when the picture shape changes (the launcher's list and the in-game menu's restart both convert this way).
inline constexpr int kWindowCount = 7;
inline constexpr int kWindows43[kWindowCount][2] = {{0, 0},      {960, 720},   {1280, 960}, {1440, 1080},
                                                    {1600, 1200}, {1920, 1440}, {2560, 1920}};
inline constexpr int kWindows169[kWindowCount][2] = {{0, 0},      {1280, 720},  {1600, 900}, {1920, 1080},
                                                     {2560, 1440}, {3200, 1800}, {3840, 2160}};

// The window size for the other picture shape: the same place in the lists, else the same height.
inline void convert_window(bool to_wide, int *w, int *h)
{
    const int(*from)[2] = to_wide ? kWindows43 : kWindows169, (*to)[2] = to_wide ? kWindows169 : kWindows43;
    for (int i = 1; i < kWindowCount; i++)
        if (*w == from[i][0] && *h == from[i][1]) {
            *w = to[i][0];
            *h = to[i][1];
            return;
        }
    *w = to_wide ? *h * 16 / 9 : *h * 4 / 3;
}

// Keys of BLACK's and Fatal Frame II's settings an older ini may still carry: dropped on the next save.
inline bool obsolete(const std::string &k)
{
    static const char *const kOld[] = {"fps", "language", "aim_hold", "cheat_unlock",
                                       "cheat_god", "cheat_ammo", "cheat_damage", "autoaim", "reloadblur", "fast_menus",
                                       "weapon_buffers_mb", "lean_angle", "lean_offset", "sprint", "fov", "skipanymovie",
                                       "frame_interp", "ui_scale", "foreign_saves", "camera_hold", "pad_sens_x", "pad_sens_y"};
    for (const char *o : kOld)
        if (k == o) return true;
    return k.rfind("key_", 0) == 0;
}

// Anisotropic filtering levels the settings offer (0 = off: the game's own linear filtering, as on the Xbox).
inline constexpr int kAnisotropy[5] = {0, 2, 4, 8, 16};
inline int snap_anisotropy(int a) { return a >= 16 ? 16 : a >= 8 ? 8 : a >= 4 ? 4 : a >= 2 ? 2 : 0; }
inline int step_anisotropy(int a, int d) // the next level up or down (wraps)
{
    int i = 0;
    for (int k = 0; k < 5; k++)
        if (kAnisotropy[k] == snap_anisotropy(a)) i = k;
    return kAnisotropy[(i + d + 5) % 5];
}

// One "key = value" line into s. False for keys that are not these (the pad_ lines of ff2_keys, the launcher's
// own, other programs'). Values out of range are clamped; unknown words leave the setting as it was.
inline bool camera_number(const char *text, float low, float high, float &out)
{
    char *end;
    float value = std::strtof(text, &end);
    if (end == text || *end || !std::isfinite(value)) return false;
    out = std::clamp(value, low, high);
    return true;
}

// game_path: the folder holding the game's files, written by the launcher's setup (empty = game\ beside the program
// or up to 4 folders above it). The value may hold spaces, so it is read from the whole line, before the
// "key = word" lines; UTF-8.
inline bool game_path_line(const char *line, std::string &out)
{
    auto blank = [](char c) { return c == ' ' || c == '\t'; };
    const char *p = line;
    while (blank(*p)) p++;
    if (strncmp(p, "game_path", 9)) return false;
    p += 9;
    while (blank(*p)) p++;
    if (*p != '=') return false;
    p++;
    while (blank(*p)) p++;
    std::string v = p;
    while (!v.empty() && (blank(v.back()) || v.back() == '\n' || v.back() == '\r')) v.pop_back();
    out = v;
    return true;
}

template <class S> bool parse(S &s, const std::string &k, const char *val)
{
    float v = (float)atof(val); // the C runtime's default "C" locale: '.' decimals
    if (k == "game_language") {
        if (!strcmp(val, "en") || !strcmp(val, "ja") || !strcmp(val, "zh-Hant") || !strcmp(val, "zh-Hans")) s.game_language = val;
    } else if (k == "render") {
        s.render_native = !strcmp(val, "native");
        s.render_h = s.render_native ? 0 : std::clamp(atoi(val), 0, 8192);
        s.render_w = 0;
        if (s.render_h && s.render_h < 240) s.render_h = 0;
    } else if (k == "render_factor") s.render_factor = std::clamp(v, 0.5f, 2.0f);
    else if (k == "scale") s.scale = std::clamp(v, 0.5f, 8.0f);
    else if (k == "window") {
        int w = 0, h = 0;
        if (sscanf_s(val, "%dx%d", &w, &h) == 2 && w >= 320 && h >= 240) { s.window_w = w; s.window_h = h; }
        else s.window_w = s.window_h = 0; // auto: the largest 4:3 (16:9 in widescreen) size that fits the screen
    }
    else if (k == "widescreen") s.widescreen = v != 0;
    else if (k == "hud_edge") camera_number(val, 0.0f, 1.0f, s.hud_edge);
    else if (k == "hud_scale") camera_number(val, 0.7f, 1.3f, s.hud_scale);
    else if (k == "hud_show") {
        if (!strcmp(val, "0") || !strcmp(val, "1")) s.hud_show = val[0] == '1';
    }
    else if (k == "sub_bg") s.sub_bg = std::clamp(atoi(val), 0, 2);
    else if (k == "sub_size") s.sub_size = std::clamp(atoi(val), 0, 2);
    else if (k == "sub_pos") s.sub_pos = std::clamp(atoi(val), 0, 2);
    else if (k == "fullscreen") s.fullscreen = v != 0;
    else if (k == "aa") s.aa = v != 0;
    else if (k == "aa_method") {
        if (!strcmp(val, "fxaa") || !strcmp(val, "smaa")) s.aa_method = !strcmp(val, "smaa") ? 2 : 1;
    }
    else if (k == "motion_blur") s.motion_blur = v != 0;
    else if (k == "dof") s.dof = v != 0;
    else if (k == "seamfill") s.seam_fill = v != 0;
    else if (k == "effectsnative") s.effects_native = v != 0;
    else if (k == "anisotropy") s.anisotropy = snap_anisotropy(atoi(val));
    else if (k == "fps60") s.fps60 = v != 0;
    else if (k == "fast_loading") s.fast_loading = v != 0;
    else if (k == "cpu_priority") s.cpu_priority = std::clamp(atoi(val), 0, 2);
    else if (k == "gain") s.gain = std::clamp(v, 0.5f, 3.0f);
    else if (k == "gamma") s.gamma = std::clamp(v, 0.5f, 3.0f);
    else if (k == "volume") s.volume = std::clamp(v, 0.0f, 1.0f);
    else if (k == "reverb") s.reverb = v != 0;
    else if (k == "reverb_gain") s.reverb_gain = std::clamp(v, 0.0f, 8.0f);
    else if (k == "speakers") s.speakers = !strcmp(val, "5.1") ? 6 : 2; // "auto" (before 0.1.17) is stereo now
    else if (k == "startup_menu") s.startup_menu = v != 0;
    else if (k == "mouse_look") s.mouse_look = v != 0;
    else if (k == "ui_mouse") {
        if (!strcmp(val, "0") || !strcmp(val, "1")) s.ui_mouse = val[0] == '1';
    }
    else if (k == "prompt_icons") sm2prompt::parse(val, s.prompt_icons);
    else if (k == "cam_framing") sm2camera::parse_framing(val, s.cam_framing);
    else if (k == "cam_distance") camera_number(val, sm2camera::kMinDistance, sm2camera::kMaxDistance, s.cam_distance);
    else if (k == "cam_projection") sm2camera::parse_projection(val, s.camera_options.projection);
    else if (k == "cam_view") camera_number(val, 75, 110, s.camera_options.view);
    else if (k == "crosshair_y") camera_number(val, 20, 70, s.camera_options.crosshair_y);
    else if (k == "cam_turn_speed") camera_number(val, 90, 1440, s.camera_options.turn_speed);
    else if (k == "cam_face") {
        if (!strcmp(val, "0") || !strcmp(val, "1")) s.camera_options.face = val[0] == '1';
    }
    else if (k == "crosshair") {
        if (!strcmp(val, "0") || !strcmp(val, "1")) s.crosshair = val[0] == '1';
    }
    else if (k == "web_aim") {
        if (!strcmp(val, "game") || !strcmp(val, "crosshair")) s.web_aim_crosshair = !strcmp(val, "crosshair");
    }
    else if (k == "mouse_angle_scale") camera_number(val, 0.1f, 6.0f, s.mouse_camera.scale);
    else if (k == "mouse_recenter") sm2mouse::parse_mode(val, s.mouse_camera.recenter);
    else if (k == "mouse_recenter_idle_s") camera_number(val, 0.0f, 60.0f, s.mouse_camera.idle_seconds);
    else if (k == "mouse_recenter_move_s") camera_number(val, 0.0f, 60.0f, s.mouse_camera.move_seconds);
    else if (k == "mouse_recenter_deg_s") camera_number(val, 1.0f, 360.0f, s.mouse_camera.degrees_per_second);
    else if (k == "mouse_invert") s.mouse_invert = v != 0;
    else if (k == "pad_deadzone") camera_number(val, 0.0f, 0.3f, s.pad_deadzone);
    else if (k == "pad_rs_sens") camera_number(val, 0.5f, 2.0f, s.pad_rs_sens);
    else if (k == "toggle_sprint") s.toggle_sprint = v != 0;
    else if (k == "toggle_swing") s.toggle_swing = v != 0;
    else if (k == "mute_unfocused") s.mute_unfocused = v != 0;
    else if (k == "fps_overlay") s.fps_overlay = v != 0;
    else return false;
    return true;
}

// The shared part of the file, in its order. The window and the picture shape are passed in: the loader writes the
// shape the in-game menu chose for the next start (and a window of that shape). The caller adds the other lines after it.
template <class S> void write(FILE *f, const S &s, int window_w, int window_h, bool widescreen,
                              bool (*cli_override)(const char *) = nullptr)
{
    const auto persist = [cli_override](const char *key) { return !cli_override || !cli_override(key); };
    fprintf(f, "# Spider-Man 2 PC port settings (written by SM2Launcher.exe; command-line flags override them)\n");
    fprintf(f, "# en = the original English, zh-Hans = Simplified Chinese (needs lang\\zh-Hans)\n");
    fprintf(f, "game_language = %s\n", s.game_language.c_str());
    fprintf(f, "# the folder with the game's files (default.xbe); empty = game\\ beside the program or above it\n");
    fprintf(f, "game_path = %s\n", s.game_path.c_str());
    fprintf(f, "# render = native (the window's size x render_factor) | scale (480 lines x scale) | a height in lines\n");
    if (s.render_native) fprintf(f, "render = native\n");
    else if (s.render_h) fprintf(f, "render = %d\n", s.render_h);
    else fprintf(f, "render = scale\n");
    fprintf(f, "render_factor = %.2f\nscale = %.3f\n", s.render_factor, s.scale);
    if (window_w && window_h) fprintf(f, "window = %dx%d\n", window_w, window_h);
    else fprintf(f, "window = auto\n");
    fprintf(f, "# 1 = 16:9 picture (wider view; menus and HUD keep their shape), 0 = the original 4:3\n");
    fprintf(f, "widescreen = %d\n", widescreen ? 1 : 0);
    if (persist("hud_edge")) fprintf(f, "hud_edge = %.2f\n", s.hud_edge);
    if (persist("hud_scale")) fprintf(f, "hud_scale = %.2f\n", s.hud_scale);
    if (persist("hud_show")) fprintf(f, "hud_show = %d\n", s.hud_show ? 1 : 0);
    if (persist("sub_bg")) fprintf(f, "sub_bg = %d\n", s.sub_bg);
    if (persist("sub_size")) fprintf(f, "sub_size = %d\n", s.sub_size);
    if (persist("sub_pos")) fprintf(f, "sub_pos = %d\n", s.sub_pos);
    fprintf(f, "fullscreen = %d\naa = %d\nseamfill = %d\neffectsnative = %d\n", s.fullscreen ? 1 : 0, s.aa ? 1 : 0,
            s.seam_fill ? 1 : 0, s.effects_native ? 1 : 0);
    fprintf(f, "# anti-aliasing method when aa = 1: smaa (sharper edges, text stays crisp) or fxaa\n");
    if (persist("aa_method")) fprintf(f, "aa_method = %s\n", s.aa_method == 1 ? "fxaa" : "smaa");
    fprintf(f, "# motion_blur: the game's own full-screen blur (1 = as the original); dof: depth of field (0 = off, as the original)\n");
    if (persist("motion_blur")) fprintf(f, "motion_blur = %d\n", s.motion_blur ? 1 : 0);
    if (persist("dof")) fprintf(f, "dof = %d\n", s.dof ? 1 : 0);
    fprintf(f, "# anisotropic filtering of the game's textures (less shimmer on ground and walls seen at a slant): 0 = off, 2, 4, 8, 16\n");
    fprintf(f, "anisotropy = %d\n", s.anisotropy);
    fprintf(f, "# 1 = the game's own 60 fps mode (59.94 Hz frame lock; the game steps by the clock), 0 = the original 30\n");
    fprintf(f, "fps60 = %d\n", s.fps60 ? 1 : 0);
    fprintf(f, "# 1 = the stream thread reads the next chunk as soon as one arrives (faster loading), 0 = the Xbox's 30 ms wait\n");
    if (persist("fast_loading")) fprintf(f, "fast_loading = %d\n", s.fast_loading ? 1 : 0);
    fprintf(f, "# the game's CPU priority against other programs: 0 = normal, 1 = above normal (default), 2 = high\n");
    if (persist("cpu_priority")) fprintf(f, "cpu_priority = %d\n", s.cpu_priority);
    fprintf(f, "gamma = %.2f\ngain = %.2f\n", s.gamma, s.gain);
    fprintf(f, "volume = %.2f\nreverb = %d\nreverb_gain = %.2f\n", s.volume, s.reverb ? 1 : 0, s.reverb_gain);
    fprintf(f, "# stereo (every sound on any device: headphones, speakers, TV) or 5.1 (only with real surround speakers)\n");
    fprintf(f, "speakers = %s\n", s.speakers == 6 ? "5.1" : "stereo");
    fprintf(f, "startup_menu = %d\n", s.startup_menu ? 1 : 0);
    fprintf(f, "# Raw mouse counts x 0.0008 radians x mouse_angle_scale. Hold Alt to release the mouse.\n");
    fprintf(f, "mouse_look = %d\nmouse_angle_scale = %.4g\nmouse_invert = %d\n", s.mouse_look ? 1 : 0, s.mouse_camera.scale, s.mouse_invert ? 1 : 0);
    fprintf(f, "ui_mouse = %d\n", s.ui_mouse ? 1 : 0);
    fprintf(f, "# controllers: pad_deadzone 0..0.3 (both sticks), pad_rs_sens 0.5..2 (right stick); toggle_*: one press on, the next off\n");
    if (persist("pad_deadzone")) fprintf(f, "pad_deadzone = %.2f\n", s.pad_deadzone);
    if (persist("pad_rs_sens")) fprintf(f, "pad_rs_sens = %.2f\n", s.pad_rs_sens);
    if (persist("toggle_sprint")) fprintf(f, "toggle_sprint = %d\n", s.toggle_sprint ? 1 : 0);
    if (persist("toggle_swing")) fprintf(f, "toggle_swing = %d\n", s.toggle_swing ? 1 : 0);
    if (persist("mute_unfocused")) fprintf(f, "mute_unfocused = %d\n", s.mute_unfocused ? 1 : 0);
    if (persist("fps_overlay")) fprintf(f, "fps_overlay = %d\n", s.fps_overlay ? 1 : 0);
    if (persist("prompt_icons")) fprintf(f, "prompt_icons = %s\n", sm2prompt::names[static_cast<int>(s.prompt_icons)]);
    if (persist("cam_framing")) fprintf(f, "cam_framing = %s\n", sm2camera::kFramings[s.cam_framing]);
    if (persist("cam_distance")) fprintf(f, "cam_distance = %.2f\n", s.cam_distance);
    if (persist("cam_projection")) fprintf(f, "cam_projection = %s\n", sm2camera::kProjections[static_cast<int>(s.camera_options.projection)]);
    if (persist("cam_view")) fprintf(f, "cam_view = %.2f\n", s.camera_options.view);
    if (persist("crosshair_y")) fprintf(f, "crosshair_y = %.2f\n", s.camera_options.crosshair_y);
    fprintf(f, "# cam_face turns toward the crosshair on attacks and web shots; cam_turn_speed is a legacy setting\n");
    if (persist("cam_face")) fprintf(f, "cam_face = %d\n", s.camera_options.face ? 1 : 0);
    if (persist("cam_turn_speed")) fprintf(f, "cam_turn_speed = %.2f\n", s.camera_options.turn_speed);
    fprintf(f, "crosshair = %d\nweb_aim = %s\n", s.crosshair ? 1 : 0, s.web_aim_crosshair ? "crosshair" : "game");
    fprintf(f, "# off | delayed | original. Delayed requires both mouse idle time and continuous travel.\n");
    fprintf(f, "mouse_recenter = %s\nmouse_recenter_idle_s = %.6g\nmouse_recenter_move_s = %.6g\nmouse_recenter_deg_s = %.6g\n",
            sm2mouse::kModes[static_cast<int>(s.mouse_camera.recenter)], s.mouse_camera.idle_seconds,
            s.mouse_camera.move_seconds, s.mouse_camera.degrees_per_second);
}

} // namespace sm2ini
