// The launcher's own language: Simplified Chinese or English (sm2.ini launcher_language = auto | zh-Hans | en; auto
// follows the Windows display language). The game's language is a separate setting (game_language).
// Every text the launcher shows is written as T(L"中文", L"English").
#pragma once

#include <windows.h>

#include <cstring>

inline bool g_ui_en = false;

inline const wchar_t *T(const wchar_t *zh, const wchar_t *en) { return g_ui_en ? en : zh; }

// "auto", "zh-Hans" or "en" -> English?
inline bool ui_language_is_english(const char *setting)
{
    if (!strcmp(setting, "en")) return true;
    if (!strcmp(setting, "zh-Hans")) return false;
    return PRIMARYLANGID(GetUserDefaultUILanguage()) != LANG_CHINESE;
}
