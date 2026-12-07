// The game's render targets in its memory and the host textures that replace them (rt_sync.cpp).
//
// On the Xbox the GPU draws into memory, so the CPU can read what was drawn and write pixels the GPU then uses.
// Here the drawing goes to host textures and the memory stays as it was. Each host render target (except the back
// buffer) gets a record: after a draw its memory pages are made inaccessible, and the CPU's first touch reads the
// host texture back into memory (box-filtered to the Xbox size, in the target's format). The pages are then
// read-only; a CPU write marks the target, and its memory is uploaded into the host texture before the GPU uses it
// again. A render-size change or device reset reads every target back first, so what was drawn comes back into
// the new host textures (the camera's photo, the paused frame behind the game's menu) instead of black.
#pragma once

#include "d3d/xd3d.h"

#include <atomic>
#include <cstdint>
#include <d3d9.h>

namespace xd3d::rtsync {

enum State : uint8_t {
    kNone,   // not tracked: nothing drawn yet, the memory was freed, or the contents were lost (the host texture rules)
    kGpu,    // drawn since the memory was last brought up to date: the pages are inaccessible until the CPU touches them
    kSynced, // the memory holds the host texture's pixels: read-only, so a CPU write is noticed
    kCpu,    // the CPU wrote the memory (or the host texture was released after a read-back): uploaded before GPU use
};

struct Record {
    std::atomic<uint8_t> state{kNone};
    std::atomic<uint32_t> serial{0}; // draw serial of the last draw or clear into it (overlapping targets: newest wins)
    bool off = false;                // not tracked any more (see rt_sync.cpp)
    // the rest is rt_sync.cpp's, under its lock
    uint64_t key = 0;
    uint32_t data = 0, xw = 0, xh = 0, xfmt = 0, pitch = 0, bpp = 0;
    bool linear = false;
    uint8_t *lo = nullptr, *hi = nullptr; // the bytes of the target
    IDirect3DTexture9 *tex = nullptr;     // the host texture (null from a release until host_rt makes a new one)
    uint32_t w = 0, h = 0;                // its size
    uint32_t fault_frame = 0, streak = 0; // frames in a row with a read-back (see rt_sync.cpp)
};

// CreateDevice, on the render thread: the fault handler, and the back buffer's memory (never tracked).
void install(uint32_t backbuffer_data, uint32_t backbuffer_bytes);
// Copy the finished front image to guest memory when the native album is about to save it.
bool read_backbuffer(const Surface *surface, uint32_t xw, uint32_t xh, IDirect3DTexture9 *tex,
                     uint32_t w, uint32_t h, bool center_crop);
// host_rt: the host texture made for a target in the game's memory; the record of the same (memory, width, height)
// lives on across releases. Null for the back buffer and for what the read-back cannot handle.
Record *attach(uint64_t key, const PixelContainer *s, uint32_t xw, uint32_t xh, IDirect3DTexture9 *tex, uint32_t w, uint32_t h);
void set_format(Record *r, const PixelContainer *s); // each bind: the same memory may be drawn in another format
bool use_slow(Record *r, bool write); // true when the memory was uploaded into the host texture

// Before a draw or clear into the target (it is newer than the memory from then on), and before it is sampled.
inline void gpu_write(Record *r, uint32_t serial)
{
    if (!r) return;
    r->serial.store(serial, std::memory_order_relaxed);
    if (r->state.load(std::memory_order_relaxed) != kGpu) use_slow(r, true);
}
inline bool gpu_read(Record *r) // true when the host texture changed (CPU-written memory went up)
{
    return r && r->state.load(std::memory_order_relaxed) == kCpu && use_slow(r, false);
}

// The game's own heap freed [p, p + bytes) or handed it out again (p is the game's address): targets in it are dead and
// are not read back any more. `why` is for the log ("freed", "allocated").
void forget_range(const void *p, uint32_t bytes, const char *why);

// release_host_targets, before the host textures go: with read_back (the device still works) what was drawn is
// read into memory and uploaded into the new texture at its first use; otherwise it is lost, as before.
void release_all(bool read_back);

// Tests (--rt-sync-test): the record of a target, its state name, and the counters.
Record *find(uint64_t key);
const char *state_name(const Record *r);
void log_stats(const char *when);
void periodic(uint32_t frame); // each Swap: the counters once a minute while they change

} // namespace xd3d::rtsync
