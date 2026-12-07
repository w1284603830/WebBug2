// HLE replacements for the Xbox D3D8 device API the game calls. Each function keeps the Xbox-side data
// the game reads directly (device object fields, render/texture state arrays) up to date and drives the
// host Direct3D 9 device.
#include "d3d/device.h"
#include "sm2_menu.h"
#include "sm2_uimouse.h"
#include "sm2_webaim.h"

#include "d3d/dispatch.h"
#include "d3d/draw.h"
#include "d3d/host.h"
#include "d3d/nv2a_psh.h"
#include "d3d/pshader.h"
#include "perf.h"
#include "d3d/pushbuf.h"
#include "d3d/rt_sync.h"
#include "d3d/state.h"
#include "d3d/vshader.h"
#include "kernel/kexports.h"
#include "kernel/kmem_watch.h"
#include "xthread.h"

#include "d3d/compiler.h"
#include <mmsystem.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>

std::atomic<uint32_t> g_frame_count;

namespace xd3d {

uint8_t *g_dev;
uint32_t *g_push_base;
uint32_t g_push_dwords;
int g_width = 640, g_height = 480;
HleState g_st;

void apply_color_write(); // draw.cpp: D3DRS_COLORWRITEENABLE from the game's state and the bound target
void user_screenshot();   // below: F12's picture
extern uint32_t g_draw_serial; // draw.cpp: increments per draw

namespace {

constexpr uint32_t PUSH_BYTES = 512 * 1024;
uint32_t g_gpu_time;
std::atomic<bool> g_shot_requested; // request_screenshot: taken at the next Swap
std::atomic<bool> g_user_shot;      // request_user_screenshot (F12): taken at the next Swap
std::mutex g_shot_lock;
std::string g_shot_tag;
Surface *g_backbuffer, *g_depthbuffer;
// The Xbox has two frame buffers: GetBackBuffer2(-1) is the one on screen (the last frame). The game's full-screen
// motion blur (0x25BD10, NGLFRONTBUF via 0x341780) lays it over the new frame. Its host target gets a copy of each
// frame as it is presented (present_backbuffer).
Surface *g_frontbuffer;
Viewport g_requested_viewport = {0, 0, 640, 480, 0.0f, 1.0f}; // as the game last set it (before clamping)
IDirect3DSurface9 *g_host_backbuffer, *g_host_depth;

// Render targets live in host textures keyed by (memory address, width, height), so every Xbox surface or
// texture header over the same memory shares one host texture. That includes the game's back buffer
// (presented at Swap) and the second surface object BLACK creates over the back buffer memory for its
// post-processing composite. Depth buffers are host depth surfaces keyed the same way.
struct HostRT {
    IDirect3DTexture9 *tex = nullptr;
    uint32_t w = 0, h = 0;   // host size (Xbox size x render scale)
    uint32_t xw = 0, xh = 0; // Xbox size
    float sx = 0, sy = 0;    // the scale it was made with (1 for the small post-processing buffers)
    uint32_t epoch = 0;      // times bound for drawing (its contents may have changed since)
    IDirect3DTexture9 *smooth = nullptr; // box-filtered copy for the game's blur taps (scaled small buffers)
    uint32_t smooth_epoch = ~0u, smooth_serial = ~0u;
    uint32_t write_serial = 0; // the draw serial of the last draw or clear into it (the smooth copy is older then)
    rtsync::Record *sync = nullptr; // the game's memory for this target (rt_sync.h); null for the back buffer
};
HostRT *g_cur_hrt; // the bound target's entry (unordered_map entries stay put; reset when the targets are released)
uint64_t mem_key(uint32_t data, uint32_t w, uint32_t h) { return ((uint64_t)data << 24) | ((uint64_t)(w & 0xFFF) << 12) | (h & 0xFFF); }
std::unordered_map<uint64_t, HostRT> g_rts;
struct HostZ {
    IDirect3DTexture9 *tex = nullptr;  // INTZ, so the game can sample its depth buffer (when supported)
    IDirect3DSurface9 *surf = nullptr;
};
std::unordered_map<uint64_t, HostZ> g_zs;
std::unordered_map<uint64_t, IDirect3DTexture9 *> g_zviews; // depth buffers as the game reads them as colour textures
IDirect3DPixelShader9 *g_zview_ps, *g_zfill_ps;
// Which interpretation last wrote a piece of memory. BLACK renders downsampled scene depth as colour into a
// surface and then binds the same memory as the depth buffer of its low-resolution passes.
enum class Owner : uint8_t { None, Color, Depth };
std::unordered_map<uint64_t, Owner> g_owner;
IDirect3DTexture9 *g_cur_rt; // host texture currently bound as render target
std::unordered_map<uint64_t, IDirect3DTexture9 *> g_snapshots; // copies for draws that sample their own target

template <typename T> T &dev_field(uint32_t off) { return *(T *)(g_dev + off); }

// NTSC SDTV modes (standard AV pack). Flags: 0x20 interlaced, 0x100 10x11 pixel aspect ratio. RenderWare's
// driver insists on an exact match of size, bit depth and these flags with what the game asks for
// (640x480, 0x120).
const DisplayMode kModes[] = {
    {640, 480, 60, 0x120, XFMT_LIN_A8R8G8B8},
    {640, 480, 60, 0x120, XFMT_LIN_X8R8G8B8},
    {640, 480, 60, 0x120, XFMT_LIN_R5G6B5},
    {640, 480, 60, 0x120, XFMT_LIN_X1R5G5B5},
    {640, 480, 60, 0x020, XFMT_LIN_A8R8G8B8},
    {640, 480, 60, 0x020, XFMT_LIN_X8R8G8B8},
    {640, 480, 60, 0x020, XFMT_LIN_R5G6B5},
    {640, 480, 60, 0x020, XFMT_LIN_X1R5G5B5},
    {720, 480, 60, 0x020, XFMT_LIN_A8R8G8B8},
    {720, 480, 60, 0x020, XFMT_LIN_X8R8G8B8},
    {720, 480, 60, 0x020, XFMT_LIN_R5G6B5},
    {720, 480, 60, 0x020, XFMT_LIN_X1R5G5B5},
};

Surface *make_surface(uint32_t width, uint32_t height, uint32_t xfmt)
{
    const FormatInfo &fi = format_info(xfmt);
    uint32_t pitch = ((width * fi.bpp / 8) + 63) & ~63u;
    auto *s = (Surface *)xk::ExAllocatePoolWithTag(sizeof(Surface), 'fruS');
    memset(s, 0, sizeof *s);
    void *mem = xk::MmAllocateContiguousMemoryEx(pitch * height, 0, 0xFFFFFFFF, 0x1000, PAGE_READWRITE);
    s->Common = 1 | (RTYPE_SURFACE << COMMON_TYPE_SHIFT) | COMMON_D3DCREATED | COMMON_VIDEOMEMORY;
    s->Data = xk::MmGetPhysicalAddress(mem);
    s->Format = 1 | (xfmt << FMT_FORMAT_SHIFT) | (2u << FMT_DIMENSION_SHIFT) | (1u << FMT_MIPMAP_SHIFT);
    s->Size = (width - 1) | ((height - 1) << SIZE_HEIGHT_SHIFT) | ((pitch / 64 - 1) << SIZE_PITCH_SHIFT);
    return s;
}

void surface_size(const PixelContainer *s, uint32_t *w, uint32_t *h)
{
    uint32_t d, l;
    pixel_container_dims(s, w, h, &d, &l);
}

} // namespace

// Render resolution scale (--scale): host render targets and depth buffers are this many times the Xbox
// size; keys and everything the game sees stay in Xbox pixels. In widescreen the game draws a 16:9 picture
// into its 4:3 buffers (anamorphic), so the host targets are widened by 4/3 as well.
float g_scale_x, g_scale_y; // set at CreateDevice (setup_render_scale), changed at run time by change_render_scale
int g_native_w, g_native_h; // the picture size the native render size was made for
std::atomic<bool> g_render_request{false}; // the menu changed the render-size settings
std::atomic<bool> g_force_rebuild{false};  // re-create the host targets even at the same render size
D3DRECT g_scissor;          // the game's scissor rectangle (Xbox pixels) and whether it is on, to re-apply after a rescale
bool g_scissor_on;

// The render size: --resolution (WxH, H, native) or --scale. x and y are separate factors, so any size works;
// in widescreen a picture with square pixels has x = 4/3 y. Kept within Direct3D 9's 8192 texture limit.
void setup_render_scale(int pic_w, int pic_h)
{
    float aspect = g_cfg.widescreen ? 4.0f / 3.0f : 1.0f, w = (float)g_width, h = (float)g_height;
    float sx = g_cfg.scale * aspect, sy = g_cfg.scale;
    if (g_cfg.render_native && pic_w > 0 && pic_h > 0) {
        sx = pic_w * g_cfg.render_factor / w;
        sy = pic_h * g_cfg.render_factor / h;
    } else if (g_cfg.render_h > 0) {
        sy = g_cfg.render_h / h;
        sx = g_cfg.render_w > 0 ? g_cfg.render_w / w : sy * aspect;
    }
    g_scale_x = std::clamp(sx, 0.5f, 8192.0f / w);
    g_scale_y = std::clamp(sy, 0.5f, 8192.0f / h);
}

float scale_x()
{
    if (!g_scale_x) setup_render_scale(0, 0);
    return g_scale_x;
}
float scale_y()
{
    if (!g_scale_y) setup_render_scale(0, 0);
    return g_scale_y;
}
uint32_t host_w(uint32_t xbox_w) { return (uint32_t)lroundf(xbox_w * scale_x()); }
uint32_t host_h(uint32_t xbox_h) { return (uint32_t)lroundf(xbox_h * scale_y()); }

// The game's small post-processing buffers (glow, light cones, blur: 320x240, 160x120, 80x60, 64x32): targets of
// at most half the back buffer in both directions. Its blur samples them with offsets in their own texels, so at
// 3-4x the size the taps skipped texels and showed a faint grid. By default they stay at the render scale and
// are box-filtered over one Xbox texel before a linear-filtered draw samples them (smoothed_rt); with "Effects at
// original resolution" (g_cfg.effects_native) they keep their Xbox size instead (softer, blockier, like the Xbox).
bool small_buffer(uint32_t xw, uint32_t xh) { return xw * 2 <= (uint32_t)g_width && xh * 2 <= (uint32_t)g_height; }
bool native_size(uint32_t xw, uint32_t xh) { return g_cfg.effects_native && small_buffer(xw, xh); }

// The scale of the bound render target (viewport, scissor, clear rectangles, pre-transformed vertices).
float g_cur_sx, g_cur_sy;
float target_scale_x() { return g_cur_sx ? g_cur_sx : scale_x(); }
float target_scale_y() { return g_cur_sy ? g_cur_sy : scale_y(); }

// The bound render target's size in Xbox pixels, its memory and whether it is the back buffer (widescreen.cpp).
void target_info(uint32_t *w, uint32_t *h, uint32_t *data, bool *back)
{
    uint32_t rw = (uint32_t)g_width, rh = (uint32_t)g_height;
    if (g_st.render_target && g_st.render_target != g_backbuffer) surface_size(g_st.render_target, &rw, &rh);
    *w = rw;
    *h = rh;
    *data = g_st.render_target ? g_st.render_target->Data : 0;
    *back = !g_st.render_target || g_st.render_target == g_backbuffer;
}

namespace {

// An Xbox pixel rectangle on the bound host render target (edges rounded, so adjacent rectangles still meet).
RECT host_rect(LONG x1, LONG y1, LONG x2, LONG y2)
{
    float sx = target_scale_x(), sy = target_scale_y();
    return {lroundf(x1 * sx), lroundf(y1 * sy), lroundf(x2 * sx), lroundf(y2 * sy)};
}

// Render target formats without alpha (FF2 renders everything into LIN_X8R8G8B8: the back buffer, the 640x480
// screen copy, the 320x240 effect buffers). On the Xbox a texture read of such a target gives alpha 1, and so does
// DESTALPHA; the host targets are A8R8G8B8 and would keep the alpha the draws write (this PS2 port writes 0x80).
// FF2's effect chain copies the screen into its effect buffers with SRCALPHA blending that replaces only at alpha 1:
// with 0.5 the buffers kept half of every earlier frame and the title and the forest glowed white. So alpha writes
// are masked while such a target is bound (draw.cpp apply_color_write), and its alpha starts and is cleared at 1.
bool no_alpha_format(uint32_t xfmt)
{
    switch (xfmt) {
    case XFMT_X8R8G8B8: case XFMT_LIN_X8R8G8B8: case XFMT_R5G6B5: case XFMT_LIN_R5G6B5: case XFMT_X1R5G5B5:
    case XFMT_LIN_X1R5G5B5: case XFMT_R6G5B5: case XFMT_LIN_R6G5B5: return true;
    default: return false;
    }
}
bool g_rt_no_alpha;

HostRT &host_rt(const PixelContainer *s)
{
    uint32_t w, h;
    surface_size(s, &w, &h);
    HostRT &rt = g_rts[mem_key(s->Data, w, h)];
    if (!rt.tex) {
        rt.xw = w;
        rt.xh = h;
        bool native = native_size(w, h);
        rt.sx = native ? 1.0f : scale_x();
        rt.sy = native ? 1.0f : scale_y();
        w = native ? w : host_w(w);
        h = native ? h : host_h(h);
        host3d::dev()->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &rt.tex, nullptr);
        rt.w = w;
        rt.h = h;
        IDirect3DSurface9 *surf = nullptr;
        if (rt.tex && SUCCEEDED(rt.tex->GetSurfaceLevel(0, &surf))) {
            host3d::dev()->ColorFill(surf, nullptr, no_alpha_format((s->Format >> FMT_FORMAT_SHIFT) & 0xFF) ? 0xFF000000 : 0);
            surf->Release();
        }
        logf("[d3d] render target texture %ux%u for surface data 0x%08x", w, h, s->Data);
        if (rt.tex && s != g_backbuffer && (!g_backbuffer || s->Data != g_backbuffer->Data))
            rt.sync = rtsync::attach(mem_key(s->Data, rt.xw, rt.xh), s, rt.xw, rt.xh, rt.tex, w, h);
    }
    return rt;
}

// Depth surface for an Xbox depth buffer; at least as large as the render target (a D3D9 rule).
// rt_w/rt_h and the key are in Xbox pixels; the surface is created at the render scale.
HostZ &host_z(const PixelContainer *z, uint32_t rt_w, uint32_t rt_h, uint64_t *key)
{
    uint32_t w, h;
    surface_size(z, &w, &h);
    if (w < rt_w) w = rt_w;
    if (h < rt_h) h = rt_h;
    *key = mem_key(z->Data, w, h);
    HostZ &hz = g_zs[*key];
    if (!native_size(w, h)) { // the same size as the render targets it pairs with
        w = host_w(w);
        h = host_h(h);
    }
    if (!hz.surf) {
        if (host3d::intz() &&
            SUCCEEDED(host3d::dev()->CreateTexture(w, h, 1, D3DUSAGE_DEPTHSTENCIL, host3d::FMT_INTZ, D3DPOOL_DEFAULT, &hz.tex, nullptr)))
            hz.tex->GetSurfaceLevel(0, &hz.surf);
        else
            host3d::dev()->CreateDepthStencilSurface(w, h, D3DFMT_D24S8, D3DMULTISAMPLE_NONE, 0, FALSE, &hz.surf, nullptr);
        logf("[d3d] depth surface %ux%u for surface data 0x%08x%s", w, h, z->Data, hz.tex ? " (INTZ)" : "");
    }
    return hz;
}

IDirect3DPixelShader9 *compile_ps(const char *src, const char *name, const char *profile = "ps_2_0")
{
    IDirect3DPixelShader9 *ps = nullptr;
    ID3DBlob *code = nullptr, *errors = nullptr;
    if (SUCCEEDED(xd3d::compile(src, strlen(src), name, nullptr, nullptr, "main", profile, 0, 0, &code, &errors)))
        host3d::dev()->CreatePixelShader((const DWORD *)code->GetBufferPointer(), &ps);
    else
        logf("[d3d] %s shader: %s", name, errors ? (const char *)errors->GetBufferPointer() : "?");
    if (code) code->Release();
    if (errors) errors->Release();
    return ps;
}

// Draw a full-screen quad with `ps` sampling `src` into (color, depth); restores the game's device state.
// w, h: the size of `color` (the quad covers it, or only `dst` when given); linear: filter `src` (for
// scaling), else point-sample.
void fullscreen_pass(IDirect3DPixelShader9 *ps, IDirect3DBaseTexture9 *src, IDirect3DSurface9 *color, IDirect3DSurface9 *depth,
                     uint32_t w, uint32_t h, bool write_depth, const float *c0 = nullptr, bool linear = false,
                     const RECT *dst = nullptr, IDirect3DBaseTexture9 *src2 = nullptr)
{
    IDirect3DDevice9 *d = host3d::dev();
    IDirect3DStateBlock9 *sb = nullptr;
    d->CreateStateBlock(D3DSBT_ALL, &sb);
    IDirect3DSurface9 *old_rt = nullptr, *old_z = nullptr;
    d->GetRenderTarget(0, &old_rt);
    d->GetDepthStencilSurface(&old_z);
    d->SetRenderTarget(0, color);
    d->SetDepthStencilSurface(depth);
    d->SetVertexShader(nullptr);
    d->SetPixelShader(ps);
    if (c0) d->SetPixelShaderConstantF(0, c0, 1);
    d->SetFVF(D3DFVF_XYZRHW | D3DFVF_TEX1);
    d->SetTexture(0, src);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, linear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, linear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    if (src2) { // a lookup texture: filtered between entries, clamped
        d->SetTexture(1, src2);
        d->SetSamplerState(1, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(1, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
        d->SetSamplerState(1, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(1, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(1, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    }
    for (D3DRENDERSTATETYPE rs : {D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_FOGENABLE, D3DRS_SCISSORTESTENABLE})
        d->SetRenderState(rs, FALSE);
    d->SetRenderState(D3DRS_ZENABLE, write_depth);
    d->SetRenderState(D3DRS_ZWRITEENABLE, write_depth);
    d->SetRenderState(D3DRS_ZFUNC, D3DCMP_ALWAYS);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, write_depth ? 0 : 0xF);
    RECT r = dst ? *dst : RECT{0, 0, (LONG)w, (LONG)h};
    float x0 = r.left - 0.5f, y0 = r.top - 0.5f, x1 = r.right - 0.5f, y1 = r.bottom - 0.5f;
    struct V {
        float x, y, z, rhw, u, v;
    } q[4] = {{x0, y0, 0, 1, 0, 0}, {x1, y0, 0, 1, 1, 0}, {x0, y1, 0, 1, 0, 1}, {x1, y1, 0, 1, 1, 1}};
    host3d::begin_scene();
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
    d->SetRenderTarget(0, old_rt);
    d->SetDepthStencilSurface(old_z);
    if (sb) {
        sb->Apply(); // viewport, shaders, textures and states as the game left them
        sb->Release();
    }
    forget_sent_shaders();
    if (old_rt) old_rt->Release();
    if (old_z) old_z->Release();
}

IDirect3DTexture9 *scratch_rt(uint32_t w, uint32_t h);

// The inverse of the depth view: colour bytes written by the game become depth values (Z = A:R:G).
const char kZFillPS[] = "sampler2D c : register(s0);\n"
                        "float4 main(float2 uv : TEXCOORD0, out float depth : DEPTH) : COLOR0 {\n"
                        "  float4 t = floor(tex2D(c, uv) * 255.0 + 0.5);\n"
                        "  depth = (t.a * 65536.0 + t.r * 256.0 + t.g) / 16777215.0;\n"
                        "  return 0;\n"
                        "}\n";

void color_to_depth(IDirect3DTexture9 *color, HostZ &hz, uint32_t w, uint32_t h)
{
    if (!g_zfill_ps) g_zfill_ps = compile_ps(kZFillPS, "zfill");
    IDirect3DTexture9 *dummy = scratch_rt(w, h);
    if (!g_zfill_ps || !dummy) return;
    IDirect3DSurface9 *ds = nullptr;
    dummy->GetSurfaceLevel(0, &ds);
    fullscreen_pass(g_zfill_ps, color, ds, hz.surf, w, h, true);
    ds->Release();
}

// The game reads a Z24S8 depth buffer through an A8R8G8B8 texture header over the same memory: each texel
// is the dword (Z << 8) | stencil, so A = Z[23:16], R = Z[15:8], G = Z[7:0], B = stencil. Rebuild those bytes
// from the INTZ depth (BLACK's depth-of-field and reload blur masks come from this). The min() matters: at
// depth 1.0, 16777215 + 0.5 is not a float and rounds to 16777216, which turned the cleared sky into 0xFF0000
// (0.9961, nearer than distant walls) and cut the far light cones, which are depth-tested against a copy.
const char kZViewPS[] = "sampler2D z : register(s0);\n"
                        "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
                        "  float v = min(floor(saturate(tex2D(z, uv).r) * 16777215.0 + 0.5), 16777215.0);\n"
                        "  float hi = floor(v / 65536.0), rest = v - hi * 65536.0, mid = floor(rest / 256.0), lo = rest - mid * 256.0;\n"
                        "  return float4(mid, lo, 0, hi) / 255.0;\n"
                        "}\n";

IDirect3DTexture9 *depth_view(uint64_t key, const HostZ &z, uint32_t w, uint32_t h) // w, h: Xbox pixels
{
    if (!native_size(w, h)) { // the size of the depth surface
        w = host_w(w);
        h = host_h(h);
    }
    if (!g_zview_ps) g_zview_ps = compile_ps(kZViewPS, "zview");
    IDirect3DTexture9 *&view = g_zviews[key];
    if (!view) host3d::dev()->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &view, nullptr);
    if (!g_zview_ps || !view) return nullptr;
    IDirect3DSurface9 *target = nullptr;
    view->GetSurfaceLevel(0, &target);
    fullscreen_pass(g_zview_ps, z.tex, target, nullptr, w, h, false);
    target->Release();
    return view;
}

// Copy the game's back buffer to the window through the game's gamma ramp, which the Xbox applied in the
// video DAC: BLACK's ramp builder (FUN_001762B0) computes ramp[i] = (i/255)^1.2 * (brightness + 1) * 2.2 *
// tint * fade (the menu brightness, a colour tint and the fade factor, FUN_0015A8A0 = setFade), so the ramp
// carries the screen fades and doubles the framebuffer brightness at the default setting. Then the user's
// gain and gamma (F5-F8).
const char kGammaPS[] = "sampler2D f : register(s0);\n"
                        "sampler2D ramp : register(s1);\n" // 256x1: R/G/B = the red/green/blue ramps
                        "float4 g : register(c0);\n"         // x = 1/gamma, y = gain
                        "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
                        "  float3 i = saturate(tex2D(f, uv).rgb) * (255.0 / 256.0) + 0.5 / 256.0;\n"
                        "  float3 c = float3(tex2D(ramp, float2(i.r, 0.5)).r, tex2D(ramp, float2(i.g, 0.5)).g, tex2D(ramp, float2(i.b, 0.5)).b);\n"
                        "  return float4(pow(saturate(c * g.y), g.xxx), 1);\n"
                        "}\n";
IDirect3DPixelShader9 *g_gamma_ps;
IDirect3DTexture9 *g_ramp_tex;

// Anti-aliasing: an edge-directed post filter on the final picture (after the gamma ramp, at render
// resolution, before the scale to the window), written for this project after the published FXAA idea.
// MSAA does not fit this game: its depth-of-field and blur passes read the depth buffer back as a texture
// (not possible for multisampled depth in Direct3D 9) and it re-reads its own render targets.
// Per pixel: luma contrast against the 4 neighbours decides whether there is an edge; the 3x3 second
// derivatives pick horizontal or vertical; the edge is walked both ways (fixed steps, branch-free for
// ps_2_a) to where the luma leaves the edge's average; the pixel is then sampled shifted across the edge in
// proportion to its position along it (plus a sub-pixel term for isolated pixels).
const char kFxaaPS[] =
    "sampler2D s : register(s0);\n"
    "float4 rcp : register(c0);\n" // x = 1/width, y = 1/height
    "float L(float2 uv) { return dot(tex2D(s, uv).rgb, float3(0.299, 0.587, 0.114)); }\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
    "  float3 cM = tex2D(s, uv).rgb;\n"
    "  float lM = dot(cM, float3(0.299, 0.587, 0.114));\n"
    "  float lN = L(uv + float2(0, -rcp.y)), lS = L(uv + float2(0, rcp.y));\n"
    "  float lW = L(uv + float2(-rcp.x, 0)), lE = L(uv + float2(rcp.x, 0));\n"
    "  float lMin = min(lM, min(min(lN, lS), min(lW, lE))), lMax = max(lM, max(max(lN, lS), max(lW, lE)));\n"
    "  float range = lMax - lMin;\n"
    "  float lNW = L(uv + float2(-rcp.x, -rcp.y)), lNE = L(uv + float2(rcp.x, -rcp.y));\n"
    "  float lSW = L(uv + float2(-rcp.x, rcp.y)), lSE = L(uv + float2(rcp.x, rcp.y));\n"
    "  float edgeH = abs(lNW + lSW - 2 * lW) + 2 * abs(lN + lS - 2 * lM) + abs(lNE + lSE - 2 * lE);\n"
    "  float edgeV = abs(lNW + lNE - 2 * lN) + 2 * abs(lW + lE - 2 * lM) + abs(lSW + lSE - 2 * lS);\n"
    "  bool horz = edgeH >= edgeV;\n"
    "  float l1 = horz ? lN : lW, l2 = horz ? lS : lE;\n"
    "  float g1 = l1 - lM, g2 = l2 - lM;\n"
    "  bool steep1 = abs(g1) >= abs(g2);\n"
    "  float gScaled = 0.25 * max(abs(g1), abs(g2));\n"
    "  float stepLen = horz ? rcp.y : rcp.x;\n"
    "  stepLen = steep1 ? -stepLen : stepLen;\n"
    "  float lAvg = 0.5 * ((steep1 ? l1 : l2) + lM);\n"
    "  float2 cuv = uv + (horz ? float2(0, stepLen * 0.5) : float2(stepLen * 0.5, 0));\n"
    "  float2 off = horz ? float2(rcp.x, 0) : float2(0, rcp.y);\n"
    "  float2 uv1 = cuv - off, uv2 = cuv + off;\n"
    "  float e1 = L(uv1) - lAvg, e2 = L(uv2) - lAvg;\n"
    "  bool done1 = abs(e1) >= gScaled, done2 = abs(e2) >= gScaled;\n"
    "  const float Q[7] = {1, 1, 1.5, 2, 2, 4, 8};\n"
    "  [unroll] for (int i = 0; i < 7; i++) {\n"
    "    float2 n1 = uv1 - off * Q[i], n2 = uv2 + off * Q[i];\n"
    "    float t1 = L(n1) - lAvg, t2 = L(n2) - lAvg;\n"
    "    uv1 = done1 ? uv1 : n1; e1 = done1 ? e1 : t1; done1 = done1 || abs(e1) >= gScaled;\n"
    "    uv2 = done2 ? uv2 : n2; e2 = done2 ? e2 : t2; done2 = done2 || abs(e2) >= gScaled;\n"
    "  }\n"
    "  float d1 = horz ? uv.x - uv1.x : uv.y - uv1.y, d2 = horz ? uv2.x - uv.x : uv2.y - uv.y;\n"
    "  bool dir1 = d1 < d2;\n"
    "  float pixOff = 0.5 - min(d1, d2) / (d1 + d2);\n"
    "  bool correct = ((dir1 ? e1 : e2) < 0.0) != (lM < lAvg);\n"
    "  float fOff = correct ? pixOff : 0.0;\n"
    "  float lA = (2 * (lN + lS + lW + lE) + lNW + lNE + lSW + lSE) / 12.0;\n"
    "  float sp = saturate(abs(lA - lM) / max(range, 1e-4));\n"
    "  sp = (-2 * sp + 3) * sp * sp;\n"
    "  fOff = max(fOff, sp * sp * 0.75);\n"
    "  float2 fuv = uv + (horz ? float2(0, fOff * stepLen) : float2(fOff * stepLen, 0));\n"
    "  float3 c = tex2D(s, fuv).rgb;\n"
    "  return float4(range < max(0.0312, lMax * 0.125) ? cM : c, 1);\n" // no edge: leave the pixel alone
    "}\n";
IDirect3DPixelShader9 *g_fxaa_ps;
IDirect3DTexture9 *g_aa_tex[5]; // render-resolution intermediates: after the ramp, after the filter, seams filled,
                                // SMAA edges, SMAA blend weights

IDirect3DTexture9 *aa_target(int i, uint32_t w, uint32_t h)
{
    if (!g_aa_tex[i])
        host3d::dev()->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &g_aa_tex[i], nullptr);
    return g_aa_tex[i];
}

// Seam fill: destructible walls are built from chunks with their own matrices; where they meet, hairline gaps
// (sub-pixel at the Xbox's 640x480, so rarely visible there) show the background along the whole seam at 3-4x
// the size, flickering as the view moves. A pixel whose depth is well behind both of its neighbours 1 or 2
// pixels away (horizontally or vertically) while those two lie at nearly the same depth (one surface) is
// such a gap: it takes their average colour. Silhouettes do not match (their two sides differ in depth).
// u = 1 - depth grows with nearness (about 1/distance with the game's infinite far plane).
const char kSeamPS[] = "sampler2D col : register(s0);\n"
                       "sampler2D dep : register(s1);\n"
                       "float4 px : register(c0);\n"
                       "float u(float2 t) { return 1.0 - tex2D(dep, t).r; }\n"
                       "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
                       "  float4 c = tex2D(col, uv);\n"
                       "  float uc = u(uv);\n"
                       "  float4 sum = 0; float n = 0;\n"
                       "  float2 offs[4] = { float2(px.x, 0), float2(0, px.y), float2(2 * px.x, 0), float2(0, 2 * px.y) };\n"
                       "  for (int i = 0; i < 4; i++) {\n"
                       "    float ua = u(uv - offs[i]), ub = u(uv + offs[i]);\n"
                       "    float lo = min(ua, ub), hi = max(ua, ub);\n"
                       "    float w = step(hi - lo, 0.1 * hi) * step(uc, 0.75 * lo) * step(1e-6, lo) * step(n, 0.5);\n"
                       "    sum += w * (tex2D(col, uv - offs[i]) + tex2D(col, uv + offs[i]));\n"
                       "    n += 2 * w;\n"
                       "  }\n"
                       "  return n > 0 ? sum / n : c;\n"
                       "}\n";
IDirect3DPixelShader9 *g_seam_ps;
Surface *g_main_z; // the depth surface the game uses with its back buffer

// ---- Shader model 3 post passes: SMAA-style anti-aliasing and depth of field ----
// These pixel shaders need ps_3_0 (loops that stop early, tex2Dlod), which Direct3D 9 pairs only with a vs_3_0:
// they draw a clip-space quad through a pass-through vertex shader instead of fullscreen_pass's XYZRHW vertices.
const char kPostVS[] = "struct V { float4 p : POSITION; float2 t : TEXCOORD0; };\n"
                       "V main(float4 p : POSITION, float2 t : TEXCOORD0) { V o; o.p = p; o.t = t; return o; }\n";
IDirect3DVertexShader9 *g_post_vs;
IDirect3DVertexDeclaration9 *g_post_decl;

bool post_init()
{
    static bool tried, ok;
    if (tried) return ok;
    tried = true;
    ID3DBlob *code = nullptr, *errors = nullptr;
    if (SUCCEEDED(xd3d::compile(kPostVS, sizeof kPostVS - 1, "post_vs", nullptr, nullptr, "main", "vs_3_0", 0, 0, &code, &errors)))
        host3d::dev()->CreateVertexShader((const DWORD *)code->GetBufferPointer(), &g_post_vs);
    else
        logf("[d3d] post vertex shader: %s", errors ? (const char *)errors->GetBufferPointer() : "?");
    if (code) code->Release();
    if (errors) errors->Release();
    const D3DVERTEXELEMENT9 el[] = {{0, 0, D3DDECLTYPE_FLOAT4, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
                                    {0, 16, D3DDECLTYPE_FLOAT2, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TEXCOORD, 0},
                                    D3DDECL_END()};
    host3d::dev()->CreateVertexDeclaration(el, &g_post_decl);
    ok = g_post_vs && g_post_decl;
    if (!ok) logf("[d3d] shader model 3 post passes not available (SMAA, depth of field)");
    return ok;
}

// The game's device state around a run of post passes: saved once (a D3DSBT_ALL state block is not cheap), put back
// when this goes out of scope.
struct PostState {
    IDirect3DStateBlock9 *sb = nullptr;
    IDirect3DSurface9 *rt = nullptr, *z = nullptr;
    PostState()
    {
        IDirect3DDevice9 *d = host3d::dev();
        d->CreateStateBlock(D3DSBT_ALL, &sb);
        d->GetRenderTarget(0, &rt);
        d->GetDepthStencilSurface(&z);
    }
    ~PostState()
    {
        IDirect3DDevice9 *d = host3d::dev();
        d->SetRenderTarget(0, rt);
        d->SetDepthStencilSurface(z);
        if (sb) {
            sb->Apply();
            sb->Release();
        }
        forget_sent_shaders();
        if (rt) rt->Release();
        if (z) z->Release();
    }
    PostState(const PostState &) = delete;
    PostState &operator=(const PostState &) = delete;
};

// `ps` over all of `color` (w x h): textures in stages 0..n-1, clamped, point-sampled unless their bit is set in
// linear_mask; pixel shader constants c0..c(nc-1); no depth buffer. Inside a PostState.
void post_draw(IDirect3DPixelShader9 *ps, IDirect3DBaseTexture9 *const *tex, int n, unsigned linear_mask,
               IDirect3DSurface9 *color, uint32_t w, uint32_t h, const float *c, int nc)
{
    IDirect3DDevice9 *d = host3d::dev();
    d->SetRenderTarget(0, color);
    d->SetDepthStencilSurface(nullptr);
    d->SetVertexShader(g_post_vs);
    d->SetVertexDeclaration(g_post_decl);
    d->SetPixelShader(ps);
    if (nc) d->SetPixelShaderConstantF(0, c, nc);
    for (int i = 0; i < n; i++) {
        const DWORD f = linear_mask >> i & 1 ? D3DTEXF_LINEAR : D3DTEXF_POINT;
        d->SetTexture(i, tex[i]);
        d->SetSamplerState(i, D3DSAMP_MINFILTER, f);
        d->SetSamplerState(i, D3DSAMP_MAGFILTER, f);
        d->SetSamplerState(i, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
        d->SetSamplerState(i, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
        d->SetSamplerState(i, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
        d->SetSamplerState(i, D3DSAMP_SRGBTEXTURE, FALSE);
    }
    for (D3DRENDERSTATETYPE rs : {D3DRS_ALPHABLENDENABLE, D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_FOGENABLE,
                                  D3DRS_SCISSORTESTENABLE, D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_SRGBWRITEENABLE})
        d->SetRenderState(rs, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    const float ox = 1.0f / w, oy = 1.0f / h; // Direct3D 9 pixel centres: the quad moves half a pixel up and left
    struct V {
        float x, y, z, w, u, v;
    } q[4] = {{-1 - ox, 1 + oy, 0, 1, 0, 0}, {1 - ox, 1 + oy, 0, 1, 1, 0}, {-1 - ox, -1 + oy, 0, 1, 0, 1}, {1 - ox, -1 + oy, 0, 1, 1, 1}};
    host3d::begin_scene();
    d->DrawPrimitiveUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(V));
}

// One post pass; the game's device state comes back afterwards.
void post_pass(IDirect3DPixelShader9 *ps, IDirect3DBaseTexture9 *const *tex, int n, unsigned linear_mask,
               IDirect3DSurface9 *color, uint32_t w, uint32_t h, const float *c, int nc)
{
    PostState keep;
    post_draw(ps, tex, n, linear_mask, color, w, h, c, nc);
}

// SMAA-style morphological anti-aliasing, written for this project after the published MLAA/SMAA idea (no lookup
// textures; work/tier2_1207/smaa_ref.py is the reference it was checked against: half the error of no AA against a
// 16x16 supersampled picture). Three passes at render resolution on the picture after the gamma ramp:
//  1. edges: luma steps of at least 0.1 to the left / top neighbour, kept where they are at least half of the
//     largest step around (local contrast adaptation): R = edge with the left pixel, G = with the top pixel;
//  2. weights: along each edge, the run's two ends (up to 32 pixels each way) and the crossing edges there (up, down
//     or none) give the reconstructed line (0, hl) - (L/2, 0) - (L, hr) (hl, hr = +-0.5 or 0: Z, L and U shapes in
//     one rule); its area over this pixel's stretch, above and below the edge, is how much each side takes of the
//     other. R: this pixel takes its top neighbour, G: the top neighbour takes this one, B/A: the same with the left;
//  3. blend: each pixel mixes in the neighbours' colours by those four weights.
const char kSmaaEdgePS[] =
    "sampler2D col : register(s0);\n"
    "float4 px : register(c0);\n" // 1/w, 1/h, w, h
    "float L(float2 uv) { return dot(tex2Dlod(col, float4(uv, 0, 0)).rgb, float3(0.299, 0.587, 0.114)); }\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
    "  float c = L(uv), l = L(uv - float2(px.x, 0)), t = L(uv - float2(0, px.y));\n"
    "  float2 d = abs(c - float2(l, t));\n"
    "  float2 e = step(0.1, d);\n"
    "  if (e.x + e.y == 0) return 0;\n"
    "  float r = L(uv + float2(px.x, 0)), b = L(uv + float2(0, px.y));\n"
    "  float l2 = L(uv - float2(2 * px.x, 0)), t2 = L(uv - float2(0, 2 * px.y));\n"
    "  float m = max(max(max(d.x, d.y), max(abs(c - r), abs(c - b))), max(abs(l - l2), abs(t - t2)));\n"
    "  e *= step(m, 2.0 * d);\n"
    "  return float4(e, 0, 0);\n"
    "}\n";
const char kSmaaWeightPS[] =
    "sampler2D edg : register(s0);\n"
    "float4 px : register(c0);\n"
    "float2 E(float2 p) {\n" // edges of pixel p (whole pixels); none outside the picture
    "  float2 e = tex2Dlod(edg, float4((p + 0.5) * px.xy, 0, 0)).rg;\n"
    "  return (p.x < 0 || p.y < 0 || p.x >= px.z || p.y >= px.w) ? float2(0, 0) : e;\n"
    "}\n"
    "float2 area(float hl, float hr, float n, float i) {\n" // (above, below) of the line over [i, i+1]
    "  float m = 0.5 * n, a = i, b = min(i + 1, m);\n"
    "  float2 r = 0;\n"
    "  if (b > a) { float v = hl * ((b - a) - (b * b - a * a) / n); r += float2(max(v, 0), max(-v, 0)); }\n"
    "  a = max(i, m); b = i + 1;\n"
    "  if (b > a) { float v = hr * ((b * b - a * a) / n - (b - a)); r += float2(max(v, 0), max(-v, 0)); }\n"
    "  return r;\n"
    "}\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
    "  float2 p = floor(uv * px.zw);\n"
    "  float2 e = E(p);\n"
    "  float4 w = 0;\n"
    "  [branch] if (e.y > 0.5) {\n" // the edge with the top pixel: a horizontal run
    "    float nl = 0, nr = 0;\n"
    "    [loop] for (int i = 0; i < 32; i++) { if (E(p + float2(-nl - 1, 0)).y < 0.5) break; nl += 1; }\n"
    "    [loop] for (int j = 0; j < 32; j++) { if (E(p + float2(nr + 1, 0)).y < 0.5) break; nr += 1; }\n"
    "    float cl = E(float2(p.x - nl, p.y - 1)).x - E(float2(p.x - nl, p.y)).x;\n"
    "    float cr = E(float2(p.x + nr + 1, p.y - 1)).x - E(float2(p.x + nr + 1, p.y)).x;\n"
    "    w.yx = area(0.5 * cl, 0.5 * cr, nl + nr + 1, nl);\n"
    "  }\n"
    "  [branch] if (e.x > 0.5) {\n" // the edge with the left pixel: a vertical run
    "    float nu = 0, nd = 0;\n"
    "    [loop] for (int k = 0; k < 32; k++) { if (E(p + float2(0, -nu - 1)).x < 0.5) break; nu += 1; }\n"
    "    [loop] for (int q = 0; q < 32; q++) { if (E(p + float2(0, nd + 1)).x < 0.5) break; nd += 1; }\n"
    "    float ct = E(float2(p.x - 1, p.y - nu)).y - E(float2(p.x, p.y - nu)).y;\n"
    "    float cb = E(float2(p.x - 1, p.y + nd + 1)).y - E(float2(p.x, p.y + nd + 1)).y;\n"
    "    w.wz = area(0.5 * ct, 0.5 * cb, nu + nd + 1, nu);\n"
    "  }\n"
    "  return w;\n"
    "}\n";
const char kSmaaBlendPS[] =
    "sampler2D col : register(s0);\n"
    "sampler2D wts : register(s1);\n"
    "float4 px : register(c0);\n"
    "float3 C(float2 uv) { return tex2Dlod(col, float4(uv, 0, 0)).rgb; }\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
    "  float3 c = C(uv);\n"
    "  float4 w = tex2Dlod(wts, float4(uv, 0, 0));\n"
    "  float wb = uv.y + px.y < 1 ? tex2Dlod(wts, float4(uv + float2(0, px.y), 0, 0)).g : 0;\n"
    "  float wr = uv.x + px.x < 1 ? tex2Dlod(wts, float4(uv + float2(px.x, 0), 0, 0)).a : 0;\n"
    "  float tot = w.r + wb + w.b + wr;\n"
    "  [branch] if (tot <= 0) return float4(c, 1);\n"
    "  float3 m = w.r * C(uv - float2(0, px.y)) + wb * C(uv + float2(0, px.y)) + w.b * C(uv - float2(px.x, 0)) + wr * C(uv + float2(px.x, 0));\n"
    "  return float4(lerp(c, m / tot, min(1, tot)), 1);\n"
    "}\n";
IDirect3DPixelShader9 *g_smaa_ps[3];

bool smaa_ready()
{
    static bool tried;
    if (!tried) {
        tried = true;
        if (post_init()) {
            g_smaa_ps[0] = compile_ps(kSmaaEdgePS, "smaa_edges", "ps_3_0");
            g_smaa_ps[1] = compile_ps(kSmaaWeightPS, "smaa_weights", "ps_3_0");
            g_smaa_ps[2] = compile_ps(kSmaaBlendPS, "smaa_blend", "ps_3_0");
        }
        if (!g_smaa_ps[0] || !g_smaa_ps[1] || !g_smaa_ps[2]) logf("[d3d] SMAA not available: FXAA instead");
    }
    return g_smaa_ps[0] && g_smaa_ps[1] && g_smaa_ps[2];
}

// src (w x h, after the ramp) anti-aliased into out
bool smaa(IDirect3DTexture9 *src, IDirect3DSurface9 *out, uint32_t w, uint32_t h)
{
    IDirect3DTexture9 *edges = aa_target(3, w, h), *weights = aa_target(4, w, h);
    if (!edges || !weights) return false;
    IDirect3DSurface9 *se = nullptr, *sw = nullptr;
    edges->GetSurfaceLevel(0, &se);
    weights->GetSurfaceLevel(0, &sw);
    const float px[4] = {1.0f / w, 1.0f / h, (float)w, (float)h};
    IDirect3DBaseTexture9 *t0[1] = {src}, *t1[1] = {edges}, *t2[2] = {src, weights};
    {
        PostState keep; // one save and restore for the three passes
        post_draw(g_smaa_ps[0], t0, 1, 0, se, w, h, px, 1);
        post_draw(g_smaa_ps[1], t1, 1, 0, sw, w, h, px, 1);
        post_draw(g_smaa_ps[2], t2, 2, 0, out, w, h, px, 1);
    }
    se->Release();
    sw->Release();
    return true;
}

// Depth of field (g_cfg.dof; the game has none): applied to the back buffer once per frame, just before the HUD
// (dof_before_2d below). The focus is the nearest of five depths around the picture's middle (the hero or what the
// camera looks at), 3-150 m. Only what lies beyond max(3 x focus, 60 m) softens, fully at 5x that distance, by at
// most 5 pixels at 1080 lines: a light background blur that leaves the action sharp. Sharper (nearer) samples do not
// bleed into the blurred background. Distances come from the depth buffer (INTZ) and the game's near/far planes.
const char kDofPS[] =
    "sampler2D col : register(s0);\n"
    "sampler2D dep : register(s1);\n"
    "float4 px : register(c0);\n"  // 1/w, 1/h, w, h
    "float4 cam : register(c1);\n" // near, far, largest radius (pixels)
    "float D(float2 uv) { float d = tex2Dlod(dep, float4(uv, 0, 0)).r; return cam.x * cam.y / max(cam.y - d * (cam.y - cam.x), 1e-4); }\n"
    "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
    "  float f = min(min(D(float2(0.5, 0.5)), D(float2(0.45, 0.55))), min(min(D(float2(0.55, 0.55)), D(float2(0.5, 0.62))), D(float2(0.5, 0.42))));\n"
    "  float s = max(3.0 * clamp(f, 3.0, 150.0), 60.0);\n"
    "  float4 c = tex2Dlod(col, float4(uv, 0, 0));\n"
    "  float r = saturate((D(uv) - s) / (4.0 * s)) * cam.z;\n"
    "  [branch] if (r < 0.5) return c;\n"
    "  float3 sum = c.rgb; float n = 1;\n"
    "  [loop] for (int i = 0; i < 16; i++) {\n"
    "    float a = i * 2.39996, k = sqrt((i + 0.5) / 16.0);\n" // golden-angle spiral over the disk
    "    float2 o = float2(cos(a), sin(a)) * k * r * px.xy;\n"
    "    float rs = saturate((D(uv + o) - s) / (4.0 * s)) * cam.z;\n"
    "    float w = saturate(rs / r);\n"
    "    sum += tex2Dlod(col, float4(uv + o, 0, 0)).rgb * w; n += w;\n"
    "  }\n"
    "  return float4(sum / n, c.a);\n"
    "}\n";

IDirect3DTexture9 *snapshot_of(IDirect3DTexture9 *src);
uint32_t g_dof_3d;          // 3D draws on the back buffer this frame
uint32_t g_dof_after;       // of them after the depth of field (drawn sharp)
bool g_dof_done;            // applied this frame
uint32_t g_dof_frames, g_dof_late_frames, g_dof_late_max, g_dof_told; // for the log

void dof_apply()
{
    static IDirect3DPixelShader9 *ps;
    static bool tried;
    if (!tried) {
        tried = true;
        if (post_init()) ps = compile_ps(kDofPS, "dof", "ps_3_0");
        if (!ps) logf("[d3d] depth of field not available");
    }
    if (!ps || !g_main_z || !g_backbuffer) return;
    HostRT &bb = host_rt(g_backbuffer);
    uint64_t zkey;
    HostZ &hz = host_z(g_main_z, bb.xw, bb.xh, &zkey);
    if (!bb.tex || !hz.tex) return;
    IDirect3DTexture9 *copy = snapshot_of(bb.tex);
    if (copy == bb.tex) return;
    IDirect3DSurface9 *s = nullptr;
    if (FAILED(bb.tex->GetSurfaceLevel(0, &s))) return;
    float zn = *(const float *)(uintptr_t)xbe_va(0x004B2B6C), zf = *(const float *)(uintptr_t)xbe_va(0x004B2B70);
    if (!(zn > 0.0f && zf > zn)) {
        zn = 0.1f;
        zf = 10000.0f;
    }
    const float c[8] = {1.0f / bb.w, 1.0f / bb.h, (float)bb.w, (float)bb.h, zn, zf, 5.0f * bb.h / 1080.0f, 0};
    IDirect3DBaseTexture9 *t[2] = {copy, hz.tex};
    post_pass(ps, t, 2, 0, s, bb.w, bb.h, c, 2);
    s->Release();
    if (!g_dof_frames++) logf("[d3d] depth of field: first at frame %u, after %u 3D draws (near %g, far %g)", g_frame_count.load() + 1, g_dof_3d, zn, zf);
}

// At each present: how often 3D draws came after the HUD had started (they are drawn sharp), then a new frame.
void dof_frame_end()
{
    if (g_dof_done && g_dof_after) {
        if (g_dof_late_frames++ < 3)
            logf("[d3d] depth of field: %u of %u 3D draws came after it in frame %u", g_dof_after, g_dof_3d + g_dof_after,
                 g_frame_count.load() + 1);
        g_dof_late_max = std::max(g_dof_late_max, g_dof_after);
    }
    static uint32_t s_told_frames;
    if (g_dof_frames && g_dof_frames % 900 == 0 && g_dof_frames != s_told_frames) {
        s_told_frames = g_dof_frames;
        logf("[d3d] depth of field: applied in %u frames, %u of them with up to %u 3D draws after it", g_dof_frames,
             g_dof_late_frames, g_dof_late_max);
    }
    g_dof_3d = g_dof_after = 0;
    g_dof_done = false;
}

// The ramp texture from the game's current gamma ramp (identity until the game has written one).
IDirect3DTexture9 *ramp_texture()
{
    static uint8_t shown[768];
    static bool valid, made;
    if (!g_ramp_tex) {
        DWORD usage = host3d::is_ex() ? D3DUSAGE_DYNAMIC : 0;
        D3DPOOL pool = host3d::is_ex() ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
        if (FAILED(host3d::dev()->CreateTexture(256, 1, 1, usage, D3DFMT_A8R8G8B8, pool, &g_ramp_tex, nullptr)))
            return nullptr;
    }
    uint8_t ramp[768];
    if (!valid && g_cfg.ramp)
        valid = dev_field<uint32_t>(DEV_GAMMA_DIRTY) || dev_field<uint32_t>(DEV_GAMMA_DIRTY + 4);
    if (valid) {
        uint32_t idx = dev_field<uint32_t>(DEV_GAMMA_INDEX) & 1;
        memcpy(ramp, g_dev + DEV_GAMMA_RAMP + idx * 0x300, sizeof ramp);
    } else {
        for (int i = 0; i < 256; i++) ramp[i] = ramp[256 + i] = ramp[512 + i] = (uint8_t)i;
    }
    if (made && !memcmp(ramp, shown, sizeof ramp)) return g_ramp_tex;
    D3DLOCKED_RECT lr;
    if (FAILED(g_ramp_tex->LockRect(0, &lr, nullptr, host3d::is_ex() ? D3DLOCK_DISCARD : 0))) return nullptr;
    auto *px = (uint32_t *)lr.pBits;
    for (int i = 0; i < 256; i++) px[i] = 0xFF000000u | ramp[i] << 16 | ramp[256 + i] << 8 | ramp[512 + i];
    g_ramp_tex->UnlockRect(0);
    if (!made || ramp[255] != shown[255] || ramp[127] != shown[127]) {
        static int logged; // the first changes (the boot fades) show the ramp works; then quiet
        if (logged++ < 8)
            logf("[d3d] gamma ramp%s: 64 -> %u, 127 -> %u, 255 -> %u (R), frame %u", valid ? "" : " (identity, none from the game yet)",
                 ramp[64], ramp[127], ramp[255], g_frame_count.load());
    }
    memcpy(shown, ramp, sizeof ramp);
    made = true;
    return g_ramp_tex;
}

void present_backbuffer()
{
    static float shown_gamma = -1.0f, shown_gain = -1.0f;
    static int shown_aa = -1;
    const int aa_now = g_cfg.aa ? g_cfg.aa_method : 0;
    if (shown_gamma != g_cfg.gamma || shown_gain != g_cfg.gain || shown_aa != aa_now) {
        if (shown_aa < 0 && g_cfg.background) host3d::set_title("[AUTOMATED TEST, MUTED] Spider-Man 2");
        shown_gamma = g_cfg.gamma;
        shown_gain = g_cfg.gain;
        shown_aa = aa_now;
        logf("[d3d] output gain %.1f, gamma %.1f, anti-aliasing %s", g_cfg.gain, g_cfg.gamma,
             !aa_now ? "off" : aa_now == 1 ? "FXAA" : "SMAA");
    }
    HostRT &bb = host_rt(g_backbuffer);
    IDirect3DTexture9 *frame_tex = bb.tex;
    IDirect3DSurface9 *s = nullptr;
    if (FAILED(frame_tex->GetSurfaceLevel(0, &s))) return;
    host3d::end_scene();
    if (g_frontbuffer) { // this frame becomes the front buffer the next frame's blur reads (as the game drew it)
        HostRT &fb = host_rt(g_frontbuffer);
        IDirect3DSurface9 *fs = nullptr;
        if (fb.tex && fb.w == bb.w && fb.h == bb.h && SUCCEEDED(fb.tex->GetSurfaceLevel(0, &fs))) {
            host3d::dev()->StretchRect(s, nullptr, fs, nullptr, D3DTEXF_NONE);
            fs->Release();
        }
    }
    if (!g_gamma_ps) g_gamma_ps = compile_ps(kGammaPS, "gamma");
    IDirect3DTexture9 *ramp = ramp_texture();
    // The frame (Xbox size x render scale) is filtered into the window-sized part of the host back buffer,
    // at the game's aspect with black bars when the window's shape differs (fullscreen, maximised).
    RECT frame, pic;
    host3d::frame_layout(&frame, &pic);
    if (pic.left > 0 || pic.top > 0 || pic.right < frame.right || pic.bottom < frame.bottom)
        host3d::dev()->ColorFill(g_host_backbuffer, &frame, 0);
    if (g_cfg.aa && !g_fxaa_ps) {
        g_fxaa_ps = compile_ps(kFxaaPS, "fxaa", "ps_2_a");
        if (!g_fxaa_ps) g_cfg.aa = false;
    }
    IDirect3DTexture9 *src = frame_tex; // the frame, with seams filled when that is on
    if (g_cfg.seam_fill && g_main_z) {
        static bool tried;
        if (!g_seam_ps && !tried) {
            tried = true;
            g_seam_ps = compile_ps(kSeamPS, "seamfill", "ps_2_a");
            if (!g_seam_ps) logf("[d3d] seam fill shader not available");
        }
        uint64_t zkey;
        HostZ &hz = host_z(g_main_z, bb.xw, bb.xh, &zkey);
        IDirect3DTexture9 *out = g_seam_ps && hz.tex ? aa_target(2, bb.w, bb.h) : nullptr;
        if (out) {
            IDirect3DSurface9 *so = nullptr;
            out->GetSurfaceLevel(0, &so);
            float px[4] = {1.0f / bb.w, 1.0f / bb.h, 0, 0};
            fullscreen_pass(g_seam_ps, frame_tex, so, nullptr, bb.w, bb.h, false, px, false, nullptr,
                            hz.tex);
            so->Release();
            src = out;
        }
    }
    IDirect3DTexture9 *aa0 = g_cfg.aa ? aa_target(0, bb.w, bb.h) : nullptr, *aa1 = g_cfg.aa ? aa_target(1, bb.w, bb.h) : nullptr;
    if (g_gamma_ps && ramp && aa0 && aa1) {
        // ramp + gamma 1:1 into aa0, anti-alias 1:1 into aa1, then filter into the window
        float c[4] = {1.0f / g_cfg.gamma, g_cfg.gain, 0, 0};
        IDirect3DSurface9 *s0 = nullptr, *s1 = nullptr;
        aa0->GetSurfaceLevel(0, &s0);
        aa1->GetSurfaceLevel(0, &s1);
        fullscreen_pass(g_gamma_ps, src, s0, nullptr, bb.w, bb.h, false, c, false, nullptr, ramp);
        float r[4] = {1.0f / bb.w, 1.0f / bb.h, 0, 0};
        if (!(g_cfg.aa_method == 2 && smaa_ready() && smaa(aa0, s1, bb.w, bb.h)))
            fullscreen_pass(g_fxaa_ps, aa0, s1, nullptr, bb.w, bb.h, false, r, true);
        host3d::dev()->StretchRect(s1, nullptr, g_host_backbuffer, &pic, D3DTEXF_LINEAR);
        s0->Release();
        s1->Release();
    } else if (g_gamma_ps && ramp) {
        float c[4] = {1.0f / g_cfg.gamma, g_cfg.gain, 0, 0};
        fullscreen_pass(g_gamma_ps, src, g_host_backbuffer, nullptr, (uint32_t)frame.right, (uint32_t)frame.bottom, false, c,
                        true, &pic, ramp);
    } else {
        host3d::dev()->StretchRect(s, nullptr, g_host_backbuffer, &pic, D3DTEXF_LINEAR);
    }
    s->Release();
}

// A colour target that is never sampled (for passes that only write depth).
IDirect3DTexture9 *scratch_rt(uint32_t w, uint32_t h)
{
    IDirect3DTexture9 *&t = g_snapshots[mem_key(1, w, h)];
    if (!t) host3d::dev()->CreateTexture(w, h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &t, nullptr);
    return t;
}

void bind_render_target(Surface *rt, Surface *z)
{
    IDirect3DDevice9 *d = host3d::dev();
    HostRT &h = host_rt(rt);
    uint32_t rw, rh;
    surface_size(rt, &rw, &rh);
    IDirect3DSurface9 *zs = nullptr;
    if (z) {
        if (rt == g_backbuffer) g_main_z = z;
        uint64_t zkey;
        HostZ &hz = host_z(z, h.xw, h.xh, &zkey);
        uint32_t zw, zh;
        surface_size(z, &zw, &zh);
        if (native_size(std::max(zw, h.xw), std::max(zh, h.xh)) != native_size(h.xw, h.xh))
            KNOTE_ONCE("render target %ux%u and depth %ux%u at different scales: depth test misaligned", h.xw, h.xh, zw, zh);
        auto c = g_rts.find(zkey);
        if (g_owner[zkey] == Owner::Color && c != g_rts.end() && hz.tex) {
            rtsync::gpu_read(c->second.sync);
            color_to_depth(c->second.tex, hz, c->second.w, c->second.h); // memory last written as colour
            static int logged;
            if (logged++ < 10) logf("[d3d] depth buffer 0x%08x was written as colour: converted (%ux%u)", z->Data, c->second.w, c->second.h);
        }
        g_owner[zkey] = Owner::Depth;
        zs = hz.surf;
    }
    g_owner[mem_key(rt->Data, rw, rh)] = Owner::Color;
    rtsync::set_format(h.sync, rt);
    h.epoch++;
    IDirect3DSurface9 *s = nullptr;
    h.tex->GetSurfaceLevel(0, &s);
    d->SetRenderTarget(0, s);
    s->Release();
    g_cur_rt = h.tex;
    g_cur_hrt = &h;
    bool no_alpha = no_alpha_format((rt->Format >> FMT_FORMAT_SHIFT) & 0xFF);
    if (no_alpha != g_rt_no_alpha) {
        g_rt_no_alpha = no_alpha;
        apply_color_write();
    }
    d->SetDepthStencilSurface(zs);
    if (g_cur_sx != h.sx || g_cur_sy != h.sy) { // a target of another scale: the scissor follows (SetRenderTarget
        g_cur_sx = h.sx;                         // re-applies the viewport itself)
        g_cur_sy = h.sy;
        if (g_scissor_on) {
            RECT r = host_rect(g_scissor.x1, g_scissor.y1, g_scissor.x2, g_scissor.y2);
            d->SetScissorRect(&r);
        }
    }
}

// Copy a render target texture (outside the scene) into a same-size scratch texture.
IDirect3DTexture9 *snapshot_of(IDirect3DTexture9 *src)
{
    perf::Scope perf_scope(perf::kRtCopy);
    perf::add_rt_copy();
    D3DSURFACE_DESC desc;
    src->GetLevelDesc(0, &desc);
    IDirect3DTexture9 *&snap = g_snapshots[mem_key(0, desc.Width, desc.Height)];
    if (!snap) host3d::dev()->CreateTexture(desc.Width, desc.Height, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &snap, nullptr);
    if (!snap) return src;
    IDirect3DSurface9 *a = nullptr, *b = nullptr;
    src->GetSurfaceLevel(0, &a);
    snap->GetSurfaceLevel(0, &b);
    host3d::end_scene();
    host3d::dev()->StretchRect(a, nullptr, b, nullptr, D3DTEXF_NONE);
    a->Release();
    b->Release();
    return snap;
}

// The game's viewport clamped to the current render target: what the host device uses. (The Xbox keeps
// the viewport across SetRenderTarget, and BLACK draws into 160x120 targets with a 640x480 viewport.)
D3DVIEWPORT9 effective_viewport()
{
    uint32_t rw = (uint32_t)g_width, rh = (uint32_t)g_height;
    if (g_st.render_target && g_st.render_target != g_backbuffer) surface_size(g_st.render_target, &rw, &rh);
    D3DVIEWPORT9 vp;
    vp.X = g_st.viewport.X < rw ? g_st.viewport.X : 0;
    vp.Y = g_st.viewport.Y < rh ? g_st.viewport.Y : 0;
    vp.Width = g_st.viewport.Width && vp.X + g_st.viewport.Width <= rw ? g_st.viewport.Width : rw - vp.X;
    vp.Height = g_st.viewport.Height && vp.Y + g_st.viewport.Height <= rh ? g_st.viewport.Height : rh - vp.Y;
    vp.MinZ = g_st.viewport.MinZ;
    vp.MaxZ = g_st.viewport.MaxZ;
    return vp;
}

void apply_viewport()
{
    D3DVIEWPORT9 vp = effective_viewport(); // Xbox pixels -> host render targets are scale_x/y() times larger
    float x1 = (float)vp.X, x2 = (float)(vp.X + vp.Width);
    float sx = target_scale_x(), sy = target_scale_y();
    LONG l = lroundf(x1 * sx), t = lroundf(vp.Y * sy), r = lroundf(x2 * sx), b = lroundf((vp.Y + vp.Height) * sy);
    vp.X = l;
    vp.Y = t;
    vp.Width = r - l;
    vp.Height = b - t;
    host3d::dev()->SetViewport(&vp);
}

// Vertical blank emulation (60 Hz). On the Xbox the GPU interrupt signals the device's vblank KEVENT
// (+0x1DBC, waited on by D3DDevice_BlockUntilVerticalBlank and game threads) and calls the callback set
// with SetVerticalBlankCallback (+0x1DB8) with a D3DVBLANKDATA {VBlank, Swap, Flags}.
std::atomic<uint32_t> g_vblank_count, g_swap_count;
std::atomic<int64_t> g_vblank_qpc; // the host counter at the last vblank (frame interpolation: time left before the next)
std::atomic<int64_t> g_timer_tick_qpc; // zero on the display-synchronised path
HANDLE g_vblank_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr); // wakes pace_swap at each vblank
std::atomic<uint32_t> g_blocked_vb{0}; // last vblank returned by BlockUntilVerticalBlank (Trap T3)

// The emulated vblank follows the display's when the display refreshes at about 60 Hz: DwmFlush returns after
// the desktop composition that shows the last Present, and composition runs at the display's vblank. A
// free-running 59.94 Hz timer drifts against the display (59.95 Hz on the user's), and while the phase sat
// near the composition deadline, frames were shown a refresh late or skipped: stutter now and then with no
// slow frames in the performance recordings. When DwmFlush returns early (nothing presented yet, window
// minimised) the tick falls back to the timer. Other refresh rates, --background and --timer-vblank use the
// timer only.
using DwmFlushFn = HRESULT(WINAPI *)();
DwmFlushFn display_sync()
{
    if (g_cfg.timer_vblank || (g_cfg.background && !g_cfg.display_vblank)) return nullptr;
    DEVMODEW dm = {};
    dm.dmSize = sizeof dm;
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) || dm.dmDisplayFrequency < 59 || dm.dmDisplayFrequency > 61) return nullptr;
    HMODULE m = LoadLibraryW(L"dwmapi.dll");
    return m ? (DwmFlushFn)GetProcAddress(m, "DwmFlush") : nullptr;
}

void __stdcall vblank_thread(void *)
{
    xthread_current()->base_priority = 15;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    // Other HLE threads also use short sleeps. Preserve the process's existing resolution.
    timeBeginPeriod(1);
    // Windows 10 1803 added high-resolution waitable timers.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x2, TIMER_MODIFY_STATE | SYNCHRONIZE);
    LARGE_INTEGER f, last, now;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&last);
    int64_t period = (int64_t)(f.QuadPart * 1001 / 60000 / g_cfg.speed); // 59.94 Hz (x --speed in tests)
    DwmFlushFn flush = g_cfg.speed == 1.0f ? display_sync() : nullptr;
    if (g_cfg.speed != 1.0f) logf("[d3d] vblank: test speed x%.2f", g_cfg.speed);
    logf("[d3d] vblank: %s", flush ? "follows the display (DwmFlush at ~60 Hz)" :
         timer ? "59.94 Hz high-resolution waitable timer" : "59.94 Hz sleep timer");
    uint32_t from_display = 0;
    LARGE_INTEGER minute = last;
    for (;;) {
        bool synced = false;
        period = (int64_t)(f.QuadPart * 1001 / 60000 / g_cfg.speed); // tests: "speed:N" in the press file changes it
        if (flush && SUCCEEDED(flush())) {
            QueryPerformanceCounter(&now);
            synced = now.QuadPart - last.QuadPart > period / 2;
        }
        if (!synced) {
            int64_t due = last.QuadPart + period;
            for (;;) {
                QueryPerformanceCounter(&now);
                int64_t ticks = due - now.QuadPart;
                if (ticks <= 0) break;
                LARGE_INTEGER relative;
                relative.QuadPart = -std::max<int64_t>(1, ticks * 10000000 / f.QuadPart);
                if (timer && SetWaitableTimer(timer, &relative, 0, nullptr, nullptr, FALSE) &&
                    WaitForSingleObject(timer, (DWORD)(ticks * 1000 / f.QuadPart + 5)) == WAIT_OBJECT_0) continue;
                Sleep((DWORD)std::max<int64_t>(1, ticks * 1000 / f.QuadPart));
            }
            last.QuadPart = now.QuadPart - due < period ? due : now.QuadPart;
        } else last = now;
        // Consumers timestamp the delivered vblank; the deadline above maintains cadence.
        g_vblank_qpc = now.QuadPart;
        if (!flush && g_cfg.speed == 1.0f) g_timer_tick_qpc = now.QuadPart;
        else g_timer_tick_qpc = 0;
        uint32_t vb = ++g_vblank_count;
        SetEvent(g_vblank_wake);
        from_display += synced;
        if (flush && vb % 3600 == 0) {
            logf("[d3d] vblank: %u of the last 3600 from the display, %.3f Hz", from_display,
                 3600.0 * f.QuadPart / (double)(now.QuadPart - minute.QuadPart));
            from_display = 0;
            minute = now;
        }
        ksync_signal_object(g_dev + DEV_VBLANKEVENT);
        if (auto cb = *(void(__cdecl **)(uint32_t *))(g_dev + DEV_VBLANKCALLBACK)) {
            uint32_t data[3] = {vb, g_swap_count.load(), 0};
            uint8_t old = xthread_raise_irql(2);
            cb(data);
            xthread_lower_irql(old);
        }
    }
}

} // namespace

bool rt_no_alpha() { return g_rt_no_alpha; } // draw.cpp: mask alpha writes

// draw.cpp: a depth-tested draw on the back buffer (the 3D scene), and a screen-space draw on it (the HUD starts)
bool dof_note_3d()
{
    if (!g_dof_done) {
        g_dof_3d++;
        return false;
    }
    return !g_dof_after++ && g_dof_told++ < 12; // the first such draw of a frame: worth naming in the log
}

void dof_before_2d()
{
    if (g_dof_done || g_dof_3d < 50) return; // not before a 3D scene (menus, loading pictures, the frame's backdrop)
    g_dof_done = true;
    dof_apply();
}

// draw.cpp begin_draw (and Clear): the bound target's contents change with this draw (see smoothed_rt)
void note_target_written(uint32_t draw_serial)
{
    if (!g_cur_hrt) return;
    g_cur_hrt->write_serial = draw_serial;
    rtsync::gpu_write(g_cur_hrt->sync, draw_serial); // CPU-written memory goes up first; then the memory is behind
}

// Host render target texture for a texture the game samples (same memory and size), or null. A draw that
// samples the target it renders into (BLACK's final colour pass reads the back buffer) gets a copy; one
// copy per draw is shared by all stages.
// Four bilinear taps a quarter Xbox texel off the centre: an average over about one Xbox texel of a buffer
// rendered at the render scale (c0.xy = 0.25 / Xbox size, in texture coordinates).
const char kBoxPS[] = "sampler2D s : register(s0);\n"
                      "float4 o : register(c0);\n"
                      "float4 main(float2 uv : TEXCOORD0) : COLOR0 {\n"
                      "  return 0.25 * (tex2D(s, uv + o.xy) + tex2D(s, uv - o.xy) + tex2D(s, uv + float2(o.x, -o.y)) +\n"
                      "                 tex2D(s, uv + float2(-o.x, o.y)));\n"
                      "}\n";
IDirect3DPixelShader9 *g_box_ps;

IDirect3DTexture9 *smoothed_rt(HostRT &h, uint32_t draw_serial)
{
    // Valid while nothing was drawn into the target since the copy was made: FF2's effect chain draws into a buffer
    // several times while it stays bound (scales it to 3%, clears it with a self-draw) and then samples it; a copy
    // kept per bind (epoch) still held the earlier contents, and the glow came out about 30 times too bright. Within
    // one draw the copy is shared by its stages.
    bool bound = h.tex == g_cur_rt;
    if (h.smooth && h.smooth_epoch == h.epoch && (bound ? h.smooth_serial == draw_serial : h.smooth_serial > h.write_serial))
        return h.smooth;
    static bool tried;
    if (!g_box_ps && !tried) {
        tried = true;
        g_box_ps = compile_ps(kBoxPS, "box");
    }
    if (!g_box_ps) return h.tex;
    if (!h.smooth) host3d::dev()->CreateTexture(h.w, h.h, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &h.smooth, nullptr);
    if (!h.smooth) return h.tex;
    IDirect3DSurface9 *s = nullptr;
    h.smooth->GetSurfaceLevel(0, &s);
    float c[4] = {0.25f / h.xw, 0.25f / h.xh, 0, 0};
    host3d::end_scene();
    fullscreen_pass(g_box_ps, h.tex, s, nullptr, h.w, h.h, false, c, true);
    s->Release();
    h.smooth_epoch = h.epoch;
    h.smooth_serial = draw_serial;
    return h.smooth;
}

// A depth-format texture header over a depth buffer's memory (a shadow buffer): the INTZ depth itself, for the pixel
// shader's depth compare (nv2a_psh). Null when that memory is not a host depth buffer.
IDirect3DTexture9 *depth_texture_for(const PixelContainer *tex)
{
    uint32_t w, h;
    surface_size(tex, &w, &h);
    auto zi = g_zs.find(mem_key(tex->Data, w, h));
    return zi != g_zs.end() ? zi->second.tex : nullptr;
}

IDirect3DTexture9 *rt_texture_for(const PixelContainer *tex, uint32_t draw_serial, bool linear)
{
    uint32_t w, h;
    surface_size(tex, &w, &h);
    uint64_t key = mem_key(tex->Data, w, h);
    auto it = g_rts.find(key);
    auto zi = g_zs.find(key);
    bool as_depth = zi != g_zs.end() && zi->second.tex && (it == g_rts.end() || g_owner[key] == Owner::Depth);
    if (as_depth) { // a depth buffer read as a colour texture
        static uint32_t view_serial = ~0u;
        static uint64_t view_key;
        static IDirect3DTexture9 *view;
        if (view_serial != draw_serial || view_key != key) {
            view = depth_view(key, zi->second, w, h);
            view_serial = draw_serial;
            view_key = key;
        }
        return view;
    }
    if (it == g_rts.end()) return nullptr;
    if (rtsync::gpu_read(it->second.sync)) it->second.write_serial = draw_serial; // CPU-written memory went up: new contents
    IDirect3DTexture9 *t = it->second.tex;
    if (linear && it->second.sx > 1.5f && small_buffer(it->second.xw, it->second.xh)) return smoothed_rt(it->second, draw_serial);
    if (t != g_cur_rt) return t;
    static uint32_t snap_serial = ~0u;
    static IDirect3DTexture9 *snap_src, *snap;
    if (snap_serial != draw_serial || snap_src != t) {
        snap = snapshot_of(t);
        snap_src = t;
        snap_serial = draw_serial;
    }
    return snap;
}

// End of a --debug-frame frame: every host render target and depth view as PNG (colour and alpha), so the
// steps of a post-processing chain can be inspected.
void dump_render_targets(uint32_t frame)
{
    if (g_cfg.screenshot_dir.empty()) return;
    CreateDirectoryW(g_cfg.screenshot_dir.c_str(), nullptr);
    auto save = [&](const char *kind, uint64_t key, IDirect3DTexture9 *t) {
        if (!t) return;
        IDirect3DSurface9 *s = nullptr;
        if (FAILED(t->GetSurfaceLevel(0, &s))) return;
        char name[96];
        snprintf(name, sizeof name, "f%u_%s_%08x_%ux%u", frame, kind, (uint32_t)(key >> 24), (uint32_t)(key >> 12) & 0xFFF,
                 (uint32_t)key & 0xFFF);
        std::wstring base = g_cfg.screenshot_dir + L"\\" + widen(name);
        save_surface_png(s, (base + L".png").c_str(), false);
        save_surface_png(s, (base + L"_alpha.png").c_str(), true);
        s->Release();
    };
    for (auto &kv : g_rts) {
        rtsync::gpu_read(kv.second.sync);
        save("rt", kv.first, kv.second.tex);
    }
    for (auto &kv : g_zviews) save("zview", kv.first, kv.second);
    logf("[d3d] frame %u: %zu render targets and %zu depth views saved", frame, g_rts.size(), g_zviews.size());
}

bool is_backbuffer(const Surface *s) { return s == g_backbuffer; }
Surface *hle_backbuffer() { return g_backbuffer; }
Surface *hle_frontbuffer() { return g_frontbuffer; }
uint32_t backbuffer_data() { return g_backbuffer ? g_backbuffer->Data : 0; }
uint32_t depthbuffer_data() { return g_depthbuffer ? g_depthbuffer->Data : 0; }

void hle_flush() { pb_flush(); }

void block_until_vblank()
{
    uint32_t last = g_blocked_vb.load();
    uint32_t cur = g_vblank_count.load();
    uint32_t target = cur >= last ? cur + 1 : last + 1;
    while (g_vblank_count.load() < target) WaitForSingleObject(g_vblank_wake, 4);
    g_blocked_vb.store(g_vblank_count.load());
}

void sync_album_front_buffer()
{
    if (!g_cfg.rt_sync || !g_backbuffer) return;
    pb_flush();
    HostRT &rt = host_rt(g_backbuffer);
    // The game crops a fixed rectangle in 640x480 coordinates. Use the matching part of the Hor+ picture.
    const bool ok = rtsync::read_backbuffer(g_backbuffer, rt.xw, rt.xh, rt.tex, rt.w, rt.h, false);
    logf("[rtsync] album front buffer at frame %u: %ux%u -> %ux%u%s (%s)", g_frame_count.load() + 1,
         rt.w, rt.h, rt.xw, rt.xh, "", ok ? "read back" : "unavailable");
}

// ---- Direct3D ----

uint32_t __stdcall Direct3D_GetAdapterModeCount(uint32_t Adapter)
{
    DTRACE("%u", Adapter);
    return (uint32_t)(sizeof kModes / sizeof kModes[0]);
}

HRESULT __stdcall Direct3D_EnumAdapterModes(uint32_t Adapter, uint32_t Mode, DisplayMode *pMode)
{
    DTRACE("%u, %u, %p", Adapter, Mode, pMode);
    if (Mode >= sizeof kModes / sizeof kModes[0]) return D3DERR_INVALIDCALL;
    *pMode = kModes[Mode];
    return D3D_OK;
}

// Game code reads the device's copies directly: transforms at +0xC60 + State*0x40 (VIEW, PROJECTION,
// TEXTURE0-3, WORLD0-3) and the clipped viewport {X, Y, W, H, MinZ, MaxZ} at +0xEE0 (FUN_0016f770
// builds its view-projection from them).
constexpr uint32_t DEV_TRANSFORMS = 0x0C60, DEV_VIEWPORT = 0x0EE0;

HRESULT __stdcall Direct3D_CreateDevice(uint32_t Adapter, uint32_t DeviceType, uint32_t hFocusWindow, uint32_t BehaviorFlags,
                                        PresentParameters *pp, uint8_t **ppDevice)
{
    logf("[d3d] Direct3D_CreateDevice(adapter %u, type %u, flags 0x%x): %ux%u fmt 0x%x x%u, ms 0x%x, swap %u, depth %u fmt 0x%x, "
         "flags 0x%x, rate %u, interval 0x%x",
         Adapter, DeviceType, BehaviorFlags, pp->BackBufferWidth, pp->BackBufferHeight, pp->BackBufferFormat, pp->BackBufferCount,
         pp->MultiSampleType, pp->SwapEffect, pp->EnableAutoDepthStencil, pp->AutoDepthStencilFormat, pp->Flags,
         pp->FullScreen_RefreshRateInHz, pp->FullScreen_PresentationInterval);
    g_width = pp->BackBufferWidth ? pp->BackBufferWidth : 640;
    g_height = pp->BackBufferHeight ? pp->BackBufferHeight : 480;
    // The window and the host back buffer are the screen-sized output; the game renders into host render
    // targets at Xbox size x render scale, filtered into the back buffer at Swap.
    if (!host3d::open_window(g_cfg.window_w, g_cfg.window_h, g_cfg.widescreen ? 16 : 4, g_cfg.widescreen ? 9 : 3))
        return D3DERR_NOTAVAILABLE;
    if (!host3d::create_device()) return D3DERR_NOTAVAILABLE;
    RECT frame, pic; // the picture's size in the window (for --resolution native)
    host3d::frame_layout(&frame, &pic);
    g_native_w = pic.right - pic.left;
    g_native_h = pic.bottom - pic.top;
    setup_render_scale(g_native_w, g_native_h);
    logf("[d3d] rendering at %ux%u (x%.4g by x%.4g the Xbox's %dx%d, %s), picture in the window %ldx%ld", host_w(g_width),
         host_h(g_height), scale_x(), scale_y(), g_width, g_height, g_cfg.widescreen ? "widescreen 16:9" : "4:3",
         pic.right - pic.left, pic.bottom - pic.top);
    host3d::dev()->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &g_host_backbuffer);
    host3d::dev()->GetDepthStencilSurface(&g_host_depth);

    // The library's device object is static (g_Device at 0x279B50, up to D3D_g_pDevice); game code reads
    // some of its fields by absolute address, so use that storage.
    static float s_vs_constants[192][4];
    g_dev = (uint8_t *)(uintptr_t)addr_device_object();
    g_st.vs_constants = s_vs_constants;
    memset(s_vs_constants, 0, sizeof s_vs_constants);
    memset(g_dev, 0, DEVICE_SIZE);
    g_push_base = (uint32_t *)VirtualAlloc(nullptr, PUSH_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    g_push_dwords = PUSH_BYTES / 4;
    dev_field<uint32_t *>(DEV_PUT) = g_push_base;
    dev_field<uint32_t *>(DEV_THRESHOLD) = g_push_base + g_push_dwords - 0x4000; // keep 64 KB headroom
    dev_field<float>(0x096C) = 1.0f; // back buffer scale x (read by GetBackBufferScale, run natively)
    dev_field<float>(0x0970) = 1.0f; // back buffer scale y
    *(uint32_t *)(uintptr_t)addr_push_segment() = 0x2000;

    // The Xbox's frame buffers are linear (the video output scans them out of memory): the swizzled format codes
    // CreateDevice accepts become their LIN_ forms. Games read that format back: FF2 asks for X8R8G8B8 and, for its
    // screen copies (the camera's photo, the paused frame behind the menu, b5140), wraps the back buffer in a texture
    // header made from GetDesc's format and a pitch; with the swizzled code that was a 128x32 swizzled texture over
    // the buffer's (empty) memory, and every copy came out black.
    uint32_t bb_fmt = pp->BackBufferFormat ? pp->BackBufferFormat : XFMT_LIN_X8R8G8B8;
    switch (bb_fmt) {
    case XFMT_A1R5G5B5: bb_fmt = XFMT_LIN_A1R5G5B5; break;
    case XFMT_X1R5G5B5: bb_fmt = XFMT_LIN_X1R5G5B5; break;
    case XFMT_A4R4G4B4: bb_fmt = XFMT_LIN_A4R4G4B4; break;
    case XFMT_R5G6B5: bb_fmt = XFMT_LIN_R5G6B5; break;
    case XFMT_A8R8G8B8: bb_fmt = XFMT_LIN_A8R8G8B8; break;
    case XFMT_X8R8G8B8: bb_fmt = XFMT_LIN_X8R8G8B8; break;
    default: break;
    }
    g_backbuffer = make_surface(g_width, g_height, bb_fmt);
    g_frontbuffer = make_surface(g_width, g_height, bb_fmt);
    {
        uint32_t pitch, w, h;
        texture_level_offset(g_backbuffer, 0, 0, &pitch, &w, &h);
        rtsync::install(g_backbuffer->Data, pitch * h);
    }
    if (pp->EnableAutoDepthStencil)
        g_depthbuffer = make_surface(g_width, g_height, pp->AutoDepthStencilFormat ? pp->AutoDepthStencilFormat : XFMT_LIN_D24S8);
    dev_field<Surface *>(DEV_RENDERTARGET) = g_backbuffer;
    dev_field<Surface *>(DEV_ZBUFFER) = g_depthbuffer;
    g_st.render_target = g_backbuffer;
    g_st.depth_stencil = g_depthbuffer;
    bind_render_target(g_backbuffer, g_depthbuffer);
    g_st.viewport = {0, 0, (uint32_t)g_width, (uint32_t)g_height, 0.0f, 1.0f};
    g_requested_viewport = g_st.viewport;
    update_viewport_constants();
    memcpy(g_dev + DEV_VIEWPORT, &g_st.viewport, sizeof(Viewport));
    for (uint32_t i = 0; i < 10; i++) { // the library starts every transform as identity
        D3DMATRIX m = {};
        m._11 = m._22 = m._33 = m._44 = 1.0f;
        g_st.transforms[i] = m;
        memcpy(g_dev + DEV_TRANSFORMS + i * 0x40, &m, 0x40);
    }
    *(uint8_t **)(uintptr_t)addr_g_pdevice() = g_dev;
    if (ppDevice) *ppDevice = g_dev;
    init_default_states();
    render_state()[XRS_PRESENTATIONINTERVAL] = pp->FullScreen_PresentationInterval;
    pb_init(g_push_base);
    kthread_create(nullptr, nullptr, 0, 0, (uint32_t)(uintptr_t)&vblank_thread, 0, 0, false, "vblank");
    logf("[d3d] device object %p, push buffer %p (%u KB), back buffer surface %p, depth surface %p", g_dev, g_push_base,
         PUSH_BYTES / 1024, g_backbuffer, g_depthbuffer);
    return D3D_OK;
}

HRESULT __stdcall D3DDevice_GetDisplayMode(DisplayMode *pMode)
{
    DTRACE("%p", pMode);
    *pMode = kModes[0];
    pMode->Width = (uint32_t)g_width;
    pMode->Height = (uint32_t)g_height;
    return D3D_OK;
}

// D3DFIELD_STATUS {Field (1 odd, 2 even, 3 progressive), VBlankCount}: interlaced fields alternate.
void __stdcall D3DDevice_GetDisplayFieldStatus(uint32_t *pFieldStatus)
{
    DTRACE("%p", pFieldStatus);
    uint32_t vb = g_vblank_count.load();
    pFieldStatus[0] = (vb & 1) ? 1 : 2;
    pFieldStatus[1] = vb;
}

uint32_t __stdcall D3DDevice_Release()
{
    DTRACE("");
    return 1;
}

// ---- push buffer ----

uint32_t *__stdcall D3D_MakeRequestedSpace(uint32_t MinimumSpace, uint32_t RequestedSpace)
{
    DTRACE("0x%x, 0x%x", MinimumSpace, RequestedSpace);
    pb_flush();
    pb_reset();
    return dev_field<uint32_t *>(DEV_PUT);
}

uint32_t *__stdcall D3DDevice_BeginPush(uint32_t Count)
{
    DTRACE("%u", Count);
    uint32_t *put = dev_field<uint32_t *>(DEV_PUT);
    if (put + Count + 16 >= dev_field<uint32_t *>(DEV_THRESHOLD)) {
        pb_flush();
        pb_reset();
        put = dev_field<uint32_t *>(DEV_PUT);
    }
    return put;
}

void __stdcall D3DDevice_EndPush(uint32_t *pPush)
{
    DTRACE("%p", pPush);
    dev_field<uint32_t *>(DEV_PUT) = pPush;
    pb_flush();
}

void __stdcall D3DDevice_End()
{
    DTRACE("");
    pb_flush();
    pb_end_primitive();
}

// ---- frame ----

HRESULT __stdcall D3DDevice_Clear(uint32_t Count, const D3DRECT *pRects, uint32_t Flags, uint32_t Color, float Z, uint32_t Stencil)
{
    DTRACE("%u, %p, 0x%x, 0x%08x, %f, %u", Count, pRects, Flags, Color, Z, Stencil);
    pb_flush();
    if (debug_frame_active()) logf("[rt] Clear(%u rects, flags 0x%x, color 0x%08x, z %g)", Count, Flags, Color, Z);
    DWORD f = 0;
    if (Flags & XCLEAR_TARGET) f |= D3DCLEAR_TARGET;
    if (Flags & XCLEAR_ZBUFFER) f |= D3DCLEAR_ZBUFFER;
    if (Flags & XCLEAR_STENCIL) f |= D3DCLEAR_STENCIL;
    host3d::begin_scene();
    if (g_rt_no_alpha) Color |= 0xFF000000; // a target without alpha reads alpha 1 (see no_alpha_format)
    if ((Flags & XCLEAR_TARGET) && g_cur_hrt) {
        g_cur_hrt->write_serial = g_draw_serial;
        rtsync::gpu_write(g_cur_hrt->sync, g_draw_serial);
    }
    std::vector<D3DRECT> rects; // Xbox pixels -> render scale
    for (uint32_t i = 0; pRects && i < Count; i++) {
        RECT r = host_rect(pRects[i].x1, pRects[i].y1, pRects[i].x2, pRects[i].y2);
        rects.push_back({r.left, r.top, r.right, r.bottom});
    }
    host3d::dev()->Clear(pRects ? Count : 0, pRects ? rects.data() : nullptr, f, Color, Z, Stencil);
    return D3D_OK;
}

// The Xbox flips at a vblank: D3DRS_PRESENTATIONINTERVAL ONE/TWO/THREE/FOUR = flip after that many
// vblanks since the last flip; the _OR_IMMEDIATE variants (bit 31) flip at once when the frame is late,
// the plain ones wait for the next vblank; IMMEDIATE alone does not wait.
uint32_t g_last_flip_vb; // the vblank of the last flip (pace_swap; the in-between frame goes one vblank after it)

void pace_swap(uint32_t *out_now_vb = nullptr, uint32_t *out_missed = nullptr)
{
    uint32_t &last_vb = g_last_flip_vb;
    uint32_t iv = render_state()[XRS_PRESENTATIONINTERVAL];
    uint32_t n;
    bool recent_tick = false;
    switch (iv & 0xF) {
    case 0: n = (iv & 0x80000000) ? 0 : 1; break; // DEFAULT = ONE
    case 2: n = 2; break;
    case 4: n = 3; break;
    case 8: n = 4; break;
    default: n = 1; break;
    }
    if (n) {
        uint32_t target = last_vb + n, now = g_vblank_count.load();
        if (now >= target && !(iv & 0x80000000)) {
            // At 60 on a non-60-Hz desktop the vblank is a software deadline.
            // A frame just past it can use this unconsumed tick once. Waiting for
            // another tick here turned a 17-19 ms frame into a 33 ms frame.
            if (last_vb && iv == 1 && g_cfg.fps60) {
                const int64_t tick = g_timer_tick_qpc.load();
                static const int64_t grace = [] {
                    LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart*3/1000;
                }();
                LARGE_INTEGER clock;
                QueryPerformanceCounter(&clock);
                recent_tick = tick && clock.QuadPart >= tick && clock.QuadPart-tick <= grace &&
                              g_vblank_count.load() == now;
            }
            if (!recent_tick) target = now + 1;
        }
        while (g_vblank_count.load() < target) WaitForSingleObject(g_vblank_wake, 4); // Sleep(1) polling woke 0-2 ms late
    }
    uint32_t now_vb = g_vblank_count.load();
    uint32_t took = last_vb ? (now_vb - last_vb) : (n ? n : 1);
    uint32_t missed = (n && took > n) ? (took - n) : 0;
    if (out_now_vb) *out_now_vb = now_vb;
    if (out_missed) *out_missed = missed;
    perf::pace_end(now_vb - last_vb, n ? n : 1, recent_tick);
    // Report delivered presentation intervals over ten seconds of vblanks.
    // The first frame (no previous vblank) is not counted.
    static uint32_t win_frames, win_late, win_vb, win_wanted;
    static ULONGLONG last_told;
    if (last_vb && n) {
        uint32_t took = now_vb - last_vb;
        win_frames++;
        win_vb += took;
        win_wanted += n;
        if (took > n) win_late++;
        if (win_vb >= 600) {
            ULONGLONG t = GetTickCount64();
            if (win_late * 10 > win_frames && (!last_told || t - last_told >= 60000)) {
                logf("[d3d] pacing: %u of %u frames late, %.0f%% of requested presentation rate (%u fps)",
                     win_late, win_frames, 100.0 * win_wanted / win_vb, n == 1 ? 60u : 60u / n);
                last_told = t;
            }
            win_frames = win_late = win_vb = win_wanted = 0;
        }
    }
    last_vb = now_vb;
}

// Debug (--memdump "[*]ADDR:SIZE:F1,F2"): save SIZE bytes at ADDR (or at the pointer stored at ADDR) at the
// end of frames F1, F2... as mem_<frame>.bin in the --screenshot dir, to diff game state between frames.
void memdump_frame(uint32_t frame)
{
    if (g_cfg.memdump.empty() || g_cfg.screenshot_dir.empty()) return;
    std::string spec = narrow(g_cfg.memdump);
    const char *q = spec.c_str();
    bool deref = *q == '*';
    if (deref) q++;
    char *end = nullptr;
    uint32_t addr = (uint32_t)strtoul(q, &end, 16), size = end && *end == ':' ? (uint32_t)strtoul(end + 1, &end, 16) : 0;
    if (!size || !end || *end != ':') return;
    bool hit = false;
    for (const char *f = end + 1; *f;) {
        if ((uint32_t)strtoul(f, (char **)&f, 10) == frame) hit = true;
        if (*f == ',') f++;
        else break;
    }
    if (!hit) return;
    if (deref) addr = *(uint32_t *)(uintptr_t)addr;
    CreateDirectoryW(g_cfg.screenshot_dir.c_str(), nullptr);
    wchar_t name[64];
    swprintf(name, 64, L"\\mem_%u.bin", frame);
    FILE *fp = nullptr;
    if (!_wfopen_s(&fp, (g_cfg.screenshot_dir + name).c_str(), L"wb")) {
        fwrite((const void *)(uintptr_t)addr, 1, size, fp);
        fclose(fp);
        logf("[debug] memdump frame %u: %u bytes at %08x", frame, size, addr);
    }
}

// Clips (--rawvideo FILE): from --shot-start seconds for --clip-seconds, the picture as shown in the window,
// as raw BGRX frames (one per Swap). The picture is shrunk on the GPU into a small target first so the read
// back stays cheap and the game keeps its frame rate; "[capture] first frame" in the log lines it up with --wav.
void capture_frame()
{
    static FILE *fp;
    static IDirect3DSurface9 *shrunk, *sys;
    static uint32_t frames;
    static bool done;
    static ULONGLONG t0 = GetTickCount64();
    if (g_cfg.rawvideo.empty() || done) return;
    ULONGLONG ms = GetTickCount64() - t0, from = g_cfg.shot_start * 1000ull;
    if (ms < from) return;
    if (ms > from + g_cfg.clip_seconds * 1000ull) {
        if (fp) fclose(fp);
        fp = nullptr;
        done = true;
        logf("[capture] %u frames written", frames);
        return;
    }
    RECT frame, pic;
    host3d::frame_layout(&frame, &pic);
    UINT w = (UINT)(pic.right - pic.left) & ~1u, h = (UINT)(pic.bottom - pic.top) & ~1u; // even sizes for video encoders
    IDirect3DDevice9 *d = host3d::dev();
    if (!shrunk) {
        if (FAILED(d->CreateRenderTarget(w, h, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE, &shrunk, nullptr)) ||
            FAILED(d->CreateOffscreenPlainSurface(w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr)) ||
            _wfopen_s(&fp, g_cfg.rawvideo.c_str(), L"wb")) {
            done = true;
            logf("[capture] could not start");
            return;
        }
        logf("[capture] %ux%u BGRX frames at %d fps to %s", w, h, g_cfg.fps60 ? 60 : 30, narrow(g_cfg.rawvideo).c_str());
    }
    RECT src = {pic.left, pic.top, pic.left + (LONG)w, pic.top + (LONG)h};
    d->StretchRect(g_host_backbuffer, &src, shrunk, nullptr, D3DTEXF_POINT);
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(d->GetRenderTargetData(shrunk, sys)) && SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
        for (UINT y = 0; y < h; y++) fwrite((const uint8_t *)lr.pBits + y * lr.Pitch, 4, w, fp);
        sys->UnlockRect();
        if (++frames == 1) logf("[capture] first frame");
    }
}

// Every host target (all of them in D3DPOOL_DEFAULT): the colour targets, depth buffers, depth views, snapshot
// copies and anti-aliasing intermediates are dropped and come back on demand (their contents for one frame are
// lost; the game redraws them every frame). Textures still bound for sampling stay alive in Direct3D until the
// next draw replaces them.
namespace {

void watchdog_release() {}

void release_host_targets()
{
    host3d::end_scene();
    watchdog_release();
    IDirect3DDevice9 *d = host3d::dev();
    rtsync::release_all(d->TestCooperativeLevel() == D3D_OK); // what was drawn comes back from memory
    d->SetRenderTarget(0, g_host_backbuffer);
    d->SetDepthStencilSurface(g_host_depth);
    for (auto &kv : g_rts) {
        if (kv.second.tex) kv.second.tex->Release();
        if (kv.second.smooth) kv.second.smooth->Release();
    }
    g_rts.clear();
    for (auto &kv : g_zs) {
        if (kv.second.surf) kv.second.surf->Release();
        if (kv.second.tex) kv.second.tex->Release();
    }
    g_zs.clear();
    for (auto &kv : g_zviews)
        if (kv.second) kv.second->Release();
    g_zviews.clear();
    for (auto &kv : g_snapshots)
        if (kv.second) kv.second->Release();
    g_snapshots.clear();
    for (IDirect3DTexture9 *&t : g_aa_tex)
        if (t) {
            t->Release();
            t = nullptr;
        }
    g_cur_rt = nullptr;
    g_cur_hrt = nullptr;
}

// The game's current target and depth buffer bound again, with the viewport and scissor.
void rebind_game_target()
{
    bind_render_target(g_st.render_target ? g_st.render_target : g_backbuffer, g_st.depth_stencil);
    apply_viewport();
    if (g_scissor_on) {
        RECT r = host_rect(g_scissor.x1, g_scissor.y1, g_scissor.x2, g_scissor.y2);
        host3d::dev()->SetScissorRect(&r);
        host3d::dev()->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    }
}

} // namespace

void fit_viewport();

HRESULT reset_presentation(const PresentParameters &parameters)
{
    if (!g_backbuffer || !g_dev) return D3DERR_INVALIDCALL;
    if (parameters.BackBufferWidth != (uint32_t)g_width ||
        parameters.BackBufferHeight != (uint32_t)g_height) {
        logf("[d3d] unsupported presentation reset size %ux%u (device %dx%d)",
             parameters.BackBufferWidth, parameters.BackBufferHeight, g_width, g_height);
        return D3DERR_INVALIDCALL;
    }
    pb_flush();
    host3d::end_scene();
    // The Japanese D3D Reset ends in SetRenderTarget(backbuffer, depth) and Clear.
    // Rebind the HLE surfaces when an event starts a movie from an offscreen pass.
    Surface *color = parameters.BufferSurfaces[0] ? parameters.BufferSurfaces[0] : g_backbuffer;
    Surface *depth = parameters.EnableAutoDepthStencil
                         ? (parameters.DepthStencilSurface ? parameters.DepthStencilSurface : g_depthbuffer)
                         : nullptr;
    g_st.render_target = color;
    g_st.depth_stencil = depth;
    dev_field<Surface *>(DEV_RENDERTARGET) = color;
    dev_field<Surface *>(DEV_ZBUFFER) = depth;
    render_state()[XRS_PRESENTATIONINTERVAL] = parameters.FullScreen_PresentationInterval;
    bind_render_target(color, depth);
    g_requested_viewport = {0, 0, (uint32_t)g_width, (uint32_t)g_height, 0.0f, 1.0f};
    fit_viewport();
    forget_sent_state();
    DWORD clear = D3DCLEAR_TARGET | (depth ? D3DCLEAR_ZBUFFER : 0);
    const uint32_t depth_format = depth ? (depth->Format >> FMT_FORMAT_SHIFT) & 0xFF : 0;
    if (depth_format == XFMT_D24S8 || depth_format == XFMT_F24S8 ||
        depth_format == XFMT_LIN_D24S8 || depth_format == XFMT_LIN_F24S8)
        clear |= D3DCLEAR_STENCIL;
    HRESULT result = host3d::dev()->Clear(0, nullptr, clear, g_rt_no_alpha ? 0xFF000000 : 0, 1.0f, 0);
    if (FAILED(result)) {
        logf("[d3d] presentation reset clear failed 0x%08lx (flags 0x%lx, depth format 0x%x)",
             result, clear, depth_format);
        return result;
    }
    note_target_written(g_draw_serial);
    logf("[d3d] presentation reset bound %p (backbuffer=%d), depth %p, interval 0x%x",
         color, color == g_backbuffer, depth, parameters.FullScreen_PresentationInterval);
    return D3D_OK;
}

// Change the render size while running (between frames). Every host target was made at the old scale.
void change_render_scale(int pic_w, int pic_h)
{
    float ox = g_scale_x, oy = g_scale_y;
    setup_render_scale(pic_w, pic_h);
    if (fabsf(ox - g_scale_x) < 1e-4f && fabsf(oy - g_scale_y) < 1e-4f && !g_force_rebuild.exchange(false)) return;
    release_host_targets();
    rebind_game_target();
    logf("[d3d] render size changed to %ux%u (x%.4g by x%.4g)", host_w(g_width), host_h(g_height), g_scale_x, g_scale_y);
}

namespace {

// What the game set that goes to the device as it is and is not sent again at every draw (a Reset clears it).
const D3DTRANSFORMSTATETYPE kTransforms[10] = {D3DTS_VIEW,     D3DTS_PROJECTION,     D3DTS_TEXTURE0,       D3DTS_TEXTURE1,
                                               D3DTS_TEXTURE2, D3DTS_TEXTURE3,       D3DTS_WORLDMATRIX(0), D3DTS_WORLDMATRIX(1),
                                               D3DTS_WORLDMATRIX(2), D3DTS_WORLDMATRIX(3)};
D3DMATERIAL9 g_material;
bool g_material_set;
std::map<uint32_t, D3DLIGHT9> g_lights;
std::map<uint32_t, BOOL> g_lights_on;

// A Direct3D 9 device is lost when Windows takes the display from it: sleep and wake, the lock screen,
// Ctrl+Alt+Del, a UAC prompt. Present then fails and everything drawn is thrown away, so the picture stopped at the
// last frame (the game went on running). Once TestCooperativeLevel says the device can be reset, the host targets
// and the back buffer references are released, the device is Reset, and what the game set is sent again: the draws
// forget the states they sent, and the transforms, material, lights, target, viewport and scissor are set here.
// Game textures (D3DPOOL_MANAGED), shaders and vertex declarations survive a Reset.
bool g_device_lost;
ULONGLONG g_lost_since;
std::atomic<bool> g_reset_requested; // tests: press-file "reset" (the same path as a lost device)

void recover_device(bool force)
{
    IDirect3DDevice9 *d = host3d::dev();
    HRESULT hr = d->TestCooperativeLevel();
    if (hr == D3D_OK && force) {
        hr = D3DERR_DEVICENOTRESET;
        logf("[d3d] tests: resetting the device as if it had been lost");
    }
    if (hr == D3D_OK) {
        g_device_lost = false;
        return;
    }
    if (!g_device_lost) {
        g_device_lost = true;
        g_lost_since = GetTickCount64();
        logf("[d3d] the Direct3D device is lost (0x%08lx: sleep, lock screen...); drawing resumes when it can be reset", hr);
    }
    if (hr != D3DERR_DEVICENOTRESET) return; // still lost (D3DERR_DEVICELOST): ask again next frame
    sm2web::release_texture();
    release_host_targets();
    d->SetRenderTarget(0, g_host_backbuffer);
    d->SetDepthStencilSurface(g_host_depth);
    if (g_host_backbuffer) g_host_backbuffer->Release();
    if (g_host_depth) g_host_depth->Release();
    g_host_backbuffer = g_host_depth = nullptr;
    bool ok = host3d::reset_device();
    d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &g_host_backbuffer);
    d->GetDepthStencilSurface(&g_host_depth);
    if (!ok) return; // the next frame tries again
    forget_sent_state();
    for (int i = 0; i < 10; i++) d->SetTransform(kTransforms[i], &g_st.transforms[i]);
    if (g_material_set) d->SetMaterial(&g_material);
    for (auto &kv : g_lights) d->SetLight(kv.first, &kv.second);
    for (auto &kv : g_lights_on) d->LightEnable(kv.first, kv.second);
    rebind_game_target();
    g_device_lost = false;
    logf("[d3d] the Direct3D device was reset; drawing again after %.1f s", (GetTickCount64() - g_lost_since) / 1000.0);
}

} // namespace

void request_render_change() { g_render_request = true; }
void request_render_rebuild()
{
    g_force_rebuild = true;
    g_render_request = true;
}

// After each Swap: in native mode the render size follows the window once a resize has settled for 0.3 s.
void check_render_size()
{
    bool now = false;
    if (!g_cfg.rescale_at.empty()) { // tests: "S:factor,..." sets the render size to that factor x the window at S seconds
        static ULONGLONG t0 = GetTickCount64();
        static size_t next_item;
        std::string spec = narrow(g_cfg.rescale_at);
        size_t pos = 0;
        for (size_t i = 0; pos < spec.size(); i++) {
            size_t comma = spec.find(',', pos);
            std::string item = spec.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
            if (i == next_item && GetTickCount64() - t0 >= (ULONGLONG)(atof(item.c_str()) * 1000.0)) {
                size_t colon = item.find(':');
                g_cfg.render_factor = colon == std::string::npos ? 1.0f : (float)atof(item.c_str() + colon + 1);
                g_cfg.render_native = true;
                now = true;
                next_item++;
                break;
            }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
    }
    if (g_render_request.exchange(false)) { // PC SETTINGS chose a render size
        RECT frame, pic;
        host3d::frame_layout(&frame, &pic);
        g_native_w = pic.right - pic.left;
        g_native_h = pic.bottom - pic.top;
        change_render_scale(g_native_w, g_native_h);
        return;
    }
    if (!g_cfg.render_native) return;
    RECT frame, pic;
    host3d::frame_layout(&frame, &pic);
    int w = pic.right - pic.left, h = pic.bottom - pic.top;
    static int want_w, want_h;
    static ULONGLONG since;
    if (!now && w == g_native_w && h == g_native_h) return;
    if (w != want_w || h != want_h) {
        want_w = w;
        want_h = h;
        since = GetTickCount64();
    }
    if (!now && GetTickCount64() - since < 300) return;
    g_native_w = w;
    g_native_h = h;
    change_render_scale(w, h);
}

namespace ov {
namespace {
IDirect3DStateBlock9 *g_ov_sb;
IDirect3DSurface9 *g_ov_rt, *g_ov_z;
} // namespace

bool begin(int *w, int *h)
{
    IDirect3DDevice9 *d = host3d::dev();
    if (!d || !g_host_backbuffer) return false;
    RECT frame, pic;
    host3d::frame_layout(&frame, &pic);
    *w = frame.right;
    *h = frame.bottom;
    if (*w <= 0 || *h <= 0) return false;
    host3d::end_scene();
    d->CreateStateBlock(D3DSBT_ALL, &g_ov_sb);
    d->GetRenderTarget(0, &g_ov_rt);
    d->GetDepthStencilSurface(&g_ov_z);
    d->SetRenderTarget(0, g_host_backbuffer);
    d->SetDepthStencilSurface(nullptr);
    D3DVIEWPORT9 vp = {0, 0, (DWORD)*w, (DWORD)*h, 0.0f, 1.0f};
    d->SetViewport(&vp);
    d->SetVertexShader(nullptr);
    d->SetPixelShader(nullptr);
    d->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    d->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    d->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    d->SetRenderState(D3DRS_BLENDOP, D3DBLENDOP_ADD);
    d->SetRenderState(D3DRS_SEPARATEALPHABLENDENABLE, FALSE);
    for (D3DRENDERSTATETYPE rs : {D3DRS_ALPHATESTENABLE, D3DRS_STENCILENABLE, D3DRS_FOGENABLE, D3DRS_SCISSORTESTENABLE,
                                  D3DRS_ZENABLE, D3DRS_ZWRITEENABLE, D3DRS_LIGHTING, D3DRS_SRGBWRITEENABLE})
        d->SetRenderState(rs, FALSE);
    d->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    d->SetRenderState(D3DRS_COLORWRITEENABLE, 0xF);
    d->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
    d->SetTextureStageState(0, D3DTSS_ALPHAARG2, D3DTA_DIFFUSE);
    d->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    d->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
    d->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    d->SetTextureStageState(1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    d->SetTexture(1, nullptr);
    d->SetSamplerState(0, D3DSAMP_MINFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MAGFILTER, D3DTEXF_LINEAR);
    d->SetSamplerState(0, D3DSAMP_MIPFILTER, D3DTEXF_NONE);
    d->SetSamplerState(0, D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP);
    d->SetSamplerState(0, D3DSAMP_SRGBTEXTURE, FALSE);
    host3d::begin_scene();
    return true;
}

void end()
{
    IDirect3DDevice9 *d = host3d::dev();
    if (!d) return;
    host3d::end_scene();
    d->SetRenderTarget(0, g_ov_rt);
    d->SetDepthStencilSurface(g_ov_z);
    if (g_ov_sb) {
        g_ov_sb->Apply();
        g_ov_sb->Release();
        g_ov_sb = nullptr;
    }
    if (g_ov_rt) g_ov_rt->Release();
    if (g_ov_z) g_ov_z->Release();
    g_ov_rt = g_ov_z = nullptr;
    forget_sent_shaders();
}

void recompose() { present_backbuffer(); sm2prompt::draw(); }

bool present()
{
    if (host3d::present() == D3DERR_DEVICELOST || g_device_lost) recover_device(false);
    return !host3d::window_closed() && !exit_requested();
}

} // namespace ov

uint32_t __stdcall D3DDevice_Swap(uint32_t Flags)
{
    DTRACE("0x%x", Flags);
    pb_flush();
    perf::swap_begin();
    uint32_t now_vb = 0, missed_vb = 0;
    pace_swap(&now_vb, &missed_vb);
    if (g_cfg.dof) dof_before_2d(); // a frame without a HUD
    { perf::Scope compose(perf::kCompose); present_backbuffer(); }
    dof_frame_end();
    { perf::Scope menu(perf::kMenu);
    sm2prompt::draw();
    sm2web::draw();
    splash_first_swap(); // the credits card before the game's first frame (sm2_splash.cpp)
    sm2menu::on_swap();  // the port's pause menu: the game waits here while it is open (sm2_menu.cpp)
    sm2ui::on_swap(g_frame_count.load() + 1);
    sm2prompt::next_frame();
    if (g_user_shot.exchange(false)) user_screenshot(); // the picture as shown, before the corner display
    sm2menu::osd_frame(); // frame rate and short notices (fps_overlay, the screenshot's name)
    }
    capture_frame();
    uint32_t frames = ++g_frame_count;
    testlog_frame(frames); // --text-log (tests)
    gamedo_frame(frames);  // --game-do, --game-watch (tests)
    sm2_effects_frame();   // motion_blur setting -> the game's own blur flag
    rtsync::periodic(frames);
    memdump_frame(frames);
    if (g_cfg.debug_frame && frames == (g_cfg.debug_frame_end ? g_cfg.debug_frame_end : g_cfg.debug_frame)) {
        dump_render_targets(frames);
        char tag[32];
        snprintf(tag, sizeof tag, "f%u_screen", frames);
        screenshot_now(tag);
    }
    if (g_shot_requested.exchange(false)) { // tests: --press-file "shot:name"
        std::lock_guard<std::mutex> lk(g_shot_lock);
        screenshot_now(g_shot_tag.c_str());
    }
    static ULONGLONG t0 = GetTickCount64();
    static const bool periodic = !g_cfg.screenshot_dir.empty(); // --screenshot given
    if (periodic && (frames == 1 || frames % g_cfg.shot_every == 0) && GetTickCount64() - t0 >= g_cfg.shot_start * 1000ull) {
        char tag[32];
        snprintf(tag, sizeof tag, "frame_%05u", frames);
        screenshot_now(tag);
    }
    bool force = g_reset_requested.exchange(false);
    HRESULT presented;
    { perf::Scope present_call(perf::kPresentCall); presented=host3d::present(); }
    if (presented == D3DERR_DEVICELOST || g_device_lost || force) recover_device(force);
    check_render_size();
    perf::frame_end(host_w(g_width), host_h(g_height));
    dev_field<uint32_t>(DEV_SWAPCOUNT)++;
    uint32_t sc = ++g_swap_count;
    if (auto cb = dev_field<void(__cdecl *)(uint32_t *)>(DEV_SWAPCALLBACK)) {
        static std::atomic<bool> noted_swap{false};
        if (!noted_swap.exchange(true)) logf("[d3d] swap callback %s invoked by D3DDevice_Swap", sym_name((uint32_t)(uintptr_t)cb).c_str());
        uint32_t data[4] = {sc, now_vb, missed_vb, 8000};
        uint8_t old = xthread_raise_irql(2);
        cb(data);
        xthread_lower_irql(old);
    }
    if (frames % 60 == 0 || frames < 4)
        logf("[d3d] frame %u presented (%u draws, %u skipped since last report, iv=0x%x)", frames, g_st.draws,
             g_st.draws_skipped, render_state()[XRS_PRESENTATIONINTERVAL]);
    if (frames % 60 == 0 || frames < 4) g_st.draws = g_st.draws_skipped = 0;
    if (auto cb = dev_field<void(__cdecl *)(void *)>(DEV_VBLANKCALLBACK)) {
        static std::atomic<bool> noted{false};
        if (!noted.exchange(true)) logf("[d3d] vblank callback %s is set by the game", sym_name((uint32_t)(uintptr_t)cb).c_str());
    }
    return 0;
}

// ---- render targets ----

void fit_viewport();

HRESULT __stdcall D3DDevice_SetRenderTarget(Surface *pRenderTarget, Surface *pNewZStencil)
{
    DTRACE("%p, %p", pRenderTarget, pNewZStencil);
    pb_flush();
    if (pRenderTarget && debug_frame_active()) {
        uint32_t w, h;
        surface_size(pRenderTarget, &w, &h);
        logf("[rt] frame %u: SetRenderTarget %p data 0x%08x %ux%u fmt 0x%x%s, z %p (data 0x%08x fmt 0x%x) [common 0x%08x format 0x%08x size 0x%08x]",
             g_frame_count.load(), pRenderTarget, pRenderTarget->Data, w, h, (pRenderTarget->Format >> FMT_FORMAT_SHIFT) & 0xFF,
             pRenderTarget == g_backbuffer ? " (back buffer)" : "", pNewZStencil, pNewZStencil ? pNewZStencil->Data : 0,
             pNewZStencil ? (pNewZStencil->Format >> FMT_FORMAT_SHIFT) & 0xFF : 0, pRenderTarget->Common, pRenderTarget->Format,
             pRenderTarget->Size);
    }
    if (pRenderTarget) {
        g_st.render_target = pRenderTarget;
        dev_field<Surface *>(DEV_RENDERTARGET) = pRenderTarget;
    }
    g_st.depth_stencil = pNewZStencil;
    dev_field<Surface *>(DEV_ZBUFFER) = pNewZStencil;
    bind_render_target(g_st.render_target ? g_st.render_target : g_backbuffer, pNewZStencil);
    fit_viewport();
    return D3D_OK;
}

Surface *__stdcall D3DDevice_GetRenderTarget2()
{
    DTRACE("");
    Surface *s = g_st.render_target;
    if (s) s->Common++;
    return s;
}

Surface *__stdcall D3DDevice_GetDepthStencilSurface2()
{
    DTRACE("");
    Surface *s = g_st.depth_stencil;
    if (s) s->Common++;
    return s;
}

// ---- transforms, viewport, lights ----

void __stdcall D3DDevice_SetTransform(uint32_t State, const D3DMATRIX *pMatrix)
{
    DTRACE("%u, %p", State, pMatrix);
    if (State >= 10) return;
    g_st.transforms[State] = *pMatrix;
    memcpy(g_dev + DEV_TRANSFORMS + State * 0x40, pMatrix, 0x40);
    host3d::dev()->SetTransform(kTransforms[State], pMatrix);
}

void __stdcall D3DDevice_SetViewport(const Viewport *pViewport)
{
    DTRACE("%p: %u,%u %ux%u z %f-%f", pViewport, pViewport->X, pViewport->Y, pViewport->Width, pViewport->Height, pViewport->MinZ,
           pViewport->MaxZ);
    pb_flush();
    if (debug_frame_active())
        logf("[rt] SetViewport %u,%u %ux%u z %g-%g (render target %p)", pViewport->X, pViewport->Y, pViewport->Width, pViewport->Height,
             pViewport->MinZ, pViewport->MaxZ, g_st.render_target);
    g_requested_viewport = *pViewport;
    fit_viewport();
}

// Like the library's SetViewport (0x26ac00), clamp the requested viewport to the current render target
// before storing it and deriving the screen-space transform (c-38/c-37). This is also re-done when the
// render target changes: BLACK sets a 640x480 viewport once per frame and then draws its light shafts
// into a 160x120 buffer expecting the whole view there (with the 640x480 transform they came out 4x too
// large, anchored at the top-left). No library code was found that does this re-fit on the Xbox.
void fit_viewport()
{
    Viewport v = g_requested_viewport;
    uint32_t rw = (uint32_t)g_width, rh = (uint32_t)g_height;
    if (g_st.render_target && g_st.render_target != g_backbuffer) surface_size(g_st.render_target, &rw, &rh);
    if (v.X + v.Width >= rw) v.Width = v.X < rw ? rw - v.X : 0;
    if (v.Y + v.Height >= rh) v.Height = v.Y < rh ? rh - v.Y : 0;
    g_st.viewport = v;
    apply_viewport();
    update_viewport_constants();
    memcpy(g_dev + DEV_VIEWPORT, &g_st.viewport, sizeof(Viewport));
}

// XDK 5849 (0x3BFD20): a linear surface can be reinterpreted as 2x1 or 2x2 samples per
// raster pixel. NGL uses this for sky, cloud, distant city, particle and shadow passes.
// Each surface class has its own mode register. Color and stencil writes do not select the layout.
uint32_t raster_sample_mode()
{
    const Surface *rt = g_st.render_target;
    if (!rt) return 0;
    const uint32_t mode = render_state()[rt == g_backbuffer ? XRS_MULTISAMPLEMODE : XRS_MULTISAMPLERENDERTARGETMODE];
    if ((mode != 1 && mode != 2) || !format_info((rt->Format >> FMT_FORMAT_SHIFT) & 0xFF).linear) return 0;
    return mode;
}

template<class V>
static void screen_transform(const V &v, float *pScale, float *pOffset)
{
    const uint32_t mode = raster_sample_mode();
    const float x = mode ? 0.5f : 1.0f, y = mode == 2 ? 0.5f : 1.0f;
    const float sample_offset = mode && render_state()[XRS_MULTISAMPLEANTIALIAS] ? -0.5f : 0.0f;
    const float sx = g_dev ? dev_field<float>(DEV_SCREENOFFSET_X) : 0.0f, sy = g_dev ? dev_field<float>(DEV_SCREENOFFSET_Y) : 0.0f;
    const float zscale = 16777215.0f; // D24 depth buffer
    pScale[0] = v.Width * 0.5f * x;
    pScale[1] = -(v.Height * 0.5f * y);
    pScale[2] = (v.MaxZ - v.MinZ) * zscale;
    pScale[3] = 1.0f;
    pOffset[0] = v.X * x + pScale[0] + sx + sample_offset;
    pOffset[1] = v.Y * y - pScale[1] + sy + sample_offset;
    pOffset[2] = v.MinZ * zscale;
    pOffset[3] = 0.0f;
}

void viewport_transform(float *pScale, float *pOffset)
{
    screen_transform(g_st.viewport, pScale, pOffset);
}

// NV2A vertex programs output pixel coordinates of the render target. Translated shaders turn them back
// into clip space with this transform of the host viewport, so pixels land where they would on the Xbox
// even when the game's viewport is larger than the target.
void host_viewport_transform(float *pScale, float *pOffset)
{
    screen_transform(effective_viewport(), pScale, pOffset);
}

// The library keeps the transform in the reserved constants c-38 (scale) and c-37 (offset), which the
// screen-space epilogue of XDK-compiled vertex shaders reads.
void update_viewport_constants()
{
    if (!g_st.vs_constants || (g_st.shader_constant_mode & 0x10)) return; // D3DSCM_NORESERVEDCONSTANTS: game owns c-38/c-37
    viewport_transform(g_st.vs_constants[96 - 38], g_st.vs_constants[96 - 37]);
}

void __stdcall D3DDevice_GetViewportOffsetAndScale(float *pOffset, float *pScale)
{
    DTRACE("%p, %p", pOffset, pScale);
    viewport_transform(pScale, pOffset);
}

void __stdcall D3DDevice_SetScreenSpaceOffset(float x, float y)
{
    DTRACE("%f, %f", x, y);
    dev_field<float>(DEV_SCREENOFFSET_X) = x;
    dev_field<float>(DEV_SCREENOFFSET_Y) = y;
    update_viewport_constants();
}

// FUN_0026eaf0: writes the viewport transform into the push buffer (eax = push pointer, returns it
// advanced). Game code calls it after changing the screen-space offset fields directly.
uint32_t *__stdcall D3D_WriteViewportTransform(uint32_t *pPush)
{
    DTRACE("%p", pPush);
    update_viewport_constants();
    return pPush; // HLE applies the viewport directly; nothing to push
}

void __stdcall D3DDevice_SetMaterial(const D3DMATERIAL9 *pMaterial)
{
    DTRACE("%p", pMaterial);
    g_material = *pMaterial;
    g_material_set = true;
    host3d::dev()->SetMaterial(pMaterial);
}

void __stdcall D3DDevice_SetLight(uint32_t Index, const D3DLIGHT9 *pLight)
{
    DTRACE("%u, %p", Index, pLight);
    g_lights[Index] = *pLight;
    host3d::dev()->SetLight(Index, pLight);
}

void __stdcall D3DDevice_LightEnable(uint32_t Index, BOOL bEnable)
{
    DTRACE("%u, %d", Index, bEnable);
    g_lights_on[Index] = bEnable;
    host3d::dev()->LightEnable(Index, bEnable);
}

void __stdcall D3DDevice_SetScissors(uint32_t Count, BOOL Exclusive, const D3DRECT *pRects)
{
    DTRACE("%u, %d, %p", Count, Exclusive, pRects);
    pb_flush();
    IDirect3DDevice9 *d = host3d::dev();
    if (!Count || !pRects) {
        d->SetRenderState(D3DRS_SCISSORTESTENABLE, FALSE);
        g_scissor_on = false;
        return;
    }
    RECT r = host_rect(pRects[0].x1, pRects[0].y1, pRects[0].x2, pRects[0].y2);
    d->SetScissorRect(&r);
    d->SetRenderState(D3DRS_SCISSORTESTENABLE, TRUE);
    g_scissor = pRects[0];
    g_scissor_on = true;
    if (Count > 1 || Exclusive) KNOTE_ONCE("SetScissors with %u rects / exclusive %d: only the first rect is used", Count, Exclusive);
}

// ---- textures and streams ----

void __stdcall D3DDevice_SetTexture(uint32_t Stage, Resource *pTexture)
{
    DTRACE("%u, %p", Stage, pTexture);
    if (Stage >= 4) return;
    pb_flush();
    g_st.textures[Stage] = pTexture;
    ((Resource **)(g_dev + DEV_TEXTURES))[Stage] = pTexture;
}

void __stdcall D3DDevice_SetPalette(uint32_t Stage, Palette *pPalette)
{
    DTRACE("%u, %p", Stage, pPalette);
    if (Stage < 4) g_st.palettes[Stage] = pPalette;
}

void __stdcall D3DDevice_SetStreamSource(uint32_t StreamNumber, VertexBuffer *pStreamData, uint32_t Stride)
{
    DTRACE("%u, %p, %u", StreamNumber, pStreamData, Stride);
    if (StreamNumber >= 16) return;
    pb_flush();
    g_st.streams[StreamNumber] = {pStreamData, Stride, 0};
}

// ---- render / texture-stage states ----

void __stdcall D3DDevice_SetRenderStateNotInline(uint32_t State, uint32_t Value)
{
    DTRACE("%u, 0x%x", State, Value);
    pb_flush();
    if (State < XRS_MAX) write_render_state(State, Value);
}

static int simple_rs_index(uint32_t method)
{
    uint32_t m = method & 0x1FFCu;
    if (m >= 0x0260 && m <= 0x027C) return (int)(0 + (m - 0x0260) / 4);
    if (m >= 0x0A60 && m <= 0x0A7C) return (int)(10 + (m - 0x0A60) / 4);
    if (m >= 0x0A80 && m <= 0x0A9C) return (int)(18 + (m - 0x0A80) / 4);
    if (m >= 0x0AA0 && m <= 0x0ABC) return (int)(26 + (m - 0x0AA0) / 4);
    if (m >= 0x0AC0 && m <= 0x0ADC) return (int)(34 + (m - 0x0AC0) / 4);
    if (m >= 0x1E40 && m <= 0x1E5C) return (int)(45 + (m - 0x1E40) / 4);
    switch (m) {
    case 0x0288: return 8;
    case 0x028C: return 9;
    case 0x17F8: return 42;
    case 0x1E20: return 43;
    case 0x1E24: return 44;
    case 0x1E60: return 53;
    case 0x1E74: return 55;
    case 0x1E78: return 56;
    case 0x0354: return XRS_ZFUNC;
    case 0x033C: return XRS_ALPHAFUNC;
    case 0x0304: return XRS_ALPHABLENDENABLE;
    case 0x0300: return XRS_ALPHATESTENABLE;
    case 0x0340: return XRS_ALPHAREF;
    case 0x0344: return XRS_SRCBLEND;
    case 0x0348: return XRS_DESTBLEND;
    case 0x035C: return XRS_ZWRITEENABLE;
    case 0x0310: return XRS_DITHERENABLE;
    case 0x037C: return XRS_SHADEMODE;
    case 0x0358: return XRS_COLORWRITEENABLE;
    case 0x0374: return XRS_STENCILZFAIL;
    case 0x0378: return XRS_STENCILPASS;
    case 0x0364: return XRS_STENCILFUNC;
    case 0x0368: return XRS_STENCILREF;
    case 0x036C: return XRS_STENCILMASK;
    case 0x0360: return XRS_STENCILWRITEMASK;
    case 0x0350: return XRS_BLENDOP;
    case 0x034C: return XRS_BLENDCOLOR;
    case 0x09F8: return XRS_SWATHWIDTH;
    case 0x0384: return XRS_POLYGONOFFSETZSLOPESCALE;
    case 0x0388: return XRS_POLYGONOFFSETZOFFSET;
    case 0x0330: return XRS_POINTOFFSETENABLE;
    case 0x0334: return XRS_WIREFRAMEOFFSETENABLE;
    case 0x0338: return XRS_SOLIDOFFSETENABLE;
    case 0x1D78: return XRS_DEPTHCLIPCONTROL;
    case 0x147C: return XRS_STIPPLEENABLE;
    default: return -1;
    }
}

void __stdcall D3DDevice_SetRenderState_Simple(uint32_t Method, uint32_t Value)
{
    // SM2's pure-device inline setters call SetRenderState_Simple without always updating D3D_g_RenderState
    // (e.g. ALPHAFUNC, ALPHAREF, BLENDCOLOR). Flush pending draws first, then mirror into D3D_g_RenderState.
    DTRACE("method 0x%x, 0x%x", Method, Value);
    pb_flush();
    int idx = simple_rs_index(Method);
    if (idx >= 0) render_state()[idx] = Value;
}

#define RS_SETTER(fn, state)                         \
    void __stdcall fn(uint32_t Value)                \
    {                                                \
        DTRACE("0x%x", Value);                       \
        pb_flush();                                  \
        render_state()[state] = Value;               \
    }
RS_SETTER(D3DDevice_SetRenderState_NormalizeNormals, XRS_NORMALIZENORMALS)
RS_SETTER(D3DDevice_SetRenderState_StencilEnable, XRS_STENCILENABLE)
RS_SETTER(D3DDevice_SetRenderState_StencilFail, XRS_STENCILFAIL)
RS_SETTER(D3DDevice_SetRenderState_TextureFactor, XRS_TEXTUREFACTOR)

void __stdcall D3DDevice_SetTextureStageStateNotInline(uint32_t Stage, uint32_t Type, uint32_t Value)
{
    DTRACE("%u, %u, 0x%x", Stage, Type, Value);
    pb_flush();
    if (Stage < 4 && Type < 32) texture_state(Stage)[Type] = Value;
}

// FUN_002709a0: lazy state flush of the original library (processes the dirty flags). HLE applies state
// at draw time, so there is nothing to do.
void __stdcall D3D_FlushDirtyState() { DTRACE(""); }

// FUN_002695f0 (esi = device): fog/vertex-shader state upload of the original library.
void __stdcall D3D_UpdateFogState() { DTRACE(""); }

// ---- vertex shaders ----

HRESULT __stdcall D3DDevice_CreateVertexShader(const uint32_t *pDeclaration, const uint32_t *pFunction, uint32_t *pHandle,
                                               uint32_t Usage)
{
    VertexShader *vs = vs_create(pDeclaration, pFunction, Usage);
    if (!vs) return D3DERR_INVALIDCALL;
    *pHandle = (uint32_t)(uintptr_t)vs | 1;
    DTRACE("%p, %p, %p, 0x%x) -> handle 0x%x, %u elements, %u instructions (", pDeclaration, pFunction, pHandle, Usage, *pHandle,
           vs->num_elements, vs->program_insts);
    return D3D_OK;
}

void __stdcall D3DDevice_DeleteVertexShader(uint32_t Handle)
{
    DTRACE("0x%x", Handle);
    if (g_st.vertex_shader == Handle) g_st.vertex_shader = 0;
    vs_delete(vs_from_handle(Handle));
}

void __stdcall D3DDevice_SetVertexShader(uint32_t Handle)
{
    DTRACE("0x%x", Handle);
    pb_flush();
    g_st.vertex_shader = Handle;
}

// FUN_002690c0 (eax = handle): direct vertex shader selection used by inline game code.
void __stdcall D3D_SelectVertexShader(uint32_t Handle)
{
    DTRACE("0x%x", Handle);
    pb_flush();
    g_st.vertex_shader = Handle & ~0x10u;
}

static void set_vs_constants(int slot, const float *data, uint32_t count)
{
    pb_flush();
    if (debug_frame_active() && slot <= 59 && slot + (int)count > 58)
        logf("[rt] vertex constants %d+%u written (screen-space slots 58/59): %g %g %g %g", slot, count, data[0], data[1], data[2], data[3]);
    for (uint32_t i = 0; i < count; i++) {
        int r = slot + (int)i;
        if (r >= 0 && r < 192) memcpy(g_st.vs_constants[r], data + 4 * i, 16);
    }
}

void __stdcall D3DDevice_SetVertexShaderConstant1(int Register, const float *pConstantData)
{
    DTRACE("%d, %p", Register, pConstantData);
    set_vs_constants(Register, pConstantData, 1);
}

void __stdcall D3DDevice_SetVertexShaderConstant1Fast(int Register, const float *pConstantData)
{
    DTRACE("%d, %p", Register, pConstantData);
    set_vs_constants(Register, pConstantData, 1);
}

void __stdcall D3DDevice_SetVertexShaderConstant4(int Register, const float *pConstantData)
{
    DTRACE("%d, %p", Register, pConstantData);
    set_vs_constants(Register, pConstantData, 4);
}

// The count is in DWORDs (0x2699e0 pushes that many with SET_TRANSFORM_CONSTANT); callers fill the shadow
// themselves. Treating it as a constant count overwrote 3x as many following slots with stray memory.
void __stdcall D3DDevice_SetVertexShaderConstantNotInlineFast(int Register, const float *pConstantData, uint32_t DwordCount)
{
    DTRACE("%d, %p, %u", Register, pConstantData, DwordCount);
    set_vs_constants(Register, pConstantData, DwordCount / 4);
}

// ---- pixel shaders ----

// The handle points at {RefCount, D3DOwned, D3DPIXELSHADERDEF *}. Like the library, copy the program into
// render states 0-56 and PSTextureModes; draws translate whatever is there.
const PixelShaderDef *ps_def(uint32_t handle) { return handle ? *(const PixelShaderDef **)(uintptr_t)(handle + 8) : nullptr; }

void __stdcall D3DDevice_SetPixelShader(uint32_t Handle)
{
    DTRACE("0x%x", Handle);
    pb_flush();
    g_st.pixel_shader = Handle;
    if (const PixelShaderDef *def = ps_def(Handle)) {
        memcpy(render_state(), def, 57 * 4);
        render_state()[XRS_PSTEXTUREMODES] = def->PSTextureModes;
    }
}

void __stdcall D3DDevice_DeletePixelShader(uint32_t Handle)
{
    DTRACE("0x%x", Handle);
    if (g_st.pixel_shader == Handle) g_st.pixel_shader = 0;
}

void __stdcall D3DDevice_SetPixelShaderConstant(uint32_t Register, const float *pConstantData, uint32_t ConstantCount)
{
    DTRACE("%u, %p, %u", Register, pConstantData, ConstantCount);
    pb_flush();
    const PixelShaderDef *def = ps_def(g_st.pixel_shader);
    for (uint32_t i = 0; i < ConstantCount && Register + i < 16; i++) {
        memcpy(g_st.ps_constants[Register + i], pConstantData + 4 * i, 16);
        if (def) ps_set_constant(def, Register + i, pConstantData + 4 * i);
    }
}

// ---- fences ----

uint32_t __stdcall D3D_SetFence(uint32_t Flags)
{
    DTRACE("0x%x", Flags);
    pb_flush();
    ++g_gpu_time;
    dev_field<uint32_t>(DEV_GPUTIME) = g_gpu_time;
    return g_gpu_time;
}

BOOL __stdcall D3DDevice_IsFencePending(uint32_t Fence)
{
    DTRACE("%u", Fence);
    return FALSE; // HLE work completes synchronously
}

void __stdcall D3D_BlockOnTime(uint32_t Time, BOOL MakeSpace) { DTRACE("%u, %d", Time, MakeSpace); }

void request_device_reset() { g_reset_requested = true; }

void request_user_screenshot() { g_user_shot = true; }

// F12: the window's picture (output resolution, HUD and port overlays included) as screenshots\SM2-<time>.png
void user_screenshot()
{
    std::wstring dir = g_cfg.port_dir + L"\\screenshots";
    CreateDirectoryW(dir.c_str(), nullptr);
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[64];
    swprintf(name, 64, L"SM2-%04d%02d%02d-%02d%02d%02d-%03d.png", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond,
             t.wMilliseconds);
    bool ok = save_screenshot((dir + L"\\" + name).c_str());
    logf("[shot] screenshots\\%s: %s", narrow(name).c_str(), ok ? "saved" : "FAILED");
    sm2menu::notice(ok ? std::wstring(L"\u5df2\u4fdd\u5b58\u622a\u56fe ") + name : std::wstring(L"\u622a\u56fe\u5931\u8d25"),
                    ok ? std::wstring(L"Screenshot saved: ") + name : std::wstring(L"Screenshot failed"));
}

void request_screenshot(const char *tag)
{
    std::lock_guard<std::mutex> lk(g_shot_lock);
    g_shot_tag = tag;
    g_shot_requested = true;
}

} // namespace xd3d
