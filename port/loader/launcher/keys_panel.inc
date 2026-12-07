// 操作 > 键盘按键设置 (included by launcher.cpp, inside its anonymous namespace): the bind_ lines of sm2.ini.
// Two columns of twelve pad inputs, two slots each. A slot is picked with the mouse (or the arrows and Enter, or the
// pad's d-pad and A); it then waits for a key, a mouse button or a wheel notch. A key already bound elsewhere moves
// here (one key, one input). Delete clears a slot, Esc stops waiting or closes the panel.

constexpr float KG_Y = 182, KG_PITCH = 33.5f, KG_COLW = 312, KG_SLOT_W = 86, KG_SLOT_H = 26, KG_SLOT_X = 132;

// g_keys_open: declared in launcher.cpp before pad_poll
int g_ksel = 0;          // selected slot: input * 2 + slot
int g_klisten = -1;      // the slot waiting for a key, -1 for none
double g_klisten_t = 0;
double g_keys_t = -10;   // when the panel opened
Spring *g_keys_p;        // 0 closed .. 1 open

// names in the launcher's language (sm2_keys.h has both)
std::wstring kname(int i) { return g_ui_en ? sm2keys::name_en(i) : sm2keys::info(i).name; }
std::wstring kpad(int i) { return g_ui_en ? sm2keys::pad_en(i) : sm2keys::info(i).pad; }
std::wstring kkey(uint16_t vk) { return g_ui_en ? sm2keys::key_name_en(vk) : sm2keys::key_name(vk); }

D2D1_RECT_F key_slot_rect(int input, int slot)
{
    int col = input / 12, row = input % 12;
    return rect(X0 + col * (KG_COLW + 16) + KG_SLOT_X + slot * (KG_SLOT_W + 6), KG_Y + row * KG_PITCH, KG_SLOT_W, KG_SLOT_H);
}

void keys_open()
{
    g_keys_open = true;
    g_ksel = 0;
    g_klisten = -1;
    g_keys_t = g_time;
}
void keys_close()
{
    g_keys_open = false;
    g_klisten = -1;
}
void keys_listen(int idx)
{
    g_ksel = idx;
    g_klisten = idx;
    g_klisten_t = g_time;
}
void keys_assign(uint16_t vk)
{
    if (g_klisten < 0) return;
    int in = g_klisten / 2, sl = g_klisten % 2;
    g_klisten = -1;
    if (!sm2keys::bindable(vk)) {
        toast(T(L"这个键不能绑定", L"This key can't be bound"), false);
        return;
    }
    int was = g_set.keys.set(in, sl, vk);
    changed();
    if (was >= 0) toast(kkey(vk) + T(L" 已从「", L" moved from “") + kname(was) + T(L"」移到「", L"” to “") + kname(in) + T(L"」", L"”"));
}
void keys_clear(int idx)
{
    g_set.keys.k[idx / 2][idx % 2] = 0;
    changed();
}
void keys_reset()
{
    g_set.keys.reset();
    changed();
    toast(T(L"按键已恢复默认", L"Keys reset to defaults"));
}

// a key while the panel is open; false lets the window handle it (Tab still changes the page and closes the panel)
bool keys_on_key(WPARAM wp)
{
    if (!g_keys_open) return false;
    if (g_klisten >= 0) {
        if (wp == VK_ESCAPE) { g_klisten = -1; return true; }
        uint16_t vk = (uint16_t)wp;
        if (wp == VK_SHIFT) vk = (GetKeyState(VK_RSHIFT) & 0x8000) ? VK_RSHIFT : VK_LSHIFT;
        else if (wp == VK_CONTROL) vk = (GetKeyState(VK_RCONTROL) & 0x8000) ? VK_RCONTROL : VK_LCONTROL;
        else if (wp == VK_MENU) {
            g_klisten = -1;
            toast(T(L"Alt 用来在游戏中临时放开鼠标，不能绑定", L"Alt frees the mouse in game and can't be bound"), false);
            return true;
        }
        keys_assign(vk);
        return true;
    }
    int in = g_ksel / 2, sl = g_ksel % 2;
    switch (wp) {
    case VK_ESCAPE: keys_close(); break;
    case VK_UP: if (in % 12 > 0) g_ksel -= 2; break;
    case VK_DOWN: if (in % 12 < 11) g_ksel += 2; break;
    case VK_LEFT:
        if (sl == 1) g_ksel--;
        else if (in >= 12) g_ksel = (in - 12) * 2 + 1;
        break;
    case VK_RIGHT:
        if (sl == 0) g_ksel++;
        else if (in < 12) g_ksel = (in + 12) * 2;
        break;
    case VK_RETURN:
    case VK_SPACE: keys_listen(g_ksel); break;
    case VK_DELETE:
    case VK_BACK: keys_clear(g_ksel); break;
    case VK_TAB:
    case VK_PRIOR:
    case VK_NEXT: keys_close(); return false;
    default: return false;
    }
    g_keyboard = true;
    return true;
}

// a mouse button or wheel notch while a slot waits: true when it was taken
bool keys_on_mouse(uint16_t vk)
{
    if (g_klisten < 0 || g_time - g_klisten_t < 0.05) return false;
    keys_assign(vk);
    return true;
}

std::wstring keys_hint()
{
    int idx = g_ksel;
    for (int i = 0; i < sm2keys::kCount; i++)
        for (int s = 0; s < 2; s++)
            if (!g_keyboard && inside(key_slot_rect(i, s), g_mx, g_my)) idx = i * 2 + s;
    std::wstring what = std::wstring(T(L"「", L"“")) + kname(idx / 2) + T(L"」＝手柄的 ", L"” = controller ") + kpad(idx / 2) + T(L"。", L". ");
    if (g_klisten >= 0) return what + T(L"按下要绑定的键、鼠标键或滚动滚轮；Esc 取消。", L"Press a key or mouse button, or scroll the wheel; Esc cancels.");
    return what + T(L"点击格子（或 Enter）后按下新按键；Delete 清除；Esc 返回。游戏中按住 Alt 可暂时放开鼠标。", L"Click a cell (or Enter), then press the new key; Delete clears; Esc goes back. Hold Alt in game to free the mouse.");
}

void paint_keys(float p)
{
    if (p <= 0.005f) return;
    float sa = g_alpha;
    g_alpha *= p;
    float dy = (1 - p) * 10;
    float since = (float)(g_time - g_keys_t);
    text(T(L"键盘与鼠标", L"Keyboard & mouse"), rect(X0, ROW_Y - 8 + dy, 300, 26), fmt(17, 700), C.fg);
    text(T(L"每个动作两个按键 · 鼠标键与滚轮也可以", L"Two keys per action · mouse buttons and the wheel work too"), rect(X0, ROW_Y + 18 + dy, 360, 18), fmt(11.5f), C.muted);
    // the two buttons
    D2D1_RECT_F bd = rect(X1 - 78, ROW_Y - 4 + dy, 78, 32), br = rect(X1 - 78 - 8 - 96, ROW_Y - 4 + dy, 96, 32);
    bool hd = inside(bd, g_mx, g_my), hr = inside(br, g_mx, g_my);
    fill_rr(bd, 10, mix(C.fg, C.muted, hd ? 0.18f : 0.0f));
    text(T(L"完成", L"Done"), bd, fmt(12.5f, 700), C.bg, 1);
    fill_rr(br, 10, hr ? C.surface2 : C.surface);
    stroke_rr(br, 10, C.hair_s);
    text(T(L"恢复默认", L"Reset all"), br, fmt(12.5f, 600), C.fg, 1);
    if (g_keys_open) {
        hit(bd, 13);
        hit(br, 14);
    }
    // the grid
    for (int i = 0; i < sm2keys::kCount; i++) {
        int col = i / 12, row = i % 12;
        float e = settle(since - 0.04f - row * 0.014f - col * 0.05f, 16);
        if (!g_keys_open) e = 1;
        float ga = g_alpha;
        g_alpha *= e;
        float x = X0 + col * (KG_COLW + 16), y = KG_Y + row * KG_PITCH + dy + (1 - e) * 8;
        const std::wstring name = kname(i);
        IDWriteTextFormat *fn = fmt(12.5f, 600), *fp = fmt(10.5f, 600, kNum);
        float nw = text_w(name, fn);
        text(name, rect(x, y, KG_SLOT_X - 4, KG_SLOT_H), fn, C.fg);
        text(kpad(i), rect(x + nw + 7, y + 1, KG_SLOT_X - nw - 10, KG_SLOT_H), fp, C.muted);
        for (int s = 0; s < 2; s++) {
            D2D1_RECT_F r = key_slot_rect(i, s);
            r.top += dy + (1 - e) * 8;
            r.bottom += dy + (1 - e) * 8;
            uint16_t vk = g_set.keys.k[i][s];
            bool wait = g_klisten == i * 2 + s, hv = inside(r, g_mx, g_my);
            if (wait) {
                float pulse = 0.82f + 0.18f * std::sin((float)g_time * 7.0f);
                fill_rr(r, 8, alpha(kAccent, pulse));
                text(T(L"按下按键…", L"Press a key…"), r, fmt(11.5f, 700), kWhite, 1);
            } else {
                fill_rr(r, 8, hv ? C.surface2 : C.surface);
                stroke_rr(r, 8, hv ? C.hair_s : C.hair);
                text(kkey(vk), r, fmt(11.5f, vk ? 600 : 400, vk && vk < 0x80 && !sm2keys::is_mouse(vk) ? kNum : nullptr),
                     vk ? C.fg : C.muted, 1);
            }
            if (g_keys_open) hit(r, 12, i, s);
        }
        g_alpha = ga;
    }
    g_alpha = sa;
}
