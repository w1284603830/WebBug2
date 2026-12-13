// See menu_pages.h. Layout in "u" (1 u = 1 pixel at 1080 lines); everything scales with the window height, and
// the horizontal layout keeps to the canvas width (16:9 and 4:3 both fit).
//
// Look: the game's own menus (navy glass, steel frames with cut corners, yellow for what is selected) made flatter and
// lighter for a mouse: a yellow slanted band under the hovered entry, a faint web drawn over the frozen game frame.
#include "menu_pages.h"

#include <algorithm>
#include <cmath>

namespace menuui {
namespace {

// ---------------------------------------------------------------- palette
const uint32_t NAVY900 = 0x050913, NAVY800 = 0x0A1327, NAVY700 = 0x101C37, NAVY600 = 0x18294C, NAVY500 = 0x223865;
const uint32_t STEEL200 = 0xC8D4EE, STEEL300 = 0xA3B6DC, STEEL400 = 0x7387B4, STEEL500 = 0x4E6295;
const uint32_t INK = 0xEEF2FA, MUTED = 0x8A99BD;
const uint32_t YELLOW = 0xFFD62A, YELLOW2 = 0xFFB80F, AMBER = 0xF3AE3C;
const uint32_t RED = 0xE5392F, RED2 = 0xB21D18;
const uint32_t GREEN = 0x46C05A;

bool g_ps;
bool g_en; // the menu in English (MenuState::english), set by draw()
inline const wchar_t *TX(const wchar_t *zh, const wchar_t *en) { return g_en ? en : zh; }

float ease(float t) { t = std::clamp(t, 0.0f, 1.0f); return 1 - (1 - t) * (1 - t) * (1 - t); }

// ---------------------------------------------------------------- motifs
// A web over the corner: spokes from (cx, cy) between angles a0..a1 and rings that sag towards the centre.
void web(Canvas &c, float cx, float cy, float R, float a0, float a1, int spokes, int rings, float alpha, float lw)
{
    std::vector<float> ang(spokes), wob(spokes);
    for (int i = 0; i < spokes; i++) {
        ang[i] = a0 + (a1 - a0) * i / (spokes - 1);
        wob[i] = 1.0f + 0.05f * std::sin(i * 2.7f + 0.6f);
    }
    for (int i = 0; i < spokes; i++)
        c.line(cx, cy, cx + std::cos(ang[i]) * R * 1.1f, cy + std::sin(ang[i]) * R * 1.1f, rgb(0xffffff, alpha), lw);
    for (int k = 1; k <= rings; k++) {
        float r = R * std::pow(k / (float)rings, 1.18f);
        float a = alpha * (0.55f + 0.45f * k / rings);
        for (int i = 0; i + 1 < spokes; i++) {
            float r0 = r * wob[i], r1 = r * wob[i + 1];
            Pt p0{cx + std::cos(ang[i]) * r0, cy + std::sin(ang[i]) * r0};
            Pt p1{cx + std::cos(ang[i + 1]) * r1, cy + std::sin(ang[i + 1]) * r1};
            float am = (ang[i] + ang[i + 1]) / 2, rm = (r0 + r1) / 2 * 0.86f;
            c.bezier(p0, {cx + std::cos(am) * rm, cy + std::sin(am) * rm}, p1, rgb(0xffffff, a), lw);
        }
    }
}

// steel frame with cut corners: dark glass inside, a light-to-dark rim, a faint inner rule
void frame(Canvas &c, float x, float y, float w, float h, float cut, float u, float fill_alpha = 0.9f)
{
    auto outer = Canvas::chamfer(x, y, w, h, cut, 0, cut, 0);
    c.fill_poly_vgrad(outer, y, y + h, rgb(NAVY700, fill_alpha), rgb(NAVY900, fill_alpha + 0.04f));
    c.stroke_poly_vgrad(outer, y, y + h, rgb(STEEL300, 0.85f), rgb(STEEL500, 0.55f), 1.6f * u);
    float i = 5 * u;
    c.stroke_poly(Canvas::chamfer(x + i, y + i, w - 2 * i, h - 2 * i, cut - i * 0.6f, 0, cut - i * 0.6f, 0),
                  rgb(STEEL400, 0.18f), 1.0f * u);
    // a short yellow notch on the cut corner
    c.line(x + 2 * u, y + cut + 10 * u, x + cut + 10 * u, y + 2 * u, rgb(YELLOW, 0.9f), 2.2f * u);
}

// ---------------------------------------------------------------- input glyphs
float keycap(Canvas &c, float x, float yc, const std::wstring &k, float u)
{
    float px = 15 * u, h = 26 * u;
    float w = std::max(h, c.text_width(k, px, 700, Digits) + 14 * u);
    c.round_rect(x, yc - h / 2, w, h, 5 * u, rgb(NAVY600, 0.95f), rgb(STEEL300, 0.85f), 1.3f * u);
    c.line(x + 4 * u, yc + h / 2 - 1.5f * u, x + w - 4 * u, yc + h / 2 - 1.5f * u, rgb(0x000000, 0.35f), 1.5f * u);
    c.text_mid(k, x + w / 2, yc - 0.5f * u, px, 700, rgb(INK), Center, Digits);
    return w;
}

// which: 0 left button, 1 right button, 2 wheel
float mouse_icon(Canvas &c, float x, float yc, int which, float u)
{
    float w = 18 * u, h = 26 * u, y = yc - h / 2;
    c.round_rect(x, y, w, h, 9 * u, rgb(NAVY600, 0.95f), rgb(STEEL300, 0.85f), 1.3f * u);
    if (which == 0) c.fill_poly(Canvas::chamfer(x + 2.5f * u, y + 2.5f * u, w / 2 - 3 * u, h * 0.42f, 5 * u, 0, 0, 0), rgb(YELLOW));
    if (which == 1) c.fill_poly(Canvas::chamfer(x + w / 2 + 0.5f * u, y + 2.5f * u, w / 2 - 3 * u, h * 0.42f, 0, 5 * u, 0, 0), rgb(YELLOW));
    c.line(x + w / 2, y + 2 * u, x + w / 2, y + h * 0.45f, rgb(STEEL300, 0.85f), 1.2f * u);
    c.line(x + 2 * u, y + h * 0.45f, x + w - 2 * u, y + h * 0.45f, rgb(STEEL300, 0.85f), 1.2f * u);
    if (which == 2) c.round_rect(x + w / 2 - 2.2f * u, y + 4 * u, 4.4f * u, 8 * u, 2 * u, rgb(YELLOW), rgb(0, 0), 0);
    return w;
}

float pad_button(Canvas &c, float x, float yc, wchar_t b, float u)
{
    if (g_ps) {
        const wchar_t symbol = b == L'A' ? L'×' : b == L'B' ? L'○' : b == L'X' ? L'□' : L'△';
        const auto col = b == L'A' ? 0x87ADFF : b == L'B' ? 0xFF958F : b == L'X' ? 0xFFAEDD : 0x72E5C4;
        c.ellipse(x+13*u, yc, 13*u, 13*u, rgb(NAVY800), rgb(col), 1.6f*u);
        c.text_mid(std::wstring(1,symbol), x+13*u, yc, 20*u, 700, rgb(col), Center);
        return 26*u;
    }
    uint32_t col = b == L'A' ? 0x3FB24A : b == L'B' ? 0xD7392F : b == L'X' ? 0x2F73D8 : 0xE8B921;
    float r = 13 * u;
    c.ellipse(x + r, yc, r, r, rgb(col), rgb(0xffffff, 0.35f), 1.2f * u);
    c.text_mid(std::wstring(1, b), x + r, yc - 0.5f * u, 15 * u, 700, rgb(0xffffff), Center, Digits);
    return 2 * r;
}

float pad_shoulder(Canvas &c, float x, float yc, const std::wstring &input, float u)
{
    const std::wstring k = g_ps && input == L"LB" ? L"L1" : g_ps && input == L"RB" ? L"R1" :
        g_ps && input == L"START" ? L"OPTIONS" : input;
    float h = 22 * u, w = std::max(40 * u, c.text_width(k, 14 * u, 700, Digits) + 20 * u);
    c.round_rect(x, yc - h / 2, w, h, h / 2, rgb(0x2A2F3A), rgb(0xffffff, 0.35f), 1.2f * u);
    c.text_mid(k, x + w / 2, yc - 0.5f * u, 14 * u, 700, rgb(0xffffff), Center, Digits);
    return w;
}

// one hint: glyphs then a label. kind: 'k' keycap, 'm' mouse (0/1/2), 'p' pad face button, 's' shoulder
struct Glyph { char kind; std::wstring s; int m; };
float hint(Canvas &c, float x, float yc, const std::vector<Glyph> &g, const std::wstring &label, float u)
{
    for (size_t i = 0; i < g.size(); i++) {
        if (i) x += c.text(L"/", x + 4 * u, yc - c.line_height(15 * u, 400) / 2, 15 * u, 400, rgb(MUTED)) + 8 * u;
        if (g[i].kind == 'k') x += keycap(c, x, yc, g[i].s, u);
        else if (g[i].kind == 'm') x += mouse_icon(c, x, yc, g[i].m, u);
        else if (g[i].kind == 'p') x += pad_button(c, x, yc, g[i].s[0], u);
        else x += pad_shoulder(c, x, yc, g[i].s, u);
    }
    x += 9 * u;
    x += c.text_mid(label, x, yc, 17 * u, 500, rgb(STEEL200));
    return x + 30 * u;
}

void cursor(Canvas &c, float x, float y, float u)
{
    float k = 1.05f * u;
    std::vector<Pt> p = {{0, 0}, {0, 25}, {6.5f, 19.5f}, {10.5f, 29}, {15, 27}, {11, 17.8f}, {19, 17.8f}};
    std::vector<Pt> sh, q;
    for (auto &v : p) { q.push_back({x + v.x * k, y + v.y * k}); sh.push_back({x + v.x * k + 2 * u, y + v.y * k + 3 * u}); }
    c.fill_poly(sh, rgb(0, 0.35f));
    c.fill_poly(q, rgb(0xffffff));
    c.stroke_poly(q, rgb(NAVY900), 1.6f * u);
}

// ---------------------------------------------------------------- backdrop
void backdrop(Canvas &c, float dim, float u, bool left_shade)
{
    float W = (float)c.width(), H = (float)c.height();
    c.draw_backdrop();
    c.fill_rect(0, 0, W, H, rgb(NAVY900, dim));
    if (left_shade) c.rect_hgrad(0, 0, W * 0.62f, H, rgb(NAVY900, 0.82f), rgb(NAVY900, 0.0f));
    c.rect_vgrad(0, H - 220 * u, W, 220 * u, rgb(NAVY900, 0), rgb(NAVY900, 0.7f));
}

// ---------------------------------------------------------------- pause
void draw_pause(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    const float a = ease(s.open);
    backdrop(c, 0.25f * a, u, true);
    web(c, W + 60 * u, -80 * u, 980 * u, 1.62f, 3.12f, 9, 7, 0.05f * a, 1.1f * u);

    const float x0 = std::max(96 * u, W * 0.078f) - (1 - a) * 40 * u;
    // header
    float y = 146 * u;
    std::wstring eyebrow = s.chapter;
    if (!s.district.empty()) eyebrow += (eyebrow.empty() ? L"" : L"  \x00B7  ") + s.district;
    if (!eyebrow.empty()) {
        c.fill_poly(Canvas::slant(x0, y + 4 * u, 8 * u, 20 * u, 4 * u), rgb(YELLOW, a));
        c.text_mid(eyebrow, x0 + 22 * u, y + 14 * u, 21 * u, 500, rgb(STEEL200, a));
    }
    c.text_shadow(TX(L"\x6682\x505C", L"PAUSED"), x0 - 4 * u, y + 30 * u, 78 * u, 900, rgb(INK, a), Left, Sans, 0.3f); // 暂停
    y += 150 * u;
    const float colw = std::min(415*u,W*.30f);
    c.line(x0, y, x0 + colw, y, rgb(STEEL300, 0.28f * a), 1.2f * u);
    c.fill_poly(Canvas::slant(x0, y - 2 * u, 70 * u, 4 * u, 2 * u), rgb(YELLOW, a));

    // entries
    y += 26 * u;
    const float rh = 58 * u;
    hit.items.assign(s.items.size(), Box{});
    for (size_t i = 0; i < s.items.size(); i++) {
        const PauseItem &it = s.items[i];
        if (it.gap_before) {
            y += 12 * u;
            c.line(x0, y, x0 + colw * 0.45f, y, rgb(STEEL300, 0.18f * a), 1.0f * u);
            y += 12 * u;
        }
        float yc = y + rh / 2;
        bool on = (int)i == s.hover;
        hit.items[i] = Box{x0 - 30 * u, y, colw + 40 * u, rh};
        if (on) {
            uint32_t c0 = it.danger ? RED : YELLOW, c1 = it.danger ? RED2 : YELLOW2;
            auto band = Canvas::slant(x0 - 30 * u, yc - 24 * u, colw + 20 * u, 48 * u, 14 * u);
            c.fill_poly(Canvas::slant(x0 - 26 * u, yc - 20 * u, colw + 20 * u, 48 * u, 14 * u), rgb(0, 0.35f * a));
            c.fill_poly_hgrad(band, x0, x0 + colw, rgb(c0, a), rgb(c1, a));
            // a dark tick at the band's left end
            c.fill_poly(Canvas::slant(x0 - 16 * u, yc - 14 * u, 5 * u, 28 * u, 6 * u), rgb(it.danger ? 0x5A0B08 : NAVY900, 0.85f * a));
            c.text_mid(it.label, x0 + 8 * u, yc, 31 * u, 800, rgb(it.danger ? 0xFFFFFF : NAVY900, a));
            if (it.sub) c.text_mid(L"\x203A", x0 + colw - 22 * u, yc - 2 * u, 34 * u, 700, rgb(it.danger ? 0xFFFFFF : NAVY900, a), Center);
        } else {
            c.text_mid(it.label, x0 + 8 * u, yc, 31 * u, 700, rgb(0xDDE4F2, 0.92f * a));
            if (it.sub) c.text_mid(L"\x203A", x0 + colw - 22 * u, yc - 2 * u, 30 * u, 500, rgb(STEEL400, 0.7f * a), Center);
        }
        y += rh;
    }

    // A single live objective leaves the skyline visible. The complete list is in Missions.
    const auto next = std::find_if(s.goals.begin(), s.goals.end(), [](const Goal &g){ return g.done < g.total; });
    if (next != s.goals.end()) {
        const float cw = std::min(530*u, W-x0*2-colw-80*u), cx = W-x0-cw, cy = H-307*u;
        frame(c,cx,cy,cw,158*u,14*u,u,.86f*a);
        c.text_mid(TX(L"当前目标",L"Current objective"),cx+26*u,cy+34*u,19*u,700,rgb(YELLOW,a));
        c.text_mid(std::to_wstring(next->done)+L" / "+std::to_wstring(next->total),
                   cx+cw-26*u,cy+34*u,19*u,600,rgb(STEEL200,a),Right,Digits);
        c.paragraph(next->text,cx+26*u,cy+57*u,cw-52*u,24*u,600,rgb(INK,a),1.16f);
        const float progress=std::clamp(float(next->done)/std::max(1,next->total),0.f,1.f);
        c.fill_rect(cx+26*u,cy+137*u,cw-52*u,3*u,rgb(STEEL500,.55f*a));
        c.fill_rect(cx+26*u,cy+137*u,(cw-52*u)*progress,3*u,rgb(YELLOW,a));
    }

    // footer
    float fy = H - 64 * u;
    c.line(x0, fy - 34 * u, W - x0, fy - 34 * u, rgb(STEEL300, 0.14f * a), 1.0f * u);
    float hx = x0;
    if (!s.show_pad()) {
        hx = hint(c, hx, fy, {{'m', L"", 0}, {'k', L"Enter", 0}}, TX(L"\x9009\x62E9", L"Select"), u);           // 选择
        hx = hint(c, hx, fy, {{'m', L"", 1}, {'k', L"Esc", 0}}, TX(L"\x7EE7\x7EED\x6E38\x620F", L"Resume"), u);  // 继续游戏
        hx = hint(c, hx, fy, {{'m', L"", 2}, {'k', L"\x2191\x2193", 0}}, TX(L"\x79FB\x52A8", L"Move"), u);     // 移动
    } else {
        hx = hint(c, hx, fy, {{'p', L"A", 0}}, TX(L"\x9009\x62E9", L"Select"), u);
        hx = hint(c, hx, fy, {{'p', L"B", 0}, {'s', L"START", 0}}, TX(L"\x7EE7\x7EED\x6E38\x620F", L"Resume"), u);
        hx = hint(c, hx, fy, {{'k', L"\x2191\x2193", 0}}, TX(L"\x79FB\x52A8", L"Move"), u); // 移动
    }
    c.text_mid(s.version, W - x0, fy, 16 * u, 500, rgb(MUTED, 0.8f * a), Right);
}

// ---------------------------------------------------------------- options: controls
void slider(Canvas &c, float x, float yc, float w, const OptionRow &r, bool on, float u, Box &track)
{
    float vw = 70 * u, tx0 = x, tx1 = x + w - vw - 18 * u;
    float t = std::clamp((r.value - r.vmin) / (r.vmax - r.vmin), 0.0f, 1.0f);
    float tx = tx0 + (tx1 - tx0) * t;
    c.fill_rect(tx0, yc - 2 * u, tx1 - tx0, 4 * u, rgb(NAVY500, 0.95f));
    c.fill_rect(tx0, yc - 2 * u, tx - tx0, 4 * u, rgb(on ? YELLOW : 0xC9B04A));
    // default mark
    float td = (r.def_value - r.vmin) / (r.vmax - r.vmin);
    float dx = tx0 + (tx1 - tx0) * std::clamp(td, 0.0f, 1.0f);
    c.line(dx, yc + 7 * u, dx, yc + 12 * u, rgb(STEEL300, 0.6f), 1.5f * u);
    auto th = Canvas::chamfer(tx - 8 * u, yc - 13 * u, 16 * u, 26 * u, 4 * u, 0, 4 * u, 0);
    c.fill_poly(Canvas::chamfer(tx - 6 * u, yc - 10 * u, 16 * u, 26 * u, 4 * u, 0, 4 * u, 0), rgb(0, 0.4f));
    c.fill_poly(th, rgb(on ? YELLOW : 0xE6D27A));
    c.line(tx, yc - 6 * u, tx, yc + 6 * u, rgb(NAVY900, 0.8f), 1.6f * u);
    c.text_mid(r.value_text, x + w, yc, 23 * u, 600, rgb(on ? YELLOW : INK), Right, Digits);
    track = Box{tx0 - 10 * u, yc - 16 * u, tx1 - tx0 + 20 * u, 32 * u};
}

void toggle(Canvas &c, float xr, float yc, bool v, bool on, float u)
{
    float w = 56 * u, h = 28 * u, x = xr - w;
    if (v) c.round_rect(x, yc - h / 2, w, h, h / 2, rgb(on ? YELLOW : 0xE2C440), rgb(0, 0), 0);
    else c.round_rect(x, yc - h / 2, w, h, h / 2, rgb(NAVY800), rgb(on ? STEEL200 : STEEL400, 0.9f), 1.5f * u);
    float kx = v ? x + w - h / 2 : x + h / 2;
    c.ellipse(kx, yc, h / 2 - 4 * u, h / 2 - 4 * u, rgb(v ? NAVY900 : (on ? STEEL200 : STEEL400)), rgb(0, 0), 0);
    c.text_mid(v ? TX(L"\x5F00", L"ON") : TX(L"\x5173", L"OFF"), x - 14 * u, yc, 22 * u, 700, rgb(v ? (on ? YELLOW : INK) : MUTED), Right);
}

void choice(Canvas &c, float x, float yc, float w, const OptionRow &r, bool on, float u, Box &l, Box &rr)
{
    D2D1_COLOR_F arrow = rgb(on ? YELLOW : STEEL300, on ? 1.0f : 0.75f);
    c.text_mid(L"\x2039", x + 10 * u, yc - 3 * u, 32 * u, 600, arrow, Center);
    c.text_mid(L"\x203A", x + w - 10 * u, yc - 3 * u, 32 * u, 600, arrow, Center);
    l = Box{x - 8 * u, yc - 22 * u, 40 * u, 44 * u};
    rr = Box{x + w - 32 * u, yc - 22 * u, 40 * u, 44 * u};
    const std::wstring &v = r.choices.empty() ? std::wstring() : r.choices[std::clamp(r.index, 0, (int)r.choices.size() - 1)];
    c.text_mid(v, x + w / 2, yc - 5 * u, 22 * u, 700, rgb(on ? YELLOW : INK), Center);
    int n = (int)r.choices.size();
    float dw = 18 * u, gap = 5 * u, tot = n * dw + (n - 1) * gap, dx = x + w / 2 - tot / 2;
    for (int i = 0; i < n; i++)
        c.fill_poly(Canvas::slant(dx + i * (dw + gap), yc + 15 * u, dw, 3.5f * u, 2 * u),
                    i == r.index ? rgb(on ? YELLOW : 0xD9C25A) : rgb(STEEL500, 0.7f));
}

// ---------------------------------------------------------------- tabbed pages
// The title, Q / E (LB / RB) around the tabs, and the rule under them with the active tab's yellow bar. ix: the left
// of the title; py: the top of the page frame; rule_r: the right end of the rule. Returns the rule's y.
float tab_header(Canvas &c, const MenuState &s, const std::wstring &title, const std::vector<std::wstring> &names,
                 int active, int hover, float ix, float py, float rule_r, std::vector<Box> &boxes)
{
    const float u = c.u();
    const float hy = py + 70 * u;
    c.text_mid(title, ix, hy, 44 * u, 900, rgb(INK));
    float tx = ix + c.text_width(title, 44 * u, 900) + 62 * u;
    if (!s.show_pad()) tx += keycap(c, tx, hy, L"Q", u) + 26 * u;
    else tx += pad_shoulder(c, tx, hy, L"LB", u) + 26 * u;
    boxes.assign(names.size(), Box{});
    float active_x0 = 0, active_x1 = 0;
    for (size_t i = 0; i < names.size(); i++) {
        bool act = (int)i == active, hov = (int)i == hover;
        float w = c.text_width(names[i], 24 * u, 700);
        c.text_mid(names[i], tx, hy, 24 * u, 700, act ? rgb(YELLOW) : hov ? rgb(INK) : rgb(STEEL300, 0.85f));
        boxes[i] = Box{tx - 14 * u, hy - 28 * u, w + 28 * u, 56 * u};
        if (act) { active_x0 = tx; active_x1 = tx + w; }
        tx += w + 46 * u;
    }
    tx -= 20 * u;
    if (!s.show_pad()) keycap(c, tx, hy, L"E", u);
    else pad_shoulder(c, tx, hy, L"RB", u);
    const float ly = py + 122 * u;
    c.line(ix, ly, rule_r, ly, rgb(STEEL300, 0.22f), 1.2f * u);
    if (active_x1 > active_x0)
        c.fill_poly(Canvas::slant(active_x0 - 6 * u, ly - 3 * u, active_x1 - active_x0 + 12 * u, 5 * u, 3 * u), rgb(YELLOW));
    return ly;
}

// ---------------------------------------------------------------- options page
void draw_options(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    const float a = ease(s.open);
    backdrop(c, 0.62f * a, u, false);
    web(c, -80 * u, H + 60 * u, 900 * u, -1.52f, -0.05f, 8, 6, 0.045f * a, 1.1f * u);

    const float px = std::max(80 * u, W * 0.072f), py = 84 * u, pw = W - 2 * px, ph = H - 2 * py;
    frame(c, px, py + (1 - a) * 30 * u, pw, ph, 30 * u, u, 0.93f * a);
    const OptionTab &tab = s.tabs[std::clamp(s.tab, 0, (int)s.tabs.size() - 1)];

    // header: title, Q/E (or LB/RB), the tabs
    const float ix = px + 52 * u;
    std::vector<std::wstring> names;
    for (const OptionTab &t : s.tabs) names.push_back(t.name);
    const float ly = tab_header(c, s, TX(L"\x9009\x9879", L"OPTIONS"), names, s.tab, s.tab_hover, ix, py, px + pw - 52 * u,
                                hit.tabs); // 选项

    // rows on the left, the description of the hovered row on the right
    const float rx = ix - 14 * u, rw = (pw - 104 * u) * 0.65f;
    const float dx = rx + rw + 60 * u, dw = px + pw - 52 * u - dx;
    // A tab taller than the list area scrolls by whole rows: from s.scroll, moved so the selected row is shown.
    const float top = ly + 22 * u, bottom = py + ph - 100 * u;
    const float rh = 60 * u;
    const int n = (int)tab.rows.size();
    auto height = [&](int i, bool first) { // a section has a gap above it, except at the top of the list
        return tab.rows[i].kind == OptionRow::Section ? 40 * u + (first ? 0 : 16 * u) : rh;
    };
    auto fits = [&](int from, int to) {
        float h = 0;
        for (int i = from; i <= to; i++) h += height(i, i == from);
        return h <= bottom - top + 0.5f * u;
    };
    int max_first = std::max(0, n - 1);
    while (max_first > 0 && fits(max_first - 1, n - 1)) max_first--;
    int first = std::clamp(s.scroll, 0, max_first);
    if (s.row >= 0 && s.row < n) {
        if (s.row < first) first = s.row > 0 && tab.rows[s.row - 1].kind == OptionRow::Section ? s.row - 1 : s.row;
        while (first < s.row && !fits(first, s.row)) first++;
    }
    hit.scroll = first;
    int last = first - 1;
    float y = top;
    hit.rows.assign(tab.rows.size(), Box{});
    hit.left.assign(tab.rows.size(), Box{});
    hit.right.assign(tab.rows.size(), Box{});
    for (int i = first; i < n; i++) {
        if (y + height(i, i == first) > bottom + 0.5f * u) break;
        last = i;
        const OptionRow &r = tab.rows[i];
        if (r.kind == OptionRow::Section) {
            y += i != first ? 16 * u : 0;
            float sy = y + 20 * u;
            float tw = c.text_mid(r.label, rx + 14 * u, sy, 17 * u, 700, rgb(STEEL300, 0.9f));
            c.line(rx + 14 * u + tw + 16 * u, sy, rx + rw, sy, rgb(STEEL300, 0.16f), 1.0f * u);
            y += 40 * u;
            continue;
        }
        bool on = (int)i == s.row;
        float yc = y + rh / 2;
        hit.rows[i] = Box{rx, y, rw, rh};
        if (on) {
            c.fill_poly(Canvas::chamfer(rx, y + 3 * u, rw, rh - 6 * u, 0, 12 * u, 0, 12 * u), rgb(NAVY500, 0.55f));
            c.fill_poly(Canvas::slant(rx, y + 3 * u, 5 * u, rh - 6 * u, 0), rgb(YELLOW));
        }
        float lw = c.text_mid(r.label, rx + 30 * u, yc, 23 * u, on ? 700 : 500, on ? rgb(YELLOW) : rgb(INK, 0.92f));
        float bx = rx + 30 * u + lw + 12 * u;
        bool changed = (r.kind == OptionRow::Slider && std::fabs(r.value - r.def_value) > 1e-4f) ||
                       ((r.kind == OptionRow::Choice || r.kind == OptionRow::Toggle) && r.index != r.def_index);
        if (changed) { c.ellipse(bx + 4 * u, yc, 3.5f * u, 3.5f * u, rgb(YELLOW), rgb(0, 0), 0); bx += 18 * u; }
        if (r.restart) {
            const std::wstring badge = TX(L"\x91CD\x542F\x751F\x6548", L"RESTART");
            float tw = c.text_width(badge, 14 * u, 700);
            c.round_rect(bx, yc - 11 * u, tw + 14 * u, 22 * u, 3 * u, rgb(0, 0), rgb(AMBER, 0.85f), 1.2f * u);
            c.text_mid(badge, bx + 7 * u, yc - 0.5f * u, 14 * u, 700, rgb(AMBER)); // 重启生效
        }
        float cx0 = rx + rw * 0.54f, cx1 = rx + rw - 26 * u;
        switch (r.kind) {
        case OptionRow::Slider: slider(c, cx0, yc, cx1 - cx0, r, on, u, hit.left[i]); break;
        case OptionRow::Toggle: toggle(c, cx1, yc, r.index != 0, on, u); break;
        case OptionRow::Choice: choice(c, cx0, yc, cx1 - cx0, r, on, u, hit.left[i], hit.right[i]); break;
        case OptionRow::Action:
            c.text_mid(r.value_text + L"  \x203A", cx1, yc, 21 * u, 700, on ? rgb(YELLOW) : rgb(STEEL200), Right);
            break;
        case OptionRow::Status: {
            float w = c.text_mid(r.value_text, cx1, yc, 21 * u, 500, rgb(STEEL200), Right);
            if (r.light) c.ellipse(cx1 - w - 14 * u, yc, 5 * u, 5 * u, r.light == 1 ? rgb(0x46C05A) : rgb(STEEL500, 0.9f), rgb(0, 0), 0);
            break;
        }
        default: break;
        }
        y += rh;
    }
    hit.overflow = first > 0 || last < n - 1;
    if (hit.overflow) { // a thin bar beside the rows: where the shown rows are in the tab
        float bx = rx + rw + 14 * u, bh = bottom - top;
        c.fill_rect(bx, top, 3 * u, bh, rgb(STEEL300, 0.12f));
        c.fill_rect(bx, top + bh * first / n, 3 * u, bh * (last + 1 - first) / n, rgb(STEEL200, 0.6f));
    }

    // description column
    c.line(dx - 30 * u, ly + 26 * u, dx - 30 * u, py + ph - 110 * u, rgb(STEEL300, 0.14f), 1.0f * u);
    if (s.row >= 0 && s.row < (int)tab.rows.size() && tab.rows[s.row].kind != OptionRow::Section) {
        const OptionRow &r = tab.rows[s.row];
        float y2 = ly + 44 * u;
        c.text(r.label, dx, y2, 28 * u, 800, rgb(YELLOW));
        y2 += 56 * u;
        y2 += c.paragraph(r.desc, dx, y2, dw, 19 * u, 400, rgb(STEEL200, 0.95f)) + 22 * u;
        if (r.kind == OptionRow::Choice && !r.choice_desc.empty()) {
            for (size_t k = 0; k < r.choices.size() && k < r.choice_desc.size(); k++) {
                bool cur = (int)k == r.index;
                float iy = y2;
                // the box grows with a description that wraps (English ones often take two lines)
                const float bh = c.paragraph_height(r.choice_desc[k], dw - 18 * u, 16.5f * u, 400);
                const float box = std::max(78 * u, bh + 48 * u);
                if (cur) c.fill_poly(Canvas::chamfer(dx - 12 * u, iy - 8 * u, dw + 12 * u, box, 0, 10 * u, 0, 0), rgb(NAVY500, 0.5f));
                c.fill_poly(Canvas::slant(dx - 12 * u, iy - 8 * u, 4 * u, box, 0), cur ? rgb(YELLOW) : rgb(STEEL500, 0.6f));
                std::wstring name = r.choices[k] + ((int)k == r.def_index ? TX(L"\xFF08\x9ED8\x8BA4\xFF09", L" (default)") : L""); // （默认）
                c.text(name, dx + 6 * u, iy, 20 * u, 700, cur ? rgb(YELLOW) : rgb(INK, 0.9f));
                c.paragraph(r.choice_desc[k], dx + 6 * u, iy + 32 * u, dw - 18 * u, 16.5f * u, 400, rgb(MUTED));
                y2 += std::max(86 * u, bh + 56 * u);
            }
        }
        if (r.restart) {
            c.paragraph(TX(L"\x6539\x52A8\x4F1A\x5728\x91CD\x65B0\x542F\x52A8\x6E38\x620F\x540E\x751F\x6548\x3002", L"Takes effect the next time the game starts."), dx, y2, dw, 17 * u, 500, rgb(AMBER)); // 改动会在重新启动游戏后生效。
        }
    }

    // footer: hints, restore defaults
    float fy = py + ph - 56 * u;
    c.line(ix, fy - 36 * u, px + pw - 52 * u, fy - 36 * u, rgb(STEEL300, 0.16f), 1.0f * u);
    float hx = ix;
    if (!s.show_pad()) {
        hx = hint(c, hx, fy, {{'m', L"", 0}}, TX(L"\x9009\x62E9 / \x5207\x6362", L"Select / change"), u);                  // 选择 / 切换
        hx = hint(c, hx, fy, {{'m', L"", 2}, {'k', L"\x2190\x2192", 0}}, TX(L"\x8C03\x6574", L"Adjust"), u);       // 调整
        hx = hint(c, hx, fy, {{'m', L"", 1}, {'k', L"Esc", 0}}, TX(L"\x8FD4\x56DE", L"Back"), u);                // 返回
    } else {
        hx = hint(c, hx, fy, {{'p', L"A", 0}}, TX(L"\x9009\x62E9", L"Select"), u);
        hx = hint(c, hx, fy, {{'k', L"\x2190\x2192", 0}}, TX(L"\x8C03\x6574", L"Adjust"), u);
        hx = hint(c, hx, fy, {{'p', L"B", 0}}, TX(L"\x8FD4\x56DE", L"Back"), u);
    }
    std::wstring rl = TX(L"\x6062\x590D\x672C\x9875\x9ED8\x8BA4", L"Reset this page"); // 恢复本页默认
    float bw = c.text_width(rl, 19 * u, 700) + 44 * u, bx = px + pw - 52 * u - bw, bh = 40 * u;
    auto btn = Canvas::chamfer(bx, fy - bh / 2, bw, bh, 10 * u, 0, 10 * u, 0);
    if (s.reset_hover) c.fill_poly(btn, rgb(YELLOW));
    c.stroke_poly(btn, s.reset_hover ? rgb(YELLOW) : rgb(STEEL300, 0.7f), 1.4f * u);
    c.text_mid(rl, bx + bw / 2, fy, 19 * u, 700, s.reset_hover ? rgb(NAVY900) : rgb(STEEL200), Center);
    if (s.show_pad()) pad_button(c, bx - 40 * u, fy, L'Y', u);
    hit.reset = Box{bx, fy - bh / 2, bw, bh};
}

// ---------------------------------------------------------------- confirmation
void draw_confirm(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    c.fill_rect(0, 0, W, H, rgb(NAVY900, 0.62f));
    float w = 760 * u, h = 250 * u, x = (W - w) / 2, y = (H - h) / 2 - 20 * u;
    frame(c, x, y, w, h, 26 * u, u, 0.97f);
    uint32_t accent = s.confirm_danger ? RED : YELLOW;
    c.fill_poly(Canvas::slant(x + 48 * u, y + 52 * u, 8 * u, 30 * u, 4 * u), rgb(accent));
    c.text_mid(s.confirm_title, x + 70 * u, y + 67 * u, 32 * u, 800, rgb(INK));
    c.paragraph(s.confirm_body, x + 70 * u, y + 108 * u, w - 140 * u, 20 * u, 400, rgb(STEEL200));
    float by = y + h - 62 * u, bh = 48 * u;
    float b1w = c.text_width(s.confirm_ok, 22 * u, 800) + 64 * u, b2w = c.text_width(s.confirm_cancel, 22 * u, 800) + 64 * u;
    float b2x = x + w - 48 * u - b2w, b1x = b2x - 18 * u - b1w;
    auto b1 = Canvas::slant(b1x, by - bh / 2, b1w, bh, 12 * u), b2 = Canvas::slant(b2x, by - bh / 2, b2w, bh, 12 * u);
    bool okh = s.confirm_hover == 0;
    if (okh) c.fill_poly_hgrad(b1, b1x, b1x + b1w, rgb(accent), rgb(s.confirm_danger ? RED2 : YELLOW2));
    else c.stroke_poly(b1, rgb(STEEL300, 0.7f), 1.4f * u);
    c.text_mid(s.confirm_ok, b1x + b1w / 2 + 6 * u, by, 22 * u, 800,
               okh ? rgb(s.confirm_danger ? 0xFFFFFF : NAVY900) : rgb(INK), Center);
    if (!okh) c.fill_poly_hgrad(b2, b2x, b2x + b2w, rgb(YELLOW), rgb(YELLOW2));
    else c.stroke_poly(b2, rgb(STEEL300, 0.7f), 1.4f * u);
    c.text_mid(s.confirm_cancel, b2x + b2w / 2 + 6 * u, by, 22 * u, 800, !okh ? rgb(NAVY900) : rgb(INK), Center);
    hit.ok = Box{b1x, by - bh / 2, b1w + 12 * u, bh};
    hit.cancel = Box{b2x, by - bh / 2, b2w + 12 * u, bh};
}

// ---------------------------------------------------------------- progress (the game's pause pages, redrawn)
// The Latin face has no CJK glyphs: values the game writes in words (yes / no, names) use the Chinese face.
Family face_for(const std::wstring &t)
{
    return std::all_of(t.begin(), t.end(), [](wchar_t ch) { return ch < 128; }) ? Digits : Sans;
}

void check_box(Canvas &c, float x, float yc, float sz, bool done, uint32_t col, float a, float u)
{
    c.stroke_poly(Canvas::chamfer(x, yc - sz / 2, sz, sz, 0, 0, 4 * u, 0), rgb(col, 0.95f * a), 1.8f * u);
    if (done) {
        c.line(x + sz * 0.20f, yc + sz * 0.02f, x + sz * 0.42f, yc + sz * 0.24f, rgb(col, a), 2.6f * u);
        c.line(x + sz * 0.42f, yc + sz * 0.24f, x + sz * 0.86f, yc - sz * 0.30f, rgb(col, a), 2.6f * u);
    }
}

// a button with cut corners: filled when hovered (or always when strong), outlined otherwise
Box cut_button(Canvas &c, float x, float yc, const std::wstring &label, bool hover, bool enabled, bool danger, float u,
               bool strong = false)
{
    float bw = c.text_width(label, 19 * u, 700) + 48 * u, bh = 42 * u;
    auto shape = Canvas::chamfer(x, yc - bh / 2, bw, bh, 10 * u, 0, 10 * u, 0);
    uint32_t acc = danger ? RED : YELLOW;
    if (!enabled) {
        c.stroke_poly(shape, rgb(STEEL500, 0.6f), 1.2f * u);
        c.text_mid(label, x + bw / 2, yc, 19 * u, 700, rgb(MUTED, 0.7f), Center);
    } else if (hover || strong) {
        c.fill_poly_vgrad(shape, yc - bh / 2, yc + bh / 2, rgb(hover ? (danger ? 0xF25A4F : 0xFFE36B) : acc),
                          rgb(danger ? RED2 : (hover ? YELLOW : YELLOW2)));
        c.text_mid(label, x + bw / 2, yc, 19 * u, 700, rgb(danger ? 0xFFFFFF : NAVY900), Center);
    } else {
        c.stroke_poly(shape, rgb(danger ? RED : STEEL300, danger ? 0.9f : 0.75f), 1.4f * u);
        c.text_mid(label, x + bw / 2, yc, 19 * u, 700, rgb(danger ? 0xFF8A80 : STEEL200), Center);
    }
    return Box{x, yc - bh / 2, bw, bh};
}

void draw_bindings(Canvas &c, const MenuState &s, HitMap &hit)
{
    const BindingPage &b = s.bindings;
    const float u = c.u(), w = float(c.width()), h = float(c.height());
    const float x = std::max(80.f * u, w * .072f), y = 84 * u, left = x + 52 * u, right = w - left;
    backdrop(c, .62f, u, false);
    frame(c, x, y, w - 2 * x, h - 2 * y, 30 * u, u);
    const auto title = b.pad ? TX(L"\x624B\x67C4\x6309\x952E", L"Controller") : TX(L"\x952E\x76D8\x4E0E\x9F20\x6807", L"Keyboard & mouse");
    const float top = tab_header(c, s, title, b.groups, b.group, -1, left, y, right, hit.tabs);
    const int slots = b.pad ? 1 : 2;
    const float width = right - left, key_x = left + .49f * width, gap = 12 * u;
    const float slot_w = (right - key_x - (slots - 1) * gap) / slots;
    const float labels_y = top + 32 * u, row_h = 51 * u;
    c.text_mid(TX(L"\x52A8\x4F5C", L"Action"), left + 12 * u, labels_y, 19 * u, 600, rgb(STEEL300));
    c.text_mid(TX(L"\x539F\x7248\x8F93\x5165", L"Game input"), left + .32f * width, labels_y, 19 * u, 600, rgb(STEEL300));
    for (int j = 0; j < slots; ++j) {
        const auto heading = b.pad ? (b.playstation ? L"PlayStation" : L"Xbox") :
            j ? TX(L"\x5907\x7528\x6309\x952E", L"Secondary") : TX(L"\x4E3B\x6309\x952E", L"Primary");
        c.text_mid(heading, key_x + j * (slot_w + gap) + slot_w / 2, labels_y, 19 * u, 600, rgb(STEEL300), Center);
    }
    hit.left.resize(b.rows.size());
    hit.right.resize(b.rows.size());
    for (int i = 0; i < int(b.rows.size()); ++i) {
        const BindingRow &r = b.rows[i];
        const float cy = labels_y + 44 * u + i * row_h;
        const bool selected = b.row == i;
        if (selected) { c.fill_rect(left,cy-row_h*.46f,width,row_h*.92f,rgb(NAVY600,.7f)); c.fill_rect(left,cy-row_h*.46f,3*u,row_h*.92f,rgb(YELLOW)); }
        c.text_mid(r.name, left + 12 * u, cy, 22 * u, selected ? 700 : 500, rgb(selected ? YELLOW : INK));
        c.text_mid(r.original, left + .32f * width, cy, 19 * u, 500, rgb(STEEL300));
        for (int j = 0; j < slots; ++j) {
            Box cell{key_x + j * (slot_w + gap), cy - 20 * u, slot_w, 40 * u};
            (j ? hit.right : hit.left)[i] = cell;
            const bool on = selected && j == b.slot;
            c.round_rect(cell.x, cell.y, cell.w, cell.h, 3 * u, rgb(on ? NAVY500 : NAVY800),
                         rgb(on ? YELLOW : STEEL500), (on ? 2 : 1) * u);
            const auto &label = on && b.listening ? TX(L"\x7B49\x5F85\x8F93\x5165\x2026", L"Listening\x2026") : r.value[j];
            c.text_mid(label, cell.x + cell.w / 2, cy, 20 * u, on ? 700 : 500, rgb(on ? YELLOW : INK), Center);
        }
    }
    const float footer = h - y - 53 * u;
    if (!b.missing.empty()) c.text_mid(b.missing, left, footer - 112 * u, 18 * u, 600, rgb(AMBER));
    if (!b.notice.empty()) c.text_mid(b.notice, left, footer - 76 * u, 19 * u, 600, rgb(INK));
    c.line(left, footer - 41 * u, right, footer - 41 * u, rgb(STEEL400, .45f), u);
    const auto back = TX(L"\x8FD4\x56DE", L"Back");
    hit.back = cut_button(c, left, footer, back, false, !b.listening, false, u);
    const auto reset = TX(L"\x6062\x590D\x9ED8\x8BA4", L"Restore defaults");
    hit.reset = cut_button(c, right - c.text_width(reset, 19 * u, 700) - 48 * u, footer, reset, false, !b.listening, false, u);
    const auto hint = b.listening ? TX(L"Esc \x53D6\x6D88", L"Esc to cancel") :
        s.ps_hints ? TX(L"× 修改   ○ 返回   △ 恢复默认", L"× Edit   ○ Back   △ Reset") :
        s.show_pad() ? TX(L"A \x4FEE\x6539   B \x8FD4\x56DE   Y \x6062\x590D\x9ED8\x8BA4", L"A to edit   B to go back   Y to reset") :
        b.pad ? TX(L"Enter \x4FEE\x6539   Delete \x8FD8\x539F\x6B64\x952E", L"Enter to edit   Delete to restore this button") :
                TX(L"Enter \x4FEE\x6539   Delete \x6E05\x9664", L"Enter to edit   Delete to clear");
    c.text_mid(hint, (left + right) / 2, footer, 18 * u, 500, rgb(STEEL300), Center);
}

void controller_diagram(Canvas &c, float cx, float y, float u, bool ps)
{
    auto pos = [&](float x,float dy) -> Pt { return {cx+x*u,y+dy*u}; };
    const std::vector<Pt> shell = {pos(-125,4),pos(-75,-7),pos(75,-7),pos(125,4),pos(151,29),
        pos(171,105),pos(168,127),pos(147,133),pos(102,99),pos(70,78),pos(-70,78),pos(-102,99),
        pos(-147,133),pos(-168,127),pos(-171,105),pos(-151,29)};
    c.fill_poly_vgrad(shell,y,y+133*u,rgb(NAVY500),rgb(NAVY800));
    c.stroke_poly(shell,rgb(STEEL400),2*u);
    auto circle = [&](float x,float dy,float r) {
        c.ellipse(cx+x*u,y+dy*u,r*u,r*u,rgb(NAVY900),rgb(STEEL400),1.6f*u);
    };
    const float dx = ps ? -102.f : -58.f, dy = ps ? 31.f : 66.f;
    c.line(cx+(dx-14)*u,y+dy*u,cx+(dx+14)*u,y+dy*u,rgb(STEEL200),8*u);
    c.line(cx+dx*u,y+(dy-14)*u,cx+dx*u,y+(dy+14)*u,rgb(STEEL200),8*u);
    circle(ps?-58.f:-102.f,ps?66.f:31.f,19);
    circle(58,66,19);
    if (ps) c.round_rect(cx-47*u,y+7*u,94*u,35*u,5*u,rgb(NAVY800),rgb(STEEL400),u);
    else for (float x : {-17.f,17.f}) circle(x,28,5);
    const wchar_t *const xbox[]={L"A",L"B",L"X",L"Y"}, *const sony[]={L"×",L"○",L"□",L"△"};
    const Pt face[] = {pos(104,54),pos(124,34),pos(84,34),pos(104,14)};
    for (int i=0;i<4;++i) {
        c.ellipse(face[i].x,face[i].y,9.5f*u,9.5f*u,rgb(NAVY900),rgb(STEEL400),u);
        c.text_mid(ps?sony[i]:xbox[i],face[i].x,face[i].y,13*u,700,rgb(i==0?YELLOW:INK),Center);
    }
    c.text_mid(ps?L"L1 / L2":L"LB / LT",cx-116*u,y-16*u,15*u,600,rgb(STEEL200),Center);
    c.text_mid(ps?L"R1 / R2":L"RB / RT",cx+116*u,y-16*u,15*u,600,rgb(STEEL200),Center);
}

void draw_guide(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u=c.u(), w=float(c.width()), h=float(c.height()), x=w*.065f, y=65*u;
    const float left=x+44*u, right=w-left, middle=w*.5f, footer=h-y-45*u;
    backdrop(c,.62f,u,false);
    frame(c,x,y,w-2*x,h-2*y,30*u,u);
    const std::vector<std::wstring> devices={TX(L"键盘与鼠标",L"Keyboard & mouse"),L"Xbox",L"PlayStation"};
    float top=tab_header(c,s,TX(L"操作示意",L"Control guide"),devices,s.guide_device,-1,left,y,right,hit.tabs);
    c.text_mid(s.guide_layout+L"     "+s.guide_swing,middle,top+22*u,21*u,600,rgb(STEEL200),Center);
    top+=66*u;
    if (s.guide_device) {
        controller_diagram(c,middle,top+8*u,u,s.guide_device==2);
        top+=170*u;
    }
    const int per=(int(s.guide_rows.size())+1)/2;
    if (per) {
        const float row=std::min(51*u,(footer-44*u-top)/per);
        for (int i=0;i<int(s.guide_rows.size());++i) {
            const auto &r=s.guide_rows[i];
            const float l=i<per?left:middle+22*u, end=i<per?middle-22*u:right;
            const float cy=top+(i%per+.5f)*row;
            auto value=r.value[0];
            if (!r.value[1].empty()) value+=L"  /  "+r.value[1];
            c.text_mid(r.name,l+6*u,cy,20*u,500,rgb(INK));
            c.text_mid(value,end-6*u,cy,19*u,650,rgb(YELLOW),Right);
            c.line(l,cy+.5f*row,end,cy+.5f*row,rgb(STEEL400,.28f),u);
        }
    }
    hit.back=cut_button(c,left,footer,TX(L"返回",L"Back"),false,true,false,u);
}

void draw_cinema(Canvas &c,const MenuState &s,HitMap &hit)
{
    const float u=c.u(),w=float(c.width()),h=float(c.height());
    const float width=std::min(w*.74f,760*u), x=(w-width)/2, row=62*u;
    const float height=144*u+row*s.msg_answers.size(), y=(h-height)/2;
    frame(c,x,y,width,height,24*u,u);
    c.text_mid(TX(L"电影院",L"Movie theater"),x+44*u,y+54*u,36*u,750,rgb(INK));
    for (int i=0;i<int(s.msg_answers.size());++i) {
        Box b{x+35*u,y+100*u+i*row,width-70*u,row-5*u};
        hit.answers.push_back(b);
        const bool selected=i==s.msg_sel;
        c.fill_rect(b.x,b.y,b.w,b.h,rgb(selected?NAVY500:NAVY800, .97f));
        if (selected) c.fill_rect(b.x,b.y,4*u,b.h,rgb(YELLOW));
        c.text_mid(s.msg_answers[i],b.x+19*u,b.y+b.h/2,24*u,selected?700:500,rgb(selected?YELLOW:INK));
    }
}

void progress_missions(Canvas &c, const MenuState &s, float x0, float top, float x1, float bottom, float a)
{
    const float u = c.u();
    const float lw = (x1 - x0) * 0.60f, dx = x0 + lw + 60 * u, dw = x1 - dx;
    float y = top;
    c.text(s.todo_title.empty() ? TX(L"\x5F85\x529E\x6E05\x5355", L"To-do list") : s.todo_title, x0 + 14 * u, y, 30 * u, 800,
           rgb(YELLOW, a)); // 待办清单
    y += 48 * u;
    if (!s.todo_note.empty()) y += c.paragraph(s.todo_note, x0+14*u, y, lw-26*u, 19*u, 500, rgb(STEEL200,.9f*a)) + 16*u;
    c.line(x0 + 14 * u, y, x0 + lw, y, rgb(STEEL300, 0.18f * a), 1.0f * u);
    int done_n = 0;
    for (const Goal &g : s.goals) done_n += g.done >= g.total;
    if (s.goals.empty())
        c.text_mid(TX(L"\x672C\x7AE0\x6CA1\x6709\x5F85\x529E\x4E8B\x9879", L"Nothing to do in this chapter"), x0 + 14 * u,
                   y + 40 * u, 21 * u, 500, rgb(MUTED, a)); // 本章没有待办事项
    for (size_t i = 0; i < s.goals.size(); i++) {
        const Goal &g = s.goals[i];
        const bool bar = g.total > 1, done = g.done >= g.total;
        const float rh = (bar ? 84 : 66) * u, yc = y + 34 * u;
        if (y + rh > bottom) break;
        check_box(c, x0 + 14 * u, yc, 22 * u, done, done ? GREEN : YELLOW, a, u);
        c.text_mid(g.text, x0 + 52 * u, yc, 23 * u, 600, rgb(INK, (done ? 0.55f : 0.95f) * a));
        c.text_mid(std::to_wstring(g.done) + L" / " + std::to_wstring(g.total), x0 + lw - 10 * u, yc, 22 * u, 600,
                   rgb(done ? GREEN : STEEL200, a), Right, Digits);
        if (bar) {
            float bx = x0 + 52 * u, bw = lw - 62 * u, by = yc + 26 * u;
            float t = std::clamp(g.done / (float)g.total, 0.0f, 1.0f);
            c.fill_rect(bx, by, bw, 5 * u, rgb(NAVY500, 0.9f * a));
            c.fill_poly(Canvas::slant(bx, by, std::max(5 * u, bw * t), 5 * u, 2 * u), rgb(done ? GREEN : YELLOW, a));
        }
        y += rh;
        c.line(x0 + 52 * u, y, x0 + lw, y, rgb(STEEL400, 0.14f * a), 1.0f * u);
    }

    // the right column: how far the list is, then the three numbers
    c.line(dx - 30 * u, top + 4 * u, dx - 30 * u, bottom - 10 * u, rgb(STEEL300, 0.14f * a), 1.0f * u);
    float ry = top + 6 * u;
    c.text(TX(L"\x672C\x7AE0\x6E05\x5355", L"This chapter's list"), dx, ry, 18 * u, 600, rgb(MUTED, a)); // 本章清单
    ry += 38 * u;
    if (!s.goals.empty()) {
        float w = c.text(std::to_wstring(done_n), dx, ry, 64 * u, 700, rgb(INK, a), Left, Digits);
        float w2 = c.text(L" / " + std::to_wstring(s.goals.size()), dx + w, ry + 26 * u, 32 * u, 600, rgb(STEEL300, a), Left,
                          Digits);
        c.text(TX(L"\x5DF2\x5B8C\x6210", L"done"), dx + w + w2 + 12 * u, ry + 34 * u, 20 * u, 600, rgb(STEEL200, a)); // 已完成
        ry += 96 * u;
        int n = (int)s.goals.size();
        float gap = 6 * u, sw = (dw - gap * (n - 1)) / n;
        for (int i = 0; i < n; i++)
            c.fill_poly(Canvas::slant(dx + i * (sw + gap), ry, sw, 6 * u, 3 * u),
                        s.goals[i].done >= s.goals[i].total ? rgb(GREEN, a) : rgb(NAVY500, 0.9f * a));
        ry += 46 * u;
    } else {
        c.text(L"\x2014", dx, ry, 48 * u, 600, rgb(STEEL300, a), Left, Digits);
        ry += 96 * u;
    }
    const std::wstring lab[3] = {TX(L"\x82F1\x96C4\x70B9\x6570", L"Hero points"), TX(L"\x6E38\x620F\x65F6\x95F4", L"Play time"),
                                  TX(L"\x5B8C\x6210\x5EA6", L"Completion")}; // 英雄点数 游戏时间 完成度
    const std::wstring val[3] = {s.hero_points, s.play_time, s.completion};
    for (int i = 0; i < 3; i++) {
        if (val[i].empty()) continue;
        c.line(dx, ry, dx + dw, ry, rgb(STEEL300, 0.16f * a), 1.0f * u);
        c.text_mid(lab[i], dx, ry + 40 * u, 19 * u, 500, rgb(MUTED, a));
        c.text_mid(val[i], dx + dw, ry + 40 * u, 34 * u, 600, rgb(INK, a), Right, Digits);
        ry += 80 * u;
    }
}

void progress_stats(Canvas &c, const MenuState &s, HitMap &hit, float x0, float top, float x1, float bottom, float a)
{
    const float u = c.u();
    const float gw = (x1 - x0) * 0.30f, lx = x0 + gw + 56 * u;
    hit.groups.assign(s.groups.size(), Box{});
    float y = top;
    const float gh = 64 * u;
    for (size_t i = 0; i < s.groups.size(); i++) {
        const StatGroup &g = s.groups[i];
        bool cur = (int)i == s.group, hov = (int)i == s.group_hover;
        float yc = y + gh / 2;
        hit.groups[i] = Box{x0, y, gw, gh};
        if (cur) {
            c.fill_poly(Canvas::chamfer(x0, y + 3 * u, gw, gh - 6 * u, 0, 12 * u, 0, 12 * u), rgb(NAVY500, 0.55f * a));
            c.fill_poly(Canvas::slant(x0, y + 3 * u, 5 * u, gh - 6 * u, 0), rgb(YELLOW, a));
        } else if (hov) {
            c.fill_poly(Canvas::chamfer(x0, y + 3 * u, gw, gh - 6 * u, 0, 12 * u, 0, 12 * u), rgb(NAVY500, 0.25f * a));
        }
        c.text_mid(g.name, x0 + 28 * u, yc, 23 * u, cur ? 700 : 500, cur ? rgb(YELLOW, a) : rgb(INK, (hov ? 1.0f : 0.88f) * a));
        int done = 0, goals = 0;
        for (const StatLine &l : g.lines) { goals += l.state != 0; done += l.state == 1; }
        if (goals)
            c.text_mid(std::to_wstring(done) + L" / " + std::to_wstring(goals), x0 + gw - 20 * u, yc, 18 * u, 600,
                       rgb(cur ? STEEL200 : MUTED, a), Right, Digits);
        y += gh;
    }
    c.line(lx - 28 * u, top + 4 * u, lx - 28 * u, bottom - 10 * u, rgb(STEEL300, 0.14f * a), 1.0f * u);
    if (s.groups.empty()) return;
    const StatGroup &g = s.groups[std::clamp(s.group, 0, (int)s.groups.size() - 1)];
    c.text(g.name, lx, top - 2 * u, 30 * u, 800, rgb(YELLOW, a));
    float ly = top + 62 * u;
    const float rh = 54 * u;
    const int n = (int)g.lines.size();
    const int fit = std::max(1, (int)((bottom - 10 * u - ly) / rh));
    const int first = std::clamp(s.line_scroll, 0, std::max(0, n - fit));
    hit.line_scroll = first;
    hit.line_fit = fit;
    for (int i = first; i < n && i < first + fit; i++) {
        const StatLine &l = g.lines[i];
        float yc = ly + rh / 2;
        if ((i - first) % 2 == 0) c.fill_rect(lx - 12 * u, ly, x1 - lx + 12 * u, rh, rgb(NAVY600, 0.22f * a));
        float tx = lx;
        if (l.state) {
            check_box(c, lx, yc, 18 * u, l.state == 1, l.state == 1 ? GREEN : STEEL400, a, u);
            tx += 34 * u;
        }
        c.text_mid(l.label, tx, yc, 21 * u, 500, rgb(INK, 0.92f * a));
        uint32_t vc = l.state == 1 ? GREEN : l.state == 2 ? YELLOW : INK;
        c.text_mid(l.value, x1 - 14 * u, yc, 22 * u, 600, rgb(vc, a), Right, face_for(l.value));
        ly += rh;
    }
    if (n > fit) { // where the shown lines are in the list
        float bx = x1 + 14 * u, by = top + 62 * u, bh = fit * rh;
        c.fill_rect(bx, by, 3 * u, bh, rgb(STEEL300, 0.12f * a));
        c.fill_rect(bx, by + bh * first / n, 3 * u, bh * fit / n, rgb(STEEL200, 0.6f * a));
    }
}

void progress_saves(Canvas &c, const MenuState &s, HitMap &hit, float x0, float top, float x1, float bottom, float a)
{
    const float u = c.u();
    const float lw = (x1 - x0) * 0.60f, dx = x0 + lw + 60 * u, dw = x1 - dx;
    hit.slots.assign(s.slots.size(), Box{});
    hit.slot_save = hit.slot_load = Box{};
    float y = top + 4 * u;
    const float ch = 112 * u, gap = 12 * u;
    for (size_t i = 0; i < s.slots.size(); i++) {
        const SaveSlot &sl = s.slots[i];
        const bool cur = (int)i == s.slot, empty = sl.name.empty();
        auto card = Canvas::chamfer(x0, y, lw, ch, 0, 18 * u, 0, 18 * u);
        c.fill_poly(card, rgb(cur ? NAVY500 : NAVY800, (cur ? 0.6f : 0.55f) * a));
        c.stroke_poly(card, cur ? rgb(YELLOW, 0.9f * a) : rgb(STEEL400, 0.35f * a), (cur ? 1.6f : 1.0f) * u);
        if (cur) c.fill_poly(Canvas::slant(x0, y, 6 * u, ch, 0), rgb(YELLOW, a));
        hit.slots[i] = Box{x0, y, lw, ch};
        c.text_mid(std::to_wstring(i + 1), x0 + 52 * u, y + ch / 2, 60 * u, 700, rgb(cur ? YELLOW : STEEL500, a), Center,
                   Digits);
        const float tx = x0 + 108 * u;
        if (empty) {
            c.text_mid(TX(L"空存档位",L"Empty slot"),tx,y+ch/2,23*u,600,rgb(MUTED,a));
        } else {
            c.text_mid(sl.name, tx, y + 48 * u, 27 * u, 800, rgb(INK, a), Left, face_for(sl.name));
            if (!sl.detail.empty()) c.text_mid(sl.detail, tx, y + 88 * u, 18 * u, 500, rgb(STEEL200, 0.95f * a));
        }
        if (!sl.date.empty()) c.text_mid(sl.date, x0 + lw - 30 * u, y + 40 * u, 17 * u, 500, rgb(MUTED, a), Right, Digits);
        y += ch + gap;
    }

    // the right column: what the buttons do, the last result, new game
    c.line(dx - 30 * u, top + 4 * u, dx - 30 * u, bottom - 10 * u, rgb(STEEL300, 0.14f * a), 1.0f * u);
    float ry = top;
    c.text(TX(L"\x5B58\x6863\x4F4D ", L"Slot ") + std::to_wstring(std::clamp(s.slot, 0, 99) + 1), dx, ry, 30 * u, 800,
           rgb(YELLOW, a)); // 存档位
    ry += 64*u;
    if (s.slot>=0 && s.slot<(int)s.slots.size()) {
        const auto &target=s.slots[s.slot];
        const bool empty=target.name.empty();
        c.text_mid(empty ? TX(L"空存档位",L"Empty slot") : target.name,dx,ry,25*u,700,rgb(INK,a));
        ry+=48*u;
        if (!target.detail.empty()) ry+=c.paragraph(target.detail,dx,ry,dw,19*u,500,rgb(STEEL200,a))+17*u;
        if (!target.date.empty()) { c.text_mid(target.date,dx,ry,18*u,500,rgb(MUTED,a)); ry+=38*u; }
        hit.slot_save=cut_button(c,dx,ry+29*u,TX(L"保存到这里",L"Save here"),s.slot_button==0,true,false,u,s.slot_button<0);
        hit.slot_load=cut_button(c,dx+hit.slot_save.w+16*u,ry+29*u,TX(L"读取",L"Load"),s.slot_button==1,!empty,false,u);
        ry+=86*u;
    }
    if (!s.save_note.empty()) {
        c.ellipse(dx + 6 * u, ry + 14 * u, 5 * u, 5 * u, rgb(s.save_note_ok ? GREEN : RED, a), rgb(0, 0), 0);
        c.text_mid(s.save_note, dx + 22 * u, ry + 14 * u, 19 * u, 600, rgb(s.save_note_ok ? GREEN : 0xFF8A80, a));
    }
    // new game at the bottom of the column
    float ny = bottom - 30 * u;
    c.paragraph(TX(L"\x4ECE\x7B2C 1 \x7AE0\x91CD\x65B0\x5F00\x59CB\x3002\x6CA1\x6709\x4FDD\x5B58\x7684\x8FDB\x5EA6\x4F1A\x4E22\x5931\x3002",
                   L"Starts again from chapter 1. Progress that is not saved is lost."),
                dx, ny - 104 * u, dw, 17 * u, 400, rgb(MUTED, a)); // 从第 1 章重新开始。没有保存的进度会丢失。
    hit.newgame = cut_button(c, dx, ny - 4 * u, TX(L"\x65B0\x6E38\x620F", L"New game"), s.newgame_hover, true, true, u); // 新游戏
}

void draw_progress(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    const float a = ease(s.open);
    backdrop(c, 0.62f * a, u, false);
    web(c, W + 80 * u, H + 60 * u, 900 * u, 3.2f, 4.66f, 8, 6, 0.045f * a, 1.1f * u);
    const float px = std::max(80 * u, W * 0.072f), py = 84 * u, pw = W - 2 * px, ph = H - 2 * py;
    frame(c, px, py + (1 - a) * 30 * u, pw, ph, 30 * u, u, 0.93f * a);
    const float ix = px + 52 * u, rr = px + pw - 52 * u;
    const float ly = tab_header(c, s, TX(L"\x8FDB\x5EA6", L"PROGRESS"), s.prog_tabs, s.prog_tab, s.prog_tab_hover, ix, py, rr,
                                hit.tabs); // 进度
    const float top = ly + 34 * u, bottom = py + ph - 100 * u;
    if (s.prog_tab == 0) progress_missions(c, s, ix, top, rr, bottom, a);
    else if (s.prog_tab == 1) progress_stats(c, s, hit, ix, top, rr, bottom, a);
    else progress_saves(c, s, hit, ix, top, rr, bottom, a);

    float fy = py + ph - 56 * u;
    c.line(ix, fy - 36 * u, rr, fy - 36 * u, rgb(STEEL300, 0.16f), 1.0f * u);
    float hx = ix;
    const bool kbm = !s.show_pad();
    // what up / down and left / right do on this tab
    std::wstring ud, lr;
    if (s.prog_tab == 1) {
        ud = TX(L"\x5206\x7C7B", L"Group"); // 分类
        if (hit.line_fit > 0 && !s.groups.empty() &&
            (int)s.groups[std::clamp(s.group, 0, (int)s.groups.size() - 1)].lines.size() > hit.line_fit)
            lr = TX(L"\x7FFB\x9875", L"Page"); // 翻页
    } else if (s.prog_tab == 2) {
        ud = TX(L"\x5B58\x6863\x4F4D", L"Slot"); // 存档位
        lr = TX(L"\x4FDD\x5B58 / \x8BFB\x53D6", L"Save / load");
    }
    if (kbm) {
        if (s.prog_tab == 2) hx = hint(c, hx, fy, {{'m', L"", 0}, {'k', L"Enter", 0}}, TX(L"\x9009\x62E9", L"Select"), u); // 选择
        if (!ud.empty()) hx = hint(c, hx, fy, {{'k', L"\x2191\x2193", 0}}, ud, u);
        if (!lr.empty()) hx = hint(c, hx, fy, {{'k', L"\x2190\x2192", 0}}, lr, u);
        hx = hint(c, hx, fy, {{'k', L"Q", 0}, {'k', L"E", 0}}, TX(L"\x5207\x6362\x5206\x9875", L"Switch tab"), u); // 切换分页
        hx = hint(c, hx, fy, {{'m', L"", 1}, {'k', L"Esc", 0}}, TX(L"\x8FD4\x56DE", L"Back"), u);               // 返回
    } else {
        if (s.prog_tab == 2) hx = hint(c, hx, fy, {{'p', L"A", 0}}, TX(L"\x9009\x62E9", L"Select"), u);
        if (!ud.empty()) hx = hint(c, hx, fy, {{'k', L"\x2191\x2193", 0}}, ud, u);
        if (!lr.empty()) hx = hint(c, hx, fy, {{'k', L"\x2190\x2192", 0}}, lr, u);
        hx = hint(c, hx, fy, {{'s', L"LB", 0}, {'s', L"RB", 0}}, TX(L"\x5207\x6362\x5206\x9875", L"Switch tab"), u);
        hx = hint(c, hx, fy, {{'p', L"B", 0}}, TX(L"\x8FD4\x56DE", L"Back"), u);
    }
}

// ---------------------------------------------------------------- title
// Over the game's title screen: its 4:3 picture stays in the middle; the bars beside it get the picture blurred, the
// game's own "press START" line is covered by the port's menu and footer, and the Chinese release's credit is kept.
void draw_title(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    const float a = ease(s.open);
    if (s.title_backdrop) c.draw_image();
    const float aw = H * 4 / 3, ax = (W - aw) / 2;
    if (ax > 1) {
        for (float bx : {0.0f, ax + aw}) {
            c.push_clip(bx, 0, ax, H);
            c.draw_backdrop();
            c.fill_rect(bx, 0, ax, H, rgb(NAVY900, 0.45f));
            c.pop_clip();
        }
        c.rect_hgrad(ax, 0, 60 * u, H, rgb(NAVY900, 0.55f), rgb(NAVY900, 0));
        c.rect_hgrad(ax + aw - 60 * u, 0, 60 * u, H, rgb(NAVY900, 0), rgb(NAVY900, 0.55f));
    }
    c.rect_hgrad(0, 0, W * 0.48f, H, rgb(NAVY900, 0.88f * a), rgb(NAVY900, 0));
    // the band hides the game's own prompt completely (any see-through shows its yellow letters)
    c.rect_vgrad(0, H - 340 * u, W, 150 * u, rgb(NAVY900, 0), rgb(NAVY900, a));
    c.fill_rect(0, H - 190 * u, W, 190 * u, rgb(NAVY900, a));
    web(c, -60 * u, H + 40 * u, 760 * u, -1.52f, -0.05f, 8, 6, 0.05f * a, 1.1f * u);

    const float x0 = std::max(96 * u, W * 0.078f) - (1 - a) * 40 * u;
    const float colw = 430 * u, rh = 62 * u;
    float y = H * 0.40f;
    c.fill_poly(Canvas::slant(x0, y - 30 * u, 8 * u, 20 * u, 4 * u), rgb(YELLOW, a));
    c.text_mid(s.version, x0 + 22 * u, y - 20 * u, 19 * u, 500, rgb(STEEL200, a));
    y += 6 * u;
    c.line(x0, y, x0 + colw, y, rgb(STEEL300, 0.28f * a), 1.2f * u);
    c.fill_poly(Canvas::slant(x0, y - 2 * u, 70 * u, 4 * u, 2 * u), rgb(YELLOW, a));
    y += 22 * u;
    hit.items.assign(s.items.size(), Box{});
    for (size_t i = 0; i < s.items.size(); i++) {
        const PauseItem &it = s.items[i];
        if (it.gap_before) y += 18 * u;
        float yc = y + rh / 2;
        bool on = (int)i == s.hover;
        hit.items[i] = Box{x0 - 30 * u, y, colw + 40 * u, rh};
        if (on) {
            uint32_t c0 = it.danger ? RED : YELLOW, c1 = it.danger ? RED2 : YELLOW2;
            c.fill_poly(Canvas::slant(x0 - 26 * u, yc - 21 * u, colw + 20 * u, 50 * u, 14 * u), rgb(0, 0.35f * a));
            c.fill_poly_hgrad(Canvas::slant(x0 - 30 * u, yc - 25 * u, colw + 20 * u, 50 * u, 14 * u), x0, x0 + colw,
                              rgb(c0, a), rgb(c1, a));
            c.fill_poly(Canvas::slant(x0 - 16 * u, yc - 14 * u, 5 * u, 28 * u, 6 * u), rgb(it.danger ? 0x5A0B08 : NAVY900, 0.85f * a));
            c.text_mid(it.label, x0 + 8 * u, yc, 33 * u, 800, rgb(it.danger ? 0xFFFFFF : NAVY900, a));
        } else {
            c.text_shadow(it.label, x0 + 8 * u, yc - c.line_height(33 * u, 700) / 2, 33 * u, 700, rgb(0xDDE4F2, 0.95f * a),
                          Left, Sans, 0.5f);
        }
        y += rh;
    }
    if (s.hover >= 0 && s.hover < (int)s.items.size() && !s.items[s.hover].note.empty())
        c.text_mid(s.items[s.hover].note, x0 + 8 * u, y + 30 * u, 19 * u, 500, rgb(STEEL200, 0.9f * a));

    if (!s.credit.empty()) c.text_mid(s.credit, W / 2, H - 132 * u, 19 * u, 500, rgb(STEEL200, 0.85f * a), Center);
    float fy = H - 64 * u;
    c.line(x0, fy - 34 * u, W - x0, fy - 34 * u, rgb(STEEL300, 0.14f * a), 1.0f * u);
    float hx = x0;
    if (!s.show_pad()) {
        hx = hint(c, hx, fy, {{'m', L"", 0}, {'k', L"Enter", 0}}, TX(L"\x9009\x62E9", L"Select"), u);
        hx = hint(c, hx, fy, {{'m', L"", 2}, {'k', L"\x2191\x2193", 0}}, TX(L"\x79FB\x52A8", L"Move"), u);
    } else {
        hx = hint(c, hx, fy, {{'p', L"A", 0}, {'s', L"START", 0}}, TX(L"\x9009\x62E9", L"Select"), u);
        hx = hint(c, hx, fy, {{'k', L"\x2191\x2193", 0}}, TX(L"\x79FB\x52A8", L"Move"), u); // 移动
    }
}

// ---------------------------------------------------------------- batch 2: the game's own pages redrawn
// Drawn over the game's page, which still runs underneath: every panel covers the game's own frame (its 4:3 page,
// or its message box) so none of it shows through.

// a page title without tabs: the title, the rule under it with a short yellow bar. Returns the rule's y.
float plain_header(Canvas &c, const std::wstring &title, float ix, float py, float rule_r, float a)
{
    const float u = c.u(), hy = py + 70 * u;
    c.text_mid(title, ix, hy, 44 * u, 900, rgb(INK, a));
    const float ly = py + 122 * u;
    c.line(ix, ly, rule_r, ly, rgb(STEEL300, 0.22f * a), 1.2f * u);
    c.fill_poly(Canvas::slant(ix - 6 * u, ly - 3 * u, 96 * u, 5 * u, 3 * u), rgb(YELLOW, a));
    return ly;
}

// hero points at the right end of a header line
void points_badge(Canvas &c, const std::wstring &label, int points, float xr, float yc, float a)
{
    const float u = c.u();
    const std::wstring v = std::to_wstring(points);
    const float vw = c.text_width(v, 42 * u, 800, Digits);
    c.text_mid(v, xr, yc, 42 * u, 800, rgb(YELLOW, a), Right, Digits);
    c.text_mid(label, xr - vw - 20 * u, yc + 2 * u, 19 * u, 600, rgb(STEEL200, a), Right);
}

// where the game's icon goes: a dark well (the caller draws the icon over it in game; previews show a web)
void icon_well(Canvas &c, float x, float y, float sz, bool lit, float a)
{
    const float u = c.u();
    auto well = Canvas::chamfer(x, y, sz, sz, 0, 10 * u, 0, 10 * u);
    c.fill_poly_vgrad(well, y, y + sz, rgb(0x0B1020, 0.95f * a), rgb(0x060912, 0.95f * a));
    c.stroke_poly(well, rgb(lit ? YELLOW : STEEL500, (lit ? 0.75f : 0.5f) * a), 1.2f * u);
}

// the chip under a tile and the price line: what buying it means now
std::wstring shop_chip(const ShopCard &it)
{
    if (it.status == 1) return TX(L"\x5DF2\x8D2D\x4E70", L"Purchased"); // 已购买
    if (it.status == 3) return TX(L"\x65E0\x6CD5\x8D2D\x4E70", L"Not available"); // 无法购买
    auto price=std::to_wstring(it.cost) + TX(L" \x70B9", L" pts");
    if (it.status==2) price += TX(L" · 点数不足",L" · Insufficient points");
    return price; // 点
}
uint32_t shop_chip_color(const ShopCard &it)
{
    return it.status == 1 ? GREEN : it.status == 2 ? 0xFF8A80 : it.status == 3 ? MUTED : YELLOW;
}

void draw_shop(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    const float a = ease(s.open);
    backdrop(c, 0.62f * a, u, false);
    web(c, W + 80 * u, H + 60 * u, 900 * u, 3.2f, 4.66f, 8, 6, 0.045f * a, 1.1f * u);
    const float px = std::max(80 * u, W * 0.072f), py = 84 * u, pw = W - 2 * px, ph = H - 2 * py;
    frame(c, px, py + (1 - a) * 30 * u, pw, ph, 30 * u, u, 0.93f * a);
    const float ix = px + 52 * u, rr = px + pw - 52 * u;
    const float ly = plain_header(c, s.shop_title.empty() ? TX(L"\x5347\x7EA7\x5546\x5E97", L"UPGRADES STORE") : s.shop_title,
                                  ix, py, rr, a); // 升级商店
    points_badge(c, s.shop_points_label.empty() ? TX(L"\x5F53\x524D\x82F1\x96C4\x70B9\x6570", L"CURRENT HERO POINTS")
                                                : s.shop_points_label,
                 s.shop_points, rr, py + 70 * u, a); // 当前英雄点数
    const float top = ly + 34 * u, bottom = py + ph - 100 * u;
    const int n = (int)s.shop_items.size();

    // List and detail share the native selection index and original item artwork.
    const float lw = (rr-ix)*.48f, rh=78*u, gap=6*u;
    const int rows=std::max(1,int((bottom-top+gap)/(rh+gap)));
    const int sel=std::clamp(s.shop_sel,0,std::max(0,n-1));
    const int first=std::clamp(s.shop_scroll,std::max(0,sel-rows+1),std::min(sel,std::max(0,n-rows)));
    hit.shop_scroll=first; hit.shop_cols=1;
    hit.shop_tiles.assign(n, Box{}); hit.icons.assign(n+1, Box{});
    for (int i=first;i<n && i<first+rows;++i) {
        const auto &item=s.shop_items[i];
        const float y=top+(i-first)*(rh+gap), edge=ix+lw;
        const bool selected=i==sel;
        hit.shop_tiles[i]={ix,y,lw,rh};
        c.fill_rect(ix,y,lw,rh,rgb(selected ? NAVY500 : NAVY800, (selected || i==s.shop_hover ? .86f : .55f)*a));
        if (selected) c.fill_rect(ix,y,4*u,rh,rgb(YELLOW,a));
        const float icon=58*u;
        hit.icons[i]={ix+13*u,y+10*u,icon,icon};
        const float tx=ix+86*u;
        const float name_size=std::min(22*u,22*u*(edge-tx-16*u)/std::max(1.f,c.text_width(item.name,22*u,700)));
        c.text_mid(item.name,tx,y+26*u,name_size,700,rgb(selected ? INK : STEEL200,a));
        const auto state=shop_chip(item);
        c.text_mid(state,tx,y+55*u,17*u,600,rgb(shop_chip_color(item),a),Left,face_for(state));
    }
    if (!n) c.paragraph(s.shop_help,ix,top,lw,22*u,600,rgb(MUTED,a));
    if (n>rows) {
        const float bh=rows*(rh+gap)-gap;
        c.fill_rect(ix+lw+7*u,top,3*u,bh,rgb(STEEL400,.2f*a));
        c.fill_rect(ix+lw+7*u,top+bh*first/n,3*u,bh*rows/n,rgb(YELLOW,.8f*a));
    }

    // the chosen upgrade, right
    const float dx = ix + lw + 60 * u, dw = rr - dx;
    c.line(dx - 30 * u, top + 4 * u, dx - 30 * u, bottom - 10 * u, rgb(STEEL300, 0.14f * a), 1.0f * u);
    hit.buy = Box{};
    hit.answers.clear();
    if (n > 0) {
        const ShopCard &it = s.shop_items[sel];
        const float big = 124 * u;
        icon_well(c, dx, top, big, true, a);
        hit.icons[n] = Box{dx + 6 * u, top + 6 * u, big - 12 * u, big - 12 * u};
        hit.icon_big = sel;
        const float tx = dx + big + 28 * u, tww = rr - tx;
        float y = top + 4 * u;
        c.text(it.category, tx, y, 19 * u, 600, rgb(STEEL300, a));
        y += 34 * u;
        y += c.paragraph(it.name, tx, y, tww, 32 * u, 800, rgb(INK, a), 1.25f) + 8 * u;
        const uint32_t sc = it.status == 1 ? GREEN : it.status == 0 ? YELLOW : it.status == 2 ? 0xFF8A80 : MUTED;
        c.text(it.state, tx, y, 19 * u, 600, rgb(sc, a));
        y = std::max(y + 44 * u, top + big + 30 * u);
        y += c.paragraph(it.desc, dx, y, dw, 21 * u, 400, rgb(STEEL200, 0.95f * a)) + 30 * u;
        // price
        c.line(dx, y, rr, y, rgb(STEEL300, 0.14f * a), 1.0f * u);
        y += 40 * u;
        c.text_mid(TX(L"\x4EF7\x683C", L"Price"), dx, y, 20 * u, 500, rgb(STEEL300, a)); // 价格
        const std::wstring chip = it.status == 1 ? shop_chip(it) : std::to_wstring(it.cost) + TX(L" \x70B9", L" pts");
        c.text_mid(chip, rr, y, 30 * u, 800, rgb(shop_chip_color(it), a), Right, face_for(chip));
        y += 70 * u;
        if (s.shop_asking) { // the game's question, inline
            c.fill_poly(Canvas::slant(dx, y - 16 * u, 6 * u, 32 * u, 3 * u), rgb(YELLOW, a));
            c.text_mid(s.shop_question, dx + 20 * u, y, 26 * u, 800, rgb(INK, a));
            y += 64 * u;
            float bx = dx;
            hit.answers.assign(s.shop_answers.size(), Box{});
            for (size_t k = 0; k < s.shop_answers.size(); k++) {
                bool on = (int)k == s.shop_answer;
                hit.answers[k] = cut_button(c, bx, y, s.shop_answers[k], on, true, false, u);
                bx += hit.answers[k].w + 16 * u;
            }
        } else {
            const std::wstring label = it.status == 1   ? TX(L"\x5DF2\x8D2D\x4E70", L"Purchased")              // 已购买
                                       : it.status == 2 ? TX(L"\x82F1\x96C4\x70B9\x6570\x4E0D\x8DB3", L"Not enough hero points") // 英雄点数不足
                                       : it.status == 3 ? TX(L"\x65E0\x6CD5\x8D2D\x4E70", L"Not available")     // 无法购买
                                                        : TX(L"\x8D2D\x4E70", L"Purchase");                     // 购买
            hit.buy = cut_button(c, dx, y, label, s.buy_hover, it.status == 0, false, u, it.status == 0);
        }
    }
    if (!s.shop_help.empty()) c.paragraph(s.shop_help, dx, bottom - 52 * u, dw, 17 * u, 400, rgb(MUTED, a));

    float fy = py + ph - 56 * u;
    c.line(ix, fy - 36 * u, rr, fy - 36 * u, rgb(STEEL300, 0.16f), 1.0f * u);
    float hx = ix;
    const bool kbm = !s.show_pad();
    if (s.shop_asking) {
        if (kbm) {
            hx = hint(c, hx, fy, {{'m', L"", 0}, {'k', L"Enter", 0}}, TX(L"\x786E\x5B9A", L"Confirm"), u); // 确定
            hx = hint(c, hx, fy, {{'k', L"\x2190\x2192", 0}}, TX(L"\x9009\x62E9", L"Choose"), u);           // 选择
            hx = hint(c, hx, fy, {{'m', L"", 1}, {'k', L"Esc", 0}}, TX(L"\x53D6\x6D88", L"Cancel"), u);     // 取消
        } else {
            hx = hint(c, hx, fy, {{'p', L"A", 0}}, TX(L"\x786E\x5B9A", L"Confirm"), u);
            hx = hint(c, hx, fy, {{'k', L"\x2190\x2192", 0}}, TX(L"\x9009\x62E9", L"Choose"), u);
            hx = hint(c, hx, fy, {{'p', L"B", 0}}, TX(L"\x53D6\x6D88", L"Cancel"), u);
        }
    } else if (kbm) {
        hx = hint(c, hx, fy, {{'m', L"", 0}, {'k', L"Enter", 0}}, TX(L"\x8D2D\x4E70", L"Purchase"), u);                 // 购买
        hx = hint(c, hx, fy, {{'k', L"\x2190\x2192\x2191\x2193", 0}}, TX(L"\x9009\x62E9\x5347\x7EA7", L"Choose"), u); // 选择升级
        hx = hint(c, hx, fy, {{'m', L"", 1}, {'k', L"Esc", 0}}, TX(L"\x79BB\x5F00\x5546\x5E97", L"Leave the store"), u); // 离开商店
    } else {
        hx = hint(c, hx, fy, {{'p', L"A", 0}}, TX(L"\x8D2D\x4E70", L"Purchase"), u);
        hx = hint(c, hx, fy, {{'k', L"\x2190\x2192\x2191\x2193", 0}}, TX(L"\x9009\x62E9\x5347\x7EA7", L"Choose"), u);
        hx = hint(c, hx, fy, {{'p', L"B", 0}}, TX(L"\x79BB\x5F00\x5546\x5E97", L"Leave the store"), u);
    }
}

// the buttons of a results page or message box, right-aligned on yc; the chosen one filled
void answer_row(Canvas &c, const std::vector<std::wstring> &answers, int sel, int hover, float xr, float yc, bool danger_first,
                std::vector<Box> &boxes)
{
    const float u = c.u();
    boxes.assign(answers.size(), Box{});
    float x = xr;
    for (int k = (int)answers.size() - 1; k >= 0; k--) {
        float bw = c.text_width(answers[k], 19 * u, 700) + 48 * u;
        x -= bw;
        boxes[k] = cut_button(c, x, yc, answers[k], k == sel || k == hover, true, danger_first && k == 0 && k == sel, u);
        x -= 16 * u;
    }
}

void draw_result(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    const float a = ease(s.open);
    const bool failed = s.result_kind == 2, race = s.result_kind == 1;
    backdrop(c, 0.62f * a, u, false);
    web(c, -60 * u, H + 40 * u, 760 * u, -1.52f, -0.05f, 8, 6, 0.045f * a, 1.1f * u);
    // as tall as what it shows (the game's own page is in the frozen picture under it, blurred and dimmed away)
    const float rh_line = race ? 66 * u : 52 * u;
    float need = (s.result_subtitle.empty() ? 196 : 230) * u;
    for (const ResultLine &l : s.result_lines) need += l.style == 3 ? 52 * u : l.style == 1 ? 32 * u : rh_line;
    if (!s.result_total_label.empty()) need += 150 * u;
    if (failed) need += s.result_choices.size() * 96 * u + 60 * u;
    need += 120 * u; // the buttons and keys
    const float pw = std::min(W - 160 * u, 1000 * u), ph = std::clamp(need, 480 * u, H - 2 * 84 * u);
    const float px = (W - pw) / 2, py = (H - ph) / 2 - 10 * u + (1 - a) * 30 * u;
    frame(c, px, py, pw, ph, 30 * u, u, 0.94f * a);
    const float ix = px + 64 * u, rr = px + pw - 64 * u;
    const uint32_t accent = failed ? RED : YELLOW;
    // title block
    float y = py + 64 * u;
    c.fill_poly(Canvas::slant(ix, y - 4 * u, 10 * u, 52 * u, 5 * u), rgb(accent, a));
    c.text(s.result_title, ix + 28 * u, y - 10 * u, 52 * u, 900, rgb(INK, a));
    y += 66 * u;
    if (!s.result_subtitle.empty()) {
        c.text(s.result_subtitle, ix + 30 * u, y, 18 * u, 600, rgb(STEEL300, a), Left, face_for(s.result_subtitle));
        y += 34 * u;
    }
    if (!s.result_banner.empty()) { // new record (green) or tie (red)
        float bw = c.text_width(s.result_banner, 22 * u, 800) + 44 * u;
        const uint32_t bg = s.result_banner_warn ? RED : GREEN;
        const uint32_t fg = s.result_banner_warn ? INK : NAVY900;
        c.fill_poly(Canvas::slant(rr - bw, py + 58 * u, bw, 44 * u, 10 * u), rgb(bg, 0.92f * a));
        c.text_mid(s.result_banner, rr - bw / 2 + 5 * u, py + 80 * u, 22 * u, 800, rgb(fg, a), Center);
    }
    y += 18 * u;
    c.line(ix, y, rr, y, rgb(STEEL300, 0.22f * a), 1.2f * u);
    y += 26 * u;
    // the lines
    const float rh = rh_line;
    int band = 0, times = 0;
    for (const ResultLine &l : s.result_lines) {
        if (race && (l.style==0 || l.style==2) && !l.value.empty() && times < 2) {
            const float cell=(rr-ix-20*u)*.5f;
            const float x=ix+times*(cell+20*u);
            c.fill_rect(x,y,cell,94*u,rgb(NAVY600,.65f*a));
            c.text_mid(l.label,x+17*u,y+23*u,18*u,600,rgb(STEEL200,a));
            c.text_mid(l.value,x+17*u,y+62*u,31*u,700,rgb(l.style==2 ? GREEN : INK,a),Left,face_for(l.value));
            if (++times==2) y+=109*u;
            continue;
        }
        if (times==1) { y+=109*u; times=2; }
        if (l.style == 3) { // a heading
            y += 8 * u;
            c.text_mid(l.label, ix, y + 18 * u, 21 * u, 800, rgb(YELLOW, a));
            if (!l.value.empty()) c.text_mid(l.value, rr, y + 18 * u, 21 * u, 700, rgb(YELLOW, a), Right, face_for(l.value));
            y += 44 * u;
            band = 0;
            continue;
        }
        if (l.style == 1) { // under the line before
            c.text_mid(l.label, ix + 24 * u, y + 13 * u, 17 * u, 500, rgb(MUTED, a));
            if (!l.value.empty()) c.text_mid(l.value, rr - 14 * u, y + 13 * u, 18 * u, 600, rgb(STEEL200, a), Right, face_for(l.value));
            y += 32 * u;
            continue;
        }
        if (band++ % 2 == 0) c.fill_rect(ix - 14 * u, y, rr - ix + 28 * u, rh, rgb(NAVY600, 0.22f * a));
        const uint32_t vc = l.style == 2 ? GREEN : INK;
        c.text_mid(l.label, ix, y + rh / 2, race ? 26 * u : 22 * u, 600, rgb(l.style == 2 ? GREEN : INK, 0.95f * a));
        c.text_mid(l.value, rr - 14 * u, y + rh / 2, race ? 34 * u : 24 * u, 700, rgb(vc, a), Right, face_for(l.value));
        y += rh;
    }
    // the total and the buttons at the bottom
    const float by = py + ph - 64 * u;
    if (!s.result_total_label.empty()) {
        const float ty = by - 120 * u;
        c.line(ix, ty - 44 * u, rr, ty - 44 * u, rgb(STEEL300, 0.22f * a), 1.2f * u);
        c.text_mid(s.result_total_label, ix, ty, 26 * u, 800, rgb(INK, a));
        c.text_mid(s.result_total_value, rr - 14 * u, ty, 54 * u, 800, rgb(YELLOW, a), Right, Digits);
    }
    if (failed) { // two big choices
        hit.answers.assign(s.result_choices.size(), Box{});
        float cy = y + 30 * u;
        for (size_t k = 0; k < s.result_choices.size(); k++) {
            const bool on = (int)k == s.result_sel || (int)k == s.result_hover;
            const float bw = std::min(560 * u, rr - ix), bx = px + (pw - bw) / 2, bh = 74 * u;
            auto shape = Canvas::slant(bx, cy, bw, bh, 18 * u);
            if (on) c.fill_poly_hgrad(shape, bx, bx + bw, rgb(k == 0 ? YELLOW : 0xDDE4F2, a), rgb(k == 0 ? YELLOW2 : STEEL300, a));
            else c.stroke_poly(shape, rgb(STEEL300, 0.6f * a), 1.4f * u);
            c.text_mid(s.result_choices[k], bx + bw / 2 + 9 * u, cy + bh / 2, 28 * u, 800, on ? rgb(NAVY900, a) : rgb(INK, a), Center);
            hit.answers[k] = Box{bx, cy, bw + 18 * u, bh};
            cy += bh + 22 * u;
        }
    } else {
        answer_row(c, s.result_choices, s.result_sel, s.result_hover, rr, by, false, hit.answers);
    }
    // keys
    if (!s.result_choices.empty()) {
        float hx = ix;
        if (!s.show_pad()) {
            hx = hint(c, hx, by, {{'m', L"", 0}, {'k', L"Enter", 0}}, failed ? TX(L"\x9009\x62E9", L"Select") : TX(L"\x7EE7\x7EED", L"Continue"), u);
            if (failed) hint(c, hx, by, {{'k', L"\x2191\x2193", 0}}, TX(L"\x79FB\x52A8", L"Move"), u);
        } else {
            hx = hint(c, hx, by, {{'p', L"A", 0}}, failed ? TX(L"\x9009\x62E9", L"Select") : TX(L"\x7EE7\x7EED", L"Continue"), u); // 选择 / 继续
            if (failed) hint(c, hx, by, {{'k', L"\x2191\x2193", 0}}, TX(L"\x79FB\x52A8", L"Move"), u);
        }
    }
}

void draw_message(Canvas &c, const MenuState &s, HitMap &hit)
{
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    const float a = ease(s.open);
    backdrop(c, 0.72f * a, u, false); // the game's own box is in the frozen picture: blurred and dimmed away
    const bool busy = s.msg_answers.empty();
    const float w = 820 * u, tw = w - 140 * u - (busy ? 48 * u : 0);
    // as paragraph() wraps it, line breaks included (the swing question has three paragraphs)
    const float th = std::max(26 * u * 1.5f, c.paragraph_height(s.msg_text, tw, 26 * u, 500));
    const float h = std::max(250 * u, (s.msg_title.empty() ? 112 : 166) * u + th + (busy ? 0 : 92 * u));
    const float x = (W - w) / 2, y = (H - h) / 2 - 20 * u + (1 - a) * 20 * u;
    frame(c, x, y, w, h, 26 * u, u, 0.97f * a);
    float ty = y + (busy ? (h - th) / 2 : 56 * u);
    if (!s.msg_title.empty()) {
        c.fill_poly(Canvas::slant(x + 48 * u, ty - 15 * u, 8 * u, 30 * u, 4 * u), rgb(YELLOW, a));
        c.text_mid(s.msg_title, x + 70 * u, ty, 32 * u, 800, rgb(INK, a));
        ty += 54 * u;
    }
    float bx = x + 70 * u;
    if (busy) { // a turning ring beside the text
        const float cx = x + 82 * u, cy = ty + 19 * u, r = 16 * u;
        for (int k = 0; k < 10; k++) {
            float ang = (k / 10.0f + s.busy_phase) * 6.2832f;
            float al = 0.15f + 0.85f * (k / 9.0f);
            c.ellipse(cx + std::cos(ang) * r, cy + std::sin(ang) * r, 2.6f * u, 2.6f * u, rgb(YELLOW, al * a), rgb(0, 0), 0);
        }
        bx += 48 * u;
    }
    c.paragraph(s.msg_text, bx, ty, x + w - 70 * u - bx, 26 * u, 500, rgb(INK, 0.95f * a));
    hit.answers.clear();
    if (!busy) answer_row(c, s.msg_answers, s.msg_sel, s.msg_hover, x + w - 48 * u, y + h - 58 * u, false, hit.answers);
    if (!busy) { // keys, bottom left
        const float fy = y + h - 58 * u;
        if (!s.show_pad()) {
            float hx = hint(c, x + 70 * u, fy, {{'m', L"", 0}, {'k', L"Enter", 0}}, TX(L"\x786E\x5B9A", L"Confirm"), u); // 确定
            if (s.msg_answers.size() > 1) hint(c, hx, fy, {{'k', L"\x2190\x2192", 0}}, TX(L"\x9009\x62E9", L"Choose"), u); // 选择
        } else {
            float hx = hint(c, x + 70 * u, fy, {{'p', L"A", 0}}, TX(L"\x786E\x5B9A", L"Confirm"), u);
            if (s.msg_answers.size() > 1) hint(c, hx, fy, {{'k', L"\x2190\x2192", 0}}, TX(L"\x9009\x62E9", L"Choose"), u);
        }
    }
}

// ---------------------------------------------------------------- name entry
// A page of its own over the whole frame (the game's keyboard, frame and backdrop are all under it): the title, the
// name field, the game's 36 letter and digit keys in its own order, space and clear, then its two buttons, and the
// keys at the bottom. The highlight is the game's selection with a controller and the key under the mouse otherwise.
void page_backdrop(Canvas &c, float u)
{
    const float W = (float)c.width(), H = (float)c.height();
    c.rect_vgrad(0, 0, W, H, rgb(NAVY700), rgb(NAVY900));
    c.rect_hgrad(0, 0, W * 0.55f, H, rgb(NAVY900, 0.6f), rgb(NAVY900, 0));
    c.rect_vgrad(0, H - 260 * u, W, 260 * u, rgb(NAVY900, 0), rgb(NAVY900, 0.75f));
    web(c, W + 60 * u, -80 * u, 980 * u, 1.62f, 3.12f, 9, 7, 0.06f, 1.1f * u);
    web(c, -60 * u, H + 40 * u, 760 * u, -1.52f, -0.05f, 8, 6, 0.045f, 1.1f * u);
}

// a key: a dark cap with a steel rim, filled yellow when it is highlighted
void name_key(Canvas &c, const Box &b, const std::wstring &label, bool on, bool enabled, float px, Family f, float u)
{
    auto shape = Canvas::chamfer(b.x, b.y, b.w, b.h, 9 * u, 0, 9 * u, 0);
    if (on) {
        c.fill_poly_vgrad(shape, b.y, b.y + b.h, rgb(0xFFE36B), rgb(YELLOW));
        c.stroke_poly(shape, rgb(0xFFFFFF, 0.85f), 1.4f * u);
    } else {
        c.fill_poly_vgrad(shape, b.y, b.y + b.h, rgb(NAVY600, 0.95f), rgb(NAVY800, 0.95f));
        c.stroke_poly(shape, rgb(enabled ? STEEL400 : STEEL500, enabled ? 0.8f : 0.4f), 1.2f * u);
    }
    c.text_mid(label, b.x + b.w / 2, b.y + b.h / 2, px, 700, rgb(on ? NAVY900 : enabled ? INK : MUTED), Center, f);
}

// a controller button as the game's legend has it (Xbox names: A B X Y as face buttons, the rest as shoulders)
Glyph pad_glyph(const std::wstring &k)
{
    const bool face = k.size() == 1 && (k[0] == L'A' || k[0] == L'B' || k[0] == L'X' || k[0] == L'Y');
    return Glyph{face ? 'p' : 's', k, 0};
}

void draw_name_page(Canvas &c, const NameState &s, NameHit &hit)
{
    const float W = (float)c.width(), H = (float)c.height();
    const float u = std::min(c.u(), W / 1250.0f); // a window narrower than 4:3 shrinks the page to fit
    page_backdrop(c, c.u());
    const bool pause = s.from_pause();
    const int on = s.pad ? s.grid_selection : s.hover; // what is highlighted
    auto enabled = [&](int id) { return s.grid_mask == 0 || ((s.grid_mask >> id) & 1) != 0; };

    const float cell = 70 * u, gap = 10 * u, grid_w = 12 * cell + 11 * gap;
    const float pw = grid_w + 2 * 110 * u, ph = 820 * u;
    const float px = (W - pw) / 2, py = std::max(24 * u, (H - ph) / 2 - 10 * u);
    frame(c, px, py, pw, ph, 30 * u, u, 0.94f);
    const float gx = (W - grid_w) / 2;

    // title
    const float ty = py + 72 * u;
    c.fill_poly(Canvas::slant(gx, ty - 17 * u, 9 * u, 34 * u, 4 * u), rgb(YELLOW));
    c.text_mid(TX(L"\x8F93\x5165\x540D\x79F0\x4EE5\x5F00\x59CB\x65B0\x6E38\x620F", L"Enter a name to start a new game"), // 输入名称以开始新游戏
               gx + 26 * u, ty, 34 * u, 800, rgb(INK));

    // the name field
    const float fx = gx, fy = py + 128 * u, fw = grid_w, fh = 84 * u;
    auto field = Canvas::chamfer(fx, fy, fw, fh, 12 * u, 0, 12 * u, 0);
    c.fill_poly(field, rgb(NAVY900, 0.95f));
    c.stroke_poly(field, rgb(YELLOW, 0.95f), 1.8f * u);
    const float tx = fx + 30 * u, tyc = fy + fh / 2, tpx = 44 * u;
    // the Latin face has no CJK glyphs (the Chinese default name)
    const Family face = std::all_of(s.text.begin(), s.text.end(), [](wchar_t ch) { return ch < 128; }) ? Digits : Sans;
    float text_w = 0;
    if (!s.text.empty()) {
        text_w = c.text_width(s.text, tpx, 600, face);
        // the game's untouched default: the next key replaces it, so it is shown selected
        if (s.selected) c.fill_rect(tx - 6 * u, tyc - 28 * u, text_w + 12 * u, 56 * u, rgb(YELLOW, 0.30f));
        c.text_mid(s.text, tx, tyc, tpx, 600, rgb(INK), Left, face);
    }
    // the caret is a separate quad (it blinks without drawing this page again)
    hit.caret = !s.selected;
    hit.caret_x = tx + text_w + 3 * u;
    hit.caret_y = tyc - 25 * u;
    hit.caret_w = std::max(2.0f, 3 * u);
    hit.caret_h = 50 * u;
    // bytes of the game's buffer: meaningless for a localized default name
    if (!s.selected)
        c.text_mid(std::to_wstring(s.length) + L" / " + std::to_wstring(s.limit), fx + fw - 28 * u, tyc, 22 * u, 600,
                   rgb(s.length >= s.limit ? YELLOW : MUTED), Right, Digits);

    // the line under the field: what can be typed, or why a key did nothing
    std::wstring note;
    uint32_t note_c = MUTED;
    if (s.notice == 1) {
        note = TX(L"\x540D\x79F0\x53EA\x80FD\x7528\x82F1\x6587\x5B57\x6BCD\x3001\x6570\x5B57\x548C\x7A7A\x683C", L"Names use letters A-Z, digits and spaces"); // 名称只能用英文字母、数字和空格
        note_c = RED;
    } else if (s.notice == 2 || (!s.selected && s.length >= s.limit)) {
        note = TX(L"\x540D\x79F0\x6700\x591A 10 \x4E2A\x5B57", L"A name has at most 10 characters"); // 名称最多 10 个字
        note_c = YELLOW;
    } else if (s.selected) {
        note = s.pad ? TX(L"\x8F93\x5165\x5373\x53EF\x66FF\x6362\x9ED8\x8BA4\x540D\x79F0", L"Type to replace the default name") // 输入即可替换默认名称
                     : TX(L"\x6253\x5B57\x5373\x53EF\x66FF\x6362\x9ED8\x8BA4\x540D\x79F0\xFF1A\x82F1\x6587\x5B57\x6BCD\x3001\x6570\x5B57\x3001\x7A7A\x683C",
                          L"Type to replace it: letters A-Z, digits and spaces"); // 打字即可替换默认名称：英文字母、数字、空格
    } else if (!s.length) {
        note = TX(L"\x8BF7\x5148\x8F93\x5165\x540D\x79F0", L"Type a name first"); // 请先输入名称
    } else if (!s.pad) {
        note = TX(L"\x76F4\x63A5\x6253\x5B57\xFF1A\x82F1\x6587\x5B57\x6BCD\x3001\x6570\x5B57\x3001\x7A7A\x683C", L"Type letters A-Z, digits and spaces"); // 直接打字：英文字母、数字、空格
    }
    if (!note.empty()) c.text_mid(note, fx + 4 * u, fy + fh + 32 * u, 20 * u, 500, rgb(note_c), Left);

    // the keys, in the game's order (A-Z, 1-9, 0)
    const wchar_t *const keys = L"ABCDEFGHIJKLMNOPQRSTUVWXYZ1234567890";
    const float ky = py + 286 * u, kh = 64 * u;
    for (int i = 0; i < 36; i++) {
        Box b{gx + (i % 12) * (cell + gap), ky + (i / 12) * (kh + gap), cell, kh};
        name_key(c, b, std::wstring(1, keys[i]), on == i && enabled(i), enabled(i), 28 * u, Digits, u);
        hit.cells[i] = b;
    }
    const float ry = ky + 3 * (kh + gap);
    const Box space{gx, ry, 8 * cell + 7 * gap, kh}, clear{gx + 8 * (cell + gap), ry, 4 * cell + 3 * gap, kh};
    name_key(c, space, TX(L"\x7A7A\x683C", L"Space"), on == 36 && enabled(36), enabled(36), 22 * u, Sans, u); // 空格
    name_key(c, clear, TX(L"\x6E05\x7A7A", L"Clear"), on == 37 && enabled(37), enabled(37), 22 * u, Sans, u); // 清空
    hit.cells[36] = space;
    hit.cells[37] = clear;

    // the page's two buttons: no save / cancel on the left, start on the right (yellow; off while the name is empty).
    // Filled only when highlighted, like the keys: the fill always shows where A (or a click) goes.
    const float by = ry + kh + 40 * u, bw = 6 * cell + 5 * gap;
    const int second = pause ? kNameCancel : kNameNoSave;
    const Box left{gx, by, bw, kh}, right{gx + 6 * (cell + gap), by, bw, kh};
    {
        auto shape = Canvas::chamfer(left.x, left.y, left.w, left.h, 12 * u, 0, 12 * u, 0);
        const bool hl = on == second && enabled(second);
        if (hl) c.fill_poly(shape, rgb(YELLOW, 0.16f));
        c.stroke_poly(shape, hl ? rgb(YELLOW) : rgb(STEEL300, 0.75f), (hl ? 2.0f : 1.4f) * u);
        c.text_mid(pause ? TX(L"\x53D6\x6D88", L"Cancel") : TX(L"\x4E0D\x4FDD\x5B58\x76F4\x63A5\x7EE7\x7EED", L"Continue without saving"), // 取消 / 不保存直接继续
                   left.x + left.w / 2, left.y + left.h / 2, 22 * u, 700, rgb(hl ? YELLOW : STEEL200), Center);
        hit.cells[second] = left;
    }
    {
        auto shape = Canvas::chamfer(right.x, right.y, right.w, right.h, 12 * u, 0, 12 * u, 0);
        const bool can = s.length > 0 && enabled(kNameStart), hl = can && on == kNameStart;
        if (!can) {
            c.fill_poly(shape, rgb(NAVY600, 0.9f));
            c.stroke_poly(shape, rgb(STEEL500, 0.8f), 1.2f * u);
        } else if (hl) {
            c.stroke_poly(Canvas::chamfer(right.x - 5 * u, right.y - 5 * u, right.w + 10 * u, right.h + 10 * u, 15 * u, 0, 15 * u, 0),
                          rgb(YELLOW, 0.55f), 1.6f * u);
            c.fill_poly_vgrad(shape, right.y, right.y + right.h, rgb(0xFFE36B), rgb(YELLOW));
            c.stroke_poly(shape, rgb(0xFFFFFF, 0.85f), 1.6f * u);
        } else {
            c.fill_poly(shape, rgb(YELLOW, 0.12f));
            c.stroke_poly(shape, rgb(YELLOW, 0.9f), 1.6f * u);
        }
        c.text_mid(TX(L"\x786E\x5B9A\xFF0C\x5F00\x59CB\x6E38\x620F", L"Start"), right.x + right.w / 2, right.y + right.h / 2, 22 * u, 700, // 确定，开始游戏
                   rgb(!can ? MUTED : hl ? NAVY900 : YELLOW), Center);
        hit.cells[kNameStart] = right;
    }

    // keys
    const float ly = py + ph - 62 * u;
    c.line(px + 40 * u, ly - 44 * u, px + pw - 40 * u, ly - 44 * u, rgb(STEEL400, 0.22f), 1.0f * u);
    float hx = gx;
    if (s.pad && s.pad_keys.size() == 4) {
        hx = hint(c, hx, ly, {{'k', TX(L"\x5341\x5B57\x952E", L"D-pad"), 0}}, TX(L"\x79FB\x52A8", L"Move"), u); // 十字键 移动
        hx = hint(c, hx, ly, {pad_glyph(s.pad_keys[0])}, TX(L"\x8F93\x5165", L"Select"), u);             // 输入
        hx = hint(c, hx, ly, {pad_glyph(s.pad_keys[1])}, TX(L"\x5220\x9664", L"Delete"), u);             // 删除
        hx = hint(c, hx, ly, {pad_glyph(s.pad_keys[2])}, TX(L"\x786E\x5B9A", L"Start"), u);              // 确定
        if (s.back) hint(c, hx, ly, {pad_glyph(s.pad_keys[3])}, TX(L"\x8FD4\x56DE", L"Back"), u);        // 返回
    } else {
        hx = hint(c, hx, ly, {{'m', L"", 0}}, TX(L"\x9009\x62E9", L"Select"), u);                        // 选择
        hx = hint(c, hx, ly, {{'k', L"Enter", 0}}, TX(L"\x786E\x5B9A", L"Start"), u);                    // 确定
        hx = hint(c, hx, ly, {{'k', L"Backspace", 0}}, TX(L"\x5220\x9664", L"Delete"), u);               // 删除
        if (s.back) hint(c, hx, ly, {{'k', L"Esc", 0}, {'m', L"", 1}}, TX(L"\x8FD4\x56DE", L"Back"), u); // 返回
    }
}

} // namespace

void draw(Canvas &c, const MenuState &s, HitMap &hit)
{
    g_en = s.english;
    g_ps = s.ps_hints;
    c.begin();
    c.clear(rgb(0, 0));
    Page base = s.page == Page::Confirm ? s.under : s.page;
    if (base == Page::Options) draw_options(c, s, hit);
    else if (base == Page::Bindings) draw_bindings(c, s, hit);
    else if (base == Page::Guide) draw_guide(c, s, hit);
    else if (base == Page::Cinema) draw_cinema(c, s, hit);
    else if (base == Page::Progress) draw_progress(c, s, hit);
    else if (base == Page::Title) draw_title(c, s, hit);
    else if (base == Page::Shop) draw_shop(c, s, hit);
    else if (base == Page::Result) draw_result(c, s, hit);
    else if (base == Page::Message) draw_message(c, s, hit);
    else draw_pause(c, s, hit);
    if (s.page == Page::Confirm) draw_confirm(c, s, hit);
    if (s.cursor && s.device == Device::KeyboardMouse && s.mouse_x >= 0) cursor(c, s.mouse_x, s.mouse_y, c.u());
    g_ps = false;
    c.end();
}

void draw_cursor(Canvas &c, float x, float y, float u) { cursor(c, x, y, u); }

void draw_name(Canvas &c, const NameState &s, NameHit &hit)
{
    g_en = s.english;
    g_ps = s.ps;
    c.begin();
    c.clear(rgb(0, 0));
    draw_name_page(c, s, hit);
    c.end();
    g_ps = false;
}

void draw_page_backdrop(Canvas &c)
{
    c.begin();
    c.clear(rgb(0, 0));
    page_backdrop(c, c.u());
    c.end();
}

// ---------------------------------------------------------------- batch 3: subtitles, tutorial card, loading screen
namespace {

float sub_font_px(int size, float u)
{
    return (size == 0 ? 25.0f : size == 2 ? 37.0f : 31.0f) * u;
}

struct SubMetrics {
    float px = 31, lh = 40, box_w = 0, box_h = 0, pad_x = 28, pad_y = 14, margin = 10;
};

SubMetrics compute_sub_metrics(Canvas &c, const SubtitleState &s, float max_w)
{
    const float u = c.u();
    SubMetrics m;
    m.pad_x = 28 * u;
    m.pad_y = 13 * u;
    m.margin = 10 * u;
    m.px = sub_font_px(s.size, u);
    const float max_text = std::max(120 * u, max_w - 2 * m.pad_x - 2 * m.margin);
    float widest = 0;
    for (const std::wstring &ln : s.lines) widest = std::max(widest, c.text_width(ln, m.px, 600, Sans));
    if (widest > max_text && widest > 0) {
        m.px = std::max(16 * u, m.px * (max_text / widest));
        widest = 0;
        for (const std::wstring &ln : s.lines) widest = std::max(widest, c.text_width(ln, m.px, 600, Sans));
    }
    const float raw_lh = c.line_height(m.px, 600, Sans);
    m.lh = raw_lh * 1.20f;
    const int n = std::max(1, (int)s.lines.size());
    m.box_w = std::min(max_w - 2 * m.margin, widest + 2 * m.pad_x);
    m.box_h = (n - 1) * m.lh + raw_lh + 2 * m.pad_y;
    return m;
}

void render_sub_box(Canvas &c, const SubtitleState &s, const SubMetrics &m, float bx, float by)
{
    const float u = c.u();
    if (s.bg == 1) {
        auto shape = Canvas::chamfer(bx, by, m.box_w, m.box_h, 12 * u, 0, 12 * u, 0);
        c.fill_poly(shape, rgb(NAVY900, 0.72f));
        c.stroke_poly(shape, rgb(STEEL400, 0.28f), 1.1f * u);
    } else if (s.bg == 2) {
        auto shape = Canvas::chamfer(bx, by, m.box_w, m.box_h, 12 * u, 0, 12 * u, 0);
        c.fill_poly(shape, rgb(0x04070E, 0.90f));
        c.stroke_poly(shape, rgb(STEEL300, 0.38f), 1.2f * u);
        c.line(bx + 2 * u, by + 16 * u, bx + 16 * u, by + 2 * u, rgb(YELLOW, 0.9f), 2.0f * u);
    }
    const float cx = bx + m.box_w / 2;
    const float raw_lh = c.line_height(m.px, 600, Sans);
    float ty = by + m.pad_y;
    for (const std::wstring &ln : s.lines) {
        const float yc = ty + raw_lh * 0.5f;
        if (s.bg == 0) {
            const float o = 1.8f * u;
            const D2D1_COLOR_F edge = rgb(0x03050A, 0.80f);
            c.text_mid(ln, cx - o, yc, m.px, 600, edge, Center, Sans);
            c.text_mid(ln, cx + o, yc, m.px, 600, edge, Center, Sans);
            c.text_mid(ln, cx, yc - o, m.px, 600, edge, Center, Sans);
            c.text_mid(ln, cx, yc + o, m.px, 600, edge, Center, Sans);
            c.text_mid(ln, cx - o * 0.7f, yc - o * 0.7f, m.px, 600, edge, Center, Sans);
            c.text_mid(ln, cx + o * 0.7f, yc - o * 0.7f, m.px, 600, edge, Center, Sans);
            c.text_mid(ln, cx - o * 0.7f, yc + o * 0.7f, m.px, 600, edge, Center, Sans);
            c.text_mid(ln, cx + o * 0.7f, yc + o * 0.7f, m.px, 600, edge, Center, Sans);
            c.text_mid(ln, cx, yc + 2.6f * u, m.px, 600, rgb(0x000000, 0.65f), Center, Sans);
        } else {
            c.text_mid(ln, cx, yc + 1.6f * u, m.px, 600, rgb(0x000000, 0.55f), Center, Sans);
        }
        c.text_mid(ln, cx, yc, m.px, 600, rgb(0xF5F8FE, 1.0f), Center, Sans);
        ty += m.lh;
    }
}

// Inline layout for TutorialCardState: splits text into wrappable CJK chars / Latin words alongside button badges.
struct TutAtom {
    TutorialToken::Kind kind = TutorialToken::Text;
    std::wstring label;
    int mouse_which = 0;
    uint32_t pad_color = 0;
    float w = 0;
};

bool is_cjk_close(wchar_t ch)
{
    static const wchar_t kClose[] = L"\xFF0C\x3002\xFF01\xFF1F\xFF1A\xFF1B\x3001\x201D\x2019\xFF09\x300B\x300D\x300F\x3011.,!?:;)";
    return wcschr(kClose, ch) != nullptr;
}

float tut_badge_width(Canvas &c, const TutorialToken &tk, float u)
{
    if (tk.kind == TutorialToken::Key) {
        const float h = 26 * u;
        return std::max(h, c.text_width(tk.label, 15 * u, 700, Digits) + 14 * u) + 12 * u;
    }
    if (tk.kind == TutorialToken::PadFace) return 26 * u + 12 * u;
    if (tk.kind == TutorialToken::PadShoulder) {
        return std::max(40 * u, c.text_width(tk.label, 14 * u, 700, Digits) + 20 * u) + 12 * u;
    }
    if (tk.kind == TutorialToken::Mouse) return 18 * u + 12 * u;
    return 0;
}

std::vector<std::vector<TutAtom>> layout_tutorial(Canvas &c, const TutorialCardState &s, float max_text_w, float px)
{
    const float u = c.u();
    std::vector<TutAtom> atoms;
    for (const TutorialToken &tk : s.tokens) {
        if (tk.kind == TutorialToken::Newline) {
            atoms.push_back({TutorialToken::Newline, L"", 0, 0, 0});
            continue;
        }
        if (tk.kind != TutorialToken::Text) {
            atoms.push_back({tk.kind, tk.label, tk.mouse_which, tk.pad_color, tut_badge_width(c, tk, u)});
            continue;
        }
        const std::wstring &t = tk.label;
        size_t i = 0;
        while (i < t.size()) {
            if (t[i] == L'\n') {
                atoms.push_back({TutorialToken::Newline, L"", 0, 0, 0});
                i++;
                continue;
            }
            if (t[i] >= 0x2E80) {
                size_t j = i + 1;
                while (j < t.size() && is_cjk_close(t[j])) j++;
                std::wstring piece = t.substr(i, j - i);
                atoms.push_back({TutorialToken::Text, piece, 0, 0, c.text_width(piece, px, 600, Sans)});
                i = j;
            } else if (t[i] == L' ') {
                size_t j = i + 1;
                while (j < t.size() && t[j] == L' ') j++;
                std::wstring piece = L" ";
                atoms.push_back({TutorialToken::Text, piece, 0, 0, c.text_width(piece, px, 600, Sans)});
                i = j;
            } else {
                size_t j = i + 1;
                while (j < t.size() && t[j] != L' ' && t[j] != L'\n' && t[j] < 0x2E80) j++;
                while (j < t.size() && is_cjk_close(t[j])) j++;
                std::wstring piece = t.substr(i, j - i);
                atoms.push_back({TutorialToken::Text, piece, 0, 0, c.text_width(piece, px, 600, Sans)});
                i = j;
            }
        }
    }
    std::vector<std::vector<TutAtom>> lines(1);
    float cur_w = 0;
    for (const TutAtom &a : atoms) {
        if (a.kind == TutorialToken::Newline) {
            lines.emplace_back();
            cur_w = 0;
            continue;
        }
        if (lines.back().empty() && a.kind == TutorialToken::Text && a.label == L" ") continue;
        if (!lines.back().empty() && cur_w + a.w > max_text_w) {
            if (a.kind == TutorialToken::Text && a.label == L" ") continue;
            lines.emplace_back();
            cur_w = 0;
        }
        lines.back().push_back(a);
        cur_w += a.w;
    }
    while (lines.size() > 1 && lines.back().empty()) lines.pop_back();
    return lines;
}

struct TutMetrics {
    float card_w = 0, card_h = 0, pad_l = 42, pad_r = 34, pad_t = 44, pad_b = 20, line_h = 38, margin = 8;
    float px = 22;
    std::vector<std::vector<TutAtom>> lines;
};

TutMetrics compute_tut_metrics(Canvas &c, const TutorialCardState &s, float max_w)
{
    const float u = c.u();
    TutMetrics m;
    m.pad_l = 42 * u;
    m.pad_r = 34 * u;
    m.pad_t = 46 * u;
    m.pad_b = 20 * u;
    m.line_h = 38 * u;
    m.margin = 8 * u;
    m.px = 22 * u;
    const float cap_w = std::min(max_w - 2 * m.margin, 860 * u);
    const float max_text_w = std::max(240 * u, cap_w - m.pad_l - m.pad_r);
    m.lines = layout_tutorial(c, s, max_text_w, m.px);
    float widest = 220 * u;
    for (const auto &ln : m.lines) {
        float w = 0;
        for (const auto &a : ln) w += a.w;
        widest = std::max(widest, w);
    }
    m.card_w = std::min(cap_w, widest + m.pad_l + m.pad_r);
    m.card_h = m.pad_t + std::max(1, (int)m.lines.size()) * m.line_h + m.pad_b;
    return m;
}

void render_tut_card(Canvas &c, const TutorialCardState &s, const TutMetrics &m, float x, float y)
{
    const float u = c.u();
    const float cut = 18 * u;
    auto outer = Canvas::chamfer(x, y, m.card_w, m.card_h, cut, 0, cut, 0);
    c.fill_poly_vgrad(outer, y, y + m.card_h, rgb(NAVY700, 0.92f), rgb(NAVY900, 0.95f));
    c.push_clip(x, y, m.card_w, m.card_h);
    web(c, x + m.card_w + 18 * u, y - 14 * u, 210 * u, 1.6f, 3.1f, 7, 5, 0.055f, 0.9f * u);
    c.pop_clip();
    c.stroke_poly_vgrad(outer, y, y + m.card_h, rgb(STEEL300, 0.82f), rgb(STEEL500, 0.52f), 1.4f * u);
    c.line(x + 2 * u, y + cut + 8 * u, x + cut + 8 * u, y + 2 * u, rgb(YELLOW, 0.92f), 2.0f * u);
    // slanted yellow bar on left edge
    c.fill_poly(Canvas::slant(x + 18 * u, y + 16 * u, 6 * u, m.card_h - 32 * u, 3 * u), rgb(YELLOW, 0.95f));
    // eyebrow header
    c.text_mid(s.english ? L"TUTORIAL" : L"\x6559\x5B66\x63D0\x793A", x + m.pad_l, y + 23 * u, 15 * u, 800,
               rgb(YELLOW, 0.92f), Left, s.english ? Digits : Sans); // 教学提示
    // inline rich lines
    float ly = y + m.pad_t;
    for (const auto &ln : m.lines) {
        float lx = x + m.pad_l;
        const float yc = ly + m.line_h * 0.5f;
        for (const TutAtom &a : ln) {
            if (a.kind == TutorialToken::Text) {
                c.text_mid(a.label, lx, yc, m.px, 600, rgb(INK, 0.96f), Left, Sans);
                lx += a.w;
            } else if (a.kind == TutorialToken::Key) {
                lx += 6 * u;
                lx += keycap(c, lx, yc, a.label, u) + 6 * u;
            } else if (a.kind == TutorialToken::PadFace) {
                lx += 6 * u;
                if (a.pad_color) {
                    const float r = 13 * u, cx = lx + r, lw = 2.0f * u;
                    c.ellipse(cx, yc, r, r, rgb(a.pad_color), rgb(0xffffff, 0.35f), 1.2f * u);
                    const wchar_t sym = a.label.empty() ? 0 : a.label[0];
                    if (sym == L'\x00D7') { // ×
                        const float d = 4.6f * u;
                        c.line(cx - d, yc - d, cx + d, yc + d, rgb(0xffffff), lw);
                        c.line(cx + d, yc - d, cx - d, yc + d, rgb(0xffffff), lw);
                    } else if (sym == L'\x25CB') { // ○
                        c.ellipse(cx, yc, 5.4f * u, 5.4f * u, rgb(0, 0), rgb(0xffffff), lw);
                    } else if (sym == L'\x25A1') { // □
                        const float d = 4.6f * u;
                        c.stroke_poly({{cx - d, yc - d}, {cx + d, yc - d}, {cx + d, yc + d}, {cx - d, yc + d}}, rgb(0xffffff), lw);
                    } else if (sym == L'\x25B3') { // △
                        c.stroke_poly({{cx, yc - 5.4f * u}, {cx + 5.2f * u, yc + 4.0f * u}, {cx - 5.2f * u, yc + 4.0f * u}}, rgb(0xffffff), lw);
                    } else {
                        c.text_mid(a.label, cx, yc - 0.5f * u, 15 * u, 700, rgb(0xffffff), Center, Digits);
                    }
                    lx += 2 * r + 6 * u;
                } else {
                    lx += pad_button(c, lx, yc, a.label.empty() ? L'A' : a.label[0], u) + 6 * u;
                }
            } else if (a.kind == TutorialToken::PadShoulder) {
                lx += 6 * u;
                lx += pad_shoulder(c, lx, yc, a.label, u) + 6 * u;
            } else if (a.kind == TutorialToken::Mouse) {
                lx += 6 * u;
                lx += mouse_icon(c, lx, yc, a.mouse_which, u) + 6 * u;
            }
        }
        ly += m.line_h;
    }
}

} // namespace

float subtitle_bottom_u(int pos)
{
    return pos == 0 ? 34.0f : pos == 2 ? 114.0f : 66.0f;
}

// Wrap after binding substitution, retaining spaces inside [key labels].
// Only recomputed when the caption, output size or settings change.
void wrap_english_caption(Canvas &c, SubtitleState &s, float max_w)
{
    if (s.lines.size() != 1) return;
    const float width = std::max(120 * c.u(), max_w - 76 * c.u());
    const float px = sub_font_px(s.size, c.u());
    std::wstring text = s.lines.front();
    s.lines.clear();
    while (s.lines.size() < 2) {
        const float total = c.text_width(text, px, 600, Sans);
        if (total <= width) break;
        const float goal = total / std::min(3.0f - float(s.lines.size()), std::ceil(total / width));
        bool key = false;
        size_t cut = 0;
        float distance = total;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == '[') key = true;
            if (text[i] == ']') key = false;
            if (key || text[i] != ' ') continue;
            const float w = c.text_width(text.substr(0, i), px, 600, Sans);
            if (w > width) break;
            if (std::fabs(w-goal) < distance) { cut = i; distance = std::fabs(w-goal); }
            if (w >= goal) break;
        }
        if (!cut) break;
        s.lines.push_back(text.substr(0, cut));
        text.erase(0, cut+1);
    }
    s.lines.push_back(std::move(text));
}

void measure_subtitles(Canvas &c, const SubtitleState &s, float max_w, int &out_w, int &out_h)
{
    if (s.lines.empty()) { out_w = out_h = 0; return; }
    SubMetrics m = compute_sub_metrics(c, s, max_w);
    out_w = std::max(8, (int)std::ceil(m.box_w + 2 * m.margin));
    out_h = std::max(8, (int)std::ceil(m.box_h + 2 * m.margin));
}

void draw_subtitles(Canvas &c, const SubtitleState &s)
{
    c.begin();
    c.clear(rgb(0, 0));
    if (s.full_frame) c.draw_image();
    if (!s.lines.empty()) {
        const float u = c.u(), W = (float)c.width(), H = (float)c.height();
        const float max_w = s.full_frame ? W * 0.88f : W;
        SubMetrics m = compute_sub_metrics(c, s, max_w);
        const float bx = (W - m.box_w) * 0.5f;
        const float by = s.full_frame ? (H - (subtitle_bottom_u(s.pos) + s.lift_u) * u - m.box_h) : (H - m.box_h) * 0.5f;
        render_sub_box(c, s, m, bx, by);
    }
    c.end();
}

void measure_tutorial_card(Canvas &c, const TutorialCardState &s, float max_w, int &out_w, int &out_h)
{
    if (s.tokens.empty()) { out_w = out_h = 0; return; }
    TutMetrics m = compute_tut_metrics(c, s, max_w);
    out_w = std::max(8, (int)std::ceil(m.card_w + 2 * m.margin));
    out_h = std::max(8, (int)std::ceil(m.card_h + 2 * m.margin));
}

void draw_tutorial_card(Canvas &c, const TutorialCardState &s)
{
    g_en = s.english;
    c.begin();
    c.clear(rgb(0, 0));
    if (s.full_frame) c.draw_image();
    if (!s.tokens.empty()) {
        const float u = c.u(), W = (float)c.width(), H = (float)c.height();
        const float max_w = s.full_frame ? W - 80 * u : W;
        TutMetrics m = compute_tut_metrics(c, s, max_w);
        const float x = (W - m.card_w) * 0.5f;
        const float y = s.full_frame ? (H - 42 * u - m.card_h) : (H - m.card_h) * 0.5f;
        render_tut_card(c, s, m, x, y);
    }
    c.end();
}

void draw_loading_screen(Canvas &c, const LoadingUiState &s)
{
    g_en = s.english;
    c.begin();
    const float u = c.u(), W = (float)c.width(), H = (float)c.height();
    c.rect_vgrad(0, 0, W, H, rgb(0x050811), rgb(0x0C152A));
    // subtle diagonal accent beam
    c.fill_poly(Canvas::slant(W * 0.62f, 0, W * 0.24f, H, -180 * u), rgb(0x16264A, 0.18f));
    c.fill_poly(Canvas::slant(W * 0.62f - 10 * u, 0, 3 * u, H, -180 * u), rgb(STEEL400, 0.14f));
    // spider-web corner arcs
    web(c, W + 60 * u, -60 * u, 920 * u, 1.58f, 3.12f, 9, 7, 0.06f, 1.1f * u);
    web(c, -80 * u, H + 80 * u, 720 * u, -1.52f, -0.04f, 8, 6, 0.05f, 1.0f * u);
    // bottom-left subtle title emblem
    const float lx = 76 * u, yb = H - 72 * u;
    c.fill_poly(Canvas::slant(lx, yb - 12 * u, 7 * u, 24 * u, 4 * u), rgb(YELLOW, 0.9f));
    const std::wstring brand = s.english ? L"SPIDER-MAN 2" : L"\x8718\x86DB\x4FA0 2"; // 蜘蛛侠 2
    c.text_mid(brand, lx + 20 * u, yb, 22 * u, 800, rgb(STEEL300, 0.72f), Left, s.english ? Digits : Sans);
    c.line(lx, yb + 24 * u, lx + 240 * u, yb + 24 * u, rgb(STEEL400, 0.22f), 1.1f * u);
    // bottom-right spinner + caption
    const float rx = W - 76 * u;
    const std::wstring cap = s.caption.empty() ? (s.english ? L"LOADING..." : L"\x52A0\x8F7D\x4E2D\x2026\x2026") : s.caption;
    const float cw = c.text_width(cap, 30 * u, 800, Sans);
    const float sw = s.subtitle.empty() ? 0.0f : c.text_width(s.subtitle, 18 * u, 500, Sans);
    const float bw_text = std::max(cw, sw);
    c.text_mid(cap, rx, yb - (s.subtitle.empty() ? 0 : 12 * u), 30 * u, 800, rgb(INK, 0.96f), Right, Sans);
    const float scx = rx - bw_text - 34 * u, scy = yb - (s.subtitle.empty() ? 0 : 2 * u), sr = 15 * u;
    for (int k = 0; k < 10; k++) {
        const float ang = (k / 10.0f + s.phase) * 6.2832f;
        const float al = 0.14f + 0.86f * (k / 9.0f);
        c.ellipse(scx + std::cos(ang) * sr, scy + std::sin(ang) * sr, 2.5f * u, 2.5f * u, rgb(YELLOW, al), rgb(0, 0), 0);
    }
    if (!s.subtitle.empty()) {
        c.text_mid(s.subtitle, rx, yb + 18 * u, 18 * u, 500, rgb(STEEL300, 0.85f), Right, Sans);
    }
    if (s.progress >= 0.0f) {
        const float bw = 260 * u, bh = 5 * u, bx = rx - bw, by = yb + (s.subtitle.empty() ? 24 * u : 38 * u);
        c.fill_poly(Canvas::slant(bx, by, bw, bh, 3 * u), rgb(STEEL500, 0.35f));
        const float fill = std::clamp(s.progress, 0.0f, 1.0f) * bw;
        if (fill > 2 * u) c.fill_poly(Canvas::slant(bx, by, fill, bh, 3 * u), rgb(YELLOW, 0.95f));
    }
    c.end();
}

} // namespace menuui
