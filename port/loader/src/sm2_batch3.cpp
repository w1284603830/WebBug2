// World XBE. All hooks and snapshots run on the game's render thread.
#include "sm2_batch3.h"
#include "sm2_control_text.h"

#include "common.h"
#include "sm2_gametext.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>

namespace sm2batch3 {
namespace {
using Address = uintptr_t;
using Draw = int(__thiscall *)(Address);
using Kind = TutorialSpan::Kind;
constexpr Address hud_slot = 0x4F6ADC, loading_slot = 0x4F6AE8, wrapped_vt = 0x46E990;
bool installed, hide_card, hide_loading;

template<class T> T field(Address object, size_t offset = 0)
{
    if (!object) return {};
    __try { return *reinterpret_cast<const T *>(object + offset); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
}
bool copy_bytes(void *dest, const void *src, size_t size)
{
    __try { std::memcpy(dest, src, size); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
Draw method(Address object, unsigned slot)
{
    return reinterpret_cast<Draw>(field<Address>(field<Address>(object), slot));
}

// The FE constructs its list before Swap. Consumers draw before Swap increments g_frame_count.
// Remember the submission, not a UI object that might stay allocated behind a movie or menu.
struct Appearance {
    uint32_t frame = 0, serial = 0;
    bool current() const { return serial && frame == g_frame_count.load() + 1; }
    bool mark(bool changed = false) {
        const uint32_t now = g_frame_count.load() + 1;
        const bool fresh = !serial || (now != frame && now - frame != 1) || changed;
        if (fresh) ++serial;
        frame = now;
        return fresh;
    }
};
Appearance card, loading;
TutorialState content;
Address content_owner;
bool content_changed;
std::wstring loading_caption;

struct Split { int16_t byte, x; };
struct Line {
    int font;
    float x, y, width;
    const char *text;
    int length, capacity;
    const Split *splits;
    int count;
};
static_assert(sizeof(Line) == 36 && sizeof(Split) == 4);

void add_text(TutorialState &s, std::wstring text)
{
    if (text.empty()) return;
    s.plain_text += text;
    if (!s.spans.empty() && s.spans.back().kind == Kind::Text)
        s.spans.back().text += text;
    else
        s.spans.push_back({Kind::Text, std::move(text)});
}
void add_button(TutorialState &s, char glyph)
{
    s.spans.push_back({Kind::Button, {}, glyph});
    s.plain_text += L"[btn]";
}
void add_break(TutorialState &s)
{
    // The script's escaped newline is normalized by 1DB920 to a space followed by LF.
    if (!s.spans.empty() && s.spans.back().kind == Kind::Text) {
        auto &last = s.spans.back().text;
        while (!last.empty() && last.back() == L' ') { last.pop_back(); s.plain_text.pop_back(); }
        if (last.empty()) s.spans.pop_back();
    }
    s.spans.push_back({Kind::Newline});
    s.plain_text += L'\n';
}

// 1F55F0 stores byte boundaries between normal and I_BUTTON_ICONS runs after resolving
// control layout. A run ending at the last byte has no closing Split (1E9310).
std::string rendered_buttons(Address text)
{
    std::string result;
    int lines = field<int>(text,216);
    if (lines < 0 || lines > field<int>(text,220) || lines > 256) return {};
    Address array = field<Address>(text,224);
    for (int row = 0; row < lines; ++row) {
        Line l = field<Line>(array, row * sizeof(Line));
        if (l.length < 0 || l.length > 4096 || l.count < 0 || l.count > 2*l.length) return {};
        for (int i = 0; i < l.count || (i == 0 && !l.count && l.font == 4); i += 2) {
            const Address splits = reinterpret_cast<Address>(l.splits);
            int start = l.count ? field<Split>(splits,i*sizeof(Split)).byte : 0;
            int end = i+1 < l.count ? field<Split>(splits,(i+1)*sizeof(Split)).byte : l.length;
            if (start < 0 || end < start || end > l.length) return {};
            for (int j = start; j < end; ++j) {
                char c = field<char>(reinterpret_cast<Address>(l.text),j);
                if (c >= '!' && c <= '1') result += c;
            }
        }
    }
    return result;
}

// The game's resolver gives the actual tag length (including layout-dependent aliases).
// The rendered split supplies the glyph. The resolver also covers source past the FE's row limit.
void add_literal_text(TutorialState &s, std::wstring value, const sm2control::Literal *literal)
{
    if (literal) {
        for (const auto &r : sm2control::literals) {
          if (r.id != literal->id) continue;
          for (const wchar_t *word : {r.en, r.zh}) {
            size_t pos = value.find(word);
            if (pos == value.npos) continue;
            add_literal_text(s, value.substr(0, pos), nullptr);
            s.spans.push_back({Kind::Action, {}, static_cast<char>(r.action)});
            s.plain_text += L"[btn]";
            value.erase(0, pos + std::wcslen(word));
            add_literal_text(s, std::move(value), literal);
            return;
          }
        }
    }
    add_text(s, std::move(value));
}

TutorialState paragraphs(const std::string &src, const std::string &buttons)
{
    TutorialState s;
    const auto *literal = sm2control::literal(sm2text::decode(src.data(), src.size()));
    size_t begin = 0, button = 0;
    for (size_t i = 0; i < src.size();) {
        size_t consumed = 0;
        char glyph = 0;
        if (src[i] == '~') consumed = sm2control::resolve_tag(src.c_str()+i, src.size()-i, glyph);
        const bool newline = src[i] == '\n' || src[i] == '\r' || src.compare(i,2,"\\n") == 0;
        if (!consumed && !newline) { ++i; continue; }
        if (i > begin) add_literal_text(s, sm2text::decode(src.data()+begin,i-begin), literal);
        if (newline) {
            add_break(s);
            consumed = src[i] == '\\' || (src[i] == '\r' && src[i+1] == '\n') ? 2 : 1;
        } else {
            add_button(s,button < buttons.size() ? buttons[button] : glyph);
            ++button;
        }
        begin = i += consumed;
    }
    if (begin < src.size()) add_literal_text(s, sm2text::decode(src.data()+begin,src.size()-begin), literal);
    return s;
}

int __fastcall wrap_card(Address text, void *, const char *src, int len, int capacity, int width, float scale)
{
    // vt+324 destroys its by-value guest string. Save the already formatted paragraphs before
    // it inserts 4:3 line breaks, then use the final FE split positions and original spacing.
    std::string source;
    if (src && len > 0 && len <= 16384) {
        source.resize(len);
        if (!copy_bytes(source.data(),src,len)) source.clear();
    }
    using Wrap = int(__thiscall *)(Address,const char *,int,int,int,float);
    int result = reinterpret_cast<Wrap>(field<Address>(field<Address>(text),324))(text,src,len,capacity,width,scale);
    auto next = paragraphs(source,rendered_buttons(text));
    const auto equal = [](const TutorialSpan &a, const TutorialSpan &b) {
        return a.kind == b.kind && a.glyph == b.glyph && a.text == b.text;
    };
    content_changed = content_changed || text != content_owner ||
        !std::equal(next.spans.begin(),next.spans.end(),content.spans.begin(),content.spans.end(),equal);
    content = std::move(next);
    content_owner = text;
    return result;
}

// Both FE text and FE quad draws update animated geometry when +87 is set, then queue NGL
// primitives. Preserve that update even when the primitive submission is disabled.
int skip_submission(Address object, unsigned visible_offset)
{
    if (field<uint8_t>(object,visible_offset) && field<uint8_t>(object,87))
        return method(object,12)(object);
    return 0;
}
int __fastcall draw_card_text(Address text, void *)
{
    const Address hud = field<Address>(hud_slot);
    if (hide_card && field<Address>(text) == wrapped_vt && text == field<Address>(hud,152) &&
        !field<uint8_t>(field<Address>(hud,80),196))
        return skip_submission(text,181);
    return method(text,60)(text);
}
int __fastcall draw_card_panel(Address panel, void *)
{
    // Only the 11 calls at HUD+228 pass this site. The arcade box has its own submit path.
    const Address hud = field<Address>(hud_slot);
    if (panel == field<Address>(hud,228)) {
        card.mark(content_changed);
        content_changed = false;
    }
    return hide_card ? skip_submission(panel,136) : method(panel,68)(panel);
}

bool is_loading_caption(Address text, const char *caption)
{
    __try {
        if (!text || !caption || !field<uint8_t>(text,181) ||
            text != field<Address>(field<Address>(loading_slot),12)) return false;
        const int len = field<int>(text,108);
        const char *s = field<const char *>(text,104);
        return len > 0 && len < 1024 && s && std::strncmp(s,caption,len) == 0 && !s[len] && !caption[len];
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
int __fastcall draw_loading(Address text, void *)
{
    // The same FE object displays "PRESS START" (entry 13). The same +30 flag can remain
    // set while a movie or a page owns the screen. Require this frame's draw of entry 11.
    if (is_loading_caption(text,sm2text::raw(11))) {
        if (loading.mark()) loading_caption = sm2text::decode(field<const char *>(text,104),field<int>(text,108));
        if (hide_loading) return skip_submission(text,181);
    }
    return method(text,60)(text);
}

bool visual(float &alpha, float &top)
{
    __try {
        const Address hud = field<Address>(hud_slot), text = field<Address>(hud,152);
        if (!text || text != content_owner || field<Address>(text) != wrapped_vt) return false;
        // +80 on each animated panel is the multiplier written by 211BD0, applied to
        // its authored vertex alpha by 1E7DA0. The first panel is text_game_box itself.
        const Address panel = field<Address>(hud,228);
        const float opacity = field<float>(panel,80);
        alpha = std::isfinite(opacity) ? std::clamp(opacity,0.f,1.f) : 0.f;
        top = 480.f;
        for (int i = 0; i < 11; ++i) {
            Address p = field<Address>(hud,228+4*i);
            if (!field<uint8_t>(p,136)) continue;
            unsigned count = field<uint16_t>(p,112);
            const Address entries = field<Address>(p,108);
            if (!entries || count > 128) continue;
            for (unsigned j = 0; j < count; ++j) {
                const Address q = entries+168*j;
                if (!field<uint8_t>(q,164)) continue;
                for (int k = 0; k < 4; ++k) {
                    float y = field<float>(q,68+20*k);
                    if (y > 0.f && y < top) top = y;
                }
            }
        }
        if (top == 480.f) top = std::clamp(field<float>(text,132)-22.f,0.f,480.f);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

struct Site { Address at, to; size_t size; uint8_t original[8]; };
const Site sites[] = {
    {0x1EE4B2,(Address)wrap_card,8,{0x8b,0x01,0xff,0x90,0x44,0x01,0x00,0x00}},
    {0x20A21C,(Address)draw_card_text,5,{0x8b,0x11,0xff,0x52,0x3c}},
    {0x20A258,(Address)draw_card_panel,5,{0x8b,0x01,0xff,0x50,0x44}},
    {0x1F642A,(Address)draw_loading,5,{0x8b,0x01,0xff,0x50,0x3c}},
    {0x209FAD,(Address)draw_loading,5,{0x8b,0x01,0xff,0x50,0x3c}},
    {0x20A3FF,(Address)draw_loading,5,{0x8b,0x01,0xff,0x50,0x3c}},
};
bool patch()
{
    // image.cpp maps World code RWX before startup hooks. Validate every site before writing.
    size_t touched = 0;
    __try {
        for (const auto &s : sites)
            if (std::memcmp(reinterpret_cast<const void *>(s.at),s.original,s.size)) return false;
        for (const auto &s : sites) {
            uint8_t bytes[8] = {0xe8,0,0,0,0,0x90,0x90,0x90};
            const uint32_t rel = static_cast<uint32_t>(s.to-s.at-5);
            std::memcpy(bytes+1,&rel,sizeof(rel));
            ++touched;
            if (!copy_bytes(reinterpret_cast<void *>(s.at),bytes,s.size) ||
                !FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void *>(s.at),s.size)) break;
            if (touched == std::size(sites)) return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    while (touched) {
        const auto &s = sites[--touched];
        copy_bytes(reinterpret_cast<void *>(s.at),s.original,s.size);
        FlushInstructionCache(GetCurrentProcess(),reinterpret_cast<void *>(s.at),s.size);
    }
    return false;
}

std::string one_line(const std::wstring &w)
{
    std::string s;
    for (char c : narrow(w)) {
        if (c == '\n') s += "\\n";
        else { if (c == '"' || c == '\\') s += '\\'; s += c; }
    }
    return s;
}
} // namespace

bool install()
{
    if (installed) return true;
    installed = g_cfg.known_build && patch();
    logf("[batch3] native hooks %s",installed ? "installed" : "unavailable");
    return installed;
}
void set_hide_native_tutorial(bool hide) { hide_card = hide; }
void set_hide_native_loading(bool hide) { hide_loading = hide; }

bool read_tutorial(TutorialState &out)
{
    out = {};
    out.serial = card.serial;
    if (!installed || !card.current() || content.spans.empty()) return false;
    if (!visual(out.alpha,out.top_y)) return false;
    out.visible = true;
    out.spans = content.spans;
    out.plain_text = content.plain_text;
    return true;
}
bool read_loading(LoadingState &out)
{
    out = {};
    out.serial = loading.serial;
    if (!installed || !loading.current()) return false;
    out.active = true;
    out.caption = loading_caption;
    return true;
}

void trace(const TutorialState &t, const LoadingState &l)
{
    static int prev_visible = -1, prev_active = -1;
    static uint32_t prev_t, prev_l;
    static float prev_alpha, prev_top;
    const unsigned f = g_frame_count.load()+1;
    if (prev_visible != int(t.visible) || prev_t != t.serial || prev_alpha != t.alpha || prev_top != t.top_y) {
        std::ostringstream spans;
        for (const auto &s : t.spans) {
            if (s.kind == Kind::Text) spans << " T(\"" << one_line(s.text) << "\")";
            else if (s.kind == Kind::Newline) spans << " NL";
            else spans << " B(0x" << std::hex << unsigned(static_cast<uint8_t>(s.glyph)) << ')';
        }
        logf("[batch3] tutorial visible=%d alpha=%.4f top_y=%.2f serial=%u frame=%u text=\"%s\" spans=%s",
             t.visible,t.alpha,t.top_y,t.serial,f,one_line(t.plain_text).c_str(),spans.str().c_str());
        prev_visible = t.visible; prev_t = t.serial; prev_alpha = t.alpha; prev_top = t.top_y;
    }
    if (prev_active != int(l.active) || prev_l != l.serial) {
        logf("[batch3] loading active=%d caption=\"%s\" serial=%u frame=%u progress=%.2f subtitle=\"%s\"",
             l.active,one_line(l.caption).c_str(),l.serial,f,l.progress,one_line(l.subtitle).c_str());
        prev_active = l.active; prev_l = l.serial;
    }
}
} // namespace sm2batch3
