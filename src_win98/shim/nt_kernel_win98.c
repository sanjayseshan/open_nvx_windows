/* NT kernel services expected by the shared XP NVKMS OS adapter
 * (src_driver/nvx_nvkms_os.c), provided on top of the Win98 VxD import table.
 *
 * This is a compatibility shim only; it adds no NVIDIA logic. The VxD callers
 * run single-threaded and non-preemptive, so synchronization objects only track
 * state. A wait that cannot be satisfied is bounded and logged rather than
 * blocking the VMM forever. Timers are recorded and logged but not fired: no
 * Win98 worker thread exists to run NVKMS timer callbacks, and a silent drop
 * would hide a missing dependency from bring-up traces.
 */
#include <stdint.h>
#include "miniport.h"

extern void LogStr(const char *text);
extern void LogHex(unsigned long long value);
extern void *nvx_rm_port_get_owner(void);
extern LONGLONG NTAPI VideoPortQueryPerformanceCounter(PVOID device,
                                                       PLONGLONG frequency);

LARGE_INTEGER NTAPI KeQueryPerformanceCounter(PLARGE_INTEGER frequency)
{
    LARGE_INTEGER counter;
    counter.QuadPart = VideoPortQueryPerformanceCounter(NULL,
                                  frequency ? &frequency->QuadPart : NULL);
    return counter;
}

#define NVX_STATUS_TIMEOUT 0x00000102L
#define NVX_WAIT_STALL_US 100U
#define NVX_WAIT_BOUND_US 20000U

#define NVX_NT_KIND_EVENT 1
#define NVX_NT_KIND_SEMAPHORE 2
typedef struct { LONG Kind; volatile LONG Signaled; LONG Synchronization; } NVX_NT_EVENT;
typedef struct { LONG Kind; volatile LONG Count; LONG Limit; } NVX_NT_SEMAPHORE;
typedef struct { LONG Active; LARGE_INTEGER Due; PVOID Dpc; } NVX_NT_TIMER;
typedef struct { PVOID Routine; PVOID Context; } NVX_NT_DPC;

static void nvx_nt_log_once(volatile LONG *flag, const char *message)
{
    if (__sync_lock_test_and_set(flag, 1) == 0)
        LogStr(message);
}

PVOID NTAPI ExAllocatePoolWithTag(ULONG type, SIZE_T size, ULONG tag)
{
    (void)type;
    return VideoPortAllocatePool(nvx_rm_port_get_owner(), VpNonPagedPool,
                                 (ULONG)size, tag);
}

VOID NTAPI ExFreePool(PVOID pointer)
{
    if (pointer)
        VideoPortFreePool(nvx_rm_port_get_owner(), pointer);
}

/* NVX_FAST_MUTEX starts with a LONG Count that is 1 when unowned. */
VOID __attribute__((fastcall)) ExAcquireFastMutexUnsafe(PVOID mutex)
{
    static volatile LONG contended;
    volatile LONG *count = (volatile LONG *)mutex;
    if (__sync_sub_and_fetch(count, 1) < 0)
        nvx_nt_log_once(&contended,
            "NVX [WIN98-NT]: fast mutex acquired while owned (non-preemptive; continuing)\r\n");
}

VOID __attribute__((fastcall)) ExReleaseFastMutexUnsafe(PVOID mutex)
{
    volatile LONG *count = (volatile LONG *)mutex;
    (void)__sync_add_and_fetch(count, 1);
}

VOID NTAPI KeEnterCriticalRegion(VOID) {}
VOID NTAPI KeLeaveCriticalRegion(VOID) {}

VOID NTAPI KeStallExecutionProcessor(ULONG microseconds)
{
    VideoPortStallExecution(microseconds);
}

LONG NTAPI KeDelayExecutionThread(ULONG mode, BOOLEAN alertable,
                                  PLARGE_INTEGER interval)
{
    LONGLONG remainingUs;
    (void)mode; (void)alertable;
    if (!interval || interval->QuadPart >= 0)
        return 0;
    remainingUs = (-interval->QuadPart) / 10;
    while (remainingUs > 0) {
        ULONG chunk = remainingUs > 1000 ? 1000U : (ULONG)remainingUs;
        VideoPortStallExecution(chunk);
        remainingUs -= chunk;
    }
    return 0;
}

VOID NTAPI KeInitializeEvent(PVOID event, ULONG type, BOOLEAN state)
{
    NVX_NT_EVENT *e = (NVX_NT_EVENT *)event;
    e->Kind = NVX_NT_KIND_EVENT;
    e->Signaled = state ? 1 : 0;
    e->Synchronization = (type == 1U) ? 1 : 0;
}

LONG NTAPI KeSetEvent(PVOID event, LONG increment, BOOLEAN wait)
{
    NVX_NT_EVENT *e = (NVX_NT_EVENT *)event;
    (void)increment; (void)wait;
    return __sync_lock_test_and_set(&e->Signaled, 1);
}

VOID NTAPI KeInitializeSemaphore(PVOID semaphore, LONG count, LONG limit)
{
    NVX_NT_SEMAPHORE *s = (NVX_NT_SEMAPHORE *)semaphore;
    s->Kind = NVX_NT_KIND_SEMAPHORE;
    s->Count = count;
    s->Limit = limit;
}

LONG NTAPI KeReleaseSemaphore(PVOID semaphore, LONG increment, LONG adjustment,
                              BOOLEAN wait)
{
    NVX_NT_SEMAPHORE *s = (NVX_NT_SEMAPHORE *)semaphore;
    LONG previous = s->Count;
    (void)increment; (void)wait;
    (void)__sync_add_and_fetch(&s->Count, adjustment);
    return previous;
}

/* Objects carry a kind tag: NVKMS waits on its own semaphore and on timer
 * completion events. A synchronization event clears when its wait is satisfied. */
LONG NTAPI KeWaitForSingleObject(PVOID object, ULONG reason, ULONG mode,
                                 BOOLEAN alertable, PLARGE_INTEGER timeout)
{
    static volatile LONG timedOut;
    LONG kind = *(LONG *)object;
    ULONG waited;
    (void)reason; (void)mode; (void)alertable; (void)timeout;
    for (waited = 0; waited <= NVX_WAIT_BOUND_US; waited += NVX_WAIT_STALL_US) {
        if (kind == NVX_NT_KIND_SEMAPHORE) {
            NVX_NT_SEMAPHORE *s = (NVX_NT_SEMAPHORE *)object;
            LONG count = s->Count;
            if (count > 0 &&
                __sync_bool_compare_and_swap(&s->Count, count, count - 1))
                return 0;
        } else if (kind == NVX_NT_KIND_EVENT) {
            NVX_NT_EVENT *e = (NVX_NT_EVENT *)object;
            if (e->Signaled) {
                if (e->Synchronization)
                    e->Signaled = 0;
                return 0;
            }
        } else {
            nvx_nt_log_once(&timedOut,
                "NVX [WIN98-NT]: wait on uninitialized kernel object\r\n");
            return NVX_STATUS_TIMEOUT;
        }
        VideoPortStallExecution(NVX_WAIT_STALL_US);
    }
    nvx_nt_log_once(&timedOut,
        "NVX [WIN98-NT]: wait on kernel object timed out (nothing can signal it)\r\n");
    return NVX_STATUS_TIMEOUT;
}

VOID NTAPI KeInitializeDpc(PVOID dpc, PVOID routine, PVOID context)
{
    NVX_NT_DPC *d = (NVX_NT_DPC *)dpc;
    d->Routine = routine;
    d->Context = context;
}

VOID NTAPI KeInitializeTimerEx(PVOID timer, ULONG type)
{
    NVX_NT_TIMER *t = (NVX_NT_TIMER *)timer;
    (void)type;
    t->Active = 0;
    t->Due.QuadPart = 0;
    t->Dpc = NULL;
}

BOOLEAN NTAPI KeSetTimer(PVOID timer, LARGE_INTEGER due, PVOID dpc)
{
    static volatile LONG logged;
    NVX_NT_TIMER *t = (NVX_NT_TIMER *)timer;
    BOOLEAN wasActive = t->Active ? TRUE : FALSE;
    t->Active = 1;
    t->Due = due;
    t->Dpc = dpc;
    nvx_nt_log_once(&logged,
        "NVX [WIN98-NT]: NVKMS timer armed; Win98 does not fire it (no worker thread)\r\n");
    return wasActive;
}

BOOLEAN NTAPI KeCancelTimer(PVOID timer)
{
    NVX_NT_TIMER *t = (NVX_NT_TIMER *)timer;
    BOOLEAN wasActive = t->Active ? TRUE : FALSE;
    t->Active = 0;
    return wasActive;
}
