// Shared Spider-Man 2 launcher and in-game settings.
// Command-line flags win over the file for that session. Test runs (--background) neither read nor write it.
// Lines this file does not know (the launcher's own options, keys of a newer version) are kept when it is saved.
#include "settings.h"

#include "common.h"
#include "sm2_ini.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace {

std::wstring ini_file() { return g_cfg.port_dir.empty() ? L"sm2.ini" : g_cfg.port_dir + L"\\sm2.ini"; }
std::set<std::string> g_cli;          // keys given on the command line
std::vector<std::string> g_unknown;   // "key = value" lines of other programs, written back unchanged
std::mutex g_lock;                    // the in-game menu (render thread) and the exit path may both save
sm2keys::Bindings g_keys;
sm2pad::Map g_padmap;
std::atomic<uint32_t> bindings_version{0};

bool cli(const char *key) { return g_cli.count(key) != 0; }

bool known(const std::string &k, const char *val)
{
    if (k == "pause_menu") { // the loader's own key (the launcher keeps it as an unknown line)
        g_cfg.port_menu = strcmp(val, "game") != 0;
        return true;
    }
    return sm2ini::parse(g_cfg, k, val);
}

} // namespace

uint32_t binding_revision() { return bindings_version.load(std::memory_order_relaxed); }

void settings_mark_cli(const char *key) { g_cli.insert(key); }

sm2keys::Bindings key_bindings()
{
    std::lock_guard<std::mutex> guard(g_lock);
    return g_keys;
}
sm2pad::Map pad_map()
{
    std::lock_guard<std::mutex> guard(g_lock);
    return g_padmap;
}

void settings_load()
{
    if (g_cfg.background && g_cfg.test_bindings.empty()) return;
    FILE *f = nullptr;
    const auto path = g_cfg.background ? g_cfg.test_bindings : ini_file();
    if (_wfopen_s(&f, path.c_str(), L"r") || !f) {
        if (g_cfg.background) logc("[prompts] cannot open test binding fixture %s", narrow(path).c_str());
        return;
    }
    char line[2048];
    while (fgets(line, sizeof line, f)) {
        char key[64] = "", val[256] = "";
        if (!g_cfg.background && sm2ini::game_path_line(line, g_cfg.game_path)) continue;
        if (line[0] == '#' || sscanf_s(line, " %63[^= ] = %255s", key, (unsigned)sizeof key, val, (unsigned)sizeof val) != 2) continue;
        std::string k = key;
        if (g_cfg.background) {
            if (!g_keys.parse(k, val)) g_padmap.parse(k, val);
            continue;
        }
        if (cli(k.c_str())) {
            g_unknown.push_back(k + " = " + val); // the flag wins for this run; the file keeps its value
            continue;
        }
        if (!g_keys.parse(k, val) && !g_padmap.parse(k, val) && !known(k, val) && !sm2ini::obsolete(k))
            g_unknown.push_back(k + " = " + val);
    }
    fclose(f);
    ++bindings_version;
}

namespace {
void write_settings(FILE *f)
{
    bool next_ws = g_cfg.widescreen_next >= 0 ? g_cfg.widescreen_next != 0 : g_cfg.widescreen;
    bool reshape = g_cfg.widescreen_next >= 0 && next_ws != g_cfg.widescreen;
    int ww = g_cfg.window_w, wh = g_cfg.window_h;
    if (reshape && ww && wh) sm2ini::convert_window(next_ws, &ww, &wh);
    sm2ini::write(f, g_cfg, ww, wh, next_ws, cli);
    fprintf(f, "# port = START in gameplay opens the port's pause menu (mouse, options); game = the game's own pause screen\n");
    fprintf(f, "pause_menu = %s\n", g_cfg.port_menu ? "port" : "game");
    if (!g_unknown.empty()) {
        fprintf(f, "# other settings (kept as they are)\n");
        for (const std::string &l : g_unknown) {
            if (g_cfg.widescreen_next >= 0 && (l.rfind("widescreen =", 0) == 0 || (reshape && l.rfind("window =", 0) == 0))) continue;
            fprintf(f, "%s\n", l.c_str());
        }
    }
}

// Called with g_lock held. Publish a complete file before publishing the live mapping.
bool store_locked(const sm2keys::Bindings &keys, const sm2pad::Map &pad)
{
    std::wstring path;
    if (g_cfg.background) {
        if (g_cfg.test_bindings.empty() || g_cfg.screenshot_dir.empty()) return true;
        path = g_cfg.screenshot_dir + L"\\bindings-edited.ini";
    } else path = ini_file();
    const auto tmp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    FILE *f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"w") || !f) return false;
    if (!g_cfg.background) write_settings(f);
    keys.write(f);
    pad.write(f);
    const bool written = !ferror(f);
    const bool closed = fclose(f) == 0;
    if (written && closed && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    DeleteFileW(tmp.c_str());
    return false;
}
} // namespace

void settings_save()
{
    if (g_cfg.background) return;
    std::lock_guard<std::mutex> guard(g_lock);
    if (!store_locked(g_keys, g_padmap)) logf("[settings] could not save sm2.ini");
}

bool set_key_bindings(const sm2keys::Bindings &keys)
{
    std::lock_guard<std::mutex> guard(g_lock);
    if (!store_locked(keys, g_padmap)) return false;
    g_keys = keys;
    ++bindings_version;
    return true;
}

bool set_pad_map(const sm2pad::Map &pad)
{
    std::lock_guard<std::mutex> guard(g_lock);
    if (!store_locked(g_keys, pad)) return false;
    g_padmap = pad;
    ++bindings_version;
    return true;
}
