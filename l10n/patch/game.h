/* Spider-Man 2 (Xbox, World build, XBE sha1 853bcb25...) addresses used by the Chinese patch.
 * Every address comes from notes/xbe_text_engine.md / notes/xbe_world_addrmap.json.
 * Calling conventions were checked in the disassembly (who cleans the stack).
 * thiscall callees are declared __fastcall with an unused edx argument.
 */
#ifndef GAME_H
#define GAME_H

typedef unsigned char  u8;
typedef unsigned short u16;
typedef unsigned int   u32;

#define G_VAR(type, addr)  (*(type *)(addr))

/* ---- font / text objects ---------------------------------------------- */
typedef struct { int x, y, gw, gh, gx, gy, cellw; } Glyph;            /* 28 bytes */
typedef struct { float u0, v0, u1, v1; } GlyphUV;                     /* 16 bytes */
typedef struct {
    void   *tex;        /* [0]  */
    Glyph  *glyphs;     /* [1]  */
    int     version;    /* [2]  */
    int     cellh;      /* [3]  */
    int     ascent;     /* [4]  */
    int     first;      /* [5]  */
    int     num;        /* [6]  */
    u32     flags;      /* [7]  */
    u32     f8, f9;     /* [8] [9] -> sub_355CE0 */
    GlyphUV *uv;        /* [10] */
} Font;
typedef struct {
    void   *vtbl;       /* [0] */
    u32     f1;         /* [1] */
    const u8 *str;      /* [2] */
    Font   *font;       /* [3] */
    float   x, y;       /* [4] [5] */
    u32     depth;      /* [6] */
    float   sx, sy;     /* [7] [8] */
    u32     color;      /* [9] */
} TextObj;

/* ---- NGL render state (World VA) --------------------------------------- */
typedef void  (__stdcall  *pfn_std1)(u32);
typedef void  (__cdecl    *pfn_cd1)(u32);
typedef void  (__cdecl    *pfn_cd2)(u32, u32);
typedef void  (__cdecl    *pfn_cd4)(u32, void *, u32, u32);
typedef void  (__fastcall *pfn_this3)(void *, u32, u32, u32, u32);
typedef float (__cdecl    *pfn_depth)(u32, u32);
typedef void  (__stdcall  *pfn_std3)(u32, u32, u32);
typedef u32 * (__stdcall  *pfn_pb_begin)(u32);
typedef void  (__stdcall  *pfn_pb_end)(u32 *);

#define g_sub_3BF200   ((pfn_std1)  0x3BF200)
#define g_dword_50EE28 G_VAR(u32, 0x50EE28)
#define g_state_reset  ((pfn_cd1)   0x353710)
#define g_sub_355CE0   ((pfn_this3) 0x355CE0)   /* ecx = 0x50ED80 */
#define g_obj_50ED80   ((void *)    0x50ED80)
#define g_sub_240AD0   ((pfn_cd2)   0x240AD0)
#define g_sub_240B10   ((pfn_cd2)   0x240B10)
#define g_set_texture  ((pfn_cd4)   0x3537F0)   /* (stage, tex, flags, 3) */
#define g_sub_3549B0   ((pfn_cd1)   0x3549B0)
#define g_sub_354990   ((pfn_cd1)   0x354990)
#define g_depth_z      ((pfn_depth) 0x34CE50)
#define g_dword_50BDF0 G_VAR(u32, 0x50BDF0)
#define g_dword_50C2B8 G_VAR(u8 *, 0x50C2B8)
#define g_dword_50C758 G_VAR(u32, 0x50C758)
#define g_dword_50C75C G_VAR(u32, 0x50C75C)
#define g_dword_50C760 G_VAR(u32, 0x50C760)
#define g_sub_3C2350   ((pfn_std3)  0x3C2350)
#define g_pb_begin     ((pfn_pb_begin) 0x3C44A0)
#define g_pb_end       ((pfn_pb_end)   0x3C44C0)
#define ADDR_50C7B0    0x50C7B0
#define ADDR_50C7F4    0x50C7F4

/* ---- resources ---------------------------------------------------------- */
typedef struct { u32 hash; char name[28]; } NameKey;
typedef void  (__fastcall *pfn_key_make)(NameKey *, u32, const char *);   /* sub_11450 thiscall */
#define g_key_make     ((pfn_key_make) 0x11450)
#define g_tex_dict     G_VAR(void **, 0x50BBD0)                           /* object, vtbl+8 = find */
typedef void *(__fastcall *pfn_dict_find)(void *, u32, NameKey *);

/* ---- language ------------------------------------------------------------ */
typedef char (__cdecl *pfn_lang_select)(void);
typedef int  (__cdecl *pfn_xgetlang)(void);
#define g_lang_select  ((pfn_lang_select) 0x1F3490)
#define g_XGetLanguage ((pfn_xgetlang)    0x38F42C)
#define g_lang_index   G_VAR(int, 0x4F6940)
#define g_game_globals G_VAR(u8 *, 0x500E90)                              /* +0xE8 = global string table */

#endif
