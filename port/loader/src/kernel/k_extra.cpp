// Kernel exports Fatal Frame 2 imports and BLACK did not: the KeTickCount clock and system memory (after genma-pc's
// k_genma.cpp). IoQueryVolumeInformation and NtUserIoApcDispatcher are logging stubs in ktable.cpp until reached.
#include "kernel/kexports.h"
#include "xthread.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include <timeapi.h>

namespace {

LARGE_INTEGER g_host_freq, g_host_start;
std::once_flag g_clock_once;

void clock_init()
{
    std::call_once(g_clock_once, [] {
        QueryPerformanceFrequency(&g_host_freq);
        QueryPerformanceCounter(&g_host_start);
    });
}

uint64_t ticks_since_start(uint64_t rate)
{
    clock_init();
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    uint64_t t = (uint64_t)(now.QuadPart - g_host_start.QuadPart), f = (uint64_t)g_host_freq.QuadPart;
    return t / f * rate + t % f * rate / f;
}

} // namespace

namespace xk {

volatile uint32_t KeTickCount;

void *__stdcall MmAllocateSystemMemory(uint32_t NumberOfBytes, uint32_t Protect)
{
    void *p = VirtualAlloc(nullptr, NumberOfBytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    KTRACE("0x%x, 0x%x) -> %p (", NumberOfBytes, Protect, p);
    return p;
}

uint32_t __stdcall MmFreeSystemMemory(void *BaseAddress, uint32_t NumberOfBytes)
{
    KTRACE("%p, 0x%x", BaseAddress, NumberOfBytes);
    VirtualFree(BaseAddress, 0, MEM_RELEASE);
    return (NumberOfBytes + 0xFFF) >> 12; // pages freed
}

} // namespace xk

// KeTickCount is a data export that the Xbox kernel's clock interrupt advances every millisecond; XAPI's
// GetTickCount reads it directly. A host thread keeps it current.
bool kextra_init()
{
    clock_init();
    timeBeginPeriod(1);
    std::thread([] {
        for (;;) {
            xk::KeTickCount = (uint32_t)ticks_since_start(1000);
            Sleep(1);
        }
    }).detach();
    return true;
}

namespace {
thread_local uint32_t t_io_apcs; // NtUserIoApcDispatcher calls on this thread
} // namespace

uint32_t kio_apcs_this_thread() { return t_io_apcs; }

namespace xk {

// NtUserIoApcDispatcher: the APC routine XAPI's ReadFileEx/WriteFileEx pass to NtReadFile/NtWriteFile, with the
// game's completion routine as the APC context. The IO_STATUS_BLOCK is the start of the OVERLAPPED, so the
// routine gets (error code, bytes transferred, the OVERLAPPED), as ReadFileEx documents.
void __stdcall NtUserIoApcDispatcher(void *ApcContext, XIO_STATUS_BLOCK *IoStatusBlock, uint32_t Reserved)
{
    KTRACE("%p, %p, %u", ApcContext, IoStatusBlock, Reserved);
    static std::atomic<int> logged{0};
    if (logged++ < 12)
        logf("[k] NtUserIoApcDispatcher(routine %p, iosb %p: status 0x%08x, 0x%x bytes)", ApcContext, IoStatusBlock,
             IoStatusBlock->Status, IoStatusBlock->Information);
    typedef void(__stdcall * Completion)(uint32_t dwErrorCode, uint32_t dwNumberOfBytesTransfered, void *lpOverlapped);
    uint32_t error = 0, transferred = 0;
    if ((int32_t)IoStatusBlock->Status >= 0) transferred = (uint32_t)IoStatusBlock->Information;
    else error = RtlNtStatusToDosError(IoStatusBlock->Status);
    ((Completion)ApcContext)(error, transferred, IoStatusBlock);
    t_io_apcs++;
}

} // namespace xk
