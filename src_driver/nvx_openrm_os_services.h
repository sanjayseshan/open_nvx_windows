/* Fixed-width OS service ABI shared by OpenRM adapters and the miniport. */
#ifndef NVX_OPENRM_OS_SERVICES_H
#define NVX_OPENRM_OS_SERVICES_H

#include "nvtypes.h"

#define NVX_OPENRM_OS_ABI_VERSION 2U
typedef struct NVX_OPENRM_OS_SERVICES {
    NvU32 Size;
    NvU32 Version;
    NvU32 (*ReadPciConfig)(void *, NvU32, void *, NvU32);
    NvU32 (*WritePciConfig)(void *, NvU32, const void *, NvU32);
    void *(*GetMappedBar)(void *, NvU32, NvU32 *);
    void *(*MapPhysicalMemory)(void *, NvU64, NvU32, NvU32);
    NvBool (*UnmapPhysicalMemory)(void *, void *);
    void *(*AllocateNonPaged)(void *, NvU32, NvU32);
    void (*FreeNonPaged)(void *, void *);
    void *(*AllocateDma)(void *, void *, NvU32, NvU64 *, NvBool);
    void (*FreeDma)(void *, void *, NvU32, void *, NvU64, NvBool);
    void (*DelayMicroseconds)(NvU32);
    NvU64 (*ReadTimestamp)(void);
} NVX_OPENRM_OS_SERVICES;

#endif
