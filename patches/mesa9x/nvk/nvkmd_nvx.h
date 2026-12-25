/* NVX nvkmd backend (prototype): NVK on Windows 2000..7 through the NVX
 * escape transport + OpenRM RM-API passthrough instead of nouveau DRM.
 * SPDX-License-Identifier: MIT
 */
#ifndef NVKMD_NVX_H
#define NVKMD_NVX_H 1

#include "nvkmd/nvkmd.h"
#include "util/vma.h"
#include "util/simple_mtx.h"

/* The user-mode side of the NVX transport (nvx_winsys.c).  Opaque here so the
 * backend does not depend on the Windows headers. */
struct NVX_WINSYS_DEVICE;

/* ---- New miniport escapes NVX_ESCAPE_3D_NVK_EXEC/_WAIT (0x8020/0x8021) ----
 * Implemented in src_driver (untested on hardware); NvxWinsysNvkFenceGpuVa
 * below is still only proposed. Everything else the backend needs already exists as NvxWinsysOpenRm*().
 *
 * NvxWinsysNvkExec:  append GPFIFO entries {gpu_va, len, flags} to the
 *   client's channel, kick GPPUT through USERD, return a monotonically
 *   increasing fence value.  The kernel must only bounds-check the entry count
 *   and that the VAs lie inside the client's VA space (no relocation walk, no
 *   command validation: the GPU VA space is per-client, like nouveau EXEC).
 * NvxWinsysNvkWait:  wait until the channel's fence >= value (timeout in ms).
 * NvxWinsysNvkFenceGpuVa: GPU VA + CPU map of the per-channel 64-bit
 *   semaphore the kernel releases after every exec (so NVK can also emit
 *   SEM_RELEASE for timeline points itself).
 */
/* struct nvx_nvk_exec_entry, NvxWinsysNvkExec() and NvxWinsysNvkWait() are
 * declared in nvx_winsys.h (implemented in nvx_winsys.c). */
#include "../project/nvx_winsys.h"

struct nvkmd_nvx_pdev {
   struct nvkmd_pdev base;
   struct NVX_WINSYS_DEVICE *ws;
   const struct vk_sync_type *sync_types[2];
};
NVKMD_DECL_SUBCLASS(pdev, nvx);

struct nvkmd_nvx_dev {
   struct nvkmd_dev base;
   struct NVX_WINSYS_DEVICE *ws;
   uint32_t vaspace_handle;   /* NV50_MEMORY_VIRTUAL covering [va_start,va_end) */
   simple_mtx_t heap_mutex;
   struct util_vma_heap heap;
};
NVKMD_DECL_SUBCLASS(dev, nvx);

struct nvkmd_nvx_mem {
   struct nvkmd_mem base;
   uint32_t rm_handle;        /* NV01_MEMORY_{LOCAL_USER,SYSTEM} object */
   uint64_t cpu_addr;         /* RM linear mapping while mapped */
   struct nvkmd_nvx_mem *idle_prev, *idle_next; /* idle-mapping LRU (cpu_addr set, nvkmd map_cnt == 0) */
   bool idle;
   uint32_t active_maps;     /* nvkmd map calls not yet unmapped (client + internal) */
};
NVKMD_DECL_SUBCLASS(mem, nvx);

#define NVKMD_NVX_VA_MAX_BINDS 8
struct nvkmd_nvx_bind {
   uint64_t va_offset_B, range_B;
   uint32_t mem_handle;      /* 0 = slot free */
};
struct nvkmd_nvx_va {
   struct nvkmd_va base;
   uint32_t rm_virt;         /* own NV50_MEMORY_VIRTUAL (pte_kind != 0), else 0 = device heap */
   struct nvkmd_nvx_bind binds[NVKMD_NVX_VA_MAX_BINDS];
};
NVKMD_DECL_SUBCLASS(va, nvx);

struct nvkmd_nvx_ctx {
   struct nvkmd_ctx base;
   uint32_t channel;
   uint64_t last_fence;
};
NVKMD_DECL_SUBCLASS(ctx, nvx);

/* Entry point used instead of nvkmd_try_create_pdev_for_drm() on Windows. */
VkResult nvkmd_nvx_try_create_pdev(struct vk_object_base *log_obj,
                                   enum nvk_debug debug_flags,
                                   struct nvkmd_pdev **pdev_out);

#endif
