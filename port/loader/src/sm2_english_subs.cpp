// Optional captions for the original World game. No patched XBE or Chinese font
// is required. The Xbox patch and PC use the same sound lookup and playback clock.
#include "sm2_subtitles.h"
#include "common.h"
#include "image.h"
#include "xbe.h"
#include "../launcher/gamesetup.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <vector>

namespace sm2subs::english {
namespace {

#define SM2_PC_ENGLISH
#include "../../../l10n/patch/subs_clock.h"
#undef SM2_PC_ENGLISH

std::vector<uint8_t> table;
const SubCue *visible;
Frame cached;

bool valid_table()
{
    if (table.size() < sizeof(SubHdr)) return false;
    const auto &h = *reinterpret_cast<const SubHdr *>(table.data());
    if (h.magic != 0x3142535A || !h.n || h.n > 65535 || h.ent_off != sizeof h ||
        h.cue_off != h.ent_off + h.n * sizeof(SubEnt) || h.pool_off <= h.cue_off ||
        h.pool_off >= table.size() || (h.pool_off - h.cue_off) % sizeof(SubCue)) return false;
    const auto *entries = reinterpret_cast<const SubEnt *>(table.data() + h.ent_off);
    const auto *cues = reinterpret_cast<const SubCue *>(table.data() + h.cue_off);
    const size_t count = (h.pool_off - h.cue_off) / sizeof(SubCue);
    const char *pool = reinterpret_cast<const char *>(table.data() + h.pool_off);
    const size_t bytes = table.size() - h.pool_off;
    auto string_ok = [&](uint32_t offset, size_t limit) {
        if (offset >= bytes || !pool[offset]) return false;
        const char *text = pool + offset;
        const auto *end = static_cast<const char *>(memchr(text, 0, std::min(bytes - offset, limit + 1)));
        return end && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, int(end - text), nullptr, 0) > 0;
    };
    if (count > 65535) return false;
    std::vector<bool> used(count);
    for (uint32_t i = 0; i < h.n; ++i) {
        const SubEnt &e = entries[i];
        if ((i && entries[i-1].hash >= e.hash) || !string_ok(e.name_off, 64) ||
            fnv_upper(pool + e.name_off) != e.hash || e.kind > 1 || !e.count || size_t(e.first) + e.count > count)
            return false;
        float last = 0;
        for (size_t j = e.first; j < size_t(e.first) + e.count; ++j) {
            const auto &c = cues[j];
            if (used[j] || !(last <= c.start && c.start < c.end && c.end <= 86400) || !string_ok(c.text_off, 512))
                return false;
            last = c.end;
            used[j] = true;
        }
    }
    return std::find(used.begin(), used.end(), false) == used.end();
}

void jump(uint8_t *site, int (__cdecl *fn)(int))
{
    site[0] = 0xE9;
    const auto rel = reinterpret_cast<uintptr_t>(fn) - reinterpret_cast<uintptr_t>(site + 5);
    memcpy(site + 1, &rel, sizeof rel);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
}

} // namespace

bool install()
{
    if (!g_cfg.sub_modern || !g_cfg.known_build || image_xbe()->section_named(".zhpatch")) return false;
    setup::Progress pr;
    std::wstring err;
    if (!setup::ensure_english_captions(g_cfg.port_dir, g_cfg.game_dir, pr, err))
        logf("[subs] English caption setup failed: %s", narrow(err).c_str());
    std::ifstream in(g_cfg.port_dir + L"\\lang\\en\\SUBS_EN.bin", std::ios::binary | std::ios::ate);
    if (!in) {
        logf("[subs] optional lang/en/SUBS_EN.bin missing; English game without captions");
        return false;
    }
    const std::streamoff size = in.tellg();
    if (size > 0 && size <= 4 * 1024 * 1024) table.resize(static_cast<size_t>(size));
    if (table.empty() || !in.seekg(0).read(reinterpret_cast<char *>(table.data()), table.size()) || !valid_table()) {
        table.clear();
        logf("[subs] invalid English subtitle table; captions disabled");
        return false;
    }
    // As in l10n/tools/xbe_patch.py, check both original entries before changing either.
    auto *play = reinterpret_cast<uint8_t *>(0x3884A0);
    auto *stop = reinterpret_cast<uint8_t *>(0x3884E0);
    constexpr uint8_t expected[] = {0x8B, 0x44, 0x24, 0x04, 0x50, 0x68, 0x00};
    if (memcmp(play, expected, sizeof expected) || memcmp(stop, expected, sizeof expected)) {
        logf("[subs] unexpected World sound entry; captions disabled");
        return false;
    }
    zh_subs_blob = table.data();
    jump(play, zh_nsl_play);
    jump(stop, zh_nsl_stop);
    const auto &h = *reinterpret_cast<const SubHdr *>(zh_subs_blob);
    logf("[subs] English captions: %u sounds, %zu cues", h.n, (h.pool_off - h.cue_off) / sizeof(SubCue));
    return true;
}

// Advance even when a menu currently hides the overlay. The game uses the same
// NSL slots for cinematics and live scenes. A scene wins over an overlapping voice.
void tick()
{
    if (!zh_subs_blob) return;
    const float dt = frame_dt();
    advance(&g_scene, dt);
    advance(&g_voice, dt);
    const SubCue *scene = g_scene.active ? current(&g_scene) : nullptr;
    const SubCue *voice = g_voice.active ? current(&g_voice) : nullptr;
    const SubCue *cue = scene ? scene : voice;
    if (cue == visible) return;
    visible = cue;
    cached.lines.clear();
    if (!cue) return;
    const auto &slot = scene ? g_scene : g_voice;
    const auto *h = reinterpret_cast<const SubHdr *>(zh_subs_blob);
    const char *pool = reinterpret_cast<const char *>(zh_subs_blob + h->pool_off);
    const char *name = pool + slot.e->name_off;
    cached.english = true;
    cached.tutorial_voice = !scene && !strncmp(name, "NATUT", 5);
    cached.lines.push_back(widen(pool + cue->text_off));
    if (g_cfg.background)
        logf("[subs-en] frame=%u sound=%s t=%.3f cue=%.3f..%.3f", g_frame_count.load(), name, slot.t, cue->start, cue->end);
}

bool current_frame(Frame &out)
{
    if (!visible) return false;
    out = cached;
    return true;
}

} // namespace sm2subs::english
