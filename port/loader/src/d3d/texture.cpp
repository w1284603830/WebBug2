// Xbox textures -> host textures. Swizzled (Morton order) and linear layouts are decoded on the CPU into
// A8R8G8B8, DXT data is uploaded as is. Host copies are cached per resource header and re-uploaded when
// the header changes, the game locks the texture, or its contents change. Contents are checked at the first
// use in a frame with a sampled hash; a texture that has not changed for a while ("settled") is looked at only
// when the write watch reports a change. Large settled textures hash only the touched page slices.
#include "d3d/device.h"
#include "d3d/dispatch.h"
#include "d3d/host.h"
#include "d3d/state.h"
#include "d3d/texture_pages.h"
#include "kernel/kmem_watch.h"
#include "perf.h"

#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace xd3d {
namespace {

struct Entry {
    IDirect3DBaseTexture9 *tex = nullptr;
    IDirect3DBaseTexture9 *sys = nullptr; // D3D9Ex staging copy (D3DPOOL_SYSTEMMEM)
    uint32_t data = 0, format = 0, size = 0, bytes = 0;
    const void *palette = nullptr; // P8 only
    uint32_t hash = 0;             // sampled hash at the last check
    uint32_t full = 0, palette_hash = 0;
    std::vector<uint32_t> pages;
    uint32_t seen_epoch = 0;       // write-watch epoch of the last look
    bool dirty = false;
    uint32_t checked_frame = ~0u; // the frame the contents were last checked (hashing on every bind cost ~8 ms a frame)
    uint32_t last_bind = 0; // distinct from checked_frame: a settled texture can skip checks
    uint32_t stable = 0;          // consecutive checks without a change
};

// A texture whose contents did not change for this many checks is settled (busy scenes bind hundreds of textures
// a frame; hashing each once a frame still cost ~3 ms). Textures that change (video frames, render-to-memory) stay
// at one check a frame; a Lock marks a texture dirty at once.
constexpr uint32_t kStableChecks = 30;
// The write watch is read every 4th frame (one read of the 64 MB costs ~0.1 ms; every frame was slower than the
// sampled checks it replaces), so a settled texture's change shows within 4 frames (16, or never, with sampling).
constexpr uint32_t kWatchEvery = 4;

std::unordered_map<const Resource *, Entry> g_cache;
CRITICAL_SECTION g_cs;
struct Init {
    Init() { InitializeCriticalSection(&g_cs); }
} g_init;
uint32_t g_watch_slot = ~0u, g_epoch; // frame / kWatchEvery of the last write-watch collection, and its epoch

uint32_t fmt_of(const PixelContainer *pc) { return (pc->Format >> FMT_FORMAT_SHIFT) & 0xFF; }

uint32_t sample_hash(const uint8_t *p, uint32_t bytes)
{
    uint32_t h = 2166136261u;
    uint32_t n = bytes / 4;
    const uint32_t *d = (const uint32_t *)p;
    uint32_t step = n > 8192 ? n / 4096 : 1;
    for (uint32_t i = 0; i < n; i += step) h = (h ^ d[i]) * 16777619u;
    return h;
}

// Every byte (four FNV-1a lanes, so it runs at memory speed).
uint32_t full_hash(const uint8_t *p, uint32_t bytes)
{
    uint32_t a = 2166136261u, b = a ^ 1, c = a ^ 2, d = a ^ 3;
    const uint32_t *w = (const uint32_t *)p;
    uint32_t n = bytes / 16;
    for (uint32_t i = 0; i < n; i++, w += 4) {
        a = (a ^ w[0]) * 16777619u;
        b = (b ^ w[1]) * 16777619u;
        c = (c ^ w[2]) * 16777619u;
        d = (d ^ w[3]) * 16777619u;
    }
    for (uint32_t i = n * 16; i < bytes; i++) a = (a ^ p[i]) * 16777619u;
    return a ^ (b * 3) ^ (c * 5) ^ (d * 7);
}

// Morton-order offset tables for one mip level.
struct Swizzle {
    uint32_t mx = 0, my = 0;
    Swizzle(uint32_t w, uint32_t h)
    {
        uint32_t bit = 1;
        for (uint32_t i = 1; i < w || i < h; i <<= 1) {
            if (i < w) { mx |= bit; bit <<= 1; }
            if (i < h) { my |= bit; bit <<= 1; }
        }
    }
    static uint32_t deposit(uint32_t v, uint32_t mask)
    {
        uint32_t r = 0;
        for (uint32_t b = 1; mask; b <<= 1) {
            uint32_t low = mask & (~mask + 1);
            if (v & b) r |= low;
            mask &= mask - 1;
        }
        return r;
    }
};

uint32_t expand5(uint32_t v) { return (v << 3) | (v >> 2); }
uint32_t expand6(uint32_t v) { return (v << 2) | (v >> 4); }
uint32_t expand4(uint32_t v) { return v * 17; }

// Decode one texel of an uncompressed Xbox format into A8R8G8B8.
uint32_t decode(uint32_t fmt, const uint8_t *p, const uint32_t *pal)
{
    uint32_t v16 = p[0] | (p[1] << 8);
    switch (fmt) {
    case XFMT_A8R8G8B8: case XFMT_LIN_A8R8G8B8: return *(const uint32_t *)p;
    case XFMT_X8R8G8B8: case XFMT_LIN_X8R8G8B8: return *(const uint32_t *)p | 0xFF000000;
    case XFMT_R5G6B5: case XFMT_LIN_R5G6B5:
        return 0xFF000000 | expand5(v16 >> 11) << 16 | expand6((v16 >> 5) & 63) << 8 | expand5(v16 & 31);
    case XFMT_A1R5G5B5: case XFMT_LIN_A1R5G5B5:
        return ((v16 & 0x8000) ? 0xFF000000 : 0) | expand5((v16 >> 10) & 31) << 16 | expand5((v16 >> 5) & 31) << 8 | expand5(v16 & 31);
    case XFMT_X1R5G5B5: case XFMT_LIN_X1R5G5B5:
        return 0xFF000000 | expand5((v16 >> 10) & 31) << 16 | expand5((v16 >> 5) & 31) << 8 | expand5(v16 & 31);
    case XFMT_A4R4G4B4: case XFMT_LIN_A4R4G4B4:
        return expand4(v16 >> 12) << 24 | expand4((v16 >> 8) & 15) << 16 | expand4((v16 >> 4) & 15) << 8 | expand4(v16 & 15);
    case XFMT_R6G5B5: case XFMT_LIN_R6G5B5:
        return 0xFF000000 | expand6(v16 >> 10) << 16 | expand5((v16 >> 5) & 31) << 8 | expand5(v16 & 31);
    case XFMT_L8: case XFMT_LIN_L8: return 0xFF000000 | p[0] * 0x010101u;
    case XFMT_AL8: case XFMT_LIN_AL8: return p[0] * 0x01010101u;
    case XFMT_A8: case XFMT_LIN_A8: return (uint32_t)p[0] << 24 | 0xFFFFFF;
    case XFMT_A8L8: case XFMT_LIN_A8L8: return (uint32_t)p[1] << 24 | p[0] * 0x010101u;
    case XFMT_L16: case XFMT_LIN_L16: return 0xFF000000 | p[1] * 0x010101u;
    case XFMT_P8: return pal ? pal[p[0]] : 0xFF000000 | p[0] * 0x010101u;
    case XFMT_R8B8: case XFMT_LIN_R8B8: return 0xFF000000 | (uint32_t)p[1] << 16 | p[0];
    case XFMT_G8B8: case XFMT_LIN_G8B8: return 0xFF000000 | (uint32_t)p[1] << 8 | p[0];
    case XFMT_V8U8: return 0xFF000000 | ((p[0] ^ 0x80u) << 16) | ((p[1] ^ 0x80u) << 8);
    case XFMT_A8B8G8R8: case XFMT_LIN_A8B8G8R8: { uint32_t v = *(const uint32_t *)p; return (v & 0xFF00FF00) | (v & 0xFF) << 16 | (v >> 16 & 0xFF); }
    case XFMT_B8G8R8A8: case XFMT_LIN_B8G8R8A8: { uint32_t v = *(const uint32_t *)p; return (v << 24) | (v >> 8); }
    case XFMT_R8G8B8A8: case XFMT_LIN_R8G8B8A8: { uint32_t v = *(const uint32_t *)p; return (v << 24) | (v >> 24 & 0xFF) << 16 | (v >> 16 & 0xFF) << 8 | (v >> 8 & 0xFF); }
    case XFMT_D24S8: case XFMT_LIN_D24S8: case XFMT_F24S8: case XFMT_LIN_F24S8: { uint32_t d = *(const uint32_t *)p >> 24; return 0xFF000000 | d * 0x010101u; }
    case XFMT_D16: case XFMT_LIN_D16: case XFMT_F16: case XFMT_LIN_F16: return 0xFF000000 | p[1] * 0x010101u;
    default: return 0xFFFF00FF; // magenta: format not handled
    }
}

uint32_t yuv_to_rgb(int y, int u, int v)
{
    int c = y - 16, d = u - 128, e = v - 128;
    auto clamp = [](int x) { return x < 0 ? 0 : x > 255 ? 255 : x; };
    int r = clamp((298 * c + 409 * e + 128) >> 8), g = clamp((298 * c - 100 * d - 208 * e + 128) >> 8),
        b = clamp((298 * c + 516 * d + 128) >> 8);
    return 0xFF000000 | r << 16 | g << 8 | b;
}

// Write level `level` of `pc` (from Xbox memory) into a locked host rect.
void upload_level(const PixelContainer *pc, uint32_t face, uint32_t level, uint8_t *dst, uint32_t dst_pitch, const uint32_t *pal)
{
    uint32_t fmt = fmt_of(pc);
    const FormatInfo &fi = format_info(fmt);
    uint32_t pitch, w, h;
    uint32_t off = texture_level_offset(pc, face, level, &pitch, &w, &h);
    const uint8_t *src = (const uint8_t *)phys_to_virt(pc->Data) + off;
    if (fi.compressed) {
        uint32_t rows = (h + 3) / 4;
        for (uint32_t y = 0; y < rows; y++) memcpy(dst + y * dst_pitch, src + y * pitch, pitch < dst_pitch ? pitch : dst_pitch);
        return;
    }
    uint32_t bpp = fi.bpp / 8;
    if (fmt == XFMT_YUY2 || fmt == XFMT_UYVY) {
        for (uint32_t y = 0; y < h; y++) {
            const uint8_t *s = src + y * pitch;
            uint32_t *d = (uint32_t *)(dst + y * dst_pitch);
            for (uint32_t x = 0; x + 1 < w; x += 2, s += 4) {
                int y0, y1, u, v;
                if (fmt == XFMT_YUY2) { y0 = s[0]; u = s[1]; y1 = s[2]; v = s[3]; }
                else { u = s[0]; y0 = s[1]; v = s[2]; y1 = s[3]; }
                d[x] = yuv_to_rgb(y0, u, v);
                d[x + 1] = yuv_to_rgb(y1, u, v);
            }
        }
        return;
    }
    if (fi.linear) {
        for (uint32_t y = 0; y < h; y++) {
            const uint8_t *s = src + y * pitch;
            uint32_t *d = (uint32_t *)(dst + y * dst_pitch);
            for (uint32_t x = 0; x < w; x++) d[x] = decode(fmt, s + x * bpp, pal);
        }
        return;
    }
    Swizzle sw(w, h);
    for (uint32_t y = 0; y < h; y++) {
        uint32_t oy = Swizzle::deposit(y, sw.my);
        uint32_t *d = (uint32_t *)(dst + y * dst_pitch);
        uint32_t ox = 0;
        for (uint32_t x = 0; x < w; x++) {
            d[x] = decode(fmt, src + (ox | oy) * bpp, pal);
            ox = (ox - sw.mx) & sw.mx; // next x in Morton order
        }
    }
}

D3DFORMAT host_format(uint32_t fmt)
{
    switch (fmt) {
    case XFMT_DXT1: return D3DFMT_DXT1;
    case XFMT_DXT3: return D3DFMT_DXT3;
    case XFMT_DXT5: return D3DFMT_DXT5;
    default: return D3DFMT_A8R8G8B8;
    }
}

uint32_t total_bytes(const PixelContainer *pc)
{
    uint32_t w, h, d, levels;
    pixel_container_dims(pc, &w, &h, &d, &levels);
    uint32_t pitch, lw, lh;
    bool cube = (pc->Format & FMT_CUBEMAP) != 0;
    uint32_t last = texture_level_offset(pc, cube ? 5 : 0, levels - 1, &pitch, &lw, &lh);
    const FormatInfo &fi = format_info(fmt_of(pc));
    return last + pitch * (fi.compressed ? (lh + 3) / 4 : lh);
}

// Refill an existing host texture (same size/format) from Xbox memory.
void refill(IDirect3DBaseTexture9 *base, IDirect3DBaseTexture9 *sys, Resource *r, Palette *pal)
{
    auto *pc = (PixelContainer *)r;
    const uint32_t *palette = pal ? (const uint32_t *)phys_to_virt(pal->Data) : nullptr;
    IDirect3DBaseTexture9 *target = sys ? sys : base;
    if (target->GetType() == D3DRTYPE_CUBETEXTURE) {
        auto *t = (IDirect3DCubeTexture9 *)target;
        for (uint32_t f = 0; f < 6; f++)
            for (uint32_t l = 0; l < t->GetLevelCount(); l++) {
                D3DLOCKED_RECT lr;
                if (SUCCEEDED(t->LockRect((D3DCUBEMAP_FACES)f, l, &lr, nullptr, 0))) {
                    upload_level(pc, f, l, (uint8_t *)lr.pBits, lr.Pitch, palette);
                    t->UnlockRect((D3DCUBEMAP_FACES)f, l);
                }
            }
    } else {
        auto *t = (IDirect3DTexture9 *)target;
        for (uint32_t l = 0; l < t->GetLevelCount(); l++) {
            D3DLOCKED_RECT lr;
            if (SUCCEEDED(t->LockRect(l, &lr, nullptr, 0))) {
                upload_level(pc, 0, l, (uint8_t *)lr.pBits, lr.Pitch, palette);
                t->UnlockRect(l);
            }
        }
    }
    if (sys && base) host3d::dev()->UpdateTexture(sys, base);
}

IDirect3DBaseTexture9 *create_and_upload(Resource *r, Palette *pal, IDirect3DBaseTexture9 **out_sys)
{
    *out_sys = nullptr;
    auto *pc = (PixelContainer *)r;
    uint32_t fmt = fmt_of(pc);
    uint32_t w, h, d, levels;
    pixel_container_dims(pc, &w, &h, &d, &levels);
    if (levels == 0) levels = 1;
    bool cube = (pc->Format & FMT_CUBEMAP) != 0;
    uint32_t dim = (pc->Format >> FMT_DIMENSION_SHIFT) & 0xF;
    if (dim == 3) {
        KNOTE_ONCE("volume textures are not uploaded yet (%ux%ux%u fmt %s)", w, h, d, format_info(fmt).name);
        return nullptr;
    }
    const uint32_t *palette = pal ? (const uint32_t *)phys_to_virt(pal->Data) : nullptr;
    D3DFORMAT hf = host_format(fmt);
    IDirect3DDevice9 *dev = host3d::dev();
    bool ex = host3d::is_ex();
    if (cube) {
        IDirect3DCubeTexture9 *gpu = nullptr, *sys = nullptr;
        if (ex) {
            if (FAILED(dev->CreateCubeTexture(w, levels, 0, hf, D3DPOOL_SYSTEMMEM, &sys, nullptr)) ||
                FAILED(dev->CreateCubeTexture(w, levels, 0, hf, D3DPOOL_DEFAULT, &gpu, nullptr))) {
                if (sys) sys->Release();
                if (gpu) gpu->Release();
                return nullptr;
            }
        } else {
            if (FAILED(dev->CreateCubeTexture(w, levels, 0, hf, D3DPOOL_MANAGED, &gpu, nullptr))) return nullptr;
        }
        IDirect3DCubeTexture9 *lock_t = ex ? sys : gpu;
        for (uint32_t f = 0; f < 6; f++)
            for (uint32_t l = 0; l < levels; l++) {
                D3DLOCKED_RECT lr;
                if (SUCCEEDED(lock_t->LockRect((D3DCUBEMAP_FACES)f, l, &lr, nullptr, 0))) {
                    upload_level(pc, f, l, (uint8_t *)lr.pBits, lr.Pitch, palette);
                    lock_t->UnlockRect((D3DCUBEMAP_FACES)f, l);
                }
            }
        if (ex) {
            dev->UpdateTexture(sys, gpu);
            *out_sys = sys;
        }
        return gpu;
    }
    IDirect3DTexture9 *gpu = nullptr, *sys = nullptr;
    if (ex) {
        if (FAILED(dev->CreateTexture(w, h, levels, 0, hf, D3DPOOL_SYSTEMMEM, &sys, nullptr)) ||
            FAILED(dev->CreateTexture(w, h, levels, 0, hf, D3DPOOL_DEFAULT, &gpu, nullptr))) {
            if (sys) sys->Release();
            if (gpu) gpu->Release();
            logf("[tex] CreateTexture (Ex) %ux%u x%u %s failed", w, h, levels, format_info(fmt).name);
            return nullptr;
        }
    } else {
        if (FAILED(dev->CreateTexture(w, h, levels, 0, hf, D3DPOOL_MANAGED, &gpu, nullptr))) {
            logf("[tex] CreateTexture %ux%u x%u %s failed", w, h, levels, format_info(fmt).name);
            return nullptr;
        }
    }
    IDirect3DTexture9 *lock_t = ex ? sys : gpu;
    for (uint32_t l = 0; l < levels; l++) {
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(lock_t->LockRect(l, &lr, nullptr, 0))) {
            upload_level(pc, 0, l, (uint8_t *)lr.pBits, lr.Pitch, palette);
            lock_t->UnlockRect(l);
        }
    }
    if (ex) {
        dev->UpdateTexture(sys, gpu);
        *out_sys = sys;
    }
    return gpu;
}

} // namespace

void pixel_container_dims(const PixelContainer *pc, uint32_t *w, uint32_t *h, uint32_t *d, uint32_t *levels)
{
    if (pc->Size) {
        *w = (pc->Size & SIZE_WIDTH_MASK) + 1;
        *h = ((pc->Size >> SIZE_HEIGHT_SHIFT) & 0xFFF) + 1;
        *d = 1;
        *levels = 1;
    } else {
        *w = 1u << ((pc->Format >> FMT_USIZE_SHIFT) & 0xF);
        *h = 1u << ((pc->Format >> FMT_VSIZE_SHIFT) & 0xF);
        *d = 1u << ((pc->Format >> FMT_PSIZE_SHIFT) & 0xF);
        *levels = (pc->Format >> FMT_MIPMAP_SHIFT) & 0xF;
        if (!*levels) *levels = 1;
    }
}

uint32_t texture_level_offset(const PixelContainer *pc, uint32_t face, uint32_t level, uint32_t *pitch, uint32_t *w, uint32_t *h)
{
    uint32_t tw, th, td, levels;
    pixel_container_dims(pc, &tw, &th, &td, &levels);
    const FormatInfo &fi = format_info(fmt_of(pc));
    if (pc->Size) { // linear: one level
        *pitch = (((pc->Size >> SIZE_PITCH_SHIFT) & 0xFF) + 1) * 64;
        *w = tw;
        *h = th;
        return 0;
    }
    auto level_bytes = [&](uint32_t l, uint32_t *p, uint32_t *lw, uint32_t *lh) {
        uint32_t x = tw >> l, y = th >> l;
        if (!x) x = 1;
        if (!y) y = 1;
        *lw = x;
        *lh = y;
        if (fi.compressed) {
            uint32_t bw = (x + 3) / 4, bh = (y + 3) / 4;
            *p = bw * fi.bpp * 2;
            return *p * bh;
        }
        *p = x * fi.bpp / 8;
        return *p * y;
    };
    uint32_t off = 0, p, lw, lh;
    if (face) {
        uint32_t face_bytes = 0;
        for (uint32_t l = 0; l < levels; l++) face_bytes += level_bytes(l, &p, &lw, &lh);
        face_bytes = (face_bytes + 127) & ~127u; // cube faces are 128-byte aligned
        off = face * face_bytes;
    }
    for (uint32_t l = 0; l < level; l++) off += level_bytes(l, &p, &lw, &lh);
    level_bytes(level, pitch, w, h);
    return off;
}

IDirect3DBaseTexture9 *host_texture(Resource *r, Palette *pal)
{
    if (!r || !r->Data) return nullptr;
    perf::Scope perf_scope(perf::kTexture);
    auto *pc = (PixelContainer *)r;
    EnterCriticalSection(&g_cs);
    Entry &e = g_cache[r];
    uint32_t frame = g_frame_count.load(std::memory_order_relaxed);
    e.last_bind = frame;
    bool watch = kmem_watch_active();
    if (watch && frame / kWatchEvery != g_watch_slot) {
        g_watch_slot = frame / kWatchEvery;
        g_epoch = kmem_watch_collect();
        watch = kmem_watch_active();
    }
    // Only P8 textures use the palette (the stage keeps the last palette set, whatever is bound with it).
    bool p8 = fmt_of(pc) == XFMT_P8;
    const void *palptr = p8 && pal ? phys_to_virt(pal->Data) : nullptr;
    bool same_shape = e.tex && e.data == pc->Data && e.format == pc->Format && e.size == pc->Size;
    bool same = same_shape && !e.dirty && e.palette == palptr;
    auto hit = [&]() {
        IDirect3DBaseTexture9 *t = e.tex;
        LeaveCriticalSection(&g_cs);
        return t;
    };
    if (same && e.checked_frame == frame) return hit(); // one look a frame
    uint32_t bytes = 0;
    const auto *data = static_cast<const uint8_t *>(phys_to_virt(pc->Data));
    auto check_contents = [&](bool seed, bool texture_written, bool palette_written) {
        bool changed = false;
        uint32_t read = 0;
        if (texture_written && bytes >= 16384) {
            changed = check_texture_pages(e.pages,data,pc->Data,bytes,e.seen_epoch,seed,
                [&](uint32_t where,uint32_t size) { return watch ? kmem_watch_last(where,size) : ~0u; },
                full_hash,read);
            if (!seed) perf::add_texture_check(bytes,read);
        } else if (texture_written) {
            uint32_t value = full_hash(data,bytes);
            changed = !seed && value != e.full;
            e.full = value;
        }
        if (palette_written && palptr) {
            uint32_t value = full_hash(static_cast<const uint8_t *>(palptr),1024);
            changed |= !seed && value != e.palette_hash;
            e.palette_hash = value;
        }
        return changed;
    };
    bool stale = false;
    if (same && e.stable >= kStableChecks) {
        if (!watch) {
            if (((frame + ((uintptr_t)r >> 6)) & 15) != 0) return hit();
        } else if (e.seen_epoch == g_epoch) return hit();
        e.checked_frame = frame;
        bytes = e.bytes;
        bool written = !watch || kmem_watch_last(pc->Data,bytes) > e.seen_epoch;
        bool pal_written = palptr && (!watch || kmem_watch_last(pal->Data,1024) > e.seen_epoch);
        stale = check_contents(false,written,pal_written);
        e.seen_epoch = g_epoch;
        if (!stale) return hit();
    }
    e.checked_frame = frame;
    e.seen_epoch = g_epoch;
    if (!bytes) bytes = e.bytes = total_bytes(pc);
    uint32_t hash = sample_hash((const uint8_t *)phys_to_virt(pc->Data), bytes);
    if (palptr) hash ^= sample_hash((const uint8_t *)palptr, 1024);
    stale = stale || !same || e.hash != hash;
    e.stable = stale ? 0 : std::min<uint32_t>(e.stable + 1, kStableChecks);
    // Settling (only reached from kStableChecks - 1: a settled texture takes the branch above): from now on only
    // written pages are looked at, so take the baseline of every byte.
    if (!stale && e.stable == kStableChecks) check_contents(true,true,true);
    if (stale && same_shape) { // contents changed (video frames, render-to-memory): refill in place
        refill(e.tex, e.sys, r, pal);
        perf::add_texture_upload(bytes);
        e.palette = palptr;
        e.hash = hash;
        e.dirty = false;
        stale = false;
    }
    if (stale) {
        if (e.tex) e.tex->Release();
        if (e.sys) { e.sys->Release(); e.sys = nullptr; }
        e.tex = create_and_upload(r, pal, &e.sys);
        perf::add_texture_upload(bytes);
        e.data = pc->Data;
        e.format = pc->Format;
        e.size = pc->Size;
        e.palette = palptr;
        e.hash = hash;
        e.dirty = false;
        static std::atomic<int> uploads{0};
        if (++uploads <= 40 || g_trace_d3d) {
            uint32_t w, h, d, l;
            pixel_container_dims(pc, &w, &h, &d, &l);
            logf("[tex] upload %p: %ux%u x%u %s%s, data 0x%08x", r, w, h, l, format_info(fmt_of(pc)).name,
                 (pc->Format & FMT_CUBEMAP) ? " cube" : "", pc->Data);
        }
    }
    IDirect3DBaseTexture9 *t = e.tex;
    LeaveCriticalSection(&g_cs);
    return t;
}

void texture_mark_dirty(const Resource *r)
{
    EnterCriticalSection(&g_cs);
    auto it = g_cache.find(r);
    if (it != g_cache.end()) it->second.dirty = true;
    LeaveCriticalSection(&g_cs);
}

void texture_forget(const Resource *r)
{
    EnterCriticalSection(&g_cs);
    auto it = g_cache.find(r);
    if (it != g_cache.end()) {
        if (it->second.tex) it->second.tex->Release();
        if (it->second.sys) it->second.sys->Release();
        g_cache.erase(it);
    }
    LeaveCriticalSection(&g_cs);
}

// SwitchTexture creates synthetic headers per address/format, with no guest
// Release when a city block streams out. Retire only the reconstructible host
// copies after a long absence. Bound headers and all guest memory stay intact.
void texture_maintenance(uint32_t frame)
{
    if (frame % 120) return;
    static unsigned retired;
    EnterCriticalSection(&g_cs);
    unsigned budget = 16;
    for (auto it = g_cache.begin(); budget && it != g_cache.end();) {
        const Resource *r = it->first;
        Entry &e = it->second;
        if (frame - e.last_bind < 1800 || r == g_st.textures[0] || r == g_st.textures[1] ||
            r == g_st.textures[2] || r == g_st.textures[3]) {
            ++it;
            continue;
        }
        if (e.tex) e.tex->Release();
        if (e.sys) e.sys->Release();
        it = g_cache.erase(it);
        ++retired;
        --budget;
    }
    const size_t cached = g_cache.size();
    LeaveCriticalSection(&g_cs);
    if (frame % 3600 == 0) {
        logf("[tex] frame=%u cached=%zu retired=%u since last report", frame, cached, retired);
        retired = 0;
    }
}

} // namespace xd3d
