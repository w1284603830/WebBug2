// Write watch over the 64 MB of contiguous ("physical") memory (k_memory.cpp). Windows records the pages written
// since the last collection; one caller owns it (the texture cache, under its lock), so it is not thread-safe.
#pragma once
#include <cstdint>

bool kmem_watch_active();
// Reads and resets the written pages; returns the new epoch (0 when the watch is off).
uint32_t kmem_watch_collect();
// The epoch of the collection that last saw a page of [phys, phys + bytes) written (0 = not since the start,
// ~0u = not watched, treat as written). A write after collection E shows up as E + 1 at the next collection.
uint32_t kmem_watch_last(uint32_t phys, uint32_t bytes);

// Render-target pages (d3d/rt_sync.cpp keeps memory the host GPU drew into inaccessible until the CPU touches it).
// A buffer handed to Windows is touched first: the kernel's own reads and writes of it would fail, not fault.
void kmem_touch(const void *p, uint32_t bytes, bool for_write);
// Called after contiguous memory is freed (physical offset and size), outside the allocator's lock.
using KmemFreeHook = void (*)(uint32_t phys, uint32_t bytes);
void kmem_set_free_hook(KmemFreeHook hook);
