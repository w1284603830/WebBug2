// Rtl string/time helpers. RtlUnwind and RtlRaiseException are bound directly to ntdll (see ktable.cpp).
#include "kernel/kexports.h"
#include "kernel/nt.h"

#include <cctype>

namespace xk {

// World uses the XDK's default code page to store and enumerate its save container.
// Each guest byte occupies one UTF-16 code unit in SaveMeta.xbx, including private font
// bytes. The XDK handles explicit CP_UTF8 separately. Host paths and logs use widen/narrow.
NTSTATUS __stdcall RtlAnsiStringToUnicodeString(XUNICODE_STRING *Destination, const XANSI_STRING *Source, BOOLEAN Allocate)
{
    KTRACE("%p, '%s', %u", Destination, xstr(Source).c_str(), Allocate);
    const uint32_t len = Source->Length;
    const uint32_t bytes = len * sizeof(wchar_t);
    const uint32_t capacity = bytes + sizeof(wchar_t);
    if (capacity > UINT16_MAX) return (NTSTATUS)0xC00000F0; // STATUS_INVALID_PARAMETER_2
    Destination->Length = (uint16_t)bytes;
    if (Allocate) {
        Destination->MaximumLength = (uint16_t)capacity;
        Destination->Buffer = (wchar_t *)ExAllocatePoolWithTag(capacity, 'grtS');
        if (!Destination->Buffer) return XSTATUS_NO_MEMORY;
    } else if (Destination->MaximumLength < capacity) {
        return (NTSTATUS)0x80000005; // STATUS_BUFFER_OVERFLOW
    }
    for (uint32_t i = 0; i < len; ++i) Destination->Buffer[i] = (unsigned char)Source->Buffer[i];
    Destination->Buffer[len] = 0;
    return XSTATUS_SUCCESS;
}

NTSTATUS __stdcall RtlUnicodeStringToAnsiString(XANSI_STRING *Destination, const XUNICODE_STRING *Source, BOOLEAN Allocate)
{
    KTRACE("%p, %p, %u", Destination, Source, Allocate);
    const uint16_t len = Source->Length / sizeof(wchar_t);
    Destination->Length = len;
    NTSTATUS status = XSTATUS_SUCCESS;
    if (Allocate) {
        Destination->MaximumLength = len + 1;
        Destination->Buffer = (char *)ExAllocatePoolWithTag(len + 1, 'grtS');
        if (!Destination->Buffer) return XSTATUS_NO_MEMORY;
    } else if (Destination->MaximumLength <= len) {
        status = (NTSTATUS)0x80000005; // STATUS_BUFFER_OVERFLOW
        if (!Destination->MaximumLength) return status;
        Destination->Length = Destination->MaximumLength - 1;
    }
    for (uint32_t i = 0; i < Destination->Length; ++i) {
        const wchar_t ch = Source->Buffer[i];
        Destination->Buffer[i] = ch <= 0xff ? (char)ch : '?';
    }
    Destination->Buffer[Destination->Length] = 0;
    return status;
}

uint32_t __stdcall RtlCompareMemoryUlong(void *Source, uint32_t Length, uint32_t Pattern)
{
    KTRACE("%p, %u, 0x%x", Source, Length, Pattern);
    const uint32_t *p = (const uint32_t *)Source;
    uint32_t i = 0;
    for (; i < Length / 4; i++)
        if (p[i] != Pattern) break;
    return i * 4;
}

BOOLEAN __stdcall RtlEqualString(const XANSI_STRING *String1, const XANSI_STRING *String2, BOOLEAN CaseInSensitive)
{
    KTRACE("'%s', '%s', %u", xstr(String1).c_str(), xstr(String2).c_str(), CaseInSensitive);
    if (String1->Length != String2->Length) return FALSE;
    for (uint32_t i = 0; i < String1->Length; i++) {
        char a = String1->Buffer[i], b = String2->Buffer[i];
        if (CaseInSensitive) {
            a = (char)toupper((unsigned char)a);
            b = (char)toupper((unsigned char)b);
        }
        if (a != b) return FALSE;
    }
    return TRUE;
}

void __stdcall RtlInitAnsiString(XANSI_STRING *Destination, const char *Source)
{
    KTRACE("%p, '%s'", Destination, Source ? Source : "(null)");
    Destination->Buffer = (char *)Source;
    if (Source) {
        size_t n = strlen(Source);
        Destination->Length = (uint16_t)n;
        Destination->MaximumLength = (uint16_t)(n + 1);
    } else {
        Destination->Length = Destination->MaximumLength = 0;
    }
}

uint32_t __stdcall RtlNtStatusToDosError(NTSTATUS Status)
{
    KTRACE("0x%08x", Status);
    return host::RtlNtStatusToDosError(Status);
}

BOOLEAN __stdcall RtlTimeFieldsToTime(void *TimeFields, LARGE_INTEGER *Time)
{
    KTRACE("%p, %p", TimeFields, Time);
    return host::RtlTimeFieldsToTime((host::TIME_FIELDS *)TimeFields, Time);
}

void __stdcall RtlTimeToTimeFields(LARGE_INTEGER *Time, void *TimeFields)
{
    KTRACE("%p, %p", Time, TimeFields);
    host::RtlTimeToTimeFields(Time, (host::TIME_FIELDS *)TimeFields);
}

} // namespace xk
