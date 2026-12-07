// Test-only actions inside the game, for tools/regress.py and for finding the way into the story missions. Nothing
// here runs unless --game-do or --game-watch is given. Everything runs on the game's own thread at the end of a frame
// (D3DDevice_Swap), through the game's functions, the way its scripts and its soft-load do it:
//
// --game-do "F:cmd args;F:cmd args;..."   at frame F (frames counted from the first Present, like --press N:btn):
//   pos                       log the hero's position
//   warp X Y Z                put the hero there: sub_22F750(world, pos, 0, 0), what the checkpoint restart (sub_26B240)
//                             and the script teleport function (sub_2D8100) call
//   ent NAME                  log the position of the entity of that name (sub_18F450 id, sub_1AA750 lookup, as the
//                             new-game start finds HERO_START)
//   warpto NAME [DX DY DZ]    put the hero at that entity (plus an offset), e.g. a mission's change_clothes_switch
//   get NAME[*N]              log N dwords (default 1) of a script global variable, as floats and hex. Globals are
//                             found by name like the game's natives find them (sub_296510, binary search over the
//                             sorted name tables of CITY\MASTER.t24 and the scene's)
//   set NAME VALUE            write a num (float) global
//   getall FILE               address and first 3 dwords of every global named in FILE (one name per line)
//   peek EXPR [N]             log N dwords at an address expression: numbers, + - *, [e] = dword at e,
//                             {e} = the 32-bit operand of the script instruction word at e
//   poke EXPR VALUE           write a float there (a script's own variables, found through its code's operands)
//   call NAME(ARGS) [V ...]   run a function of the global script object (dword_501F44, the city script) by its full
//                             name, as the HCRAYERT cheat runs cheat_code_entered(): find (sub_2D9CD0), new thread
//                             (sub_2E6AE0), push num arguments (sub_2D9DD0), run (sub_2E6B70)
// --game-watch "NAME[*N],NAME..."  log those globals (and "pos") whenever they change, checked every frame.
//
// A fault inside the game while doing one of these is caught and logged; the action is then skipped.
#include "common.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace {

// Game addresses (World XBE; work\ida\task_gameini, PC移植_方案与进度.md "剧情任务入口").
constexpr uint32_t kWorld = 0x004F6EA8;         // world object; +428 the hero entity
constexpr uint32_t kCityScript = 0x00501F44;    // global script object (the city script), +32 its class
constexpr uint32_t kFindGlobal = 0x00296510;    // void *__cdecl(const char **name, uint8_t *, uint32_t *)
constexpr uint32_t kTeleport = 0x0022F750;      // __thiscall(world, float *pos, int, char)
constexpr uint32_t kFindFunc = 0x002D9CD0;      // int __cdecl(const char **name, void *cls)
constexpr uint32_t kNewThread = 0x002E6AE0;     // void *__cdecl(int index, void *script_object)
constexpr uint32_t kPushNum = 0x002D9DD0;       // bool __cdecl(uint32_t raw)
constexpr uint32_t kRunThread = 0x002E6B70;     // char __cdecl()
constexpr uint32_t kEntityId = 0x0018F450;      // id *__cdecl(const char *name) (a static buffer)
constexpr uint32_t kFindEntity = 0x001AA750;    // entity *__cdecl(id *, int type (31 = any), char quiet)

struct Action {
    uint32_t frame;
    std::string cmd, name;
    int count = 1;
    float v[8] = {};
    int nv = 0;
};
std::vector<Action> g_actions;
struct Watch {
    std::string name;
    int count = 1;
    uint32_t last[16] = {};
    bool seen = false;
};
std::vector<Watch> g_watch;

// --- raw game calls (no C++ objects in these: __try)

void *find_global_raw(const char *name)
{
    const char *p = name;
    __try {
        return ((void *(__cdecl *)(const char **, uint8_t *, uint32_t *))(uintptr_t)kFindGlobal)(&p, nullptr, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

bool hero_pos_raw(float out[3])
{
    __try {
        uint32_t world = *(uint32_t *)(uintptr_t)kWorld;
        if (!world) return false;
        uint32_t hero = *(uint32_t *)(uintptr_t)(world + 428);
        if (!hero) return false;
        uint32_t po = *(uint32_t *)(uintptr_t)(hero + 48); // the entity's matrix, translation in row 3
        if (!po) return false;
        memcpy(out, (const void *)(uintptr_t)(po + 48), 12);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// An entity's position by its name, like the new-game start finds HERO_START (sub_26B460): name -> id
// (sub_18F450), id -> entity (sub_1AA750 with type 31 = any, quiet), matrix at +48, translation at +48 in it.
bool entity_pos_raw(const char *name, float out[3], int &hp)
{
    __try {
        uint32_t id = ((uint32_t(__cdecl *)(const char *))(uintptr_t)kEntityId)(name);
        uint32_t ent = ((uint32_t(__cdecl *)(uint32_t, int, int))(uintptr_t)kFindEntity)(id, 31, 1);
        if (!ent) return false;
        uint32_t po = *(uint32_t *)(uintptr_t)(ent + 48);
        if (!po) return false;
        memcpy(out, (const void *)(uintptr_t)(po + 48), 12);
        // World entity's damage interface, confirmed by the HIT_POINTS getter.
        // Only requested by the explicit --game-do ent / warpto test commands.
        hp = -1;
        auto slots = *reinterpret_cast<uintptr_t **>(ent);
        if (reinterpret_cast<unsigned char(__thiscall *)(uint32_t)>(slots[66])(ent)) {
            auto damage = reinterpret_cast<uint8_t *(__thiscall *)(uint32_t)>(slots[67])(ent);
            if (damage && (*reinterpret_cast<uintptr_t **>(damage))[1] == 0x199E50)
                hp = *reinterpret_cast<int *>(damage+376);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

int teleport_raw(float *pos)
{
    __try {
        uint32_t world = *(uint32_t *)(uintptr_t)kWorld;
        if (!world || !*(uint32_t *)(uintptr_t)(world + 428)) return 1;
        // thiscall through fastcall: ecx = world, edx unused, stack args, callee cleans (retn 0Ch)
        ((int(__fastcall *)(uint32_t, uint32_t, float *, int, int))(uintptr_t)kTeleport)(world, 0, pos, 0, 0);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 2;
    }
}

int call_raw(const char *name, const float *args, int nargs)
{
    __try {
        uint32_t obj = *(uint32_t *)(uintptr_t)kCityScript;
        if (!obj) return 1;
        const char *p = name;
        int idx = ((int(__cdecl *)(const char **, uint32_t))(uintptr_t)kFindFunc)(&p, *(uint32_t *)(uintptr_t)(obj + 32));
        if (idx < 0) return 3;
        if (!((uint32_t(__cdecl *)(int, uint32_t))(uintptr_t)kNewThread)(idx, obj)) return 4;
        for (int i = 0; i < nargs; i++) {
            uint32_t raw;
            memcpy(&raw, &args[i], 4);
            ((uint8_t(__cdecl *)(uint32_t))(uintptr_t)kPushNum)(raw);
        }
        ((uint8_t(__cdecl *)())(uintptr_t)kRunThread)();
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 2;
    }
}

bool read_raw(const void *p, void *out, size_t n)
{
    __try {
        memcpy(out, p, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool write_raw(void *p, const void *in, size_t n)
{
    __try {
        memcpy(p, in, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// --- address expressions for peek/poke: numbers (0x.. hex or decimal), + - *, [e] = the dword at e,
// {e} = the 32-bit operand of a script instruction word at e (high half first: (u16[e] << 16) | u16[e + 2])

bool read_u32(uint32_t a, uint32_t &v) { return read_raw((const void *)(uintptr_t)a, &v, 4); }
bool read_u16(uint32_t a, uint16_t &v) { return read_raw((const void *)(uintptr_t)a, &v, 2); }

struct Expr {
    const char *p;
    bool ok = true;
    void ws() { while (*p == ' ') p++; }
    uint32_t atom()
    {
        ws();
        if (*p == '[' || *p == '{') {
            char close = *p == '[' ? ']' : '}';
            bool operand = *p == '{';
            p++;
            uint32_t a = sum();
            ws();
            if (*p != close) { ok = false; return 0; }
            p++;
            if (!operand) {
                uint32_t v = 0;
                if (!read_u32(a, v)) ok = false;
                return v;
            }
            uint16_t hi = 0, lo = 0;
            if (!read_u16(a, hi) || !read_u16(a + 2, lo)) ok = false;
            return ((uint32_t)hi << 16) | lo;
        }
        char *end = nullptr;
        uint32_t v = (uint32_t)strtoul(p, &end, 0);
        if (end == p) ok = false;
        p = end;
        return v;
    }
    uint32_t product()
    {
        uint32_t v = atom();
        for (ws(); *p == '*'; ws()) {
            p++;
            v *= atom();
        }
        return v;
    }
    uint32_t sum()
    {
        uint32_t v = product();
        for (ws(); *p == '+' || *p == '-'; ws()) {
            char op = *p++;
            uint32_t r = product();
            v = op == '+' ? v + r : v - r;
        }
        return v;
    }
};

bool eval_addr(const std::string &s, uint32_t &out)
{
    Expr e{s.c_str()};
    out = e.sum();
    return e.ok;
}

// --- helpers

std::string fmt_words(const uint32_t *w, int n)
{
    std::string s;
    char b[48];
    for (int i = 0; i < n; i++) {
        float f;
        memcpy(&f, &w[i], 4);
        snprintf(b, sizeof b, "%s%g(%08x)", i ? " " : "", f, w[i]);
        s += b;
    }
    return s;
}

void split_name(const std::string &spec, std::string &name, int &count)
{
    size_t star = spec.find('*');
    name = spec.substr(0, star);
    count = star == std::string::npos ? 1 : std::max(1, std::min(64, atoi(spec.c_str() + star + 1)));
}

void do_action(const Action &a, uint32_t frame)
{
    if (a.cmd == "pos") {
        float p[3];
        if (hero_pos_raw(p)) logf("[game-do] frame %u: hero at %.2f %.2f %.2f", frame, p[0], p[1], p[2]);
        else logf("[game-do] frame %u: no hero", frame);
    } else if (a.cmd == "warp") {
        float before[3] = {}, after[3] = {}, pos[3] = {a.v[0], a.v[1], a.v[2]};
        bool had = hero_pos_raw(before);
        int r = teleport_raw(pos);
        hero_pos_raw(after);
        logf("[game-do] frame %u: warp to %.2f %.2f %.2f: %s (was %s%.2f %.2f %.2f, now %.2f %.2f %.2f)", frame, a.v[0],
             a.v[1], a.v[2], r == 0 ? "done" : r == 1 ? "no hero yet" : "FAULT", had ? "" : "?", before[0], before[1],
             before[2], after[0], after[1], after[2]);
    } else if (a.cmd == "ent" || a.cmd == "warpto") {
        float p[3];
        std::string n = a.name;
        int hp = -1;
        bool ok = entity_pos_raw(n.c_str(), p, hp);
        if (!ok) {
            for (char &c : n) c = (char)toupper((unsigned char)c);
            ok = entity_pos_raw(n.c_str(), p, hp);
        }
        if (!ok) {
            logf("[game-do] frame %u: entity %s not found", frame, a.name.c_str());
            return;
        }
        logf("[game-do] frame %u: entity %s at %.2f %.2f %.2f hp=%d", frame, n.c_str(), p[0], p[1], p[2],hp);
        if (a.cmd == "warpto") {
            float to[3] = {p[0] + a.v[0], p[1] + a.v[1], p[2] + a.v[2]};
            int r = teleport_raw(to);
            float now[3] = {};
            hero_pos_raw(now);
            logf("[game-do] frame %u: warp to %s%+.1f %+.1f %+.1f: %s (now %.2f %.2f %.2f)", frame, n.c_str(), a.v[0],
                 a.v[1], a.v[2], r == 0 ? "done" : r == 1 ? "no hero yet" : "FAULT", now[0], now[1], now[2]);
        }
    } else if (a.cmd == "get" || a.cmd == "set") {
        void *g = find_global_raw(a.name.c_str());
        if (!g) {
            logf("[game-do] frame %u: global %s not found", frame, a.name.c_str());
            return;
        }
        if (a.cmd == "set") {
            uint32_t old = 0;
            read_raw(g, &old, 4);
            bool ok = write_raw(g, &a.v[0], 4);
            logf("[game-do] frame %u: set %s (%p) = %g (was %s)%s", frame, a.name.c_str(), g, a.v[0],
                 fmt_words(&old, 1).c_str(), ok ? "" : " FAULT");
            return;
        }
        uint32_t w[64] = {};
        bool ok = read_raw(g, w, 4 * a.count);
        logf("[game-do] frame %u: %s (%p) = %s%s", frame, a.name.c_str(), g, fmt_words(w, a.count).c_str(), ok ? "" : " FAULT");
    } else if (a.cmd == "peek" || a.cmd == "poke") { // NAME is the address expression here
        uint32_t addr = 0;
        if (!eval_addr(a.name, addr)) {
            logf("[game-do] frame %u: %s %s: cannot evaluate", frame, a.cmd.c_str(), a.name.c_str());
            return;
        }
        if (a.cmd == "poke") {
            uint32_t old = 0;
            read_u32(addr, old);
            bool ok = write_raw((void *)(uintptr_t)addr, &a.v[0], 4);
            logf("[game-do] frame %u: poke %s = 0x%08x: %g (was %s)%s", frame, a.name.c_str(), addr, a.v[0],
                 fmt_words(&old, 1).c_str(), ok ? "" : " FAULT");
            return;
        }
        int n = a.nv ? std::max(1, std::min(64, (int)a.v[0])) : 1;
        uint32_t w[64] = {};
        bool ok = read_raw((const void *)(uintptr_t)addr, w, 4 * n);
        logf("[game-do] frame %u: peek %s = 0x%08x: %s%s", frame, a.name.c_str(), addr, fmt_words(w, n).c_str(),
             ok ? "" : " FAULT");
    } else if (a.cmd == "getall") { // every name in a file (one per line): address and first dword
        FILE *f = nullptr;
        if (fopen_s(&f, a.name.c_str(), "rb") || !f) {
            logf("[game-do] frame %u: cannot read %s", frame, a.name.c_str());
            return;
        }
        char line[256];
        int n = 0;
        while (fgets(line, sizeof line, f)) {
            line[strcspn(line, "\r\n")] = 0;
            if (!line[0]) continue;
            void *g = find_global_raw(line);
            uint32_t w[3] = {};
            if (g) read_raw(g, w, sizeof w);
            logf("[game-all] %s\t%p\t%s", line, g, g ? fmt_words(w, 3).c_str() : "-");
            n++;
        }
        fclose(f);
        logf("[game-do] frame %u: %d names from %s", frame, n, a.name.c_str());
    } else if (a.cmd == "call") {
        int r = call_raw(a.name.c_str(), a.v, a.nv);
        static const char *const what[] = {"done", "no city script yet", "FAULT", "no such function", "no thread"};
        logf("[game-do] frame %u: call %s with %d args: %s", frame, a.name.c_str(), a.nv, what[r]);
    }
}

} // namespace

// "F:cmd args;F:cmd args"
bool gamedo_parse(const std::wstring &spec_w)
{
    std::string spec = narrow(spec_w);
    size_t i = 0;
    while (i < spec.size()) {
        size_t end = spec.find(';', i);
        if (end == std::string::npos) end = spec.size();
        std::string item = spec.substr(i, end - i);
        i = end + 1;
        size_t colon = item.find(':');
        if (colon == std::string::npos) continue;
        Action a;
        a.frame = (uint32_t)strtoul(item.c_str(), nullptr, 10);
        std::vector<std::string> words;
        size_t p = colon + 1;
        while (p < item.size()) {
            while (p < item.size() && item[p] == ' ') p++;
            size_t q = p; // a function name keeps its "(num,str)": words are split at spaces only
            while (q < item.size() && item[q] != ' ') q++;
            if (q > p) words.push_back(item.substr(p, q - p));
            p = q;
        }
        if (words.empty()) return false;
        a.cmd = words[0];
        size_t first_num = 1;
        if (a.cmd == "get" || a.cmd == "set" || a.cmd == "call" || a.cmd == "getall" || a.cmd == "peek" ||
            a.cmd == "poke" || a.cmd == "ent" || a.cmd == "warpto") {
            if (words.size() < 2) return false;
            split_name(words[1], a.name, a.count);
            if (a.cmd != "get" && a.cmd != "set") a.name = words[1]; // whole word (a "*" is multiplication there)
            first_num = 2;
        } else if (a.cmd != "pos" && a.cmd != "warp") {
            return false;
        }
        for (size_t k = first_num; k < words.size() && a.nv < 8; k++) a.v[a.nv++] = (float)atof(words[k].c_str());
        if (a.cmd == "warp" && a.nv < 3) return false;
        if ((a.cmd == "set" || a.cmd == "poke") && a.nv < 1) return false;
        g_actions.push_back(a);
    }
    return true;
}

bool gamewatch_parse(const std::wstring &spec_w)
{
    std::string spec = narrow(spec_w);
    size_t i = 0;
    while (i < spec.size()) {
        size_t end = spec.find(',', i);
        if (end == std::string::npos) end = spec.size();
        Watch w;
        split_name(spec.substr(i, end - i), w.name, w.count);
        w.count = std::min(w.count, 16);
        if (w.name == "pos") w.count = 3;
        if (!w.name.empty()) g_watch.push_back(w);
        i = end + 1;
    }
    return true;
}

// End of frame `frame` (D3DDevice_Swap, game thread).
void gamedo_frame(uint32_t frame)
{
    if (g_cfg.mouse_trace) sm2mouse::trace_view(frame);
    for (const Action &a : g_actions)
        if (a.frame == frame) do_action(a, frame);
    for (Watch &w : g_watch) {
        uint32_t cur[16] = {};
        bool ok;
        if (w.name == "pos") {
            float p[3];
            ok = hero_pos_raw(p);
            if (ok) memcpy(cur, p, 12);
            // log the position only when it moved more than 1 unit, not every step
            if (ok && w.seen) {
                float l[3];
                memcpy(l, w.last, 12);
                float d = fabsf(p[0] - l[0]) + fabsf(p[1] - l[1]) + fabsf(p[2] - l[2]);
                if (d < 1.0f) continue;
            }
        } else {
            void *g = find_global_raw(w.name.c_str());
            ok = g && read_raw(g, cur, 4 * w.count);
        }
        if (!ok) continue;
        if (w.seen && !memcmp(cur, w.last, 4 * w.count)) continue;
        logf("[game-watch] frame %u: %s = %s", frame, w.name.c_str(), fmt_words(cur, w.count).c_str());
        memcpy(w.last, cur, sizeof cur);
        w.seen = true;
    }
}

bool gamedo_active() { return !g_actions.empty() || !g_watch.empty(); }
