// The game's own text as Unicode, for the port's menus (World XBE; the Chinese build's glyph codes included).
#pragma once

#include <cstddef>
#include <string>

namespace sm2text {

// Bytes as the game draws them: Latin-1, and in the Chinese build lead 0xE0-0xFF + trail 0x80-0xFF for glyph
// (lead - 0xE0) * 128 + (trail - 0x80) of the translation's atlas (tools/zh_encode.py). The atlas order comes from
// charset.txt in the language folder; without it such glyphs come out as U+25A1. Null-safe; reads at most max bytes,
// and an unreadable pointer gives an empty string.
std::wstring decode(const char *s, size_t max = 512);

// Entry k of the game's string table: [[[0x500E90] + 232]] + 4k (the numbering of loc/text/globaltext.csv; the
// game's script text ids N are entries 202 + N). Null when the table is not there yet.
const char *raw(int k);
std::wstring text(int k);

// A string of the table with one %d in it (LEVEL %d, %d HITS ...), the number put in.
std::wstring format(int k, int value);

} // namespace sm2text
