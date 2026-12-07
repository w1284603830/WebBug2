// Keyboard and mouse bindings of the Spider-Man 2 PC port: two keys (or mouse buttons, the wheel) per Xbox pad input.
// Shared by the loader (input/xinput.cpp turns the held keys into the pad the game reads) and SM2Launcher.exe (edits
// them). The game's own names come from its button prompts (~jump = A, ~attack = X, ~web = Y, ~counter = B, ~swing =
// right trigger, ~modifier = left trigger in the default layout; button_tag_map 0x1DB0F0).
// sm2.ini lines: "bind_<ini> = Key[,Key]" ("none" for an empty slot). An input without a line keeps its default keys.
#pragma once

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace sm2keys {

enum Input {
    MoveUp, MoveDown, MoveLeft, MoveRight,                 // left stick
    Jump, Attack, Web, Counter, Swing, Modifier,           // A X Y B, right and left trigger
    White, Black, LThumb, RThumb,
    LookUp, LookDown, LookLeft, LookRight,                 // right stick (the mouse turns the view too)
    PadUp, PadDown, PadLeft, PadRight, Start, Back,        // d-pad, START, BACK (menus)
    kCount
};
constexpr int kSlots = 2;
// The wheel as two keys (virtual-key codes Windows leaves unassigned): a notch holds the input for a few polls.
constexpr uint16_t kWheelUp = 0x0E, kWheelDown = 0x0F;

struct Info {
    const char *ini;         // bind_<ini>
    const wchar_t *name;     // what it does in the game
    const wchar_t *pad;      // the pad input it presses
    uint16_t def[kSlots];
};

inline const Info &info(int i)
{
    static const Info t[kCount] = {
        {"move_up", L"前进", L"左摇杆 ↑", {'W', 0}},
        {"move_down", L"后退", L"左摇杆 ↓", {'S', 0}},
        {"move_left", L"向左", L"左摇杆 ←", {'A', 0}},
        {"move_right", L"向右", L"左摇杆 →", {'D', 0}},
        // Defaults follow the modern Spider-Man PC games (2026-12-05, the user's choice): Ctrl dodges, Shift sprints,
        // swing moved to the first mouse side button (or C). Names are what the game's CONTROLLER A page says.
        {"jump", L"跳跃", L"A", {VK_SPACE, 0}},
        {"attack", L"攻击 / 动作", L"X", {VK_LBUTTON, 'E'}},
        {"web", L"蛛丝", L"Y", {VK_RBUTTON, 'F'}},
        {"counter", L"闪避 / 吸附", L"B", {VK_LCONTROL, 0}},
        {"swing", L"摆荡", L"RT", {VK_XBUTTON1, 'C'}},
        {"modifier", L"冲刺 / 辅助键", L"LT", {VK_LSHIFT, 0}},
        {"white", L"视角复位", L"白", {'Z', 0}},
        {"black", L"蜘蛛反射", L"黑", {'Q', 0}},
        {"lthumb", L"左摇杆按下", L"L3", {'V', 0}},
        {"rthumb", L"观察 / 拍照", L"R3", {'R', 0}},
        {"look_up", L"视角 上", L"右摇杆 ↓", {'I', 0}},   // the game: stick up tilts the view down
        {"look_down", L"视角 下", L"右摇杆 ↑", {'K', 0}},
        {"look_left", L"视角 左", L"右摇杆 ←", {'J', 0}},
        {"look_right", L"视角 右", L"右摇杆 →", {'L', 0}},
        {"pad_up", L"蜘蛛反射", L"十字键 ↑", {VK_UP, 0}},
        {"pad_down", L"锁定视角", L"十字键 ↓", {VK_MBUTTON, VK_DOWN}},
        {"pad_left", L"方向 左", L"十字键 ←", {VK_LEFT, 0}},
        {"pad_right", L"方向 右", L"十字键 →", {VK_RIGHT, 0}},
        {"start", L"暂停 / 确认", L"START", {VK_RETURN, VK_ESCAPE}}, // Enter first: prompts read "press Enter"
        {"back", L"地图", L"BACK", {VK_TAB, 0}},
    };
    return t[i];
}
// The same in English (the launcher's English UI; the words match the in-game menu's, sm2_menu.cpp binding_name).
inline const wchar_t *name_en(int i)
{
    static const wchar_t *const n[kCount] = {
        L"Forward", L"Backward", L"Move left", L"Move right", L"Jump", L"Attack / interact", L"Web", L"Dodge / attach",
        L"Swing", L"Sprint / modifier", L"Centre camera", L"Reflexes", L"Left stick click", L"Look / camera",
        L"Look up", L"Look down", L"Look left", L"Look right", L"Reflexes", L"Lock camera",
        L"D-pad left", L"D-pad right", L"Pause / OK", L"Map"};
    return n[i];
}
inline const wchar_t *pad_en(int i)
{
    static const wchar_t *const n[kCount] = {
        L"LS ↑", L"LS ↓", L"LS ←", L"LS →", L"A", L"X", L"Y", L"B", L"RT", L"LT", L"White", L"Black", L"L3", L"R3",
        L"RS ↓", L"RS ↑", L"RS ←", L"RS →", L"D-pad ↑", L"D-pad ↓", L"D-pad ←", L"D-pad →", L"START", L"BACK"};
    return n[i];
}

inline bool is_mouse(uint16_t vk)
{
    return vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2 || vk == kWheelUp ||
           vk == kWheelDown;
}
// the bit of host3d::mouse_buttons() for a mouse button (left, right, middle, X1, X2)
inline int mouse_bit(uint16_t vk)
{
    switch (vk) {
    case VK_LBUTTON: return 1;
    case VK_RBUTTON: return 2;
    case VK_MBUTTON: return 4;
    case VK_XBUTTON1: return 8;
    case VK_XBUTTON2: return 16;
    }
    return 0;
}

struct Named {
    uint16_t vk;
    const char *ini;
    const wchar_t *ui;
};
inline const Named *named_keys(int *n)
{
    static const Named t[] = {
        {VK_SPACE, "Space", L"空格"}, {VK_RETURN, "Enter", L"Enter"}, {VK_ESCAPE, "Esc", L"Esc"}, {VK_TAB, "Tab", L"Tab"},
        {VK_BACK, "Backspace", L"Backspace"}, {VK_LSHIFT, "LShift", L"左 Shift"}, {VK_RSHIFT, "RShift", L"右 Shift"},
        {VK_LCONTROL, "LCtrl", L"左 Ctrl"}, {VK_RCONTROL, "RCtrl", L"右 Ctrl"}, {VK_UP, "Up", L"↑"}, {VK_DOWN, "Down", L"↓"},
        {VK_LEFT, "Left", L"←"}, {VK_RIGHT, "Right", L"→"}, {VK_INSERT, "Insert", L"Insert"}, {VK_DELETE, "Delete", L"Delete"},
        {VK_HOME, "Home", L"Home"}, {VK_END, "End", L"End"}, {VK_PRIOR, "PageUp", L"PageUp"}, {VK_NEXT, "PageDown", L"PageDown"},
        {VK_CAPITAL, "CapsLock", L"CapsLock"}, {VK_OEM_1, "Semicolon", L";"}, {VK_OEM_PLUS, "Equals", L"="},
        {VK_OEM_COMMA, "Comma", L","}, {VK_OEM_MINUS, "Minus", L"-"}, {VK_OEM_PERIOD, "Period", L"."}, {VK_OEM_2, "Slash", L"/"},
        {VK_OEM_3, "Backquote", L"`"}, {VK_OEM_4, "LBracket", L"["}, {VK_OEM_5, "Backslash", L"\\"}, {VK_OEM_6, "RBracket", L"]"},
        {VK_OEM_7, "Quote", L"'"}, {VK_ADD, "NumAdd", L"小键盘 +"}, {VK_SUBTRACT, "NumSub", L"小键盘 -"},
        {VK_MULTIPLY, "NumMul", L"小键盘 *"}, {VK_DIVIDE, "NumDiv", L"小键盘 /"}, {VK_DECIMAL, "NumDot", L"小键盘 ."},
        {VK_LBUTTON, "Mouse1", L"鼠标左键"}, {VK_RBUTTON, "Mouse2", L"鼠标右键"}, {VK_MBUTTON, "Mouse3", L"鼠标中键"},
        {VK_XBUTTON1, "Mouse4", L"鼠标侧键 1"}, {VK_XBUTTON2, "Mouse5", L"鼠标侧键 2"}, {kWheelUp, "WheelUp", L"滚轮向上"},
        {kWheelDown, "WheelDown", L"滚轮向下"},
    };
    *n = (int)(sizeof t / sizeof t[0]);
    return t;
}

// keys a binding may use: letters, digits, F1-F12, the numeric keypad and the named ones (not Alt: it frees the mouse)
inline bool bindable(uint16_t vk)
{
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9') || (vk >= VK_F1 && vk <= VK_F12) || (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9))
        return true;
    int n;
    const Named *t = named_keys(&n);
    for (int i = 0; i < n; i++)
        if (t[i].vk == vk) return true;
    return false;
}

inline std::wstring key_name(uint16_t vk)
{
    if (!vk) return L"—";
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::wstring(1, (wchar_t)vk);
    if (vk >= VK_F1 && vk <= VK_F12) return L"F" + std::to_wstring(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"小键盘 " + std::to_wstring(vk - VK_NUMPAD0);
    int n;
    const Named *t = named_keys(&n);
    for (int i = 0; i < n; i++)
        if (t[i].vk == vk) return t[i].ui;
    return L"?";
}
inline std::wstring key_name_en(uint16_t vk)
{
    switch (vk) {
    case VK_SPACE: return L"Space";
    case VK_LSHIFT: return L"Left Shift";
    case VK_RSHIFT: return L"Right Shift";
    case VK_LCONTROL: return L"Left Ctrl";
    case VK_RCONTROL: return L"Right Ctrl";
    case VK_ADD: return L"Num +";
    case VK_SUBTRACT: return L"Num -";
    case VK_MULTIPLY: return L"Num *";
    case VK_DIVIDE: return L"Num /";
    case VK_DECIMAL: return L"Num .";
    case VK_LBUTTON: return L"Left mouse";
    case VK_RBUTTON: return L"Right mouse";
    case VK_MBUTTON: return L"Wheel click";
    case VK_XBUTTON1: return L"Mouse 4";
    case VK_XBUTTON2: return L"Mouse 5";
    case kWheelUp: return L"Wheel up";
    case kWheelDown: return L"Wheel down";
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return L"Num " + std::to_wstring(vk - VK_NUMPAD0);
    return key_name(vk);
}

inline std::string ini_name(uint16_t vk)
{
    if (!vk) return "none";
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) return std::string(1, (char)vk);
    if (vk >= VK_F1 && vk <= VK_F12) return "F" + std::to_string(vk - VK_F1 + 1);
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) return "Num" + std::to_string(vk - VK_NUMPAD0);
    int n;
    const Named *t = named_keys(&n);
    for (int i = 0; i < n; i++)
        if (t[i].vk == vk) return t[i].ini;
    return "none";
}

inline uint16_t parse_key(const std::string &s)
{
    if (s.empty() || _stricmp(s.c_str(), "none") == 0) return 0;
    if (s.size() == 1) {
        char c = (char)toupper((unsigned char)s[0]);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return (uint16_t)c;
    }
    if ((s[0] == 'F' || s[0] == 'f') && s.size() <= 3 && isdigit((unsigned char)s[1])) {
        int k = atoi(s.c_str() + 1);
        if (k >= 1 && k <= 12) return (uint16_t)(VK_F1 + k - 1);
    }
    if (s.size() == 4 && _strnicmp(s.c_str(), "Num", 3) == 0 && isdigit((unsigned char)s[3])) return (uint16_t)(VK_NUMPAD0 + s[3] - '0');
    int n;
    const Named *t = named_keys(&n);
    for (int i = 0; i < n; i++)
        if (_stricmp(t[i].ini, s.c_str()) == 0) return t[i].vk;
    return 0;
}

struct Bindings {
    uint16_t k[kCount][kSlots];
    Bindings() { reset(); }
    void reset()
    {
        for (int i = 0; i < kCount; i++)
            for (int s = 0; s < kSlots; s++) k[i][s] = info(i).def[s];
    }
    bool operator==(const Bindings &o) const { return memcmp(k, o.k, sizeof k) == 0; }
    // the input and slot a key is bound to (-1 for none)
    int owner(uint16_t vk, int *slot = nullptr) const
    {
        for (int i = 0; i < kCount; i++)
            for (int s = 0; s < kSlots; s++)
                if (vk && k[i][s] == vk) {
                    if (slot) *slot = s;
                    return i;
                }
        return -1;
    }
    // binds vk to (input, slot) and takes it off any other input (one key, one input); returns the input it was on
    int set(int input, int slot, uint16_t vk)
    {
        int s2 = 0, was = vk ? owner(vk, &s2) : -1;
        if (was >= 0 && !(was == input && s2 == slot)) k[was][s2] = 0;
        k[input][slot] = vk;
        return was == input ? -1 : was;
    }
    // one "bind_<ini> = Key[,Key]" line; false for other keys
    bool parse(const std::string &key, const char *val)
    {
        if (key.rfind("bind_", 0) != 0) return false;
        for (int i = 0; i < kCount; i++) {
            if (key.compare(5, std::string::npos, info(i).ini) != 0) continue;
            std::string v = val;
            size_t c = v.find(',');
            k[i][0] = parse_key(v.substr(0, c));
            k[i][1] = c == std::string::npos ? 0 : parse_key(v.substr(c + 1));
            return true;
        }
        return false; // preserve a newer input as an unknown configuration line
    }
    void write(FILE *f) const
    {
        fprintf(f, "# keyboard and mouse: bind_<pad input> = Key[,Key] (none = empty); Alt held frees the mouse\n");
        for (int i = 0; i < kCount; i++)
            fprintf(f, "bind_%s = %s,%s\n", info(i).ini, ini_name(k[i][0]).c_str(), ini_name(k[i][1]).c_str());
    }
};

} // namespace sm2keys
