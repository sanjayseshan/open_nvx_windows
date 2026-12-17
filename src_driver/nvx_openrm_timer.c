/* Native timer contract: XP uses a WDM timer; Win98 uses VMM global timeout
 * services and the existing VideoPort DPC bridge. */
#include <nv.h>

#if defined(NVX_OPENRM_OS_WIN98)
#include "miniport.h"

extern void LogStr(const char *text);
extern void LogHex(NvU32 value);
extern void *nvx_rm_alloc(NvLength bytes);
extern void nvx_rm_free(void *pointer);
extern PVOID nvx_rm_port_get_owner(void);
extern BOOLEAN VPAPI VideoPortQueueDpc(PVOID, PMINIPORT_DPC_ROUTINE, PVOID);
extern ULONG __attribute__((stdcall)) _NvxVmmSetGlobalTimeout(
    ULONG, PVOID, PVOID);
extern ULONG __attribute__((stdcall)) _NvxVmmCancelGlobalTimeout(ULONG);
extern VOID NvxVmmGlobalTimeoutCallback(VOID);
extern VOID NTAPI NvxOpenRmTimeoutCallback(PVOID);
void NV_API_CALL nv_cancel_nano_timer(nv_state_t *nv,
                                       nv_nano_timer_t *timer);

struct nv_nano_timer {
    nv_state_t *Nv;
    void *Event;
    volatile LONG State; /* idle, scheduled, timeout fired, or cancelling */
    volatile ULONG TimeoutHandle;
};

static VOID NTAPI nvx_openrm_timer_dpc(PVOID owner, PVOID context)
{
    nv_nano_timer_t *timer = (nv_nano_timer_t *)context;
    (void)owner;
    if (!timer || InterlockedCompareExchange(&timer->State, 2, 2) != 2)
        return;
    (void)rm_run_nano_timer_callback(NULL, timer->Nv, timer->Event);
    InterlockedExchange(&timer->State, 0);
}

VOID NTAPI NvxOpenRmTimeoutCallback(PVOID context)
{
    nv_nano_timer_t *timer = (nv_nano_timer_t *)context;
    PVOID owner;
    if (!timer || InterlockedCompareExchange(&timer->State, 2, 1) != 1)
        return;
    InterlockedExchange((volatile LONG *)&timer->TimeoutHandle, 0);
    owner = nvx_rm_port_get_owner();
    if (!owner || !VideoPortQueueDpc(owner, nvx_openrm_timer_dpc, timer))
        InterlockedExchange(&timer->State, 0);
}

void NV_API_CALL nv_create_nano_timer(nv_state_t *nv, void *event,
                                       nv_nano_timer_t **timerOut)
{
    nv_nano_timer_t *timer;
    if (!timerOut)
        return;
    *timerOut = NULL;
    if (!nv || !event)
        return;
    timer = (nv_nano_timer_t *)nvx_rm_alloc(sizeof(*timer));
    if (!timer)
        return;
    RtlZeroMemory(timer, sizeof(*timer));
    timer->Nv = nv;
    timer->Event = event;
    *timerOut = timer;
}

void NV_API_CALL nv_start_nano_timer(nv_state_t *nv, nv_nano_timer_t *timer,
                                      NvU64 timeNs)
{
    NvU64 delayMs;
    ULONG handle;
    (void)nv;
    if (!timer)
        return;
    if (InterlockedCompareExchange(&timer->State, 0, 0) != 0)
        nv_cancel_nano_timer(nv, timer);
    delayMs = timeNs / 1000000ULL + ((timeNs % 1000000ULL) != 0);
    if (delayMs == 0)
        delayMs = 1;
    if (delayMs > 0xffffffffULL)
        delayMs = 0xffffffffULL;
#if defined(NVX_WIN98_DIAG_DISABLE_NANO_TIMERS)
    /* A live OpenRM attachment currently fails during Win98 startup after
     * Init_Complete returns. Suppress only the asynchronous RM timer edge so
     * a boot A/B can distinguish timer/DPC fallout from synchronous attach. */
    {
        static volatile LONG logged;
        if (InterlockedIncrement(&logged) <= 32) {
            LogStr("NVX [WIN98-TIMER-DIAG]: suppressed RM timer delay-ms=");
            LogHex((NvU32)delayMs);
            LogStr(" context=");
            LogHex((NvU32)(uintptr_t)timer);
            LogStr("\n");
        }
    }
    return;
#endif
    InterlockedExchange(&timer->State, 1);
    handle = _NvxVmmSetGlobalTimeout((ULONG)delayMs,
        (PVOID)NvxVmmGlobalTimeoutCallback, timer);
    if (!handle) {
        (void)InterlockedCompareExchange(&timer->State, 0, 1);
        return;
    }
    InterlockedExchange((volatile LONG *)&timer->TimeoutHandle,
                        (LONG)handle);
    if (InterlockedCompareExchange(&timer->State, 0, 0) != 1)
        (void)_NvxVmmCancelGlobalTimeout(handle);
}

void NV_API_CALL nv_cancel_nano_timer(nv_state_t *nv,
                                       nv_nano_timer_t *timer)
{
    LONG state;
    ULONG handle;
    (void)nv;
    if (!timer)
        return;
    for (;;) {
        state = InterlockedCompareExchange(&timer->State, 0, 0);
        if (state == 0)
            return;
        if (state == 2) {
            VideoPortStallExecution(1);
            continue;
        }
        if (state == 3) {
            VideoPortStallExecution(1);
            continue;
        }
        if (InterlockedCompareExchange(&timer->State, 3, 1) != 1)
            continue;
        handle = InterlockedExchange((volatile LONG *)&timer->TimeoutHandle,
                                     0);
        if (handle)
            (void)_NvxVmmCancelGlobalTimeout(handle);
        InterlockedExchange(&timer->State, 0);
        return;
    }
}

void NV_API_CALL nv_destroy_nano_timer(nv_state_t *nv,
                                        nv_nano_timer_t *timer)
{
    if (!timer)
        return;
    nv_cancel_nano_timer(nv, timer);
    nvx_rm_free(timer);
}

#else
#include <ddk/wdm.h>

#if defined(NVX_NT31)
#undef KeGetCurrentIrql
#define KeGetCurrentIrql NvxNt31GetCurrentIrql
extern unsigned char __attribute__((stdcall)) NvxNt31GetCurrentIrql(void);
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

extern void *nvx_rm_alloc(NvLength bytes);
extern void nvx_rm_free(void *pointer);

struct nv_nano_timer {
    KTIMER Timer;
    KDPC Dpc;
    nv_state_t *Nv;
    void *Event;
    volatile LONG Cancelled;
    volatile LONG Destroying;
};

static VOID NTAPI nvx_openrm_nano_timer_dpc(
    PKDPC dpc, PVOID deferredContext, PVOID systemArgument1,
    PVOID systemArgument2)
{
    nv_nano_timer_t *timer = (nv_nano_timer_t *)deferredContext;
    (void)dpc;
    (void)systemArgument1;
    (void)systemArgument2;

    if (timer && !timer->Cancelled && !timer->Destroying)
        (void)rm_run_nano_timer_callback(NULL, timer->Nv, timer->Event);
}

void NV_API_CALL nv_create_nano_timer(nv_state_t *nv, void *event,
                                       nv_nano_timer_t **timerOut)
{
    nv_nano_timer_t *timer;

    if (!timerOut)
        return;
    *timerOut = NULL;
    if (!nv || !event)
        return;

    timer = (nv_nano_timer_t *)nvx_rm_alloc(sizeof(*timer));
    if (!timer)
        return;
    RtlZeroMemory(timer, sizeof(*timer));
    timer->Nv = nv;
    timer->Event = event;
    KeInitializeTimerEx(&timer->Timer, NotificationTimer);
    KeInitializeDpc(&timer->Dpc, nvx_openrm_nano_timer_dpc, timer);
    *timerOut = timer;
}

void NV_API_CALL nv_start_nano_timer(nv_state_t *nv, nv_nano_timer_t *timer,
                                      NvU64 timeNs)
{
    LARGE_INTEGER dueTime;
    NvU64 ticks;
    (void)nv;

    if (!timer || timer->Destroying)
        return;
    ticks = timeNs / 100ULL + ((timeNs % 100ULL) != 0);
    if (ticks == 0)
        ticks = 1;
    if (ticks > 0x7fffffffffffffffULL)
        ticks = 0x7fffffffffffffffULL;
    dueTime.QuadPart = -(LONGLONG)ticks;
    InterlockedExchange(&timer->Cancelled, 0);
    (void)KeSetTimer(&timer->Timer, dueTime, &timer->Dpc);
}

void NV_API_CALL nv_cancel_nano_timer(nv_state_t *nv,
                                       nv_nano_timer_t *timer)
{
    (void)nv;
    if (!timer)
        return;
    InterlockedExchange(&timer->Cancelled, 1);
    (void)KeCancelTimer(&timer->Timer);
    if (KeGetCurrentIrql() == PASSIVE_LEVEL)
        KeFlushQueuedDpcs();
}

void NV_API_CALL nv_destroy_nano_timer(nv_state_t *nv,
                                        nv_nano_timer_t *timer)
{
    (void)nv;
    if (!timer)
        return;
    InterlockedExchange(&timer->Destroying, 1);
    InterlockedExchange(&timer->Cancelled, 1);
    (void)KeCancelTimer(&timer->Timer);
    if (KeGetCurrentIrql() != PASSIVE_LEVEL)
        return;
    KeFlushQueuedDpcs();
    nvx_rm_free(timer);
}
#endif /* NVX_OPENRM_OS_WIN98 */
