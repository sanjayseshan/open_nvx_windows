/* Stable METHOD_BUFFERED envelope for the XP OpenRM RMAPI bridge. */
#ifndef NVX_OPENRM_RMAPI_ABI_H
#define NVX_OPENRM_RMAPI_ABI_H

#include <stdint.h>

#define NVX_OPENRM_RMAPI_IOCTL_FUNCTION 0x21Bu
#define NVX_OPENRM_RMAPI_ALLOC   1u
#define NVX_OPENRM_RMAPI_FREE    2u
#define NVX_OPENRM_RMAPI_CONTROL 3u
#define NVX_OPENRM_RMAPI_MAP_MEMORY 4u
#define NVX_OPENRM_RMAPI_UNMAP_MEMORY 5u
#define NVX_OPENRM_RMAPI_DUP_OBJECT 6u
#define NVX_OPENRM_RMAPI_SHARE 7u
#define NVX_OPENRM_RMAPI_ALLOC_WITH_ACCESS 8u
#define NVX_OPENRM_RMAPI_ALLOC_MEMORY 9u
#define NVX_OPENRM_RMAPI_MAP_MEMORY_DMA 10u
#define NVX_OPENRM_RMAPI_UNMAP_MEMORY_DMA 11u
#define NVX_OPENRM_RMAPI_BIND_CLIENT 12u
#define NVX_OPENRM_RMAPI_SHARE_SCANOUT 13u
#define NVX_OPENRM_RMAPI_PAYLOAD_BYTES 64u

/* MAP/UNMAP_MEMORY_DMA keep the OpenRM 535 NVOS46/NVOS47 wire layout. 620
 * added NVOS46.flags2/kindOverride and NVOS47.size; the miniport translates
 * so XP user mode (nvx_winsys.c) keeps one ABI across RM releases. */
typedef struct NVX_OPENRM_WIRE_NVOS46 {
    uint32_t hClient, hDevice, hDma, hMemory;
    uint64_t offset;
    uint64_t length;
    uint32_t flags, pad0;
    uint64_t dmaOffset;
    uint32_t status, pad1;
} NVX_OPENRM_WIRE_NVOS46;

typedef struct NVX_OPENRM_WIRE_NVOS47 {
    uint32_t hClient, hDevice, hDma, hMemory;
    uint32_t flags, pad0;
    uint64_t dmaOffset;
    uint32_t status, pad1;
} NVX_OPENRM_WIRE_NVOS47;

/* OpenRM's NV0080_CTRL_GPU_GET_CLASSLIST_V2 interface. Keep the wire
 * structure fixed-width so both XP user-mode architectures share the ABI. */
#define NVX_OPENRM_CTRL_GPU_GET_CLASSLIST_V2 0x000800292u
#define NVX_OPENRM_GPU_CLASSLIST_MAX_SIZE 160u
typedef struct NVX_OPENRM_GPU_CLASSLIST_V2 {
    uint32_t NumClasses;
    uint32_t ClassList[NVX_OPENRM_GPU_CLASSLIST_MAX_SIZE];
} NVX_OPENRM_GPU_CLASSLIST_V2;

typedef struct NVX_OPENRM_BIND_CLIENT {
    uint64_t ClientToken;
    uint32_t ClientHandle;
    uint32_t DeviceHandle;
    uint32_t SubdeviceHandle;
    uint32_t VaSpaceHandle;
} NVX_OPENRM_BIND_CLIENT;

/* Request/response for granting the current, bound process permission to
 * duplicate one RM-owned scanout allocation into its RM client. */
typedef struct NVX_OPENRM_SHARE_SCANOUT {
    uint64_t ClientToken;
    uint32_t Slot;
    uint32_t Reserved;
    uint32_t SourceClient;
    uint32_t SourceMemory;
    uint64_t Bytes;
} NVX_OPENRM_SHARE_SCANOUT;

typedef struct NVX_OPENRM_RMAPI_REQUEST {
    uint32_t Size;
    uint32_t Operation;
    uint32_t ApiBytes;
    uint32_t Reserved;
    uint8_t Api[NVX_OPENRM_RMAPI_PAYLOAD_BYTES];
} NVX_OPENRM_RMAPI_REQUEST;

#endif
