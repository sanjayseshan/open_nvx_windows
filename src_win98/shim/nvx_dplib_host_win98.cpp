/* Host allocation hooks for the upstream DisplayPort library on Win98. */
#include <nvtypes.h>
#include <stddef.h>
#include <dp_hostimp.h>

extern "C" void *nvx_rm_alloc(NvLength bytes);
extern "C" void nvx_rm_free(void *pointer);

extern "C" void *dpMalloc(NvLength bytes)
{
    return nvx_rm_alloc(bytes);
}

extern "C" void dpFree(void *pointer)
{
    nvx_rm_free(pointer);
}

extern "C" void dpTraceEvent(NV_DP_TRACING_EVENT,
                              NV_DP_TRACING_PRIORITY, NvU32, ...)
{
}

void operator delete(void *pointer, size_t) noexcept
{
    nvx_rm_free(pointer);
}

void operator delete[](void *pointer, size_t) noexcept
{
    nvx_rm_free(pointer);
}
