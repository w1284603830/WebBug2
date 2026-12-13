/* Chinese subtitles for Spider-Man 2 (Xbox, World build).
 *
 *  - 0x3884A0 (nslPlaySound) and 0x3884E0 (nslStopSound) are replaced by zh_nsl_play / zh_nsl_stop:
 *    same behaviour as the original, plus: look up the sound name in the subtitle table.
 *  - the 9 calls of 0x34EE80 (nglListSend) go through zh_list_send, which advances the subtitle
 *    clock and adds the current lines to the render list with nglListAddString (0x351010).
 *  - voice lines: the clock only runs while NSL reports the sound as playing (status 3); paused sounds freeze it.
 *  - cutscene streams: the clock follows the slot's own state (byte 212: 2 buffering, 3 playing, 4 stopping,
 *    5 paused) and the line ends when the slot is freed. A stop request does not end it by itself: a cutscene command
 *    (sub_2F7750) requests a stop 0.1 s after starting FLYTHROUGH, while the stream is still buffering, and the
 *    stream then plays to the end (heard in a recording of the PC port, 2026-12-02).
 * Data: tools/subs_pack.py -> SUBS_ZH.bin, appended to the .zhpatch section; zh_subs_blob points to it.
 */
#include "subs_clock.h"

static void draw_cue(const SubCue *c)
{
    const u8 *p = zh_subs_blob + ((const SubHdr *)zh_subs_blob)->pool_off + c->text_off;
    Font *f = g_font_table[1] ? g_font_table[1] : g_font_table[0];
    int nlines = 1, k = 0;
    const u8 *q;
    float line_h, y;
    if (!f || !f->tex) return;
    for (q = p; *q; q++) if (*q == '\n') nlines++;
    line_h = (float)f->cellh * 1.16f * zh_sub_scale + zh_sub_gap;
    y = zh_sub_bottom - (float)nlines * line_h + zh_sub_gap;
    while (*p) {
        int n = 0, w = 0, h = 0;
        while (p[n] && p[n] != '\n' && n < (int)sizeof(g_line) - 1) { g_line[n] = p[n]; n++; }
        g_line[n] = 0;
        zh_measure(f, g_line, &w, &h, zh_sub_scale, zh_sub_scale, 0);
        g_add_string(f, g_line, (640.0f - (float)w) * 0.5f, y + (float)k * line_h, 0.2f, 0xFFFFFFFFu,
                     zh_sub_scale, zh_sub_scale);
        p += n;
        if (*p == '\n') p++;
        k++;
    }
}

/* called instead of nglListSend (0x34EE80) at its 9 call sites */
int __cdecl zh_list_send(void)
{
    float dt = frame_dt();
    if (zh_subs_blob && (g_scene.active || g_voice.active)) {
        const SubCue *c = 0;
        advance(&g_scene, dt);
        advance(&g_voice, dt);
        if (g_scene.active) c = current(&g_scene);
        if (g_voice.active) {
            const SubCue *v = current(&g_voice);
            if (!c) c = v;
        }
        if (c) draw_cue(c);
    }
    return g_list_send();
}

/* ---- Chinese edition credit lines (boot legal screen + title screen) ----- */
/* Strings are CJK-encoded by tools/xbe_patch.py and appended to .zhpatch.
 * Hooked at all 10 call sites of nglListAddString (0x351010) so each credit line
 * appears and disappears on the exact same frames as its anchor text (important on
 * the boot legal screen, where the first legal frame stays frozen during loading). */
const u8 *zh_credit_title = 0;         /* patched by tools/xbe_patch.py */
const u8 *zh_credit_legal = 0;         /* patched by tools/xbe_patch.py */

float zh_title_credit_y     = 436.0f;  /* below "PRESS START" (ink y~409..431), bottom <= 450 */
float zh_title_credit_scale = 0.80f;   /* i_neue cellh=16 -> ~13 px CJK ink height */
u32   zh_title_credit_color = 0xFFD0D0D0u; /* fixed light gray (does not pulse) */

float zh_legal_credit_y     = 379.0f;  /* centered between bottom Columbia & Marvel logos */
float zh_legal_credit_scale = 0.75f;   /* nglSysFont cellh=20 -> ~15 px CJK ink height */

static int str_eq(const u8 *a, const u8 *b)
{
    if (!a || !b) return 0;
    for (;; a++, b++) {
        if (*a != *b) return 0;
        if (!*a) return 1;
    }
}

static const u8 *global_str(int idx)
{
    u8 *gg = g_game_globals;
    u32 *tab;
    if (!gg) return 0;
    tab = *(u32 **)(gg + 0xE8);
    if (!tab || tab[0] < 0x10000u || idx < 0 || (u32)idx >= tab[1]) return 0;
    return ((const u8 **)tab[0])[idx];
}

/* called instead of nglListAddString (0x351010) at its 10 call sites */
int __cdecl zh_add_string(Font *f, const u8 *s, float x, float y, float depth, u32 color, float sx, float sy)
{
    int r = g_add_string(f, s, x, y, depth, color, sx, sy);
    if (g_lang_index != 1 || !s || (color >> 24) == 0)
        return r;
    if (zh_credit_title && str_eq(s, global_str(13))) {
        Font *cf = g_font_table[1];
        if (!cf || !cf->tex) cf = f;
        if (cf && cf->tex) {
            int w = 0, h = 0;
            float sc = zh_title_credit_scale;
            if (cf != g_font_table[1] && cf->cellh > 0)
                sc = zh_title_credit_scale * 16.0f / (float)cf->cellh;
            zh_measure(cf, zh_credit_title, &w, &h, sc, sc, 0);
            g_add_string(cf, zh_credit_title, (640.0f - (float)w) * 0.5f, zh_title_credit_y,
                         depth, zh_title_credit_color, sc, sc);
        }
    } else if (zh_credit_legal && str_eq(s, (const u8 *)"names are the properties of their respective owners.")) {
        if (f && f->tex) {
            int w = 0, h = 0;
            float sc = zh_legal_credit_scale;
            zh_measure(f, zh_credit_legal, &w, &h, sc, sc, 0);
            g_add_string(f, zh_credit_legal, (640.0f - (float)w) * 0.5f, zh_legal_credit_y,
                         depth, color, sc, sc);
        }
    }
    return r;
}
