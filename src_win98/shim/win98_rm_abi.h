#ifndef NVX_WIN98_RM_ABI_H
#define NVX_WIN98_RM_ABI_H

#include <stdint.h>

typedef struct _NVX_WIN98_IMPORT_TABLE {
    uint32_t Size;
    void (*LogStr)(const char *s);
    void (*LogHex)(uint32_t v);
    void (__stdcall *DbgBreakPoint)(void);
    void *(__stdcall *IoGetCurrentProcess)(void);
    void (__stdcall *KeBugCheckEx)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    uint8_t (__stdcall *KeGetCurrentIrql)(void);
    void (__stdcall *KeStackAttachProcess)(void *, void *);
    void (__stdcall *KeUnstackDetachProcess)(void *);
    void (__fastcall *ObfDereferenceObject)(void *);
    void (__fastcall *ObfReferenceObject)(void *);
    void *(__stdcall *PsGetCurrentProcessId)(void);
    uint32_t (__stdcall *PsGetVersion)(void *, void *, void *, void *);
    void (__stdcall *NvxVmmBeginCriticalSection)(void);
    void (__stdcall *NvxVmmEndCriticalSection)(void);
    uint32_t (__stdcall *NvxVmmSetGlobalTimeout)(uint32_t, void *, void *);
    void (__stdcall *NvxVmmCancelGlobalTimeout)(uint32_t);
    void *NvxVmmDplibTimeoutCallback;
    /* VideoPort */
    void (__stdcall *VideoPortAcquireSpinLock)(void *, void *, void *);
    void *(__stdcall *VideoPortAllocatePool)(void *, uint32_t, uint32_t, uint32_t);
    void (__stdcall *VideoPortClearEvent)(void *, void *);
    uint32_t (__stdcall *VideoPortCreateEvent)(void *, uint32_t, void *, void **);
    uint32_t (__stdcall *VideoPortCreateSpinLock)(void *, void **);
    void (*VideoPortDebugPrint)(uint32_t, const char *, ...);
    uint32_t (__stdcall *VideoPortDeleteEvent)(void *, void *);
    uint32_t (__stdcall *VideoPortDeleteSpinLock)(void *, void *);
    void (__stdcall *VideoPortFreePool)(void *, void *);
    uint8_t (__stdcall *VideoPortGetCurrentIrql)(void);
    void *(__stdcall *VideoPortGetDmaAdapter)(void *, void *);
    uint32_t (__stdcall *VideoPortGetRegistryParameters)(void *, void *, uint8_t, void *, void *);
    uint32_t (__stdcall *VideoPortInitialize)(void *, void *, void *, void *);
    void *(__stdcall *VideoPortMapMemory)(void *, uint64_t, uint32_t *, uint8_t *, void *);
    void (__stdcall *VideoPortMoveMemory)(void *, void *, uint32_t);
    void (__stdcall *VideoPortPutDmaAdapter)(void *, void *);
    int64_t (__stdcall *VideoPortQueryPerformanceCounter)(void *, void *);
    void (__stdcall *VideoPortQuerySystemTime)(void *);
    uint8_t (__stdcall *VideoPortReadRegisterUchar)(void *);
    uint32_t (__stdcall *VideoPortReadRegisterUlong)(void *);
    void (__stdcall *VideoPortReleaseSpinLock)(void *, void *, uint8_t);
    uint32_t (__stdcall *VideoPortSetEvent)(void *, void *);
    uint32_t (__stdcall *VideoPortSetRegistryParameters)(void *, void *, void *, uint32_t);
    void (__stdcall *VideoPortStallExecution)(uint32_t);
    uint32_t (__stdcall *VideoPortUnmapMemory)(void *, void *, void *);
    uint32_t (__stdcall *VideoPortWaitForSingleObject)(void *, void *, void *);
    void (__stdcall *VideoPortWriteRegisterUchar)(void *, uint8_t);
    void (__stdcall *VideoPortWriteRegisterUlong)(void *, uint32_t);
    void (__stdcall *VideoPortZeroMemory)(void *, uint32_t);
    void *(__stdcall *VideoPortAllocateCommonBuffer)(void *, void *, uint32_t, void *, uint8_t, void *);
    void (__stdcall *VideoPortFreeCommonBuffer)(void *, void *, uint32_t, void *, void *, uint8_t);
    uint8_t (__stdcall *VideoPortQueueDpc)(void *, void *, void *);
    uint32_t (__stdcall *VideoPortGetAccessRanges)(void *, uint32_t, void *, uint32_t, void *, void *, void *, void *);
    uint32_t (__stdcall *VideoPortGetBusData)(void *, uint32_t, uint32_t, void *, uint32_t, uint32_t);
    uint32_t (__stdcall *VideoPortSetBusData)(void *, uint32_t, uint32_t, void *, uint32_t, uint32_t);
    uint32_t (__stdcall *VideoPortCreateSecondaryDisplay)(void *, void **, uint32_t);
    uint32_t (__stdcall *VideoPortEnumerateChildren)(void *, void *);
    void *(__stdcall *VideoPortGetDeviceBase)(void *, uint64_t, uint32_t, uint8_t);
    uint32_t (__stdcall *RtlRandomEx)(uint32_t *);
    void (__stdcall *KeFlushWriteBuffer)(void);
    void *NvxVmmGlobalTimeoutCallback;
    void *g_pNvxFirmwareStart;
    void *g_pNvxFirmwareEnd;
    /* MDL */
    void *(*NvxMdlAllocateRmBacking)(uint32_t, uint32_t, uint32_t, uint64_t *);
    void *(*NvxMdlAllocateRmDmaBacking)(uint32_t, uint32_t, uint64_t *);
    void (*NvxMdlFreeRmBacking)(void *);
    void (*NvxMdlFreeRmDmaBacking)(void *);
    void *(*NvxMdlMapRmBacking)(void *);
    void (*NvxMdlUnmapRmBacking)(void *, void *);
    void *(*NvxMdlMapUser)(void *);
    void (*NvxMdlUnmapUser)(void *, void *);
    void *(*NvxMdlAllocateGartBacking)(uint32_t, uint32_t, uint64_t *);
    void (*NvxMdlFreeGartBacking)(void *);
    void (*LogRingOnly)(const char *s);
    /* ucodes_ga10x.bin staging buffer (OpenRM 620 NV_FIRMWARE_TYPE_UCODES). */
    void *g_pNvxUcodesStart;
    void *g_pNvxUcodesEnd;
} NVX_WIN98_IMPORT_TABLE;

typedef struct _NVX_WIN98_RM_EXPORTS {
    uint32_t Size;
    uint32_t (__stdcall *DriverEntry)(void *DriverObject, void *RegistryPath);
    void (__stdcall *NvxOpenRmTimeoutCallback)(void *ctx);
    void (*NvxOpenRmGpuLockReleased)(void *devExt);
    int (*nvx_openrm_attach_gpu)(void *devExt);
    uint8_t (*NvxOpenRmPostAttach)(void *devExt);
    int (*NvxOpenRmSetPrimaryMode)(void *devExt, uint32_t width,
                                   uint32_t height, uint32_t bpp,
                                   uint32_t *framebufferPhysical);
    int (*NvxNativeSetSecondaryScanout)(void *devExt, uint32_t a, uint32_t b, uint32_t c, uint32_t d);
    int (*NvxOpenRmGetPrimaryScanoutCpuMapping)(void *devExt,
                                               uint32_t *mappingAddress);
    void (__stdcall *NvxDplibTimeoutCallback)(void *ctx);
} NVX_WIN98_RM_EXPORTS;

typedef uint32_t (__stdcall *PFN_NVX_RM_DLL_ENTRY)(
    const NVX_WIN98_IMPORT_TABLE *imp,
    NVX_WIN98_RM_EXPORTS *exp);

#endif
