// Render targets in the game's memory and the host textures that replace them (see rt_sync.h).
//
// Page protection follows the records: a page that lies wholly inside a target is no-access while the target is
// kGpu and read-only while it is kSynced; every other page stays read-write. Pages a target shares with other data
// (a target that does not start or end on a page boundary: FF2's heap keeps its block headers and file buffers next
// to the paused frame behind the menu) are never protected, so only the CPU's use of the target itself faults; a
// read of the target's few bytes on such a page before any other can see the memory as it was.
//
// The fault handler (a vectored handler, ahead of the crash logger) and kmem_touch (a buffer about to go to Windows,
// whose own reads and writes would fail instead of faulting) bring the targets on the touched pages up to date: the
// kGpu ones, with every target overlapping them in memory (and so on), are read back in draw order, so where targets
// alias the last one drawn wins, as in the Xbox's memory. A read leaves them kSynced; a write leaves them, and the
// kSynced targets among them, kCpu. A target read back in kStreakOff frames in a row is not tracked any more (the CPU
// touches it every frame, and a read-back a frame stalls the GPU); a log line says so. Freed memory is no longer
// tracked (kmem_set_free_hook), and neither is memory the game's own heap frees or hands out again (forget_range,
// called from the heap hooks in ff2_patches.cpp): FF2 puts the paused frame behind its menu in that heap, and a
// target left tracked after the menu closed was read back over the heap blocks that reused its memory (0.1.12 and
// earlier: the save point crashed in the heap after the menu had been open).
#include "d3d/rt_sync.h"

#include "d3d/host.h"
#include "kernel/kmem_watch.h"
#include "kernel/xboxkrnl.h"
#include "xthread.h"

#include <algorithm>
#include <intrin.h>
#include <string>
#include <unordered_map>
#include <vector>

namespace xd3d::rtsync {
namespace {

constexpr uint32_t kPage = 0x1000;
constexpr uint32_t kPages = CONTIGUOUS_SIZE / kPage;
constexpr uint32_t kLowest = 0x00100000; // contiguous memory below 1 MB is never handed out (k_memory.cpp)
constexpr uint32_t kStreakOff = 8;
const DWORD kProt[3] = {PAGE_EXECUTE_READWRITE, PAGE_EXECUTE_READ, PAGE_NOACCESS};
uint8_t *const kBase = (uint8_t *)(uintptr_t)CONTIGUOUS_BASE;

CRITICAL_SECTION g_lock;
bool g_installed;
DWORD g_render_tid;
uint32_t g_bb_lo, g_bb_hi; // the back buffer (physical): not tracked
std::vector<Record *> g_records;
std::unordered_map<uint64_t, Record *> g_by_key;
uint8_t g_prot[kPages]; // the protection set on each page (index into kProt)
std::atomic<uint32_t> g_readbacks, g_uploads, g_faults, g_touches;
uint32_t g_logged;

struct Lock {
    Lock() { EnterCriticalSection(&g_lock); }
    ~Lock() { LeaveCriticalSection(&g_lock); }
};

// The pages wholly inside the target (none for a target smaller than a page between two boundaries).
bool guarded(const Record *r, uint32_t *first, uint32_t *last)
{
    uint32_t lo = (uint32_t)(r->lo - kBase), hi = (uint32_t)(r->hi - kBase);
    *first = (lo + kPage - 1) / kPage;
    if (hi / kPage == 0) return false;
    *last = hi / kPage - 1;
    return *first <= *last;
}
bool guards(const Record *r, uint32_t first, uint32_t last)
{
    uint32_t f, l;
    return guarded(r, &f, &l) && f <= last && l >= first;
}
bool overlaps(const Record *a, const Record *b) { return a->lo < b->hi && b->lo < a->hi; }
uint8_t level(const Record *r)
{
    if (r->off) return 0;
    uint8_t s = r->state.load(std::memory_order_relaxed);
    return s == kGpu ? 2 : s == kSynced ? 1 : 0;
}
// A target the CPU's access must bring up to date: drawn (kGpu), or for a write also kSynced (it becomes kCpu).
bool relevant(const Record *r, bool write)
{
    uint8_t lv = level(r);
    return lv == 2 || (write && lv == 1);
}

// Pages [first, last] to the protection their records want.
void apply(uint32_t first, uint32_t last)
{
    std::vector<uint8_t> want(last - first + 1, 0);
    for (const Record *r : g_records) {
        uint8_t lv = level(r);
        uint32_t f, l;
        if (!lv || !guarded(r, &f, &l) || f > last || l < first) continue;
        for (uint32_t p = std::max(first, f), e = std::min(last, l); p <= e; p++) want[p - first] = std::max(want[p - first], lv);
    }
    for (uint32_t p = first; p <= last;) {
        uint8_t v = want[p - first];
        if (g_prot[p] == v) {
            p++;
            continue;
        }
        uint32_t q = p;
        while (q < last && want[q + 1 - first] == v && g_prot[q + 1] != v) q++;
        DWORD old;
        if (VirtualProtect(kBase + p * kPage, (q - p + 1) * kPage, kProt[v], &old))
            memset(g_prot + p, v, q - p + 1);
        else
            logf("[rtsync] VirtualProtect(%p, %u pages) failed (%lu)", kBase + p * kPage, q - p + 1, GetLastError());
        p = q + 1;
    }
}

void open_pages(uint32_t first, uint32_t last) // read-write, for a write-back (apply sets them again afterwards)
{
    DWORD old;
    if (VirtualProtect(kBase + first * kPage, (last - first + 1) * kPage, PAGE_EXECUTE_READWRITE, &old))
        memset(g_prot + first, 0, last - first + 1);
}

// ---- formats: what the read-back and the upload handle (the colour formats a target can have) ----

bool supported(uint32_t f)
{
    switch (f) {
    case XFMT_A8R8G8B8: case XFMT_LIN_A8R8G8B8: case XFMT_X8R8G8B8: case XFMT_LIN_X8R8G8B8:
    case XFMT_R5G6B5: case XFMT_LIN_R5G6B5: case XFMT_X1R5G5B5: case XFMT_LIN_X1R5G5B5:
    case XFMT_A1R5G5B5: case XFMT_LIN_A1R5G5B5: case XFMT_A4R4G4B4: case XFMT_LIN_A4R4G4B4:
    case XFMT_A8B8G8R8: case XFMT_LIN_A8B8G8R8: case XFMT_B8G8R8A8: case XFMT_LIN_B8G8R8A8:
    case XFMT_R8G8B8A8: case XFMT_LIN_R8G8B8A8: return true;
    default: return false;
    }
}

uint32_t encode(uint32_t f, uint32_t c) // A8R8G8B8 -> the texel's bits
{
    uint32_t a = c >> 24, r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    switch (f) {
    case XFMT_X8R8G8B8: case XFMT_LIN_X8R8G8B8: return c | 0xFF000000;
    case XFMT_R5G6B5: case XFMT_LIN_R5G6B5: return (r >> 3) << 11 | (g >> 2) << 5 | b >> 3;
    case XFMT_X1R5G5B5: case XFMT_LIN_X1R5G5B5: return 0x8000 | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3;
    case XFMT_A1R5G5B5: case XFMT_LIN_A1R5G5B5: return (a >= 0x80 ? 0x8000 : 0) | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3;
    case XFMT_A4R4G4B4: case XFMT_LIN_A4R4G4B4: return (a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4;
    case XFMT_A8B8G8R8: case XFMT_LIN_A8B8G8R8: return (c & 0xFF00FF00) | b << 16 | r;
    case XFMT_B8G8R8A8: case XFMT_LIN_B8G8R8A8: return c << 8 | a;
    case XFMT_R8G8B8A8: case XFMT_LIN_R8G8B8A8: return r << 24 | g << 16 | b << 8 | a;
    default: return c;
    }
}

uint32_t expand5(uint32_t v) { return (v << 3) | (v >> 2); }
uint32_t expand6(uint32_t v) { return (v << 2) | (v >> 4); }

uint32_t decode(uint32_t f, uint32_t v) // the texel's bits -> A8R8G8B8 (as texture.cpp decodes them)
{
    switch (f) {
    case XFMT_X8R8G8B8: case XFMT_LIN_X8R8G8B8: return v | 0xFF000000;
    case XFMT_R5G6B5: case XFMT_LIN_R5G6B5:
        return 0xFF000000 | expand5(v >> 11 & 31) << 16 | expand6(v >> 5 & 63) << 8 | expand5(v & 31);
    case XFMT_X1R5G5B5: case XFMT_LIN_X1R5G5B5:
        return 0xFF000000 | expand5(v >> 10 & 31) << 16 | expand5(v >> 5 & 31) << 8 | expand5(v & 31);
    case XFMT_A1R5G5B5: case XFMT_LIN_A1R5G5B5:
        return (v & 0x8000 ? 0xFF000000 : 0) | expand5(v >> 10 & 31) << 16 | expand5(v >> 5 & 31) << 8 | expand5(v & 31);
    case XFMT_A4R4G4B4: case XFMT_LIN_A4R4G4B4:
        return (v >> 12 & 15) * 17 << 24 | (v >> 8 & 15) * 17 << 16 | (v >> 4 & 15) * 17 << 8 | (v & 15) * 17;
    case XFMT_A8B8G8R8: case XFMT_LIN_A8B8G8R8: return (v & 0xFF00FF00) | (v & 0xFF) << 16 | (v >> 16 & 0xFF);
    case XFMT_B8G8R8A8: case XFMT_LIN_B8G8R8A8: return v << 24 | v >> 8;
    case XFMT_R8G8B8A8: case XFMT_LIN_R8G8B8A8: return v << 24 | (v >> 24) << 16 | (v >> 16 & 0xFF) << 8 | (v >> 8 & 0xFF);
    default: return v;
    }
}

uint32_t deposit(uint32_t v, uint32_t mask) // the bits of v into the set bits of mask (Morton order)
{
    uint32_t r = 0;
    for (uint32_t b = 1; mask; b <<= 1) {
        uint32_t low = mask & (~mask + 1);
        if (v & b) r |= low;
        mask &= mask - 1;
    }
    return r;
}

// Byte offsets of the texel columns and rows (linear: x * bpp and y * pitch; swizzled: the Morton bits of x and y).
void layout(const Record *r, std::vector<uint32_t> &ox, std::vector<uint32_t> &oy)
{
    ox.resize(r->xw);
    oy.resize(r->xh);
    if (r->linear) {
        for (uint32_t x = 0; x < r->xw; x++) ox[x] = x * r->bpp;
        for (uint32_t y = 0; y < r->xh; y++) oy[y] = y * r->pitch;
        return;
    }
    uint32_t mx = 0, my = 0, bit = 1;
    for (uint32_t i = 1; i < r->xw || i < r->xh; i <<= 1) {
        if (i < r->xw) { mx |= bit; bit <<= 1; }
        if (i < r->xh) { my |= bit; bit <<= 1; }
    }
    for (uint32_t x = 0; x < r->xw; x++) ox[x] = deposit(x, mx) * r->bpp;
    for (uint32_t y = 0; y < r->xh; y++) oy[y] = deposit(y, my) * r->bpp;
}

// The record's Xbox side from the surface the game draws into; false when it cannot be tracked.
bool describe(Record *r, const PixelContainer *s, bool backbuffer = false)
{
    uint32_t f = (s->Format >> FMT_FORMAT_SHIFT) & 0xFF;
    if (!supported(f) || !r->xw || !r->xh) return false;
    const FormatInfo &fi = format_info(f);
    uint32_t bpp = fi.bpp / 8, pitch, bytes;
    if (fi.linear) {
        pitch = s->Size ? (((s->Size >> SIZE_PITCH_SHIFT) & 0xFF) + 1) * 64 : r->xw * bpp;
        if (pitch < r->xw * bpp) return false;
        bytes = pitch * (r->xh - 1) + r->xw * bpp;
    } else {
        if ((r->xw & (r->xw - 1)) || (r->xh & (r->xh - 1))) return false;
        pitch = r->xw * bpp;
        bytes = r->xw * r->xh * bpp;
    }
    uint32_t phys = s->Data & 0x7FFFFFFF;
    if (phys < kLowest || (uint64_t)phys + bytes > CONTIGUOUS_SIZE) return false;
    if (!backbuffer && phys < g_bb_hi && phys + bytes > g_bb_lo) return false;
    r->xfmt = f;
    r->bpp = bpp;
    r->linear = fi.linear;
    r->pitch = pitch;
    r->data = phys;
    r->lo = kBase + phys;
    r->hi = r->lo + bytes;
    return true;
}

const char *fmt_name(const Record *r) { return format_info(r->xfmt).name; }

// The host texture box-filtered to the Xbox size, into the memory (its pages must be writable).
bool read_back(Record *r, bool center_crop = false)
{
    IDirect3DDevice9 *d = host3d::dev();
    if (!d || !r->tex) return false;
    IDirect3DSurface9 *src = nullptr, *sys = nullptr;
    bool ok = false;
    if (SUCCEEDED(r->tex->GetSurfaceLevel(0, &src)) &&
        SUCCEEDED(d->CreateOffscreenPlainSurface(r->w, r->h, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr))) {
        if (GetCurrentThreadId() == g_render_tid) host3d::end_scene(); // another thread leaves the scene alone
        D3DLOCKED_RECT lr;
        if (SUCCEEDED(d->GetRenderTargetData(src, sys)) && SUCCEEDED(sys->LockRect(&lr, nullptr, D3DLOCK_READONLY))) {
            std::vector<uint32_t> ox, oy, cx(r->xw + 1);
            layout(r, ox, oy);
            const uint32_t width = center_crop ? (r->w * 3 + 2) / 4 : r->w;
            const uint32_t left = (r->w - width) / 2;
            for (uint32_t x = 0; x <= r->xw; x++) cx[x] = left + (uint32_t)((uint64_t)x * width / r->xw);
            for (uint32_t y = 0; y < r->xh; y++) {
                uint32_t y0 = (uint32_t)((uint64_t)y * r->h / r->xh);
                uint32_t y1 = std::max(y0 + 1, (uint32_t)((uint64_t)(y + 1) * r->h / r->xh));
                for (uint32_t x = 0; x < r->xw; x++) {
                    uint32_t x0 = cx[x], x1 = std::max(x0 + 1, cx[x + 1]);
                    uint32_t sa = 0, sr = 0, sg = 0, sb = 0, n = (x1 - x0) * (y1 - y0);
                    for (uint32_t yy = y0; yy < y1; yy++) {
                        const uint32_t *row = (const uint32_t *)((const uint8_t *)lr.pBits + (size_t)yy * lr.Pitch);
                        for (uint32_t xx = x0; xx < x1; xx++) {
                            uint32_t c = row[xx];
                            sa += c >> 24;
                            sr += (c >> 16) & 0xFF;
                            sg += (c >> 8) & 0xFF;
                            sb += c & 0xFF;
                        }
                    }
                    uint32_t c = (sa + n / 2) / n << 24 | (sr + n / 2) / n << 16 | (sg + n / 2) / n << 8 | (sb + n / 2) / n;
                    uint32_t v = encode(r->xfmt, c);
                    uint8_t *p = r->lo + oy[y] + ox[x];
                    if (r->bpp == 4) *(uint32_t *)p = v;
                    else *(uint16_t *)p = (uint16_t)v;
                }
            }
            sys->UnlockRect();
            ok = true;
        }
    }
    if (sys) sys->Release();
    if (src) src->Release();
    g_readbacks++;
    return ok;
}

// The memory decoded at the Xbox size and stretched into the host texture (render thread, at a GPU use).
bool upload(Record *r)
{
    IDirect3DDevice9 *d = host3d::dev();
    if (!d || !r->tex) return false;
    IDirect3DSurface9 *sys = nullptr, *mid_s = nullptr, *dst = nullptr;
    IDirect3DTexture9 *mid = nullptr;
    bool ok = false;
    D3DLOCKED_RECT lr;
    if (SUCCEEDED(d->CreateOffscreenPlainSurface(r->xw, r->xh, D3DFMT_A8R8G8B8, D3DPOOL_SYSTEMMEM, &sys, nullptr)) &&
        SUCCEEDED(sys->LockRect(&lr, nullptr, 0))) {
        std::vector<uint32_t> ox, oy;
        layout(r, ox, oy);
        for (uint32_t y = 0; y < r->xh; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)lr.pBits + (size_t)y * lr.Pitch);
            for (uint32_t x = 0; x < r->xw; x++) {
                const uint8_t *p = r->lo + oy[y] + ox[x];
                row[x] = decode(r->xfmt, r->bpp == 4 ? *(const uint32_t *)p : *(const uint16_t *)p);
            }
        }
        sys->UnlockRect();
        if (SUCCEEDED(d->CreateTexture(r->xw, r->xh, 1, D3DUSAGE_RENDERTARGET, D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &mid, nullptr)) &&
            SUCCEEDED(mid->GetSurfaceLevel(0, &mid_s)) && SUCCEEDED(d->UpdateSurface(sys, nullptr, mid_s, nullptr)) &&
            SUCCEEDED(r->tex->GetSurfaceLevel(0, &dst))) {
            host3d::end_scene();
            bool same = r->w == r->xw && r->h == r->xh;
            ok = SUCCEEDED(d->StretchRect(mid_s, nullptr, dst, nullptr, same ? D3DTEXF_POINT : D3DTEXF_LINEAR));
        }
    }
    if (dst) dst->Release();
    if (mid_s) mid_s->Release();
    if (mid) mid->Release();
    if (sys) sys->Release();
    g_uploads++;
    return ok;
}

bool should_log() { return ++g_logged <= 24 || g_logged % 100 == 0; }

void note_streak(Record *r, uint32_t frame)
{
    if (frame == r->fault_frame && r->streak) return;
    r->streak = frame == r->fault_frame + 1 ? r->streak + 1 : 1;
    r->fault_frame = frame;
    if (r->streak < kStreakOff) return;
    r->off = true;
    r->state = kNone;
    logf("[rtsync] target 0x%08x %ux%u %s read back in %u frames in a row: not tracked any more", r->data, r->xw, r->xh, fmt_name(r),
         kStreakOff);
}

// The CPU touches the targets in `set` (lock held): they and every target overlapping them in memory, and so on,
// are brought up to date for it.
void sync_for_cpu(std::vector<Record *> set, bool write, const char *what, const void *addr, uint32_t eip)
{
    for (size_t i = 0; i < set.size(); i++)
        for (Record *r : g_records)
            if (relevant(r, write) && std::find(set.begin(), set.end(), r) == set.end() && overlaps(r, set[i])) set.push_back(r);
    uint32_t first = ~0u, last = 0;
    for (Record *r : set) {
        uint32_t f, l;
        if (!guarded(r, &f, &l)) continue;
        first = std::min(first, f);
        last = std::max(last, l);
    }
    std::sort(set.begin(), set.end(), [](const Record *x, const Record *y) {
        return (int32_t)(x->serial.load(std::memory_order_relaxed) - y->serial.load(std::memory_order_relaxed)) < 0;
    });
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    if (first <= last) open_pages(first, last);
    uint32_t frame = g_frame_count.load(std::memory_order_relaxed), backs = 0;
    std::string names;
    for (Record *r : set) {
        uint8_t s = r->state.load(std::memory_order_relaxed);
        bool ok = true;
        if (s == kGpu) {
            ok = read_back(r);
            backs++;
            if (!ok) logf("[rtsync] read-back of 0x%08x %ux%u failed: the memory keeps what it had", r->data, r->xw, r->xh);
        }
        r->state = !ok ? kNone : write ? kCpu : kSynced;
        char b[96];
        snprintf(b, sizeof b, "%s0x%08x %ux%u %s (draw %u)", names.empty() ? "" : ", ", r->data, r->xw, r->xh, fmt_name(r),
                 r->serial.load(std::memory_order_relaxed));
        names += b;
        if (s == kGpu) note_streak(r, frame);
    }
    if (first <= last) apply(first, last);
    QueryPerformanceCounter(&t1);
    if (should_log()) {
        XThread *t = xthread_current_or_null();
        logf("[rtsync] %s %s of %p by %08x (thread '%s', frame %u): %u read back in %.2f ms, %s now %s: %s", what,
             write ? "write" : "read", addr, eip, t ? t->name : "host", frame, backs, (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart,
             set.size() > 1 ? "they are" : "it is", write ? "CPU-written" : "in memory", names.c_str());
    }
}

LONG CALLBACK on_exception(EXCEPTION_POINTERS *ep)
{
    EXCEPTION_RECORD *er = ep->ExceptionRecord;
    if (er->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || er->NumberParameters < 2) return EXCEPTION_CONTINUE_SEARCH;
    uintptr_t a = er->ExceptionInformation[1];
    ULONG_PTR op = er->ExceptionInformation[0];
    if (a < CONTIGUOUS_BASE + kLowest || a >= (uintptr_t)CONTIGUOUS_BASE + CONTIGUOUS_SIZE || op > 1) return EXCEPTION_CONTINUE_SEARCH;
    bool write = op == 1;
    Lock l;
    uint32_t page = (uint32_t)(a - CONTIGUOUS_BASE) / kPage;
    if (g_prot[page] == 0 || (g_prot[page] == 1 && !write)) { // opened meanwhile by another thread: try again
        MEMORY_BASIC_INFORMATION mbi;
        bool can = VirtualQuery((void *)a, &mbi, sizeof mbi) &&
                   (mbi.Protect == PAGE_EXECUTE_READWRITE || mbi.Protect == PAGE_READWRITE ||
                    (!write && (mbi.Protect == PAGE_EXECUTE_READ || mbi.Protect == PAGE_READONLY)));
        return can ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
    }
    g_faults++;
    std::vector<Record *> set;
    for (Record *r : g_records)
        if (relevant(r, write) && guards(r, page, page)) set.push_back(r);
    if (set.empty()) { // should not happen: a protected page no target wants protected
        logf("[rtsync] %s of %p by %08lx: page protected without a target; opened", write ? "write" : "read", (void *)a,
             ep->ContextRecord->Eip);
        open_pages(page, page);
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    sync_for_cpu(set, write, "CPU", (void *)a, ep->ContextRecord->Eip);
    return EXCEPTION_CONTINUE_EXECUTION;
}

// Memory [phys, phys + bytes) was freed or handed out again: the targets in it are dead. `why` names a game-heap event
// (logged); the kernel's free hook passes null.
void drop(uint32_t phys, uint32_t bytes, const char *why)
{
    if (!g_installed) return;
    Lock l;
    uint32_t first = ~0u, last = 0;
    for (Record *r : g_records) {
        uint32_t f, l2;
        uint8_t s = r->state.load(std::memory_order_relaxed);
        if (s == kNone || r->data >= phys + bytes || r->data + (uint32_t)(r->hi - r->lo) <= phys)
            continue;
        r->state = kNone;
        static uint32_t logged;
        if (why && (++logged <= 16 || logged % 100 == 0))
            logf("[rtsync] game heap %s 0x%08x+0x%x: target 0x%08x %ux%u %s (was %s) is not read back any more", why, phys,
                 bytes, r->data, r->xw, r->xh, fmt_name(r), s == kGpu ? "drawn" : s == kSynced ? "in memory" : "CPU-written");
        if (!guarded(r, &f, &l2)) continue;
        first = std::min(first, f);
        last = std::max(last, l2);
    }
    if (first <= last) apply(first, last);
}

void on_free(uint32_t phys, uint32_t bytes) { drop(phys, bytes, nullptr); }

} // namespace

void forget_range(const void *p, uint32_t bytes, const char *why)
{
    if (!g_installed || !bytes) return;
    uintptr_t lo = (uintptr_t)p;
    if (lo < CONTIGUOUS_BASE || lo >= (uintptr_t)CONTIGUOUS_BASE + CONTIGUOUS_SIZE) return;
    uint32_t phys = (uint32_t)(lo - CONTIGUOUS_BASE);
    drop(phys, std::min<uint32_t>(bytes, CONTIGUOUS_SIZE - phys), why);
}

void touch(const void *p, uint32_t bytes, bool write)
{
    if (!g_installed || !bytes) return;
    uintptr_t lo = (uintptr_t)p, hi = lo + bytes;
    if (hi <= CONTIGUOUS_BASE + kLowest || lo >= (uintptr_t)CONTIGUOUS_BASE + CONTIGUOUS_SIZE) return;
    lo = std::max<uintptr_t>(lo, CONTIGUOUS_BASE + kLowest);
    hi = std::min<uintptr_t>(hi, (uintptr_t)CONTIGUOUS_BASE + CONTIGUOUS_SIZE);
    uint32_t first = (uint32_t)(lo - CONTIGUOUS_BASE) / kPage, last = (uint32_t)(hi - 1 - CONTIGUOUS_BASE) / kPage;
    Lock l;
    bool any = false;
    for (uint32_t pg = first; pg <= last && !any; pg++) any = g_prot[pg] == 2 || (write && g_prot[pg] == 1);
    if (!any) return;
    std::vector<Record *> set;
    for (Record *r : g_records)
        if (relevant(r, write) && guards(r, first, last)) set.push_back(r);
    if (set.empty()) return;
    g_touches++;
    sync_for_cpu(set, write, "kernel I/O", p, (uint32_t)(uintptr_t)_ReturnAddress());
}

void install(uint32_t backbuffer_data, uint32_t backbuffer_bytes)
{
    if (g_installed) return;
    if (!g_cfg.rt_sync) {
        logf("[rtsync] off (--no-rt-sync): the CPU sees render-target memory as it was, as before 0.1.6");
        return;
    }
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery(kBase + kLowest, &mbi, sizeof mbi) || mbi.AllocationBase != kBase || mbi.State != MEM_COMMIT) {
        logf("[rtsync] contiguous memory is not at %p: render targets are not read back", kBase);
        return;
    }
    InitializeCriticalSection(&g_lock);
    g_bb_lo = backbuffer_data & 0x7FFFFFFF;
    g_bb_hi = g_bb_lo + backbuffer_bytes;
    g_render_tid = GetCurrentThreadId();
    AddVectoredExceptionHandler(1, on_exception);
    kmem_set_free_hook(on_free);
    g_installed = true;
    logf("[rtsync] render targets: drawn pages are read back into memory when the CPU touches them");
}

bool read_backbuffer(const Surface *surface, uint32_t xw, uint32_t xh, IDirect3DTexture9 *tex,
                     uint32_t w, uint32_t h, bool center_crop)
{
    if (!g_installed || GetCurrentThreadId() != g_render_tid || !tex || !w || !h) return false;
    // The back buffer has no watched pages. Keep the finished frame for the album's next CPU read.
    Record snapshot;
    snapshot.xw = xw;
    snapshot.xh = xh;
    if (!describe(&snapshot, surface, true) || snapshot.data != g_bb_lo || snapshot.hi > kBase + g_bb_hi)
        return false;
    snapshot.tex = tex;
    snapshot.w = w;
    snapshot.h = h;
    return read_back(&snapshot, center_crop);
}

Record *attach(uint64_t key, const PixelContainer *s, uint32_t xw, uint32_t xh, IDirect3DTexture9 *tex, uint32_t w, uint32_t h)
{
    if (!g_installed || !tex) return nullptr;
    Lock l;
    Record *&r = g_by_key[key];
    if (!r) {
        r = new Record;
        r->key = key;
        r->xw = xw;
        r->xh = xh;
        if (!describe(r, s)) {
            r->off = true;
            logf("[rtsync] target 0x%08x %ux%u %s is not tracked (format, layout or memory)", s->Data, xw, xh,
                 format_info((s->Format >> FMT_FORMAT_SHIFT) & 0xFF).name);
        }
        g_records.push_back(r);
    }
    r->tex = tex;
    r->w = w;
    r->h = h;
    return r->off ? nullptr : r;
}

void set_format(Record *r, const PixelContainer *s)
{
    if (!r || r->off) return;
    uint32_t f = (s->Format >> FMT_FORMAT_SHIFT) & 0xFF;
    uint32_t pitch = s->Size ? (((s->Size >> SIZE_PITCH_SHIFT) & 0xFF) + 1) * 64 : r->pitch;
    if (f == r->xfmt && (!r->linear || pitch == r->pitch)) return;
    Lock l;
    uint32_t first = (uint32_t)(r->lo - kBase) / kPage, last = (uint32_t)(r->hi - 1 - kBase) / kPage;
    if (!describe(r, s)) {
        r->off = true;
        r->state = kNone;
        logf("[rtsync] target 0x%08x %ux%u now drawn as %s: not tracked any more", r->data, r->xw, r->xh, format_info(f).name);
    } else {
        first = std::min(first, (uint32_t)(r->lo - kBase) / kPage);
        last = std::max(last, (uint32_t)(r->hi - 1 - kBase) / kPage);
    }
    apply(first, last);
}

bool use_slow(Record *r, bool write)
{
    if (r->off) return false;
    Lock l;
    uint8_t s = r->state.load(std::memory_order_relaxed), was = s;
    bool ok = false;
    if (s == kCpu) {
        ok = upload(r);
        if (should_log())
            logf("[rtsync] target 0x%08x %ux%u %s: CPU-written memory uploaded before the GPU %s it%s", r->data, r->xw, r->xh,
                 fmt_name(r), write ? "draws into" : "samples", ok ? "" : " (FAILED: the host texture keeps what it had)");
        s = kSynced;
    }
    if (write) s = kGpu;
    if (s == was) return ok;
    r->state = s;
    uint32_t f, l2;
    if (guarded(r, &f, &l2)) apply(f, l2);
    return ok;
}

void release_all(bool read_back_now)
{
    if (!g_installed) return;
    Lock l;
    std::vector<Record *> gpu;
    uint32_t first = ~0u, last = 0, back = 0, kept = 0;
    for (Record *r : g_records) {
        uint32_t f, l2;
        if (r->off) continue;
        if (guarded(r, &f, &l2)) {
            first = std::min(first, f);
            last = std::max(last, l2);
        }
        if (r->state.load(std::memory_order_relaxed) == kGpu) gpu.push_back(r);
    }
    std::sort(gpu.begin(), gpu.end(), [](const Record *x, const Record *y) {
        return (int32_t)(x->serial.load(std::memory_order_relaxed) - y->serial.load(std::memory_order_relaxed)) < 0;
    });
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    if (first <= last) open_pages(first, last);
    for (Record *r : gpu) {
        bool ok = read_back_now && read_back(r);
        r->state = ok ? kCpu : kNone;
        back += ok;
    }
    for (Record *r : g_records) {
        if (r->off) continue;
        if (r->state.load(std::memory_order_relaxed) == kSynced) r->state = kCpu;
        kept += r->state.load(std::memory_order_relaxed) == kCpu;
        r->tex = nullptr;
    }
    if (first <= last) apply(first, last);
    QueryPerformanceCounter(&t1);
    logf("[rtsync] host targets released: %u of %zu drawn targets read back (%.1f ms); %u come back from memory at their next use",
         back, gpu.size(), (t1.QuadPart - t0.QuadPart) * 1000.0 / f.QuadPart, kept);
}

Record *find(uint64_t key)
{
    if (!g_installed) return nullptr;
    Lock l;
    auto it = g_by_key.find(key);
    return it == g_by_key.end() ? nullptr : it->second;
}

const char *state_name(const Record *r)
{
    if (!r) return "untracked";
    if (r->off) return "off";
    static const char *const names[] = {"none", "gpu", "synced", "cpu"};
    return names[r->state.load(std::memory_order_relaxed) & 3];
}

void log_stats(const char *when)
{
    if (!g_installed) return;
    logf("[rtsync] %s: %zu targets, %u faults, %u kernel I/O syncs, %u read-backs, %u uploads", when, g_records.size(),
         g_faults.load(), g_touches.load(), g_readbacks.load(), g_uploads.load());
}

void periodic(uint32_t frame)
{
    static uint32_t last;
    uint32_t now = g_faults.load() + g_touches.load() + g_uploads.load();
    if (frame % 1800 || now == last) return;
    last = now;
    char b[32];
    snprintf(b, sizeof b, "frame %u", frame);
    log_stats(b);
}

} // namespace xd3d::rtsync

void kmem_touch(const void *p, uint32_t bytes, bool for_write) { xd3d::rtsync::touch(p, bytes, for_write); }
