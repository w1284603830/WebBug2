#pragma once
#include "sm2_gametext.h"
#include "sm2_game_options.h"
#include "sm2_keys.h"
#include "sm2_padmap.h"
#include <cstring>

namespace sm2control {
// A wrapped FE caption has already resolved its button tags. Only its icon-font runs use these markers.
inline constexpr wchar_t wrapped_glyph_base = 0xE600;
inline bool wrapped_glyph(wchar_t ch) { return ch >= wrapped_glyph_base && ch <= wrapped_glyph_base + 16; }
inline constexpr sm2keys::Input inputs[] = {
    sm2keys::Jump, sm2keys::Attack, sm2keys::Web, sm2keys::Counter, sm2keys::Swing, sm2keys::Modifier,
    sm2keys::White, sm2keys::Black, sm2keys::LThumb, sm2keys::RThumb, sm2keys::Start, sm2keys::Back,
    sm2keys::PadUp, sm2keys::PadDown, sm2keys::PadLeft, sm2keys::PadRight
};
inline constexpr int glyph_actions[] = {
    sm2pad::Swing, sm2pad::Jump, sm2pad::Attack, sm2pad::Web, sm2pad::Counter, sm2pad::Modifier,
    sm2pad::White, sm2pad::Black, sm2pad::PadUp, sm2pad::PadRight, sm2pad::PadLeft, sm2pad::PadDown,
    sm2pad::Start, -1, -1, -1, sm2pad::Back
};
inline int glyph_action(char glyph, bool gameplay)
{
    int action = glyph_actions[glyph-'!'];
    return gameplay ? sm2options::permute_action(action,sm2options::layout_flags()) : action;
}
static_assert(sizeof(inputs)/sizeof(*inputs) == sm2pad::kActions);
enum Motion { MoveStick=sm2pad::kActions, LookStick, Forward, Backward, Leftward, Rightward, Sideways };
struct Literal { int id, action; const wchar_t *en, *zh; };
// 325 uses "START MENU" as a noun in narration. It has no input instruction.
inline constexpr Literal literals[] = {
    {12, sm2pad::Start, L"START", L"START"}, {13, sm2pad::Start, L"START", L"START"},
    {146, sm2pad::Start, L"START", L"START"}, {185, sm2pad::Start, L"START", L"START"},
    {559, sm2pad::Start, L"START", L"START"}, {1161, sm2pad::Start, L"START", L"START"},
    {1167, sm2pad::Back, L"BACK", L"BACK"},
    {894, sm2pad::PadUp, L"UP ON THE D-PAD", L"方向键上"},
    {1168, sm2pad::PadDown, L"DOWN ON THE D-PAD", L"方向键下"},
    {128, LookStick, L"RIGHT THUMBSTICK", L"右摇杆"}, {129, MoveStick, L"LEFT THUMBSTICK", L"左摇杆"},
    {203, LookStick, L"THE RIGHT THUMBSTICK", L"右摇杆"},
    {255, Forward, L"UP ON THE LEFT THUMBSTICK", L"把左摇杆往上推"},
    {255, Backward, L"DOWN ON THE LEFT THUMBSTICK", L"往下拉左摇杆"},
    {255, Sideways, L"LEFT OR RIGHT", L"往左或往右"},
    {261, MoveStick, L"THE LEFT THUMBSTICK", L"左摇杆"}, {400, Backward, L"DOWN ON THE LEFT THUMBSTICK", L"把左摇杆往下拉"},
    {537, MoveStick, L"THE LEFT THUMBSTICK", L"左摇杆"}, {539, MoveStick, L"THE LEFT THUMBSTICK", L"左摇杆"},
    {540, MoveStick, L"THE LEFT THUMBSTICK", L"左摇杆"}, {542, MoveStick, L"THE LEFT THUMBSTICK", L"左摇杆"},
    {547, Backward, L"THE LEFT THUMBSTICK DOWN", L"把左摇杆往下拉"}, {548, Backward, L"THE LEFT THUMBSTICK DOWN", L"把左摇杆往下拉"},
    {554, Forward, L"THE LEFT THUMBSTICK UP", L"把左摇杆往上推"}, {555, Backward, L"THE LEFT THUMBSTICK DOWN", L"把左摇杆往下拉"},
    {891, MoveStick, L"THE LEFT THUMBSTICK", L"左摇杆"}, {908, MoveStick, L"THE LEFT THUMBSTICK", L"左摇杆"},
    {999, Leftward, L"LEFT ON THE LEFT THUMBSTICK", L"把左摇杆往左推"},
    {1001, Rightward, L"RIGHT ON THE LEFT THUMBSTICK", L"把左摇杆往右推"}
};
inline const Literal *literal(const std::wstring &source)
{
    for (const auto &l : literals) {
        if (source.find(l.en) == source.npos && source.find(l.zh) == source.npos) continue;
        if (source == sm2text::decode(sm2text::raw(l.id), 4096)) return &l;
    }
    return nullptr;
}
inline int resolve_tag(const char *s, size_t remaining, char &glyph)
{
    using Resolve = int(__cdecl *)(const char *, const char **);
    __try {
        const bool alias = remaining >= 8 && std::strncmp(s, "~triange", 8) == 0;
        const char *native = nullptr;
        int n = reinterpret_cast<Resolve>(0x1DB0F0)(alias ? "~triangle" : s, &native);
        if (alias && n > 0) n = 8;
        if (n <= 0 || static_cast<size_t>(n) > remaining || !native || *native < '!' || *native > '1') return 0;
        glyph = *native;
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
}
