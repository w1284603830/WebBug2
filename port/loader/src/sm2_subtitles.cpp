// The Chinese build's subtitles under the game's own pages (PC移植_方案与进度.md, 2026-12-05 「字幕挡菜单」).
//
// The Chinese patch (patch/zh_subs.c, draw_cue) adds the current subtitle lines to the NGL render list just before
// every nglListSend, centred near the bottom of the 640x480 screen (y 391..440 for two lines), whatever else is up.
// The pause menu pauses the voice, so the line stays frozen on top of the page's footer (the button legend); the
// game's dialogs, result pages, map and front end are covered the same way.
//
// draw_cue loads the list function as "mov eax, 0x351010" (0x54259D) and calls eax with the line in its own buffer
// g_line (0x548890). The immediate is pointed at line() below, which drops the line while one of the game's pages is
// up (sm2ui::native::current(): the page finder of the game-page mouse; the cutscene's SKIP label is not a page) and
// passes it on otherwise. zh_list_send still advances the subtitle clock, so when the page closes the line that
// belongs to that moment comes back. While the HUD's tutorial box is up (the narrated tutorial: the box sits where
// the subtitles are), the lines are moved up above its frame instead. Nothing in the patch itself changes; other
// builds are left alone.
#include "sm2_subtitles.h"

#include "common.h"
#include "image.h"
#include "sm2_gametext.h"
#include "sm2_menu.h"
#include "sm2_pages.h"
#include "sm2_uimouse_native.h"
#include "xbe.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

namespace sm2subs {
namespace {

constexpr uint32_t kLoad = 0x0054259D;  // mov eax, 0x351010 (draw_cue)
constexpr uint32_t kPush = 0x005425EF;  // push g_line; push [ebp+8]; call eax
constexpr uint32_t kAddString = 0x00351010;

using AddString = int(__cdecl *)(void *font, const uint8_t *text, float x, float y, float z, uint32_t color, float sx,
                                 float sy);

constexpr uint32_t kSubBottom = 0x00544014; // zh_sub_bottom: the bottom of the last line (patch/out/zhpatch.map)

int g_hidden_page = -100; // the page id the lines are hidden under, -100: shown
float g_lift;             // how far the lines are moved up over the tutorial box
unsigned g_logged;
uint32_t g_cap_frame = ~0u;
std::vector<std::wstring> g_cap_lines;
float g_cap_tut_top = 0.0f;
bool g_cap_tutorial_voice=false;

template<class T> T at(uintptr_t base, size_t offset = 0) { return *reinterpret_cast<const T *>(base + offset); }

// IDs and offsets are from the linked Chinese subtitle patch (patch/zh_subs.c, zhpatch.map).
// Verify the submitted line against the voice's actual cue when a scene and voice overlap.
bool tutorial_voice_line(const uint8_t *shown)
{
    struct Entry { uint32_t hash,name; uint16_t first,count; };
    struct Cue { float start,end; uint32_t text; };
    __try {
        constexpr uintptr_t voice=0x548868, scene=0x54884c;
        if (!at<int>(voice)) return false;
        const auto *ent=at<const Entry *>(voice,24);
        const auto blob=at<uintptr_t>(0x548840);
        if (!ent || !blob) return false;
        const auto pool=reinterpret_cast<const char *>(blob+at<uint32_t>(blob,16));
        if (std::strncmp(pool+ent->name,"NATUT",5)) return false;
        if (!at<int>(scene)) return true;
        const auto *cues=reinterpret_cast<const Cue *>(blob+at<uint32_t>(blob,12))+ent->first;
        const float time=at<float>(voice,20);
        for (int i=0;i<ent->count;++i)
            if (time>=cues[i].start && time<=cues[i].end &&
                std::strstr(pool+cues[i].text,reinterpret_cast<const char *>(shown))) return true;
        return false;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// The HUD's tutorial box (the hint with a button glyph, bottom left of the 4:3 picture): text object HUD+152
// (wrapped text, made at (50, 365) by the HUD constructor sub_2105F0), drawn by sub_209F50 together with its frame,
// the 11 panels at HUD+228, while the text is shown (+181, the text's vt+240) or HUD+92's flag +33 is set, and not
// while HUD+80's flag +196 is. The frame's top edge is about 21 units above the text (measured on 16:9 and 4:3
// frames). Returns the y the subtitles must stay above, or 0 when the box is not up.
float tutorial_top()
{
    __try {
        const uintptr_t hud = at<uintptr_t>(0x4F6ADC);
        if (!hud) return 0;
        const uintptr_t text = at<uintptr_t>(hud, 152), fade = at<uintptr_t>(hud, 92), off = at<uintptr_t>(hud, 80);
        if (!text || at<uintptr_t>(text) != 0x46E990 || !fade || !off) return 0;
        if (!(at<bool>(text, 181) || at<bool>(fade, 33)) || at<bool>(off, 196)) return 0;
        const float y = at<float>(text, 132);
        return y > 200 && y < 470 ? y - 22 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool hidden()
{
    if (sm2pages::playing_film()) return false;
    const sm2ui::native::Page page = sm2ui::native::current();
    const int hide = sm2menu::blocking() ? -99 : (page.object && !page.skip() ? page.id : -100);
    if (hide != g_hidden_page) {
        if (g_logged < 64) {
            ++g_logged;
            if (hide != -100)
                logf("[subs] subtitles hidden under page %d (mode %d)", hide, page.mode);
            else
                logf("[subs] subtitles shown");
        }
        g_hidden_page = hide;
    }
    return hide != -100;
}

int __cdecl line(void *font, const uint8_t *text, float x, float y, float z, uint32_t color, float sx, float sy)
{
    if (hidden()) return 0;
    const float tut_top = tutorial_top();
    if (g_cfg.sub_modern) {
        const uint32_t f = g_frame_count.load();
        if (f != g_cap_frame) {
            g_cap_frame = f;
            g_cap_lines.clear();
            g_cap_tut_top = tut_top;
            g_cap_tutorial_voice=tutorial_voice_line(text);
        }
        std::wstring dec = sm2text::decode(reinterpret_cast<const char *>(text), 512);
        if (!dec.empty()) g_cap_lines.push_back(std::move(dec));
        return 0; // drawn at native resolution by sm2menu::on_swap()
    }
    // Over the tutorial box the lines move up together, so that the last one ends 8 units above the box's frame.
    float lift = 0;
    if (tut_top > 0) {
        float bottom = at<float>(kSubBottom);
        if (!(bottom > 300 && bottom < 480)) bottom = 438;
        lift = std::max(0.0f, bottom - (tut_top - 8));
    }
    if (lift != g_lift) {
        if (g_logged < 64) {
            ++g_logged;
            logf("[subs] subtitles %s the tutorial box (%.1f units)", lift ? "moved above" : "back under", lift);
        }
        g_lift = lift;
    }
    return reinterpret_cast<AddString>(kAddString)(font, text, x, y - lift, z, color, sx, sy);
}

} // namespace

bool install()
{
    const Xbe *xbe = image_xbe();
    const XbeSection *s = xbe ? xbe->section_named(".zhpatch") : nullptr;
    if (!s || kLoad < s->vaddr || kPush + 10 > s->vaddr + s->raw_size) return false;
    uint8_t *load = reinterpret_cast<uint8_t *>(kLoad);
    const uint8_t load_was[5] = {0xB8, 0x10, 0x10, 0x35, 0x00};
    const uint8_t push_was[10] = {0x68, 0x90, 0x88, 0x54, 0x00, 0xFF, 0x75, 0x08, 0xFF, 0xD0};
    if (memcmp(load, load_was, 5) || memcmp(reinterpret_cast<const void *>(kPush), push_was, 10)) {
        logf("[subs] the Chinese patch's subtitle draw is not the expected one; subtitles stay over the game's pages");
        return false;
    }
    DWORD old;
    if (!VirtualProtect(load, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
    const uint32_t to = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(&line));
    memcpy(load + 1, &to, 4);
    FlushInstructionCache(GetCurrentProcess(), load, 5);
    VirtualProtect(load, 5, old, &old);
    logf("[subs] Chinese subtitles hide while one of the game's pages is up");
    return true;
}

bool current_frame(Frame &out)
{
    if (!g_cfg.sub_modern) return false;
    if (english::current_frame(out)) {
        if (hidden()) return false;
        if (!sm2pages::playing_film()) out.native_tut_top = tutorial_top();
        return true;
    }
    if (g_cap_frame != g_frame_count.load() || g_cap_lines.empty()) return false;
    out.lines = g_cap_lines;
    out.tutorial_voice=g_cap_tutorial_voice;
    out.native_tut_top = g_cap_tut_top;
    return true;
}

} // namespace sm2subs
