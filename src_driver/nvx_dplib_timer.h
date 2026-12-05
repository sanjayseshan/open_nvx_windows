#ifndef NVX_DPLIB_TIMER_H
#define NVX_DPLIB_TIMER_H
#include <nvtypes.h>
typedef void (*NVX_DPLIB_TIMER_CALLBACK)(void *context);
#ifdef __cplusplus
extern "C" {
#endif
void *nvx_dplib_timer_create(void);
BOOLEAN nvx_dplib_timer_queue(void *timer, NVX_DPLIB_TIMER_CALLBACK callback,
                              void *context, ULONG milliseconds);
void nvx_dplib_timer_destroy(void *timer);
NvU64 nvx_dplib_time_us(void);
#ifdef __cplusplus
}
#endif
#endif
