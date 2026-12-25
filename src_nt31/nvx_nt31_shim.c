/* NT 3.1 x86 timing services used by the reused NT4 compatibility layer. */
#include <stdint.h>
#include "../src_driver/miniport.h"
#include <excpt.h>

extern PVOID __stdcall ExAllocatePool(ULONG PoolType, SIZE_T NumberOfBytes);
extern VOID __stdcall KeInitializeTimer(PVOID Timer);
extern LONG __stdcall KeResetEvent(PVOID Event);
extern VOID __stdcall KeAcquireSpinLock(ULONG *SpinLock, UCHAR *OldIrql);
extern VOID __stdcall KeReleaseSpinLock(ULONG *SpinLock, UCHAR OldIrql);
extern PVOID __stdcall IoGetCurrentProcess(VOID);
extern PVOID __stdcall KeGetCurrentThread(VOID);
extern LONG __stdcall ObReferenceObjectByPointer(PVOID Object,
                                                  ULONG DesiredAccess,
                                                  PVOID ObjectType,
                                                  UCHAR AccessMode);
extern PVOID __stdcall ObDereferenceObject(PVOID Object);
extern PVOID __stdcall MmMapLockedPages(PVOID Mdl, UCHAR AccessMode);
extern VOID __stdcall ExReleaseResource(PVOID Resource);
extern VOID LogStr(const char *Text);
extern VOID LogHex(unsigned long long Value);

static volatile LONG g_NvxNt31PoolTraceCount;

PVOID __stdcall NvxNt31AllocatePoolWithTag(ULONG PoolType,
                                           SIZE_T NumberOfBytes,
                                           ULONG Tag)
{
    LONG trace = __sync_fetch_and_add(&g_NvxNt31PoolTraceCount, 1);
    PVOID allocation;

    (void)Tag;
    if (trace < 32) {
        LogStr("NVX [NT31-POOL]: ExAllocatePool enter type=");
        LogHex(PoolType);
        LogStr(" bytes=");
        LogHex(NumberOfBytes);
        LogStr("\n");
    }
    allocation = ExAllocatePool(PoolType, NumberOfBytes);
    if (trace < 32) {
        LogStr("NVX [NT31-POOL]: ExAllocatePool returned=");
        LogHex((unsigned long long)(ULONG_PTR)allocation);
        LogStr("\n");
    }
    return allocation;
}

/* NT 3.1 has KeInitializeTimer but predates the TimerEx entrypoint. The only
 * timer type used by the OpenRM port is NotificationTimer, which is the
 * original KeInitializeTimer behavior. */
VOID __stdcall NvxNt31InitializeTimer(PVOID Timer, ULONG Type)
{
    (void)Type;
    KeInitializeTimer(Timer);
}

VOID __stdcall NvxNt31ClearEvent(PVOID Event)
{
    (void)KeResetEvent(Event);
}

/* Some DDK declarations carry dllimport even after a macro redirects the
 * function name. Provide the import-pointer aliases those call sites expect,
 * but point them at the local compatibility routines. */
#define NT31_LOCAL_IMP(symbol) \
    __asm__(".section .rdata,\"dr\"\n" \
            ".globl __imp__" #symbol "\n" \
            "__imp__" #symbol ": .long _" #symbol "\n" \
            ".text\n")
NT31_LOCAL_IMP(NvxNt31InitializeTimer@8);
NT31_LOCAL_IMP(NvxNt31ClearEvent@4);
NT31_LOCAL_IMP(NvxNt31GetCurrentProcessId@0);
NT31_LOCAL_IMP(NvxNt31GetCurrentThreadId@0);
NT31_LOCAL_IMP(NvxNt31GetVersion@16);
NT31_LOCAL_IMP(NvxNt31MapLockedPagesSpecifyCache@24);
__asm__(".section .rdata,\"dr\"\n"
        ".globl __imp_@NvxNt31ReferenceObject@4\n"
        "__imp_@NvxNt31ReferenceObject@4: .long @NvxNt31ReferenceObject@4\n"
        ".globl __imp_@NvxNt31DereferenceObject@4\n"
        "__imp_@NvxNt31DereferenceObject@4: .long @NvxNt31DereferenceObject@4\n"
        ".text\n");

/* NT 3.1 predates the PsGet* identity helpers. Object addresses provide a
 * process/thread-scoped token for this kernel-only bookkeeping. */
PVOID __stdcall NvxNt31GetCurrentProcessId(VOID)
{
    return IoGetCurrentProcess();
}

PVOID __stdcall NvxNt31GetCurrentThreadId(VOID)
{
    return KeGetCurrentThread();
}

UCHAR __stdcall NvxNt31GetVersion(ULONG *Major, ULONG *Minor,
                                   ULONG *Build, PVOID ServicePack)
{
    (void)ServicePack;
    if (Major) *Major = 3;
    if (Minor) *Minor = 1;
    if (Build) *Build = 0;
    return 1;
}

LONG_PTR __attribute__((fastcall)) NvxNt31ReferenceObject(PVOID Object)
{
    return ObReferenceObjectByPointer(Object, 0, NULL, 0);
}

LONG_PTR __attribute__((fastcall)) NvxNt31DereferenceObject(PVOID Object)
{
    (void)ObDereferenceObject(Object);
    return 0;
}

static PVOID g_NvxNt31MapRecovery;

static EXCEPTION_DISPOSITION __cdecl NvxNt31MapExceptionHandler(
    PEXCEPTION_RECORD Record, PVOID Frame, PCONTEXT Context,
    PVOID DispatcherContext)
{
    (void)Record;
    (void)DispatcherContext;
    if (!Frame || !Context || !g_NvxNt31MapRecovery)
        return ExceptionContinueSearch;
    Context->Esp = (ULONG_PTR)Frame;
    Context->Eip = (ULONG_PTR)g_NvxNt31MapRecovery;
    return ExceptionContinueExecution;
}

static __attribute__((noinline)) PVOID NvxNt31MapLockedPagesCaught(
    PVOID Mdl, UCHAR AccessMode)
{
    volatile PVOID mapped = NULL;
    g_NvxNt31MapRecovery = &&map_failed;
    __try1(NvxNt31MapExceptionHandler);
    mapped = MmMapLockedPages(Mdl, AccessMode);
    goto map_done;
map_failed:
    mapped = NULL;
map_done:
    __except1;
    g_NvxNt31MapRecovery = NULL;
    return (PVOID)mapped;
}

PVOID __stdcall NvxNt31MapLockedPagesSpecifyCache(PVOID Mdl,
    UCHAR AccessMode, ULONG CacheType, PVOID BaseAddress,
    UCHAR BugCheckOnFailure, ULONG Priority)
{
    (void)CacheType;
    (void)BaseAddress;
    (void)BugCheckOnFailure;
    (void)Priority;
    return NvxNt31MapLockedPagesCaught(Mdl, AccessMode);
}

VOID __attribute__((fastcall)) NvxNt31ReleaseResource(PVOID Resource)
{
    ExReleaseResource(Resource);
}

__asm__(".section .rdata,\"dr\"\n"
        ".globl __imp_@NvxNt31ReleaseResource@4\n"
        "__imp_@NvxNt31ReleaseResource@4: .long @NvxNt31ReleaseResource@4\n"
        ".text\n");

UCHAR __attribute__((fastcall)) NvxNt31KfAcquireSpinLock(ULONG *SpinLock)
{
    UCHAR oldIrql = 0;
    KeAcquireSpinLock(SpinLock, &oldIrql);
    return oldIrql;
}

VOID __attribute__((fastcall)) NvxNt31KfReleaseSpinLock(ULONG *SpinLock,
                                                         UCHAR NewIrql)
{
    KeReleaseSpinLock(SpinLock, NewIrql);
}

SIZE_T __cdecl NvxNt31StringLength(const char *string)
{
    const char *end = string;
    if (!string)
        return 0;
    while (*end)
        ++end;
    return (SIZE_T)(end - string);
}

void *__cdecl NvxNt31MemoryMove(void *destination, const void *source,
                                SIZE_T bytes)
{
    unsigned char *dst = (unsigned char *)destination;
    const unsigned char *src = (const unsigned char *)source;
    SIZE_T i;
    if (dst == src || bytes == 0)
        return destination;
    if ((uintptr_t)dst < (uintptr_t)src ||
        (uintptr_t)dst - (uintptr_t)src >= bytes) {
        for (i = 0; i < bytes; ++i)
            dst[i] = src[i];
    } else {
        for (i = bytes; i != 0; --i)
            dst[i - 1] = src[i - 1];
    }
    return destination;
}

/* A few OpenRM objects use direct CRT-style symbols; NT 3.1 has no kernel
 * exports for these, so provide the usual names locally. */
size_t __cdecl strlen(const char *string)
{
    return (size_t)NvxNt31StringLength(string);
}

void *__cdecl memmove(void *destination, const void *source, size_t bytes)
{
    return NvxNt31MemoryMove(destination, source, (SIZE_T)bytes);
}

static volatile LONG g_NvxNt31TscState;
static uint64_t g_NvxNt31TscFrequency;

static uint64_t NvxNt31ReadTsc(void)
{
    ULONG low, high;
    __asm__ __volatile__("rdtsc" : "=a"(low), "=d"(high));
    return ((uint64_t)high << 32) | low;
}

static uint64_t NvxNt31GetTscFrequency(void)
{
    LONG state = g_NvxNt31TscState;
    if (state == 2)
        return g_NvxNt31TscFrequency;

    if (__sync_bool_compare_and_swap(&g_NvxNt31TscState, 0, 1)) {
        uint64_t start = NvxNt31ReadTsc();
        uint64_t end;
        VideoPortStallExecution(20000);
        end = NvxNt31ReadTsc();
        g_NvxNt31TscFrequency = (end - start) * 50ULL;
        __sync_synchronize();
        g_NvxNt31TscState = 2;
    } else {
        while (g_NvxNt31TscState == 1)
            __asm__ __volatile__("pause");
    }
    return g_NvxNt31TscFrequency;
}

uint64_t __stdcall NvxNt31QueryPerformanceCounter(uint64_t *frequency)
{
    if (frequency)
        *frequency = NvxNt31GetTscFrequency();
    return NvxNt31ReadTsc();
}

void __stdcall NvxNt31QuerySystemTime(uint64_t *systemTime)
{
    uint64_t frequency;
    uint64_t counter;
    if (!systemTime)
        return;
    frequency = NvxNt31GetTscFrequency();
    counter = NvxNt31ReadTsc();
    if (!frequency) {
        *systemTime = 0;
        return;
    }
    /* NT relative-time consumers need 100 ns ticks; this is monotonic uptime. */
    *systemTime = (counter / frequency) * 10000000ULL +
                  ((counter % frequency) * 10000000ULL) / frequency;
}
