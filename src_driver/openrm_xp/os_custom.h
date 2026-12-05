/* XP-specific declarations included by OpenRM's generated g_os_nvoc.h.
 * Keep this file free of Unix nv_state_t and Linux kernel interfaces. */
#ifndef NVX_OPENRM_XP_OS_CUSTOM_H
#define NVX_OPENRM_XP_OS_CUSTOM_H

typedef void (*MINIPORT_CALLBACK)(void *);

NV_STATUS RmLogGpuCrash(OBJGPU *gpu);
NV_STATUS osPackageRegistry(OBJGPU *gpu, PACKED_REGISTRY_TABLE *table,
                            NvU32 *count);

#endif
