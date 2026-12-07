// 操作 > 手柄按键设置 (included by launcher.cpp, inside its anonymous namespace): the padmap_ lines of sm2.ini.
// Sixteen game inputs in two columns, one controller button each. A slot is picked with the mouse (or the arrows and
// Enter, or the controller's d-pad and A); the next button pressed on any controller (Xbox or PlayStation) becomes its
// button, and the input that had that button takes the old one (a swap, so every button keeps exactly one job).
// Delete puts the picked input back to its default; Esc stops waiting or closes the panel.

constexpr float PG_Y = 188, PG_PITCH = 43, PG_COLW = 312, PG_SLOT_W = 158, PG_SLOT_H = 30, PG_SLOT_X = 154;

int g_psel = 0;          // selected action
int g_plisten = -1;      // the action waiting for a button, -1 for none
double g_plisten_t = 0;
uint16_t g_plisten_prev; // buttons already held when the wait began (they must be let go first)
double g_padp_t = -10;   // when the panel opened
Spring *g_padp_p;        // 0 closed .. 1 open

// names in the launcher's language (sm2_padmap.h has both)
std::wstring pname(int a) { return g_ui_en ? sm2pad::name_en(a) : sm2pad::info(a).name; }
std::wstring pgame(int a) { return g_ui_en ? sm2pad::game_en(a) : sm2pad::info(a).game; }

D2D1_RECT_F pad_slot_rect(int a)
{
    int col = a / 8, row = a % 8;
    return rect(X0 + col * (PG_COLW + 16) + PG_SLOT_X, PG_Y + row * PG_PITCH, PG_SLOT_W, PG_SLOT_H);
}

// The PlayStation face buttons as small drawn shapes (a cross, a ring, a square, a triangle: text glyphs for them come
// out tiny in the UI font), in the launcher's one stroke width.
void ps_face_icon(int p, float cx, float cy, float s, D2D1_COLOR_F c)
{
    float h = s / 2;
    switch (p) {
    case sm2pad::pA:
        line(cx - h, cy - h, cx + h, cy + h, c, kStroke);
        line(cx + h, cy - h, cx - h, cy + h, c, kStroke);
        break;
    case sm2pad::pB: ring(cx, cy, h, c, kStroke); break;
    case sm2pad::pX: stroke_rr(rect(cx - h, cy - h, s, s), 1.5f, c, kStroke); break;
    case sm2pad::pY: {
        float top = cy - h * 1.05f, bot = cy + h * 0.8f, w = h * 1.15f;
        line(cx, top, cx + w, bot, c, kStroke);
        line(cx + w, bot, cx - w, bot, c, kStroke);
        line(cx - w, bot, cx, top, c, kStroke);
        break;
    }
    }
}

// one controller button as "Xbox name · PlayStation name" centred in r (PlayStation first when only PlayStation
// controllers are connected)
void draw_phys(D2D1_RECT_F r, int p, D2D1_COLOR_F c)
{
    IDWriteTextFormat *f = fmt(12, 600);
    std::wstring x = g_ui_en ? sm2pad::phys_xbox_en(p) : sm2pad::phys_xbox(p), s = g_ui_en ? sm2pad::phys_ps_en(p) : sm2pad::phys_ps(p);
    if (x == s) {
        text(x, r, f, c, 1);
        return;
    }
    bool ps_first = g_npad_ps > 0 && g_npad_x == 0;
    bool face = p <= sm2pad::pY;
    const std::wstring dot = L"  ·  ";
    std::wstring first = ps_first ? (face ? L"" : s) : x, second = ps_first ? x : (face ? L"" : s);
    float icon = face ? 10.0f : 0.0f;
    float w1 = ps_first && face ? icon : text_w(first, f), wd = text_w(dot, f), w2 = !ps_first && face ? icon : text_w(second, f);
    float x0 = (r.left + r.right) / 2 - (w1 + wd + w2) / 2, cy = (r.top + r.bottom) / 2;
    if (ps_first && face) ps_face_icon(p, x0 + icon / 2, cy, icon, c);
    else text(first, D2D1::RectF(x0, r.top, x0 + w1 + 2, r.bottom), f, c);
    text(dot, D2D1::RectF(x0 + w1, r.top, x0 + w1 + wd + 2, r.bottom), f, alpha(c, 0.5f));
    if (!ps_first && face) ps_face_icon(p, x0 + w1 + wd + icon / 2, cy, icon, c);
    else text(second, D2D1::RectF(x0 + w1 + wd, r.top, x0 + w1 + wd + w2 + 2, r.bottom), f, c);
}

void padp_open()
{
    g_padp_open = true;
    g_psel = 0;
    g_plisten = -1;
    g_padp_t = g_time;
}
void padp_close()
{
    g_padp_open = false;
    g_plisten = -1;
}
void padp_listen(int a)
{
    g_psel = a;
    g_plisten = a;
    g_plisten_t = g_time;
    g_plisten_prev = g_phys;
    if (!g_pads) toast(T(L"没有检测到手柄：先接上手柄再按键", L"No controller found: connect one first"), false);
}
void padp_assign(int p)
{
    if (g_plisten < 0) return;
    int a = g_plisten;
    g_plisten = -1;
    int other = g_set.pad.set(a, p);
    changed();
    if (other >= 0)
        toast(std::wstring(T(L"「", L"“")) + pname(a) + T(L"」与「", L"” and “") + pname(other) + T(L"」互换了按键", L"” swapped buttons"));
}
void padp_default(int a)
{
    int other = g_set.pad.set(a, sm2pad::info(a).def);
    changed();
    if (other >= 0) toast(std::wstring(T(L"「", L"“")) + pname(a) + T(L"」已恢复默认", L"” reset to default"));
}
void padp_reset()
{
    g_set.pad.reset();
    changed();
    toast(T(L"手柄按键已恢复默认", L"Controller buttons reset to defaults"));
}

// once per pad poll: a newly pressed button while an input waits (true when the wait used the poll)
bool padp_poll_capture()
{
    if (g_plisten < 0) return false;
    if (g_time - g_plisten_t > 8) {
        g_plisten = -1;
        toast(T(L"没有收到手柄按键", L"No controller button received"), false);
        return true;
    }
    uint16_t now = g_phys, fresh = now & ~g_plisten_prev;
    g_plisten_prev = now; // a button held at the start counts once it is let go and pressed again
    for (int p = 0; p < sm2pad::kPhys; p++)
        if (fresh & sm2pad::phys_bit(p)) {
            padp_assign(p);
            break;
        }
    return true;
}

// a key while the panel is open; false lets the window handle it
bool padp_on_key(WPARAM wp)
{
    if (!g_padp_open) return false;
    if (g_plisten >= 0) {
        if (wp == VK_ESCAPE) g_plisten = -1;
        return true; // waiting for the controller: keys do nothing else
    }
    int col = g_psel / 8, row = g_psel % 8;
    switch (wp) {
    case VK_ESCAPE: padp_close(); break;
    case VK_UP: if (row > 0) g_psel--; break;
    case VK_DOWN: if (row < 7) g_psel++; break;
    case VK_LEFT: if (col == 1) g_psel -= 8; break;
    case VK_RIGHT: if (col == 0) g_psel += 8; break;
    case VK_RETURN:
    case VK_SPACE: padp_listen(g_psel); break;
    case VK_DELETE:
    case VK_BACK: padp_default(g_psel); break;
    case VK_TAB:
    case VK_PRIOR:
    case VK_NEXT: padp_close(); return false;
    default: return false;
    }
    g_keyboard = true;
    return true;
}

std::wstring padp_hint()
{
    int a = g_psel;
    for (int i = 0; i < sm2pad::kActions; i++)
        if (!g_keyboard && inside(pad_slot_rect(i), g_mx, g_my)) a = i;
    std::wstring what = std::wstring(T(L"「", L"“")) + pname(a) + T(L"」＝游戏里的 ", L"” = the game's ") + pgame(a) + T(L"。", L". ");
    if (g_plisten >= 0) return what + T(L"按下手柄上的任意键（任何手柄都可以）；Esc 取消。", L"Press any button on a controller (any one works); Esc cancels.");
    return what + T(L"点击格子（或 Enter）后按手柄上的键，会与原本用这个键的动作互换；Delete 恢复这一项的默认。", L"Click a cell (or Enter), then press a button; it swaps with the action that had it. Delete resets this one.");
}

void paint_padmap(float p)
{
    if (p <= 0.005f) return;
    float sa = g_alpha;
    g_alpha *= p;
    float dy = (1 - p) * 10;
    float since = (float)(g_time - g_padp_t);
    text(T(L"手柄按键", L"Controller bindings"), rect(X0, ROW_Y - 8 + dy, 300, 26), fmt(17, 700), C.fg);
    const bool sdl = !strncmp(gamepads::backend(), "SDL", 3);
    std::wstring sub = g_pads ? (T(L"已连接：", L"Connected: ") + pads_text() + T(L" · 所有手柄共用", L" · shared by all controllers"))
                              : std::wstring(sdl ? T(L"未连接手柄 · 支持 Xbox、PlayStation、Switch Pro 等（USB 或蓝牙）", L"No controller · works with Xbox, PlayStation, Switch Pro and more")
                                                 : T(L"未连接手柄 · 支持 Xbox / XInput 与 PS4 / PS5（USB 或蓝牙）", L"No controller · works with Xbox / XInput and PS4 / PS5"));
    text(sub, rect(X0, ROW_Y + 18 + dy, 440, 18), fmt(11.5f), C.muted);
    D2D1_RECT_F bd = rect(X1 - 78, ROW_Y - 4 + dy, 78, 32), br = rect(X1 - 78 - 8 - 96, ROW_Y - 4 + dy, 96, 32);
    bool hd = inside(bd, g_mx, g_my), hr = inside(br, g_mx, g_my);
    fill_rr(bd, 10, mix(C.fg, C.muted, hd ? 0.18f : 0.0f));
    text(T(L"完成", L"Done"), bd, fmt(12.5f, 700), C.bg, 1);
    fill_rr(br, 10, hr ? C.surface2 : C.surface);
    stroke_rr(br, 10, C.hair_s);
    text(T(L"恢复默认", L"Reset all"), br, fmt(12.5f, 600), C.fg, 1);
    if (g_padp_open) {
        hit(bd, 16);
        hit(br, 17);
    }
    for (int a = 0; a < sm2pad::kActions; a++) {
        int col = a / 8, row = a % 8;
        float e = g_padp_open ? settle(since - 0.04f - row * 0.018f - col * 0.05f, 16) : 1.0f;
        float ga = g_alpha;
        g_alpha *= e;
        float off = dy + (1 - e) * 8;
        float x = X0 + col * (PG_COLW + 16), y = PG_Y + row * PG_PITCH + off;
        const sm2pad::Info &in = sm2pad::info(a);
        IDWriteTextFormat *fn = fmt(12.5f, 600), *fg = fmt(10.5f, 600, kNum);
        const std::wstring name = pname(a);
        float nw = text_w(name, fn);
        text(name, rect(x, y, PG_SLOT_X - 4, PG_SLOT_H), fn, C.fg);
        text(pgame(a), rect(x + nw + 7, y + 1, PG_SLOT_X - nw - 10, PG_SLOT_H), fg, C.muted);
        D2D1_RECT_F r = pad_slot_rect(a);
        r.top += off;
        r.bottom += off;
        bool wait = g_plisten == a, hv = inside(r, g_mx, g_my);
        int p = g_set.pad.src[a];
        if (wait) {
            float pulse = 0.82f + 0.18f * std::sin((float)g_time * 7.0f);
            fill_rr(r, 9, alpha(kAccent, pulse));
            text(T(L"按下手柄按键…", L"Press a button…"), r, fmt(11.5f, 700), kWhite, 1);
        } else {
            fill_rr(r, 9, hv ? C.surface2 : C.surface);
            stroke_rr(r, 9, hv ? C.hair_s : C.hair);
            draw_phys(r, p, C.fg);
            if (p != in.def) circle(r.left + 11, (r.top + r.bottom) / 2, 3, kAccent); // changed from the default
        }
        if (g_padp_open) hit(r, 15, a);
        g_alpha = ga;
    }
    g_alpha = sa;
}
