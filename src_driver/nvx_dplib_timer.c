/* Kernel timer primitives for upstream DPLib, isolated from C++/WDM headers. */
#include <ddk/wdm.h>
#if defined(NVX_NT31)
#undef KeGetCurrentIrql
#define KeGetCurrentIrql NvxNt31GetCurrentIrql
extern UCHAR NTAPI NvxNt31GetCurrentIrql(VOID);
#undef InterlockedCompareExchange
#undef InterlockedDecrement
#undef InterlockedExchange
#undef InterlockedIncrement
#define InterlockedCompareExchange(Destination, Exchange, Comparand) \
    __sync_val_compare_and_swap((Destination), (Comparand), (Exchange))
#define InterlockedDecrement(Addend) __sync_sub_and_fetch((Addend), 1)
#define InterlockedExchange(Target, Value) \
    __sync_lock_test_and_set((Target), (Value))
#define InterlockedIncrement(Addend) __sync_add_and_fetch((Addend), 1)
#endif
#include <nvtypes.h>
#include "nvx_dplib_timer.h"

extern void *nvx_rm_alloc(NvLength bytes);
extern void nvx_rm_free(void *pointer);
extern void *nvx_rm_port_get_owner(void);
extern LONGLONG NTAPI VideoPortQueryPerformanceCounter(
    PVOID, PLARGE_INTEGER);

typedef struct _NVX_DPLIB_TIMER {
    KTIMER Timer;
    KDPC Dpc;
    KEVENT WorkersDone;
    NVX_DPLIB_TIMER_CALLBACK Callback;
    void *Context;
    volatile LONG Queued;
    volatile LONG OutstandingWorkers;
    volatile LONG Destroying;
} NVX_DPLIB_TIMER;

typedef struct _NVX_DPLIB_TIMER_WORK {
    WORK_QUEUE_ITEM WorkItem;
    NVX_DPLIB_TIMER *Timer;
    NVX_DPLIB_TIMER_CALLBACK Callback;
    void *Context;
} NVX_DPLIB_TIMER_WORK;

static VOID NTAPI nvx_dplib_timer_worker(PVOID context)
{
    NVX_DPLIB_TIMER_WORK *work = (NVX_DPLIB_TIMER_WORK *)context;
    NVX_DPLIB_TIMER *timer;
    if (!work) return;
    timer = work->Timer;
    if (timer && !timer->Destroying && work->Callback)
        work->Callback(work->Context);
    nvx_rm_free(work);
    if (timer && InterlockedDecrement(&timer->OutstandingWorkers) == 0)
        KeSetEvent(&timer->WorkersDone, IO_NO_INCREMENT, FALSE);
}

static VOID NTAPI nvx_dplib_timer_dpc(PKDPC dpc, PVOID context,
                                     PVOID arg1, PVOID arg2)
{
    NVX_DPLIB_TIMER *timer = (NVX_DPLIB_TIMER *)context;
    NVX_DPLIB_TIMER_WORK *work;
    (void)dpc; (void)arg1; (void)arg2;
    if (!timer || timer->Destroying || !timer->Queued) return;
    InterlockedExchange(&timer->Queued, 0);
    work = (NVX_DPLIB_TIMER_WORK *)nvx_rm_alloc(sizeof(*work));
    if (!work) {
        timer->Callback = NULL;
        timer->Context = NULL;
        return;
    }
    work->Timer = timer;
    work->Callback = timer->Callback;
    work->Context = timer->Context;
    timer->Callback = NULL;
    timer->Context = NULL;
    if (InterlockedIncrement(&timer->OutstandingWorkers) == 1)
        KeClearEvent(&timer->WorkersDone);
    work->WorkItem.List.Flink = &work->WorkItem.List;
    work->WorkItem.List.Blink = &work->WorkItem.List;
    work->WorkItem.WorkerRoutine = nvx_dplib_timer_worker;
    work->WorkItem.Parameter = work;
    ExQueueWorkItem(&work->WorkItem, DelayedWorkQueue);
}

void *nvx_dplib_timer_create(void)
{
    NVX_DPLIB_TIMER *timer = (NVX_DPLIB_TIMER *)nvx_rm_alloc(sizeof(*timer));
    if (!timer) return NULL;
    RtlZeroMemory(timer, sizeof(*timer));
    KeInitializeTimerEx(&timer->Timer, NotificationTimer);
    KeInitializeDpc(&timer->Dpc, nvx_dplib_timer_dpc, timer);
    KeInitializeEvent(&timer->WorkersDone, NotificationEvent, TRUE);
    return timer;
}

BOOLEAN nvx_dplib_timer_queue(void *opaque,
                             NVX_DPLIB_TIMER_CALLBACK callback,
                             void *context, ULONG milliseconds)
{
    NVX_DPLIB_TIMER *timer = (NVX_DPLIB_TIMER *)opaque;
    LARGE_INTEGER due;
    if (!timer || !callback || timer->Destroying ||
        InterlockedCompareExchange(&timer->Queued, 1, 0) != 0)
        return FALSE;
    timer->Callback = callback;
    timer->Context = context;
    due.QuadPart = -(LONGLONG)(milliseconds ? milliseconds : 1) * 10000;
    if (!KeSetTimer(&timer->Timer, due, &timer->Dpc)) {
        /* A false return only says it wasn't already armed. */
    }
    return TRUE;
}

void nvx_dplib_timer_destroy(void *opaque)
{
    NVX_DPLIB_TIMER *timer = (NVX_DPLIB_TIMER *)opaque;
    if (!timer) return;
    InterlockedExchange(&timer->Destroying, 1);
    InterlockedExchange(&timer->Queued, 0);
    (void)KeCancelTimer(&timer->Timer);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL) return;
    KeFlushQueuedDpcs();
    (void)KeWaitForSingleObject(&timer->WorkersDone, Executive, KernelMode,
                                FALSE, NULL);
    nvx_rm_free(timer);
}

NvU64 nvx_dplib_time_us(void)
{
    PVOID owner = nvx_rm_port_get_owner();
    LARGE_INTEGER frequency;
    LONGLONG counter;
    NvU64 ticks, hz;
    if (!owner)
        return 0;
    frequency.QuadPart = 0;
    counter = VideoPortQueryPerformanceCounter(owner, &frequency);
    if (counter < 0 || frequency.QuadPart <= 0)
        return 0;
    ticks = (NvU64)counter;
    hz = (NvU64)frequency.QuadPart;
    return (ticks / hz) * 1000000ULL +
           ((ticks % hz) * 1000000ULL) / hz;
}
