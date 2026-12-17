/* NT 3.1 x86 timing services used by the reused NT4 compatibility layer. */
#include <stdint.h>
#include "../src_driver/miniport.h"

extern PVOID __stdcall ExAllocatePool(ULONG PoolType, SIZE_T NumberOfBytes);

PVOID __stdcall NvxNt31AllocatePoolWithTag(ULONG PoolType,
                                           SIZE_T NumberOfBytes,
                                           ULONG Tag)
{
    (void)Tag;
    return ExAllocatePool(PoolType, NumberOfBytes);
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
