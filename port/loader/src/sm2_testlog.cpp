// Test logs for tools/regress.py. Nothing here runs unless its option is given.
//
// --text-log FILE: every string the game draws, as events: the frame it appears ("+") and the frame it is gone ("-").
//   All of the game's text, the HUD, menus and the Chinese build's subtitles included, ends in the text object's draw
//   method 0x350880 (thiscall, this = text object; nglListAddString 0x351010 makes those objects, nglListSend draws
//   them). The Chinese XBE has a jmp to zh_draw there; an int3 at that address with a single-step re-arm (like
//   --probe) logs both builds without touching the patch. Object: [2] string, [3] font, [4] [5] x y, [7] [8] scale,
//   [9] colour (patch/game.h TextObj). Strings are logged as bytes (the Chinese build's two-byte codes as \xHH);
//   tools/regress.py decodes them with the build's table. A string that only changes colour (fades) is one event.
//
// --coverage FILE: at the exit, the number of calls of each replaced library function (counted in the generated
//   thunks, d3d/dispatch.cpp; functions never called are listed with 0) and of each kernel function that was called
//   (KTRACE). Tells which parts of the port a test run never reached.
#include "common.h"

#include <algorithm>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kTextDraw = 0x00350880; // text object draw (patch/game.h, notes/xbe_text_engine.md)

std::mutex g_mu;
FILE *g_text;
uint8_t g_text_orig;
bool g_text_armed;
thread_local bool t_text_rearm;

struct Entry {
    std::string text;
    uint32_t font, color;
    float x, y, sx, sy;
    std::string key() const
    {
        char b[64];
        snprintf(b, sizeof b, "|%08x|%.0f|%.0f|%.2f|%.2f", font, x, y, sx, sy);
        return text + b;
    }
};
std::vector<Entry> g_cur;            // drawn since the last Swap
std::map<std::string, Entry> g_shown; // on screen in the last frame that had any text call, by key
std::map<std::string, int> g_shown_n; // how many times each key was drawn in that frame
uint32_t g_last_frame;

struct RawText {
    char text[401];
    uint32_t words[10];
};

bool read_raw(uint32_t obj, RawText &r) // no C++ objects here: __try
{
    __try {
        const uint32_t *o = (const uint32_t *)(uintptr_t)obj;
        memcpy(r.words, o, sizeof r.words);
        const char *s = (const char *)(uintptr_t)o[2];
        if (!s) return false;
        int i = 0;
        for (; i < 400 && s[i]; i++) r.text[i] = s[i];
        r.text[i] = 0;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool read_text_object(uint32_t obj, Entry &e)
{
    RawText r;
    if (!read_raw(obj, r)) return false;
    e.text = r.text;
    e.font = r.words[3];
    memcpy(&e.x, &r.words[4], 4);
    memcpy(&e.y, &r.words[5], 4);
    memcpy(&e.sx, &r.words[7], 4);
    memcpy(&e.sy, &r.words[8], 4);
    e.color = r.words[9];
    return true;
}

std::string escape(const std::string &s)
{
    std::string out;
    for (unsigned char c : s) {
        if (c >= 0x20 && c < 0x7F && c != '\\') out += (char)c;
        else {
            char b[8];
            snprintf(b, sizeof b, "\\x%02X", c);
            out += b;
        }
    }
    return out;
}

void write_event(uint32_t frame, char kind, const Entry &e)
{
    fprintf(g_text, "%u\t%c\t%.1f\t%.1f\t%.3f\t%.3f\t%08X\t%08X\t%s\n", frame, kind, e.x, e.y, e.sx, e.sy, e.color, e.font,
            escape(e.text).c_str());
}

// The strings drawn since the last Swap belong to frame `frame`: log what appeared and what is gone since the previous one.
void close_frame(uint32_t frame)
{
    std::map<std::string, Entry> now;
    std::map<std::string, int> now_n;
    for (const Entry &e : g_cur) {
        std::string k = e.key();
        if (!now_n[k]++) now[k] = e;
    }
    g_cur.clear();
    bool any = false;
    for (const auto &kv : now) {
        int before = g_shown_n.count(kv.first) ? g_shown_n[kv.first] : 0;
        for (int i = before; i < now_n[kv.first]; i++, any = true) write_event(frame, '+', kv.second);
    }
    for (const auto &kv : g_shown) {
        int after = now_n.count(kv.first) ? now_n[kv.first] : 0;
        for (int i = after; i < g_shown_n[kv.first]; i++, any = true) write_event(frame, '-', kv.second);
    }
    g_shown.swap(now);
    g_shown_n.swap(now_n);
    if (any) fflush(g_text);
}

LONG CALLBACK text_handler(EXCEPTION_POINTERS *ep)
{
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    CONTEXT *c = ep->ContextRecord;
    if (code == EXCEPTION_BREAKPOINT && (uint32_t)(uintptr_t)ep->ExceptionRecord->ExceptionAddress == kTextDraw && g_text_armed) {
        Entry e;
        if (read_text_object(c->Ecx, e)) {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_cur.size() < 4000) g_cur.push_back(std::move(e));
        }
        *(uint8_t *)(uintptr_t)kTextDraw = g_text_orig; // run the original instruction once, then re-arm
        c->Eip = kTextDraw;
        c->EFlags |= 0x100;
        t_text_rearm = true;
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (code == EXCEPTION_SINGLE_STEP && t_text_rearm) {
        t_text_rearm = false;
        *(uint8_t *)(uintptr_t)kTextDraw = 0xCC;
        if (!(c->Dr6 & 0xF)) return EXCEPTION_CONTINUE_EXECUTION; // not also a hardware watch
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

std::atomic<CallCounter *> g_counters{nullptr};
std::deque<CallCounter> g_slots; // thunk counters (stable addresses)

} // namespace

void call_counter_register(CallCounter *c)
{
    CallCounter *head = g_counters.load();
    do c->next = head;
    while (!g_counters.compare_exchange_weak(head, c));
}

uint32_t *coverage_slot(const char *name)
{
    if (g_cfg.coverage.empty()) return nullptr;
    g_slots.emplace_back();
    CallCounter &c = g_slots.back();
    c.name = name;
    c.n = 0;
    call_counter_register(&c); // listed even if never called
    static_assert(sizeof(std::atomic<uint32_t>) == sizeof(uint32_t), "the thunks increment the counter as a dword");
    return reinterpret_cast<uint32_t *>(&c.n);
}

void testlog_install()
{
    if (g_cfg.text_log.empty()) return;
    if (_wfopen_s(&g_text, g_cfg.text_log.c_str(), L"wb") || !g_text) {
        logc("--text-log: cannot write %s", narrow(g_cfg.text_log).c_str());
        g_text = nullptr;
        return;
    }
    fprintf(g_text, "# frame\tevent\tx\ty\tsx\tsy\tcolor\tfont\ttext  (sm2 --text-log; + appears, - gone; bytes >= 0x80 as \\xHH)\n");
    AddVectoredExceptionHandler(1, text_handler);
    g_text_orig = *(uint8_t *)(uintptr_t)kTextDraw;
    *(uint8_t *)(uintptr_t)kTextDraw = 0xCC;
    FlushInstructionCache(GetCurrentProcess(), (void *)(uintptr_t)kTextDraw, 1);
    g_text_armed = true;
    logf("--text-log: strings drawn by 0x%08x (first byte %02x) to %s", kTextDraw, g_text_orig, narrow(g_cfg.text_log).c_str());
}

void testlog_frame(uint32_t frame)
{
    if (g_cfg.text_log.empty()) return;
    std::lock_guard<std::mutex> lk(g_mu);
    // The watchdog can finish the text log while the game is presenting its last frame.
    if (!g_text || (g_cur.empty() && g_shown.empty())) return;
    close_frame(frame);
    g_last_frame = frame;
}

void testlog_finish()
{
    if (g_text) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_cur.empty()) close_frame(g_frame_count.load() + 1);
        fprintf(g_text, "# end at frame %u\n", g_frame_count.load());
        fclose(g_text);
        g_text = nullptr;
    }
    if (g_cfg.coverage.empty()) return;
    FILE *f = nullptr;
    if (_wfopen_s(&f, g_cfg.coverage.c_str(), L"wb") || !f) {
        logc("--coverage: cannot write %s", narrow(g_cfg.coverage).c_str());
        return;
    }
    std::vector<std::pair<std::string, uint32_t>> rows;
    for (CallCounter *c = g_counters.load(); c; c = c->next) rows.emplace_back(c->name ? c->name : "?", c->n.load());
    std::sort(rows.begin(), rows.end());
    fprintf(f, "# function\tcalls  (sm2 --coverage at frame %u; replaced library functions are listed even when 0)\n",
            g_frame_count.load());
    for (const auto &r : rows) fprintf(f, "%s\t%u\n", r.first.c_str(), r.second);
    fclose(f);
}
