/* Chinese text support for Spider-Man 2 (Xbox, World build).
 *
 * Replaces the NGL text draw (0x350880) and text measure (0x350CA0) functions.
 * Encoding (tools/zh_encode.py):
 *   0x00-0xDC  original single-byte glyphs / control codes
 *   0x1F       invisible line-break opportunity (zero width, never drawn)
 *   E0-FF 80-FF  CJK glyph #((lead-0xE0)*128 + trail-0x80) in the I_CJK atlas
 * Latin glyphs are drawn exactly like the original (pass 1, font texture);
 * CJK glyphs are drawn in a second batch with the I_CJK texture (pass 2).
 *
 * Build: patch/build.bat (MSVC x86, no CRT). Installed by tools/xbe_patch.py.
 */
#include "game.h"

void *__cdecl memset(void *d, int c, unsigned int n);
void *__cdecl memcpy(void *d, const void *s, unsigned int n);
#pragma function(memset, memcpy)
void *__cdecl memset(void *d, int c, unsigned int n) { u8 *p = (u8 *)d; while (n--) *p++ = (u8)c; return d; }
void *__cdecl memcpy(void *d, const void *s, unsigned int n) { u8 *p = (u8 *)d; const u8 *q = (const u8 *)s; while (n--) *p++ = *q++; return d; }
int _fltused = 1;

/* ---- CJK atlas layout (must match tools/make_cjk_atlas.py) --------------- */
#define CJK_TEX    1024.0f
#define CJK_CELL   22.0f
#define CJK_COLS   46
#define CJK_LEAD   0xE0
#define CJK_TRAIL  0x80
#define ZH_BREAK   0x1F

/* CJK metrics relative to the font's cell height (tunable). */
float zh_k_box  = 1.16f;   /* drawn square size; the atlas cell holds a 19/22 em */
float zh_k_adv  = 1.02f;   /* pen advance */
float zh_k_yoff = -0.10f;  /* top of the square relative to the line top */

#define MAX_RUNS 512
typedef struct {
    float x, y, sx, sy;
    u32   color;
    const u8 *s;
    int   bytes;
    int   nlat, ncjk;
} Run;
static Run g_runs[MAX_RUNS];

static int is_cjk(const u8 *p) { return p[0] >= CJK_LEAD && p[1] >= CJK_TRAIL; }

/* original float->int conversion (_ftol: truncate toward zero) without the CRT */
static int ftoi(float f)
{
    int r; unsigned short cw, cw2;
    __asm {
        fnstcw cw
        mov    ax, cw
        or     ax, 0C00h
        mov    cw2, ax
        fldcw  cw2
        fld    f
        fistp  r
        fldcw  cw
    }
    return r;
}

static u32 parse_hex(const u8 **pp)
{
    const u8 *p = *pp; u32 v = 0;
    for (;;) {
        u8 c = *p;
        if (c >= '0' && c <= '9') v = v * 16 + (c - '0');
        else if (c >= 'a' && c <= 'f') v = v * 16 + (c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v = v * 16 + (c - 'A' + 10);
        else break;
        p++;
    }
    *pp = p;
    return v;
}

static float parse_float(const u8 **pp)
{
    const u8 *p = *pp; float v = 0.0f, scale = 1.0f; int neg = 0;
    while (*p == ' ') p++;
    if (*p == '-') { neg = 1; p++; } else if (*p == '+') p++;
    while (*p >= '0' && *p <= '9') v = v * 10.0f + (float)(*p++ - '0');
    if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') { scale *= 0.1f; v += (float)(*p++ - '0') * scale; }
    }
    *pp = p;
    return neg ? -v : v;
}

static Glyph *glyph_of(Font *f, u32 c)
{
    int i = (int)c - f->first;
    if (i < 0 || i >= f->num) return 0;
    return &f->glyphs[i];
}

static float space_w(Font *f)
{
    Glyph *g = glyph_of(f, 32);
    return g ? (float)g->cellw : 0.0f;
}

/* ---- I_CJK texture ------------------------------------------------------ */
/* The atlas is a texture resource of the language pack (partition 2). Textures of a pack are made by sub_2231F0
 * into its own texture table (entry +36 becomes the NGL texture) and are not in the global dictionary, whose find
 * returns the default texture dword_50BCD8 for unknown names (that drew every glyph with a 64x64 placeholder, seen
 * in the PC port). So: the dictionary first, then the language pack's texture table; an entry still holding the raw
 * DDS is turned into a texture with sub_354530, as sub_2231F0 does. */
typedef void *(__cdecl *pfn_tex_from_dds)(void *key32, int kind, void *dds, int size);
#define g_tex_from_dds ((pfn_tex_from_dds)0x354530)
#define g_partitions   G_VAR(u8 *, 0x4F6F28)          /* +4: partition array (sub_230540) */
#define g_tex_default  G_VAR(void *, 0x50BCD8)

static int name_is_cjk(const u8 *s)
{
    static const char want[] = "i_cjk";
    int i;
    for (i = 0; i < 6; i++) {
        u8 c = s[i];
        if (c >= 'A' && c <= 'Z') c += 32;
        if (c != (u8)want[i]) return 0;
    }
    return 1;
}

static void *cjk_from_pack(void)
{
    u8 *parts, *part, **packs, *pack, *desc, *tab;
    u32 n, i;
    if (!g_partitions) return 0;
    parts = *(u8 **)(g_partitions + 4);
    part = parts ? *(u8 **)(parts + 4 * 2) : 0;                  /* the language pack's partition */
    packs = part ? *(u8 ***)(part + 8) : 0;
    pack = packs ? packs[0] : 0;
    desc = pack ? *(u8 **)(pack + 0x38) : 0;                     /* the pack's array descriptors (file +0x40) */
    if (!desc) return 0;
    tab = *(u8 **)(desc + 16);                                   /* array 2: the texture table, 40-byte entries */
    n = *(u16 *)(desc + 20);
    for (i = 0; tab && i < n; i++) {
        u8 *e = tab + 40 * i;
        void *p = *(void **)(e + 36);
        if (!name_is_cjk(e + 4) || !p) continue;
        if (*(u32 *)p == 0x20534444u) {                          /* 'DDS ': not made into a texture yet */
            void *t = g_tex_from_dds(e, 1, p, (int)(*(u32 *)(e + 32) >> 8));
            if (!t) return 0;
            *(void **)(e + 36) = t;
            p = t;
        }
        return p;
    }
    return 0;
}

static void *cjk_texture(void)
{
    NameKey k;
    void *dict = g_tex_dict, *t = 0;
    if (dict) {
        g_key_make(&k, 0, "i_cjk");
        t = ((pfn_dict_find)(*(u32 **)dict)[2])(dict, 0, &k);
    }
    if (!t || t == g_tex_default) t = cjk_from_pack();
    return t;
}

/* ---- layout (same rules as 0x350520, plus CJK and 0x1F) ------------------- */
static int layout(Font *f, u32 color, float x, float y, float sx, float sy, const u8 *s,
                  int *nruns, int *nlat_total, int *ncjk_total)
{
    float x0 = x, maxsy = sy, sp = space_w(f), ch = (float)f->cellh;
    int n = 0, tl = 0, tc = 0;
    *nruns = 0; *nlat_total = 0; *ncjk_total = 0;
    while (*s) {
        /* control codes before a run */
        for (;;) {
            u8 c = *s;
            if (c == 1) { s += 2; { u32 v = parse_hex(&s); color = (v >> 8) | (v << 24); } s++; continue; }
            if (c == 2) { s += 2; sx = parse_float(&s); s++; sy = sx; if (sy > maxsy) maxsy = sy; continue; }
            if (c == 3) { s += 2; sx = parse_float(&s); s++; sy = parse_float(&s); s++; if (sy > maxsy) maxsy = sy; continue; }
            if (c == 9) { x += sp * sx * 4.0f; s++; continue; }
            if (c == 10) { x = x0; y += ch * maxsy; maxsy = sy; s++; continue; }
            if (c == 32) { x += sp * sx; s++; continue; }
            if (c == ZH_BREAK) { s++; continue; }
            break;
        }
        if (!*s) break;
        if (n >= MAX_RUNS) break;
        {
            Run *r = &g_runs[n];
            const u8 *p = s;
            int nl = 0, nc = 0;
            r->x = x; r->y = y; r->sx = sx; r->sy = sy; r->color = color; r->s = s;
            for (;;) {
                u8 c = *p;
                if (c == 0 || c == 1 || c == 2 || c == 3 || c == 9 || c == 10 || c == 32) break;
                if (nl + nc >= 84) break;               /* push-buffer method count limit */
                if (c == ZH_BREAK) { p++; continue; }
                if (c >= CJK_LEAD) {
                    if (p[1] >= CJK_TRAIL) { nc++; x += ch * zh_k_adv * sx; p += 2; }
                    else p++;                         /* broken pair: skip */
                    continue;
                }
                {
                    Glyph *g = glyph_of(f, c);
                    if (g) { nl++; x += (float)g->cellw * sx; }
                    p++;
                }
            }
            r->bytes = (int)(p - s);
            r->nlat = nl; r->ncjk = nc;
            tl += nl; tc += nc;
            s = p;
            if (r->bytes) n++;
        }
    }
    *nruns = n; *nlat_total = tl; *ncjk_total = tc;
    return n;
}

static u32 *quad(u32 *pb, float x0, float y0, float x1, float y1, float z, u32 col,
                 float u0, float v0, float u1, float v1)
{
    float *v = (float *)pb;
    v[0] = x0;  v[1] = y0;  v[2] = z;  pb[3] = col;  v[4] = u0;  v[5] = v0;
    v[6] = x1;  v[7] = y0;  v[8] = z;  pb[9] = col;  v[10] = u1; v[11] = v0;
    v[12] = x1; v[13] = y1; v[14] = z; pb[15] = col; v[16] = u1; v[17] = v1;
    v[18] = x0; v[19] = y1; v[20] = z; pb[21] = col; v[22] = u0; v[23] = v1;
    return pb + 24;
}

/* emit one pass; cjk = 0 Latin glyphs from the font, 1 CJK glyphs from the atlas */
static void emit_pass(Font *f, int nruns, int total, float z, int cjk)
{
    int i, used = 0;
    float ch = (float)f->cellh;
    u32 *pb;
    for (i = 0; i < nruns; i++) if (cjk ? g_runs[i].ncjk : g_runs[i].nlat) used++;
    if (!total) return;
    g_dword_50C758 = 0; g_dword_50C75C = 0; g_dword_50C760 = 0;
    g_sub_3C2350(0, 0, 0);
    pb = g_pb_begin((u32)(24 * total + used + 5));
    pb[0] = 0x417FC; pb[1] = 8; pb += 2;                    /* BEGIN QUADS */
    for (i = 0; i < nruns; i++) {
        Run *r = &g_runs[i];
        int cnt = cjk ? r->ncjk : r->nlat;
        const u8 *p = r->s, *e = r->s + r->bytes;
        float pen = r->x;
        if (!cnt) continue;
        *pb++ = ((u32)(24 * cnt) << 18) + 0x40001818;       /* inline array */
        while (p < e) {
            u8 c = *p;
            if (c == ZH_BREAK) { p++; continue; }
            if (c >= CJK_LEAD) {
                if (p + 1 < e && p[1] >= CJK_TRAIL) {
                    float adv = ch * zh_k_adv * r->sx;
                    if (cjk) {
                        int idx = (c - CJK_LEAD) * 128 + (p[1] - CJK_TRAIL);
                        float box_w = ch * zh_k_box * r->sx, box_h = ch * zh_k_box * r->sy;
                        float x0 = pen + (adv - box_w) * 0.5f;
                        float y0 = r->y + ch * zh_k_yoff * r->sy;
                        float u0 = (float)(idx % CJK_COLS) * (CJK_CELL / CJK_TEX);
                        float v0 = (float)(idx / CJK_COLS) * (CJK_CELL / CJK_TEX);
                        pb = quad(pb, x0, y0, x0 + box_w, y0 + box_h, z, r->color,
                                  u0, v0, u0 + CJK_CELL / CJK_TEX, v0 + CJK_CELL / CJK_TEX);
                    }
                    pen += adv;
                    p += 2;
                } else p++;
                continue;
            }
            {
                Glyph *g = glyph_of(f, c);
                if (g) {
                    if (!cjk) {
                        GlyphUV *uv = &f->uv[c - f->first];
                        float x0 = (float)g->gx * r->sx + pen;
                        float y0 = (float)g->gy * r->sy + r->y;
                        pb = quad(pb, x0, y0, x0 + (float)g->gw * r->sx, y0 + (float)g->gh * r->sy, z, r->color,
                                  uv->u0, uv->v0, uv->u1, uv->v1);
                    }
                    pen += (float)g->cellw * r->sx;
                }
                p++;
            }
        }
    }
    pb[0] = 0x417FC; pb[1] = 0; pb += 2;                    /* END */
    g_pb_end(pb);
}

/* replacement for 0x350880 (thiscall, this = text object, no stack args) */
void *__fastcall zh_draw(TextObj *t, u32 edx_unused)
{
    Font *f;
    u32 flags;
    float x, y, z;
    int nruns, nlat, ncjk;
    if (!t->str) return 0;
    f = t->font;
    flags = f->flags;
    if (!f->tex) return 0;
    if (g_dword_50EE28) { g_sub_3BF200(0); g_dword_50EE28 = 0; }
    g_state_reset(1); g_state_reset(2); g_state_reset(3);
    g_sub_355CE0(g_obj_50ED80, 0, f->f8, f->f9, 0x80);
    g_sub_240AD0(0, (flags & 0x40) ? 3 : 1);
    g_sub_240B10(0, (flags & 0x80) ? 3 : 1);
    g_set_texture(0, f->tex, flags, 3);
    g_sub_3549B0(ADDR_50C7B0);
    g_sub_354990(ADDR_50C7F4);
    x = t->x; y = t->y;
    z = g_depth_z(t->depth, g_dword_50BDF0);
    {
        u8 *st = g_dword_50C2B8;
        u8 *dev = *(u8 **)(g_dword_50BDF0 + 0x128);
        if (st[0x34] && (dev[0x1C] & 8)) { x *= *(float *)(st + 0x38); y *= *(float *)(st + 0x3C); }
    }
    layout(f, t->color, x, y, t->sx, t->sy, t->str, &nruns, &nlat, &ncjk);
    emit_pass(f, nruns, nlat, z, 0);
    if (ncjk) {
        void *tex = cjk_texture();
        if (tex) {
            g_set_texture(0, tex, flags, 3);
            emit_pass(f, nruns, ncjk, z, 1);
        }
    }
    return 0;
}

/* replacement for 0x350CA0 (cdecl) */
void __cdecl zh_measure(Font *f, const u8 *s, int *out_w, int *out_h, float sx, float sy, char no_overhang)
{
    float line = 0.0f, prev = 0.0f, maxw = 0.0f, total_h = 0.0f, maxsy = sy, ch = (float)f->cellh;
    u32 last = 0;               /* last Latin glyph (for the overhang correction) */
    Glyph *g;
    if (*s) {
        for (;;) {
            u8 c = *s++;
            switch (c) {
            case 1: s++; parse_hex(&s); s++; break;
            case 2: s++; sx = parse_float(&s); s++; sy = sx; if (sx > maxsy) maxsy = sx; break;
            case 3: s++; sx = parse_float(&s); s++; sy = parse_float(&s); s++; if (sy > maxsy) maxsy = sy; break;
            case 9: last = 32; line += space_w(f) * sx * 4.0f; break;
            case 10:
                if (last && (g = glyph_of(f, last)) != 0)
                    prev += (float)(g->gw + g->gx - g->cellw) * sx;
                if (prev > maxw) maxw = prev;
                total_h += ch * maxsy;
                line = 0.0f; maxsy = sy; last = 0;
                break;
            case ZH_BREAK: break;
            default:
                if (c >= CJK_LEAD && *s >= CJK_TRAIL) { s++; line += ch * zh_k_adv * sx; last = 0; break; }
                if ((g = glyph_of(f, c)) != 0) { line += (float)g->cellw * sx; last = c; }
                break;
            }
            if (*s == 0) break;
            prev = line;
        }
        if (last && !no_overhang && (g = glyph_of(f, last)) != 0)
            line += (float)(g->gw + g->gx - g->cellw) * sx;
        prev = line;
    }
    if (out_w) *out_w = ftoi(prev > maxw ? prev : maxw);
    if (out_h) *out_h = ftoi(ch * maxsy + total_h);
}

/* District names. The XBE has its own English copy (pointer table 0x4B1978 in .data, 29 entries), read by the
 * "entering district" banner (sub_1E3FD0) and the city map labels (sub_1FC8A0); the global text copy (#625-652)
 * is not used there. tools/xbe_patch.py appends DISTRICT_N string VAs (0 = keep English) and sets this pointer. */
#define DISTRICT_TAB 0x4B1978
#define DISTRICT_N   29
const u32 *zh_district_tab = 0;

/* language: called instead of lang_select at its first call site (0x28E203) */
char __cdecl zh_lang_select(void)
{
    char r = g_lang_select();
    int l = g_XGetLanguage();
    int i;
    /* Xbox dashboard: 2 Japanese, 7 Korean, 8 Traditional Chinese -> Chinese (slot 1) */
    if (l == 2 || l == 7 || l == 8)
        g_lang_index = 1;
    if (g_lang_index == 1 && zh_district_tab)
        for (i = 0; i < DISTRICT_N; i++)
            if (zh_district_tab[i])
                ((u32 *)DISTRICT_TAB)[i] = zh_district_tab[i];
    return r;
}

/* the linker needs an entry point; never called */
void __cdecl zh_entry(void) { }
