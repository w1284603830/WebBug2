// Controller button mapping of the Spider-Man 2 PC port: which button of the player's controller (Xbox / XInput or
// PlayStation, input/ps_pad.h) presses each of the game's pad inputs. Shared by the loader (input/xinput.cpp) and
// SM2Launcher.exe (操作 > 手柄按键设置). The sticks are not remapped.
// sm2.ini lines: "padmap_<action> = <button>" (A B X Y LB RB LT RT Back Start LS RS Up Down Left Right); an action
// without a line keeps its default (the Xbox layout, with WHITE = LB and BLACK = RB as before).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace sm2pad {

// the player's controller, in the XInput layout (PlayStation buttons are converted by ps_pad)
enum Phys { pA, pB, pX, pY, pLB, pRB, pLT, pRT, pBack, pStart, pLS, pRS, pUp, pDown, pLeft, pRight, kPhys };
// bits of the combined physical mask: XInput's wButtons, plus 0x0400 / 0x0800 for the triggers pulled past 30/255
inline uint16_t phys_bit(int p)
{
    static const uint16_t b[kPhys] = {0x1000, 0x2000, 0x4000, 0x8000, 0x0100, 0x0200, 0x0400, 0x0800,
                                      0x0020, 0x0010, 0x0040, 0x0080, 0x0001, 0x0002, 0x0004, 0x0008};
    return b[p];
}
inline const char *phys_ini(int p)
{
    static const char *const n[kPhys] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "Back", "Start", "LS", "RS", "Up", "Down", "Left", "Right"};
    return n[p];
}
inline const wchar_t *phys_xbox(int p)
{
    static const wchar_t *const n[kPhys] = {L"A", L"B", L"X", L"Y", L"LB", L"RB", L"LT", L"RT", L"Back", L"Start", L"LS", L"RS",
                                            L"十字 ↑", L"十字 ↓", L"十字 ←", L"十字 →"};
    return n[p];
}
inline const wchar_t *phys_ps(int p)
{
    static const wchar_t *const n[kPhys] = {L"×", L"○", L"□", L"△", L"L1", L"R1", L"L2", L"R2", L"Share", L"Options", L"L3", L"R3",
                                            L"十字 ↑", L"十字 ↓", L"十字 ←", L"十字 →"};
    return n[p];
}
inline int phys_from_bit(uint16_t bit)
{
    for (int p = 0; p < kPhys; p++)
        if (phys_bit(p) == bit) return p;
    return -1;
}

// the game's pad inputs (the Xbox pad it was made for)
enum Action { Jump, Attack, Web, Counter, Swing, Modifier, White, Black, LThumb, RThumb, Start, Back, PadUp, PadDown, PadLeft, PadRight, kActions };

struct Info {
    const char *ini;     // padmap_<ini>
    const wchar_t *name; // what it does
    const wchar_t *game; // the Xbox input the game reads
    int def;             // default Phys
    int analog;          // the game's analog button (0 A, 1 B, 2 X, 3 Y, 4 BLACK, 5 WHITE, 6 LT, 7 RT), -1 = a wButtons bit
    uint16_t bit;        // the game's wButtons bit when not analog
};
inline const Info &info(int a)
{
    static const Info t[kActions] = {
        {"jump", L"跳跃", L"A", pA, 0, 0},
        {"attack", L"攻击", L"X", pX, 2, 0},
        {"web", L"蛛网", L"Y", pY, 3, 0},
        {"counter", L"反击 / 闪避", L"B", pB, 1, 0},
        {"swing", L"摆荡", L"RT", pRT, 7, 0},
        {"modifier", L"辅助键", L"LT", pLT, 6, 0},
        {"white", L"白键", L"白", pLB, 5, 0},
        {"black", L"黑键", L"黑", pRB, 4, 0},
        {"lthumb", L"左摇杆按下", L"L3", pLS, -1, 0x0040},
        {"rthumb", L"右摇杆按下", L"R3", pRS, -1, 0x0080},
        {"start", L"暂停 / 确认", L"START", pStart, -1, 0x0010},
        {"back", L"BACK 键", L"BACK", pBack, -1, 0x0020},
        {"up", L"方向 上", L"十字 ↑", pUp, -1, 0x0001},
        {"down", L"方向 下", L"十字 ↓", pDown, -1, 0x0002},
        {"left", L"方向 左", L"十字 ←", pLeft, -1, 0x0004},
        {"right", L"方向 右", L"十字 →", pRight, -1, 0x0008},
    };
    return t[a];
}
// English names (the launcher's English UI)
inline const wchar_t *name_en(int a)
{
    static const wchar_t *const n[kActions] = {
        L"Jump", L"Attack", L"Web", L"Counter / dodge", L"Swing", L"Modifier", L"White button", L"Black button",
        L"Left stick click", L"Right stick click", L"Pause / OK", L"BACK button", L"D-pad up", L"D-pad down",
        L"D-pad left", L"D-pad right"};
    return n[a];
}
inline const wchar_t *game_en(int a)
{
    static const wchar_t *const n[kActions] = {L"A", L"X", L"Y", L"B", L"RT", L"LT", L"White", L"Black", L"L3", L"R3",
                                               L"START", L"BACK", L"D-pad ↑", L"D-pad ↓", L"D-pad ←", L"D-pad →"};
    return n[a];
}
inline const wchar_t *phys_xbox_en(int p)
{
    static const wchar_t *const d[4] = {L"D-pad ↑", L"D-pad ↓", L"D-pad ←", L"D-pad →"};
    return p >= pUp ? d[p - pUp] : phys_xbox(p);
}
inline const wchar_t *phys_ps_en(int p) { return p >= pUp ? phys_xbox_en(p) : phys_ps(p); }

struct Map {
    uint8_t src[kActions];
    Map() { reset(); }
    void reset()
    {
        for (int a = 0; a < kActions; a++) src[a] = (uint8_t)info(a).def;
    }
    bool is_default() const
    {
        for (int a = 0; a < kActions; a++)
            if (src[a] != info(a).def) return false;
        return true;
    }
    // gives action a the button p; the action that had p takes a's old button (a swap). Returns that action or -1.
    int set(int a, int p)
    {
        if (src[a] == p) return -1;
        int other = -1;
        for (int b = 0; b < kActions; b++)
            if (b != a && src[b] == p) other = b;
        if (other >= 0) src[other] = src[a];
        src[a] = (uint8_t)p;
        return other;
    }
    bool parse(const std::string &key, const char *val)
    {
        if (key.rfind("padmap_", 0) != 0) return false;
        for (int a = 0; a < kActions; a++) {
            if (key.compare(7, std::string::npos, info(a).ini) != 0) continue;
            for (int p = 0; p < kPhys; p++) {
                if (_stricmp(val, phys_ini(p)) != 0) continue;
                src[a] = (uint8_t)p;
                break;
            }
            return true;
        }
        return false; // preserve a newer action as an unknown configuration line
    }
    void write(FILE *f) const
    {
        fprintf(f, "# controller buttons (Xbox or PlayStation): padmap_<game input> = A B X Y LB RB LT RT Back Start LS RS Up Down Left Right\n");
        for (int a = 0; a < kActions; a++) fprintf(f, "padmap_%s = %s\n", info(a).ini, phys_ini(src[a]));
    }
};

} // namespace sm2pad
