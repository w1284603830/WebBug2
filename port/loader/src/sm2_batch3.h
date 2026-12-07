// Native readers and render suppression for menu batch 3 (tutorial card and loading screen: sm2_batch3.cpp).
// Everything here runs on the game thread (D3DDevice_Swap or HUD/loading render hooks).
// Texts are decoded with sm2text::decode (Chinese atlas order, sm2_gametext.h).
//
// Contract between the front end (sm2_menu*, menu/*) and the native side (sm2_batch3.cpp).
// Change it only together; add fields at the end of a struct.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sm2batch3 {

// One piece of a tutorial card's text: either plain text, or a single button glyph from the game's
// button font ('!'..'1', the exact character codes resolved by sm2_prompts.cpp), or an explicit line break.
struct TutorialSpan {
    enum class Kind { Text, Button, Newline, Action } kind = Kind::Text;
    std::wstring text; // Kind::Text
    char glyph = 0;    // Kind::Button: game button font char ('!'..'1', see sm2_prompts.cpp)
};

struct TutorialState {
    bool visible = false;
    float alpha = 0.0f;            // 0..1 fade alpha of the native tutorial box
    float top_y = 0.0f;            // native top Y in 640x480 game units (for subtitle lift compatibility)
    std::wstring plain_text;       // full decoded text (button glyphs replaced by "[btn]" or raw tag for logging/diffing)
    std::vector<TutorialSpan> spans;
    uint32_t serial = 0;           // increments when a new tutorial card appears or its content changes
};

struct LoadingState {
    bool active = false;
    std::wstring caption;          // decoded localized loading text (e.g. "加载中……" / "LOADING...")
    std::wstring subtitle;         // optional context if readable (chapter/district/tip; empty if none)
    float progress = -1.0f;        // 0..1 if the game exposes loading progress, else -1 (indeterminate)
    uint32_t serial = 0;           // increments on each loading screen appearance
};

// Install hooks for reading and optionally suppressing native tutorial card & loading screen draws.
// Safe to call once at startup; returns true on World / zh-Hans XBE.
bool install();

// Runtime suppression switches (both default to false so --background r1 regression is byte-for-byte untouched).
// When true, the original blurry 4:3 native tutorial box / native loading overlay is suppressed while game
// state, timers, and progression continue identically underneath.
void set_hide_native_tutorial(bool hide);
void set_hide_native_loading(bool hide);

// Current frame snapshots (call on the game thread, e.g. from D3DDevice_Swap).
bool read_tutorial(TutorialState &out);
bool read_loading(LoadingState &out);

// Tests: log one "[batch3] ..." line whenever state changes.
void trace(const TutorialState &tut, const LoadingState &load);

} // namespace sm2batch3
