/* Win98 timer bridge for upstream DisplayPort library. */
#include <stdint.h>
#include "miniport.h"
#include "nvx_dplib_timer.h"

extern void LogStr(const char *text);
extern void LogHex(unsigned long long value);
extern ULONG __stdcall _NvxVmmSetDplibTimeout(ULONG delayMs, PVOID context);
extern ULONG __stdcall _NvxVmmCancelGlobalTimeout(ULONG handle);
extern PVOID nvx_rm_port_get_owner(void);
extern LONGLONG NTAPI VideoPortQueryPerformanceCounter(
    PVOID owner, PLARGE_INTEGER frequency);
extern BOOLEAN VPAPI VideoPortQueueDpc(
    PVOID owner, PMINIPORT_DPC_ROUTINE routine, PVOID context);
extern void *nvx_rm_alloc(NvLength bytes);
extern void nvx_rm_free(void *pointer);

#define NVX_DPLIB_TIMER_SLOTS 32

enum {
    NVX_TIMER_SLOT_FREE = 0,
    NVX_TIMER_SLOT_SETTING = 1,
    NVX_TIMER_SLOT_QUEUED = 2,
    NVX_TIMER_SLOT_FIRED_EARLY = 3,
    NVX_TIMER_SLOT_DISPATCHING = 4,
    NVX_TIMER_SLOT_CANCELLED = 5
};

typedef struct NVX_DPLIB_TIMER_WIN98 NVX_DPLIB_TIMER_WIN98;

typedef struct NVX_DPLIB_TIMER_EVENT {
    NVX_DPLIB_TIMER_WIN98 *Timer;
    NVX_DPLIB_TIMER_CALLBACK Callback;
    PVOID Context;
    volatile LONG Handle;
    volatile LONG State;
} NVX_DPLIB_TIMER_EVENT;

struct NVX_DPLIB_TIMER_WIN98 {
    PVOID Owner;
    volatile LONG Destroying;
    volatile LONG QueueOperations;
    NVX_DPLIB_TIMER_EVENT Events[NVX_DPLIB_TIMER_SLOTS];
};

static VOID NTAPI nvx_dplib_timer_dpc(PVOID owner, PVOID context)
{
    static volatile LONG traceCount;
    NVX_DPLIB_TIMER_EVENT *event = (NVX_DPLIB_TIMER_EVENT *)context;
    NVX_DPLIB_TIMER_WIN98 *timer;
    NVX_DPLIB_TIMER_CALLBACK callback;
    PVOID callbackContext;
    LONG traceSlot = __sync_fetch_and_add(&traceCount, 1);
    (void)owner;
    if (!event || InterlockedCompareExchange(&event->State,
            NVX_TIMER_SLOT_DISPATCHING, NVX_TIMER_SLOT_DISPATCHING) !=
            NVX_TIMER_SLOT_DISPATCHING)
        return;
    timer = event->Timer;
    callback = event->Callback;
    callbackContext = event->Context;
    if (traceSlot < 32) {
        LogStr("NVX [WIN98-DPLIB-TIMER]: fire event=");
        LogHex((NvU64)(uintptr_t)event);
        LogStr(" callback=");
        LogHex((NvU64)(uintptr_t)callback);
        LogStr(" context=");
        LogHex((NvU64)(uintptr_t)callbackContext);
        LogStr(" destroying=");
        LogHex(timer ? (NvU64)timer->Destroying : 1);
        LogStr("\n");
    }
    event->Callback = NULL;
    event->Context = NULL;
    InterlockedExchange(&event->Handle, 0);
    if (timer && !timer->Destroying && callback)
        callback(callbackContext);
    InterlockedExchange(&event->State, NVX_TIMER_SLOT_FREE);
    if (traceSlot < 32)
        LogStr("NVX [WIN98-DPLIB-TIMER]: callback returned\n");
}

void *nvx_dplib_timer_create(void)
{
    NVX_DPLIB_TIMER_WIN98 *timer = (NVX_DPLIB_TIMER_WIN98 *)
        nvx_rm_alloc(sizeof(*timer));
    ULONG i;
    if (!timer) return NULL;
    RtlZeroMemory(timer, sizeof(*timer));
    timer->Owner = nvx_rm_port_get_owner();
    for (i = 0; i < NVX_DPLIB_TIMER_SLOTS; ++i)
        timer->Events[i].Timer = timer;
    return timer;
}

BOOLEAN nvx_dplib_timer_queue(void *opaque,
                             NVX_DPLIB_TIMER_CALLBACK callback,
                             void *context, ULONG milliseconds)
{
    NVX_DPLIB_TIMER_WIN98 *timer = (NVX_DPLIB_TIMER_WIN98 *)opaque;
    NVX_DPLIB_TIMER_EVENT *event = NULL;
    ULONG handle, i;
    LONG oldState;
    if (!timer || !callback || !timer->Owner) return FALSE;

    InterlockedIncrement(&timer->QueueOperations);
    if (timer->Destroying) {
        InterlockedDecrement(&timer->QueueOperations);
        return FALSE;
    }
    for (i = 0; i < NVX_DPLIB_TIMER_SLOTS; ++i) {
        if (InterlockedCompareExchange(&timer->Events[i].State,
                NVX_TIMER_SLOT_SETTING, NVX_TIMER_SLOT_FREE) ==
                NVX_TIMER_SLOT_FREE) {
            event = &timer->Events[i];
            break;
        }
    }
    if (!event) {
        InterlockedDecrement(&timer->QueueOperations);
        LogStr("NVX [WIN98-DPLIB-TIMER]: pending timer slot limit reached\n");
        return FALSE;
    }

    event->Callback = callback;
    event->Context = context;
    InterlockedExchange(&event->Handle, 0);
    handle = _NvxVmmSetDplibTimeout(milliseconds ? milliseconds : 1U,
                                    event);
    if (!handle) {
        event->Callback = NULL;
        event->Context = NULL;
        InterlockedExchange(&event->State, NVX_TIMER_SLOT_FREE);
        InterlockedDecrement(&timer->QueueOperations);
        return FALSE;
    }
    InterlockedExchange(&event->Handle, (LONG)handle);
    oldState = InterlockedCompareExchange(&event->State,
        NVX_TIMER_SLOT_QUEUED, NVX_TIMER_SLOT_SETTING);
    if (oldState == NVX_TIMER_SLOT_FIRED_EARLY) {
        InterlockedExchange(&event->Handle, 0);
        if (InterlockedCompareExchange(&event->State,
                NVX_TIMER_SLOT_DISPATCHING,
                NVX_TIMER_SLOT_FIRED_EARLY) ==
                NVX_TIMER_SLOT_FIRED_EARLY &&
            !VideoPortQueueDpc(timer->Owner, nvx_dplib_timer_dpc, event)) {
            event->Callback = NULL;
            event->Context = NULL;
            InterlockedExchange(&event->State, NVX_TIMER_SLOT_FREE);
            LogStr("NVX [WIN98-DPLIB-TIMER]: early-fire DPC queue failed\n");
        }
    }
    /* If the state changed, the timeout callback already queued its DPC. */
    InterlockedDecrement(&timer->QueueOperations);
    return TRUE;
}

void __stdcall nvx_dplib_timer_timeout(void *opaque)
{
    NVX_DPLIB_TIMER_EVENT *event = (NVX_DPLIB_TIMER_EVENT *)opaque;
    NVX_DPLIB_TIMER_WIN98 *timer;
    LONG state;
    if (!event || !(timer = event->Timer) || timer->Destroying)
        return;
    for (;;) {
        state = InterlockedCompareExchange(&event->State, 0, 0);
        if (state == NVX_TIMER_SLOT_SETTING) {
            /* queue() will queue the DPC after it stores the timeout handle. */
            if (InterlockedCompareExchange(&event->State,
                    NVX_TIMER_SLOT_FIRED_EARLY,
                    NVX_TIMER_SLOT_SETTING) == NVX_TIMER_SLOT_SETTING)
                return;
            continue;
        }
        if (state == NVX_TIMER_SLOT_QUEUED) {
            if (InterlockedCompareExchange(&event->State,
                    NVX_TIMER_SLOT_DISPATCHING,
                    NVX_TIMER_SLOT_QUEUED) == NVX_TIMER_SLOT_QUEUED)
                break;
            continue;
        }
        return;
    }
    InterlockedExchange(&event->Handle, 0);
    if (!VideoPortQueueDpc(timer->Owner, nvx_dplib_timer_dpc, event)) {
        event->Callback = NULL;
        event->Context = NULL;
        InterlockedExchange(&event->State, NVX_TIMER_SLOT_FREE);
        LogStr("NVX [WIN98-DPLIB-TIMER]: DPC queue failed\n");
    }
}

void nvx_dplib_timer_destroy(void *opaque)
{
    NVX_DPLIB_TIMER_WIN98 *timer = (NVX_DPLIB_TIMER_WIN98 *)opaque;
    ULONG i;
    LONG state;
    if (!timer) return;
    InterlockedExchange(&timer->Destroying, 1);
    while (InterlockedCompareExchange(&timer->QueueOperations, 0, 0) != 0)
        VideoPortStallExecution(1000);

    for (i = 0; i < NVX_DPLIB_TIMER_SLOTS; ++i) {
        NVX_DPLIB_TIMER_EVENT *event = &timer->Events[i];
        for (;;) {
            state = InterlockedCompareExchange(&event->State, 0, 0);
            if (state == NVX_TIMER_SLOT_FREE)
                break;
            if (state == NVX_TIMER_SLOT_QUEUED ||
                state == NVX_TIMER_SLOT_SETTING) {
                if (InterlockedCompareExchange(&event->State,
                        NVX_TIMER_SLOT_CANCELLED, state) != state)
                    continue;
                {
                    ULONG handle = (ULONG)InterlockedExchange(
                        &event->Handle, 0);
                    if (handle) (void)_NvxVmmCancelGlobalTimeout(handle);
                }
                event->Callback = NULL;
                event->Context = NULL;
                InterlockedExchange(&event->State, NVX_TIMER_SLOT_FREE);
                break;
            }
            /* Let an already queued DPC finish before freeing its context. */
            VideoPortStallExecution(1000);
        }
    }
    nvx_rm_free(timer);
}

NvU64 nvx_dplib_time_us(void)
{
    PVOID owner = nvx_rm_port_get_owner();
    LARGE_INTEGER frequency;
    LONGLONG counter;
    NvU64 ticks, hz;
    if (!owner) return 0;
    frequency.QuadPart = 0;
    counter = VideoPortQueryPerformanceCounter(owner, &frequency);
    if (counter < 0 || frequency.QuadPart <= 0) return 0;
    ticks = (NvU64)counter;
    hz = (NvU64)frequency.QuadPart;
    return (ticks / hz) * 1000000ULL +
        ((ticks % hz) * 1000000ULL) / hz;
}
