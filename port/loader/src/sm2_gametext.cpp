// The game's own text as Unicode (see sm2_gametext.h).
#include "sm2_gametext.h"

#include "common.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace sm2text {
namespace {

std::vector<wchar_t> g_atlas; // the Chinese atlas, cell by cell
std::once_flag g_atlas_once;

void load_atlas()
{
    if (g_cfg.game_language.rfind("zh", 0) != 0 || g_cfg.game_override.empty()) return;
    std::wstring path = g_cfg.game_override + L"\\charset.txt";
    FILE *f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") || !f) {
        logf("[text] %s is missing: the game's Chinese text in the port's menus shows as boxes", narrow(path).c_str());
        return;
    }
    std::string bytes;
    char buf[4096];
    size_t got;
    while ((got = fread(buf, 1, sizeof buf, f)) > 0) bytes.append(buf, got);
    fclose(f);
    if (bytes.size() >= 3 && (uint8_t)bytes[0] == 0xEF && (uint8_t)bytes[1] == 0xBB && (uint8_t)bytes[2] == 0xBF) bytes.erase(0, 3);
    while (!bytes.empty() && (bytes.back() == '\n' || bytes.back() == '\r')) bytes.pop_back();
    int n = MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), nullptr, 0);
    if (n <= 0) return;
    g_atlas.resize(n);
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)bytes.size(), g_atlas.data(), n);
    logf("[text] the Chinese atlas: %d glyphs (%s)", n, narrow(path).c_str());
}

// Copies the string into buf (at most cap - 1 bytes) without faulting on a bad pointer.
size_t copy_bytes(const char *s, char *buf, size_t cap)
{
    size_t n = 0;
    __try {
        while (n + 1 < cap && s[n]) {
            buf[n] = s[n];
            n++;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        n = 0;
    }
    buf[n] = 0;
    return n;
}

const char *table_entry(int k)
{
    __try {
        const uint8_t *game = *reinterpret_cast<uint8_t *const *>(0x500E90);
        if (!game) return nullptr;
        const uint8_t *holder = *reinterpret_cast<uint8_t *const *>(game + 232);
        if (!holder) return nullptr;
        const uint8_t *table = *reinterpret_cast<uint8_t *const *>(holder);
        if (!table) return nullptr;
        return *reinterpret_cast<const char *const *>(table + 4 * k);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

} // namespace

std::wstring decode(const char *s, size_t max)
{
    std::wstring out;
    if (!s) return out;
    std::call_once(g_atlas_once, load_atlas);
    std::vector<char> buf(max + 1);
    size_t n = copy_bytes(s, buf.data(), buf.size());
    for (size_t i = 0; i < n; i++) {
        uint8_t b = (uint8_t)buf[i];
        if (b >= 0xE0 && i + 1 < n && (uint8_t)buf[i + 1] >= 0x80) {
            size_t cell = (size_t)(b - 0xE0) * 128 + ((uint8_t)buf[i + 1] - 0x80);
            out += cell < g_atlas.size() ? g_atlas[cell] : L'\x25A1';
            i++;
        } else if (b == '\n' || b == '\t') {
            out += L' ';
        } else if (b >= 0x20) {
            out += (wchar_t)b; // Latin-1
        } // 0x1F: the Chinese build's line-break opportunity; other control bytes are not drawn either
    }
    return out;
}

const char *raw(int k) { return k >= 0 ? table_entry(k) : nullptr; }

std::wstring text(int k) { return decode(raw(k)); }

std::wstring format(int k, int value)
{
    std::wstring f = text(k), v = std::to_wstring(value);
    size_t p = f.find(L"%d");
    if (p == std::wstring::npos) return f.empty() ? v : f + L" " + v;
    return f.replace(p, 2, v);
}

} // namespace sm2text
