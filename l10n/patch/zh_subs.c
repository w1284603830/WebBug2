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
#include "game.h"

typedef int         (__cdecl *pfn_nsl_find)(u32 table, int id);
typedef const char *(__cdecl *pfn_nsl_name)(int source);
typedef int         (__cdecl *pfn_nsl_status)(int id);
typedef int         (__cdecl *pfn_add_string)(Font *, const u8 *, float x, float y, float depth, u32 color, float sx, float sy);
typedef int         (__cdecl *pfn_list_send)(void);

#define g_nsl_find     ((pfn_nsl_find)   0x38EA80)
#define NSL_TABLE      0x517B00
#define g_nsl_slots    G_VAR(u8 *, 0x517B2C)
#define g_nsl_name     ((pfn_nsl_name)   0x387760)
#define g_nsl_status   ((pfn_nsl_status) 0x3888F0)
#define g_add_string   ((pfn_add_string) 0x351010)
#define g_list_send    ((pfn_list_send)  0x34EE80)
#define g_font_table   ((Font **)        0x4F6AC4)
#define g_tick_sec     G_VAR(float, 0x50C2BC)

void __cdecl zh_measure(Font *f, const u8 *s, int *out_w, int *out_h, float sx, float sy, char no_overhang);

/* ---- data ---------------------------------------------------------------- */
typedef struct { u32 magic, n, ent_off, cue_off, pool_off; } SubHdr;
typedef struct { u32 hash, name_off; u16 first, count; u8 kind, pad[3]; } SubEnt;
typedef struct { float start, end; u32 text_off; } SubCue;

const u8 *zh_subs_blob = 0;            /* patched by tools/xbe_patch.py */

float zh_sub_scale  = 1.15f;
float zh_sub_bottom = 438.0f;          /* bottom of the last line (640x480 screen) */
float zh_sub_gap    = 4.0f;            /* extra space between lines */
float zh_sub_tail   = 0.4f;            /* keep a cutscene line this long after the sound stops */

typedef struct {
    int    active;
    int    id;
    int    started;
    int    ended;
    int    stop_req;
    float  t;
    const SubEnt *e;
} SubSlot;
static SubSlot g_scene, g_voice;
static u32 g_last_lo, g_last_hi;
static u8  g_line[512];

static u32 fnv_upper(const char *s)
{
    u32 h = 0x811C9DC5u;
    for (; *s; s++) {
        u8 c = (u8)*s;
        if (c >= 'a' && c <= 'z') c -= 32;
        h = (h ^ c) * 0x01000193u;
    }
    return h;
}

static int name_eq(const char *a, const char *b)
{
    for (;; a++, b++) {
        u8 x = (u8)*a, y = (u8)*b;
        if (x >= 'a' && x <= 'z') x -= 32;
        if (y >= 'a' && y <= 'z') y -= 32;
        if (x != y) return 0;
        if (!x) return 1;
    }
}

static const SubEnt *lookup(const char *name)
{
    const SubHdr *h = (const SubHdr *)zh_subs_blob;
    const SubEnt *ents;
    u32 key;
    int lo, hi;
    if (!h || h->magic != 0x3142535Au /* 'ZSB1' */) return 0;
    ents = (const SubEnt *)(zh_subs_blob + h->ent_off);
    key = fnv_upper(name);
    lo = 0; hi = (int)h->n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        if (ents[mid].hash == key)
            return name_eq((const char *)zh_subs_blob + h->pool_off + ents[mid].name_off, name) ? &ents[mid] : 0;
        if (ents[mid].hash < key) lo = mid + 1; else hi = mid - 1;
    }
    return 0;
}

static void sub_start(int id, u8 *slot)
{
    const char *name;
    const SubEnt *e;
    SubSlot *s;
    if (g_lang_index != 1 || !zh_subs_blob) return;
    name = g_nsl_name(*(int *)(slot + 200));
    if (!name) return;
    e = lookup(name);
    if (!e) return;
    s = e->kind == 0 ? &g_scene : &g_voice;
    s->active = 1; s->id = id; s->started = 0; s->ended = 0; s->stop_req = 0; s->e = e;
    s->t = (slot[215] & 1) ? (float)(*(int *)(slot + 228)) * 0.001f : 0.0f;   /* start offset (ms) */
}

/* replacement for 0x3884A0 */
int __cdecl zh_nsl_play(int id)
{
    int i = g_nsl_find(NSL_TABLE, id);
    u8 *slot;
    if (i == -1) return -1;
    slot = g_nsl_slots + 248 * i;
    if (!slot) return 0;
    slot[214] |= 1;
    sub_start(id, slot);
    return (int)slot;
}

/* replacement for 0x3884E0 */
int __cdecl zh_nsl_stop(int id)
{
    int i = g_nsl_find(NSL_TABLE, id);
    u8 *slot;
    if (i == -1) return -1;
    slot = g_nsl_slots + 248 * i;
    if (!slot) return 0;
    slot[214] |= 3;
    if (g_scene.active && g_scene.id == id) g_scene.stop_req = 1;   /* the slot decides (see the top of this file) */
    if (g_voice.active && g_voice.id == id) g_voice.ended = 1;      /* voice line: let it finish reading */
    return (int)slot;
}

/* The game's QueryPerformanceCounter (XAPI, 0x390ACC): rdtsc on the Xbox (733.33 MHz, matching flt_50C2BC = 1/QPF);
 * the PC port replaces it with a 733.33 MHz clock. A bare rdtsc here would run 4-5x too fast on a PC. */
typedef int (__stdcall *pfn_qpc)(u32 *li);
#define g_qpc ((pfn_qpc)0x390ACC)

static float frame_dt(void)
{
    u32 lo, hi, li[2];
    float dt;
    g_qpc(li);
    lo = li[0];
    hi = li[1];
    if (!g_last_lo && !g_last_hi) dt = 0.0f;
    else {
        u32 dlo = lo - g_last_lo;          /* at most a few seconds: 32 bits are enough */
        float k = g_tick_sec > 0.0f ? g_tick_sec : (1.0f / 733333333.0f);
        dt = (float)(int)(dlo >> 4) * 16.0f * k;   /* signed int -> fild, no CRT helper */
    }
    g_last_lo = lo; g_last_hi = hi;
    if (dt < 0.0f || dt > 0.25f) dt = 0.0f;   /* loading screens, debugger stops */
    return dt;
}

u32 zh_dbg_nsl;   /* tests: the scene slot's status | state << 8 | flags << 16 | flags2 << 24, written on change */

static void advance_scene(SubSlot *s, float dt)
{
    int i = g_nsl_find(NSL_TABLE, s->id);
    u8 *slot;
    u32 dbg;
    if (i == -1) {                       /* freed: finished, or stopped (a skipped cutscene) */
        if (!s->ended) { s->ended = 1; s->t = s->t > 0.0f ? s->t : 0.0f; }
        s->active = 0;
        return;
    }
    slot = g_nsl_slots + 248 * i;
    dbg = (u32)g_nsl_status(s->id) | (u32)slot[212] << 8 | (u32)slot[214] << 16 | (u32)slot[215] << 24;
    if (dbg != zh_dbg_nsl) zh_dbg_nsl = dbg;
    if (slot[212] == 5 || (slot[215] & 2)) return;                /* paused */
    if (slot[212] == 3 || slot[212] == 4) { s->started = 1; s->t += dt; return; }
    if (s->started) s->t += dt;                                   /* between states: keep time */
}

static void advance(SubSlot *s, float dt)
{
    int st;
    if (!s->active) return;
    if (s->e->kind == 0) { advance_scene(s, dt); return; }
    st = g_nsl_status(s->id);
    if (!s->ended) {
        if (st == 3) { s->started = 1; s->t += dt; return; }
        if (st == 5 || ((st == 1 || st == 2) && !s->started)) return;   /* paused or still buffering */
        s->ended = 1;                                                   /* finished, stopped or invalid */
    }
    s->t += dt;
}

static const SubCue *current(SubSlot *s)
{
    const SubHdr *h = (const SubHdr *)zh_subs_blob;
    const SubCue *c = (const SubCue *)(zh_subs_blob + h->cue_off) + s->e->first;
    float last_end = c[s->e->count - 1].end + (s->e->kind == 0 ? zh_sub_tail : 0.0f);
    int i;
    if (s->t >= last_end) { s->active = 0; return 0; }
    if (s->ended && s->e->kind == 0 && s->t < c[0].start) { s->active = 0; return 0; }
    for (i = 0; i < s->e->count; i++)
        if (s->t >= c[i].start && s->t < c[i].end + (i == s->e->count - 1 ? zh_sub_tail : 0.0f))
            return &c[i];
    return 0;
}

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
