// World XBE. The front end calls these on the game thread. Only input dispatch calls game methods.
#include "sm2_pages.h"

#include "common.h"
#include "d3d/host.h"
#include "d3d/state.h"
#include "sm2_gametext.h"
#include "sm2_control_text.h"
#include "sm2_uimouse_native.h"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <sstream>
#include <utility>

namespace sm2pages {
namespace {
namespace nat = sm2ui::native;
using Obj = uintptr_t;
constexpr Obj kShop = 0x46E280, kResult = 0x46EBB0, kFailed = 0x46E338;
constexpr Obj kDialog = 0x46E7D8, kSaveDialog = 0x46E568, kFrontDialog = 0x46EFF0;
constexpr Obj kSwingChoice = 0x46E8D8;
constexpr Obj kWrapped = 0x46E990, kEntry = 0x46EAF0;
constexpr int kShopCapacity = 150;

// Native objects are constructed/retired in stages. Never hold a guest pointer in a returned state.
template<class T> T field(Obj base, unsigned offset = 0)
{
    if (!base) return {};
    __try { return *reinterpret_cast<const T *>(base + offset); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
}
Obj ptr(Obj base, unsigned offset) { return field<Obj>(base, offset); }
int number(Obj base, unsigned offset) { return field<int>(base, offset); }
bool flag(Obj base, unsigned offset) { return field<unsigned char>(base, offset) != 0; }

void join_text(std::wstring &dst, const std::wstring &part)
{
    if (part.empty()) return;
    if (!dst.empty() && dst.back() != L' ' && part.front() != L' ' &&
        !(dst.back() >= 0x2e80 && part.front() >= 0x2e80)) dst += L' ';
    dst += part;
}

std::wstring unescape_lines(std::wstring s)
{
    size_t pos = 0;
    while ((pos = s.find(L"\\n", pos)) != std::wstring::npos) {
        const bool space = pos && pos + 2 < s.size() && s[pos - 1] != L' ' && s[pos + 2] != L' ' &&
                           !(s[pos - 1] >= 0x2e80 && s[pos + 2] >= 0x2e80);
        s.replace(pos, 2, space ? L" " : L"");
    }
    return s;
}

// FE line+28 points to byte offsets delimiting I_BUTTON_ICONS runs, in pairs.
// The same ASCII byte is normal punctuation outside a run and a button glyph inside it.
std::wstring wrapped_line(Obj line)
{
    const char *s=field<const char *>(line,16);
    const int n=number(line,20), count=number(line,32);
    const Obj splits=ptr(line,28);
    if (!s || n<=0 || n>4096 || count<0 || count>2*n || (count && !splits))
        return sm2text::decode(s);
    if (!count && number(line,0)!=4) return sm2text::decode(s,n);
    std::wstring text;
    int pos=0;
    for (int i=0; i<count || (i==0 && !count); i+=2) {
        int first=count ? field<uint16_t>(splits,4*i) : 0;
        int end=i+1<count ? field<uint16_t>(splits,4*(i+1)) : n;
        if (first<pos || first>end || end>n) return sm2text::decode(s,n);
        if (first>pos) text+=sm2text::decode(s+pos,first-pos);
        for (int j=first;j<end;++j) {
            auto ch=field<uint8_t>(reinterpret_cast<Obj>(s),j);
            if (ch>='!' && ch<='1') text+=wchar_t(sm2control::wrapped_glyph_base+ch-'!');
            else text+=wchar_t(ch);
        }
        pos=end;
    }
    if (pos<n) text+=sm2text::decode(s+pos,n-pos);
    return text;
}

// For wrapped PANEL text, +104 is only the first line; the complete lines are at +224.
std::wstring caption(Obj obj)
{
    if (field<Obj>(obj) == kWrapped) {
        int n = number(obj, 216), capacity = number(obj, 220);
        Obj lines = ptr(obj, 224);
        if (lines && n > 0 && n <= capacity && n <= 256) {
            std::wstring text;
            for (int i = 0; i < n; ++i)
                join_text(text, wrapped_line(lines+36*i));
            return text;
        }
    }
    return sm2text::decode(field<const char *>(obj, 104));
}
std::wstring label(Obj page, unsigned offset) { return caption(ptr(page, offset)); }

// Use the page's selected row, skip its disabled entries, and keep the native index for dispatch.
// On the disk page some rows are skipped by Draw (+188) even though their disabled bit is clear.
struct Rows {
    Obj objects[16]{};
    int count = 0, selected = -1;
};
Rows rows(const nat::Page &p, int limit = 3)
{
    Rows r;
    Obj selected = ptr(p.object, 16), row = ptr(p.object, 4);
    int n = std::clamp(number(p.object, 60), 0, 16);
    for (int i = 0; i < n && row; ++i, row = ptr(row, 4)) {
        if (field<Obj>(row) != kEntry || ptr(row, 12) != p.object) break;
        if (flag(row, 41)) continue;
        if (r.count == limit) break;
        if (row == selected) r.selected = r.count;
        r.objects[r.count++] = row;
    }
    return r;
}
void answers(const Rows &r, std::vector<std::wstring> &out, int &selected)
{
    for (int i = 0; i < r.count; ++i) out.push_back(label(r.objects[i], 36));
    selected = r.selected;
}

struct View {
    nat::Page page;
    Kind kind = Kind::None;
    Rows choices;
};
View current()
{
    View v;
    if (!g_cfg.known_build) return v;
    v.page = nat::current();
    const auto &p = v.page;
    if (!p.object || p.id < 0) return v;
    const Obj vt = field<Obj>(p.object);
    if (p.front) {
        if (p.id == 3 && vt == kSwingChoice) {
            v.choices = rows(p, 2);
            if (v.choices.count == 2) v.kind = Kind::Choice;
            return v;
        }
        if (p.id != 2 || vt != kFrontDialog || !flag(ptr(p.object, 96), 181)) return v;
        // The boot save controller has nine possible entries. It enables just the ones it draws.
        if (p.mode != 9) v.choices = rows(p);

    } else if (p.id == 13 && vt == 0x46F0B0 && !flag(ptr(p.object, 96), 622) &&
               !flag(p.object, 112) && !flag(p.object, 113) && !playing_film()) {
        v.choices = rows(p, 16);
        if (v.choices.count) v.kind = Kind::Cinema;
        return v;
    } else if (p.id == 9 && vt == kShop) {
        v.kind = Kind::Shop;
        return v;
    } else if (p.id == 10 && vt == kResult) {
        v.kind = Kind::Result;
        return v;
    } else if (p.id == 11 && vt == kFailed) {
        v.choices = rows(p);
        v.kind = p.mode ? Kind::Choice : Kind::Failed;
        return v;
    } else if (p.id == 12 && vt == kDialog) {
        // +267 remembers an underlying race during nested messages. Draw uses the live bit at +264.
        const auto flags = field<uint8_t>(p.object, 264);
        if ((flags & 8) != 0) {
            v.kind = Kind::Race;
            // sub_1E45C0 draws OK only after the panel animation and its input delay.
            if (!(flags & 0x20) && !flag(ptr(p.object, 156), 33) && field<float>(p.object, 260) >= 0.75f)
                v.choices = rows(p, 1);
            return v;
        }
        if (p.mode < 0 || p.mode > 2) return v;
        if (p.mode != 2) v.choices = rows(p, p.mode == 0 ? 2 : 1);
    } else if (p.id == 7 && vt == kSaveDialog) {
        if (p.mode < 0 || p.mode > 6) return v;
        if (p.mode == 5 || p.mode == 6) v.choices = rows(p);
        if (p.mode == 0 || p.mode == 4) v.choices = rows(p, 2);
        if (p.mode == 1) v.choices = rows(p, 1);
    } else {
        return v;
    }
    v.kind = v.choices.count > 1 ? Kind::Choice : Kind::Message;
    return v;
}

// sub_1EBD20 formats the stat on each shop card independently of the buy flag.
std::wstring item_stat(Obj record)
{
    float value = field<float>(ptr(record, 24));
    switch (number(record, 12)) {
    case 0: return std::to_wstring(static_cast<int>(value));
    case 1: {
        std::wstring s = sm2text::format(15, static_cast<int>(value));
        size_t at = s.find(L"%d");
        if (at != std::wstring::npos)
            s.replace(at, 2, std::to_wstring(static_cast<int>(field<float>(ptr(record, 28)))));
        return s;
    }
    case 2: return sm2text::format(16, static_cast<int>(value));
    case 3: return sm2text::text(value != 0 ? 85 : 86);
    default: return {};
    }
}

struct UV { float u0, v0, u1, v1; };
bool panel_uv(Obj panel, UV &uv)
{
    // sub_1E7B30 changes just the texture. The 100-byte NGL quad starts at PANEL record+64.
    // sub_34C900 stores normalized UVs at vertex+8/+12. Vertices 0 and 3 are opposite corners.
    if (field<uint16_t>(panel, 112) != 1) return false;
    Obj data = ptr(panel, 108);
    if (!data) return false;
    uv = {field<float>(data, 72), field<float>(data, 76), field<float>(data, 132), field<float>(data, 136)};
    return std::isfinite(uv.u0) && std::isfinite(uv.v0) && std::isfinite(uv.u1) && std::isfinite(uv.v1) &&
           uv.u0 != uv.u1 && uv.v0 != uv.v1;
}
void icon(ShopItem &item, Obj ngl, const UV &uv)
{
    if (!ngl || !host3d::dev()) return;
    // Same animation frame and palette as the original quad renderer, sub_3537F0 / sub_356C00.
    if (field<uint8_t>(ngl, 4) == 12) {
        unsigned n = field<unsigned>(ngl, 68);
        if (!n || n > 4096) return;
        unsigned frame = field<unsigned>(field<Obj>(0x50BDF0), 552);
        ngl = ptr(ptr(ngl, 72), 4 * (frame % n));
    }
    Obj texture = ptr(ngl, 36);
    unsigned type = (field<unsigned>(texture) & xd3d::COMMON_TYPE_MASK) >> xd3d::COMMON_TYPE_SHIFT;
    if (type != xd3d::RTYPE_TEXTURE || !ptr(texture, 4)) return;
    auto palette = field<xd3d::Palette *>(ptr(ngl, 48), 12);
    if (((field<unsigned>(texture, 12) >> 8) & 255) == xd3d::XFMT_P8 && !palette) return;
    auto *host = xd3d::host_texture(reinterpret_cast<xd3d::Resource *>(texture), palette);
    if (!host || host->GetType() != D3DRTYPE_TEXTURE) return;
    item.icon = static_cast<IDirect3DTexture9 *>(host);
    item.u0 = uv.u0; item.v0 = uv.v0;
    item.u1 = uv.u1; item.v1 = uv.v1;
}

void shop(const nat::Page &p, Shop &s)
{
    Obj page = p.object;
    s.title = label(page, 27264);
    s.help = label(page, 27300);
    s.points_label = label(page, 27292);
    s.points = number(ptr(field<Obj>(0x500E90), 288), 872);
    s.asking = p.mode != 0;
    if (s.asking) {
        s.question = label(page, 27252);
        s.answers = {label(page, 27256), label(page, 27260)};
        s.answer = flag(page, 27330) ? 0 : 1;
    }
    int n = number(page, 27316), category = number(page, 27324);
    s.selected = -1;
    if (!n) s.empty_text = label(page, 27280);
    if (category < 0 || category > 3 || n <= 0 || n > kShopCapacity) return;
    s.selected = number(page, 27308); // index in the full strip; +27304 is only its screen position, 0..9
    const std::wstring category_name = sm2text::text(62 + category);
    s.items.reserve(n);
    int first = (s.selected - number(page, 27304) - int(flag(page, 27332)) + 2 * n) % n;
    for (int i = 0; i < n; ++i) {
        ShopItem &item = s.items.emplace_back();
        item.status = 3;
        int index = number(page, 26512 + 4 * i);
        if (index < 0 || index >= kShopCapacity) continue;
        Obj rec = page + 96 + 44 * (kShopCapacity * category + index);
        item.category = category_name;
        item.name = sm2text::decode(field<const char *>(rec));
        item.desc = unescape_lines(sm2text::decode(field<const char *>(rec, 4), 2048));
        item.state = item_stat(rec);
        item.cost = static_cast<int>(field<float>(ptr(rec, 32)));
        int allowed = static_cast<int>(field<float>(ptr(rec, 36)));
        if (allowed == 2) {
            item.status = 1;
            item.availability = sm2text::text(68);
        } else {
            item.price_text = sm2text::format(66, item.cost);
            if (allowed == 1) item.status = item.cost <= s.points ? 0 : 2;
            else if (allowed == 0) item.availability = sm2text::text(67);
        }
        // The eleven small panels share their UV layout; off-screen items receive the same panel when scrolled in.
        int slot = (i - first + n) % n;
        UV uv{};
        if (panel_uv(ptr(page, 27208 + 4 * (slot < 11 ? slot : 0)), uv)) icon(item, ptr(rec, 40), uv);
    }
}

Obj result_header(Obj page) { return ptr(ptr(page, 204), 8); }
void mission_result(Obj p, Result &r)
{
    r.title = caption(result_header(p));
    r.subtitle = label(p, 264);
    r.total_label = label(p, 256);
    r.total_value = label(p, 260);
    r.accent_argb = field<uint32_t>(ptr(p, 260), 152); // PANEL text colour set by sub_1DAEA0
    r.lines.push_back({label(p, 248), {}, 3});
    r.lines.push_back({label(p, 268), label(p, 272), 1});
    int n = std::clamp(number(p, 352), 0, 9), stats = 0;
    // sub_1EC080 groups the script records by their +8 flag, filling the displayed pairs in that order.
    for (int i = 0; i < n; ++i)
        if (!flag(p, 96 + 12 * i + 8)) ++stats;
    for (int i = 0; i <= n; ++i) {
        if (i == stats) r.lines.push_back({label(p, 252), {}, 3});
        if (i < n) r.lines.push_back({label(p, 276 + 4 * i), label(p, 312 + 4 * i), 0});
    }
}

void race_line(Result &r, Obj text, int label_id, int style)
{
    std::wstring full = caption(text), prefix = sm2text::text(label_id);
    if (prefix.empty() || !full.starts_with(prefix)) {
        r.lines.push_back({std::move(full), {}, style});
        return;
    }
    size_t start = full.find_first_not_of(L" ", prefix.size());
    r.lines.push_back({std::move(prefix), start == std::wstring::npos ? L"" : full.substr(start), style});
}
void race(Obj p, Result &r)
{
    r.title = label(p, 180);
    race_line(r, ptr(p, 184), 105, 0);
    bool faster = field<float>(p, 244) < field<float>(p, 240);
    r.accent_argb = field<uint32_t>(ptr(p, 188), 152);
    race_line(r, ptr(p, 188), 104, faster ? 2 : 0);
    std::wstring outcome = label(p, 192);
    // The original uses ID 106 even for a tie, with the non-improvement colour (sub_1F16F0).
    if (field<float>(p, 244) <= field<float>(p, 240)) r.banner = std::move(outcome);
    else r.lines.push_back({std::move(outcome), {}, 0});
}

void message(const View &v, Message &m)
{
    Obj p = v.page.object;
    if (v.page.front && v.page.id == 3) {
        m.text = sm2text::text(1171);
        for (unsigned offset : {96u, 100u}) {
            std::wstring description = label(p, offset);
            if (!description.empty()) m.text += L"\n" + description;
        }
    } else if (v.page.front) m.text = label(p, 96);
    else if (v.page.id == 11) m.text = label(p, 104);
    else if (v.page.id == 7) m.text = label(p, 184);
    else if (!flag(p, 266)) {
        // sub_1F11B0 keeps the two original, unwrapped strings for restoring the dialog after an interruption.
        m.text = unescape_lines(sm2text::decode(field<const char *>(p, 224), 4096));
        join_text(m.text, unescape_lines(sm2text::decode(field<const char *>(p, 212), 4096)));
    } else {
        m.text = label(p, 180);
        join_text(m.text, label(p, 192));
    }
    answers(v.choices, m.answers, m.selected);
}

uint32_t instance(const View &v, const State &s)
{
    static nat::Page previous;
    static Kind kind = Kind::None;
    static std::wstring body;
    static float last_age = 0;
    static uint32_t serial = 0;
    Obj p = v.page.object;
    float age = s.kind == Kind::Result ? field<float>(p, 348) :
                v.page.id == 12 ? field<float>(p, 260) : v.page.id == 11 ? field<float>(p, 108) : 0;
    if (s.kind != Kind::None && (previous != v.page || kind != s.kind || age < last_age || body != s.message.text))
        ++serial;
    previous = v.page;
    kind = s.kind;
    body = s.message.text;
    last_age = age;
    return serial;
}
} // namespace

bool read(State &out)
{
    out = {};
    View v = current();
    out.kind = v.kind;
    Obj p = v.page.object;
    switch (v.kind) {
    case Kind::Shop: shop(v.page, out.shop); break;
    case Kind::Result: mission_result(p, out.result); break;
    case Kind::Race:
        race(p, out.result);
        answers(v.choices, out.result.choices, out.result.selected);
        break;
    case Kind::Failed: {
        Obj pages = ptr(v.page.system, 16);
        out.result.title = caption(result_header(ptr(pages, 10 * 4)));
        answers(v.choices, out.result.choices, out.result.selected);
        break;
    }
    case Kind::Cinema: answers(v.choices, out.message.answers, out.message.selected); break;
    case Kind::Message:
    case Kind::Choice: message(v, out.message); break;
    case Kind::None: break;
    }
    out.serial = instance(v, out);
    return out.kind != Kind::None;
}

void select(int index)
{
    if (index < 0) return;
    const View v = current();
    const auto &p = v.page;
    if (v.kind == Kind::Shop) {
        if (p.mode) {
            if (index < 2) nat::select(p, {nat::Kind::ShopAnswer, index});
            return;
        }
        int n = number(p.object, 27316);
        if (index >= n || n > kShopCapacity) return;
        // The native mouse helper targets visible slots. These are logical item indices and can scroll past slot 9.
        for (int step = 0; step < n && nat::current() == p; ++step) {
            int old = number(p.object, 27308);
            if (old == index) break;
            nat::button(p, index > old ? nat::Right : nat::Left);
            if (nat::current() != p || number(p.object, 27308) == old) break;
        }
    } else if (v.kind != Kind::None && index < v.choices.count) {
        nat::select(p, {nat::Kind::Row, number(v.choices.objects[index], 32)});
    }
}
namespace { std::atomic<bool> film_dispatch{false}; }
bool playing_film() { return film_dispatch.load(std::memory_order_relaxed); }
bool cinema_list() { return current().kind == Kind::Cinema; }
bool covered() { return current().kind != Kind::None; }
void confirm()
{
    View v = current();
    if (v.kind == Kind::None || (v.kind == Kind::Message && !v.choices.count)) return;
    film_dispatch = v.kind == Kind::Cinema;
    if (film_dispatch && g_cfg.background)
        logf("[cinema] native selection %d begin frame=%u", nat::selection(v.page),g_frame_count.load());
    nat::button(v.page, nat::A);
    if (film_dispatch && g_cfg.background) logf("[cinema] native returned frame=%u",g_frame_count.load());
    film_dispatch = false;
}
void back()
{
    View v = current();
    if (v.kind == Kind::None || (v.kind == Kind::Message && !v.choices.count)) return;
    if (!v.page.front && v.page.id == 12 && v.kind == Kind::Choice) {
        // The script dialog has no B handler. Deliver its No row to the same callback as a gamepad selection.
        nat::confirm(v.page, {nat::Kind::Row, number(v.choices.objects[1], 32)});
    } else {
        nat::button(v.page, nat::B);
    }
}

void trace(const State &s)
{
    static std::string previous;
    static const char *const names[] = {"None", "Shop", "Result", "Race", "Failed", "Message", "Choice", "Cinema"};
    std::ostringstream line;
    line << "kind=" << names[static_cast<int>(s.kind)] << " serial=" << s.serial;
    auto text = [&](const char *name, const std::wstring &w) { line << ' ' << name << "=\"" << narrow(w) << '"'; };
    auto choices = [&](const std::vector<std::wstring> &items, int selected, const char *field = "selected") {
        line << ' ' << field << '=' << selected << " answers=" << items.size();
        for (const auto &w : items) text("answer", w);
    };
    if (s.kind == Kind::Shop) {
        const Shop &shop = s.shop;
        text("title", shop.title);
        text("points_label", shop.points_label);
        line << " points=" << shop.points << " count=" << shop.items.size() << " selected=" << shop.selected;
        text("help", shop.help);
        if (!shop.empty_text.empty()) text("empty", shop.empty_text);
        // The selected card is readable in one log line. Changes to the rest of the inventory also trigger a trace.
        std::wostringstream inventory;
        size_t icons = 0;
        for (const auto &i : shop.items) {
            inventory << i.category << L'\0' << i.name << L'\0' << i.state << L'\0' << i.desc << L'\0'
                      << i.price_text << L'\0' << i.availability << L'\0' << i.cost << L'/' << i.status << L'/'
                      << i.icon << L'/' << i.u0 << L'/' << i.v0 << L'/' << i.u1 << L'/' << i.v1 << L'\0';
            if (i.icon) ++icons;
        }
        line << " icons=" << icons << " inventory=" << std::hex << std::hash<std::wstring>{}(inventory.str()) << std::dec;
        if (shop.selected >= 0 && static_cast<size_t>(shop.selected) < shop.items.size()) {
            const auto &i = shop.items[shop.selected];
            text("category", i.category);
            text("name", i.name);
            text("state", i.state);
            text("desc", i.desc);
            text("price", i.price_text);
            text("availability", i.availability);
            line << " cost=" << i.cost << " status=" << i.status << " icon=" << (i.icon != nullptr)
                 << " uv=" << i.u0 << ',' << i.v0 << ',' << i.u1 << ',' << i.v1;
        }
        line << " asking=" << shop.asking;
        if (shop.asking) {
            text("question", shop.question);
            choices(shop.answers, shop.answer, "answer_index");
        }
    } else if (s.kind == Kind::Result || s.kind == Kind::Race || s.kind == Kind::Failed) {
        const auto &r = s.result;
        text("title", r.title);
        text("subtitle", r.subtitle);
        for (const auto &row : r.lines) {
            line << " style=" << row.style;
            text("label", row.label);
            text("value", row.value);
        }
        text("total", r.total_label);
        text("value", r.total_value);
        text("banner", r.banner);
        if (r.accent_argb) line << " accent=" << std::hex << r.accent_argb << std::dec;
        choices(r.choices, r.selected);
    } else if (s.kind != Kind::None) {
        text("text", s.message.text);
        choices(s.message.answers, s.message.selected);
    }
    auto now = line.str();
    if (now != previous) {
        logf("[pages] frame=%u %s", g_frame_count.load(), now.c_str());
        previous = std::move(now);
    }
}

} // namespace sm2pages
