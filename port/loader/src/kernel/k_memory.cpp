// Memory: contiguous ("physical") memory, pool, virtual memory.
//
// The Xbox maps all 64 MB of RAM at 0x80000000 and code converts between virtual and physical with
// "| 0x80000000" / "& 0x7FFFFFFF". The loader commits a 64 MB block at exactly 0x80000000 (the exe is
// large-address-aware, so 32-bit code on 64-bit Windows has 4 GB) and hands out contiguous memory from it;
// physical address = virtual - 0x80000000.
#include "kernel/kexports.h"
#include <intrin.h>
#include "kernel/nt.h"
#include "image.h"
#include "kernel/kmem_watch.h"

#include <algorithm>
#include <map>
#include <mutex>

namespace {

constexpr uint32_t PAGE = 0x1000;
constexpr uint32_t CONTIG_LOW_RESERVED = 0x00100000;  // keep physical 0 - 1 MB unused (kernel area on a real Xbox)
constexpr uint32_t GPU_INSTANCE_SIZE = 0x00010000;    // top 64 KB: NV2A instance memory

std::mutex g_contig_mutex;
uint8_t *g_contig_base;                     // == 0x80000000 when the fixed reservation worked
std::map<uint32_t, uint32_t> g_contig_free;  // offset -> size
std::map<uint32_t, uint32_t> g_contig_used;  // offset -> size

HANDLE g_pool_heap;
constexpr uint32_t POOL_MAGIC = 0x4C4F4F50; // 'POOL'
struct PoolHeader {
    uint32_t magic, size, tag, pad;
};

uint32_t strip_cache_bits(uint32_t protect) { return protect & ~(0x200u | 0x400u); } // PAGE_NOCACHE, PAGE_WRITECOMBINE

} // namespace

// ---- write watch (kmem_watch.h) ----
// The block is allocated with MEM_WRITE_WATCH, so Windows records the pages written since the last look: CPU writes
// by the game and by the port, and the kernel's writes for file reads (a read marks its whole buffer). The texture
// cache uses it to look only at textures whose memory was written.
namespace {
constexpr uint32_t kPages = CONTIGUOUS_SIZE >> 12;
bool g_watch;
uint32_t g_watch_epoch;
uint32_t g_watch_page[kPages]; // the collection that last saw the page written (0 = none yet)
PVOID g_watch_addrs[kPages];
KmemFreeHook g_free_hook; // d3d/rt_sync.cpp: freed memory is no longer a tracked render target
} // namespace

bool kmem_watch_active() { return g_watch; }
void kmem_set_free_hook(KmemFreeHook hook) { g_free_hook = hook; }

uint32_t kmem_watch_collect()
{
    if (!g_watch) return 0;
    ULONG_PTR n = kPages;
    ULONG gran = 0;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, g_contig_base, CONTIGUOUS_SIZE, g_watch_addrs, &n, &gran)) {
        logf("memory: GetWriteWatch failed (%lu); texture checks fall back to sampling", GetLastError());
        g_watch = false;
        return 0;
    }
    g_watch_epoch++;
    for (ULONG_PTR i = 0; i < n; i++) g_watch_page[((uint8_t *)g_watch_addrs[i] - g_contig_base) >> 12] = g_watch_epoch;
    return g_watch_epoch;
}

uint32_t kmem_watch_last(uint32_t phys, uint32_t bytes)
{
    phys &= 0x7FFFFFFF;
    if (!g_watch || phys >= CONTIGUOUS_SIZE) return ~0u; // not watched: always "written"
    uint32_t first = phys >> 12, last = (uint32_t)std::min<uint64_t>((uint64_t)phys + (bytes ? bytes - 1 : 0), CONTIGUOUS_SIZE - 1) >> 12;
    uint32_t e = 0;
    for (uint32_t p = first; p <= last; p++) e = std::max(e, g_watch_page[p]);
    return e;
}

bool kmem_init()
{
    g_pool_heap = HeapCreate(0, 0, 0);
    g_contig_base = (uint8_t *)VirtualAlloc((void *)(uintptr_t)CONTIGUOUS_BASE, CONTIGUOUS_SIZE,
                                            MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_EXECUTE_READWRITE);
    g_watch = g_contig_base != nullptr;
    if (!g_contig_base) {
        logf("memory: no write watch on contiguous memory (error %lu)", GetLastError());
        g_contig_base = (uint8_t *)VirtualAlloc((void *)(uintptr_t)CONTIGUOUS_BASE, CONTIGUOUS_SIZE, MEM_RESERVE | MEM_COMMIT,
                                                PAGE_EXECUTE_READWRITE);
    }
    if (!g_contig_base) {
        logf("memory: could not reserve contiguous memory at 0x%08x (error %lu); using any address", CONTIGUOUS_BASE,
             GetLastError());
        g_contig_base = (uint8_t *)VirtualAlloc(nullptr, CONTIGUOUS_SIZE, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (!g_contig_base) return false;
    }
    g_contig_free[CONTIG_LOW_RESERVED] = CONTIGUOUS_SIZE - CONTIG_LOW_RESERVED - GPU_INSTANCE_SIZE;
    g_contig_used[CONTIGUOUS_SIZE - GPU_INSTANCE_SIZE] = GPU_INSTANCE_SIZE;
    logf("memory: contiguous RAM %p-%p (%u MB)%s", g_contig_base, g_contig_base + CONTIGUOUS_SIZE, CONTIGUOUS_SIZE >> 20,
         g_watch ? ", write watch on" : "");
    return true;
}

namespace xk {

// --- pool ---

void *__stdcall ExAllocatePoolWithTag(uint32_t NumberOfBytes, uint32_t Tag)
{
    KTRACE("%u, '%.4s'", NumberOfBytes, (const char *)&Tag);
    // 16-byte aligned user block with the header right before it; pad holds the raw HeapAlloc pointer.
    uint8_t *raw = (uint8_t *)HeapAlloc(g_pool_heap, HEAP_ZERO_MEMORY, NumberOfBytes + sizeof(PoolHeader) + 16);
    if (!raw) return nullptr;
    uint8_t *user = (uint8_t *)(((uintptr_t)raw + sizeof(PoolHeader) + 15) & ~(uintptr_t)15);
    PoolHeader *h = (PoolHeader *)user - 1;
    h->magic = POOL_MAGIC;
    h->size = NumberOfBytes;
    h->tag = Tag;
    h->pad = (uint32_t)(uintptr_t)raw;
    return user;
}

void __stdcall ExFreePool(void *P)
{
    KTRACE("%p", P);
    if (!P) return;
    PoolHeader *h = (PoolHeader *)P - 1;
    if (h->magic != POOL_MAGIC) {
        logf("[k] ExFreePool(%p): not a pool block", P);
        return;
    }
    h->magic = 0;
    HeapFree(g_pool_heap, 0, (void *)(uintptr_t)h->pad);
}

uint32_t __stdcall ExQueryPoolBlockSize(void *PoolBlock)
{
    KTRACE("%p", PoolBlock);
    PoolHeader *h = (PoolHeader *)PoolBlock - 1;
    return h->magic == POOL_MAGIC ? h->size : 0;
}

// --- contiguous memory ---

void *__stdcall MmAllocateContiguousMemoryEx(uint32_t NumberOfBytes, uint32_t LowestAcceptableAddress,
                                             uint32_t HighestAcceptableAddress, uint32_t Alignment, uint32_t ProtectionType)
{
    uint32_t size = (NumberOfBytes + PAGE - 1) & ~(PAGE - 1);
    if (!size) size = PAGE;
    uint32_t align = Alignment < PAGE ? PAGE : Alignment;
    if (align & (align - 1)) { // round up to a power of two
        uint32_t a = PAGE;
        while (a < align) a <<= 1;
        align = a;
    }
    void *result = nullptr;
    {
        std::lock_guard<std::mutex> g(g_contig_mutex);
        for (auto it = g_contig_free.begin(); it != g_contig_free.end(); ++it) {
            uint32_t b = it->first, s = it->second;
            uint32_t start = (b + align - 1) & ~(align - 1);
            if (start < LowestAcceptableAddress) start = (LowestAcceptableAddress + align - 1) & ~(align - 1);
            if (start + size > b + s) continue;
            // the kernel compares page frames: the last page may run past HighestAcceptableAddress within its page
            // (FF2 XPhysicalAlloc(0x184E400 at 0xD0B000) asks for exactly [0xD0B000, 0x25593FF])
            if (((uint64_t)start + size - 1) >> 12 > (uint64_t)(HighestAcceptableAddress >> 12)) continue;
            g_contig_free.erase(it);
            if (start > b) g_contig_free[b] = start - b;
            if (start + size < b + s) g_contig_free[start + size] = b + s - (start + size);
            g_contig_used[start] = size;
            result = g_contig_base + start;
            break;
        }
    }
    if (result) memset(result, 0, size);
    KTRACE("0x%x, 0x%x, 0x%x, 0x%x, 0x%x) -> %p (", NumberOfBytes, LowestAcceptableAddress, HighestAcceptableAddress, Alignment,
           ProtectionType, result);
    if (!result) {
        uint32_t largest = 0, total = 0;
        {
            std::lock_guard<std::mutex> g(g_contig_mutex);
            for (auto &f : g_contig_free) {
                total += f.second;
                if (f.second > largest) largest = f.second;
            }
        }
        logf("[k] MmAllocateContiguousMemoryEx: out of contiguous memory for 0x%x bytes (range 0x%x-0x%x, align 0x%x; free 0x%x, "
             "largest 0x%x) from %08x",
             NumberOfBytes, LowestAcceptableAddress, HighestAcceptableAddress, Alignment, total, largest,
             (uint32_t)(uintptr_t)_ReturnAddress());
    }
    return result;
}

void *__stdcall MmAllocateContiguousMemory(uint32_t NumberOfBytes)
{
    KTRACE("0x%x", NumberOfBytes);
    return MmAllocateContiguousMemoryEx(NumberOfBytes, 0, 0xFFFFFFFF, 0, PAGE_READWRITE);
}

namespace {

// Returns the size freed (0: not an allocation).
uint32_t contig_free(uint32_t off)
{
    std::lock_guard<std::mutex> g(g_contig_mutex);
    auto it = g_contig_used.find(off);
    if (it == g_contig_used.end()) return 0;
    uint32_t freed = it->second, size = freed;
    g_contig_used.erase(it);
    auto next = g_contig_free.lower_bound(off);
    if (next != g_contig_free.end() && next->first == off + size) {
        size += next->second;
        next = g_contig_free.erase(next);
    }
    if (next != g_contig_free.begin()) {
        auto prev = std::prev(next);
        if (prev->first + prev->second == off) {
            prev->second += size;
            return freed;
        }
    }
    g_contig_free[off] = size;
    return freed;
}

} // namespace

void __stdcall MmFreeContiguousMemory(void *BaseAddress)
{
    KTRACE("%p", BaseAddress);
    uint32_t off = (uint32_t)((uint8_t *)BaseAddress - g_contig_base);
    uint32_t freed = contig_free(off);
    if (!freed) {
        logf("[k] MmFreeContiguousMemory(%p): not an allocation", BaseAddress);
        return;
    }
    if (g_free_hook) g_free_hook(off, freed);
}

void *__stdcall MmClaimGpuInstanceMemory(uint32_t NumberOfBytes, uint32_t *NumberOfPaddingBytes)
{
    KTRACE("0x%x, %p", NumberOfBytes, NumberOfPaddingBytes);
    if (NumberOfPaddingBytes) *NumberOfPaddingBytes = 0;
    // Returns the end of the instance area; the GPU driver uses the memory below it.
    return g_contig_base + CONTIGUOUS_SIZE;
}

uint32_t __stdcall MmGetPhysicalAddress(void *BaseAddress)
{
    KTRACE("%p", BaseAddress);
    uint8_t *p = (uint8_t *)BaseAddress;
    if (p >= g_contig_base && p < g_contig_base + CONTIGUOUS_SIZE + 1) return (uint32_t)(p - g_contig_base);
    KNOTE_ONCE("MmGetPhysicalAddress(%p) on non-contiguous memory; returning address & 0x7FFFFFFF", BaseAddress);
    return (uint32_t)(uintptr_t)p & 0x7FFFFFFF;
}

void __stdcall MmLockUnlockBufferPages(void *BaseAddress, uint32_t NumberOfBytes, BOOLEAN UnlockPages)
{
    KTRACE("%p, 0x%x, %u", BaseAddress, NumberOfBytes, UnlockPages);
}

void __stdcall MmLockUnlockPhysicalPage(uint32_t PhysicalAddress, BOOLEAN UnlockPage)
{
    KTRACE("0x%x, %u", PhysicalAddress, UnlockPage);
}

void __stdcall MmPersistContiguousMemory(void *BaseAddress, uint32_t NumberOfBytes, BOOLEAN Persist)
{
    KTRACE("%p, 0x%x, %u", BaseAddress, NumberOfBytes, Persist);
}

uint32_t __stdcall MmQueryAddressProtect(void *VirtualAddress)
{
    KTRACE("%p", VirtualAddress);
    MEMORY_BASIC_INFORMATION mbi{};
    if (!VirtualQuery(VirtualAddress, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT) return 0;
    return mbi.Protect;
}

uint32_t __stdcall MmQueryAllocationSize(void *BaseAddress)
{
    KTRACE("%p", BaseAddress);
    uint8_t *p = (uint8_t *)BaseAddress;
    if (p >= g_contig_base && p < g_contig_base + CONTIGUOUS_SIZE) {
        std::lock_guard<std::mutex> g(g_contig_mutex);
        auto it = g_contig_used.find((uint32_t)(p - g_contig_base));
        return it == g_contig_used.end() ? 0 : it->second;
    }
    // Sum committed regions of the allocation that starts at BaseAddress.
    uint32_t total = 0;
    MEMORY_BASIC_INFORMATION mbi{};
    for (uint8_t *q = p; VirtualQuery(q, &mbi, sizeof mbi) && mbi.AllocationBase == BaseAddress; q += mbi.RegionSize)
        if (mbi.State == MEM_COMMIT) total += (uint32_t)mbi.RegionSize;
    return total;
}

NTSTATUS __stdcall MmQueryStatistics(uint32_t *MemoryStatistics)
{
    KTRACE("%p", MemoryStatistics);
    if (!MemoryStatistics || MemoryStatistics[0] != 0x24) return XSTATUS_INVALID_PARAMETER;
    uint32_t free_bytes = 0;
    {
        std::lock_guard<std::mutex> g(g_contig_mutex);
        for (const auto &kv : g_contig_free) free_bytes += kv.second;
    }
    MemoryStatistics[1] = CONTIGUOUS_SIZE >> 12; // TotalPhysicalPages (16384 = 64 MB)
    MemoryStatistics[2] = free_bytes >> 12;      // AvailablePages
    MemoryStatistics[3] = 0;                     // VirtualMemoryBytesCommitted
    MemoryStatistics[4] = 0;                     // VirtualMemoryBytesReserved
    MemoryStatistics[5] = 0;                     // CachePagesCommitted
    MemoryStatistics[6] = 0;                     // PoolPagesCommitted
    MemoryStatistics[7] = 0;                     // StackPagesCommitted
    MemoryStatistics[8] = 0x530;                 // ImagePagesCommitted (~5.3 MB)
    return XSTATUS_SUCCESS;
}

void __stdcall MmSetAddressProtect(void *BaseAddress, uint32_t NumberOfBytes, uint32_t NewProtect)
{
    KTRACE("%p, 0x%x, 0x%x", BaseAddress, NumberOfBytes, NewProtect);
    DWORD old;
    if (!VirtualProtect(BaseAddress, NumberOfBytes, strip_cache_bits(NewProtect), &old))
        logf("[k] MmSetAddressProtect: VirtualProtect failed (%lu)", GetLastError());
}

// --- virtual memory ---

NTSTATUS __stdcall NtAllocateVirtualMemory(void **BaseAddress, uint32_t ZeroBits, uint32_t *RegionSize, uint32_t AllocationType,
                                           uint32_t Protect)
{
    void *req = BaseAddress ? *BaseAddress : nullptr;
    uint32_t req_size = RegionSize ? *RegionSize : 0;
    uint32_t alo, ahi;
    if (req && image_arena(&alo, &ahi) && (uint32_t)(uintptr_t)req >= alo && (uint32_t)(uintptr_t)req + req_size <= ahi) {
        // Inside the stub-owned range: already committed, zeroed and read-write.
        uint32_t gran = (AllocationType & MEM_RESERVE) ? 0x10000 : PAGE;
        uint32_t b = (uint32_t)(uintptr_t)req & ~(gran - 1);
        uint32_t e = ((uint32_t)(uintptr_t)req + req_size + PAGE - 1) & ~(PAGE - 1);
        *BaseAddress = (void *)(uintptr_t)b;
        *RegionSize = e - b;
        logf("[k] NtAllocateVirtualMemory(at %p, 0x%x, type 0x%x, protect 0x%x) -> fixed range 0x%08x+0x%x", req, req_size,
             AllocationType, Protect, b, e - b);
        return XSTATUS_SUCCESS;
    }
    // Keep MEM_COMMIT/RESERVE/RESET. Drop MEM_TOP_DOWN (would give addresses above 2 GB, which Xbox
    // code reads as physical/kernel addresses) and the Xbox-only MEM_NOZERO (0x800000).
    uint32_t type = AllocationType & (MEM_COMMIT | MEM_RESERVE | MEM_RESET);
    SIZE_T size = req_size;
    PVOID base = req;
    NTSTATUS s = host::NtAllocateVirtualMemory(GetCurrentProcess(), &base, ZeroBits, &size, type, strip_cache_bits(Protect));
    if (NT_OK(s)) {
        *BaseAddress = base;
        *RegionSize = (uint32_t)size;
        if ((uintptr_t)base >= 0x80000000u) logf("[k] warning: NtAllocateVirtualMemory returned %p above 2 GB", base);
    }
    KTRACE("*%p, %u, 0x%x, 0x%x, 0x%x) -> 0x%08x, %p+0x%x (", req, ZeroBits, req_size, AllocationType, Protect, s,
           NT_OK(s) ? base : nullptr, (uint32_t)size);
    // The game recommits the same scratch pages up to twelve times per frame.
    // KTRACE still records the first call and every call under --trace. Keep
    // failures and reservations visible without a synchronous flush per page.
    if (!NT_OK(s) || (req && type != MEM_COMMIT))
        logf("[k] NtAllocateVirtualMemory(at %p, 0x%x, type 0x%x, protect 0x%x) -> 0x%08x, %p+0x%x", req, req_size, AllocationType,
             Protect, s, NT_OK(s) ? base : nullptr, (uint32_t)size);
    return s;
}

NTSTATUS __stdcall NtFreeVirtualMemory(void **BaseAddress, uint32_t *RegionSize, uint32_t FreeType)
{
    KTRACE("*%p, 0x%x, 0x%x", BaseAddress ? *BaseAddress : nullptr, RegionSize ? *RegionSize : 0, FreeType);
    SIZE_T size = *RegionSize;
    PVOID base = *BaseAddress;
    uint32_t alo, ahi;
    if (base && image_arena(&alo, &ahi) && (uint32_t)(uintptr_t)base >= alo && (uint32_t)(uintptr_t)base < ahi) {
        // Fixed range: decommitted pages come back zeroed, as on the Xbox. A release without a size frees nothing
        // here (the reservation's size is not tracked) and keeps the contents.
        if (size && (uint32_t)(uintptr_t)base + size <= ahi) memset(base, 0, size);
        return XSTATUS_SUCCESS;
    }
    NTSTATUS s = host::NtFreeVirtualMemory(GetCurrentProcess(), &base, &size, FreeType);
    if (NT_OK(s)) {
        *BaseAddress = base;
        *RegionSize = (uint32_t)size;
    }
    return s;
}

NTSTATUS __stdcall NtQueryVirtualMemory(void *BaseAddress, MEMORY_BASIC_INFORMATION *Buffer)
{
    KTRACE("%p, %p", BaseAddress, Buffer);
    if (!VirtualQuery(BaseAddress, Buffer, sizeof *Buffer)) return XSTATUS_INVALID_PARAMETER;
    return XSTATUS_SUCCESS;
}

} // namespace xk
