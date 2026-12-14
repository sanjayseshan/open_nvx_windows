/* Host allocation hooks for the upstream DisplayPort library on Win98. */
#include <nvtypes.h>
#include <stddef.h>
#include <dp_hostimp.h>

extern "C" void *nvx_rm_alloc(NvLength bytes);
extern "C" void nvx_rm_free(void *pointer);

/* dpMalloc/dpFree/dpTraceEvent come from upstream NVKMS (nvkms-core). */

void operator delete(void *pointer, size_t) noexcept
{
    nvx_rm_free(pointer);
}

void operator delete[](void *pointer, size_t) noexcept
{
    nvx_rm_free(pointer);
}
