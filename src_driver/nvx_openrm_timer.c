/* XP WDM timer adapter for OpenRM's one-shot nano-timer interface. */
#include <ddk/wdm.h>
#include <nv.h>

#if defined(NVX_OPENRM_FULL_RM)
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
#endif
