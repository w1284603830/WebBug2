// Draw calls and state application. State lives in the Xbox arrays (render_state(), texture_state())
// because game code writes them directly; it is translated to D3D9 at each draw (with a cache of what
// was last sent).
#include "d3d/draw.h"

#include "d3d/device.h"
#include "d3d/dispatch.h"
#include "d3d/host.h"
#include "d3d/pshader.h"
#include "d3d/pushbuf.h"
#include "d3d/state.h"
#include "d3d/vshader.h"
#include "perf.h"
#include "sm2_city_map.h"

#include <wincodec.h>
#include <emmintrin.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <share.h>
#include <unordered_map>
#include <set>
#include <vector>

namespace xd3d {

IDirect3DTexture9 *rt_texture_for(const PixelContainer *tex, uint32_t draw_serial, bool linear); // device.cpp
IDirect3DTexture9 *depth_texture_for(const PixelContainer *tex);                                 // device.cpp
bool rt_no_alpha(); // device.cpp: the bound render target's format has no alpha
void note_target_written(uint32_t draw_serial); // device.cpp: for the cached smoothed copies of render targets
uint32_t g_draw_serial; // increments per draw (render-target snapshots are shared within a draw)
uint32_t backbuffer_data();
uint32_t depthbuffer_data();
// --debug-frame N[-M]: true while frame N (or any frame up to M) is being built
bool debug_frame_active()
{
    uint32_t f = g_frame_count + 1;
    if (!g_cfg.debug_frame) return false;
    return g_cfg.debug_frame_end ? (f >= g_cfg.debug_frame && f <= g_cfg.debug_frame_end) : f == g_cfg.debug_frame;
}

// ---- enum conversions ----

D3DCMPFUNC conv_cmp(uint32_t v) { return (v >= 0x200 && v <= 0x207) ? (D3DCMPFUNC)(v - 0x200 + 1) : D3DCMP_ALWAYS; }

constexpr uint32_t kConstantColor = 0x8001;
constexpr uint32_t kInvConstantColor = 0x8002;
constexpr uint32_t kConstantAlpha = 0x8003;
constexpr uint32_t kInvConstantAlpha = 0x8004;

D3DBLEND conv_blend(uint32_t v)
{
    switch (v) {
    case 0: return D3DBLEND_ZERO;
    case 1: return D3DBLEND_ONE;
    case 0x300: return D3DBLEND_SRCCOLOR;
    case 0x301: return D3DBLEND_INVSRCCOLOR;
    case 0x302: return D3DBLEND_SRCALPHA;
    case 0x303: return D3DBLEND_INVSRCALPHA;
    case 0x304: return D3DBLEND_DESTALPHA;
    case 0x305: return D3DBLEND_INVDESTALPHA;
    case 0x306: return D3DBLEND_DESTCOLOR;
    case 0x307: return D3DBLEND_INVDESTCOLOR;
    case 0x308: return D3DBLEND_SRCALPHASAT;
    case kConstantColor: case kConstantAlpha: return D3DBLEND_BLENDFACTOR;
    case kInvConstantColor: case kInvConstantAlpha: return D3DBLEND_INVBLENDFACTOR;
    default: return D3DBLEND_ONE;
    }
}

D3DBLENDOP conv_blendop(uint32_t v)
{
    switch (v) {
    case 0x800A: return D3DBLENDOP_SUBTRACT;
    case 0x800B: return D3DBLENDOP_REVSUBTRACT;
    case 0x8007: return D3DBLENDOP_MIN;
    case 0x8008: return D3DBLENDOP_MAX;
    default: return D3DBLENDOP_ADD;
    }
}

D3DSTENCILOP conv_stencilop(uint32_t v)
{
    switch (v) {
    case 0: return D3DSTENCILOP_ZERO;
    case 0x1E01: return D3DSTENCILOP_REPLACE;
    case 0x1E02: return D3DSTENCILOP_INCRSAT;
    case 0x1E03: return D3DSTENCILOP_DECRSAT;
    case 0x150A: return D3DSTENCILOP_INVERT;
    case 0x8507: return D3DSTENCILOP_INCR;
    case 0x8508: return D3DSTENCILOP_DECR;
    default: return D3DSTENCILOP_KEEP;
    }
}

D3DTEXTUREOP conv_texop(uint32_t v)
{
    static const D3DTEXTUREOP map[] = {
        D3DTOP_DISABLE, D3DTOP_DISABLE, D3DTOP_SELECTARG1, D3DTOP_SELECTARG2, D3DTOP_MODULATE, D3DTOP_MODULATE2X,
        D3DTOP_MODULATE4X, D3DTOP_ADD, D3DTOP_ADDSIGNED, D3DTOP_ADDSIGNED2X, D3DTOP_SUBTRACT, D3DTOP_ADDSMOOTH,
        D3DTOP_BLENDDIFFUSEALPHA, D3DTOP_BLENDCURRENTALPHA, D3DTOP_BLENDTEXTUREALPHA, D3DTOP_BLENDFACTORALPHA,
        D3DTOP_BLENDTEXTUREALPHAPM, D3DTOP_PREMODULATE, D3DTOP_MODULATEALPHA_ADDCOLOR, D3DTOP_MODULATECOLOR_ADDALPHA,
        D3DTOP_MODULATEINVALPHA_ADDCOLOR, D3DTOP_MODULATEINVCOLOR_ADDALPHA, D3DTOP_DOTPRODUCT3, D3DTOP_MULTIPLYADD,
        D3DTOP_LERP, D3DTOP_BUMPENVMAP, D3DTOP_BUMPENVMAPLUMINANCE};
    return v < sizeof map / sizeof map[0] ? map[v] : D3DTOP_MODULATE;
}

D3DTEXTUREADDRESS conv_address(uint32_t v)
{
    switch (v) {
    case 2: return D3DTADDRESS_MIRROR;
    case 3: case 5: return D3DTADDRESS_CLAMP;
    case 4: return D3DTADDRESS_BORDER;
    default: return D3DTADDRESS_WRAP;
    }
}

DWORD conv_colorwrite(uint32_t v)
{
    DWORD r = 0;
    if (v & 0x00010000) r |= D3DCOLORWRITEENABLE_RED;
    if (v & 0x00000100) r |= D3DCOLORWRITEENABLE_GREEN;
    if (v & 0x00000001) r |= D3DCOLORWRITEENABLE_BLUE;
    if (v & 0x01000000) r |= D3DCOLORWRITEENABLE_ALPHA;
    return r;
}

// D3DRS_COLORWRITEENABLE: the game's mask, without alpha while the bound target has no alpha (its alpha stays 1, as
// the Xbox reads it; device.cpp no_alpha_format). Also called when the render target changes.
void apply_color_write()
{
    DWORD m = conv_colorwrite(render_state()[XRS_COLORWRITEENABLE]);
    if (rt_no_alpha()) m &= ~(DWORD)D3DCOLORWRITEENABLE_ALPHA;
    host3d::dev()->SetRenderState(D3DRS_COLORWRITEENABLE, m);
}

static D3DCULL conv_cull(uint32_t cull)
{
    if (cull == 0) return D3DCULL_NONE;
    return cull == 0x900 ? D3DCULL_CW : D3DCULL_CCW;
}

// ---- defaults (what the original CreateDevice sets up) ----

static float as_float(uint32_t v)
{
    float f;
    memcpy(&f, &v, 4);
    return f;
}

static uint32_t f2u(float f)
{
    uint32_t v;
    memcpy(&v, &f, 4);
    return v;
}

void init_default_states()
{
    uint32_t *rs = render_state();
    rs[XRS_ZFUNC] = 0x203;
    rs[XRS_ALPHAFUNC] = 0x207;
    rs[XRS_SRCBLEND] = 1;
    rs[XRS_DESTBLEND] = 0;
    rs[XRS_ZWRITEENABLE] = 1;
    rs[XRS_SHADEMODE] = 0x1D01;
    rs[XRS_COLORWRITEENABLE] = 0x01010101;
    rs[XRS_STENCILZFAIL] = rs[XRS_STENCILPASS] = rs[XRS_STENCILFAIL] = 0x1E00;
    rs[XRS_STENCILFUNC] = 0x207;
    rs[XRS_STENCILMASK] = rs[XRS_STENCILWRITEMASK] = 0xFFFFFFFF;
    rs[XRS_BLENDOP] = 0x8006;
    rs[XRS_FOGEND] = f2u(1.0f);
    rs[XRS_FOGDENSITY] = f2u(1.0f);
    rs[XRS_LIGHTING] = 1;
    rs[XRS_LOCALVIEWER] = 1;
    rs[XRS_COLORVERTEX] = 1;
    rs[XRS_SPECULARMATERIALSOURCE] = 2;
    rs[XRS_DIFFUSEMATERIALSOURCE] = 1;
    rs[XRS_POINTSIZE] = f2u(1.0f);
    rs[XRS_FILLMODE] = rs[XRS_BACKFILLMODE] = 0x1B02;
    rs[XRS_ZENABLE] = 1;
    rs[XRS_FRONTFACE] = 0x900;
    rs[XRS_CULLMODE] = 0x901;
    rs[XRS_TEXTUREFACTOR] = 0xFFFFFFFF;
    rs[XRS_MULTISAMPLEMASK] = 0xFFFFFFFF;
    for (int s = 0; s < 4; s++) {
        uint32_t *ts = texture_state(s);
        ts[0] = ts[1] = ts[2] = 1;   // ADDRESSU/V/W = WRAP
        ts[3] = ts[4] = 2;           // MAG/MIN = LINEAR
        ts[5] = 0;                   // MIPFILTER = NONE
        ts[8] = 1;                   // MAXANISOTROPY
        ts[12] = s == 0 ? 4 : 1;     // COLOROP: MODULATE / DISABLE
        ts[14] = 2;                  // COLORARG1 = TEXTURE
        ts[15] = 1;                  // COLORARG2 = CURRENT
        ts[16] = s == 0 ? 2 : 1;     // ALPHAOP: SELECTARG1 / DISABLE
        ts[18] = 2;                  // ALPHAARG1 = TEXTURE
        ts[19] = 1;                  // ALPHAARG2 = CURRENT
        ts[20] = 1;                  // RESULTARG = CURRENT
        ts[28] = (uint32_t)s;        // TEXCOORDINDEX
    }
}

// ---- state application ----

namespace {

uint32_t g_rs_sent[XRS_MAX];
bool g_rs_valid[XRS_MAX];
uint32_t g_ts_sent[4][32];
bool g_ts_valid[4][32];
bool g_filter_valid[4]; // MINFILTER / MAXANISOTROPY as sent (the game's, or anisotropic: see anisotropy())
DWORD g_minf_sent[4], g_maxa_sent[4];
IDirect3DBaseTexture9 *g_tex_sent[4];

template <typename F> void on_change(uint32_t state, F apply)
{
    uint32_t v = render_state()[state];
    if (g_rs_valid[state] && g_rs_sent[state] == v) return;
    g_rs_valid[state] = true;
    g_rs_sent[state] = v;
    apply(v);
}

void apply_render_states(IDirect3DDevice9 *d)
{
    auto set = [&](D3DRENDERSTATETYPE s, DWORD v) { d->SetRenderState(s, v); };
    on_change(XRS_ZENABLE, [&](uint32_t v) { set(D3DRS_ZENABLE, v); });
    on_change(XRS_ZFUNC, [&](uint32_t v) { set(D3DRS_ZFUNC, conv_cmp(v)); });
    on_change(XRS_ZWRITEENABLE, [&](uint32_t v) { set(D3DRS_ZWRITEENABLE, v != 0); });
    on_change(XRS_ALPHATESTENABLE, [&](uint32_t v) { set(D3DRS_ALPHATESTENABLE, v != 0); });
    on_change(XRS_ALPHAFUNC, [&](uint32_t v) { set(D3DRS_ALPHAFUNC, conv_cmp(v)); });
    on_change(XRS_ALPHAREF, [&](uint32_t v) { set(D3DRS_ALPHAREF, v & 0xFF); });
    on_change(XRS_ALPHABLENDENABLE, [&](uint32_t v) { set(D3DRS_ALPHABLENDENABLE, v != 0); });
    on_change(XRS_SRCBLEND, [&](uint32_t v) { set(D3DRS_SRCBLEND, conv_blend(v)); });
    on_change(XRS_DESTBLEND, [&](uint32_t v) { set(D3DRS_DESTBLEND, conv_blend(v)); });
    on_change(XRS_BLENDOP, [&](uint32_t v) { set(D3DRS_BLENDOP, conv_blendop(v)); });
    const auto *rs = render_state();
    const auto src = rs[XRS_SRCBLEND], dst = rs[XRS_DESTBLEND];
    const bool constant_alpha = src == kConstantAlpha || src == kInvConstantAlpha ||
                                dst == kConstantAlpha || dst == kInvConstantAlpha;
    // NV2A's CONSTANT_ALPHA replicates A for all channels. D3D9 uses the supplied RGBA per channel.
    const uint32_t color = rs[XRS_BLENDCOLOR];
    const uint32_t factor = constant_alpha ? (color >> 24) * 0x01010101u : color;
    if (!g_rs_valid[XRS_BLENDCOLOR] || g_rs_sent[XRS_BLENDCOLOR] != factor) {
        set(D3DRS_BLENDFACTOR, factor);
        g_rs_valid[XRS_BLENDCOLOR] = true;
        g_rs_sent[XRS_BLENDCOLOR] = factor;
    }
    on_change(XRS_DITHERENABLE, [&](uint32_t v) { set(D3DRS_DITHERENABLE, v != 0); });
    on_change(XRS_SHADEMODE, [&](uint32_t v) { set(D3DRS_SHADEMODE, v == 0x1D00 ? D3DSHADE_FLAT : D3DSHADE_GOURAUD); });
    on_change(XRS_COLORWRITEENABLE, [&](uint32_t) { apply_color_write(); });
    on_change(XRS_STENCILENABLE, [&](uint32_t v) { set(D3DRS_STENCILENABLE, v != 0); });
    on_change(XRS_STENCILFUNC, [&](uint32_t v) { set(D3DRS_STENCILFUNC, conv_cmp(v)); });
    on_change(XRS_STENCILREF, [&](uint32_t v) { set(D3DRS_STENCILREF, v); });
    on_change(XRS_STENCILMASK, [&](uint32_t v) { set(D3DRS_STENCILMASK, v); });
    on_change(XRS_STENCILWRITEMASK, [&](uint32_t v) { set(D3DRS_STENCILWRITEMASK, v); });
    on_change(XRS_STENCILFAIL, [&](uint32_t v) { set(D3DRS_STENCILFAIL, conv_stencilop(v)); });
    on_change(XRS_STENCILZFAIL, [&](uint32_t v) { set(D3DRS_STENCILZFAIL, conv_stencilop(v)); });
    on_change(XRS_STENCILPASS, [&](uint32_t v) { set(D3DRS_STENCILPASS, conv_stencilop(v)); });
    on_change(XRS_CULLMODE, [&](uint32_t v) { set(D3DRS_CULLMODE, conv_cull(v)); });
    // Polygon offset (SOLIDOFFSETENABLE with POLYGONOFFSETZSLOPESCALE/ZOFFSET; FF2's shadow buffer pass uses 1 and 200
    // against shadow acne): the NV2A's units are steps of the bound depth format (D16: 1/65535, D24: 1/16777215 of the
    // range), Direct3D 9's DEPTHBIAS is in 0..1; the slope factor is the same in both. Positive pushes away in both.
    {
        float units = 0, slope = 0;
        if (rs[XRS_SOLIDOFFSETENABLE]) {
            memcpy(&slope, &rs[XRS_POLYGONOFFSETZSLOPESCALE], 4);
            memcpy(&units, &rs[XRS_POLYGONOFFSETZOFFSET], 4);
        }
        const uint32_t zf = g_st.depth_stencil ? (g_st.depth_stencil->Format >> FMT_FORMAT_SHIFT) & 0xFF : 0;
        const float bias = units / (zf == XFMT_D16 || zf == XFMT_LIN_D16 ? 65535.0f : 16777215.0f);
        DWORD bias_bits, slope_bits;
        memcpy(&bias_bits, &bias, 4);
        memcpy(&slope_bits, &slope, 4);
        if (!g_rs_valid[XRS_POLYGONOFFSETZOFFSET] || g_rs_sent[XRS_POLYGONOFFSETZOFFSET] != bias_bits) {
            set(D3DRS_DEPTHBIAS, bias_bits);
            g_rs_valid[XRS_POLYGONOFFSETZOFFSET] = true;
            g_rs_sent[XRS_POLYGONOFFSETZOFFSET] = bias_bits;
        }
        if (!g_rs_valid[XRS_POLYGONOFFSETZSLOPESCALE] || g_rs_sent[XRS_POLYGONOFFSETZSLOPESCALE] != slope_bits) {
            set(D3DRS_SLOPESCALEDEPTHBIAS, slope_bits);
            g_rs_valid[XRS_POLYGONOFFSETZSLOPESCALE] = true;
            g_rs_sent[XRS_POLYGONOFFSETZSLOPESCALE] = slope_bits;
        }
    }
    on_change(XRS_FILLMODE, [&](uint32_t v) {
        set(D3DRS_FILLMODE, v == 0x1B00 ? D3DFILL_POINT : v == 0x1B01 ? D3DFILL_WIREFRAME : D3DFILL_SOLID);
    });
    on_change(XRS_FOGSTART, [&](uint32_t v) { set(D3DRS_FOGSTART, v); });
    on_change(XRS_FOGEND, [&](uint32_t v) { set(D3DRS_FOGEND, v); });
    on_change(XRS_FOGDENSITY, [&](uint32_t v) { set(D3DRS_FOGDENSITY, v); });
    on_change(XRS_FOGCOLOR, [&](uint32_t v) { set(D3DRS_FOGCOLOR, v); });
    on_change(XRS_RANGEFOGENABLE, [&](uint32_t v) { set(D3DRS_RANGEFOGENABLE, v != 0); });
    on_change(XRS_LIGHTING, [&](uint32_t v) { set(D3DRS_LIGHTING, v != 0); });
    on_change(XRS_SPECULARENABLE, [&](uint32_t v) { set(D3DRS_SPECULARENABLE, v != 0); });
    on_change(XRS_LOCALVIEWER, [&](uint32_t v) { set(D3DRS_LOCALVIEWER, v != 0); });
    on_change(XRS_COLORVERTEX, [&](uint32_t v) { set(D3DRS_COLORVERTEX, v != 0); });
    on_change(XRS_SPECULARMATERIALSOURCE, [&](uint32_t v) { set(D3DRS_SPECULARMATERIALSOURCE, v); });
    on_change(XRS_DIFFUSEMATERIALSOURCE, [&](uint32_t v) { set(D3DRS_DIFFUSEMATERIALSOURCE, v); });
    on_change(XRS_AMBIENTMATERIALSOURCE, [&](uint32_t v) { set(D3DRS_AMBIENTMATERIALSOURCE, v); });
    on_change(XRS_EMISSIVEMATERIALSOURCE, [&](uint32_t v) { set(D3DRS_EMISSIVEMATERIALSOURCE, v); });
    on_change(XRS_AMBIENT, [&](uint32_t v) { set(D3DRS_AMBIENT, v); });
    on_change(XRS_NORMALIZENORMALS, [&](uint32_t v) { set(D3DRS_NORMALIZENORMALS, v != 0); });
    on_change(XRS_TEXTUREFACTOR, [&](uint32_t v) { set(D3DRS_TEXTUREFACTOR, v); });
    on_change(XRS_POINTSIZE, [&](uint32_t v) { set(D3DRS_POINTSIZE, v); });
}

template <typename F> void ts_on_change(int s, int t, F apply)
{
    uint32_t v = texture_state(s)[t];
    if (g_ts_valid[s][t] && g_ts_sent[s][t] == v) return;
    g_ts_valid[s][t] = true;
    g_ts_sent[s][t] = v;
    apply(v);
}

// Anisotropic filtering (g_cfg.anisotropy, ini anisotropy; the in-game menu changes it live), within what the GPU
// offers. It goes to the game's own textures where the game asked for linear (or anisotropic) minification. FF2's
// textures have one level (no mipmaps), so it does not sharpen much: it takes more samples along a slanted surface,
// which calms the shimmer of the ground and walls in motion. Render targets the game samples (its effect chains, the
// shadow map, screen copies) keep the game's filter; on screen-aligned 2D the footprint is square and it samples as
// linear does (the title and menus come out the same).
int anisotropy(IDirect3DDevice9 *d)
{
    static DWORD max_aniso = ~0u;
    if (max_aniso == ~0u) {
        D3DCAPS9 caps = {};
        bool ok = SUCCEEDED(d->GetDeviceCaps(&caps)) && (caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC);
        max_aniso = ok ? caps.MaxAnisotropy : 1;
        logf("[d3d] anisotropic filtering: up to %lux (setting %dx)", max_aniso, g_cfg.anisotropy);
    }
    return std::min<int>(g_cfg.anisotropy, (int)max_aniso);
}

uint32_t g_sq_tex_mask, g_sq_rt_mask; // the textured stages of the draw being set up, and those sampling render targets

void apply_texture_stages(IDirect3DDevice9 *d, bool fixed_function_pixels)
{
    uint32_t tex_mask = 0, rt_mask = 0; // for widescreen.cpp
    const int aniso = anisotropy(d);
    // shadow buffers (a depth-format header over a depth buffer, with a pixel shader): the raw INTZ depth, point
    // sampled; the translated shader compares and filters (nv2a_psh) and reads the size from c23 + stage
    const uint32_t shadow = fixed_function_pixels ? 0 : stage_bits() & 0xF;
    static bool shadow_sent[4];
    for (int s = 0; s < 4; s++) {
        IDirect3DBaseTexture9 *t = nullptr;
        bool shadow_here = false;
        if (Resource *r = g_st.textures[s]) {
            const uint32_t *ts = texture_state(s); // MAGFILTER 3, MINFILTER 4: 2 = LINEAR and up
            if ((shadow >> s) & 1) {
                IDirect3DTexture9 *z = depth_texture_for((const PixelContainer *)r);
                if (z) {
                    t = z;
                    shadow_here = true;
                    D3DSURFACE_DESC desc = {};
                    z->GetLevelDesc(0, &desc);
                    const float size[4] = {1.0f / desc.Width, 1.0f / desc.Height, (float)desc.Width, (float)desc.Height};
                    d->SetPixelShaderConstantF(23 + s, size, 1);
                    static bool noted;
                    if (!noted) {
                        noted = true;
                        logf("[d3d] shadow buffer sampled (stage %d, %ux%u, SHADOWFUNC 0x%x): depth compare in the pixel shader", s,
                             desc.Width, desc.Height, render_state()[XRS_SHADOWFUNC]);
                    }
                }
            }
            if (!t) t = rt_texture_for((const PixelContainer *)r, g_draw_serial, ts[3] >= 2 || ts[4] >= 2);
            tex_mask |= 1u << s;
            if (t) rt_mask |= 1u << s;
            if (debug_frame_active() && (r->Data == backbuffer_data() || r->Data == depthbuffer_data() || t)) {
                uint32_t w, h, dd, l;
                pixel_container_dims((PixelContainer *)r, &w, &h, &dd, &l);
                logf("[rt] frame %u: stage %d samples %s (texture %p data 0x%08x %ux%u fmt 0x%x)", g_frame_count.load(), s,
                     r->Data == backbuffer_data() ? "the BACK BUFFER" : r->Data == depthbuffer_data() ? "the DEPTH BUFFER" : "a render target",
                     r, r->Data, w, h, (((PixelContainer *)r)->Format >> FMT_FORMAT_SHIFT) & 0xFF);
            }
            if (!t) t = host_texture(r, g_st.palettes[s]);
        }
        if (t != g_tex_sent[s]) {
            d->SetTexture(s, t);
            g_tex_sent[s] = t;
        }
        ts_on_change(s, 0, [&](uint32_t v) { d->SetSamplerState(s, D3DSAMP_ADDRESSU, conv_address(v)); });
        ts_on_change(s, 1, [&](uint32_t v) { d->SetSamplerState(s, D3DSAMP_ADDRESSV, conv_address(v)); });
        ts_on_change(s, 2, [&](uint32_t v) { d->SetSamplerState(s, D3DSAMP_ADDRESSW, conv_address(v)); });
        if (shadow_here != shadow_sent[s]) { // the filters below differ for a shadow buffer: send them again
            shadow_sent[s] = shadow_here;
            g_ts_valid[s][3] = false;
            g_filter_valid[s] = false;
        }
        if (shadow_here) {
            if (g_ts_valid[s][3] == false || g_ts_sent[s][3] != ~0u) d->SetSamplerState(s, D3DSAMP_MAGFILTER, D3DTEXF_POINT);
            g_ts_valid[s][3] = true;
            g_ts_sent[s][3] = ~0u; // not a game value: the next non-shadow draw sends its own
        } else
            ts_on_change(s, 3, [&](uint32_t v) { d->SetSamplerState(s, D3DSAMP_MAGFILTER, v > 3 ? D3DTEXF_LINEAR : v); });
        // MINFILTER (4) and MAXANISOTROPY (8): see anisotropy()
        {
            const uint32_t *ts = texture_state(s);
            DWORD minf = ts[4] > 3 ? D3DTEXF_LINEAR : ts[4], maxa = ts[8] ? ts[8] : 1;
            if (shadow_here) minf = D3DTEXF_POINT, maxa = 1;
            else if (aniso > 1 && (minf == D3DTEXF_LINEAR || minf == D3DTEXF_ANISOTROPIC) && t && !(rt_mask >> s & 1)) {
                minf = D3DTEXF_ANISOTROPIC;
                maxa = (DWORD)aniso;
            }
            if (!g_filter_valid[s] || g_minf_sent[s] != minf) d->SetSamplerState(s, D3DSAMP_MINFILTER, g_minf_sent[s] = minf);
            if (!g_filter_valid[s] || g_maxa_sent[s] != maxa) d->SetSamplerState(s, D3DSAMP_MAXANISOTROPY, g_maxa_sent[s] = maxa);
            g_filter_valid[s] = true;
        }
        ts_on_change(s, 5, [&](uint32_t v) { d->SetSamplerState(s, D3DSAMP_MIPFILTER, v > 2 ? D3DTEXF_LINEAR : v); });
        ts_on_change(s, 6, [&](uint32_t v) { // a float; FF2 sets 0xFFFFFFFF (NaN) on its title scenery: drivers differ on NaN
            float f;
            memcpy(&f, &v, 4);
            f = f == f ? std::clamp(f, -15.99f, 15.99f) : 0.0f;
            DWORD bits;
            memcpy(&bits, &f, 4);
            d->SetSamplerState(s, D3DSAMP_MIPMAPLODBIAS, bits);
        });
        ts_on_change(s, 7, [&](uint32_t v) { d->SetSamplerState(s, D3DSAMP_MAXMIPLEVEL, v); });
        ts_on_change(s, 29, [&](uint32_t v) { d->SetSamplerState(s, D3DSAMP_BORDERCOLOR, v); });
        if (!fixed_function_pixels) continue;
        ts_on_change(s, 12, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_COLOROP, conv_texop(v)); });
        ts_on_change(s, 13, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_COLORARG0, v); });
        ts_on_change(s, 14, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_COLORARG1, v); });
        ts_on_change(s, 15, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_COLORARG2, v); });
        ts_on_change(s, 16, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_ALPHAOP, conv_texop(v)); });
        ts_on_change(s, 17, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_ALPHAARG0, v); });
        ts_on_change(s, 18, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_ALPHAARG1, v); });
        ts_on_change(s, 19, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_ALPHAARG2, v); });
        ts_on_change(s, 20, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_RESULTARG, v); });
        ts_on_change(s, 21, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_TEXTURETRANSFORMFLAGS, v); });
        ts_on_change(s, 28, [&](uint32_t v) { d->SetTextureStageState(s, D3DTSS_TEXCOORDINDEX, v); });
    }
    g_sq_tex_mask = tex_mask;
    g_sq_rt_mask = rt_mask;
}

// A pixel shader that failed to translate: approximate with "texture stage 0 modulated by diffuse".
void apply_pixel_shader_fallback(IDirect3DDevice9 *d)
{
    static bool noted;
    if (!noted) {
        noted = true;
        logf("[d3d] note: untranslatable pixel shader drawn as texture x diffuse");
    }
    bool tex = g_tex_sent[0] != nullptr;
    d->SetTextureStageState(0, D3DTSS_COLOROP, tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG2);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAOP, tex ? D3DTOP_MODULATE : D3DTOP_SELECTARG2);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    // the stage-state cache no longer matches what the device has
    for (int s = 0; s < 2; s++)
        for (int t = 12; t < 21; t++) g_ts_valid[s][t] = false;
}

uint32_t fvf_stride(uint32_t fvf)
{
    uint32_t n = 0;
    switch (fvf & D3DFVF_POSITION_MASK) {
    case D3DFVF_XYZ: n = 12; break;
    case D3DFVF_XYZRHW: n = 16; break;
    case D3DFVF_XYZB1: n = 16; break;
    case D3DFVF_XYZB2: n = 20; break;
    case D3DFVF_XYZB3: n = 24; break;
    case D3DFVF_XYZB4: n = 28; break;
    case D3DFVF_XYZB5: n = 32; break;
    }
    if (fvf & D3DFVF_NORMAL) n += 12;
    if (fvf & D3DFVF_PSIZE) n += 4;
    if (fvf & D3DFVF_DIFFUSE) n += 4;
    if (fvf & D3DFVF_SPECULAR) n += 4;
    uint32_t tc = (fvf >> 8) & 0xF;
    for (uint32_t i = 0; i < tc; i++) {
        static const uint32_t sizes[4] = {8, 12, 16, 4};
        n += sizes[(fvf >> (16 + 2 * i)) & 3];
    }
    return n;
}

struct Prim {
    D3DPRIMITIVETYPE type;
    uint32_t count;     // primitives
    bool quads;         // QUADLIST: needs index expansion
};

Prim conv_prim(uint32_t xprim, uint32_t verts)
{
    switch (xprim) {
    case XPT_POINTLIST: return {D3DPT_POINTLIST, verts, false};
    case XPT_LINELIST: return {D3DPT_LINELIST, verts / 2, false};
    case XPT_LINELOOP: case XPT_LINESTRIP: return {D3DPT_LINESTRIP, verts > 1 ? verts - 1 : 0, false};
    case XPT_TRIANGLELIST: return {D3DPT_TRIANGLELIST, verts / 3, false};
    case XPT_TRIANGLESTRIP: case XPT_QUADSTRIP: return {D3DPT_TRIANGLESTRIP, verts > 2 ? verts - 2 : 0, false};
    case XPT_TRIANGLEFAN: case XPT_POLYGON: return {D3DPT_TRIANGLEFAN, verts > 2 ? verts - 2 : 0, false};
    case XPT_QUADLIST: return {D3DPT_TRIANGLELIST, verts / 4 * 2, true};
    default: return {D3DPT_TRIANGLELIST, 0, false};
    }
}

std::vector<uint16_t> g_quad_indices;
std::vector<uint16_t> g_tmp_indices;

const uint16_t *quad_indices(uint32_t quads)
{
    if (g_quad_indices.size() < quads * 6) {
        g_quad_indices.resize(quads * 6);
        for (uint32_t q = 0; q < quads; q++) {
            uint16_t b = (uint16_t)(q * 4);
            uint16_t *p = &g_quad_indices[q * 6];
            p[0] = b; p[1] = b + 1; p[2] = b + 2; p[3] = b; p[4] = b + 2; p[5] = b + 3;
        }
    }
    return g_quad_indices.data();
}

// ---- programmable vertex path: Xbox elements -> one float4 per register ----

// Decode one Xbox D3DVSDT_* element to float4 (missing components default to 0,0,0,1).
void decode_element(uint8_t t, const uint8_t *p, float *o)
{
    o[0] = o[1] = o[2] = 0.0f;
    o[3] = 1.0f;
    uint32_t n = t >> 4;
    auto sext = [](uint32_t v, int bits) { return (int32_t)(v << (32 - bits)) >> (32 - bits); };
    switch (t & 0xF) {
    case 0x2: // FLOATn (0x72 = FLOAT2H: x, y, w)
        if (t == 0x72) {
            memcpy(o, p, 8);
            memcpy(&o[3], p + 8, 4);
        } else if (n >= 1 && n <= 4) {
            memcpy(o, p, n * 4);
        }
        break;
    case 0x0: // D3DCOLOR (ARGB dword) -> RGBA
        if (t == 0x40) {
            uint32_t c;
            memcpy(&c, p, 4);
            o[0] = ((c >> 16) & 255) / 255.0f;
            o[1] = ((c >> 8) & 255) / 255.0f;
            o[2] = (c & 255) / 255.0f;
            o[3] = (c >> 24) / 255.0f;
        }
        break;
    case 0x5: // SHORTn
        for (uint32_t i = 0; i < n; i++) o[i] = (float)((const int16_t *)p)[i];
        break;
    case 0x1: // NORMSHORTn
        for (uint32_t i = 0; i < n; i++) o[i] = ((const int16_t *)p)[i] / 32767.0f;
        break;
    case 0x4: // PBYTEn (unsigned normalized)
        for (uint32_t i = 0; i < n; i++) o[i] = p[i] / 255.0f;
        break;
    case 0x6: { // NORMPACKED3: 11:11:10 signed normalized
        uint32_t v;
        memcpy(&v, p, 4);
        o[0] = sext(v & 0x7FF, 11) / 1023.0f;
        o[1] = sext((v >> 11) & 0x7FF, 11) / 1023.0f;
        o[2] = sext(v >> 22, 10) / 511.0f;
        break;
    }
    }
}

// Decode `count` elements of one type, `sstride` bytes apart, into float4s `ostride` floats apart.
void decode_run(uint8_t t, const uint8_t *p, uint32_t sstride, float *o, uint32_t ostride, uint32_t count)
{
    switch (t) {
    case 0x12: // FLOAT1
        for (uint32_t v=0;v<count;++v,p+=sstride,o+=ostride)
            _mm_storeu_ps(o,_mm_movelh_ps(_mm_load_ss(reinterpret_cast<const float *>(p)),_mm_setr_ps(0,1,0,0)));
        return;
    case 0x22: // FLOAT2: load exactly eight source bytes, including the last vertex
        for (uint32_t v=0;v<count;++v,p+=sstride,o+=ostride) {
            const auto xy=_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p));
            _mm_storeu_ps(o,_mm_movelh_ps(_mm_castsi128_ps(xy),_mm_setr_ps(0,1,0,0)));
        }
        return;
    case 0x32: // FLOAT3: preserve all source bits and append homogeneous W
        for (uint32_t v=0;v<count;++v,p+=sstride,o+=ostride) {
            const auto xy=_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p));
            const auto zw=_mm_unpacklo_ps(_mm_load_ss(reinterpret_cast<const float *>(p+8)),_mm_set_ss(1));
            _mm_storeu_ps(o,_mm_movelh_ps(_mm_castsi128_ps(xy),zw));
        }
        return;
    case 0x42: // FLOAT4
        for (uint32_t v=0;v<count;++v,p+=sstride,o+=ostride)
            _mm_storeu_ps(o,_mm_loadu_ps(reinterpret_cast<const float *>(p)));
        return;
    case 0x40: // D3DCOLOR: unpack BGRA to four integers before normalizing to RGBA
        for (uint32_t v=0;v<count;++v,p+=sstride,o+=ostride) {
            uint32_t color; std::memcpy(&color,p,sizeof(color));
            const auto words=_mm_unpacklo_epi8(_mm_cvtsi32_si128(color),_mm_setzero_si128());
            const auto channels=_mm_unpacklo_epi16(words,_mm_setzero_si128());
            const auto rgba=_mm_shuffle_epi32(channels,_MM_SHUFFLE(3,0,1,2));
            _mm_storeu_ps(o,_mm_mul_ps(_mm_cvtepi32_ps(rgba),_mm_set1_ps(1.0f/255.0f)));
        }
        return;
    case 0x44: // PBYTE4: four unsigned normalized bytes, divided like decode_element (bit-identical)
        for (uint32_t v=0;v<count;++v,p+=sstride,o+=ostride) {
            uint32_t bytes; std::memcpy(&bytes,p,sizeof(bytes));
            const auto words=_mm_unpacklo_epi8(_mm_cvtsi32_si128(bytes),_mm_setzero_si128());
            const auto lanes=_mm_unpacklo_epi16(words,_mm_setzero_si128());
            _mm_storeu_ps(o,_mm_div_ps(_mm_cvtepi32_ps(lanes),_mm_set1_ps(255.0f)));
        }
        return;
    case 0x45: // SHORT4: four signed shorts, unnormalized (exact)
        for (uint32_t v=0;v<count;++v,p+=sstride,o+=ostride) {
            const auto s=_mm_loadl_epi64(reinterpret_cast<const __m128i *>(p));
            _mm_storeu_ps(o,_mm_cvtepi32_ps(_mm_srai_epi32(_mm_unpacklo_epi16(s,s),16)));
        }
        return;
    case 0x16: // NORMPACKED3: 11:11:10 signed normalized
        for (uint32_t v = 0; v < count; v++, p += sstride, o += ostride) {
            uint32_t c = *(const uint32_t *)p;
            o[0] = ((int32_t)(c << 21) >> 21) * (1.0f / 1023.0f);
            o[1] = ((int32_t)(c << 10) >> 21) * (1.0f / 1023.0f);
            o[2] = ((int32_t)c >> 22) * (1.0f / 511.0f);
            o[3] = 1.0f;
        }
        return;
    default:
        for (uint32_t v = 0; v < count; v++, p += sstride, o += ostride) decode_element(t, p, o);
    }
}

std::vector<float> g_conv; // only grows: a resize per draw zero-filled it every time
std::unordered_map<const VertexShader *, IDirect3DVertexDeclaration9 *> g_decls;
IDirect3DVertexDeclaration9 *g_decl_imm16; // immediate mode: all 16 attributes

IDirect3DVertexDeclaration9 *decl_for(const VertexShader *vs)
{
    auto it = g_decls.find(vs);
    if (it != g_decls.end()) return it->second;
    D3DVERTEXELEMENT9 el[33];
    uint32_t n = 0, seen = 0;
    for (uint32_t i = 0; i < vs->num_elements; i++) {
        uint8_t reg = vs->elements[i].reg;
        if (seen & (1u << reg)) continue;
        seen |= 1u << reg;
        el[n] = {0, (WORD)(16 * i), D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, reg};
        n++;
    }
    el[n] = D3DDECL_END();
    IDirect3DVertexDeclaration9 *d = nullptr;
    if (FAILED(host3d::dev()->CreateVertexDeclaration(el, &d))) logf("[d3d] CreateVertexDeclaration failed for shader %p", vs);
    g_decls[vs] = d;
    return d;
}

IDirect3DVertexDeclaration9 *decl_imm16()
{
    if (!g_decl_imm16) {
        D3DVERTEXELEMENT9 el[17];
        for (BYTE i = 0; i < 16; i++) el[i] = {0, (WORD)(16 * i), D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, i};
        el[16] = D3DDECL_END();
        host3d::dev()->CreateVertexDeclaration(el, &g_decl_imm16);
    }
    return g_decl_imm16;
}

// Immediate-mode vertices hold all 16 attribute slots as float4 (256 bytes), but D3D9 vertex strides go up to
// 255: Intel's driver overran its vertex buffer with 256 (a laptop crashed at the start of the first level in
// DrawPrimitiveUP). Draws send only the slots the game wrote or the shader declares, with a declaration per set.
std::unordered_map<uint32_t, IDirect3DVertexDeclaration9 *> g_decl_imm;
std::vector<float> g_imm_pack;

IDirect3DVertexDeclaration9 *decl_imm(uint32_t mask)
{
    IDirect3DVertexDeclaration9 *&d = g_decl_imm[mask];
    if (!d) {
        D3DVERTEXELEMENT9 el[17];
        BYTE n = 0;
        for (BYTE i = 0; i < 16; i++)
            if (mask & (1u << i)) {
                el[n] = {0, (WORD)(16 * n), D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, i};
                n++;
            }
        el[n] = D3DDECL_END();
        if (FAILED(host3d::dev()->CreateVertexDeclaration(el, &d))) logf("[d3d] CreateVertexDeclaration failed for immediate mask 0x%x", mask);
    }
    return d;
}

const uint8_t *stream_data(uint32_t stream);

// Convert vertices [first, first+count) of the current streams (or user data for stream 0) for `vs`.
// Returns the stride of the converted vertices (16 bytes per declaration element).
uint32_t convert_vertices(const VertexShader *vs, uint32_t first, uint32_t count, const uint8_t *up, uint32_t up_stride)
{
    perf::Scope perf_scope(perf::kConvert);
    uint32_t ne = vs->num_elements, stride = 16 * ne;
    if (g_conv.size() < (size_t)count * ne * 4) g_conv.resize((size_t)count * ne * 4);
    for (uint32_t e = 0; e < ne; e++) {
        const VertexElement &el = vs->elements[e];
        const uint8_t *base;
        uint32_t s_stride;
        if (up && el.stream == 0) {
            base = up;
            s_stride = up_stride;
        } else {
            base = stream_data(el.stream);
            s_stride = g_st.streams[el.stream].stride ? g_st.streams[el.stream].stride : vs->stream_stride[el.stream];
        }
        float *o = &g_conv[e * 4];
        if (!base) {
            for (uint32_t v = 0; v < count; v++, o += ne * 4) { o[0] = o[1] = o[2] = 0; o[3] = 1; }
            continue;
        }
        decode_run(el.xtype, base + (size_t)first * s_stride + el.offset, s_stride, o, ne * 4, count);
    }
    return stride;
}

// 16:9 (Spider-Man 2): the game's own 16:9 video mode (sm2_patches.cpp) widens the 3D view, but NGL draws its 2D (HUD,
// menus, text) in a 640x480 screen made for 4:3, which the anamorphic 16:9 picture would stretch. Screen-pixel draws
// through a vertex program (the push buffer's inline quads from sub_34C330 / sub_350880, DrawVerticesUP) on the back
// buffer are narrowed by 3/4 around the screen centre, where the old 4:3 picture was. Draws that cover (nearly) the
// whole width stay as they are: fades, letterbox bars, full-screen passes and backgrounds. Other render targets too.
uint64_t g_sq_done, g_sq_full; // counters for the log
void squeeze_2d(const VertexShader *vs, uint32_t count)
{
    if (!g_cfg.widescreen || !vs || !count) return;
    uint32_t w, h, data;
    bool back;
    target_info(&w, &h, &data, &back);
    // the back buffer, or a target of its size that is later laid over the whole screen (the title menu's logo)
    if (!back && !(w == (uint32_t)g_width && h == (uint32_t)g_height)) return;
    uint32_t ne = vs->num_elements;
    int pe = -1;
    for (uint32_t e = 0; e < ne; e++)
        if (vs->elements[e].reg == 0) pe = (int)e;
    if (pe < 0) return;
    float minx = 1e30f, maxx = -1e30f;
    for (uint32_t v = 0; v < count; v++) {
        float x = g_conv[(size_t)v * ne * 4 + pe * 4];
        minx = std::min(minx, x);
        maxx = std::max(maxx, x);
    }
    // Compare like units: in 2x1/2x2 raster mode the full back buffer spans w/2
    // screen coordinates. A depth-buffer resolve across that width is a full-screen pass.
    float fw = raster_sample_mode() ? w * 0.5f : (float)w;
    if (g_cfg.ws_audit) {
        static int told;
        float miny = 1e30f, maxy = -1e30f;
        for (uint32_t v = 0; v < count; v++) {
            float y = g_conv[(size_t)v * ne * 4 + pe * 4 + 1];
            miny = std::min(miny, y);
            maxy = std::max(maxy, y);
        }
        Resource *t = g_st.textures[0];
        static std::set<uint64_t> seen; // each box and texture format once
        uint64_t key = (uint64_t)(int64_t)minx * 1000003u ^ (uint64_t)(int64_t)maxx * 7919u ^ (uint64_t)(int64_t)miny * 131u ^
                       (uint64_t)(int64_t)maxy ^ ((uint64_t)(t ? ((PixelContainer *)t)->Format : 0) << 32);
        if (seen.insert(key).second && told++ < 3000)
            logf("[ws-audit] %u verts x %.1f..%.1f y %.1f..%.1f tex %p fmt 0x%x", count, minx, maxx, miny, maxy, (void *)t,
                 t ? ((PixelContainer *)t)->Format : 0);
    }
    // Full-width draws stay full width when they are a solid fill (no texture, or a 1x1 one: fades, letterbox bars) or
    // sample a render target (full-screen passes over the 3D picture). A picture that covers the width (menu and title
    // backgrounds with the logo in them, movie frames in YUY2 / UYVY) keeps its 4:3 shape: black bars at the sides.
    bool picture = false;
    if (g_sq_tex_mask & 1 && !(g_sq_rt_mask & 1)) {
        uint32_t f = ((PixelContainer *)g_st.textures[0])->Format, fmt = (f >> 8) & 0xFF;
        uint32_t lw = (f >> 20) & 0xF, lh = (f >> 24) & 0xF; // log2 size of swizzled / compressed textures (0 for linear)
        picture = fmt == 0x24 || fmt == 0x25 || lw + lh >= 4;
    }
    if (!picture && (maxx - minx >= fw * 0.97f || minx < -fw || maxx > 2 * fw)) { g_sq_full++; return; }
    float c = fw * 0.5f, k = 0.75f;
    for (uint32_t v = 0; v < count; v++) {
        float &x = g_conv[(size_t)v * ne * 4 + pe * 4];
        x = c + (x - c) * k;
    }
    if (!g_sq_done++) logf("[ws] 16:9: NGL 2D narrowed to the 4:3 centre (first: %u vertices, x %.0f..%.0f)", count, minx, maxx);
}

// Linear (pitch) textures are addressed with texel coordinates on the NV2A; D3D9 wants 0..1.
void linear_texture_scale(int stage, float *sx, float *sy)
{
    *sx = *sy = 1.0f;
    Resource *r = g_st.textures[stage];
    if (!r) return;
    auto *pc = (PixelContainer *)r;
    if (resource_type(r) != RTYPE_TEXTURE && resource_type(r) != RTYPE_SURFACE) return;
    if (!pc->Size) return; // swizzled: normalized coordinates
    uint32_t w, h, dd, l;
    pixel_container_dims(pc, &w, &h, &dd, &l);
    *sx = 1.0f / (float)w;
    *sy = 1.0f / (float)h;
}

// Vertex shader constants c0-c200 (the game's c0-c191 and the port's c192-c200) are sent when they differ from what
// was last sent or the device may no longer hold them. Sending all of them on every draw cost ~11% of the frame time
// (d3d9 and the driver under upload_vs_constants, perf recording 2026-12-06). An earlier attempt at sending only the
// changed registers (BLACK, zero2-pc) broke the picture: the device held values never sent there. The cause: the
// compiled shaders def their HLSL literals into registers they do not read, c0, c1, c4, c5 and the like
// (vshader.cpp, note_def_registers), and those values stay behind. So when a shader with defs is unbound, its def
// registers count as unknown and are sent again before the next draw that may read them. Fullscreen passes, the
// overlay and Reset (forget_sent_shaders) make all of them unknown.
// SM2_VSC_FULL=1 (diagnostics) sends all of them on every draw, as before.
constexpr uint32_t kVsConsts = 201;
alignas(16) float g_vsc_sent[kVsConsts][4];
uint32_t g_vsc_valid[(kVsConsts + 31) / 32];
const uint32_t *g_vs_sent_defs; // def registers of the host vertex shader last bound (null: none known)

void vsc_forget(const uint32_t *defs)
{
    if (defs)
        for (size_t i = 0; i < std::size(g_vsc_valid); i++) g_vsc_valid[i] &= ~defs[i];
}

bool vsc_same(uint32_t r, const float *v)
{
    if (!(g_vsc_valid[r >> 5] >> (r & 31) & 1)) return false;
    __m128i a = _mm_loadu_si128((const __m128i *)v), b = _mm_load_si128((const __m128i *)g_vsc_sent[r]);
    return _mm_movemask_epi8(_mm_cmpeq_epi32(a, b)) == 0xFFFF; // bitwise: -0 / NaN payloads count as changes
}

// Registers [first, first + count) from `want`: one call per run of changed registers, runs up to 4 apart merged.
void send_vs_constants(IDirect3DDevice9 *d, const float (*want)[4], uint32_t first, uint32_t count)
{
    static int full = -1;
    if (full < 0) {
        char v[8] = {};
        full = GetEnvironmentVariableA("SM2_VSC_FULL", v, sizeof v) && v[0] == '1';
        if (full) logf("[d3d] SM2_VSC_FULL: all vertex shader constants on every draw");
    }
    uint32_t r = first, end = first + count;
    while (r < end) {
        if (!full && vsc_same(r, want[r - first])) {
            r++;
            continue;
        }
        uint32_t s = r, last = r;
        for (r++; r < end && r - last <= 4; r++)
            if (full || !vsc_same(r, want[r - first])) last = r;
        d->SetVertexShaderConstantF(s, want[s - first], last - s + 1);
        memcpy(g_vsc_sent[s], want[s - first], (last - s + 1) * 16);
        for (uint32_t i = s; i <= last; i++) g_vsc_valid[i >> 5] |= 1u << (i & 31);
        r = last + 1;
    }
}

void upload_vs_constants(IDirect3DDevice9 *d)
{
    send_vs_constants(d, g_st.vs_constants, 0, 192);
    alignas(16) float k[36] = {};
    host_viewport_transform(k, k + 4);
    for (int s = 0; s < 4; s++) {
        linear_texture_scale(s, &k[8 + s * 4], &k[9 + s * 4]);
        k[10 + s * 4] = k[11 + s * 4] = 1.0f;
    }
    // c198 fog start/end/density/disabled, c199 fog-mode weights (linear, exp, exp2, none). With fog off the
    // NV2A's factor (FOG.a in pixel shaders) is 1.
    const uint32_t *rs = render_state();
    memcpy(&k[24], &rs[XRS_FOGSTART], 4);
    memcpy(&k[25], &rs[XRS_FOGEND], 4);
    memcpy(&k[26], &rs[XRS_FOGDENSITY], 4);
    if (!rs[XRS_FOGENABLE]) k[27] = 1.0f;
    else switch (rs[XRS_FOGTABLEMODE]) {
    case D3DFOG_LINEAR: k[28] = 1.0f; break;
    case D3DFOG_EXP: k[29] = 1.0f; break;
    case D3DFOG_EXP2: k[30] = 1.0f; break;
    default: k[31] = 1.0f; break;
    }
    k[32] = k[33] = 1.0f; // c200 (BLACK used it for its first-person gun FOV; FF2 leaves it at 1)
    k[34] = k[35] = 1.0f;
    send_vs_constants(d, (const float(*)[4])k, 192, 9);
}

// Fixed-function path: express the same scaling as a texture transform (when the game sets none).
// Pre-transformed (XYZRHW) vertices get no texture transform in Direct3D 9; scale_rhw scales their coordinates.
void apply_fvf_texture_scale(IDirect3DDevice9 *d, bool rhw)
{
    for (int s = 0; s < 4; s++) {
        float sx, sy;
        linear_texture_scale(s, &sx, &sy);
        if (rhw) sx = sy = 1.0f;
        bool scaled = sx != 1.0f || sy != 1.0f;
        if (texture_state(s)[21] != 0) continue; // game uses its own texture transform
        D3DMATRIX m = {};
        m._11 = sx;
        m._22 = sy;
        m._33 = m._44 = 1.0f;
        d->SetTransform((D3DTRANSFORMSTATETYPE)(D3DTS_TEXTURE0 + s), &m);
        d->SetTextureStageState(s, D3DTSS_TEXTURETRANSFORMFLAGS, scaled ? D3DTTFF_COUNT2 : D3DTTFF_DISABLE);
    }
}

enum class Path { None, Fvf, Prog };
struct DrawCtx {
    Path path = Path::None;
    uint32_t fvf = 0;
    VertexShader *vs = nullptr;
};

// --debug-draws N: describe the first N draws (vertex data, constants, key states).
std::atomic<int> g_debug_draws{-1};

// The game code above a draw: return addresses into the XBE's game code found on the stack (values right after a
// call instruction), nearest first. A heuristic, like the profiler's: stale values happen.
std::string game_callers(const uint32_t *sp)
{
    const uint32_t *top = (const uint32_t *)((NT_TIB *)NtCurrentTeb())->StackBase;
    std::string out;
    int found = 0;
    for (const uint32_t *p = sp; p < top && p < sp + 0x800 && found < 5; p++) {
        uint32_t v = *p;
        if (v < 0x00011005 || v >= 0x003BE8A0) continue; // game code (.text, before the D3D section)
        const uint8_t *c = (const uint8_t *)(uintptr_t)v;
        bool call = c[-5] == 0xE8 || (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10) || (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) ||
                    (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10);
        if (!call) continue;
        out += (found++ ? " < " : "") + sym_name(v);
    }
    return out;
}

void debug_draw(const char *what, const DrawCtx &ctx, uint32_t prim, uint32_t count, const float *verts, uint32_t stride_floats)
{
    if (g_debug_draws < 0) g_debug_draws = (int)g_cfg.debug_draws;
    bool this_frame = debug_frame_active();
    if (g_debug_draws <= 0 && !this_frame) return;
    if (!this_frame) g_debug_draws--;
    // frame ranges trace the 2D/full-screen draws only (fades, post passes, HUD), not the world geometry
    if (this_frame && g_cfg.debug_frame_end && !strcmp(what, "DrawIndexedVertices")) return;
    if (this_frame && g_cfg.debug_frame_end) logf("[draw] --- frame %u", g_frame_count.load() + 1);
    const uint32_t *rs = render_state();
    logf("[draw] %s prim %u count %u, %s 0x%x, ps 0x%x, tex0 %p", what, prim, count, ctx.path == Path::Prog ? "vs" : "fvf",
         g_st.vertex_shader, g_st.pixel_shader, g_st.textures[0]);
    if (this_frame) logf("[draw]   from %s", game_callers((const uint32_t *)_AddressOfReturnAddress()).c_str());
    if (this_frame)
        logf("[draw]   sample mode %u | z-bias %u solid %u slope %g units %g", raster_sample_mode(), rs[XRS_ZBIAS],
             rs[XRS_SOLIDOFFSETENABLE], as_float(rs[XRS_POLYGONOFFSETZSLOPESCALE]), as_float(rs[XRS_POLYGONOFFSETZOFFSET]));
    logf("[draw]   z %u func 0x%x write %u | blend %u 0x%x/0x%x op 0x%x color %08x | atest %u func 0x%x ref %u | cull 0x%x | cwrite 0x%x | stencil %u",
         rs[XRS_ZENABLE], rs[XRS_ZFUNC], rs[XRS_ZWRITEENABLE], rs[XRS_ALPHABLENDENABLE], rs[XRS_SRCBLEND], rs[XRS_DESTBLEND],
         rs[XRS_BLENDOP], rs[XRS_BLENDCOLOR], rs[XRS_ALPHATESTENABLE], rs[XRS_ALPHAFUNC], rs[XRS_ALPHAREF], rs[XRS_CULLMODE], rs[XRS_COLORWRITEENABLE],
         rs[XRS_STENCILENABLE]);
    for (uint32_t s = 0; s < 4; ++s) { // (genma-pc) the bound textures
        auto *tex = (PixelContainer *)g_st.textures[s];
        if (!tex) continue;
        auto ts = texture_state(s);
        uint32_t w, h, depth, levels;
        pixel_container_dims(tex, &w, &h, &depth, &levels);
        const auto *pal = g_st.palettes[s];
        const uint8_t *px = tex->Data ? (const uint8_t *)phys_to_virt(tex->Data) : nullptr;
        logf("[draw]   tex %u: %p data %08x format %08x size %08x dims %ux%u levels %u pal %p | address %u %u %u filter %u %u %u | "
             "texcoordindex %u | first bytes %02x %02x %02x %02x %02x %02x %02x %02x",
             s, tex, tex->Data, tex->Format, tex->Size, w, h, levels, pal, ts[0], ts[1], ts[2], ts[3], ts[4], ts[5], ts[28],
             px ? px[0] : 0, px ? px[1] : 0, px ? px[2] : 0, px ? px[3] : 0, px ? px[w] : 0, px ? px[w + 1] : 0, px ? px[w * h] : 0,
             px ? px[w * h + 1] : 0);
    }
    if (g_st.pixel_shader) { // the combiner program as it is in render states 0-56
        uint32_t n = rs[53] & 0xFF;
        logf("[draw]   psh: combiners 0x%x texmodes 0x%x final 0x%08x 0x%08x c0 0x%08x c1 0x%08x fc0 0x%08x fc1 0x%08x", rs[53],
             rs[XRS_PSTEXTUREMODES], rs[8], rs[9], rs[10], rs[18], rs[43], rs[44]);
        for (uint32_t i = 0; i < n && i < 8; i++)
            logf("[draw]   psh stage %u: rgb in 0x%08x out 0x%08x | alpha in 0x%08x out 0x%08x", i, rs[34 + i], rs[45 + i], rs[i], rs[26 + i]);
    }
    if (!g_st.pixel_shader)
        for (int s = 0; s < 2; s++) {
            const uint32_t *ts = texture_state(s);
            logf("[draw]   stage %d: color op %u args 0x%x 0x%x | alpha op %u args 0x%x 0x%x | tfactor 0x%08x", s, ts[12], ts[14], ts[15],
                 ts[16], ts[18], ts[19], rs[XRS_TEXTUREFACTOR]);
        }
    float vp[8];
    viewport_transform(vp, vp + 4);
    logf("[draw]   viewport scale %g %g %g offset %g %g %g; c58 %g %g %g %g; c59 %g %g %g %g", vp[0], vp[1], vp[2], vp[4], vp[5],
         vp[6], g_st.vs_constants[58][0], g_st.vs_constants[58][1], g_st.vs_constants[58][2], g_st.vs_constants[58][3],
         g_st.vs_constants[59][0], g_st.vs_constants[59][1], g_st.vs_constants[59][2], g_st.vs_constants[59][3]);
    if (ctx.path == Path::Prog) {
        // a draw that samples a depth-format texture (shadow buffer): every constant that is set
        bool depth_tex = false;
        for (int s = 0; s < 4; s++)
            if (auto *t = (PixelContainer *)g_st.textures[s]) {
                uint32_t f = (t->Format >> FMT_FORMAT_SHIFT) & 0xFF;
                depth_tex |= f >= XFMT_D24S8 && f <= XFMT_LIN_F16;
            }
        for (int c = 0; c < 192; c++) {
            const float *k = g_st.vs_constants[c];
            bool listed = c == 96 || c == 97 || c == 190 || c == 191 || (c <= 25 && (c < 4 || (c >= 10 && c <= 13) || c == 18 || c >= 21));
            if (listed || (depth_tex && (k[0] != 0 || k[1] != 0 || k[2] != 0 || k[3] != 0)))
                logf("[draw]   c%d (slot %d) = %g %g %g %g", c - 96, c, k[0], k[1], k[2], k[3]);
        }
    }
    if (verts && stride_floats == 64) // immediate mode: position and texture coordinates (attributes 0, 9-12)
        for (uint32_t v = 0; v < count && v < 4; v++) {
            const float *a = verts + v * 64;
            logf("[draw]   v%u: pos %g %g %g %g | t0 %g %g %g %g | t1 %g %g %g %g | t2 %g %g %g %g", v, a[0], a[1], a[2], a[3], a[36],
                 a[37], a[38], a[39], a[40], a[41], a[42], a[43], a[44], a[45], a[46], a[47]);
        }
    else if (verts) {
        float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f; // every vertex's first two floats: the screen box of
        for (uint32_t v = 0; v < count; v++) {                   // pre-transformed (HUD and UI) draws
            const float *a = verts + v * stride_floats;
            x0 = std::min(x0, a[0]), x1 = std::max(x1, a[0]), y0 = std::min(y0, a[1]), y1 = std::max(y1, a[1]);
        }
        if (count) logf("[draw]   box x %g..%g y %g..%g", x0, x1, y0, y1);
    }
    if (verts && stride_floats != 64)
        for (uint32_t v = 0; v < count && v < 3; v++) {
            std::string s;
            for (uint32_t f = 0; f < stride_floats && f < 16; f++) {
                char b[24];
                snprintf(b, sizeof b, "%s%g", (f && f % 4 == 0) ? " | " : (f ? " " : ""), verts[v * stride_floats + f]);
                s += b;
            }
            logf("[draw]   v%u: %s", v, s.c_str());
        }
}

// Set up state for a draw. Returns false (and counts a skipped draw) if it cannot be drawn.
// The shaders and vertex input last sent to the device. Drivers do not all filter repeats, and Intel's spent
// ~2 ms a frame on them. Fullscreen passes change these and restore them with a state block, so these stay valid.
IDirect3DPixelShader9 *g_ps_sent = (IDirect3DPixelShader9 *)~0u;
IDirect3DVertexShader9 *g_vs_sent = (IDirect3DVertexShader9 *)~0u;
IDirect3DVertexDeclaration9 *g_decl_sent; // null after SetFVF
DWORD g_fvf_sent = ~0u;                   // ~0 after SetVertexDeclaration
DWORD g_fog_table_sent = ~0u;
DWORD g_fog_enable_sent = ~0u;

void set_ps(IDirect3DDevice9 *d, IDirect3DPixelShader9 *ps)
{
    if (ps != g_ps_sent) d->SetPixelShader(g_ps_sent = ps);
}

// defs: the shader's def registers (VertexShader::def_mask), null for fixed function
void set_vs(IDirect3DDevice9 *d, IDirect3DVertexShader9 *vs, const uint32_t *defs)
{
    if (vs == g_vs_sent) return;
    vsc_forget(g_vs_sent_defs); // the previous shader's literals may be left in its def registers
    d->SetVertexShader(g_vs_sent = vs);
    g_vs_sent_defs = defs;
}

void set_fvf(IDirect3DDevice9 *d, DWORD fvf)
{
    if (fvf == g_fvf_sent && !g_decl_sent) return;
    d->SetFVF(g_fvf_sent = fvf);
    g_decl_sent = nullptr;
}

void set_decl(IDirect3DDevice9 *d, IDirect3DVertexDeclaration9 *decl)
{
    if (decl == g_decl_sent) return;
    d->SetVertexDeclaration(g_decl_sent = decl);
    g_fvf_sent = ~0u;
}

} // namespace

// After a fullscreen pass: set everything again at the next draw instead of trusting the state block's restore
// (a laptop with Intel graphics crashed in a vertex copy inside D3D9 after the cache was added).
void forget_sent_shaders()
{
    g_ps_sent = (IDirect3DPixelShader9 *)~0u;
    g_vs_sent = (IDirect3DVertexShader9 *)~0u;
    g_decl_sent = nullptr;
    g_fvf_sent = ~0u;
    memset(g_vsc_valid, 0, sizeof g_vsc_valid); // vertex shader constants too (upload_vs_constants)
    g_vs_sent_defs = nullptr;
}

void forget_sent_state()
{
    forget_sent_shaders();
    memset(g_rs_valid, 0, sizeof g_rs_valid);
    memset(g_ts_valid, 0, sizeof g_ts_valid);
    memset(g_filter_valid, 0, sizeof g_filter_valid);
    for (IDirect3DBaseTexture9 *&t : g_tex_sent) t = nullptr; // Reset unbinds every texture
    g_fog_table_sent = ~0u;
    g_fog_enable_sent = ~0u;
}

namespace {

// ZERO2_RS_CENSUS=1 (diagnostics): every render state (57-165), texture stage state and pixel shader field value the
// game draws with, first seen per value, then counts in the log every 3000 draws. Shows which Xbox-only states a scene
// really uses (the port translates only some of them to Direct3D 9).
void census(bool ps, bool prog)
{
    static int on = -1;
    if (on < 0) {
        char v[8] = {};
        on = GetEnvironmentVariableA("ZERO2_RS_CENSUS", v, sizeof v) && v[0] == '1';
    }
    if (!on) return;
    static std::map<uint64_t, uint32_t> seen; // (kind << 48 | index << 32 | value) -> draws
    static uint32_t draws;
    auto note = [](uint32_t kind, uint32_t index, uint32_t value) {
        uint64_t k = (uint64_t)kind << 48 | (uint64_t)index << 32 | value;
        if (seen[k]++ == 0) logf("[census] %s %u = 0x%x (first at draw %u)", kind == 0 ? "rs" : kind == 1 ? "tss0" : kind == 2 ? "tss1" : kind == 3 ? "tss2" : kind == 4 ? "tss3" : "psh", index, value, draws);
    };
    const uint32_t *rs = render_state();
    for (uint32_t i = 57; i < XRS_MAX; i++) note(0, i, rs[i]);
    for (int s = 0; s < 4; s++) {
        if (!g_st.textures[s] && s > 0) continue;
        const uint32_t *ts = texture_state(s);
        for (uint32_t i = 0; i < 32; i++) note(1 + s, i, ts[i]);
    }
    if (ps) {
        note(5, 42, rs[XRS_PSCOMPAREMODE]);
        note(5, 53, rs[XRS_PSCOMBINERCOUNT] & 0xFFFF00); // flags (count masked out)
        note(5, 136, rs[XRS_PSTEXTUREMODES]);
    }
    note(5, 1000, (ps ? 1 : 0) | (prog ? 2 : 0));
    // draws with an Xbox-only state the port does not translate: what they are (a few per kind and combination)
    uint32_t kill = 0;
    for (int s = 0; s < 4; s++)
        if (g_st.textures[s] && (texture_state(s)[11] & 4)) kill |= 1u << s;
    const uint32_t kinds = (rs[XRS_SOLIDOFFSETENABLE] ? 1u : 0u) | (rs[XRS_SHADOWFUNC] != 0x200 ? 2u : 0u) | (kill ? 4u : 0u) |
                           (rs[XRS_YUVENABLE] ? 8u : 0u);
    if (kinds) {
        uint32_t fmt[4] = {};
        for (int s = 0; s < 4; s++)
            if (auto *t = (PixelContainer *)g_st.textures[s]) fmt[s] = (t->Format >> 8) & 0xFF;
        static std::map<std::string, int> shown;
        char key[200];
        snprintf(key, sizeof key, "kinds %x kill %x vs %x ps %s fmt %02x %02x %02x %02x atest %u/%x/%u blend %u %x/%x zw %u zf %x off %g/%g shadow %x",
                 kinds, kill, g_st.vertex_shader, ps ? "yes" : "no", fmt[0], fmt[1], fmt[2], fmt[3], rs[XRS_ALPHATESTENABLE], rs[XRS_ALPHAFUNC],
                 rs[XRS_ALPHAREF], rs[XRS_ALPHABLENDENABLE], rs[XRS_SRCBLEND], rs[XRS_DESTBLEND], rs[XRS_ZWRITEENABLE], rs[XRS_ZFUNC],
                 *(const float *)&rs[XRS_POLYGONOFFSETZSLOPESCALE], *(const float *)&rs[XRS_POLYGONOFFSETZOFFSET], rs[XRS_SHADOWFUNC]);
        if (shown[key]++ < 1)
            logf("[census] draw %u: %s from %s", draws, key, game_callers((const uint32_t *)_AddressOfReturnAddress()).c_str());
    }
    if (++draws % 3000 == 0) logf("[census] %u draws, %zu distinct values", draws, seen.size());
}

bool begin_draw(DrawCtx &ctx)
{
    IDirect3DDevice9 *d = host3d::dev();
    if (!d) return false;
    census(g_st.pixel_shader != 0, !vs_is_fvf(g_st.vertex_shader));
    g_draw_serial++;
    note_target_written(g_draw_serial);
    apply_render_states(d);
    bool ps = g_st.pixel_shader != 0;
    apply_texture_stages(d, !ps); // may copy a render target (outside the scene) first
    host3d::begin_scene();
    uint32_t h = g_st.vertex_shader;
    if (vs_is_fvf(h)) {
        if (h) {
            set_vs(d, nullptr, nullptr);
            set_fvf(d, h);
            apply_fvf_texture_scale(d, (h & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW);
            ctx.path = Path::Fvf;
            ctx.fvf = h;
        }
    } else if (VertexShader *vs = vs_from_handle(h)) {
        if (IDirect3DVertexShader9 *hv = vs_host_shader(vs)) {
            set_vs(d, hv, vs->def_mask);
            upload_vs_constants(d);
            ctx.path = Path::Prog;
            ctx.vs = vs;
        }
    }
    if (ctx.path == Path::None) {
        g_st.draws_skipped++;
        return false;
    }
    // A game pixel shader applies fog itself (FOG.a, see nv2a_psh). With a vertex shader the factor reaches it
    // in TEXCOORD4 and the device's fog stays off; with fixed-function vertices the device's fog stands in.
    const bool fog_in_ps = ps && ctx.path == Path::Prog;
    IDirect3DPixelShader9 *hps = ps ? ps_host_shader(fog_in_ps) : nullptr;
    set_ps(d, hps);
    if (hps) upload_ps_constants(d);
    else if (ps) apply_pixel_shader_fallback(d);
    DWORD fog_enable = render_state()[XRS_FOGENABLE] != 0 && !(hps && fog_in_ps);
    if (fog_enable != g_fog_enable_sent) {
        d->SetRenderState(D3DRS_FOGENABLE, fog_enable);
        g_fog_enable_sent = fog_enable;
    }
    // Vertex shaders compute the fog factor themselves (oFog -> table function): D3D9 vertex fog.
    DWORD fog_table = ctx.path == Path::Prog ? D3DFOG_NONE : render_state()[XRS_FOGTABLEMODE];
    if (fog_table != g_fog_table_sent) {
        d->SetRenderState(D3DRS_FOGTABLEMODE, fog_table);
        g_fog_table_sent = fog_table;
    }
    g_st.draws++;
    return true;
}

} // namespace

// Draws the driver refused (D3DERR_INVALIDCALL and the like): that geometry is missing from the picture. Logged with
// what was set, a few at first and then counted, for reports from other machines (drivers differ in what they accept).
std::atomic<uint32_t> g_draw_failures;
void note_draw_failure(HRESULT hr, const char *what, uint32_t prim, uint32_t count, uint32_t stride)
{
    uint32_t n = ++g_draw_failures;
    if (n <= 12 || (n & (n - 1)) == 0)
        logc("[d3d] %s failed 0x%08lx (#%u): prim %u count %u stride %u, vs 0x%x ps 0x%x, frame %u", what, (unsigned long)hr, n,
             prim, count, stride, g_st.vertex_shader, g_st.pixel_shader, g_frame_count.load() + 1);
}

namespace {

void draw_up(uint32_t xprim, uint32_t verts, const void *data, uint32_t stride)
{
    Prim p = conv_prim(xprim, verts);
    if (!p.count) return;
    perf::add_draw(verts, verts * stride);
    IDirect3DDevice9 *d = host3d::dev();
    HRESULT hr;
    if (p.quads)
        hr = d->DrawIndexedPrimitiveUP(p.type, 0, verts, p.count, quad_indices(verts / 4), D3DFMT_INDEX16, data, stride);
    else
        hr = d->DrawPrimitiveUP(p.type, p.count, data, stride);
    if (FAILED(hr)) note_draw_failure(hr, "DrawPrimitiveUP", xprim, verts, stride);
}

void draw_indexed_up(uint32_t xprim, uint32_t nidx, const uint16_t *idx, const void *verts, uint32_t stride)
{
    if (!nidx) return;
    uint32_t mn = 0xFFFF, mx = 0;
    for (uint32_t i = 0; i < nidx; i++) {
        if (idx[i] < mn) mn = idx[i];
        if (idx[i] > mx) mx = idx[i];
    }
    Prim p = conv_prim(xprim, nidx);
    if (!p.count) return;
    perf::add_draw(mx - mn + 1, (mx - mn + 1) * stride);
    // Indices are rebased to the first vertex used and the data pointer moved to it, so MinVertexIndex is 0.
    // Microsoft's D3D9 reads only from MinVertexIndex on, but DXVK copies from vertex 0, and verts may point
    // before valid memory (DrawIndexedVertices passes the converted block minus mn vertices).
    const uint16_t base = (uint16_t)mn;
    if (p.quads) {
        g_tmp_indices.resize(p.count * 3);
        for (uint32_t q = 0; q < nidx / 4; q++) {
            const uint16_t *s = idx + q * 4;
            uint16_t *o = &g_tmp_indices[q * 6];
            o[0] = s[0] - base; o[1] = s[1] - base; o[2] = s[2] - base;
            o[3] = s[0] - base; o[4] = s[2] - base; o[5] = s[3] - base;
        }
        idx = g_tmp_indices.data();
    } else if (base) {
        g_tmp_indices.resize(nidx);
        for (uint32_t i = 0; i < nidx; i++) g_tmp_indices[i] = idx[i] - base;
        idx = g_tmp_indices.data();
    }
    HRESULT hr = host3d::dev()->DrawIndexedPrimitiveUP(p.type, 0, mx - mn + 1, p.count, idx, D3DFMT_INDEX16,
                                                       (const uint8_t *)verts + (size_t)mn * stride, stride);
    if (FAILED(hr)) note_draw_failure(hr, "DrawIndexedPrimitiveUP", xprim, nidx, stride);
}

const uint8_t *stream_data(uint32_t stream)
{
    VertexBuffer *vb = g_st.streams[stream].vb;
    return vb ? (const uint8_t *)phys_to_virt(vb->Data) + g_st.streams[stream].offset : nullptr;
}

// --uv-log: for each sprite of a 2D draw, the texels it samples from stage 0's texture, one line per new
// (texture, rectangle): "frame hash w h format linear u0 v0 u1 v1 x0 y0 x1 y1 data". The hash is FNV-1a of the
// texture's first min(w*h, 4096) bytes as they are in memory (a P8 texture's swizzled indices, as in its file), so
// a texture audit can tell which texture of which file it was. Sprites: quads of a quad list, six or three
// vertices of a triangle list, a whole strip/fan/polygon.
struct UvLog {
    FILE *f = nullptr;
    std::unordered_map<uint64_t, bool> seen;
    std::unordered_map<uint32_t, uint32_t> per_texture; // rectangles logged per texture (animated sheets: capped)
    bool failed = false;
};
UvLog g_uvlog;

// vtx(i, out): Xbox screen x, y and stage 0's u, v of vertex i (of the index list when there is one)
template <class Vtx> void uv_log_draw(uint32_t xprim, uint32_t count, const Vtx &vtx)
{
    if (g_uvlog.failed || !count) return;
    Resource *r = g_st.textures[0];
    if (!r || (resource_type(r) != RTYPE_TEXTURE && resource_type(r) != RTYPE_SURFACE)) return;
    auto *pc = (PixelContainer *)r;
    if (!pc->Data) return;
    if (!g_uvlog.f) {
        g_uvlog.f = _wfsopen(g_cfg.uv_log.c_str(), L"w", _SH_DENYNO); // readable while the game runs
        if (!g_uvlog.f) {
            logf("--uv-log: cannot write %ls", g_cfg.uv_log.c_str());
            g_uvlog.failed = true;
            return;
        }
    }
    uint32_t w, h, dd, l;
    pixel_container_dims(pc, &w, &h, &dd, &l);
    const bool linear = pc->Size != 0;
    const uint8_t *data = (const uint8_t *)phys_to_virt(pc->Data);
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0, n = std::min<uint32_t>(w * h, 4096); i < n; i++) hash = (hash ^ data[i]) * 16777619u;
    uint32_t group = count;
    if (xprim == 8) group = 4;                          // quad list
    else if (xprim == 5) group = count % 6 == 0 ? 6 : 3; // triangle list
    else if (xprim < 5) return;                          // points and lines
    for (uint32_t g = 0; g + group <= count; g += group) {
        float lo[4] = {INFINITY, INFINITY, INFINITY, INFINITY}, hi[4] = {-INFINITY, -INFINITY, -INFINITY, -INFINITY};
        for (uint32_t i = g; i < g + group; i++) {
            float v[4];
            vtx(i, v);
            for (int c = 0; c < 4; c++) {
                lo[c] = std::min(lo[c], v[c]);
                hi[c] = std::max(hi[c], v[c]);
            }
        }
        float su = linear ? 1.0f : (float)w, sv = linear ? 1.0f : (float)h;
        float u0 = lo[2] * su, v0 = lo[3] * sv, u1 = hi[2] * su, v1 = hi[3] * sv;
        if (!(u1 >= u0 && v1 >= v0)) continue; // NaN
        auto q = [](float x) { return (uint64_t)(int64_t)std::lround(x * 2.0f) & 0xFFF; };
        uint64_t key = (uint64_t)hash << 32 ^ (q(u0) | q(v0) << 12 | q(u1) << 24 | q(v1) << 36) ^ (uint64_t)w << 48;
        if (g_uvlog.seen.emplace(key, true).second && ++g_uvlog.per_texture[hash] <= 256) {
            fprintf(g_uvlog.f, "%u %08x %u %u 0x%02x %d %.2f %.2f %.2f %.2f %.1f %.1f %.1f %.1f 0x%08x\n",
                    g_frame_count.load() + 1, hash, w, h, (pc->Format >> FMT_FORMAT_SHIFT) & 0xFF, linear ? 1 : 0,
                    u0, v0, u1, v1, lo[0], lo[1], hi[0], hi[1], pc->Data);
            fflush(g_uvlog.f);
        }
    }
}

// The offset (in floats) of stage 0's texture coordinates in an FVF vertex, or -1
int fvf_uv0(uint32_t fvf, uint32_t stride)
{
    uint32_t ntex = (fvf >> 8) & 0xF, off = 4 + ((fvf & D3DFVF_DIFFUSE) ? 1 : 0) + ((fvf & D3DFVF_SPECULAR) ? 1 : 0);
    uint32_t k0 = texture_state(0)[28] & 0xF;
    if (k0 >= ntex) return -1;
    for (uint32_t k = 0; k < k0; k++) {
        uint32_t f = (fvf >> (16 + 2 * k)) & 3;
        off += f == 0 ? 2 : f == 1 ? 3 : f == 2 ? 4 : 1;
    }
    uint32_t f0 = (fvf >> (16 + 2 * k0)) & 3;
    if (f0 == 3 || (off + 2) * 4 > stride) return -1; // one coordinate
    return (int)off;
}

// An XYZRHW FVF draw from vertex data (indices optional)
void uv_log_fvf(const DrawCtx &ctx, uint32_t xprim, const uint8_t *base, uint32_t count, uint32_t stride,
                const uint16_t *idx = nullptr)
{
    if (g_cfg.uv_log.empty() || ctx.path != Path::Fvf || (ctx.fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || !base) return;
    int uv = fvf_uv0(ctx.fvf, stride);
    if (uv < 0) return;
    uv_log_draw(xprim, count, [&](uint32_t i, float *o) {
        const float *p = (const float *)(base + (size_t)(idx ? idx[i] : i) * stride);
        o[0] = p[0];
        o[1] = p[1];
        o[2] = p[uv];
        o[3] = p[uv + 1];
    });
}

} // namespace

// Pre-transformed (XYZRHW) vertices carry Xbox screen pixels, but host render targets are scale_x/y() times
// larger: copy vertices [first, first+count) with x/y scaled. Returns a pointer usable with the original
// indices (the copy offset by -first vertices); other paths get `data` back unchanged.
std::vector<uint8_t> g_rhw;
const uint8_t *scale_rhw(const DrawCtx &ctx, const void *data, uint32_t first, uint32_t count, uint32_t stride)
{
    // Texture coordinates of linear textures are texels on the NV2A, and Direct3D 9 applies no texture transform
    // to pre-transformed vertices: divide them by the texture size here (genma-pc's fix; FF2 draws its movie
    // frames, a 640x448 YUY2 texture, with 0..640 / 0..448).
    auto *src = (const uint8_t *)data;
    if (ctx.path != Path::Fvf || (ctx.fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW || !src) return src;
    float sx = target_scale_x(), sy = target_scale_y();
    struct TexScale {
        uint32_t off; // in floats
        float u, v;
    } ts[4];
    uint32_t nts = 0, ntex = (ctx.fvf >> 8) & 0xF, off = 4 + ((ctx.fvf & D3DFVF_DIFFUSE) ? 1 : 0) + ((ctx.fvf & D3DFVF_SPECULAR) ? 1 : 0);
    uint32_t set_off[8] = {}, set_size[8] = {};
    for (uint32_t k = 0; k < ntex && k < 8; k++) {
        uint32_t f = (ctx.fvf >> (16 + 2 * k)) & 3;
        set_off[k] = off;
        set_size[k] = f == 0 ? 2 : f == 1 ? 3 : f == 2 ? 4 : 1;
        off += set_size[k];
    }
    for (int s = 0; s < 4; s++) {
        float u, v;
        linear_texture_scale(s, &u, &v);
        uint32_t k = texture_state(s)[28] & 0xF; // TEXCOORDINDEX
        if ((u == 1.0f && v == 1.0f) || k >= ntex || k >= 8 || set_size[k] < 2) continue;
        bool dup = false;
        for (uint32_t i = 0; i < nts; i++) dup |= ts[i].off == set_off[k];
        if (!dup) ts[nts++] = {set_off[k], u, v};
    }
    if (sx == 1 && sy == 1 && !nts) return src;
    perf::Scope perf_scope(perf::kConvert);
    g_rhw.assign(src + (size_t)first * stride, src + (size_t)(first + count) * stride);
    for (uint32_t v = 0; v < count; v++) {
        float *p = (float *)&g_rhw[(size_t)v * stride];
        p[0] *= sx;
        p[1] *= sy;
        for (uint32_t i = 0; i < nts; i++) {
            p[ts[i].off] *= ts[i].u;
            p[ts[i].off + 1] *= ts[i].v;
        }
    }
    return g_rhw.data() - (size_t)first * stride;
}

// ---- HLE draw functions ----

void __stdcall D3DDevice_DrawVerticesUP(uint32_t PrimitiveType, uint32_t VertexCount, const void *pVertexStreamZeroData,
                                        uint32_t VertexStreamZeroStride)
{
    DTRACE("%u, %u, %p, %u", PrimitiveType, VertexCount, pVertexStreamZeroData, VertexStreamZeroStride);
    pb_flush();
    perf::Scope perf_scope(perf::kDraw);
    DrawCtx ctx;
    if (!begin_draw(ctx)) return;
    if (ctx.path == Path::Prog) {
        uint32_t stride = convert_vertices(ctx.vs, 0, VertexCount, (const uint8_t *)pVertexStreamZeroData, VertexStreamZeroStride);
        squeeze_2d(ctx.vs, VertexCount);
        debug_draw("DrawVerticesUP", ctx, PrimitiveType, VertexCount, g_conv.data(), stride / 4);
        set_decl(host3d::dev(), decl_for(ctx.vs));
        draw_up(PrimitiveType, VertexCount, g_conv.data(), stride);
        return;
    }
    debug_draw("DrawVerticesUP", ctx, PrimitiveType, VertexCount, (const float *)pVertexStreamZeroData, VertexStreamZeroStride / 4);
    uv_log_fvf(ctx, PrimitiveType, (const uint8_t *)pVertexStreamZeroData, VertexCount, VertexStreamZeroStride);
    draw_up(PrimitiveType, VertexCount, scale_rhw(ctx, pVertexStreamZeroData, 0, VertexCount, VertexStreamZeroStride),
            VertexStreamZeroStride);
}

void __stdcall D3DDevice_DrawVertices(uint32_t PrimitiveType, uint32_t StartVertex, uint32_t VertexCount)
{
    DTRACE("%u, %u, %u", PrimitiveType, StartVertex, VertexCount);
    pb_flush();
    perf::Scope perf_scope(perf::kDraw);
    DrawCtx ctx;
    if (!begin_draw(ctx)) return;
    if (ctx.path == Path::Prog) {
        uint32_t stride = convert_vertices(ctx.vs, StartVertex, VertexCount, nullptr, 0);
        debug_draw("DrawVertices", ctx, PrimitiveType, VertexCount, g_conv.data(), stride / 4);
        set_decl(host3d::dev(), decl_for(ctx.vs));
        draw_up(PrimitiveType, VertexCount, g_conv.data(), stride);
        return;
    }
    debug_draw("DrawVertices", ctx, PrimitiveType, VertexCount, nullptr, 0);
    const uint8_t *base = stream_data(0);
    uint32_t stride = g_st.streams[0].stride;
    if (!base || !stride) return;
    uv_log_fvf(ctx, PrimitiveType, base + (size_t)StartVertex * stride, VertexCount, stride);
    draw_up(PrimitiveType, VertexCount, scale_rhw(ctx, base, StartVertex, VertexCount, stride) + (size_t)StartVertex * stride, stride);
}

// --debug-frame: for indexed draws whose declaration has a packed normal (NORMPACKED3), write indices,
// positions and the raw normal dwords to a CSV, to check the normal decoding against the geometry.
void dump_packed_normal_geometry(const VertexShader *vs, uint32_t prim, uint32_t count, const uint16_t *idx, uint32_t mn, uint32_t mx)
{
    const VertexElement *pos = nullptr, *nrm = nullptr;
    for (uint32_t i = 0; i < vs->num_elements; i++) {
        if (vs->elements[i].reg == 0) pos = &vs->elements[i];
        if (vs->elements[i].xtype == 0x16) nrm = &vs->elements[i];
    }
    if (!pos || !nrm || pos->xtype != 0x32 || g_cfg.screenshot_dir.empty()) return;
    char name[64];
    snprintf(name, sizeof name, "\\f%u_d%u_geom.csv", g_frame_count.load() + 1, g_draw_serial);
    FILE *f = _wfopen((g_cfg.screenshot_dir + widen(name)).c_str(), L"w");
    if (!f) return;
    fprintf(f, "prim,%u\n", prim);
    for (uint32_t i = 0; i < count && i < 3000; i++) fprintf(f, "i,%u\n", idx[i]);
    auto data = [&](const VertexElement *e) {
        const uint8_t *b = stream_data(e->stream);
        uint32_t st = g_st.streams[e->stream].stride ? g_st.streams[e->stream].stride : vs->stream_stride[e->stream];
        return std::make_pair(b, st);
    };
    auto [pb, ps] = data(pos);
    auto [nb, ns] = data(nrm);
    if (pb && nb)
        for (uint32_t v = mn; v <= mx && v < mn + 4000; v++) {
            float p[3];
            uint32_t n;
            memcpy(p, pb + (size_t)v * ps + pos->offset, 12);
            memcpy(&n, nb + (size_t)v * ns + nrm->offset, 4);
            fprintf(f, "v,%u,%g,%g,%g,0x%08x\n", v, p[0], p[1], p[2], n);
        }
    fclose(f);
}

#include "sm2_island_shore.h"

// Four ocean sections meet the streamed Manhattan terrain. Continue their real
// inner rim just below land; the outer ocean and detached ponds have no strip.
static void island_water_edge(const VertexShader *vs, uint32_t count, uint32_t first, uint32_t last, uint32_t stride)
{
    if (!g_cfg.known_build || first || stride>256) return;
    const ShoreModel *model=nullptr;
    for (const auto &part : island_shore)
        if (part.count==count && part.last==last) { model=&part; break; }
    if (!model) return;
    unsigned pos=vs->num_elements, uv=vs->num_elements;
    for (unsigned i=0;i<vs->num_elements;++i) {
        if (vs->elements[i].reg==0) pos=i;
        if (vs->elements[i].offset==16 && vs->elements[i].stream==0) uv=i;
    }
    if (pos==vs->num_elements) return;
    const unsigned xyz=4*pos, step=stride/sizeof(float);
    const float *signature=g_conv.data()+xyz;
    if (fabsf(signature[0]-model->x)>.02f || fabsf(signature[2]-model->z)>.02f || fabsf(signature[1])>.002f) return;
    static_assert(_countof(shore_296)<=20 && _countof(shore_256)<=20 && _countof(shore_205)<=20 && _countof(shore_247)<=20);
    float vertices[2*20*64];
    for (unsigned i=0;i<model->n;++i) {
        const auto &rim=model->rim[i];
        const float *original=g_conv.data()+rim.index*step;
        // The native XBXM strips wind toward -Y in the game's X/Z plane.
        float *inland=vertices+2*i*step, *edge=inland+step;
        memcpy(edge,original,stride);
        memcpy(inland,original,stride);
        inland[xyz]+=rim.dx; inland[xyz+2]+=rim.dz;
        inland[xyz+1]-=1.f;
        if (uv<vs->num_elements) { inland[4*uv]+=rim.du; inland[4*uv+1]+=rim.dv; }
    }
    draw_up(6,2*model->n,vertices,stride);
}

// Under the ocean there is nothing: wherever the sections and the streamed coast leave a gap, the clear colour shows
// through as a black band below the water (the strips above cover the 56 rim edges found on 12-06; other street ends
// still showed it). Once a frame, before the first section drawn, a plane 1.5 units under the water goes down with
// that section's own shader, state and texture. The water is opaque and writes depth, so the plane stays hidden under
// it and under the land and shows only through the gaps; the strips dip to -1 and stay over it.
// The plane is a 32 x 32 grid: one quad 24000 units wide drifted in depth far off (patches over the river seen from
// the map's 1,500 m camera). It is left out while the full-screen map is up or moving: the map's city then lost the
// lower part of its buildings behind it (still at -20, not at -500).
// Tests: SM2_OCEAN_FLOOR=0 leaves it out, SM2_SHORE_STRIPS=0 the strips (to see the gaps again).
static bool env_off(const char *name)
{
    char v[8] = {};
    return GetEnvironmentVariableA(name, v, sizeof v) && v[0] == '0';
}
static void ocean_floor(const VertexShader *vs, uint32_t count, uint32_t first, uint32_t last, uint32_t stride)
{
    static const bool off = env_off("SM2_OCEAN_FLOOR");
    static uint32_t drawn = ~0u;
    const uint32_t frame = g_frame_count.load();
    if (off || !g_cfg.known_build || first || stride > 256 || drawn == frame || sm2map::open()) return;
    // the five sections of CITY/S_OCEANA: the four of the strips and the Central Park pond (first vertex x, z)
    float sx = -552.6875f, sz = 36.92031f;
    bool section = count == 77 && last == 45;
    for (const auto &part : island_shore)
        if (part.count == count && part.last == last) { section = true; sx = part.x; sz = part.z; }
    if (!section) return;
    unsigned pos = vs->num_elements, uv = vs->num_elements;
    for (unsigned i = 0; i < vs->num_elements; ++i) {
        if (vs->elements[i].reg == 0) pos = i;
        if (vs->elements[i].offset == 16 && vs->elements[i].stream == 0) uv = i;
    }
    if (pos == vs->num_elements) return;
    const unsigned xyz = 4 * pos, step = stride / sizeof(float);
    const float *v = g_conv.data();
    if (fabsf(v[xyz] - sx) > .02f || fabsf(v[xyz + 2] - sz) > .02f || fabsf(v[xyz + 1]) > .002f) return;
    // texture coordinates on a plane fitted through the section's own (least squares in x, z): the water's texture
    // repeats, and the fit only shows in the gaps
    double m[3][3] = {}, bu[3] = {}, bv[3] = {};
    for (uint32_t i = 0; i <= last && uv < vs->num_elements; ++i) {
        const float *p = v + i * step;
        const double r[3] = {p[xyz], p[xyz + 2], 1.0};
        for (int a = 0; a < 3; ++a) {
            for (int b = 0; b < 3; ++b) m[a][b] += r[a] * r[b];
            bu[a] += r[a] * p[4 * uv];
            bv[a] += r[a] * p[4 * uv + 1];
        }
    }
    double cu[3] = {0, 0, v[4 * uv]}, cv[3] = {0, 0, v[4 * uv + 1]};
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0]) +
                       m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (uv < vs->num_elements && fabs(det) > 1e-6) {
        for (int k = 0; k < 3; ++k) { // Cramer's rule: column k replaced by the right-hand side
            double mu[3][3], mv[3][3];
            for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b) {
                    mu[a][b] = b == k ? bu[a] : m[a][b];
                    mv[a][b] = b == k ? bv[a] : m[a][b];
                }
            auto d3 = [](double q[3][3]) {
                return q[0][0] * (q[1][1] * q[2][2] - q[1][2] * q[2][1]) - q[0][1] * (q[1][0] * q[2][2] - q[1][2] * q[2][0]) +
                       q[0][2] * (q[1][0] * q[2][1] - q[1][1] * q[2][0]);
            };
            cu[k] = d3(mu) / det;
            cv[k] = d3(mv) / det;
        }
    }
    constexpr float R = 12000; // past the sections (+-8728) and the far clip (10000)
    constexpr int N = 32;      // cells a side (750 units)
    static std::vector<float> grid;
    static std::vector<uint16_t> index;
    grid.resize((size_t)(N + 1) * (N + 1) * step);
    if (index.empty())
        for (int j = 0; j < N; ++j)
            for (int i = 0; i < N; ++i) {
                const uint16_t a = uint16_t(j * (N + 1) + i), b = uint16_t(a + 1), c = uint16_t(a + N + 1), e = uint16_t(c + 1);
                index.insert(index.end(), {a, b, c, b, e, c});
            }
    float *q = grid.data();
    for (int j = 0; j <= N; ++j)
        for (int i = 0; i <= N; ++i, q += step) {
            const float x = -R + i * (2 * R / N), z = -R + j * (2 * R / N);
            memcpy(q, v, stride);
            q[xyz] = x;
            q[xyz + 1] = -1.5f;
            q[xyz + 2] = z;
            if (uv < vs->num_elements) {
                q[4 * uv] = (float)(cu[0] * x + cu[1] * z + cu[2]);
                q[4 * uv + 1] = (float)(cv[0] * x + cv[1] * z + cv[2]);
            }
        }
    IDirect3DDevice9 *d = host3d::dev();
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE); // seen from above, or from below when the camera dips under
    draw_indexed_up(5, (uint32_t)index.size(), index.data(), grid.data(), stride);
    d->SetRenderState(D3DRS_CULLMODE, conv_cull(render_state()[XRS_CULLMODE]));
    drawn = frame;
}

void __stdcall D3DDevice_DrawIndexedVertices(uint32_t PrimitiveType, uint32_t VertexCount, const uint16_t *pIndexData)
{
    DTRACE("%u, %u, %p", PrimitiveType, VertexCount, pIndexData);
    pb_flush();
    perf::Scope perf_scope(perf::kDraw);
    DrawCtx ctx;
    if (!begin_draw(ctx) || !pIndexData || !VertexCount) return;
    if (ctx.path == Path::Prog) {
        uint32_t mn = 0xFFFF, mx = 0;
        for (uint32_t i = 0; i < VertexCount; i++) {
            if (pIndexData[i] < mn) mn = pIndexData[i];
            if (pIndexData[i] > mx) mx = pIndexData[i];
        }
        uint32_t stride = convert_vertices(ctx.vs, mn, mx - mn + 1, nullptr, 0);
        debug_draw("DrawIndexedVertices", ctx, PrimitiveType, VertexCount, g_conv.data(), stride / 4);
        if (debug_frame_active() && !g_cfg.debug_frame_end) // single debug frames only (ranges stay fast)
            dump_packed_normal_geometry(ctx.vs, PrimitiveType, VertexCount, pIndexData, mn, mx);
        set_decl(host3d::dev(), decl_for(ctx.vs));
        if (PrimitiveType==6 && (VertexCount==205 || VertexCount==247 || VertexCount==256 || VertexCount==296 || VertexCount==77)) {
            ocean_floor(ctx.vs,VertexCount,mn,mx,stride);
            static const bool strips=!env_off("SM2_SHORE_STRIPS");
            if (strips && VertexCount!=77) island_water_edge(ctx.vs,VertexCount,mn,mx,stride);
        }
        // indices refer to vertex 0: point the data "mn vertices before" the converted block
        draw_indexed_up(PrimitiveType, VertexCount, pIndexData, (const uint8_t *)g_conv.data() - (size_t)mn * stride, stride);
        return;
    }
    const uint8_t *base = stream_data(0);
    uint32_t stride = g_st.streams[0].stride;
    if (!base || !stride) return;
    if (ctx.path == Path::Fvf && (ctx.fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW) {
        uint32_t mn = 0xFFFF, mx = 0;
        for (uint32_t i = 0; i < VertexCount; i++) {
            mn = pIndexData[i] < mn ? pIndexData[i] : mn;
            mx = pIndexData[i] > mx ? pIndexData[i] : mx;
        }
        uv_log_fvf(ctx, PrimitiveType, base, VertexCount, stride, pIndexData);
        base = scale_rhw(ctx, base, mn, mx - mn + 1, stride);
    }
    draw_indexed_up(PrimitiveType, VertexCount, pIndexData, base, stride);
}

// ---- push-buffer draws (immediate mode / inline arrays) ----

void draw_immediate(uint32_t prim, const float *verts, uint32_t count, uint32_t attr_mask)
{
    perf::Scope perf_scope(perf::kDraw);
    DrawCtx ctx;
    if (!begin_draw(ctx)) return;
    if (ctx.path == Path::Prog) { // the 16 attribute slots are exactly the shader's v0-v15
        debug_draw("immediate", ctx, prim, count, verts, 64);
        uint32_t mask = (attr_mask | vs_input_mask(ctx.vs) | 1u) & 0xFFFF, n = 0;
        uint8_t slot[16];
        for (uint32_t i = 0; i < 16; i++)
            if (mask & (1u << i)) slot[n++] = (uint8_t)i;
        if (n == 16) { // every slot: no smaller layout (not seen so far)
            KNOTE_ONCE("immediate-mode draw with all 16 attributes (256-byte vertices)");
            set_decl(host3d::dev(), decl_imm16());
            draw_up(prim, count, verts, 256);
            return;
        }
        KNOTE_ONCE("immediate-mode draws send %u of 16 attributes (mask 0x%x, %u-byte vertices)", n, mask, n * 16);
        if (g_imm_pack.size() < (size_t)count * n * 4) g_imm_pack.resize((size_t)count * n * 4);
        float *o = g_imm_pack.data();
        for (uint32_t v = 0; v < count; v++)
            for (uint32_t k = 0; k < n; k++, o += 4) memcpy(o, verts + v * 64 + slot[k] * 4, 16);
        set_decl(host3d::dev(), decl_imm(mask));
        draw_up(prim, count, g_imm_pack.data(), n * 16);
        return;
    }
    uint32_t fvf = ctx.fvf;
    uint32_t k0 = texture_state(0)[28] & 0xF;
    int uv0 = k0 < ((fvf >> 8) & 0xF) ? (int)(9 + k0) * 4 : -1;
    if (!g_cfg.uv_log.empty() && (fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW && uv0 >= 0)
        uv_log_draw(prim, count, [&](uint32_t i, float *o) {
            const float *a = verts + i * 64;
            o[0] = a[0];
            o[1] = a[1];
            o[2] = a[uv0];
            o[3] = a[uv0 + 1];
        });
    // Rebuild the vertices in the current FVF layout from the 16 attribute slots
    // (0 position, 2 normal, 3 diffuse, 4 specular, 9.. texture coordinates).
    uint32_t stride = fvf_stride(fvf);
    std::vector<uint8_t> buf(stride * count);
    for (uint32_t v = 0; v < count; v++) {
        const float(*a)[4] = (const float(*)[4])(verts + v * 64);
        uint8_t *o = &buf[v * stride];
        auto putf = [&](float f) { memcpy(o, &f, 4); o += 4; };
        auto putc = [&](const float *c) {
            auto b = [](float x) { int i = (int)(x * 255.0f + 0.5f); return (uint32_t)(i < 0 ? 0 : i > 255 ? 255 : i); };
            uint32_t col = b(c[3]) << 24 | b(c[0]) << 16 | b(c[1]) << 8 | b(c[2]);
            memcpy(o, &col, 4);
            o += 4;
        };
        switch (fvf & D3DFVF_POSITION_MASK) {
        case D3DFVF_XYZRHW: // Xbox screen pixels -> render scale
            putf(a[0][0] * target_scale_x()); putf(a[0][1] * target_scale_y()); putf(a[0][2]); putf(a[0][3]);
            break;
        default: putf(a[0][0]); putf(a[0][1]); putf(a[0][2]); break;
        }
        if (fvf & D3DFVF_NORMAL) { putf(a[2][0]); putf(a[2][1]); putf(a[2][2]); }
        if (fvf & D3DFVF_DIFFUSE) putc(a[3]);
        if (fvf & D3DFVF_SPECULAR) putc(a[4]);
        uint32_t tc = (fvf >> 8) & 0xF;
        for (uint32_t i = 0; i < tc; i++) {
            static const uint32_t n[4] = {2, 3, 4, 1};
            uint32_t k = n[(fvf >> (16 + 2 * i)) & 3];
            for (uint32_t c = 0; c < k; c++) putf(a[9 + i][c]);
        }
    }
    draw_up(prim, count, buf.data(), stride);
}

void draw_inline_array(uint32_t prim, const uint32_t *data, uint32_t dwords)
{
    perf::Scope perf_scope(perf::kDraw);
    DrawCtx ctx;
    if (!begin_draw(ctx)) return;
    if (ctx.path == Path::Prog) { // inline data uses the stream-0 layout of the declaration
        uint32_t in_stride = ctx.vs->stream_stride[0];
        if (!in_stride) return;
        uint32_t count = dwords * 4 / in_stride;
        uint32_t stride = convert_vertices(ctx.vs, 0, count, (const uint8_t *)data, in_stride);
        squeeze_2d(ctx.vs, count);
        debug_draw("inline_array", ctx, prim, count, g_conv.data(), stride / 4);
        set_decl(host3d::dev(), decl_for(ctx.vs));
        draw_up(prim, count, g_conv.data(), stride);
        return;
    }
    uint32_t stride = fvf_stride(ctx.fvf);
    if (!stride) return;
    uv_log_fvf(ctx, prim, (const uint8_t *)data, dwords * 4 / stride, stride);
    draw_up(prim, dwords * 4 / stride, scale_rhw(ctx, data, 0, dwords * 4 / stride, stride), stride);
}

// ---- screenshots ----

void screenshot_now(const char *tag)
{
    if (g_cfg.screenshot_dir.empty() || !host3d::dev()) return;
    CreateDirectoryW(g_cfg.screenshot_dir.c_str(), nullptr);
    std::wstring path = g_cfg.screenshot_dir + L"\\" + widen(tag) + L".png";
    bool ok = save_screenshot(path.c_str());
    logf("screenshot %s: %s", narrow(path).c_str(), ok ? "saved" : "FAILED");
}

bool save_screenshot(const wchar_t *path)
{
    IDirect3DDevice9 *d = host3d::dev();
    if (!d) return false;
    IDirect3DSurface9 *bb = nullptr;
    if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) return false;
    RECT frame, pic; // the picture as shown in the window, without black bars
    host3d::frame_layout(&frame, &pic);
    bool ok = save_surface_png(bb, path, false, &pic);
    bb->Release();
    return ok;
}

// A render target surface (32-bit) as PNG: colour (opaque), or with alpha_as_gray its alpha channel;
// only the `crop` rectangle when given.
bool save_surface_png(IDirect3DSurface9 *src, const wchar_t *path, bool alpha_as_gray, const RECT *crop)
{
    IDirect3DDevice9 *d = host3d::dev();
    IDirect3DSurface9 *sys = nullptr;
    D3DSURFACE_DESC desc;
    src->GetDesc(&desc);
    D3DFORMAT format = desc.Format;
    UINT full_w = desc.Width, full_h = desc.Height;
    if (crop) {
        desc.Width = crop->right - crop->left;
        desc.Height = crop->bottom - crop->top;
    }
    bool ok = false;
    if (SUCCEEDED(d->CreateOffscreenPlainSurface(full_w, full_h, format, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(d->GetRenderTargetData(src, sys))) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(sys->LockRect(&lr, crop, D3DLOCK_READONLY))) {
            std::vector<uint8_t> px(desc.Width * desc.Height * 4);
            for (UINT y = 0; y < desc.Height; y++) {
                memcpy(&px[y * desc.Width * 4], (uint8_t *)lr.pBits + y * lr.Pitch, desc.Width * 4);
                for (UINT x = 0; x < desc.Width; x++) {
                    uint8_t *p = &px[(y * desc.Width + x) * 4];
                    if (alpha_as_gray) p[0] = p[1] = p[2] = p[3];
                    p[3] = 0xFF;
                }
            }
            sys->UnlockRect();
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory *f = nullptr;
            IWICStream *st = nullptr;
            IWICBitmapEncoder *enc = nullptr;
            IWICBitmapFrameEncode *fr = nullptr;
            // Written under a temporary name and renamed when complete: a run stopped mid-write (--timeout ends the
            // process at once) leaves no truncated PNG under the real name.
            std::wstring part = std::wstring(path) + L".part";
            if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) &&
                SUCCEEDED(f->CreateStream(&st)) && SUCCEEDED(st->InitializeFromFilename(part.c_str(), GENERIC_WRITE)) &&
                SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc)) &&
                SUCCEEDED(enc->Initialize(st, WICBitmapEncoderNoCache)) && SUCCEEDED(enc->CreateNewFrame(&fr, nullptr)) &&
                SUCCEEDED(fr->Initialize(nullptr)) && SUCCEEDED(fr->SetSize(desc.Width, desc.Height))) {
                WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
                fr->SetPixelFormat(&pf);
                ok = SUCCEEDED(fr->WritePixels(desc.Height, desc.Width * 4, (UINT)px.size(), px.data())) &&
                     SUCCEEDED(fr->Commit()) && SUCCEEDED(enc->Commit());
            }
            if (fr) fr->Release();
            if (enc) enc->Release();
            if (st) st->Release();
            if (f) f->Release();
            if (ok) ok = MoveFileExW(part.c_str(), path, MOVEFILE_REPLACE_EXISTING) != 0;
            if (!ok) DeleteFileW(part.c_str());
        }
    }
    if (sys) sys->Release();
    return ok;
}

} // namespace xd3d
