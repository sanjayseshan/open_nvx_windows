/* Per-adapter bridge to the upstream OpenRM init and teardown lifecycle.
 * Global RmInitRm/RmShutdownRm ownership belongs to the miniport driver. */
#include "miniport.h"
#include "nvx_gsp.h"

extern void nvx_dplib_shutdown(PNVX_DEVICE_EXTENSION owner);
extern BOOLEAN nvx_dplib_attach_begin(PNVX_DEVICE_EXTENSION owner,
    ULONG displayId, ULONG head, const NVX_DISPLAY_TIMING *timing);
extern void nvx_dplib_attach_end(PNVX_DEVICE_EXTENSION owner,
    ULONG displayId, BOOLEAN cancelled);
#include "nvx_mdl.h"
#include "nvx_openrm_os_services.h"

#include <nv.h>
#include <nv-priv.h>
#include <nv_ref.h>
#include <osapi.h>
#include <rmosxfac.h>
#include <gpu/gpu.h>
#include <gpu_mgr/gpu_mgr.h>
#include <gpu/gpu_arch.h>
#include <g_io_vaspace_nvoc.h>
#include <g_heap_nvoc.h>
#include <nv-firmware.h>
#include <kernel/rmapi/rmapi.h>
#include <kernel/rmapi/exports.h>
#include <kernel/core/locks.h>
#include <core/thread_state.h>
#include <g_eng_desc_nvoc.h>
#include <g_eng_state_nvoc.h>
#include <rs_access.h>
#include <class/cl0000.h>
#include <class/cl0080.h>
#include <class/cl2080.h>
#include <class/cl0073.h>
#include <class/cl0002.h>
#include <class/cl003e.h>
#include <class/cl0040.h>
#include <class/cl90f1.h>
#include <class/clc56f.h>
#include <class/cl0070.h>
#include <class/clc7b5.h>
#include <class/cl902d.h>
#include <class/clc797.h>
#include <ctrl/ctrla06f/ctrla06fgpfifo.h>
#include <ctrl/ctrl906f.h>

extern NV_STATUS osRefGpuAccessNeeded(OS_GPU_INFO *osGpuInfo);
extern void osUnrefGpuAccessNeeded(OS_GPU_INFO *osGpuInfo);
#include <class/clc373.h>
#include <class/clc573.h>
#include <class/clc673.h>
#include <class/clc57d.h>
#include <class/clc57e.h>
#include <class/clc570.h>
#include <class/clc67d.h>
#include <class/clc37d.h>
/* 620 dropped clc37a.h; the Volta cursor PIO has the C57A layout. */
#define NVC37A_CURSOR_IMM_CHANNEL_PIO 0x0000C37AU
#include <class/clc57a.h>
#include <class/clc67a.h>
#include <class/clc67e.h>
#include <class/clc670.h>
#include <class/clc770.h>
#include <ctrl/ctrl0002.h>
#include <ctrl/ctrl0073/ctrl0073specific.h>

extern NvBool nvx_openrm_control_state_init(void);
extern void nvx_openrm_control_state_destroy(void);
extern void *nvx_openrm_work_queue_create(PVOID owner);
extern void nvx_openrm_work_queue_destroy(PVOID owner, void *queue);
extern NvBool NV_API_CALL rm_isr(nvidia_stack_t *stack, nv_state_t *nv,
                                 NvU32 *needBottomHalf);
extern void NV_API_CALL rm_isr_bh(nvidia_stack_t *stack, nv_state_t *nv);
extern NvBool rmGpuLocksAreHeld(void);
extern NV_STATUS NV_API_CALL osSanityTestIsr(OBJGPU *pGpu);
extern void NV_API_CALL osDisableInterrupts(OBJGPU *pGpu, NvBool bIsr);
extern void NvxOpenRmGpuLockReleased(void);

#include "nvx_firmware_blobs.h"

/* GSP-RM firmware matching the upstream OpenRM release (620.85.02). Each chip
 * family needs two payloads: gsp_<fam>.bin (NV_FIRMWARE_TYPE_GSP) and
 * ucodes_<fam>.bin (NV_FIRMWARE_TYPE_UCODES). XP, NT4 and the WDDM KMD embed
 * all four; the Win98 VxD loads the GA10x pair from disk during Init_Complete
 * and publishes the buffers through the VxD import table; NT 3.1 reads the
 * payloads from System32 on first use. */
/* 620 RM_API Map/Unmap take NVOS46/NVOS47 parameter blocks (535 passed
 * the fields as arguments); keep the 535-style call sites. */
static NV_STATUS nvx_rmapi_map(RM_API *rmApi, NvHandle client, NvHandle device,
                               NvHandle memCtx, NvHandle memory, NvU64 offset,
                               NvU64 length, NvU32 flags, NvU64 *dmaOffset)
{
    NVOS46_PARAMETERS params;
    NV_STATUS status;

    portMemSet(&params, 0, sizeof(params));
    params.hClient = client;
    params.hDevice = device;
    params.hDma = memCtx;
    params.hMemory = memory;
    params.offset = offset;
    params.length = length;
    params.flags = flags;
    params.dmaOffset = dmaOffset ? *dmaOffset : 0;
    status = rmApi->Map(rmApi, &params);
    if (status == NV_OK && dmaOffset)
        *dmaOffset = params.dmaOffset;
    return status;
}

static NV_STATUS nvx_rmapi_unmap(RM_API *rmApi, NvHandle client,
                                 NvHandle device, NvHandle memCtx,
                                 NvHandle memory, NvU32 flags, NvU64 dmaOffset)
{
    NVOS47_PARAMETERS params;

    portMemSet(&params, 0, sizeof(params));
    params.hClient = client;
    params.hDevice = device;
    params.hDma = memCtx;
    params.hMemory = memory;
    params.flags = flags;
    params.dmaOffset = dmaOffset;
    return rmApi->Unmap(rmApi, &params);
}

enum {
    NVX_FW_GSP_GA10X = 0,
    NVX_FW_GSP_TU10X,
    NVX_FW_UCODES_GA10X,
    NVX_FW_UCODES_TU10X,
    NVX_FW_COUNT
};

#if defined(__VXDKERNEL__)
extern const unsigned char *g_pNvxFirmwareStart;
extern const unsigned char *g_pNvxFirmwareEnd;
extern const unsigned char *g_pNvxUcodesStart;
extern const unsigned char *g_pNvxUcodesEnd;
#elif !defined(NVX_FW_EXTERNAL)
extern const unsigned char _binary_dist_full_gsp_ga10x_bin_start[];
extern const unsigned char _binary_dist_full_gsp_ga10x_bin_end[];
extern const unsigned char _binary_dist_full_gsp_tu10x_bin_start[];
extern const unsigned char _binary_dist_full_gsp_tu10x_bin_end[];
extern const unsigned char _binary_dist_full_ucodes_ga10x_bin_start[];
extern const unsigned char _binary_dist_full_ucodes_ga10x_bin_end[];
extern const unsigned char _binary_dist_full_ucodes_tu10x_bin_start[];
extern const unsigned char _binary_dist_full_ucodes_tu10x_bin_end[];
#endif

#if defined(NVX_FW_EXTERNAL)
typedef struct _NVX_NT31_OBJECT_ATTRIBUTES {
    ULONG Length;
    HANDLE RootDirectory;
    struct _NVX_NT31_UNICODE_STRING *ObjectName;
    ULONG Attributes;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
} NVX_NT31_OBJECT_ATTRIBUTES;
typedef struct _NVX_NT31_UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} NVX_NT31_UNICODE_STRING;
typedef struct _NVX_NT31_IO_STATUS_BLOCK {
    union { LONG Status; PVOID Pointer; } u;
    ULONG_PTR Information;
} NVX_NT31_IO_STATUS_BLOCK;
extern LONG NTAPI ZwCreateFile(PHANDLE, ACCESS_MASK, NVX_NT31_OBJECT_ATTRIBUTES *,
    NVX_NT31_IO_STATUS_BLOCK *, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG,
    PVOID, ULONG);
extern LONG NTAPI ZwReadFile(HANDLE, HANDLE, PVOID, PVOID,
    NVX_NT31_IO_STATUS_BLOCK *, PVOID, ULONG, PLARGE_INTEGER, PULONG);
extern LONG NTAPI ZwClose(HANDLE);
extern PVOID NTAPI ExAllocatePool(ULONG, SIZE_T);
extern VOID NTAPI ExFreePool(PVOID);

static const NvU8 *g_Nt31Firmware[NVX_FW_COUNT];
static const NvU32 g_Nt31FirmwareSize[NVX_FW_COUNT] = {
    NVX_FW_GSP_GA10X_SIZE, NVX_FW_GSP_TU10X_SIZE,
    NVX_FW_UCODES_GA10X_SIZE, NVX_FW_UCODES_TU10X_SIZE
};

static const NvU8 *NvxNt31LoadFirmware(NvU32 index, NvU32 *size)
{
    /* 8.3 names: NT 3.1 Setup copies these into System32 (OEMSETUP.INF);
     * the NT 4.0 installer copies the same names. */
    static WCHAR gspGa10xPath[] = L"\\SystemRoot\\System32\\GSP_GA10X.BIN";
    static WCHAR gspTu10xPath[] = L"\\SystemRoot\\System32\\GSP_TU10X.BIN";
    static WCHAR ucGa10xPath[] = L"\\SystemRoot\\System32\\UC_GA10X.BIN";
    static WCHAR ucTu10xPath[] = L"\\SystemRoot\\System32\\UC_TU10X.BIN";
    static PWSTR const paths[NVX_FW_COUNT] = {
        gspGa10xPath, gspTu10xPath, ucGa10xPath, ucTu10xPath
    };
    static const USHORT pathBytes[NVX_FW_COUNT] = {
        sizeof(gspGa10xPath), sizeof(gspTu10xPath),
        sizeof(ucGa10xPath), sizeof(ucTu10xPath)
    };
    NVX_NT31_UNICODE_STRING name;
    NVX_NT31_OBJECT_ATTRIBUTES attributes;
    NVX_NT31_IO_STATUS_BLOCK io;
    LARGE_INTEGER offset;
    HANDLE file = NULL;
    PVOID buffer;
    LONG status;

    if (index >= NVX_FW_COUNT)
        return NULL;
    if (g_Nt31Firmware[index]) {
        *size = g_Nt31FirmwareSize[index];
        return g_Nt31Firmware[index];
    }

    name.Buffer = paths[index];
    name.Length = (USHORT)(pathBytes[index] - sizeof(WCHAR));
    name.MaximumLength = name.Length + sizeof(WCHAR);
    attributes.Length = sizeof(attributes);
    attributes.RootDirectory = NULL;
    attributes.ObjectName = &name;
#if defined(NVX_NT31)
    attributes.Attributes = 0x240; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
#else
    attributes.Attributes = 0x40; /* NT 4.0 has no OBJ_KERNEL_HANDLE */
#endif
    attributes.SecurityDescriptor = NULL;
    attributes.SecurityQualityOfService = NULL;
    status = ZwCreateFile(&file, 0x00100081UL, &attributes, &io, NULL,
        0x00000001UL, 0x00000001UL, 0x00000001UL, 0x00000060UL, NULL, 0);
    if (status < 0 || !file) {
        LogStr("NVX [FIRMWARE-CB]: NT31 external firmware open failed index=");
        LogHex(index); LogStr(" status=");
        LogHex((NvU32)status); LogStr("\n");
        return NULL;
    }
    buffer = ExAllocatePool(0, g_Nt31FirmwareSize[index]);
    if (!buffer) /* NonPagedPool is small on NT 4.0; RM copies at PASSIVE. */
        buffer = ExAllocatePool(1, g_Nt31FirmwareSize[index]);
    if (!buffer) {
        (void)ZwClose(file);
        LogStr("NVX [FIRMWARE-CB]: NT31 firmware buffer allocation failed.\n");
        return NULL;
    }
    offset.QuadPart = 0;
    status = ZwReadFile(file, NULL, NULL, NULL, &io, buffer,
        g_Nt31FirmwareSize[index], &offset, NULL);
    (void)ZwClose(file);
    if (status < 0 || io.Information != g_Nt31FirmwareSize[index]) {
        ExFreePool(buffer);
        LogStr("NVX [FIRMWARE-CB]: NT31 firmware file read failed status=");
        LogHex((NvU32)status); LogStr(" bytes="); LogHex(io.Information);
        LogStr("\n");
        return NULL;
    }
    g_Nt31Firmware[index] = (const NvU8 *)buffer;
    *size = g_Nt31FirmwareSize[index];
    LogStr("NVX [FIRMWARE-CB]: loaded external NT31 firmware index=");
    LogHex(index); LogStr(" bytes=");
    LogHex(*size); LogStr("\n");
    return g_Nt31Firmware[index];
}
#endif

/* Upstream nv_firmware_for_chip_family(): the TU10x payloads serve
 * TU10x/TU11x/GA100; the GA10x payloads serve every later family. */
static int nvx_firmware_index(nv_firmware_type_t type,
                              nv_firmware_chip_family_t family)
{
    NvBool ga10x;

    switch (family) {
    case NV_FIRMWARE_CHIP_FAMILY_TU10X:
    case NV_FIRMWARE_CHIP_FAMILY_TU11X:
    case NV_FIRMWARE_CHIP_FAMILY_GA100:
        ga10x = NV_FALSE;
        break;
    case NV_FIRMWARE_CHIP_FAMILY_GA10X:
    case NV_FIRMWARE_CHIP_FAMILY_AD10X:
    case NV_FIRMWARE_CHIP_FAMILY_GH100:
    case NV_FIRMWARE_CHIP_FAMILY_GB10X:
    case NV_FIRMWARE_CHIP_FAMILY_GB20X:
    case NV_FIRMWARE_CHIP_FAMILY_GB10Y:
    case NV_FIRMWARE_CHIP_FAMILY_GB20Y:
    case NV_FIRMWARE_CHIP_FAMILY_GR10X:
        ga10x = NV_TRUE;
        break;
    default:
        return -1;
    }
    if (type == NV_FIRMWARE_TYPE_GSP)
        return ga10x ? NVX_FW_GSP_GA10X : NVX_FW_GSP_TU10X;
    if (type == NV_FIRMWARE_TYPE_UCODES)
        return ga10x ? NVX_FW_UCODES_GA10X : NVX_FW_UCODES_TU10X;
    /* No log ELF is shipped. Firmware logging is optional in OpenRM. */
    return -1;
}

const void *NV_API_CALL nv_get_firmware(nv_state_t *nv,
                                        nv_firmware_type_t type,
                                        nv_firmware_chip_family_t family,
                                        const void **firmware,
                                        NvU32 *firmware_size)
{
    const unsigned char *start = NULL;
    const unsigned char *end = NULL;
    int index;

    (void)nv;
    if (!firmware || !firmware_size)
        return NULL;
    *firmware = NULL;
    *firmware_size = 0;

    LogStr("NVX [FIRMWARE-CB]: type=");LogHex(type);
    LogStr(" family=");LogHex(family);
    LogStr("\n");

    index = nvx_firmware_index(type, family);
    if (index < 0) {
        if (type != NV_FIRMWARE_TYPE_GSP_LOG)
            LogStr("NVX [FIRMWARE-CB]: unsupported firmware type/family.\n");
        return NULL;
    }

#if defined(NVX_FW_EXTERNAL)
    {
        NvU32 externalSize = 0;
        start = NvxNt31LoadFirmware((NvU32)index, &externalSize);
        if (!start)
            return NULL;
        end = start + externalSize;
    }
#elif defined(__VXDKERNEL__)
    /* The Win98 package carries only the GA10x pair (single-GPU RTX 30xx). */
    if (index == NVX_FW_GSP_GA10X) {
        start = g_pNvxFirmwareStart;
        end = g_pNvxFirmwareEnd;
    } else if (index == NVX_FW_UCODES_GA10X) {
        start = g_pNvxUcodesStart;
        end = g_pNvxUcodesEnd;
    }
    LogStr("NVX [FIRMWARE-CB]: start=");LogHex((NvU64)(NvUPtr)start);
    LogStr(" end=");LogHex((NvU64)(NvUPtr)end);LogStr("\n");
#else
    switch (index) {
    case NVX_FW_GSP_GA10X:
        start = _binary_dist_full_gsp_ga10x_bin_start;
        end = _binary_dist_full_gsp_ga10x_bin_end;
        break;
    case NVX_FW_GSP_TU10X:
        start = _binary_dist_full_gsp_tu10x_bin_start;
        end = _binary_dist_full_gsp_tu10x_bin_end;
        break;
    case NVX_FW_UCODES_GA10X:
        start = _binary_dist_full_ucodes_ga10x_bin_start;
        end = _binary_dist_full_ucodes_ga10x_bin_end;
        break;
    default:
        start = _binary_dist_full_ucodes_tu10x_bin_start;
        end = _binary_dist_full_ucodes_tu10x_bin_end;
        break;
    }
#endif

    if (!start || end <= start || (NvU64)(end - start) > 0xffffffffULL) {
        LogStr("NVX [FIRMWARE-CB]: invalid payload bounds.\n");
        return NULL;
    }
    LogStr("NVX [FIRMWARE-CB]: selected bytes=");
    LogHex((NvU64)(end - start));LogStr("\n");
    *firmware = start;
    *firmware_size = (NvU32)(end - start);
    /* The stable embedded image address is its own release handle. */
    return start;
}

void NV_API_CALL nv_put_firmware(const void *firmware_handle)
{
#if defined(NVX_FW_EXTERNAL)
    /* File-backed payloads are only needed until RM releases them. */
    NvU32 i;

    for (i = 0; i < NVX_FW_COUNT; ++i) {
        if (firmware_handle && firmware_handle == g_Nt31Firmware[i]) {
            ExFreePool((PVOID)g_Nt31Firmware[i]);
            g_Nt31Firmware[i] = NULL;
        }
    }
#else
    /* Embedded firmware remains resident for the lifetime of the driver. */
    (void)firmware_handle;
#endif
}

#define NVX_OPENRM_LIFECYCLE_TAG 0x4c52584eUL
#define NVX_OPENRM_MAX_EVO_WINDOWS 32U
#define NVX_OPENRM_MAX_EVO_CHANNELS (1U + 2U * NVX_OPENRM_MAX_EVO_WINDOWS)
#define NVX_OPENRM_SCANOUT_SLOTS 2U

typedef struct {
    NvHandle Channel;
    NvHandle PushMemory;
    NvHandle PushContext;
    NvHandle NotifierMemory;
    NvHandle NotifierContext;
    NvU32 ClassId;
    NvU32 Instance;
    NvU32 PutBytes;
    void *PushCpu;
    void *NotifierCpu;
    void *ControlCpu;
    NvBool NotifierBound;
} NVX_OPENRM_EVO_CHANNEL;

typedef struct {
    NvHandle Memory;
    NvHandle Context;
    NvU64 Offset;
    NvU64 Size;
    PVOID CpuMapped;
} NVX_OPENRM_SCANOUT;

typedef struct _NVX_OPENRM_LIFECYCLE_STATE {
    nv_state_t *Nv;
    RM_API *RmApi;
    NvHandle RmClient;
    NvHandle RmDevice;
    NvHandle RmSubdevice;
    NvHandle RmDisplay;
    NvHandle RmDispApi;
    NvU32 RmDispApiClass;
    NvBool RmClientAllocated;
    NvBool GlobalRmAcquired;
    NvBool PrivateStateInitialized;
    NvBool AdapterInitialized;
    void *WorkQueue;
    NvHandle NextDisplayObject;
    NvHandle VramVirtualHandle;
    NvU32 EvoChannelCount;
    NvU32 EvoWindowCount;
    NvU32 EvoHeadMask;
    NVX_OPENRM_SCANOUT Scanout[NVX_OPENRM_SCANOUT_SLOTS];
    /* WDDM video-memory segment: one contiguous PRIMARY vidmem allocation under
     * the OpenRM client, mapped into the GSP graphics VA space so the copy
     * engine can present into it, and shared to NVKMS for flips. */
    NVX_OPENRM_SCANOUT Segment;
    NvU64 SegmentGpuVa;
    /* Direct-EVO hardware cursor (no NVKMS): one RM cursor surface + ctx-DMA
     * shared by the heads, and one PIO immediate channel per head. */
    NvU32 CursorRmClient;
    NvHandle CursorMemory;
    NvHandle CursorContext;
    PVOID CursorCpu;
    NvU32 CursorBoundsMask;
    NvHandle CursorPio[4];
    volatile NvU32 *CursorPioCtl[4];
    volatile LONG EvoSubmitLock[NVX_OPENRM_MAX_EVO_CHANNELS];
    volatile LONG DeferredTopHalfPending;
    volatile LONG DeferredBottomHalfPending;
    NVX_OPENRM_EVO_CHANNEL Evo[NVX_OPENRM_MAX_EVO_CHANNELS];
} NVX_OPENRM_LIFECYCLE_STATE;

/* NVKMS is a client of the already initialized OpenRM instance. Keep the
 * lifecycle internals private while exposing only the external RM API and the
 * RM-assigned GPU device instance needed by upstream NVKMS. */
void *nvx_openrm_get_rmapi(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;

    if (!owner || !owner->OpenRmLifecycleState)
        return NULL;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    return state->AdapterInitialized ? state->RmApi : NULL;
}

NvU32 nvx_openrm_get_gpu_device_instance(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    OBJGPU *gpu;

    if (!owner || !owner->OpenRmLifecycleState)
        return NV0000_CTRL_GPU_INVALID_ID;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->AdapterInitialized || !state->Nv)
        return NV0000_CTRL_GPU_INVALID_ID;
    gpu = NV_GET_NV_PRIV_PGPU(state->Nv);
    return gpu ? gpuGetDeviceInstance(gpu) : NV0000_CTRL_GPU_INVALID_ID;
}

/* NVKMS's Unix GC6 blocker control is not exposed by OpenRM's RM control
 * dispatcher on XP. Preserve its OS contract by calling the same OpenRM
 * dynamic-power hooks used by that control. The XP dynamic-power shim keeps
 * the adapter in use and intentionally performs no Linux runtime-PM work. */
NV_STATUS nvx_openrm_set_gc6_blocked(PNVX_DEVICE_EXTENSION owner,
                                     NvBool blocked)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    OBJGPU *gpu;

    if (!owner || !owner->OpenRmLifecycleState)
        return NV_ERR_INVALID_STATE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->AdapterInitialized || !state->Nv)
        return NV_ERR_INVALID_STATE;
    gpu = NV_GET_NV_PRIV_PGPU(state->Nv);
    if (!gpu || !gpu->pOsGpuInfo)
        return NV_ERR_INVALID_STATE;

    if (blocked)
        return osRefGpuAccessNeeded(gpu->pOsGpuInfo);
    osUnrefGpuAccessNeeded(gpu->pOsGpuInfo);
    return NV_OK;
}

NvU32 nvx_openrm_get_gpu_id(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    if (!owner || !owner->OpenRmLifecycleState)
        return NV0000_CTRL_GPU_INVALID_ID;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->AdapterInitialized || !state->Nv)
        return NV0000_CTRL_GPU_INVALID_ID;
    return state->Nv->gpu_id;
}

/* Match nvkms-hal's class-family pairing, but derive availability from the
 * class list returned for this RM device rather than from a PCI ID or chip
 * name. Ada uses the C77 core with the C67 window channel. */
static NvBool nvx_openrm_select_display_classes(
    PNVX_DEVICE_EXTENSION owner, NVX_OPENRM_LIFECYCLE_STATE *state)
{
    static const struct {
        NvU32 core;
        NvU32 window;
        NvU32 windowImm;
        NvU32 displayApi;
    } candidates[] = {
        { NVC77D_CORE_CHANNEL_DMA, NVC67E_WINDOW_CHANNEL_DMA,
          NVC67B_WINDOW_IMM_CHANNEL_DMA, NVC770_DISPLAY },
        { NVC67D_CORE_CHANNEL_DMA, NVC67E_WINDOW_CHANNEL_DMA,
          NVC67B_WINDOW_IMM_CHANNEL_DMA, NVC670_DISPLAY },
        { NVC57D_CORE_CHANNEL_DMA, NVC57E_WINDOW_CHANNEL_DMA,
          NVC57B_WINDOW_IMM_CHANNEL_DMA, NVC570_DISPLAY },
        { NVC37D_CORE_CHANNEL_DMA, NVC37E_WINDOW_CHANNEL_DMA,
          NVC37B_WINDOW_IMM_CHANNEL_DMA, 0 },
    };
    NV0080_CTRL_GPU_GET_CLASSLIST_V2_PARAMS params;
    NvU32 i, j;

    if (!owner || !state || !state->RmApi || !state->RmApi->Control ||
        !state->RmDevice)
        return NV_FALSE;

    VideoPortZeroMemory(&params, sizeof(params));
    if (state->RmApi->Control(state->RmApi, state->RmClient,
            state->RmDevice, NV0080_CTRL_CMD_GPU_GET_CLASSLIST_V2,
            &params, sizeof(params)) != NV_OK ||
        !params.numClasses ||
        params.numClasses > NV0080_CTRL_GPU_CLASSLIST_MAX_SIZE)
        return NV_FALSE;

    for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
        NvBool coreFound = NV_FALSE;
        NvBool windowFound = NV_FALSE;
        NvBool immFound = NV_FALSE;
        NvBool displayFound = candidates[i].displayApi == 0;

        for (j = 0; j < params.numClasses; ++j) {
            NvU32 classId = params.classList[j];
            if (classId == candidates[i].core) coreFound = NV_TRUE;
            if (classId == candidates[i].window) windowFound = NV_TRUE;
            if (classId == candidates[i].windowImm) immFound = NV_TRUE;
            if (classId == candidates[i].displayApi) displayFound = NV_TRUE;
        }
        if (coreFound && windowFound && immFound && displayFound) {
            owner->OpenRmDisplayCoreClass = candidates[i].core;
            owner->OpenRmDisplayWindowClass = candidates[i].window;
            owner->OpenRmDisplayWindowImmClass = candidates[i].windowImm;
            state->RmDispApiClass = candidates[i].displayApi;
            return NV_TRUE;
        }
    }

    return NV_FALSE;
}

static NvHandle nvx_openrm_next_display_handle(
    NVX_OPENRM_LIFECYCLE_STATE *state);

/* Match the upstream Unix RMAPI object tree used by nvidia-modeset: a root
 * client owns one device, subdevice, and display-common object. The RM API
 * external-kernel interface supplies RM locking/TLS around each operation. */
static NvBool nvx_openrm_create_rmapi_objects(
    PNVX_DEVICE_EXTENSION owner, NVX_OPENRM_LIFECYCLE_STATE *state,
    OBJGPU *gpu)
{
    NV0080_ALLOC_PARAMETERS deviceParams;
    NV2080_ALLOC_PARAMETERS subdeviceParams;
    NV_STATUS rmStatus;

    state->RmApi = rmapiGetInterface(RMAPI_EXTERNAL_KERNEL);
    LogStr("NVX [OPENRM-API]: external-kernel interface lookup completed.\n");
    if (!state->RmApi || !state->RmApi->AllocWithHandle ||
        !state->RmApi->Alloc || !state->RmApi->Control ||
        !state->RmApi->Free) {
        LogStr("NVX [OPENRM-API]: required RMAPI entrypoint unavailable.\n");
        return NV_FALSE;
    }

    rmStatus = state->RmApi->AllocWithHandle(state->RmApi, NV01_NULL_OBJECT,
            NV01_NULL_OBJECT, NV01_NULL_OBJECT, NV01_ROOT,
            &state->RmClient, sizeof(state->RmClient));
    LogStr("NVX [OPENRM-API]: root client allocation status=");
    LogHex(rmStatus);
    LogStr(" handle=");LogHex(state->RmClient);LogStr("\n");
    if (rmStatus != NV_OK || !state->RmClient)
        return NV_FALSE;
    state->RmClientAllocated = NV_TRUE;
    state->NextDisplayObject = 0xE2000000U;

    VideoPortZeroMemory(&deviceParams, sizeof(deviceParams));
    deviceParams.deviceId = gpuGetDeviceInstance(gpu);
    deviceParams.hClientShare = state->RmClient;
    /* 620: client GPU VA page tables must come from PMA; the 60 MB RM internal heap cannot back NVK's large VAS */
    deviceParams.flags |= NV_DEVICE_ALLOCATION_FLAGS_VASPACE_PTABLE_PMA_MANAGED;
    rmStatus = state->RmApi->Alloc(state->RmApi, state->RmClient,
            state->RmClient, &state->RmDevice, NV01_DEVICE_0,
            &deviceParams, sizeof(deviceParams));
    LogStr("NVX [OPENRM-API]: device allocation status=");
    LogHex(rmStatus);
    LogStr(" handle=");LogHex(state->RmDevice);LogStr("\n");
    if (rmStatus != NV_OK || !state->RmDevice)
        return NV_FALSE;

    VideoPortZeroMemory(&subdeviceParams, sizeof(subdeviceParams));
    subdeviceParams.subDeviceId = gpumgrGetSubDeviceInstanceFromGpu(gpu);
    rmStatus = state->RmApi->Alloc(state->RmApi, state->RmClient,
            state->RmDevice, &state->RmSubdevice, NV20_SUBDEVICE_0,
            &subdeviceParams, sizeof(subdeviceParams));
    LogStr("NVX [OPENRM-API]: subdevice allocation status=");
    LogHex(rmStatus);
    LogStr(" handle=");LogHex(state->RmSubdevice);LogStr("\n");
    if (rmStatus != NV_OK || !state->RmSubdevice)
        return NV_FALSE;

    /* Upstream explicitly treats display-common allocation failure as a
     * displayless GPU configuration, so keep adapter initialization alive. */
    rmStatus = state->RmApi->Alloc(state->RmApi, state->RmClient,
            state->RmDevice, &state->RmDisplay, NV04_DISPLAY_COMMON,
            NULL, 0);
    LogStr("NVX [OPENRM-API]: display-common allocation status=");
    LogHex(rmStatus);LogStr(" handle=");LogHex(state->RmDisplay);LogStr("\n");
    if (rmStatus != NV_OK)
        state->RmDisplay = NV01_NULL_OBJECT;

    if (!nvx_openrm_select_display_classes(owner, state)) {
        LogStr("NVX [OPENRM]: RM class list has no supported EVO core/window pair.\n");
    } else {
        LogStr("NVX [OPENRM]: RM selected EVO classes core=");
        LogHex(owner->OpenRmDisplayCoreClass);
        LogStr(" window=");LogHex(owner->OpenRmDisplayWindowClass);
        LogStr(" immediate=");LogHex(owner->OpenRmDisplayWindowImmClass);
        LogStr("\n");
        if (state->RmDispApiClass) {
            NvHandle dispApi = nvx_openrm_next_display_handle(state);
            rmStatus = state->RmApi->AllocWithHandle(state->RmApi,
                state->RmClient, state->RmDevice, dispApi,
                state->RmDispApiClass, NULL, 0);
            LogStr("NVX [OPENRM-API]: generation display API allocation status=");
            LogHex(rmStatus);LogStr(" class=");LogHex(state->RmDispApiClass);
            LogStr(" handle=");LogHex(dispApi);LogStr("\n");
            if (rmStatus == NV_OK)
                state->RmDispApi = dispApi;
        }
    }

    owner->GspClientHandle = state->RmClient;
    owner->GspDeviceHandle = state->RmDevice;
    owner->GspSubdeviceHandle = state->RmSubdevice;
    owner->GspDisplayHandle = state->RmDisplay;
    /* NVKMS's EVO DP adapter sends 5070 flush controls to the generation
       display API object; expose that RM-owned handle to the XP shim. */
    owner->NativeDisplayHandle = state->RmDispApi;
    LogStr("NVX [OPENRM]: kernel RMAPI client/device/subdevice ready; display=");
    LogHex(state->RmDisplay);
    LogStr("\n");
    {
        static const NvU32 gpfifoClasses[] = { 0xC56FU, 0xC46FU };
        static const NvU32 copyClasses[]   = { 0xC7B5U, 0xC6B5U, 0xC5B5U };
        static const NvU32 grClasses[]     = { 0xC997U, 0xC797U, 0xC697U, 0xC597U };
        static const NvU32 computeClasses[] = { 0xC9C0U, 0xC7C0U, 0xC6C0U, 0xC5C0U };
        NvHandle vaspace = nvx_openrm_next_display_handle(state);
        NvHandle gpfifoMem = nvx_openrm_next_display_handle(state);
        NvHandle userdMem = nvx_openrm_next_display_handle(state);
        NvHandle channel = nvx_openrm_next_display_handle(state);
        NvHandle copyObj = nvx_openrm_next_display_handle(state);
        NvHandle twodObj = nvx_openrm_next_display_handle(state);
        NvHandle m2mfObj = nvx_openrm_next_display_handle(state);
        NvHandle grObj = nvx_openrm_next_display_handle(state);
        NvHandle computeObj = nvx_openrm_next_display_handle(state);
        NV_VASPACE_ALLOCATION_PARAMETERS vaParams;
        NV_MEMORY_ALLOCATION_PARAMS memParams;
        NV_CHANNEL_ALLOC_PARAMS chParams;
        NVA06F_CTRL_GPFIFO_SCHEDULE_PARAMS schedParams;
        NV_STATUS rmSt;
        NvU32 idx;
        const char *accelStage = "VASPACE allocation";

        VideoPortZeroMemory(&vaParams, sizeof(vaParams));
#if defined(NVX_OPENRM_OS_WIN98)
        /* Win98's BAR-backed RM page-table pool is tight during boot. Let
           upstream OpenRM fall back to system-memory page tables instead
           of failing VASpace creation when only the local pool is full. */
        vaParams.flags |= NV_VASPACE_ALLOCATION_FLAGS_RETRY_PTE_ALLOC_IN_SYS;
        LogStr("NVX [OPENRM-ACCEL]: Win98 VASpace enables system-memory PTE retry.\n");
#endif
        rmSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
            state->RmDevice, vaspace, FERMI_VASPACE_A, &vaParams, sizeof(vaParams));
        LogStr("NVX [OPENRM-ACCEL]: vaspace status="); LogHex(rmSt); LogStr("\n");
        if (rmSt == NV_OK) {
            accelStage = "GPFIFO memory allocation";
            VideoPortZeroMemory(&memParams, sizeof(memParams));
            memParams.owner = HEAP_OWNER_RM_KERNEL_CLIENT;
            memParams.type = NVOS32_TYPE_IMAGE;
            memParams.size = 0x10000U;
            memParams.attr = DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
                             DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS) |
                             DRF_DEF(OS32, _ATTR, _COHERENCY, _UNCACHED);
            rmSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                state->RmDevice, gpfifoMem, NV01_MEMORY_LOCAL_USER,
                &memParams, sizeof(memParams));
            LogStr("NVX [OPENRM-ACCEL]: GPFIFO memory status="); LogHex(rmSt); LogStr("\n");
        }
        if (rmSt == NV_OK) {
            accelStage = "USERD memory allocation";
            VideoPortZeroMemory(&memParams, sizeof(memParams));
            memParams.owner = HEAP_OWNER_RM_KERNEL_CLIENT;
            memParams.type = NVOS32_TYPE_IMAGE;
            memParams.size = 0x1000U;
            memParams.attr = DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
                             DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS) |
                             DRF_DEF(OS32, _ATTR, _COHERENCY, _UNCACHED);
            rmSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                state->RmDevice, userdMem, NV01_MEMORY_LOCAL_USER,
                &memParams, sizeof(memParams));
            LogStr("NVX [OPENRM-ACCEL]: USERD memory status="); LogHex(rmSt); LogStr("\n");
        }
        if (rmSt == NV_OK) {
            accelStage = "GPFIFO virtual allocation/map";
            NvU64 gpFifoGpuVa = 0;
            NvHandle vaMem = nvx_openrm_next_display_handle(state);
            NV_MEMORY_VIRTUAL_ALLOCATION_PARAMS virtParams = {0};
            NVOS46_PARAMETERS mapDma = {0};
            virtParams.hVASpace = vaspace;
            rmSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                state->RmDevice, vaMem, NV01_MEMORY_VIRTUAL,
                &virtParams, sizeof(virtParams));
            LogStr("NVX [OPENRM-ACCEL]: GPFIFO VA status="); LogHex(rmSt); LogStr("\n");
            if (rmSt == NV_OK) {
                rmSt = nvx_rmapi_map(state->RmApi, state->RmClient,
                    state->RmDevice, vaMem, gpfifoMem, 0, 0x10000U, 0,
                    &gpFifoGpuVa);
                LogStr("NVX [OPENRM-ACCEL]: gpfifo Map status=");
                LogHex(rmSt);
                LogStr(" dmaOffset=");
                LogHex(gpFifoGpuVa);
                LogStr("\n");
                if (rmSt != NV_OK) {
                    gpFifoGpuVa = 0;
                }
            }
            rmSt = NV_ERR_NOT_SUPPORTED;
            accelStage = "graphics channel allocation";
            for (idx = 0; idx < sizeof(gpfifoClasses)/sizeof(gpfifoClasses[0]); ++idx) {
                VideoPortZeroMemory(&chParams, sizeof(chParams));
                chParams.hVASpace = vaspace;
                chParams.hObjectBuffer = gpfifoMem;
                chParams.gpFifoOffset = gpFifoGpuVa;
                chParams.gpFifoEntries = 512;
                chParams.hUserdMemory[0] = userdMem;
                chParams.userdOffset[0] = 0;
                chParams.engineType = NV2080_ENGINE_TYPE_GRAPHICS;
                rmSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                    state->RmDevice, channel, gpfifoClasses[idx], &chParams, sizeof(chParams));
                LogStr("NVX [OPENRM-ACCEL]: channel class="); LogHex(gpfifoClasses[idx]);
                LogStr(" status="); LogHex(rmSt); LogStr("\n");
                if (rmSt == NV_OK) break;
            }
        }
        if (rmSt == NV_OK) {
            accelStage = "copy object allocation";
            rmSt = NV_ERR_NOT_SUPPORTED;
            for (idx = 0; idx < sizeof(copyClasses)/sizeof(copyClasses[0]); ++idx) {
                rmSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                    channel, copyObj, copyClasses[idx], NULL, 0);
                if (rmSt == NV_OK) {
                    NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS ceIdParams = {0};
                    ceIdParams.hObject = copyObj;
                    if (state->RmApi->Control(state->RmApi, state->RmClient, channel,
                            NV906F_CTRL_GET_CLASS_ENGINEID, &ceIdParams, sizeof(ceIdParams)) == NV_OK)
                        owner->GspGraphicsCopyClassEngineId = ceIdParams.classEngineID;
                    LogStr("NVX [OPENRM-ACCEL]: copy class="); LogHex(copyClasses[idx]);
                    LogStr(" ceId="); LogHex(owner->GspGraphicsCopyClassEngineId); LogStr("\n");
                    break;
                }
            }
        }
        if (rmSt == NV_OK) {
            accelStage = "2D object allocation";
            rmSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                channel, twodObj, FERMI_TWOD_A, NULL, 0);
            if (rmSt == NV_OK) {
                NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS ceIdParams = {0};
                ceIdParams.hObject = twodObj;
                if (state->RmApi->Control(state->RmApi, state->RmClient, channel,
                        NV906F_CTRL_GET_CLASS_ENGINEID, &ceIdParams, sizeof(ceIdParams)) == NV_OK)
                    owner->GspGraphics2dClassEngineId = ceIdParams.classEngineID;
            }
            LogStr("NVX [OPENRM-ACCEL]: twod st="); LogHex(rmSt);
            LogStr(" ceId="); LogHex(owner->GspGraphics2dClassEngineId); LogStr("\n");
        }
        if (rmSt == NV_OK) {
            accelStage = "M2MF object allocation";
            NV_STATUS m2mfSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                channel, m2mfObj, 0xA140U, NULL, 0);
            if (m2mfSt == NV_OK) {
                NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS ceIdParams = {0};
                owner->GspGraphicsM2mfObjectHandle = m2mfObj;
                ceIdParams.hObject = m2mfObj;
                if (state->RmApi->Control(state->RmApi, state->RmClient, channel,
                        NV906F_CTRL_GET_CLASS_ENGINEID, &ceIdParams, sizeof(ceIdParams)) == NV_OK)
                    owner->GspGraphicsM2mfClassEngineId = ceIdParams.classEngineID;
            }
            LogStr("NVX [OPENRM-ACCEL]: m2mf st="); LogHex(m2mfSt);
            LogStr(" ceId="); LogHex(owner->GspGraphicsM2mfClassEngineId); LogStr("\n");
        }
        if (rmSt == NV_OK) {
            accelStage = "GR object allocation";
            for (idx = 0; idx < sizeof(grClasses)/sizeof(grClasses[0]); ++idx) {
                if (state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                    channel, grObj, grClasses[idx], NULL, 0) == NV_OK) {
                    NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS ceIdParams = {0};
                    owner->GspGraphicsClassId = grClasses[idx];
                    ceIdParams.hObject = grObj;
                    if (state->RmApi->Control(state->RmApi, state->RmClient, channel,
                            NV906F_CTRL_GET_CLASS_ENGINEID, &ceIdParams, sizeof(ceIdParams)) == NV_OK)
                        owner->GspGraphicsObjectClassEngineId = ceIdParams.classEngineID;
                    LogStr("NVX [OPENRM-ACCEL]: gr class="); LogHex(grClasses[idx]);
                    LogStr(" ceId="); LogHex(owner->GspGraphicsObjectClassEngineId); LogStr("\n");
                    break;
                }
            }
            for (idx = 0; idx < sizeof(computeClasses)/sizeof(computeClasses[0]); ++idx) {
                if (state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                    channel, computeObj, computeClasses[idx], NULL, 0) == NV_OK) {
                    NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS ceIdParams = {0};
                    ceIdParams.hObject = computeObj;
                    if (state->RmApi->Control(state->RmApi, state->RmClient, channel,
                            NV906F_CTRL_GET_CLASS_ENGINEID, &ceIdParams, sizeof(ceIdParams)) == NV_OK)
                        owner->GspGraphicsComputeClassEngineId = ceIdParams.classEngineID;
                    LogStr("NVX [OPENRM-ACCEL]: compute class="); LogHex(computeClasses[idx]);
                    LogStr(" ceId="); LogHex(owner->GspGraphicsComputeClassEngineId); LogStr("\n");
                    break;
                }
            }
        }
        if (rmSt == NV_OK) {
            accelStage = "bind/schedule";
            NVA06F_CTRL_BIND_PARAMS bindParams = {0};
            NV_STATUS bindSt;
            bindParams.engineType = NV2080_ENGINE_TYPE_GRAPHICS;
            bindSt = state->RmApi->Control(state->RmApi, state->RmClient,
                channel, NVA06F_CTRL_CMD_BIND, &bindParams, sizeof(bindParams));
            LogStr("NVX [OPENRM-ACCEL]: bind st="); LogHex(bindSt); LogStr("\n");
            VideoPortZeroMemory(&schedParams, sizeof(schedParams));
            schedParams.bEnable = NV_TRUE;
            rmSt = state->RmApi->Control(state->RmApi, state->RmClient,
                channel, NVA06F_CTRL_CMD_GPFIFO_SCHEDULE, &schedParams, sizeof(schedParams));
        }
        if (rmSt == NV_OK) {
            accelStage = "CPU mapping / USERMODE object";
            PVOID gpFifoCpu = NULL, userdCpu = NULL, usermodeCpu = NULL;
            NvHandle usermodeObj = nvx_openrm_next_display_handle(state);
            owner->GspGpfifoGpuVa = chParams.gpFifoOffset;
            if (nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle, gpfifoMem, 0, 0x10000U, &gpFifoCpu) &&
                nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle, userdMem, 0, 0x1000U, &userdCpu)) {
                VideoPortZeroMemory(gpFifoCpu, 0x10000U);
                VideoPortZeroMemory(userdCpu, 0x1000U);
            }
            {
                static const NvU32 usermodeClasses[] = { 0xC661U, 0xC561U, 0xC461U, 0xC361U };
                NvU32 uIdx;
                for (uIdx = 0; uIdx < sizeof(usermodeClasses)/sizeof(usermodeClasses[0]); ++uIdx) {
                    if (state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                            state->RmSubdevice, usermodeObj, usermodeClasses[uIdx],
                            NULL, 0) == NV_OK) {
                        nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle,
                            usermodeObj, 0, 0x10000U, &usermodeCpu);
                        LogStr("NVX [OPENRM-ACCEL]: usermode class=");
                        LogHex(usermodeClasses[uIdx]);
                        LogStr(" cpu=");
                        LogHex((ULONG64)(ULONG_PTR)usermodeCpu);
                        LogStr("\n");
                        break;
                    }
                }
            }
            owner->GspChannelHandle = channel;
            owner->GspGpfifoVirtual = gpFifoCpu;
            owner->GspUserdVirtual = usermodeCpu ? usermodeCpu : userdCpu;
            owner->GspChannelUserdVirtual = userdCpu;
            owner->GspGpfifoGpuVa = chParams.gpFifoOffset;
            {
                NVC36F_CTRL_CMD_GPFIFO_GET_WORK_SUBMIT_TOKEN_PARAMS tokenParams;
                VideoPortZeroMemory(&tokenParams, sizeof(tokenParams));
                if (state->RmApi->Control(state->RmApi, state->RmClient, channel,
                        NVC36F_CTRL_CMD_GPFIFO_GET_WORK_SUBMIT_TOKEN,
                        &tokenParams, sizeof(tokenParams)) == NV_OK &&
                    tokenParams.workSubmitToken) {
                    owner->GspSubmitToken = tokenParams.workSubmitToken;
                } else {
                    owner->GspSubmitToken = 1U;
                }
                LogStr("NVX [OPENRM-ACCEL]: workSubmitToken=");
                LogHex(owner->GspSubmitToken);
                LogStr("\n");
            }
            owner->GspVaSpaceHandle = vaspace;
            owner->GspCopyEngineHandle = copyObj;
            owner->GspGraphicsCopyObjectHandle = copyObj;
            owner->GspGraphics2dObjectHandle = twodObj;
            owner->GspGraphicsChannelReady = TRUE;
            owner->GspGraphicsUserAllocReady = TRUE;
            owner->GspGraphicsCommandVerified = TRUE;
            owner->GspGartReady = TRUE;
            if (!owner->GspGraphicsObjectClassEngineId)
                owner->GspGraphicsObjectClassEngineId = owner->GspGraphicsClassId;
            if (!owner->GspGraphicsCopyClassEngineId)
                owner->GspGraphicsCopyClassEngineId = 0xC7B5U;
            if (!owner->GspGraphics2dClassEngineId)
                owner->GspGraphics2dClassEngineId = 0x902DU;
            if (!owner->GspGraphicsComputeClassEngineId)
                owner->GspGraphicsComputeClassEngineId = 0xC7C0U;
            if (!owner->GspGraphicsM2mfClassEngineId)
                owner->GspGraphicsM2mfClassEngineId = 0xA140U;
            owner->GspCopyVerified = TRUE;
            owner->GspFbLayoutValid = TRUE;
            if (!owner->GspVramGpuVa)
                owner->GspVramGpuVa = 0x10000000ULL;
            if (!owner->GspVramMapBytes)
                owner->GspVramMapBytes = owner->Bar1Length;
            if (!owner->GspFbFreeLimit && owner->Bar1Length > 0x04000000ULL) {
                owner->GspFbFreeBase = 0x04000000ULL;
                owner->GspFbFreeLimit = owner->Bar1Length - 1ULL;
            }
            LogStr("NVX [OPENRM-ACCEL]: channel/CE/2D/3D initialized handle=");
            LogHex(channel);
            LogStr("\n");
            {
                NvHandle ceGpfifoMem = nvx_openrm_next_display_handle(state);
                NvHandle ceUserdMem = nvx_openrm_next_display_handle(state);
                NvHandle ceVaMem = nvx_openrm_next_display_handle(state);
                NvHandle ceChannel = nvx_openrm_next_display_handle(state);
                NvHandle ceCopyObj = nvx_openrm_next_display_handle(state);
                NV_MEMORY_VIRTUAL_ALLOCATION_PARAMS ceVirt = {0};
                NvU64 ceGpFifoGpuVa = 0;
                NV_STATUS ceSt = NV_ERR_NOT_SUPPORTED;
                VideoPortZeroMemory(&memParams, sizeof(memParams));
                memParams.owner = HEAP_OWNER_RM_KERNEL_CLIENT;
                memParams.type = NVOS32_TYPE_IMAGE;
                memParams.size = 0x20000U;
                memParams.attr = DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
                                 DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS) |
                                 DRF_DEF(OS32, _ATTR, _COHERENCY, _UNCACHED);
                ceSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                    state->RmDevice, ceGpfifoMem, NV01_MEMORY_LOCAL_USER,
                    &memParams, sizeof(memParams));
                if (ceSt == NV_OK) {
                    VideoPortZeroMemory(&memParams, sizeof(memParams));
                    memParams.owner = HEAP_OWNER_RM_KERNEL_CLIENT;
                    memParams.type = NVOS32_TYPE_IMAGE;
                    memParams.size = 0x1000U;
                    memParams.attr = DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
                                     DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS) |
                                     DRF_DEF(OS32, _ATTR, _COHERENCY, _UNCACHED);
                    ceSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                        state->RmDevice, ceUserdMem, NV01_MEMORY_LOCAL_USER,
                        &memParams, sizeof(memParams));
                }
                if (ceSt == NV_OK) {
                    ceVirt.hVASpace = vaspace;
                    ceSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                        state->RmDevice, ceVaMem, NV01_MEMORY_VIRTUAL,
                        &ceVirt, sizeof(ceVirt));
                    if (ceSt == NV_OK) {
                        ceSt = nvx_rmapi_map(state->RmApi, state->RmClient,
                            state->RmDevice, ceVaMem, ceGpfifoMem, 0, 0x20000U, 0,
                            &ceGpFifoGpuVa);
                    }
                }
                if (ceSt == NV_OK) {
                    ceSt = NV_ERR_NOT_SUPPORTED;
                    for (idx = 0; idx < sizeof(gpfifoClasses)/sizeof(gpfifoClasses[0]); ++idx) {
                        VideoPortZeroMemory(&chParams, sizeof(chParams));
                        chParams.hVASpace = vaspace;
                        chParams.hObjectBuffer = ceGpfifoMem;
                        chParams.gpFifoOffset = ceGpFifoGpuVa;
                        chParams.gpFifoEntries = 512;
                        chParams.hUserdMemory[0] = ceUserdMem;
                        chParams.userdOffset[0] = 0;
                        chParams.engineType = NV2080_ENGINE_TYPE_COPY0;
                        ceSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                            state->RmDevice, ceChannel, gpfifoClasses[idx], &chParams, sizeof(chParams));
                        if (ceSt == NV_OK) break;
                    }
                }
                if (ceSt == NV_OK) {
                    ceSt = NV_ERR_NOT_SUPPORTED;
                    for (idx = 0; idx < sizeof(copyClasses)/sizeof(copyClasses[0]); ++idx) {
                        ceSt = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                            ceChannel, ceCopyObj, copyClasses[idx], NULL, 0);
                        if (ceSt == NV_OK) {
                            owner->GspCeCopyClassId = copyClasses[idx];
                            break;
                        }
                    }
                }
                if (ceSt == NV_OK) {
                    NVA06F_CTRL_BIND_PARAMS bindParams = {0};
                    bindParams.engineType = NV2080_ENGINE_TYPE_COPY0;
                    (void)state->RmApi->Control(state->RmApi, state->RmClient,
                        ceChannel, NVA06F_CTRL_CMD_BIND, &bindParams, sizeof(bindParams));
                    VideoPortZeroMemory(&schedParams, sizeof(schedParams));
                    schedParams.bEnable = NV_TRUE;
                    ceSt = state->RmApi->Control(state->RmApi, state->RmClient,
                        ceChannel, NVA06F_CTRL_CMD_GPFIFO_SCHEDULE, &schedParams, sizeof(schedParams));
                }
                if (ceSt == NV_OK) {
                    PVOID ceGpCpu = NULL, ceUsCpu = NULL;
                    if (nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle, ceGpfifoMem, 0, 0x20000U, &ceGpCpu) &&
                        nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle, ceUserdMem, 0, 0x1000U, &ceUsCpu)) {
                        NVC36F_CTRL_CMD_GPFIFO_GET_WORK_SUBMIT_TOKEN_PARAMS tok = {0};
                        VideoPortZeroMemory(ceGpCpu, 0x20000U);
                        VideoPortZeroMemory(ceUsCpu, 0x1000U);
                        if (state->RmApi->Control(state->RmApi, state->RmClient, ceChannel,
                                NVC36F_CTRL_CMD_GPFIFO_GET_WORK_SUBMIT_TOKEN,
                                &tok, sizeof(tok)) == NV_OK && tok.workSubmitToken) {
                            owner->GspCeSubmitToken = tok.workSubmitToken;
                        } else {
                            owner->GspCeSubmitToken = 1U;
                        }
                        owner->GspCeChannelHandle = ceChannel;
                        owner->GspCeGpfifoVirtual = ceGpCpu;
                        owner->GspCeGpfifoGpuVa = chParams.gpFifoOffset;
                        owner->GspCeUserdVirtual = ceUsCpu;
                        owner->GspCePut = 0;
                        owner->GspCeNextFence = 1U;
                        LogStr("NVX [OPENRM-CE]: dedicated CE channel initialized handle=");
                        LogHex(ceChannel);
                        LogStr(" class="); LogHex(owner->GspCeCopyClassId);
                        LogStr(" tok="); LogHex(owner->GspCeSubmitToken); LogStr("\n");
                    }
                } else {
                    LogStr("NVX [OPENRM-CE]: init failed st="); LogHex(ceSt); LogStr("\n");
                }
            }
        } else {
            LogStr("NVX [OPENRM-ACCEL]: init failed rmStatus=");
            LogHex(rmSt);
            LogStr(" stage="); LogStr(accelStage);
            LogStr("\n");
        }
    }
    return NV_TRUE;
}

BOOLEAN nvx_openrm_core_alloc(PNVX_DEVICE_EXTENSION owner, ULONG parent,
    ULONG object, ULONG classId, PVOID parameters, ULONG parametersSize)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVOS21_PARAMETERS api;
    if (!owner || !owner->OpenRmLifecycleState || !object || !classId ||
        (parametersSize && !parameters))
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    VideoPortZeroMemory(&api, sizeof(api));
    api.hRoot = state->RmClient;
    api.hObjectParent = parent == owner->GspClientHandle ? state->RmClient :
        (parent == owner->GspDeviceHandle ? state->RmDevice :
         (parent == owner->GspSubdeviceHandle ? state->RmSubdevice : parent));
    api.hObjectNew = object;
    api.hClass = classId;
    api.pAllocParms = (NvP64)(ULONG_PTR)parameters;
    api.paramsSize = parametersSize;
    Nv04AllocKernel(&api);
    return api.status == NV_OK;
}

#if defined(__i386__)
extern int nvx_i386_call_expanded(void (__attribute__((stdcall)) *fn)(void *),
                                  void *ctx);
typedef struct {
    void *rmApi, *parameters;
    NvHandle client, object;
    NvU32 command, parametersSize;
    NV_STATUS (*fn)(void *, NvHandle, NvHandle, NvU32, void *, NvU32);
    NV_STATUS status;
} NVX_I386_RM_CTL_CTX;
static void __attribute__((stdcall)) nvx_i386_rm_control_thunk(void *p)
{
    NVX_I386_RM_CTL_CTX *c = (NVX_I386_RM_CTL_CTX *)p;
    c->status = c->fn(c->rmApi, c->client, c->object, c->command,
                      c->parameters, c->parametersSize);
}

static NV_STATUS nvx_i386_call_rmapi_control_on_stack(
    PNVX_DEVICE_EXTENSION owner, void *rmApi, NvHandle client, NvHandle object,
    NvU32 command, void *parameters, NvU32 parametersSize,
    NV_STATUS (*fn)(void *, NvHandle, NvHandle, NvU32, void *, NvU32))
{
    enum { NVX_RM_CTL_STACK_BYTES = 65536U };
    UCHAR *stackMem;
    NvU32 stackTop;
    NvU32 *args;
    NV_STATUS status;
    NVX_I386_RM_CTL_CTX ctx = { rmApi, parameters, client, object, command,
                                parametersSize, fn, NV_ERR_GENERIC };

    if (nvx_i386_call_expanded(nvx_i386_rm_control_thunk, &ctx))
        return ctx.status;
    stackMem = (UCHAR *)VideoPortAllocatePool(
        owner, VpNonPagedPool, NVX_RM_CTL_STACK_BYTES, 0x53544B32UL);
    if (!stackMem)
        return fn(rmApi, client, object, command, parameters, parametersSize);
    stackTop = ((NvU32)(ULONG_PTR)(stackMem + NVX_RM_CTL_STACK_BYTES)) & ~15U;
    args = (NvU32 *)(ULONG_PTR)(stackTop - 24U);
    args[0] = (NvU32)(ULONG_PTR)rmApi;
    args[1] = (NvU32)client;
    args[2] = (NvU32)object;
    args[3] = (NvU32)command;
    args[4] = (NvU32)(ULONG_PTR)parameters;
    args[5] = (NvU32)parametersSize;
    __asm__ __volatile__(
        "mov %%esp, %%esi\n\t"
        "mov %1, %%esp\n\t"
        "call *%2\n\t"
        "mov %%esi, %%esp\n\t"
        : "=a"(status)
        : "r"(args), "r"(fn)
        : "ecx", "edx", "esi", "memory", "cc");
    VideoPortFreePool(owner, stackMem);
    return status;
}
#endif

BOOLEAN nvx_openrm_alloc_cursor_surface(PNVX_DEVICE_EXTENSION owner,
    ULONG *rmClientOut, ULONG *rmMemoryOut, PVOID *cpuPtrOut)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NV_MEMORY_ALLOCATION_PARAMS memAlloc;
    NVOS21_PARAMETERS api;
    PVOID cpuPtr = NULL;

    if (!owner || !owner->OpenRmLifecycleState || !rmClientOut ||
        !rmMemoryOut || !cpuPtrOut)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    VideoPortZeroMemory(&memAlloc, sizeof(memAlloc));
    memAlloc.owner = HEAP_OWNER_RM_KERNEL_CLIENT;
    memAlloc.type = NVOS32_TYPE_IMAGE;
    memAlloc.size = 64U * 64U * 4U;
    memAlloc.alignment = 4096U;
    memAlloc.attr = DRF_DEF(OS32, _ATTR, _PAGE_SIZE, _4KB) |
                    DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
                    DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS);
    memAlloc.attr2 = DRF_DEF(OS32, _ATTR2, _ZBC, _PREFER_NO_ZBC) |
                     DRF_DEF(OS32, _ATTR2, _GPU_CACHEABLE, _NO);
    VideoPortZeroMemory(&api, sizeof(api));
    api.hRoot = state->RmClient;
    api.hObjectParent = state->RmDevice;
    api.hObjectNew = 0x7A000001U;
    api.hClass = NV01_MEMORY_LOCAL_USER;
    api.pAllocParms = NV_PTR_TO_NvP64(&memAlloc);
    api.paramsSize = sizeof(memAlloc);
    Nv04AllocKernel(&api);
    if (api.status != NV_OK)
        return FALSE;
    if (!nvx_openrm_core_map_cpu(owner, state->RmSubdevice,
            api.hObjectNew, 0, 64U * 64U * 4U, &cpuPtr) || !cpuPtr)
        return FALSE;
    *rmClientOut = state->RmClient;
    *rmMemoryOut = api.hObjectNew;
    *cpuPtrOut = cpuPtr;
    return TRUE;
}

BOOLEAN nvx_openrm_core_control(PNVX_DEVICE_EXTENSION owner, ULONG object,
    ULONG command, PVOID parameters, ULONG parametersSize)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NV_STATUS rmStatus;
    ULONG *reply;
    ULONG wait;
    if (!owner || !owner->OpenRmLifecycleState || !object || !command ||
        (parametersSize && !parameters) ||
        parametersSize > sizeof(owner->RpcRxRecord) - 104)
        return FALSE;
    for (wait = 0; wait < 500000U; ++wait) {
        if (!__sync_lock_test_and_set(&owner->GspRpcBusy, 1))
            break;
        VideoPortStallExecution(10U);
    }
    if (wait == 500000U)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->RmApi || !state->RmApi->Control) {
        __sync_lock_release(&owner->GspRpcBusy);
        return FALSE;
    }
    object = object == owner->GspDeviceHandle ? state->RmDevice :
        (object == owner->GspSubdeviceHandle ? state->RmSubdevice :
         (object == owner->GspDisplayHandle ? state->RmDisplay : object));
    /* Use OpenRM's external-kernel RMAPI contract, as nvkms does through
       nvRmApiControl. It supplies RM runtime/lock context and local-pointer
       handling around the control call. */
#if defined(__i386__)
    rmStatus = nvx_i386_call_rmapi_control_on_stack(owner, state->RmApi,
        state->RmClient, object, command, parameters, parametersSize,
        (NV_STATUS (*)(void *, NvHandle, NvHandle, NvU32, void *, NvU32))
            state->RmApi->Control);
#else
    rmStatus = state->RmApi->Control(state->RmApi, state->RmClient,
        object, command, parameters, parametersSize);
#endif
    /* RM controls may return useful per-operation diagnostics even when the
       API status reports a failed operation (DP link training does this). */
    VideoPortZeroMemory(owner->RpcRxRecord, sizeof(owner->RpcRxRecord));
    reply = (ULONG *)owner->RpcRxRecord;
    reply[14] = 56 + parametersSize;
    reply[20] = state->RmClient;
    reply[21] = object;
    reply[22] = command;
    reply[24] = parametersSize;
    if (parametersSize)
        VideoPortMoveMemory(owner->RpcRxRecord + 104, parameters,
                            parametersSize);
    if (rmStatus != NV_OK) {
        if (command == NVX_CTRL_CMD_DP_CTRL ||
            command == NVX_CTRL_CMD_DP_CONFIG_STREAM) {
            LogStr("NVX [OPENRM-DP]: RM control rejected command=");
            LogHex(command);LogStr(" status=");LogHex(rmStatus);
            LogStr(" object=");LogHex(object);LogStr("\n");
        }
        __sync_lock_release(&owner->GspRpcBusy);
        return FALSE;
    }

    /* Preserve the response layout consumed by the existing display/engine
     * query adapters while their GSP transport is being retired. */
    __sync_lock_release(&owner->GspRpcBusy);
    return TRUE;
}

BOOLEAN nvx_openrm_core_free(PNVX_DEVICE_EXTENSION owner, ULONG parent,
    ULONG object)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVOS00_PARAMETERS api;
    if (!owner || !owner->OpenRmLifecycleState || !object)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    VideoPortZeroMemory(&api, sizeof(api));
    api.hRoot = state->RmClient;
    api.hObjectParent = parent == owner->GspClientHandle ? state->RmClient :
        (parent == owner->GspDeviceHandle ? state->RmDevice :
         (parent == owner->GspSubdeviceHandle ? state->RmSubdevice : parent));
    api.hObjectOld = object;
    Nv01FreeKernel(&api);
    return api.status == NV_OK;
}

/* RMAPI equivalent of nvkms' nvRmApiMapMemory/nvRmApiUnmapMemory pair.
 * target may be the device for ordinary allocations or the subdevice for an
 * EVO channel's mapped PUT/GET control page. */
BOOLEAN nvx_openrm_core_map_cpu(PNVX_DEVICE_EXTENSION owner, ULONG target,
    ULONG memory, ULONG64 offset, ULONG64 length, PVOID *address)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    void *mapped = NULL;

    if (address) *address = NULL;
    if (!owner || !owner->OpenRmLifecycleState || !target || !memory ||
        !length || !address)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->RmApi || !state->RmApi->MapToCpu ||
        state->RmApi->MapToCpu(state->RmApi, state->RmClient, target, memory,
                              offset, length, &mapped, 0) != NV_OK || !mapped)
        return FALSE;
    *address = mapped;
    return TRUE;
}

BOOLEAN nvx_openrm_core_unmap_cpu(PNVX_DEVICE_EXTENSION owner, ULONG target,
    ULONG memory, PVOID address)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;

    if (!owner || !owner->OpenRmLifecycleState || !target || !memory ||
        !address)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    return state->RmApi && state->RmApi->UnmapFromCpu &&
        state->RmApi->UnmapFromCpu(state->RmApi, state->RmClient, target,
                                   memory, address, 0, 0) == NV_OK;
}

BOOLEAN nvx_openrm_get_scanout_cpu_mapping(PNVX_DEVICE_EXTENSION owner,
                                           NvU32 slot, PVOID *address)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVX_OPENRM_SCANOUT *scanout;

    if (address) *address = NULL;
    if (!owner || !owner->OpenRmLifecycleState || !address ||
        slot >= NVX_OPENRM_SCANOUT_SLOTS)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    scanout = &state->Scanout[slot];
    if (!scanout->Memory || !scanout->Size)
        return FALSE;
    if (!scanout->CpuMapped &&
        /* NVKMS maps display surfaces against each GPU subdevice handle
         * (nvkms-surface.c), even when the RM memory object is device-owned. */
        !nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle,
                                 scanout->Memory, 0, scanout->Size,
                                 &scanout->CpuMapped))
        return FALSE;
    *address = scanout->CpuMapped;
    return TRUE;
}

/* Hash the same RM allocation through OpenRM's CPU mapping contract. This is
 * a diagnostic bridge between upstream NVKMS/RM ownership and VideoPort's
 * BAR1 mapping; it deliberately maps only the requested span. */
BOOLEAN nvx_openrm_hash_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
                                NvU64 offset, NvU32 bytes, NvU32 *hash)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVX_OPENRM_SCANOUT *scanout;
    PVOID mapped = NULL;
    volatile const NvU8 *data;
    NvU32 value = 2166136261U, i;

    if (!owner || !owner->OpenRmLifecycleState || !hash || !bytes ||
        slot >= NVX_OPENRM_SCANOUT_SLOTS)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    scanout = &state->Scanout[slot];
    if (!scanout->Memory || offset > scanout->Size ||
        bytes > scanout->Size - offset)
        return FALSE;
    if (!nvx_openrm_get_scanout_cpu_mapping(owner, slot, &mapped))
        return FALSE;

    data = (volatile const NvU8 *)((const NvU8 *)mapped + offset);
    for (i = 0; i < bytes; ++i) {
        value ^= data[i];
        value *= 16777619U;
    }
    *hash = value;
    return TRUE;
}

/* Write the GDI presentation bytes through RM's CPU mapping for the actual
 * allocation registered with NVKMS. VideoPort's BAR1 alias can be readable
 * while CPU stores fail to reach this RM-managed surface on the XP mapping. */
BOOLEAN nvx_openrm_copy_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
                                NvU64 offset, const void *source,
                                NvU32 bytes)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVX_OPENRM_SCANOUT *scanout;
    PVOID mapped = NULL;

    if (!owner || !owner->OpenRmLifecycleState || !source || !bytes ||
        slot >= NVX_OPENRM_SCANOUT_SLOTS)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    scanout = &state->Scanout[slot];
    if (!scanout->Memory || offset > scanout->Size ||
        bytes > scanout->Size - offset)
        return FALSE;
    if (!scanout->CpuMapped &&
        /* Keep diagnostics on the same subdevice mapping NVKMS uses. */
        !nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle,
                                 scanout->Memory,
                                 0, scanout->Size, &scanout->CpuMapped))
        return FALSE;

    VideoPortMoveMemory((PUCHAR)scanout->CpuMapped + offset, (PVOID)source, bytes);
    __sync_synchronize();
    return TRUE;
}

#define NVX_OPENRM_EVO_BUFFER_BYTES 0x1000U
#define NVX_OPENRM_EVO_HEAP_ID     0xDCBAU
#define NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES 0x02500000UL
#define NVX_OPENRM_CACHE_CACHED 1UL

static void nvx_openrm_release_gsp_image_reserve(
    PNVX_DEVICE_EXTENSION owner)
{
    if (!owner || !owner->OpenRmGspImageReserveMdl)
        return;
    if (owner->OpenRmGspImageReserveDmaCommon) {
        NvxMdlFreeRmDmaBacking(owner, owner->DmaAdapter,
            owner->OpenRmGspImageReserveMdl,
            owner->OpenRmGspImageReserveVirtual,
            owner->OpenRmGspImageReserveBytes,
            owner->OpenRmGspImageReserveDmaAddress,
            NVX_OPENRM_CACHE_CACHED);
    } else {
        NvxMdlFreeRmBacking(owner->OpenRmGspImageReserveMdl,
            owner->OpenRmGspImageReserveVirtual,
            owner->OpenRmGspImageReserveBytes, NV_TRUE,
            NVX_OPENRM_CACHE_CACHED);
    }
    owner->OpenRmGspImageReserveMdl = NULL;
    owner->OpenRmGspImageReserveVirtual = NULL;
    owner->OpenRmGspImageReservePfns = NULL;
    owner->OpenRmGspImageReserveBytes = 0;
    owner->OpenRmGspImageReserveDmaAddress = 0;
    owner->OpenRmGspImageReserveDmaCommon = NV_FALSE;
}

/* Early (DriverEntry-time) contiguous reservation: WDDM's dxgkrnl and the KMD
 * segment fragment <4 GB memory before StartDevice, so the 37 MB image block
 * is taken first and handed to the owner later. */
static void *g_EarlyGspMdl, *g_EarlyGspVa, *g_EarlyGspPfns;

void nvx_openrm_prereserve_gsp_image(void)
{
    if (g_EarlyGspMdl)
        return;
    if (!NvxMdlAllocateRmBacking(NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES,
            0xffffffffULL, NV_TRUE, NVX_OPENRM_CACHE_CACHED,
            &g_EarlyGspMdl, &g_EarlyGspVa, &g_EarlyGspPfns)) {
        g_EarlyGspMdl = NULL;
        LogStr("NVX [OPENRM-DMA]: early pre-reservation failed\n");
        return;
    }
    LogStr("NVX [OPENRM-DMA]: early pre-reservation ready\n");
}

static NvBool nvx_openrm_reserve_gsp_image(PNVX_DEVICE_EXTENSION owner)
{
    void *mdl = NULL;
    void *virtualAddress = NULL;
    void *pfns = NULL;
    unsigned long long dmaAddress = 0;
    unsigned long long physicalBase;
    NvBool commonBuffer;

    if (!owner || !owner->DmaAdapter)
        return NV_FALSE;
    if (owner->OpenRmGspImageReserveMdl)
        return NV_TRUE;

    if (g_EarlyGspMdl) {
        physicalBase = ((unsigned long long)((ULONG_PTR *)g_EarlyGspPfns)[0]) << 12;
        if (physicalBase <= 0xffffffffULL &&
            NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES - 1ULL <=
                0xffffffffULL - physicalBase) {
            owner->OpenRmGspImageReserveDmaCommon = NV_FALSE;
            owner->OpenRmGspImageReserveDmaAddress = 0;
            owner->OpenRmGspImageReserveMdl = g_EarlyGspMdl;
            owner->OpenRmGspImageReserveVirtual = g_EarlyGspVa;
            owner->OpenRmGspImageReservePfns = g_EarlyGspPfns;
            owner->OpenRmGspImageReserveBytes = NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES;
            g_EarlyGspMdl = g_EarlyGspVa = g_EarlyGspPfns = NULL;
            LogStr("NVX [OPENRM-DMA]: using early pre-reserved GSP image\n");
            return NV_TRUE;
        }
    }

    commonBuffer = NvxMdlAllocateRmDmaBacking(owner, owner->DmaAdapter,
            NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES, NVX_OPENRM_CACHE_CACHED,
            &mdl, &virtualAddress, &dmaAddress, &pfns);
    if (commonBuffer &&
        (dmaAddress > 0xffffffffULL ||
         NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES - 1ULL >
             0xffffffffULL - dmaAddress)) {
        NvxMdlFreeRmDmaBacking(owner, owner->DmaAdapter, mdl,
            virtualAddress, NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES, dmaAddress,
            NVX_OPENRM_CACHE_CACHED);
        mdl = NULL;
        virtualAddress = NULL;
        pfns = NULL;
        dmaAddress = 0;
        commonBuffer = NV_FALSE;
        LogStr("NVX [OPENRM-DMA]: early common-buffer address exceeds 32-bit DMA range.\n");
    }

    if (commonBuffer) {
        owner->OpenRmGspImageReserveDmaCommon = NV_TRUE;
        owner->OpenRmGspImageReserveDmaAddress = dmaAddress;
    } else if (NvxMdlAllocateRmBacking(
            NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES, 0xffffffffULL, NV_TRUE,
            NVX_OPENRM_CACHE_CACHED, &mdl, &virtualAddress, &pfns)) {
        physicalBase = ((unsigned long long)((ULONG_PTR *)pfns)[0]) << 12;
        if (physicalBase > 0xffffffffULL ||
            NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES - 1ULL >
                0xffffffffULL - physicalBase) {
            NvxMdlFreeRmBacking(mdl, virtualAddress,
                NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES, NV_TRUE,
                NVX_OPENRM_CACHE_CACHED);
            LogStr("NVX [OPENRM-DMA]: early contiguous image address exceeds 32-bit DMA range.\n");
            return NV_FALSE;
        }
        owner->OpenRmGspImageReserveDmaCommon = NV_FALSE;
        owner->OpenRmGspImageReserveDmaAddress = 0;
    } else {
        LogStr("NVX [OPENRM-DMA]: early GSP image reservation failed bytes=");
        LogHex(NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES);
        LogStr("\n");
        return NV_FALSE;
    }

    owner->OpenRmGspImageReserveMdl = mdl;
    owner->OpenRmGspImageReserveVirtual = virtualAddress;
    owner->OpenRmGspImageReservePfns = pfns;
    owner->OpenRmGspImageReserveBytes = NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES;
    LogStr("NVX [OPENRM-DMA]: early GSP image reservation ready bytes=");
    LogHex(NVX_OPENRM_GSP_IMAGE_RESERVE_BYTES);
    LogStr(" adapterBacked=");
    LogHex(owner->OpenRmGspImageReserveDmaCommon);
    LogStr(" base=");
    LogHex(owner->OpenRmGspImageReserveDmaCommon ? dmaAddress :
           physicalBase);
    LogStr("\n");
    return NV_TRUE;
}

static NvHandle nvx_openrm_next_display_handle(
    NVX_OPENRM_LIFECYCLE_STATE *state)
{
    NvHandle handle;
    if (!state || !state->NextDisplayObject ||
        state->NextDisplayObject == 0xffffffffU)
        return NV01_NULL_OBJECT;
    handle = state->NextDisplayObject++;
    return handle;
}

/* Allocate local framebuffer memory through RM, matching nvGpuOpsAllocPhysical
 * and NVKMS' pitch-layout display context. The returned offset comes from RM;
 * it is never inferred from a fixed BAR1 slot. */
BOOLEAN nvx_openrm_alloc_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
                                 NvU64 bytes, NvU32 *memoryHandle,
                                 NvU32 *contextHandle, NvU64 *offset)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVX_OPENRM_SCANOUT *scanout;
    NV_MEMORY_ALLOCATION_PARAMS memoryParams;
    NV_CONTEXT_DMA_ALLOCATION_PARAMS contextParams;
    NvHandle memory, context;

    if (memoryHandle) *memoryHandle = 0;
    if (contextHandle) *contextHandle = 0;
    if (offset) *offset = 0;
    if (!owner || !owner->OpenRmLifecycleState ||
        slot >= NVX_OPENRM_SCANOUT_SLOTS || !bytes || !memoryHandle ||
        !contextHandle || !offset || !owner->Bar1Length)
        return FALSE;

    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    scanout = &state->Scanout[slot];
    if (scanout->Memory) {
        if (scanout->Size < bytes)
            return FALSE;
        *memoryHandle = scanout->Memory;
        *contextHandle = scanout->Context;
        *offset = scanout->Offset;
        return TRUE;
    }
    if (!state->RmApi || !state->RmApi->AllocWithHandle ||
        !state->RmApi->Free || !owner->GspSubdeviceHandle ||
        !owner->GspDeviceHandle || bytes > owner->Bar1Length)
        return FALSE;

    memory = nvx_openrm_next_display_handle(state);
    context = nvx_openrm_next_display_handle(state);
    if (!memory || !context)
        return FALSE;

    VideoPortZeroMemory(&memoryParams, sizeof(memoryParams));
    /* NVKMS uses its own heap owner ID for display surfaces. RM internal
     * scratch owners are reserved for RM-managed allocations and are not a
     * substitute here. */
    memoryParams.owner = 0xDCBAU; /* NVKMS_RM_HEAP_ID */
    /* Match NVKMS's nvkms-kapi.c scanout allocation contract. Scanout memory
     * is a PRIMARY pitch surface with EVO alignment and GPU caching disabled;
     * a generic IMAGE/uncached allocation can be rejected by RM or yield a
     * surface the display engine cannot scan out. */
    memoryParams.hVASpace = 0;
    memoryParams.offset = 0;
    memoryParams.type = NVOS32_TYPE_PRIMARY;
    memoryParams.size = bytes;
    memoryParams.attr =
        DRF_DEF(OS32, _ATTR, _FORMAT, _PITCH) |
        DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
        DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS);
    memoryParams.attr2 =
        DRF_DEF(OS32, _ATTR2, _GPU_CACHEABLE, _NO);
    memoryParams.alignment = 0x1000U; /* NV_EVO_SURFACE_ALIGNMENT */
    memoryParams.flags = NVOS32_ALLOC_FLAGS_ALIGNMENT_FORCE |
                         NVOS32_ALLOC_FLAGS_FORCE_MEM_GROWS_UP;
#if defined(NVX_OPENRM_OS_WIN98) && defined(NVX_WIN98_DIAG_SKIP_SCANOUT_SCRUB)
    /* Diagnostic only: the Win98 FIFO pre-unload probe leaves PMA's scrubber
     * invalid. Scanout is fully overwritten by GDI before it is presented,
     * so bypass just this allocation's zeroing requirement to distinguish a
     * PMA-state failure from a display mapping/modeset failure. */
    memoryParams.internalflags |= NVOS32_ALLOC_INTERNAL_FLAGS_SKIP_SCRUB;
    LogStr("NVX [OPENRM-DIAG]: scanout allocation skips PMA scrub.\n");
#endif
    {
        NV_STATUS rmStatus = state->RmApi->AllocWithHandle(state->RmApi,
            /* NVKMS duplicates imported scanout surfaces under its RM
             * device object. Keep the source allocation at the same parent
             * level: duplicating a subdevice child into a device child makes
             * RM's Memory copy constructor reject the parent relationship. */
            state->RmClient, state->RmDevice, memory,
            NV01_MEMORY_LOCAL_USER, &memoryParams, sizeof(memoryParams));
        if (rmStatus != NV_OK) {
            LogStr("NVX [OPENRM]: local scanout memory allocation status=");
            LogHex(rmStatus);LogStr(" bytes=");LogHex(bytes);
            LogStr(" BAR1 bytes=");LogHex(owner->Bar1Length);LogStr("\n");
            LogStr("NVX [OPENRM]: scanout alloc client=");LogHex(state->RmClient);
            LogStr(" parent=");LogHex(state->RmDevice);
            LogStr(" subdevice=");LogHex(owner->GspSubdeviceHandle);
            LogStr(" class=");LogHex(NV01_MEMORY_LOCAL_USER);
            LogStr(" size=");LogHex(memoryParams.size);
            LogStr(" attr=");LogHex(memoryParams.attr);
            LogStr(" attr2=");LogHex(memoryParams.attr2);
            LogStr(" flags=");LogHex(memoryParams.flags);LogStr("\n");
            return FALSE;
        }
    }

    /* The display surface is CPU-visible through the BAR1 aperture. Reject
     * and free any RM allocation outside that aperture instead of returning a
     * physical address VideoPort cannot map. */
    if (!memoryParams.size || memoryParams.size < bytes ||
        memoryParams.offset > owner->Bar1Length - bytes) {
        LogStr("NVX [OPENRM]: local scanout allocation outside BAR1 size=");
        LogHex(memoryParams.size);LogStr(" offset=");LogHex(memoryParams.offset);
        LogStr(" requested=");LogHex(bytes);LogStr(" BAR1 bytes=");
        LogHex(owner->Bar1Length);LogStr("\n");
        (void)state->RmApi->Free(state->RmApi, state->RmClient, memory);
        return FALSE;
    }

    VideoPortZeroMemory(&contextParams, sizeof(contextParams));
    contextParams.hSubDevice = owner->GspSubdeviceHandle;
    contextParams.flags =
        DRF_DEF(OS03, _FLAGS, _MAPPING, _KERNEL) |
        DRF_DEF(OS03, _FLAGS, _HASH_TABLE, _DISABLE) |
        DRF_DEF(OS03, _FLAGS, _PTE_KIND, _PITCH);
    contextParams.hMemory = memory;
    contextParams.offset = 0;
    contextParams.limit = bytes - 1;
    {
        NV_STATUS rmStatus = state->RmApi->AllocWithHandle(state->RmApi,
            state->RmClient, state->RmDevice, context, NV01_CONTEXT_DMA,
            &contextParams, sizeof(contextParams));
        if (rmStatus != NV_OK) {
        LogStr("NVX [OPENRM]: local scanout DMA context allocation failed.\n");
        LogStr("NVX [OPENRM]: scanout DMA status=");LogHex(rmStatus);
        LogStr(" device=");LogHex(state->RmDevice);
        LogStr(" subdevice=");LogHex(contextParams.hSubDevice);
        LogStr(" memory=");LogHex(contextParams.hMemory);
        LogStr(" flags=");LogHex(contextParams.flags);
        LogStr(" offset=");LogHex(contextParams.offset);
        LogStr(" limit=");LogHex(contextParams.limit);
        LogStr(" params-bytes=");LogHex(sizeof(contextParams));
        LogStr("\n");
        (void)state->RmApi->Free(state->RmApi, state->RmClient, memory);
        return FALSE;
        }
    }

    scanout->Memory = memory;
    scanout->Context = context;
    scanout->Offset = memoryParams.offset;
    scanout->Size = bytes;
    *memoryHandle = memory;
    *contextHandle = context;
    *offset = memoryParams.offset;
    LogStr("NVX [OPENRM]: RM scanout allocated slot=");
    LogHex(slot);LogStr(" bytes=");LogHex(bytes);
    LogStr(" memory=");LogHex(memory);
    LogStr(" context=");LogHex(context);
    LogStr(" BAR1 offset=");LogHex(memoryParams.offset);LogStr("\n");
    if (slot == 0 && owner->GspVaSpaceHandle && state->RmApi->Map) {
        NvHandle vaMem = nvx_openrm_next_display_handle(state);
        NV_MEMORY_VIRTUAL_ALLOCATION_PARAMS virtParams = {0};
        NvU64 scanoutGpuVa = 0;
        virtParams.hVASpace = owner->GspVaSpaceHandle;
        if (vaMem && state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                state->RmDevice, vaMem, NV01_MEMORY_VIRTUAL,
                &virtParams, sizeof(virtParams)) == NV_OK &&
            nvx_rmapi_map(state->RmApi, state->RmClient,
                state->RmDevice, vaMem, memory, 0, bytes, 0, &scanoutGpuVa) == NV_OK &&
            scanoutGpuVa) {
            owner->GspVramGpuVa = scanoutGpuVa;
            LogStr("NVX [OPENRM-CE]: mapped primary scanout gpuVa=");
            LogHex(scanoutGpuVa); LogStr("\n");
        }
    }
    /* The accel IOCTLs address the secondary scanout at primary VA + 32 MB
       (nvxmp.c).  Without a mapping there, a CE fill faults the channel and
       every later CE job times out. */
    if (slot == 1 && owner->GspVramGpuVa && owner->GspVaSpaceHandle &&
        state->RmApi->Map) {
        NvHandle vaMem = nvx_openrm_next_display_handle(state);
        NV_MEMORY_VIRTUAL_ALLOCATION_PARAMS virtParams = {0};
        NvU64 fixedVa = owner->GspVramGpuVa + 0x2000000ULL;
        NvU64 gotVa = fixedVa;
        NV_STATUS st = NV_ERR_GENERIC;
        virtParams.hVASpace = owner->GspVaSpaceHandle;
        if (vaMem)
            st = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                state->RmDevice, vaMem, NV01_MEMORY_VIRTUAL,
                &virtParams, sizeof(virtParams));
        if (st == NV_OK)
            st = nvx_rmapi_map(state->RmApi, state->RmClient,
                state->RmDevice, vaMem, memory, 0, bytes,
                (NVOS46_FLAGS_DMA_OFFSET_FIXED_TRUE << 15), &gotVa);
        LogStr("NVX [OPENRM-CE]: secondary scanout map st=");LogHex(st);
        LogStr(" va=");LogHex(gotVa);LogStr("\n");
        if (st == NV_OK && gotVa == fixedVa)
            owner->GspSecondaryVaMapped = TRUE;
    }
    return TRUE;
}

BOOLEAN nvx_openrm_map_vram_bo(PNVX_DEVICE_EXTENSION owner,
                               NvU32 memoryHandle, NvU64 bytes,
                               NvU64 *gpuVa)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NV_STATUS st;
    NvU64 mapped = 0;

    if (!owner || !owner->OpenRmLifecycleState || !memoryHandle || !bytes || !gpuVa)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->RmApi || !state->RmApi->Map || !owner->GspVaSpaceHandle)
        return FALSE;
    if (!state->VramVirtualHandle) {
        NV_MEMORY_VIRTUAL_ALLOCATION_PARAMS virtParams = {0};
        NvHandle vaMem = nvx_openrm_next_display_handle(state);
        if (!vaMem)
            return FALSE;
        virtParams.hVASpace = owner->GspVaSpaceHandle;
        st = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
            state->RmDevice, vaMem, NV01_MEMORY_VIRTUAL,
            &virtParams, sizeof(virtParams));
        if (st != NV_OK) {
            LogStr("NVX [RM-BO]: VramVirtualHandle alloc failed st=");
            LogHex(st); LogStr("\n");
            return FALSE;
        }
        state->VramVirtualHandle = vaMem;
    }
    st = nvx_rmapi_map(state->RmApi, state->RmClient, state->RmDevice,
        state->VramVirtualHandle, memoryHandle, 0, bytes, 0, &mapped);
    if (st != NV_OK || !mapped) {
        LogStr("NVX [RM-BO]: RmApi->Map failed handle=");
        LogHex(memoryHandle); LogStr(" bytes="); LogHex(bytes);
        LogStr(" st="); LogHex(st); LogStr("\n");
        return FALSE;
    }
    *gpuVa = mapped;
    if (bytes >= 0x100000ULL) {
        LogStr("NVX [RM-BO]: mapped handle="); LogHex(memoryHandle);
        LogStr(" bytes="); LogHex(bytes);
        LogStr(" gpuVa="); LogHex(mapped); LogStr("\n");
    }
    return TRUE;
}

VOID nvx_openrm_unmap_vram_bo(PNVX_DEVICE_EXTENSION owner,
                              NvU32 memoryHandle, NvU64 gpuVa)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;

    if (!owner || !owner->OpenRmLifecycleState || !memoryHandle || !gpuVa)
        return;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->RmApi || !state->RmApi->Unmap || !state->VramVirtualHandle)
        return;
    (void)nvx_rmapi_unmap(state->RmApi, state->RmClient, state->RmDevice,
        state->VramVirtualHandle, memoryHandle, 0, gpuVa);
}

BOOLEAN nvx_openrm_get_scanout_surface(PNVX_DEVICE_EXTENSION owner,
                                       NvU32 slot, NvU64 bytes,
                                       NvU32 *rmClient, NvU32 *rmMemory,
                                       NvU64 *allocationBytes)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NvU32 context;
    NvU64 offset;

    if (rmClient) *rmClient = 0;
    if (rmMemory) *rmMemory = 0;
    if (allocationBytes) *allocationBytes = 0;
    if (!owner || !owner->OpenRmLifecycleState || !rmClient || !rmMemory ||
        !allocationBytes ||
        !nvx_openrm_alloc_scanout(owner, slot, bytes, rmMemory, &context,
                                  &offset))
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->RmClient || slot >= NVX_OPENRM_SCANOUT_SLOTS ||
        !state->Scanout[slot].Size)
        return FALSE;
    *rmClient = state->RmClient;
    *allocationBytes = state->Scanout[slot].Size;
    return TRUE;
}

NV_STATUS nvx_openrm_share_scanout_object_to_client(
    PNVX_DEVICE_EXTENSION owner, NvU32 sourceClient, NvU32 sourceMemory,
    NvU32 targetClient)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NvU32 slot;
    NVOS57_PARAMETERS share;

    if (!owner || !owner->OpenRmLifecycleState || !targetClient ||
        !sourceClient || !sourceMemory)
        return NV_ERR_INVALID_ARGUMENT;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->RmClient || sourceClient != state->RmClient)
        return NV_ERR_INVALID_CLIENT;
    for (slot = 0; slot < NVX_OPENRM_SCANOUT_SLOTS; ++slot) {
        if (state->Scanout[slot].Memory == sourceMemory &&
            state->Scanout[slot].Size)
            break;
    }
    if (slot == NVX_OPENRM_SCANOUT_SLOTS && state->Segment.Memory == sourceMemory &&
        state->Segment.Size)
        slot = 0;
    if (slot == NVX_OPENRM_SCANOUT_SLOTS) {
        LogStr("NVX [OPENRM]: NVKMS source object is not scanout; source=");
        LogHex(sourceMemory);LogStr(" slot0=");
        LogHex(state->Scanout[0].Memory);LogStr(" slot1=");
        LogHex(state->Scanout[1].Memory);LogStr("\n");
        return NV_ERR_OBJECT_NOT_FOUND;
    }

    VideoPortZeroMemory(&share, sizeof(share));
    share.hClient = sourceClient;
    share.hObject = sourceMemory;
    share.sharePolicy.target = targetClient;
    share.sharePolicy.type = RS_SHARE_TYPE_CLIENT;
    RS_ACCESS_MASK_ADD(&share.sharePolicy.accessMask, RS_ACCESS_DUP_OBJECT);
    Nv04ShareKernel(&share);
    if (share.status != NV_OK) {
        LogStr("NVX [OPENRM]: NVKMS scanout share failed status=");
        LogHex(share.status);LogStr(" client=");LogHex(targetClient);
        LogStr(" object=");LogHex(sourceMemory);LogStr("\n");
    }
    return share.status;
}

/* Grant only the current graphics process the RM right needed to duplicate
 * this kernel-owned local-memory object. The caller must first verify that
 * token belongs to the current process; user mode receives no kernel client
 * handle except through this operation. */
BOOLEAN nvx_openrm_share_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
                                 NvU32 processId, NvU32 *sourceClient,
                                 NvU32 *sourceMemory, NvU64 *bytes)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVX_OPENRM_SCANOUT *scanout;
    NVOS57_PARAMETERS share;

    if (sourceClient) *sourceClient = 0;
    if (sourceMemory) *sourceMemory = 0;
    if (bytes) *bytes = 0;
    if (!owner || !owner->OpenRmLifecycleState || !processId ||
        slot >= NVX_OPENRM_SCANOUT_SLOTS || !sourceClient ||
        !sourceMemory || !bytes)
        return FALSE;

    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    scanout = &state->Scanout[slot];
    if (!state->RmClient || !scanout->Memory || !scanout->Size)
        return FALSE;

    VideoPortZeroMemory(&share, sizeof(share));
    share.hClient = state->RmClient;
    share.hObject = scanout->Memory;
    share.sharePolicy.target = processId;
    share.sharePolicy.type = RS_SHARE_TYPE_PID;
    RS_ACCESS_MASK_ADD(&share.sharePolicy.accessMask, RS_ACCESS_DUP_OBJECT);
    Nv04ShareKernel(&share);
    if (share.status != NV_OK)
        return FALSE;

    *sourceClient = state->RmClient;
    *sourceMemory = scanout->Memory;
    *bytes = scanout->Size;
    return TRUE;
}

/* Allocate (once) the WDDM video-memory segment. Same RM contract as
 * nvx_openrm_alloc_scanout (NVKMS PRIMARY pitch surface, contiguous, GPU
 * cache off) but independent of the XP per-mode scanout slots. */
BOOLEAN nvx_openrm_alloc_segment(PNVX_DEVICE_EXTENSION owner, NvU64 bytes,
                                 NvU32 *client, NvU32 *memoryHandle,
                                 NvU64 *gpuVa, NvU64 *barOffset, PVOID *cpu)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NV_MEMORY_ALLOCATION_PARAMS mp;
    NvHandle memory;
    NV_STATUS st;
    int pass = 0;

    if (!owner || !owner->OpenRmLifecycleState || !bytes || !client ||
        !memoryHandle || !gpuVa || !barOffset || !cpu || !owner->Bar1Length) {
        static volatile LONG segArgLog;
        if (owner && __sync_fetch_and_add(&segArgLog, 1) < 6) {
            LogStr("NVX [OPENRM]: WDDM segment args state=");LogHex(owner->OpenRmLifecycleState != NULL);
            LogStr(" bar1Len=");LogHex(owner->Bar1Length);LogStr(" bytes=");LogHex(bytes);LogStr("\n");
        }
        return FALSE;
    }
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (state->Segment.Memory) {
        if (state->Segment.Size < bytes) return FALSE;
        goto report;
    }
    if (!state->RmApi || !state->RmApi->AllocWithHandle || !state->RmApi->Free ||
        !owner->GspVaSpaceHandle || !state->RmApi->Map || bytes > owner->Bar1Length) {
        static volatile LONG segGuardLog;
        if (__sync_fetch_and_add(&segGuardLog, 1) < 6) {
            LogStr("NVX [OPENRM]: WDDM segment guard api=");LogHex(state->RmApi != NULL);
            LogStr(" vaSpace=");LogHex(owner->GspVaSpaceHandle);
            LogStr(" bar1Len=");LogHex(owner->Bar1Length);LogStr(" bytes=");LogHex(bytes);LogStr("\n");
        }
        return FALSE;
    }
retry_alloc:
    memory = nvx_openrm_next_display_handle(state);
    if (!memory) return FALSE;
    VideoPortZeroMemory(&mp, sizeof(mp));
    mp.owner = 0xDCBAU; /* NVKMS_RM_HEAP_ID */
    mp.type = NVOS32_TYPE_PRIMARY;
    mp.size = bytes;
    mp.attr = DRF_DEF(OS32, _ATTR, _FORMAT, _PITCH) |
              DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
              DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS);
    mp.attr2 = DRF_DEF(OS32, _ATTR2, _GPU_CACHEABLE, _NO);
    mp.alignment = 0x1000U;
    mp.flags = NVOS32_ALLOC_FLAGS_ALIGNMENT_FORCE |
               (pass ? NVOS32_ALLOC_FLAGS_FORCE_MEM_GROWS_DOWN : NVOS32_ALLOC_FLAGS_FORCE_MEM_GROWS_UP);
    st = state->RmApi->AllocWithHandle(state->RmApi, state->RmClient, state->RmDevice,
                                       memory, NV01_MEMORY_LOCAL_USER, &mp, sizeof(mp));
    if (st != NV_OK) {
        LogStr("NVX [OPENRM]: WDDM segment alloc status=");LogHex(st);
        LogStr(" bytes=");LogHex(bytes);LogStr("\n");
        return FALSE;
    }
    /* mp.offset is a framebuffer offset (the FB is GBs, BAR1 only 256 MB): RM maps the range into BAR1 on demand, so only the size is checked here */
    if (mp.size < bytes) {
        LogStr("NVX [OPENRM]: WDDM segment outside BAR1 offset=");LogHex(mp.offset);
        LogStr(" size=");LogHex(mp.size);LogStr(" bytes=");LogHex(bytes);
        LogStr(" bar1Len=");LogHex(owner->Bar1Length);LogStr("\n");
        (void)state->RmApi->Free(state->RmApi, state->RmClient, memory);
        if (pass++ == 0) goto retry_alloc;   /* grows-up landed past BAR1: try the other end of the heap */
        return FALSE;
    }
    {
        NvHandle vaMem = nvx_openrm_next_display_handle(state);
        NV_MEMORY_VIRTUAL_ALLOCATION_PARAMS vp = {0};
        NvU64 va = 0;
        vp.hVASpace = owner->GspVaSpaceHandle;
        if (!vaMem ||
            state->RmApi->AllocWithHandle(state->RmApi, state->RmClient, state->RmDevice,
                vaMem, NV01_MEMORY_VIRTUAL, &vp, sizeof(vp)) != NV_OK ||
            nvx_rmapi_map(state->RmApi, state->RmClient, state->RmDevice, vaMem,
                memory, 0, bytes, 0, &va) != NV_OK || !va) {
            LogStr("NVX [OPENRM]: WDDM segment GPU VA map failed\n");
            (void)state->RmApi->Free(state->RmApi, state->RmClient, memory);
            return FALSE;
        }
        state->SegmentGpuVa = va;
    }
    state->Segment.Memory = memory;
    state->Segment.Offset = mp.offset;
    state->Segment.Size = bytes;
    if (!nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle, memory, 0, bytes,
                                &state->Segment.CpuMapped))
        state->Segment.CpuMapped = NULL;
    LogStr("NVX [OPENRM]: WDDM segment memory=");LogHex(memory);
    LogStr(" bytes=");LogHex(bytes);LogStr(" BAR1 offset=");LogHex(mp.offset);
    LogStr(" gpuVa=");LogHex(state->SegmentGpuVa);LogStr("\n");
report:
    if (!state->Segment.CpuMapped) return FALSE;
    *client = state->RmClient;
    *memoryHandle = state->Segment.Memory;
    *gpuVa = state->SegmentGpuVa;
    *barOffset = state->Segment.Offset;
    *cpu = state->Segment.CpuMapped;
    return TRUE;
}

NvU64 nvx_openrm_segment_gpu_va(PNVX_DEVICE_EXTENSION owner, NvU64 *size)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    if (size) *size = 0;
    if (!owner || !owner->OpenRmLifecycleState) return 0;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->Segment.Memory) return 0;
    if (size) *size = state->Segment.Size;
    return state->SegmentGpuVa;
}

static NvBool nvx_openrm_alloc_evo_buffer(
    PNVX_DEVICE_EXTENSION owner, NVX_OPENRM_LIFECYCLE_STATE *state,
    NvHandle *memory, NvHandle *context, void **cpu, NvBool notifier,
    NvBool coherentAllowed, NvBool noncoherentAllowed)
{
    NV_MEMORY_ALLOCATION_PARAMS memoryParams;
    NV_CONTEXT_DMA_ALLOCATION_PARAMS contextParams;
    NvU32 contextFlags;

    if (!owner || !state || !memory || !context || !cpu ||
        !state->RmApi || !state->RmApi->AllocWithHandle)
        return NV_FALSE;
    if (!coherentAllowed && !noncoherentAllowed)
        return NV_FALSE;

    *memory = nvx_openrm_next_display_handle(state);
    *context = 0;
    *cpu = NULL;
    if (!*memory) {
        *memory = 0;
        return NV_FALSE;
    }

    VideoPortZeroMemory(&memoryParams, sizeof(memoryParams));
    memoryParams.owner = NVX_OPENRM_EVO_HEAP_ID;
    memoryParams.size = NVX_OPENRM_EVO_BUFFER_BYTES;
    memoryParams.attr =
        DRF_DEF(OS32, _ATTR, _LOCATION, _PCI) |
        DRF_DEF(OS32, _ATTR, _PHYSICALITY, _NONCONTIGUOUS) |
        DRF_DEF(OS32, _ATTR, _FORMAT, _PITCH);
    if (noncoherentAllowed)
        memoryParams.attr |= DRF_DEF(OS32, _ATTR, _COHERENCY, _WRITE_COMBINE);
    else if (coherentAllowed)
        memoryParams.attr |= DRF_DEF(OS32, _ATTR, _COHERENCY, _WRITE_BACK);
    else
        return NV_FALSE;
    memoryParams.attr2 =
        DRF_DEF(OS32, _ATTR2, _GPU_CACHEABLE, _NO) |
        DRF_DEF(OS32, _ATTR2, _NISO_DISPLAY, _YES);
    if (state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
            state->RmDevice, *memory, NV01_MEMORY_SYSTEM, &memoryParams,
            sizeof(memoryParams)) != NV_OK) {
        *memory = 0;
        *context = 0;
        return NV_FALSE;
    }

    if (!nvx_openrm_core_map_cpu(owner, owner->GspDeviceHandle, *memory,
            0, NVX_OPENRM_EVO_BUFFER_BYTES, cpu))
        return NV_FALSE;

    *context = nvx_openrm_next_display_handle(state);
    if (!*context)
        return NV_FALSE;

    contextFlags = DRF_DEF(OS03, _FLAGS, _ACCESS, _READ_WRITE) |
        DRF_DEF(OS03, _FLAGS, _HASH_TABLE, _DISABLE);
    if (noncoherentAllowed)
        contextFlags |= DRF_DEF(OS03, _FLAGS, _CACHE_SNOOP, _DISABLE);
    else
        contextFlags |= DRF_DEF(OS03, _FLAGS, _CACHE_SNOOP, _ENABLE);
    if (notifier)
        contextFlags |= DRF_DEF(OS03, _FLAGS, _TYPE, _NOTIFIER);

    VideoPortZeroMemory(&contextParams, sizeof(contextParams));
    /* Match NVKMS nvRmAllocEvoDma(): the context DMA is allocated against the
     * device handle, with hSubDevice left at zero for RM's default routing. */
    contextParams.flags = contextFlags;
    contextParams.hMemory = *memory;
    contextParams.offset = 0;
    contextParams.limit = NVX_OPENRM_EVO_BUFFER_BYTES - 1;
    if (state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
            state->RmDevice, *context, NV01_CONTEXT_DMA, &contextParams,
            sizeof(contextParams)) != NV_OK) {
        *context = 0;
        return NV_FALSE;
    }

    VideoPortZeroMemory(*cpu, NVX_OPENRM_EVO_BUFFER_BYTES);
    __sync_synchronize();
    return NV_TRUE;
}

static NvBool nvx_openrm_get_display_dma_coherency(
    NVX_OPENRM_LIFECYCLE_STATE *state, NvBool *coherent, NvBool *noncoherent)
{
    NV2080_CTRL_BUS_GET_INFO_PARAMS params;
    NV2080_CTRL_BUS_INFO info[2];

    if (!state || !state->RmApi || !state->RmApi->Control || !coherent ||
        !noncoherent)
        return NV_FALSE;
    VideoPortZeroMemory(&params, sizeof(params));
    VideoPortZeroMemory(info, sizeof(info));
    info[0].index = NV2080_CTRL_BUS_INFO_INDEX_COHERENT_DMA_FLAGS;
    info[1].index = NV2080_CTRL_BUS_INFO_INDEX_NONCOHERENT_DMA_FLAGS;
    params.busInfoListSize = 2;
    params.busInfoList = NV_PTR_TO_NvP64(info);
    if (state->RmApi->Control(state->RmApi, state->RmClient,
            state->RmSubdevice, NV2080_CTRL_CMD_BUS_GET_INFO,
            &params, sizeof(params)) != NV_OK)
        return NV_FALSE;

    *coherent = FLD_TEST_DRF(2080_CTRL_BUS_INFO, _COHERENT_DMA_FLAGS,
        _CTXDMA, _TRUE, info[0].data);
    *noncoherent = FLD_TEST_DRF(2080_CTRL_BUS_INFO, _NONCOHERENT_DMA_FLAGS,
        _CTXDMA, _TRUE, info[1].data);
    return *coherent || *noncoherent;
}

/* nvkms obtains the usable-window count from the per-device display
 * capabilities object, rather than assuming a fixed number of windows. */
static NvBool nvx_openrm_get_evo_window_count(
    PNVX_DEVICE_EXTENSION owner, NVX_OPENRM_LIFECYCLE_STATE *state,
    NvU32 *windowCount, NvU32 *headMask)
{
    NvU32 capsClass, capsHandle, windowBits, i;
    void *capsCpu = NULL;
    NvBool allocated = NV_FALSE, mapped = NV_FALSE;
    NvBool success = NV_FALSE, sawUnused = NV_FALSE;

    if (windowCount) *windowCount = 0;
    if (headMask) *headMask = 0;
    if (!owner || !state || !windowCount || !headMask || !state->RmApi ||
        !state->RmApi->AllocWithHandle || !state->RmApi->Free ||
        !owner->GspSubdeviceHandle || !state->RmDispApi)
        return NV_FALSE;

    switch (owner->OpenRmDisplayCoreClass) {
    case NVC77D_CORE_CHANNEL_DMA:
    case NVC67D_CORE_CHANNEL_DMA:
        capsClass = NVC673_DISP_CAPABILITIES;
        break;
    case NVC57D_CORE_CHANNEL_DMA:
        capsClass = NVC573_DISP_CAPABILITIES;
        break;
    case NVC37D_CORE_CHANNEL_DMA:
        capsClass = NVC373_DISP_CAPABILITIES;
        break;
    default:
        return NV_FALSE;
    }

    capsHandle = nvx_openrm_next_display_handle(state);
    if (!capsHandle) {
        LogStr("NVX [OPENRM-EVO]: capabilities handle generation failed.\n");
        return NV_FALSE;
    }
    {
        NV_STATUS rmStatus = state->RmApi->AllocWithHandle(state->RmApi,
            state->RmClient, state->RmDispApi, capsHandle, capsClass,
            NULL, 0);
        if (rmStatus != NV_OK) {
            LogStr("NVX [OPENRM-EVO]: capabilities object allocation status=");
            LogHex(rmStatus);LogStr(" class=");LogHex(capsClass);LogStr("\n");
            return NV_FALSE;
        }
    }
    allocated = NV_TRUE;

    if (!nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle,
            capsHandle, 0, NVX_OPENRM_EVO_BUFFER_BYTES, &capsCpu)) {
        LogStr("NVX [OPENRM-EVO]: capabilities object map failed.\n");
        goto done;
    }
    mapped = NV_TRUE;

    /* C3/C5/C6 capability layouts share SYS_CAPB at byte offset 0x4.
     * Upstream's C5/C6 parser uses these bits to count usable windows. */
    *headMask = ((volatile const NvU32 *)capsCpu)[NVC573_SYS_CAP / 4] & 0xffU;
    windowBits = ((volatile const NvU32 *)capsCpu)[NVC573_SYS_CAPB / 4];
    LogStr("NVX [OPENRM-EVO]: raw capability heads=");LogHex(*headMask);
    LogStr(" windows=");LogHex(windowBits);LogStr("\n");
    for (i = 0; i < NVC573_SYS_CAPB_WINDOW_EXISTS__SIZE_1; ++i) {
        NvBool exists = (windowBits & (1U << i)) != 0;
        if (!exists) {
            sawUnused = NV_TRUE;
            continue;
        }
        if (sawUnused) {
            LogStr("NVX [OPENRM-EVO]: noncontiguous usable window bit=");
            LogHex(i);LogStr("\n");
            goto done;
        }
        ++*windowCount;
    }
    success = *windowCount != 0 && *headMask != 0;
    if (!success)
        LogStr("NVX [OPENRM-EVO]: capabilities contain no usable heads/windows.\n");

done:
    if (mapped && !nvx_openrm_core_unmap_cpu(owner,
            owner->GspSubdeviceHandle, capsHandle, capsCpu))
        success = NV_FALSE;
    if (allocated && !nvx_openrm_core_free(owner,
            state->RmDispApi, capsHandle))
        success = NV_FALSE;
    if (!success)
        *windowCount = 0;
    if (!success)
        *headMask = 0;
    return success;
}

/* Publish one method stream and keep that channel serialized until its GET
 * retires. This begin/wait split lets a C3 update publish the core first and
 * then all interlocked window streams before waiting, as upstream EvoUpdateC3
 * does with one NVEvoUpdateState. */
static BOOLEAN nvx_openrm_begin_evo(PNVX_DEVICE_EXTENSION owner, NvU32 index,
                                    const NvU32 *packet, NvU32 dwordCount,
                                    NvU32 *publishedPut)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVX_OPENRM_EVO_CHANNEL *channel;
    volatile NvU32 *control;
    NvU32 cursor, newPut;
    LONG oldLock;

    if (!owner || !owner->OpenRmLifecycleState || !packet || !dwordCount ||
        !publishedPut ||
        index >= NVX_OPENRM_MAX_EVO_CHANNELS)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (index >= state->EvoChannelCount)
        return FALSE;
    channel = &state->Evo[index];
    if (!channel->Channel || !channel->PushCpu || !channel->ControlCpu ||
        dwordCount >= NVX_OPENRM_EVO_BUFFER_BYTES / sizeof(NvU32))
        return FALSE;

    /* Accept only complete incrementing EVO method packets. */
    for (cursor = 0; cursor < dwordCount;) {
        NvU32 header = packet[cursor++];
        NvU32 count = (header >> 18) & 0x3ffU;
        if ((header >> 29) != 0 || !count || count > dwordCount - cursor)
            return FALSE;
        cursor += count;
    }

    oldLock = InterlockedCompareExchange(&state->EvoSubmitLock[index], 1, 0);
    if (oldLock != 0)
        return FALSE;

    control = (volatile NvU32 *)channel->ControlCpu;
    if (index == 0) {
        LogStr("NVX [OPENRM-EVO]: core channel initial PUT/GET=");
        LogHex(control[0]);LogStr("/");LogHex(control[1]);LogStr("\n");
    }
    if (control[1] != channel->PutBytes ||
        channel->PutBytes > NVX_OPENRM_EVO_BUFFER_BYTES ||
        dwordCount * sizeof(NvU32) >=
            NVX_OPENRM_EVO_BUFFER_BYTES - channel->PutBytes) {
        InterlockedExchange(&state->EvoSubmitLock[index], 0);
        return FALSE;
    }

    newPut = channel->PutBytes + dwordCount * sizeof(NvU32);
    VideoPortMoveMemory((NvU8 *)channel->PushCpu + channel->PutBytes,
                        (PVOID)packet, dwordCount * sizeof(NvU32));
    /* RM MapToCpu may expose cached pages. The legacy working display path
     * explicitly publishes pushbuffer stores before updating PUT; keep that
     * cache-coherency contract for RM-owned EVO allocations as well. */
    if (!NvxFlushDmaRange((NvU8 *)channel->PushCpu + channel->PutBytes,
                          dwordCount * sizeof(NvU32))) {
        InterlockedExchange(&state->EvoSubmitLock[index], 0);
        return FALSE;
    }
    control[0] = newPut;
    channel->PutBytes = newPut;
    *publishedPut = newPut;
    if (index == 0) {
        LogStr("NVX [OPENRM-EVO]: core stream submitted PUT/GET=");
        LogHex(control[0]);LogStr("/");LogHex(control[1]);LogStr(" dwords=");
        LogHex(dwordCount);LogStr("\n");
    }

    return TRUE;
}

static BOOLEAN nvx_openrm_wait_evo(PNVX_DEVICE_EXTENSION owner, NvU32 index,
                                   NvU32 publishedPut)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVX_OPENRM_EVO_CHANNEL *channel;
    volatile NvU32 *control;
    NvU32 i;

    if (!owner || !owner->OpenRmLifecycleState ||
        index >= NVX_OPENRM_MAX_EVO_CHANNELS)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (index >= state->EvoChannelCount)
        return FALSE;
    channel = &state->Evo[index];
    if (!channel->ControlCpu)
        return FALSE;
    control = (volatile NvU32 *)channel->ControlCpu;
    for (i = 0; i < 50000; ++i) {
        NvU32 get = control[1];
        if (get == publishedPut) {
            InterlockedExchange(&state->EvoSubmitLock[index], 0);
            LogStr("NVX [OPENRM-EVO]: method stream retired channel=");
            LogHex(index);LogStr(" PUT/GET=");LogHex(get);LogStr("\n");
            return TRUE;
        }
        VideoPortStallExecution(100);
    }
    InterlockedExchange(&state->EvoSubmitLock[index], 0);
    LogStr("NVX [OPENRM-EVO]: method stream GET timeout channel=");
    LogHex(index);LogStr(" PUT=");LogHex(publishedPut);LogStr("\n");
    return FALSE;
}

/* Submit an already encoded EVO method stream and wait for GET retirement. */
BOOLEAN nvx_openrm_submit_evo(PNVX_DEVICE_EXTENSION owner, NvU32 index,
                              const NvU32 *packet, NvU32 dwordCount)
{
    NvU32 publishedPut;
    return nvx_openrm_begin_evo(owner, index, packet, dwordCount,
                                &publishedPut) &&
           nvx_openrm_wait_evo(owner, index, publishedPut);
}

static NvBool nvx_openrm_append_evo_method(NvU32 *packet, NvU32 capacity,
                                            NvU32 *count, NvU32 method,
                                            NvU32 data)
{
    if (!packet || !count || (method & 3U) || *count > capacity - 2U)
        return NV_FALSE;
    /* EVO headers encode the byte-addressed method directly in bits 13:2.
     * Shift only when extracting the header's method field; shifting here
     * again targets a different register than the requested method. */
    packet[(*count)++] = (1U << 18) | method;
    packet[(*count)++] = data;
    return NV_TRUE;
}


/* Hardware cursor without NVKMS (Win98 native modeset path). Mirrors NVKMS
 * EvoSetCursorImageC3 (core channel: usage bounds, ctx-DMA, offset, control,
 * composition, UPDATE) and MoveCursorC3 (cursor immediate PIO channel). */
static NvBool nvx_openrm_evo_cursor_prepare(PNVX_DEVICE_EXTENSION owner,
    NVX_OPENRM_LIFECYCLE_STATE *state, NvU32 head, NvBool needSurface)
{
    if (!owner || !state || head >= 4U || !owner->OpenRmDisplayChannelsReady ||
        !(state->EvoHeadMask & (1U << head)) || !state->RmApi ||
        !state->RmApi->AllocWithHandle)
        return NV_FALSE;
    if (needSurface && !state->CursorContext) {
        NV_CONTEXT_DMA_ALLOCATION_PARAMS ctxParams;
        ULONG client = 0, mem = 0;
        PVOID cpu = NULL;
        NvHandle context;
        if (!state->CursorMemory) {
            if (!nvx_openrm_alloc_cursor_surface(owner, &client, &mem, &cpu))
                return NV_FALSE;
            state->CursorRmClient = client;
            state->CursorMemory = mem;
            state->CursorCpu = cpu;
        }
        context = nvx_openrm_next_display_handle(state);
        if (!context)
            return NV_FALSE;
        VideoPortZeroMemory(&ctxParams, sizeof(ctxParams));
        ctxParams.hSubDevice = owner->GspSubdeviceHandle;
        ctxParams.flags = DRF_DEF(OS03, _FLAGS, _MAPPING, _KERNEL) |
                          DRF_DEF(OS03, _FLAGS, _HASH_TABLE, _DISABLE) |
                          DRF_DEF(OS03, _FLAGS, _PTE_KIND, _PITCH);
        ctxParams.hMemory = state->CursorMemory;
        ctxParams.offset = 0;
        ctxParams.limit = 64U * 64U * 4U - 1U;
        if (state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                state->RmDevice, context, NV01_CONTEXT_DMA, &ctxParams,
                sizeof(ctxParams)) != NV_OK) {
            LogStr("NVX [CURSOR-EVO]: cursor ctx-DMA allocation failed\n");
            return NV_FALSE;
        }
        state->CursorContext = context;
    }
    if (!state->CursorPioCtl[head]) {
        NV50VAIO_CHANNELPIO_ALLOCATION_PARAMETERS pio;
        NvHandle handle = nvx_openrm_next_display_handle(state);
        /* Same core->cursor pairing as NVKMS (Ada C77D uses C67A). */
        NvU32 klass = (owner->OpenRmDisplayCoreClass == NVC67D_CORE_CHANNEL_DMA ||
                       owner->OpenRmDisplayCoreClass == NVC77D_CORE_CHANNEL_DMA) ?
            NVC67A_CURSOR_IMM_CHANNEL_PIO :
            owner->OpenRmDisplayCoreClass == NVC57D_CORE_CHANNEL_DMA ?
            NVC57A_CURSOR_IMM_CHANNEL_PIO : NVC37A_CURSOR_IMM_CHANNEL_PIO;
        void *ctl = NULL;
        if (!handle)
            return NV_FALSE;
        VideoPortZeroMemory(&pio, sizeof(pio));
        pio.channelInstance = (NvV32)head;
        if (state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
                state->RmDispApi, handle, klass, &pio, sizeof(pio)) != NV_OK) {
            LogStr("NVX [CURSOR-EVO]: cursor PIO channel allocation failed class=");
            LogHex(klass);LogStr("\n");
            return NV_FALSE;
        }
        if (!nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle, handle,
                0, sizeof(NVC57ADispCursorImmControlPio), &ctl) || !ctl) {
            LogStr("NVX [CURSOR-EVO]: cursor PIO map failed\n");
            return NV_FALSE;
        }
        state->CursorPio[head] = handle;
        state->CursorPioCtl[head] = (volatile NvU32 *)ctl;
        LogStr("NVX [CURSOR-EVO]: cursor channel ready head=");
        LogHex(head);LogStr(" class=");LogHex(klass);LogStr("\n");
    }
    return NV_TRUE;
}

BOOLEAN nvx_openrm_evo_cursor_image(PNVX_DEVICE_EXTENSION owner, ULONG head,
    const ULONG *argbPixels, ULONG width, ULONG height, BOOLEAN visible)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NvU32 packet[32], count = 0, y;
    NvBool haveImage = argbPixels && width && height;

    if (!owner || !owner->OpenRmLifecycleState)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!nvx_openrm_evo_cursor_prepare(owner, state, head,
            (NvBool)(visible || haveImage)))
        return FALSE;
    if (haveImage && state->CursorCpu) {
        NvU32 *dst = (NvU32 *)state->CursorCpu;
        NvU32 cw = width > 64U ? 64U : (NvU32)width;
        NvU32 ch = height > 64U ? 64U : (NvU32)height;
        VideoPortZeroMemory(dst, 64U * 64U * 4U);
        for (y = 0; y < ch; ++y)
            VideoPortMoveMemory(dst + y * 64U, (PVOID)(argbPixels + y * width), cw * 4U);
    }
#define CUR_ADD(m, d) do { if (!nvx_openrm_append_evo_method(packet, \
        (NvU32)(sizeof(packet) / sizeof(packet[0])), &count, (m), (d))) \
        return FALSE; } while (0)
    if (!(state->CursorBoundsMask & (1U << head))) {
        CUR_ADD(NVC37D_HEAD_SET_HEAD_USAGE_BOUNDS(head),
            DRF_DEF(C57D, _HEAD_SET_HEAD_USAGE_BOUNDS, _CURSOR, _USAGE_W256_H256) |
            DRF_DEF(C57D, _HEAD_SET_HEAD_USAGE_BOUNDS, _OLUT_ALLOWED, _TRUE) |
            DRF_DEF(C57D, _HEAD_SET_HEAD_USAGE_BOUNDS, _OUTPUT_SCALER_TAPS, _TAPS_2) |
            DRF_DEF(C57D, _HEAD_SET_HEAD_USAGE_BOUNDS, _UPSCALING_ALLOWED, _FALSE));
    }
    CUR_ADD(NVC37D_HEAD_SET_PRESENT_CONTROL_CURSOR(head),
        DRF_DEF(C37D, _HEAD_SET_PRESENT_CONTROL_CURSOR, _MODE, _MONO));
    CUR_ADD(NVC37D_HEAD_SET_CONTEXT_DMA_CURSOR(head, 0),
        visible ? state->CursorContext : 0U);
    CUR_ADD(NVC37D_HEAD_SET_CONTEXT_DMA_CURSOR(head, 1),
        visible ? state->CursorContext : 0U);
    CUR_ADD(NVC37D_HEAD_SET_OFFSET_CURSOR(head, 0), 0);
    CUR_ADD(NVC37D_HEAD_SET_OFFSET_CURSOR(head, 1), 0);
    CUR_ADD(NVC37D_HEAD_SET_CONTROL_CURSOR(head),
        visible ?
            (DRF_DEF(C37D, _HEAD_SET_CONTROL_CURSOR, _ENABLE, _ENABLE) |
             DRF_DEF(C37D, _HEAD_SET_CONTROL_CURSOR, _FORMAT, _A8R8G8B8) |
             DRF_DEF(C37D, _HEAD_SET_CONTROL_CURSOR, _SIZE, _W64_H64)) :
            (DRF_DEF(C37D, _HEAD_SET_CONTROL_CURSOR, _ENABLE, _DISABLE) |
             DRF_DEF(C37D, _HEAD_SET_CONTROL_CURSOR, _FORMAT, _A8R8G8B8)));
    CUR_ADD(NVC37D_HEAD_SET_CONTROL_CURSOR_COMPOSITION(head),
        DRF_NUM(C37D, _HEAD_SET_CONTROL_CURSOR_COMPOSITION, _K1, 255) |
        DRF_DEF(C37D, _HEAD_SET_CONTROL_CURSOR_COMPOSITION,
                _CURSOR_COLOR_FACTOR_SELECT, _K1) |
        DRF_DEF(C37D, _HEAD_SET_CONTROL_CURSOR_COMPOSITION,
                _VIEWPORT_COLOR_FACTOR_SELECT, _NEG_K1_TIMES_SRC) |
        DRF_DEF(C37D, _HEAD_SET_CONTROL_CURSOR_COMPOSITION, _MODE, _BLEND));
    CUR_ADD(NVC37D_SET_INTERLOCK_FLAGS, 0);
    CUR_ADD(NVC37D_SET_WINDOW_INTERLOCK_FLAGS, 0);
    CUR_ADD(NVC37D_UPDATE, NVC37D_UPDATE_RELEASE_ELV_TRUE |
        NVC37D_UPDATE_FLIP_LOCK_PIN_LOCK_PIN_NONE);
#undef CUR_ADD
    if (!nvx_openrm_submit_evo(owner, 0, packet, count)) {
        LogStr("NVX [CURSOR-EVO]: core cursor update failed\n");
        NvxGspLogDisplayChannelState(owner);
        return FALSE;
    }
    state->CursorBoundsMask |= 1U << head;
    {
        static volatile LONG cursorEvoLog;
        if (__sync_fetch_and_add(&cursorEvoLog, 1) < 6) {
            LogStr("NVX [CURSOR-EVO]: image head=");LogHex(head);
            LogStr(" visible=");LogHex(visible);
            LogStr(" size=");LogHex(width);LogStr("x");LogHex(height);LogStr("\n");
        }
    }
    return TRUE;
}

BOOLEAN nvx_openrm_evo_cursor_move(PNVX_DEVICE_EXTENSION owner, ULONG head,
                                   LONG x, LONG y)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    volatile NVC57ADispCursorImmControlPio *pio;
    NvU32 wait;

    if (!owner || !owner->OpenRmLifecycleState || head >= 4U)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->CursorPioCtl[head] || !(state->CursorBoundsMask & (1U << head)))
        return FALSE;
    pio = (volatile NVC57ADispCursorImmControlPio *)state->CursorPioCtl[head];
    for (wait = 0; wait < 10000U && !pio->Free; ++wait)
        VideoPortStallExecution(10U);
    if (!pio->Free)
        return FALSE;
    pio->SetCursorHotSpotPointOut[0] =
        ((NvU32)x & 0xffffU) | (((NvU32)y & 0xffffU) << 16);
    for (wait = 0; wait < 10000U && !pio->Free; ++wait)
        VideoPortStallExecution(10U);
    if (!pio->Free)
        return FALSE;
    pio->Update = DRF_DEF(C57A, _UPDATE, _FLIP_LOCK_PIN, _LOCK_PIN_NONE);
    return TRUE;
}

/* Program a single EDID detailed timing through RM-owned EVO channels. The
 * method set follows NVKMS EvoSetRasterParams3/EvoFlipC3Common and uses the
 * class headers shipped with OpenRM. Modes without an EDID detailed timing
 * are rejected until a timing generator is added. */
BOOLEAN nvx_openrm_program_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 head,
                                   NvU32 slot, NvU32 width, NvU32 height,
                                   NvU32 pitch,
                                   const NVX_DISPLAY_TIMING *requestedTiming)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NVX_OPENRM_SCANOUT *scanout;
    NVX_OPENRM_EVO_CHANNEL *core;
    const NVX_DISPLAY_TIMING *timing;
    NVX_EVO_RASTER raster;
    NvU32 window, windowChannel, windowPacket[32], packet[96], count, method;
    NvU32 windowPut, corePut, windowDwords;
    NvU32 coreClass, windowClass, output, minFrameIdle;
    NvU32 leading, trailing, windowMask;
    NvBool coreC57, windowC57, coreRetired, windowRetired;
    NvBool notifierFinished = NV_FALSE;
    volatile NvU32 *notifier;
    NvU32 i;
    NV0073_CTRL_SPECIFIC_GET_VALID_HEAD_WINDOW_ASSIGNMENT_PARAMS mapping;
    NvU32 mappingWindow;
    NvBool windowMappingChanged;
    NvU32 currentWindowOwner;
    NvBool dplibAttachBegun = NV_FALSE;

    if (!owner || !owner->OpenRmLifecycleState ||
        !owner->OpenRmDisplayChannelsReady || slot >= NVX_OPENRM_SCANOUT_SLOTS ||
        head >= 8 || head != slot || width < 640 || height < 480 ||
        width > 0x7fffU || height > 0x7fffU || (pitch & 63U) ||
        pitch < width * 2U)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    scanout = &state->Scanout[slot];
    timing = requestedTiming;
    coreClass = owner->OpenRmDisplayCoreClass;
    windowClass = owner->OpenRmDisplayWindowClass;
    coreC57 = coreClass == NVC57D_CORE_CHANNEL_DMA;
    windowC57 = windowClass == NVC57E_WINDOW_CHANNEL_DMA;
    if ((!coreC57 && coreClass != NVC67D_CORE_CHANNEL_DMA &&
         coreClass != NVC77D_CORE_CHANNEL_DMA) ||
        (!windowC57 && windowClass != NVC67E_WINDOW_CHANNEL_DMA) ||
        !scanout->Memory || !scanout->Context ||
        !owner->MonitorIds[head] || owner->MonitorSor[head] >= 4 ||
        !NvxIsDigitalSorProtocol(owner->MonitorProtocol[head]) ||
        !(state->EvoHeadMask & (1U << head)) ||
        !timing || timing->hActive != width || timing->vActive != height ||
        !NvxEncodeEvoRaster(timing, &raster))
        return FALSE;

    /* Use the same RM topology query as NVKMS. Flexible assignments map
     * channel windows 2n and 2n+1 to head n, as in EvoInitWindowMappingC5. */
    VideoPortZeroMemory(&mapping, sizeof(mapping));
    mapping.subDeviceInstance = 0;
    if (!state->RmApi || !state->RmApi->Control || !state->RmDisplay ||
        state->RmApi->Control(state->RmApi, state->RmClient,
            state->RmDisplay,
            NV0073_CTRL_CMD_SPECIFIC_GET_VALID_HEAD_WINDOW_ASSIGNMENT,
            &mapping, sizeof(mapping)) != NV_OK)
        return FALSE;
    window = 0xffffffffU;
    for (mappingWindow = 0; mappingWindow < state->EvoWindowCount &&
         mappingWindow < NV0073_CTRL_SPECIFIC_MAX_WINDOWS; ++mappingWindow) {
        NvU32 headMask = mapping.windowHeadMask[mappingWindow];
        if (headMask == NV0073_CTRL_SPECIFIC_FLEXIBLE_HEAD_WINDOW_ASSIGNMENT)
            headMask = 1U << (mappingWindow >> 1);
        if (headMask & (1U << head)) {
            window = mappingWindow;
            break;
        }
    }
    if (window == 0xffffffffU)
        return FALSE;
    if (window >= state->EvoWindowCount)
        return FALSE;
    windowChannel = 1U + 2U * window;
    if (windowChannel >= state->EvoChannelCount ||
        state->Evo[windowChannel].ClassId != windowClass)
        return FALSE;
    core = &state->Evo[0];
    if (!core->NotifierCpu || !core->NotifierContext)
        return FALSE;

    windowMappingChanged = FALSE;
    if (!owner->Bar0MmioVirtual)
        return FALSE;
    {
        volatile NvU32 *bar0 = (volatile NvU32 *)owner->Bar0MmioVirtual;
        currentWindowOwner = VideoPortReadRegisterUlong((PULONG)
            (bar0 + ((0x681000U + window * 0x80U) / sizeof(NvU32)))) & 0xfU;
        windowMappingChanged = currentWindowOwner != head;
    }
    /* NVKMS keeps connector detach/attach in one modeset update state. Never
     * steal a window from a different head; an unassigned window can be
     * attached directly in the modeset transaction below. */
    if (windowMappingChanged && currentWindowOwner != 0xfU) {
        LogStr("NVX [OPENRM-EVO]: selected window belongs to another head owner=");
        LogHex(currentWindowOwner);LogStr(" requestedHead=");LogHex(head);
        LogStr(" window=");LogHex(window);LogStr("\n");
        return FALSE;
    }
    /* NVKMS computes this from raster blanking and viewport overscan. With
     * native 1:1 output, overscan and output adjustment are both zero. */
    leading = (raster.blankEnd >> 16) + 1U;
    trailing = timing->vTotal - leading - height;
    if (leading < 2 || leading > 0x7fffU || trailing > 0x7fffU)
        return FALSE;
    minFrameIdle = leading | (trailing << 16);

    /* Configure the window surface and arm its update against the core. */
    count = 0;
#define NVX_WIN_METHOD(c57, c67) (windowC57 ? (c57) : (c67))
#define NVX_WIN_ADD(m, d) do { if (!nvx_openrm_append_evo_method(windowPacket, \
        (NvU32)(sizeof(windowPacket) / sizeof(windowPacket[0])), &count, (m), (d))) \
        return FALSE; } while (0)
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_PRESENT_CONTROL,
                               NVC67E_SET_PRESENT_CONTROL), 0);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_CONTEXT_DMA_ISO(0),
                               NVC67E_SET_CONTEXT_DMA_ISO(0)), scanout->Context);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_OFFSET(0),
                               NVC67E_SET_OFFSET(0)), 0);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_SIZE, NVC67E_SET_SIZE),
                (height << 16) | width);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_SIZE_IN, NVC67E_SET_SIZE_IN),
                (height << 16) | width);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_SIZE_OUT, NVC67E_SET_SIZE_OUT),
                (height << 16) | width);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_STORAGE, NVC67E_SET_STORAGE),
                windowC57 ? (1U << 4) : 0U);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_PARAMS, NVC67E_SET_PARAMS),
                (width && pitch < width * 4U) ?
                    (windowC57 ? NVC57E_SET_PARAMS_FORMAT_R5G6B5 :
                                 NVC67E_SET_PARAMS_FORMAT_R5G6B5) :
                    (windowC57 ? NVC57E_SET_PARAMS_FORMAT_A8R8G8B8 :
                                 NVC67E_SET_PARAMS_FORMAT_A8R8G8B8));
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_PLANAR_STORAGE(0),
                               NVC67E_SET_PLANAR_STORAGE(0)), pitch >> 6);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_PLANAR_STORAGE(1),
                               NVC67E_SET_PLANAR_STORAGE(1)), 0);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_PLANAR_STORAGE(2),
                               NVC67E_SET_PLANAR_STORAGE(2)), 0);
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_SET_INTERLOCK_FLAGS,
                               NVC67E_SET_INTERLOCK_FLAGS),
        windowMappingChanged ? 0U :
        (windowC57 ? NVC57E_SET_INTERLOCK_FLAGS_INTERLOCK_WITH_CORE_ENABLE :
                     NVC67E_SET_INTERLOCK_FLAGS_INTERLOCK_WITH_CORE_ENABLE));
    /* UPDATE's low bit is RELEASE_ELV; its flip-lock pin is bits 8:4.
     * With no external flip lock, upstream programs PIN_NONE (zero). */
    NVX_WIN_ADD(NVX_WIN_METHOD(NVC57E_UPDATE, NVC67E_UPDATE),
        (windowC57 ? NVC57E_UPDATE_RELEASE_ELV_TRUE :
                     NVC67E_UPDATE_RELEASE_ELV_TRUE) |
        (windowC57 ? NVC57E_UPDATE_FLIP_LOCK_PIN_LOCK_PIN_NONE :
                     NVC67E_UPDATE_FLIP_LOCK_PIN_LOCK_PIN_NONE));
#undef NVX_WIN_ADD
#undef NVX_WIN_METHOD
    windowDwords = count;

    /* Core raster/output transaction. Match NVKMS' C5/C6 field encoding. */
    count = 0;
#define NVX_CORE_METHOD(name) (coreC57 ? NVC57D_##name : NVC67D_##name)
#define NVX_CORE_ADD(m, d) do { if (!nvx_openrm_append_evo_method(packet, \
        (NvU32)(sizeof(packet) / sizeof(packet[0])), &count, (m), (d))) \
        return FALSE; } while (0)
    if (coreC57) {
        output = NVC57D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_CRC_MODE_COMPLETE_RASTER |
            (NVC57D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_PIXEL_DEPTH_BPP_24_444 << 4) |
            (NVC57D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_EXT_PACKET_WIN_NONE << 26);
        if (!(timing->flags & 2U))
            output |= NVC57D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_HSYNC_POLARITY_NEGATIVE_TRUE << 2;
        if (!(timing->flags & 4U))
            output |= NVC57D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_VSYNC_POLARITY_NEGATIVE_TRUE << 3;
    } else {
        output = NVC67D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_CRC_MODE_COMPLETE_RASTER |
            (NVC67D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_PIXEL_DEPTH_BPP_24_444 << 4) |
            (NVC67D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_EXT_PACKET_WIN_NONE << 26);
        if (!(timing->flags & 2U))
            output |= NVC67D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_HSYNC_POLARITY_NEGATIVE_TRUE << 2;
        if (!(timing->flags & 4U))
            output |= NVC67D_HEAD_SET_CONTROL_OUTPUT_RESOURCE_VSYNC_POLARITY_NEGATIVE_TRUE << 3;
    }
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_PROCAMP(head)), 0);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_CONTROL_OUTPUT_RESOURCE(head)), output);
    if (windowMappingChanged) {
        method = coreC57 ? NVC57D_WINDOW_SET_CONTROL(window) :
                           NVC67D_WINDOW_SET_CONTROL(window);
        NVX_CORE_ADD(method, head);
    }
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_CONTROL(head)), 0);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_PIXEL_CLOCK_FREQUENCY(head)), timing->pixelClockHz);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_PIXEL_CLOCK_CONFIGURATION(head)), 0);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_DISPLAY_ID(head, 0)), owner->MonitorIds[head]);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_PIXEL_CLOCK_FREQUENCY_MAX(head)), timing->pixelClockHz);
    /* Match NVKMS EvoSetViewportInOutC5: 1:1 scale bounds and two-tap
     * output scaler. The C67D head usage method must not advertise LUT
     * encodings copied from another class; those bits describe C57D fields. */
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_CONTROL_OUTPUT_SCALER(head)),
        NVC67D_HEAD_SET_CONTROL_OUTPUT_SCALER_VERTICAL_TAPS_TAPS_2 |
        (NVC67D_HEAD_SET_CONTROL_OUTPUT_SCALER_HORIZONTAL_TAPS_TAPS_2 << 4));
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_MAX_OUTPUT_SCALE_FACTOR(head)),
        (0x400U << 16) | 0x400U);
    /* Match NVKMS SetScalingUsageBoundsOneWindow5 for a 1:1 viewport.
     * It programs fixed-point 1.0 input scales and a conservative fetched
     * pixel bound before the window update is validated by NVDisplay. */
    if (coreC57) {
        NVX_CORE_ADD(NVC57D_WINDOW_SET_MAX_INPUT_SCALE_FACTOR(window),
                     0x04000400U);
        NVX_CORE_ADD(NVC57D_WINDOW_SET_WINDOW_USAGE_BOUNDS(window),
            DRF_DEF(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS, _ILUT_ALLOWED, _TRUE) |
            DRF_DEF(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS, _TMO_LUT_ALLOWED, _TRUE) |
            DRF_NUM(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                    _MAX_PIXELS_FETCHED_PER_LINE, width + 22U) |
            DRF_DEF(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                    _INPUT_SCALER_TAPS, _TAPS_2) |
            DRF_DEF(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                    _UPSCALING_ALLOWED, _FALSE));
    } else {
        NVX_CORE_ADD(NVC67D_WINDOW_SET_MAX_INPUT_SCALE_FACTOR(window),
                     0x04000400U);
        NVX_CORE_ADD(NVC67D_WINDOW_SET_WINDOW_USAGE_BOUNDS(window),
            DRF_DEF(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS, _ILUT_ALLOWED, _TRUE) |
            DRF_DEF(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS, _TMO_LUT_ALLOWED, _TRUE) |
            DRF_NUM(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                    _MAX_PIXELS_FETCHED_PER_LINE, width + 22U) |
            DRF_DEF(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                    _INPUT_SCALER_TAPS, _TAPS_2) |
            DRF_DEF(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                    _UPSCALING_ALLOWED, _FALSE));
    }
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_VIEWPORT_POINT_IN(head)), 0);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_VIEWPORT_SIZE_IN(head)), (height << 16) | width);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_VIEWPORT_SIZE_OUT(head)), (height << 16) | width);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_VIEWPORT_POINT_OUT_ADJUST(head)), 0);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_OVERSCAN_COLOR(head)), 0);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_RASTER_SIZE(head)), raster.size);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_RASTER_SYNC_END(head)), raster.syncEnd);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_RASTER_BLANK_END(head)), raster.blankEnd);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_RASTER_BLANK_START(head)), raster.blankStart);
    NVX_CORE_ADD(NVX_CORE_METHOD(HEAD_SET_MIN_FRAME_IDLE(head)), minFrameIdle);
    if (coreC57)
        method = NVC57D_SOR_SET_CONTROL(owner->MonitorSor[head]);
    else
        method = NVC67D_SOR_SET_CONTROL(owner->MonitorSor[head]);
    NVX_CORE_ADD(method, (owner->MonitorProtocol[head] << 8) | (1U << head));
    NVX_CORE_ADD(NVX_CORE_METHOD(SET_CONTEXT_DMA_NOTIFIER), core->NotifierContext);
    NVX_CORE_ADD(NVX_CORE_METHOD(SET_NOTIFIER_CONTROL),
        coreC57 ?
            (DRF_DEF(C57D, _SET_NOTIFIER_CONTROL, _MODE, _WRITE) |
             DRF_DEF(C57D, _SET_NOTIFIER_CONTROL, _NOTIFY, _ENABLE)) :
            (DRF_DEF(C67D, _SET_NOTIFIER_CONTROL, _MODE, _WRITE) |
             DRF_DEF(C67D, _SET_NOTIFIER_CONTROL, _NOTIFY, _ENABLE)));
    NVX_CORE_ADD(NVX_CORE_METHOD(SET_INTERLOCK_FLAGS), 0);
    windowMask = 1U << window;
    NVX_CORE_ADD(NVX_CORE_METHOD(SET_WINDOW_INTERLOCK_FLAGS),
                 windowMappingChanged ? 0U : windowMask);
    /* Match NVKMS UpdateCoreC3/C5: release ELV with no flip-lock pin. */
    NVX_CORE_ADD(NVX_CORE_METHOD(UPDATE),
        (coreC57 ? NVC57D_UPDATE_RELEASE_ELV_TRUE :
                   NVC67D_UPDATE_RELEASE_ELV_TRUE) |
        (coreC57 ? NVC57D_UPDATE_FLIP_LOCK_PIN_LOCK_PIN_NONE :
                   NVC67D_UPDATE_FLIP_LOCK_PIN_LOCK_PIN_NONE));
#undef NVX_CORE_ADD
#undef NVX_CORE_METHOD

    /* Linux NVKMS calls DPLib attach before its EVO update. DPLib owns DP
       link training, bandwidth validation, and DP_CONFIG_STREAM ordering. */
    if (NvxIsDisplayPortProtocol(owner->MonitorProtocol[head])) {
        if (!nvx_dplib_attach_begin(owner, owner->MonitorIds[head], head,
                                    timing)) {
            LogStr("NVX [OPENRM-DP]: upstream DPLib rejected attach/mode.\n");
            return FALSE;
        }
        dplibAttachBegun = NV_TRUE;
    }

    notifier = (volatile NvU32 *)core->NotifierCpu;
    notifier[0] = 0;
    if (!NvxFlushDmaRange((PVOID)notifier, NV_DISP_NOTIFIER_SIZEOF))
        goto dplib_cancel;
    /* On a changed owner, NVKMS decouples the flip: commit the core modeset
     * and mapping first, wait for its completion notifier, then submit the
     * window update. Publishing both updates together can raise a window
     * invalid-usage exception before the core activates the new owner. */
    if (!nvx_openrm_begin_evo(owner, 0, packet, count, &corePut))
        goto dplib_cancel;
    if (windowMappingChanged) {
        if (!nvx_openrm_wait_evo(owner, 0, corePut)) {
            LogStr("NVX [OPENRM-EVO]: core modeset channel did not retire before window flip.\n");
            NvxGspLogDisplayChannelState(owner);
            goto dplib_cancel;
        }
        for (i = 0; i < 50000; ++i) {
            NvU32 value;
            if (!NvxFlushDmaRange((PVOID)notifier,
                                  NV_DISP_NOTIFIER_SIZEOF))
                goto dplib_cancel;
            value = notifier[0];
            if (((value >> 30) & 3U) ==
                NV_DISP_NOTIFIER__0_STATUS_FINISHED) {
                notifierFinished = NV_TRUE;
                break;
            }
            VideoPortStallExecution(100);
        }
        if (!notifierFinished) {
            LogStr("NVX [OPENRM-EVO]: core modeset notifier timed out before window flip.\n");
            NvxGspLogDisplayChannelState(owner);
            goto dplib_cancel;
        }
        if (!nvx_openrm_begin_evo(owner, windowChannel, windowPacket,
                                  windowDwords, &windowPut))
            goto dplib_cancel;
        windowRetired = nvx_openrm_wait_evo(owner, windowChannel, windowPut);
        coreRetired = NV_TRUE;
    } else {
        /* Normal flips remain core/window interlocked, like EvoUpdateC3. */
        if (!nvx_openrm_begin_evo(owner, windowChannel, windowPacket,
                                  windowDwords, &windowPut)) {
            (void)nvx_openrm_wait_evo(owner, 0, corePut);
            goto dplib_cancel;
        }
        coreRetired = nvx_openrm_wait_evo(owner, 0, corePut);
        windowRetired = nvx_openrm_wait_evo(owner, windowChannel, windowPut);
    }
    if (!coreRetired || !windowRetired) {
        LogStr("NVX [OPENRM-EVO]: scanout channel retirement failed; channel state follows.\n");
        NvxGspLogDisplayChannelState(owner);
        goto dplib_cancel;
    }
    if (!notifierFinished) {
        for (i = 0; i < 50000; ++i) {
            if (!NvxFlushDmaRange((PVOID)notifier,
                                  NV_DISP_NOTIFIER_SIZEOF))
                goto dplib_cancel;
            if (((notifier[0] >> 30) & 3U) ==
                NV_DISP_NOTIFIER__0_STATUS_FINISHED) {
                notifierFinished = NV_TRUE;
                break;
            }
            VideoPortStallExecution(100);
        }
    }
    if (notifierFinished) {
        LogStr("NVX [OPENRM-EVO]: scanout update completed head=");
        LogHex(head);LogStr(" mode=");LogHex(width);LogStr("x");LogHex(height);LogStr("\n");
        if (dplibAttachBegun)
            nvx_dplib_attach_end(owner, owner->MonitorIds[head], FALSE);
        return TRUE;
    }
    LogStr("NVX [OPENRM-EVO]: scanout notifier timeout head=");LogHex(head);
    LogStr(" notifier=");
    for (i = 0; i < 4; ++i) {
        if (i)
            LogStr(",");
        LogHex(notifier[i]);
    }
    LogStr(" core PUT/GET=");
    LogHex(((volatile NvU32 *)core->ControlCpu)[0]);LogStr("/");
    LogHex(((volatile NvU32 *)core->ControlCpu)[1]);LogStr("\n");
    NvxGspLogDisplayChannelState(owner);
    LogStr("NVX [OPENRM-EVO]: RM active-route check after notifier timeout follows.\n");
    if (owner->Bar0MmioVirtual) {
        volatile NvU32 *bar0 = (volatile NvU32 *)owner->Bar0MmioVirtual;
        NvU32 ownerReg = VideoPortReadRegisterUlong((PULONG)
            (bar0 + ((0x681000U + window * 0x80U) / sizeof(NvU32))));
        LogStr("NVX [OPENRM-EVO]: post-scanout owner window=");LogHex(window);
        LogStr(" value=");LogHex(ownerReg);LogStr(" head timing=");
        LogHex(VideoPortReadRegisterUlong((PULONG)
            ((PUCHAR)owner->Bar0MmioVirtual + 0x611800U + head * 4U)));
        LogStr(" errorPending=");LogHex(VideoPortReadRegisterUlong(
            (PULONG)((PUCHAR)owner->Bar0MmioVirtual + 0x611848U)));
        LogStr("\n");
    }
    (void)NvxGspVerifyDisplays(owner);
 dplib_cancel:
    if (dplibAttachBegun)
        nvx_dplib_attach_end(owner, owner->MonitorIds[head], TRUE);
    return FALSE;
}

/* WINVBE owns the visible GDI framebuffer on Win98. Commit its selected
 * detailed timing through RM-owned EVO channels, and return the RM-selected
 * BAR1 address so WINVBE maps and draws into the same allocation that EVO
 * scans out. */
extern BOOLEAN nvx_nvkms_set_mode(PNVX_DEVICE_EXTENSION owner, NvU32 displayIndex,
    NvU32 head, const NVX_DISPLAY_TIMING *timing, NvU32 width, NvU32 height,
    NvU32 pitch, NvU64 framebufferAddress);

int NvxOpenRmSetPrimaryMode(PVOID HwDeviceExtension, NvU32 width,
                               NvU32 height, NvU32 bpp,
                               NvU32 *framebufferPhysical)
{
    PNVX_DEVICE_EXTENSION owner = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    NvU32 i, selected = 0xffffffffU, memory = 0, context = 0;
    NvU64 bytes = 0, offset = 0, maxBytes = 0, physical;
    NVX_DISPLAY_TIMING *timing;

    if (framebufferPhysical)
        *framebufferPhysical = 0;
    if (!owner || !owner->OpenRmLifecycleState || !owner->MonitorCount ||
        !owner->PhysicalBar1.QuadPart || bpp != 32 ||
        width < 640 || height < 480 || width > 0x7fffU || height > 0x7fffU)
        return FALSE;
    for (i = 0; i < owner->NumModes && i < MAX_NVX_MODES; ++i) {
        NvU64 modeBytes;
        if (owner->Modes[i].VisScreenWidth == width &&
            owner->Modes[i].VisScreenHeight == height &&
            owner->Modes[i].BitsPerPlane == bpp &&
            owner->ModeTimings[i].hActive == width &&
            owner->ModeTimings[i].vActive == height)
            selected = i;
        modeBytes = (NvU64)owner->Modes[i].ScreenStride *
                    owner->Modes[i].VisScreenHeight;
        if (modeBytes > maxBytes)
            maxBytes = modeBytes;
    }
    if (selected == 0xffffffffU || !maxBytes || !owner->MonitorIds[0] ||
        owner->MonitorSor[0] >= 4 ||
        !NvxIsDigitalSorProtocol(owner->MonitorProtocol[0])) {
        LogStr("NVX [OPENRM-MODE]: no matching mode/primary route width=");
        LogHex(width); LogStr(" height="); LogHex(height);
        LogStr(" modes="); LogHex(owner->NumModes); LogStr("\n");
        return FALSE;
    }
    timing = &owner->ModeTimings[selected];
    bytes = (NvU64)owner->Modes[selected].ScreenStride * height;
#if NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP && !defined(NVX_OPENRM_OS_WIN98)
    if (maxBytes > 0xffffffffULL - NVX_XP_D3D9_OFFSCREEN_HEAP_BYTES)
        return FALSE;
    maxBytes += NVX_XP_D3D9_OFFSCREEN_HEAP_BYTES;
#endif
    LogStr("NVX [OPENRM-MODE]: request index="); LogHex(selected);
    LogStr(" mode="); LogHex(width); LogStr("x"); LogHex(height);
    LogStr(" pitch="); LogHex(owner->Modes[selected].ScreenStride);
    LogStr(" refresh-mHz="); LogHex(timing->refreshMilliHz);
    LogStr(" pixel-clock-Hz="); LogHex(timing->pixelClockHz);
    LogStr(" allocation-bytes="); LogHex(maxBytes); LogStr("\n");
#ifdef NVX_OPENRM_OS_WIN98
    if (owner->NvkmsDeviceAllocated) {
        /* Same upstream NVKMS modeset the XP miniport uses. */
        if (!nvx_nvkms_set_mode(owner, 0, 0, timing, width, height,
                                owner->Modes[selected].ScreenStride, 0)) {
            LogStr("NVX [OPENRM-MODE]: upstream NVKMS modeset failed.\n");
            return FALSE;
        }
        if (!nvx_openrm_alloc_scanout(owner, 0, maxBytes, &memory, &context,
                                      &offset)) {
            LogStr("NVX [OPENRM-MODE]: scanout lookup failed.\n");
            return FALSE;
        }
        if (offset > owner->Bar1Length || bytes > owner->Bar1Length - offset ||
            owner->PhysicalBar1.QuadPart > 0xffffffffULL - offset)
            return FALSE;
    } else
#endif
    {
    if (!nvx_openrm_create_evo_channels(owner)) {
        LogStr("NVX [OPENRM-MODE]: EVO channel initialization failed.\n");
        return FALSE;
    }
    if (!nvx_openrm_alloc_scanout(owner, 0, maxBytes, &memory, &context,
                                  &offset)) {
        LogStr("NVX [OPENRM-MODE]: scanout allocation failed.\n");
        return FALSE;
    }
    if (offset > owner->Bar1Length || bytes > owner->Bar1Length - offset ||
        owner->PhysicalBar1.QuadPart > 0xffffffffULL - offset) {
        LogStr("NVX [OPENRM-MODE]: scanout BAR1 range is not addressable offset=");
        LogHex(offset); LogStr(" bytes="); LogHex(bytes); LogStr("\n");
        return FALSE;
    }
    if (!nvx_openrm_program_scanout(owner, 0, 0, width, height,
                                    owner->Modes[selected].ScreenStride,
                                    timing)) {
        LogStr("NVX [OPENRM-MODE]: EVO modeset transaction failed.\n");
        return FALSE;
    }
    }
    physical = owner->PhysicalBar1.QuadPart + offset;
    owner->ModeFramebuffer[selected].QuadPart = physical;
    owner->CurrentModeIndex = selected;
    owner->ActiveWidth = width;
    owner->ActiveHeight = height;
    owner->ActiveBpp = bpp;
    owner->ActiveFreq = owner->Modes[selected].Frequency;
    if (framebufferPhysical)
        *framebufferPhysical = (NvU32)physical;
    LogStr("NVX [OPENRM-MODE]: committed physical framebuffer=");
    LogHex(physical); LogStr(" BAR1 offset="); LogHex(offset);
    LogStr(" memory="); LogHex(memory); LogStr(" context="); LogHex(context);
    LogStr("\n");
    return TRUE;
}

/* GDI must draw through the same subdevice CPU mapping OpenRM uses for its
 * device-owned scanout surface. A linear mapping of the BAR1 physical address
 * can read successfully while stores remain stale to the RM allocation. */
int NvxOpenRmGetPrimaryScanoutCpuMapping(PVOID HwDeviceExtension,
                                         NvU32 *mappingAddress)
{
    PNVX_DEVICE_EXTENSION owner = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PVOID mapping = NULL;
    if (mappingAddress) *mappingAddress = 0;
    if (!owner || !mappingAddress ||
        !nvx_openrm_get_scanout_cpu_mapping(owner, 0, &mapping) || !mapping)
        return FALSE;
    *mappingAddress = (NvU32)(NvUPtr)mapping;
    LogStr("NVX [OPENRM-MODE]: GDI scanout CPU mapping=");
    LogHex(*mappingAddress);LogStr("\n");
    return TRUE;
}

/* Emit the first core methods used by upstream EvoInitChannelC3/C5. */
static NvBool nvx_openrm_initialize_evo_core(
    PNVX_DEVICE_EXTENSION owner, NVX_OPENRM_LIFECYCLE_STATE *state)
{
    NVX_OPENRM_EVO_CHANNEL *core;
    volatile NvU32 *notifier;
    NvU32 packet[64], dwords = 0, head, window;

    if (!owner || !state || !state->EvoHeadMask)
        return NV_FALSE;
    for (head = 0; head < 8; ++head) {
        NvU32 method;
        if (!(state->EvoHeadMask & (1U << head)))
            continue;
        if (owner->OpenRmDisplayCoreClass == NVC37D_CORE_CHANNEL_DMA) {
            method = NVC37D_HEAD_SET_DESKTOP_COLOR(head);
            packet[dwords++] = (1U << 18) | method;
            packet[dwords++] = 0xffU;
        } else if (owner->OpenRmDisplayCoreClass ==
                       NVC57D_CORE_CHANNEL_DMA) {
            method = NVC57D_HEAD_SET_DESKTOP_COLOR_ALPHA_RED(head);
            packet[dwords++] = (1U << 18) | method;
            packet[dwords++] = 0xffU;
            method = NVC57D_HEAD_SET_DESKTOP_COLOR_GREEN_BLUE(head);
            packet[dwords++] = (1U << 18) | method;
            packet[dwords++] = 0;
        } else {
            /* C77 core uses the C67 method layout in upstream EVO. */
            method = NVC67D_HEAD_SET_DESKTOP_COLOR_ALPHA_RED(head);
            packet[dwords++] = (1U << 18) | method;
            packet[dwords++] = 0xffU;
            method = NVC67D_HEAD_SET_DESKTOP_COLOR_GREEN_BLUE(head);
            packet[dwords++] = (1U << 18) | method;
            packet[dwords++] = 0;
        }
    }
    LogStr("NVX [OPENRM-EVO]: channel state before initial core stream.\n");
    NvxGspLogDisplayChannelState(owner);
    if (!dwords || !nvx_openrm_submit_evo(owner, 0, packet, dwords))
        return NV_FALSE;
    LogStr("NVX [OPENRM-EVO]: channel state after initial core stream.\n");
    NvxGspLogDisplayChannelState(owner);
    dwords = 0;

    /* Match NVKMS EvoInitWindowMappingC5: initialize usage bounds for every
     * window. Ownership is assigned with its first head activation below,
     * since NVDisplay rejects owner changes while a head is already active. */
    for (window = 0; window < state->EvoWindowCount; ++window) {
        NvU32 method, bounds;
        if (owner->OpenRmDisplayCoreClass == NVC57D_CORE_CHANNEL_DMA) {
            bounds = DRF_DEF(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                             _ILUT_ALLOWED, _TRUE) |
                     DRF_DEF(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                             _TMO_LUT_ALLOWED, _TRUE) |
                     DRF_DEF(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                             _INPUT_SCALER_TAPS, _TAPS_2) |
                     DRF_DEF(C57D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                             _UPSCALING_ALLOWED, _FALSE);
            method = NVC57D_WINDOW_SET_WINDOW_USAGE_BOUNDS(window);
        } else {
            bounds = DRF_DEF(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                             _ILUT_ALLOWED, _TRUE) |
                     DRF_DEF(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                             _TMO_LUT_ALLOWED, _TRUE) |
                     DRF_DEF(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                             _INPUT_SCALER_TAPS, _TAPS_2) |
                     DRF_DEF(C67D, _WINDOW_SET_WINDOW_USAGE_BOUNDS,
                             _UPSCALING_ALLOWED, _FALSE);
            method = NVC67D_WINDOW_SET_WINDOW_USAGE_BOUNDS(window);
        }
        packet[dwords++] = (1U << 18) | method;
        packet[dwords++] = bounds;
    }
    if (!dwords || !nvx_openrm_submit_evo(owner, 0, packet, dwords))
        return NV_FALSE;
    return NV_TRUE;
}

static NvBool nvx_openrm_alloc_evo_channel(
    PNVX_DEVICE_EXTENSION owner, NVX_OPENRM_LIFECYCLE_STATE *state,
    NvU32 index, NvU32 classId, NvU32 instance,
    NvBool coherentAllowed, NvBool noncoherentAllowed)
{
    NV50VAIO_CHANNELDMA_ALLOCATION_PARAMETERS channelParams;
    NV0002_CTRL_BIND_CONTEXTDMA_PARAMS bindParams;
    void *control = NULL;

    if (!owner || !state || index >= NVX_OPENRM_MAX_EVO_CHANNELS ||
        !classId || !state->RmDispApi ||
        !state->RmApi || !state->RmApi->AllocWithHandle ||
        !state->RmApi->Control)
        return NV_FALSE;

    if (!nvx_openrm_alloc_evo_buffer(owner, state,
            &state->Evo[index].PushMemory,
            &state->Evo[index].PushContext,
            &state->Evo[index].PushCpu, NV_FALSE, coherentAllowed,
            noncoherentAllowed) ||
        !nvx_openrm_alloc_evo_buffer(owner, state,
            &state->Evo[index].NotifierMemory,
            &state->Evo[index].NotifierContext,
            &state->Evo[index].NotifierCpu, NV_TRUE, coherentAllowed,
            noncoherentAllowed))
        return NV_FALSE;

    state->Evo[index].Channel = nvx_openrm_next_display_handle(state);
    if (!state->Evo[index].Channel)
        return NV_FALSE;
    state->Evo[index].ClassId = classId;
    state->Evo[index].Instance = instance;
    VideoPortZeroMemory(&channelParams, sizeof(channelParams));
    channelParams.channelInstance = (NvV32)instance;
    channelParams.hObjectBuffer = state->Evo[index].PushContext;
    channelParams.offset = 0;
    if (state->RmApi->AllocWithHandle(state->RmApi, state->RmClient,
            state->RmDispApi, state->Evo[index].Channel, classId,
            &channelParams, sizeof(channelParams)) != NV_OK) {
        if (owner->Bar0MmioVirtual) {
            PUCHAR b = (PUCHAR)owner->Bar0MmioVirtual;
            LogStr("NVX [OPENRM-EVO]: alloc-fail DISP intr=");
            LogHex(VideoPortReadRegisterUlong((PULONG)(b + 0x611ec0)));
            LogStr(" coreStat=");
            LogHex(VideoPortReadRegisterUlong((PULONG)(b + 0x611020)));
            LogStr(" data=");
            LogHex(VideoPortReadRegisterUlong((PULONG)(b + 0x611024)));
            LogStr(" code=");
            LogHex(VideoPortReadRegisterUlong((PULONG)(b + 0x611028)));
            LogStr(" mcIntr=");
            LogHex(VideoPortReadRegisterUlong((PULONG)(b + 0x000100)));
            LogStr("\n");
        }
        state->Evo[index].Channel = 0;
        return NV_FALSE;
    }

    if (!nvx_openrm_core_map_cpu(owner, owner->GspSubdeviceHandle,
            state->Evo[index].Channel, 0, NVX_OPENRM_EVO_BUFFER_BYTES,
            &control))
        return NV_FALSE;
    state->Evo[index].ControlCpu = control;

    bindParams.hChannel = state->Evo[index].Channel;
    if (state->RmApi->Control(state->RmApi, state->RmClient,
            state->Evo[index].NotifierContext,
            NV0002_CTRL_CMD_BIND_CONTEXTDMA, &bindParams,
            sizeof(bindParams)) != NV_OK)
        return NV_FALSE;
    state->Evo[index].NotifierBound = NV_TRUE;

    /* Match upstream nvkms resource setup: RM owns the channel, pushbuffer,
     * notifier, and mapped control page. */
    LogStr("NVX [OPENRM-EVO]: RM channel resources allocated class=");
    LogHex(classId);LogStr(" instance=");LogHex(instance);LogStr("\n");
    return NV_TRUE;
}

static NvBool nvx_openrm_free_evo_channel(
    PNVX_DEVICE_EXTENSION owner, NVX_OPENRM_LIFECYCLE_STATE *state,
    NvU32 index)
{
    NVX_OPENRM_EVO_CHANNEL *channel;
    NV0002_CTRL_UNBIND_CONTEXTDMA_PARAMS unbindParams;

    if (!owner || !state || index >= NVX_OPENRM_MAX_EVO_CHANNELS ||
        !state->RmApi)
        return NV_FALSE;
    channel = &state->Evo[index];

    if (channel->NotifierBound) {
        unbindParams.hChannel = channel->Channel;
        if (!state->RmApi->Control ||
            state->RmApi->Control(state->RmApi, state->RmClient,
                channel->NotifierContext, NV0002_CTRL_CMD_UNBIND_CONTEXTDMA,
                &unbindParams, sizeof(unbindParams)) != NV_OK)
            return NV_FALSE;
        channel->NotifierBound = NV_FALSE;
    }
    if (channel->ControlCpu) {
        if (!nvx_openrm_core_unmap_cpu(owner, owner->GspSubdeviceHandle,
                channel->Channel, channel->ControlCpu))
            return NV_FALSE;
        channel->ControlCpu = NULL;
    }
    if (channel->Channel) {
        if (!nvx_openrm_core_free(owner, state->RmDispApi,
                                   channel->Channel))
            return NV_FALSE;
        channel->Channel = 0;
    }
    if (channel->NotifierContext) {
        if (!nvx_openrm_core_free(owner, owner->GspDeviceHandle,
                                   channel->NotifierContext))
            return NV_FALSE;
        channel->NotifierContext = 0;
    }
    if (channel->NotifierCpu) {
        if (!nvx_openrm_core_unmap_cpu(owner, owner->GspDeviceHandle,
                channel->NotifierMemory, channel->NotifierCpu))
            return NV_FALSE;
        channel->NotifierCpu = NULL;
    }
    if (channel->NotifierMemory) {
        if (!nvx_openrm_core_free(owner, owner->GspDeviceHandle,
                                   channel->NotifierMemory))
            return NV_FALSE;
        channel->NotifierMemory = 0;
    }
    if (channel->PushContext) {
        if (!nvx_openrm_core_free(owner, owner->GspDeviceHandle,
                                   channel->PushContext))
            return NV_FALSE;
        channel->PushContext = 0;
    }
    if (channel->PushCpu) {
        if (!nvx_openrm_core_unmap_cpu(owner, owner->GspDeviceHandle,
                channel->PushMemory, channel->PushCpu))
            return NV_FALSE;
        channel->PushCpu = NULL;
    }
    if (channel->PushMemory) {
        if (!nvx_openrm_core_free(owner, owner->GspDeviceHandle,
                                   channel->PushMemory))
            return NV_FALSE;
        channel->PushMemory = 0;
    }
    channel->ClassId = 0;
    channel->Instance = 0;
    return NV_TRUE;
}

BOOLEAN nvx_openrm_create_evo_channels(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NvBool coherentAllowed = NV_FALSE, noncoherentAllowed = NV_FALSE;
    NvU32 i, windowCount, headMask;

    if (!owner || !owner->OpenRmLifecycleState)
        return FALSE;
    if (owner->OpenRmDisplayChannelsReady)
        return TRUE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!owner->OpenRmDisplayCoreClass || !owner->OpenRmDisplayWindowClass ||
        !owner->OpenRmDisplayWindowImmClass || !state->RmDispApi)
        return FALSE;
    if (!nvx_openrm_get_display_dma_coherency(state, &coherentAllowed,
                                               &noncoherentAllowed)) {
        LogStr("NVX [OPENRM-EVO]: RM reports no usable display ctx-DMA coherency mode.\n");
        return FALSE;
    }
    if (!nvx_openrm_get_evo_window_count(owner, state, &windowCount,
                                          &headMask)) {
        LogStr("NVX [OPENRM-EVO]: RM display capabilities did not provide a usable contiguous window list.\n");
        return FALSE;
    }
    if (windowCount > NVX_OPENRM_MAX_EVO_WINDOWS)
        return FALSE;
    LogStr("NVX [OPENRM-EVO]: ctx-DMA coherency noncoherent=");
    LogHex(noncoherentAllowed);LogStr(" coherent=");LogHex(coherentAllowed);
    LogStr(" windows=");LogHex(windowCount);LogStr("\n");
    state->EvoWindowCount = windowCount;
    state->EvoHeadMask = headMask;
    state->EvoChannelCount = 1U + 2U * windowCount;

    for (i = 0; i < state->EvoChannelCount; ++i) {
        NvU32 classId, instance;
        if (i == 0) {
            classId = owner->OpenRmDisplayCoreClass;
            instance = 0;
        } else {
            instance = (i - 1U) / 2U;
            classId = ((i - 1U) & 1U) == 0 ?
                owner->OpenRmDisplayWindowClass :
                owner->OpenRmDisplayWindowImmClass;
        }
        if (!nvx_openrm_alloc_evo_channel(owner, state, i, classId,
                instance, coherentAllowed, noncoherentAllowed)) {
            LogStr("NVX [OPENRM-EVO]: RM channel allocation/submission failed index=");
            LogHex(i);LogStr("\n");
            (void)nvx_openrm_release_evo_channels(owner);
            return FALSE;
        }
    }
    if (!nvx_openrm_initialize_evo_core(owner, state)) {
        LogStr("NVX [OPENRM-EVO]: upstream core initialization stream failed.\n");
        (void)nvx_openrm_release_evo_channels(owner);
        return FALSE;
    }
    LogStr("NVX [OPENRM-EVO]: initial core channel methods retired.\n");
    owner->OpenRmDisplayChannelsReady = TRUE;
    return TRUE;
}

BOOLEAN nvx_openrm_release_evo_channels(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NvBool released = NV_TRUE;

    if (!owner || !owner->OpenRmLifecycleState)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    owner->OpenRmDisplayChannelsReady = NV_FALSE;
    for (NvU32 i = state->EvoChannelCount; i > 0; --i) {
        NvU32 index = i - 1;
        if (!nvx_openrm_free_evo_channel(owner, state, index))
            released = NV_FALSE;
    }
    if (released) {
        state->EvoChannelCount = 0;
        state->EvoWindowCount = 0;
        state->EvoHeadMask = 0;
    }
    return released;
}

/* VideoPort can initialize more than one adapter against one RM system
 * object. Serialize the first/last transition and keep the OS-global RM alive
 * until the final adapter has completed teardown. */
static volatile LONG g_NvxOpenRmGlobalState;
static volatile LONG g_NvxOpenRmAdapterCount;

static NvBool nvx_openrm_global_acquire(void)
{
    LONG previous;

    for (;;) {
        previous = InterlockedCompareExchange(&g_NvxOpenRmGlobalState, 1, 0);
        if (previous == 0) {
            LogStr("NVX [OPENRM-INIT]: RmInitRm begin.\n");
            if (!RmInitRm()) {
                LogStr("NVX [OPENRM-INIT]: RmInitRm failed.\n");
                InterlockedExchange(&g_NvxOpenRmGlobalState, 0);
                return NV_FALSE;
            }
            LogStr("NVX [OPENRM-INIT]: RmInitRm returned success.\n");
            LogStr("NVX [OPENRM-INIT]: XP control state init begin.\n");
            if (!nvx_openrm_control_state_init()) {
                LogStr("NVX [OPENRM-INIT]: XP control state init failed.\n");
                RmShutdownRm();
                InterlockedExchange(&g_NvxOpenRmGlobalState, 0);
                return NV_FALSE;
            }
            LogStr("NVX [OPENRM-INIT]: XP control state init returned success.\n");
            InterlockedExchange(&g_NvxOpenRmAdapterCount, 1);
            InterlockedExchange(&g_NvxOpenRmGlobalState, 2);
            return NV_TRUE;
        }
        if (previous == 2) {
            /* Claim the transition state before changing the shared count so
             * final release cannot race a new adapter acquisition. */
            if (InterlockedCompareExchange(&g_NvxOpenRmGlobalState, 1, 2) != 2)
                continue;
            InterlockedIncrement(&g_NvxOpenRmAdapterCount);
            InterlockedExchange(&g_NvxOpenRmGlobalState, 2);
            return NV_TRUE;
        }
        VideoPortStallExecution(1);
    }
}

static void nvx_openrm_global_release(void)
{
    LONG previous;
    LONG adapterCount;
    NvBool waitLogged = NV_FALSE;

    LogStr("NVX [OPENRM-RELEASE]: global RM teardown enter.\n");
    LogStr("NVX [OPENRM-RELEASE]: initial global state=");
    LogHex((NvU32)g_NvxOpenRmGlobalState);
    LogStr(" adapter count=");
    LogHex((NvU32)g_NvxOpenRmAdapterCount);
    LogStr("\n");

    for (;;) {
        previous = InterlockedCompareExchange(&g_NvxOpenRmGlobalState, 1, 2);
        if (previous == 2)
            break;
        if (!waitLogged) {
            LogStr("NVX [OPENRM-RELEASE]: waiting for global state 2; observed state=");
            LogHex((NvU32)previous);
            LogStr(" adapter count=");
            LogHex((NvU32)g_NvxOpenRmAdapterCount);
            LogStr("\n");
            waitLogged = NV_TRUE;
        }
        VideoPortStallExecution(1);
    }

    adapterCount = InterlockedDecrement(&g_NvxOpenRmAdapterCount);
    LogStr("NVX [OPENRM-RELEASE]: remaining adapter count=");
    LogHex((NvU32)adapterCount);LogStr("\n");
    if (adapterCount == 0) {
        LogStr("NVX [OPENRM-RELEASE]: control state destroy begin.\n");
        nvx_openrm_control_state_destroy();
        LogStr("NVX [OPENRM-RELEASE]: control state destroy complete.\n");
        LogStr("NVX [OPENRM-RELEASE]: RmShutdownRm begin.\n");
        RmShutdownRm();
        LogStr("NVX [OPENRM-RELEASE]: RmShutdownRm complete.\n");
        InterlockedExchange(&g_NvxOpenRmGlobalState, 0);
        LogStr("NVX [OPENRM-RELEASE]: global RM state reset.\n");
    } else {
        InterlockedExchange(&g_NvxOpenRmGlobalState, 2);
        LogStr("NVX [OPENRM-RELEASE]: shared global RM retained.\n");
    }
}

static void nvx_openrm_shutdown_adapter(nv_state_t *nv);

static void nvx_openrm_release_state(PNVX_DEVICE_EXTENSION owner,
                                     NVX_OPENRM_LIFECYCLE_STATE *state)
{
    if (!owner || !state)
        return;

    owner->OpenRmGpuStateReady = NV_FALSE;
    LogStr("NVX [OPENRM-RELEASE]: begin.\n");

    /* NVKMS owns its own RM client/device children; tear those down before
     * releasing the OpenRM root client and adapter lifecycle. */
    if (owner->NvkmsModuleLoaded) {
        LogStr("NVX [OPENRM-RELEASE]: NVKMS detach begin.\n");
        nvx_nvkms_detach(owner);
        LogStr("NVX [OPENRM-RELEASE]: NVKMS detach complete.\n");
    }

    if (owner->OpenRmLifecycleState == state) {
        LogStr("NVX [OPENRM-RELEASE]: DPLib shutdown begin.\n");
        nvx_dplib_shutdown(owner);
        LogStr("NVX [OPENRM-RELEASE]: DPLib shutdown complete.\n");
        LogStr("NVX [OPENRM-RELEASE]: EVO release begin.\n");
        (void)nvx_openrm_release_evo_channels(owner);
        LogStr("NVX [OPENRM-RELEASE]: EVO release complete.\n");
        owner->OpenRmDisplayChannelsReady = NV_FALSE;
    }

    if (state->RmClientAllocated && state->RmApi && state->RmApi->Free) {
        /* Freeing the root releases its device, subdevice, and display
         * descendants before the upstream adapter is shut down. */
        LogStr("NVX [OPENRM-RELEASE]: RM client free begin.\n");
        (void)state->RmApi->Free(state->RmApi, state->RmClient,
                                 state->RmClient);
        LogStr("NVX [OPENRM-RELEASE]: RM client free complete.\n");
        state->RmClientAllocated = NV_FALSE;
    }
    owner->GspClientHandle = 0;
    owner->GspDeviceHandle = 0;
    owner->GspSubdeviceHandle = 0;
    owner->GspDisplayHandle = 0;
    owner->NativeDisplayHandle = 0;
    owner->OpenRmDisplayCoreClass = 0;
    owner->OpenRmDisplayWindowClass = 0;
    owner->OpenRmDisplayWindowImmClass = 0;
    owner->OpenRmPerfBoostAccepted = NV_FALSE;
    if (state->Nv && state->AdapterInitialized) {
        LogStr("NVX [OPENRM-RELEASE]: RmShutdownAdapter begin.\n");
        nvx_openrm_shutdown_adapter(state->Nv);
        LogStr("NVX [OPENRM-RELEASE]: RmShutdownAdapter complete.\n");
    }
    if (state->Nv)
        state->Nv->queue = NULL;
    if (state->WorkQueue) {
        LogStr("NVX [OPENRM-RELEASE]: work queue destroy begin.\n");
        nvx_openrm_work_queue_destroy(owner, state->WorkQueue);
        LogStr("NVX [OPENRM-RELEASE]: work queue destroy complete.\n");
    }
    if (state->Nv && state->PrivateStateInitialized) {
        LogStr("NVX [OPENRM-RELEASE]: RmFreePrivateState begin.\n");
        RmFreePrivateState(state->Nv);
        LogStr("NVX [OPENRM-RELEASE]: RmFreePrivateState complete.\n");
    }
    LogStr("NVX [OPENRM-RELEASE]: nv_state free begin.\n");
    if (state->Nv) {
        VideoPortFreePool(owner, state->Nv);
        LogStr("NVX [OPENRM-RELEASE]: nv_state free complete.\n");
    }
    LogStr("NVX [OPENRM-RELEASE]: GSP image reservation release begin.\n");
    nvx_openrm_release_gsp_image_reserve(owner);
    LogStr("NVX [OPENRM-RELEASE]: GSP image reservation release complete.\n");
    if (owner->DmaAdapter) {
        LogStr("NVX [OPENRM-RELEASE]: DMA adapter release begin.\n");
        VideoPortPutDmaAdapter(owner, owner->DmaAdapter);
        owner->DmaAdapter = NULL;
        LogStr("NVX [OPENRM-RELEASE]: DMA adapter release complete.\n");
    }
    if (state->GlobalRmAcquired) {
        LogStr("NVX [OPENRM-RELEASE]: global RM release begin.\n");
        nvx_openrm_global_release();
        LogStr("NVX [OPENRM-RELEASE]: global RM release complete.\n");
    }
    if (owner->OpenRmLifecycleState == state)
        owner->OpenRmLifecycleState = NULL;
    LogStr("NVX [OPENRM-RELEASE]: lifecycle state free begin.\n");
    VideoPortFreePool(owner, state);
    LogStr("NVX [OPENRM-RELEASE]: complete.\n");
    owner->OpenRmDmaAddressBits = 0;
}

/* Match the upstream rm_init_adapter() wrapper: GPU attach requires a
 * registered per-thread RM state and ownership of the RM API lock. */
static NvBool nvx_openrm_init_adapter(nv_state_t *nv)
{
    THREAD_STATE_NODE threadState;
    NvBool initialized = NV_FALSE;
    NV_STATUS lockStatus;

    threadStateInit(&threadState, THREAD_STATE_FLAGS_DEVICE_INIT);
    lockStatus = rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE, RM_LOCK_MODULES_INIT);
    if (lockStatus == NV_OK) {
        LogStr("NVX [OPENRM-INIT]: adapter RM API lock acquired.\n");
        initialized = RmInitAdapter(nv);
        rmapiLockRelease();
    } else {
        LogStr("NVX [OPENRM-INIT]: adapter RM API lock failed status=");
        LogHex(lockStatus);
        LogStr("\n");
    }
    threadStateFree(&threadState, THREAD_STATE_FLAGS_NONE);
    return initialized;
}

static void nvx_openrm_shutdown_adapter(nv_state_t *nv)
{
    THREAD_STATE_NODE threadState;

    threadStateInit(&threadState, THREAD_STATE_FLAGS_NONE);
    if (rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE, RM_LOCK_MODULES_DESTROY) == NV_OK) {
        RmShutdownAdapter(nv);
        rmapiLockRelease();
    }
    threadStateFree(&threadState, THREAD_STATE_FLAGS_NONE);
}

/* GSP-RM events (Xid text, RC notification) are otherwise drained only while
 * an RPC is waiting; call this when a channel stops making progress. */
extern void nvx_kgsp_recv_events(OBJGPU *gpu);

void nvx_openrm_drain_gsp_events(void)
{
    THREAD_STATE_NODE threadState;
    OBJGPU *gpu;

    threadStateInit(&threadState, THREAD_STATE_FLAGS_NONE);
    if (rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE, RM_LOCK_MODULES_GPU) == NV_OK) {
        if (rmGpuLocksAcquire(GPUS_LOCK_FLAGS_NONE, RM_LOCK_MODULES_GPU) == NV_OK) {
            gpu = gpumgrGetGpu(0);
            if (gpu != NULL) {
                LogStr("NVX [GSP-DRAIN]: receiving events.\n");
                nvx_kgsp_recv_events(gpu);
                LogStr("NVX [GSP-DRAIN]: done.\n");
            }
            rmGpuLocksRelease(GPUS_LOCK_FLAGS_NONE, NULL);
        }
        rmapiLockRelease();
    }
    threadStateFree(&threadState, THREAD_STATE_FLAGS_NONE);
}

NV_STATUS nvx_openrm_attach_gpu(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    nv_state_t *nv;
    OBJGPU *gpu;
    NvU32 configIndex;
    VP_DEVICE_DESCRIPTION dmaDescription;
    NV_STATUS status = NV_ERR_INVALID_STATE;

    LogStr("NVX [OPENRM-INIT]: adapter attach entered.\n");
    LogStr("NVX [OPENRM-DIAG-CONFIG]: preunload_min=");
#if defined(NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN)
    LogHex(NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN);
#else
    LogHex(0xffffffffUL);
#endif
    LogStr(" preunload_max=");
#if defined(NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX)
    LogHex(NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX);
#else
    LogHex(0xffffffffUL);
#endif
    LogStr(" unload_gpu_state=");
#if defined(NVX_WIN98_DIAG_UNLOAD_GPU_STATE_AFTER_RM_INIT)
    LogHex(1);
#else
    LogHex(0);
#endif
    LogStr(" preunload_only=");
#if defined(NVX_WIN98_DIAG_GPU_PREUNLOAD_ONLY)
    LogHex(1);
#else
    LogHex(0);
#endif
    LogStr("\n");
    if (!owner || owner != nvx_rm_port_get_owner() ||
        owner->OpenRmLifecycleState || !owner->Bar0MmioVirtual ||
        !owner->Bar0Length || !owner->PhysicalBar0.QuadPart ||
        !owner->OpenRmOsServices.ReadPciConfig)
        return NV_ERR_INVALID_STATE;

    LogStr("NVX [OPENRM-INIT]: allocating lifecycle state.\n");
    state = (NVX_OPENRM_LIFECYCLE_STATE *)VideoPortAllocatePool(
        owner, VpNonPagedPool, sizeof(*state), NVX_OPENRM_LIFECYCLE_TAG);
    LogStr("NVX [OPENRM-INIT]: lifecycle state allocation returned.");
    LogStr(state ? " success.\n" : " failure.\n");
    if (!state)
        return NV_ERR_NO_MEMORY;
    VideoPortZeroMemory(state, sizeof(*state));
    /* RmInitAdapter checks the OS interrupt path before returning, so the
     * ISR must be able to resolve this state during the initialization call. */
    owner->OpenRmLifecycleState = state;
    owner->OpenRmGpuStateReady = NV_FALSE;

    /* Match the DMA adapter contract used by the established XP path before
     * OpenRM allocates any GSP boot arguments or DMA-visible control memory. */
    if (!owner->DmaAdapter) {
        LogStr("NVX [OPENRM-INIT]: requesting VideoPort DMA adapter.\n");
        VideoPortZeroMemory(&dmaDescription, sizeof(dmaDescription));
        dmaDescription.ScatterGather = TRUE;
        dmaDescription.Dma32BitAddresses = TRUE;
        dmaDescription.Dma64BitAddresses = FALSE;
        dmaDescription.MaximumLength = 0x03000000UL;
        owner->DmaAdapter = VideoPortGetDmaAdapter(owner, &dmaDescription);
        LogStr("NVX [OPENRM-INIT]: VideoPort DMA adapter request returned.");
        LogStr(owner->DmaAdapter ? " success.\n" : " failure.\n");
        if (!owner->DmaAdapter) {
            LogStr("NVX [OPENRM-INIT]: DMA adapter unavailable; refusing PFN-only GSP boot.\n");
            VideoPortFreePool(owner, state);
            return NV_ERR_OPERATING_SYSTEM;
        }
        LogStr("NVX [OPENRM-INIT]: XP DMA adapter ready for common-buffer allocations.\n");
    }
    owner->OpenRmDmaAddressBits = 32;
    if (!nvx_openrm_reserve_gsp_image(owner)) {
        LogStr("NVX [OPENRM-INIT]: required contiguous GSP image reservation unavailable; refusing late OpenRM allocation failure.\n");
        if (owner->DmaAdapter) {
            VideoPortPutDmaAdapter(owner, owner->DmaAdapter);
            owner->DmaAdapter = NULL;
        }
        VideoPortFreePool(owner, state);
        return NV_ERR_NO_MEMORY;
    }

    if (!nvx_openrm_global_acquire()) {
        LogStr("NVX [OPENRM-INIT]: global RM acquire failed.\n");
        nvx_openrm_release_gsp_image_reserve(owner);
        if (owner->DmaAdapter) {
            VideoPortPutDmaAdapter(owner, owner->DmaAdapter);
            owner->DmaAdapter = NULL;
        }
        VideoPortFreePool(owner, state);
        return NV_ERR_OPERATING_SYSTEM;
    }
    LogStr("NVX [OPENRM-INIT]: global RM acquired.\n");
    state->GlobalRmAcquired = NV_TRUE;

    nv = (nv_state_t *)VideoPortAllocatePool(
        owner, VpNonPagedPool, sizeof(*nv), NVX_OPENRM_LIFECYCLE_TAG);
    if (!nv) {
        nvx_openrm_release_state(owner, state);
        return NV_ERR_NO_MEMORY;
    }
    VideoPortZeroMemory(nv, sizeof(*nv));
    state->Nv = nv;

    state->WorkQueue = nvx_openrm_work_queue_create(owner);
    if (!state->WorkQueue) {
        status = NV_ERR_NO_MEMORY;
        goto fail;
    }
    LogStr("NVX [OPENRM-INIT]: work queue created.\n");
    nv->queue = (struct os_work_queue *)state->WorkQueue;

    for (configIndex = 0; configIndex < NVRM_PCICFG_NUM_DWORDS;
         ++configIndex) {
        if (owner->OpenRmOsServices.ReadPciConfig(
                owner, configIndex * sizeof(NvU32),
                &nv->pci_cfg_space[configIndex], sizeof(NvU32)) !=
            sizeof(NvU32)) {
            status = NV_ERR_OPERATING_SYSTEM;
            goto fail;
        }
    }
    if ((nv->pci_cfg_space[0] & 0xffffU) != 0x10deU ||
        ((nv->pci_cfg_space[0] >> 16) & 0xffffU) != owner->DeviceId) {
        status = NV_ERR_INVALID_STATE;
        goto fail;
    }
    LogStr("NVX [OPENRM-INIT]: PCI config captured and identity validated.\n");

    nv->os_state = owner;
    nv->handle = owner;
    nv->pci_info.domain = 0;
    nv->pci_info.bus = (NvU8)owner->PciBusNumber;
    nv->pci_info.slot = (NvU8)(owner->PciSlot & 0x1fU);
    nv->pci_info.function = (NvU8)((owner->PciSlot >> 5) & 0x07U);
    nv->pci_info.vendor_id = (NvU16)nv->pci_cfg_space[0];
    nv->pci_info.device_id = (NvU16)(nv->pci_cfg_space[0] >> 16);
    nv->subsystem_vendor = (NvU16)nv->pci_cfg_space[11];
    nv->subsystem_id = (NvU16)(nv->pci_cfg_space[11] >> 16);
    nv->iovaspace_id = NV_IOVA_DOMAIN_NONE;
    nv->interrupt_line = nv->pci_cfg_space[0x3c / sizeof(NvU32)] & 0xffU;
    nv->request_firmware = NV_TRUE;

    nv->bars[NV_GPU_BAR_INDEX_REGS].cpu_address =
        (NvU64)owner->PhysicalBar0.QuadPart;
    nv->bars[NV_GPU_BAR_INDEX_REGS].size = owner->Bar0Length;
    /* Upstream owns its mappings; the miniport retains its separate BAR view. */
    nv->bars[NV_GPU_BAR_INDEX_REGS].map = NULL;
    nv->regs = &nv->bars[NV_GPU_BAR_INDEX_REGS];

    nv->bars[NV_GPU_BAR_INDEX_FB].cpu_address =
        (NvU64)owner->PhysicalBar1.QuadPart;
    nv->bars[NV_GPU_BAR_INDEX_FB].size = owner->Bar1Length;
    nv->bars[NV_GPU_BAR_INDEX_FB].map = NULL;
    nv->fb = &nv->bars[NV_GPU_BAR_INDEX_FB];

    nv->bars[NV_GPU_BAR_INDEX_IMEM].cpu_address =
        (NvU64)owner->PhysicalInstBar.QuadPart;
    nv->bars[NV_GPU_BAR_INDEX_IMEM].size = owner->PhysicalInstBarLength;

    /* RmInitPrivateState registers the PCI identity and allocates nv_priv_t.
     * RmInitAdapter performs the normal upstream gpumgr attach and GPU init. */
    LogStr("NVX [OPENRM-INIT]: RmInitPrivateState begin.\n");
    if (!RmInitPrivateState(nv)) {
        LogStr("NVX [OPENRM-INIT]: RmInitPrivateState failed.\n");
        status = NV_ERR_OPERATING_SYSTEM;
        goto fail;
    }
    state->PrivateStateInitialized = NV_TRUE;
    LogStr("NVX [OPENRM-INIT]: RmInitPrivateState returned success.\n");

    LogStr("NVX [OPENRM-INIT]: RmInitAdapter begin.\n");
    if (!nvx_openrm_init_adapter(nv)) {
        LogStr("NVX [OPENRM-INIT]: RmInitAdapter failed.\n");
        status = NV_ERR_OPERATING_SYSTEM;
        goto fail;
    }
    state->AdapterInitialized = NV_TRUE;
    owner->OpenRmGpuStateReady = NV_TRUE;
    /* RM's environment probe handled its synthetic interrupt synchronously.
     * Drain any real interrupt deferred during adapter construction only
     * after the upstream init lock and thread state have been released. */
    NvxOpenRmGpuLockReleased();
    LogStr("NVX [OPENRM-INIT]: RmInitAdapter returned success.\n");

#if defined(NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_ADAPTER)
    /* Leave the core adapter initialized while skipping the project RMAPI
     * object/channel layer. This distinguishes core RM attach from later
     * Win98 RMAPI setup without tearing down the live adapter. */
    LogStr("NVX [OPENRM-DIAG]: keeping live adapter after RmInitAdapter.\n");
    return NV_OK;
#endif

#if defined(NVX_WIN98_DIAG_SHUTDOWN_AFTER_RM_INIT_ADAPTER)
    /* Diagnostic only: preserve the global RM/OS shim but stop the adapter
     * before returning to Win98. This isolates failures caused by a live GPU
     * adapter from failures caused by global RM state surviving Init_Complete. */
    LogStr("NVX [OPENRM-DIAG]: shutting down adapter before Init_Complete returns.\n");
    nvx_openrm_shutdown_adapter(nv);
    state->AdapterInitialized = NV_FALSE;
    LogStr("NVX [OPENRM-DIAG]: adapter shutdown returned; keeping global RM state.\n");
    return NV_OK;
#endif

#if defined(NVX_WIN98_DIAG_KEEP_AFTER_RM_INIT_MASK_INTERRUPTS)
    /* VideoPortInitialize on Win98 does not register HwVidInterrupt. Explicitly
     * mask device interrupts under RM's locks, then retain the initialized
     * adapter to test whether an IRQ path is causing the boot reset. */
    gpu = NV_GET_NV_PRIV_PGPU(nv);
    if (gpu) {
        THREAD_STATE_NODE maskThreadState;
        NV_STATUS maskStatus;
        threadStateInit(&maskThreadState, THREAD_STATE_FLAGS_NONE);
        maskStatus = rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE,
                                      RM_LOCK_MODULES_INIT);
        if (maskStatus == NV_OK) {
            maskStatus = rmGpuLocksAcquire(GPUS_LOCK_FLAGS_NONE,
                                           RM_LOCK_MODULES_INIT);
            if (maskStatus == NV_OK) {
                osDisableInterrupts(gpu, NV_FALSE);
                LogStr("NVX [OPENRM-DIAG]: hardware interrupts explicitly masked.\n");
                rmGpuLocksRelease(GPUS_LOCK_FLAGS_NONE, NULL);
            }
            rmapiLockRelease();
        }
        threadStateFree(&maskThreadState, THREAD_STATE_FLAGS_NONE);
        if (maskStatus != NV_OK) {
            LogStr("NVX [OPENRM-DIAG]: interrupt mask failed status=");
            LogHex(maskStatus);
            LogStr("\n");
            goto fail;
        }
    }
    LogStr("NVX [OPENRM-DIAG]: keeping live adapter after explicit IRQ mask.\n");
    return NV_OK;
#endif

#if defined(NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN) || \
    defined(NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX)
    /* Run only selected OpenRM engine pre-unload callbacks, leaving their
     * loaded state intact. This isolates the global gpuStatePreUnload stage
     * without performing engine unload or the subsequent state reload. */
    gpu = NV_GET_NV_PRIV_PGPU(nv);
    if (gpu) {
        THREAD_STATE_NODE preUnloadThreadState;
        NV_STATUS preUnloadStatus;
        NvBool preUnloadFound = NV_FALSE;
        NvU32 preUnloadIndex;
        NvU32 preUnloadCount;
        ENGDESCRIPTOR *preUnloadDescriptors;

        threadStateInit(&preUnloadThreadState, THREAD_STATE_FLAGS_NONE);
        preUnloadStatus = rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE,
                                          RM_LOCK_MODULES_DESTROY);
        if (preUnloadStatus == NV_OK) {
            preUnloadStatus = rmGpuLocksAcquire(GPUS_LOCK_FLAGS_NONE,
                                                RM_LOCK_MODULES_DESTROY);
            if (preUnloadStatus == NV_OK) {
                preUnloadDescriptors = gpuGetUnloadEngineDescriptors(gpu);
                preUnloadCount = gpuGetNumEngDescriptors(gpu);
                for (preUnloadIndex = 0; preUnloadIndex < preUnloadCount;
                     ++preUnloadIndex) {
                    ENGDESCRIPTOR descriptor =
                        preUnloadDescriptors[preUnloadIndex];
                    NvU32 engineClass = ENGDESC_FIELD(descriptor, _CLASS);
                    OBJENGSTATE *engineState;
                    NV_STATUS engineStatus;
                    NvBool selectedEngine = NV_TRUE;

#if defined(NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN)
                    if (preUnloadIndex <
                        (NvU32) NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MIN)
                        selectedEngine = NV_FALSE;
#endif
#if defined(NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX)
                    if (preUnloadIndex >
                        (NvU32) NVX_WIN98_DIAG_PREUNLOAD_ENGINE_INDEX_MAX)
                        selectedEngine = NV_FALSE;
#endif
                    if (!selectedEngine)
                        continue;

                    preUnloadFound = NV_TRUE;
                    engineState = gpuGetEngstate(gpu, descriptor);
                    if (!engineState)
                        continue;
                    engineStatus = engstateStatePreUnload(
                        gpu, engineState, GPU_STATE_DEFAULT);
                    LogStr("NVX [OPENRM-DIAG]: engine pre-unload index=");
                    LogHex(preUnloadIndex);
                    LogStr(" class=");
                    LogHex(engineClass);
                    LogStr(" status=");
                    LogHex(engineStatus);
                    LogStr("\n");
                    gpuServiceInterruptsAllGpus(gpu);
                }
                rmGpuLocksRelease(GPUS_LOCK_FLAGS_NONE, NULL);
            }
            rmapiLockRelease();
        }
        threadStateFree(&preUnloadThreadState, THREAD_STATE_FLAGS_NONE);
        if (preUnloadStatus != NV_OK || !preUnloadFound) {
            LogStr("NVX [OPENRM-DIAG]: selected engine pre-unload failed or range empty.\n");
            goto fail;
        }
    }
    LogStr("NVX [OPENRM-DIAG]: retaining engine state after selected pre-unload callbacks.\n");
#if defined(NVX_WIN98_DIAG_PREUNLOAD_CONTINUE)
    LogStr("NVX [OPENRM-DIAG]: continuing RMAPI setup after selected pre-unload callbacks.\n");
#else
    return NV_OK;
#endif
#endif

#if defined(NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS) || \
    defined(NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX) || \
    defined(NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN)
    /* Unload exactly one engine state after the initial successful state
     * load. This lets Win98 boot isolation bisect active engine state without
     * invoking gpuStateLoad a second time (which is not idempotent for every
     * engine, notably KernelGmmu). */
    gpu = NV_GET_NV_PRIV_PGPU(nv);
    if (gpu) {
        THREAD_STATE_NODE engineThreadState;
        NV_STATUS engineStatus;
        NvBool engineFound = NV_FALSE;
        NvU32 engineIndex;
        NvU32 engineCount;
        ENGDESCRIPTOR *engineDescriptors;

        threadStateInit(&engineThreadState, THREAD_STATE_FLAGS_NONE);
        engineStatus = rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE,
                                        RM_LOCK_MODULES_DESTROY);
        if (engineStatus == NV_OK) {
            engineStatus = rmGpuLocksAcquire(GPUS_LOCK_FLAGS_NONE,
                                             RM_LOCK_MODULES_DESTROY);
            if (engineStatus == NV_OK) {
                engineDescriptors = gpuGetUnloadEngineDescriptors(gpu);
                engineCount = gpuGetNumEngDescriptors(gpu);
                for (engineIndex = 0; engineIndex < engineCount;
                     ++engineIndex) {
                    ENGDESCRIPTOR descriptor = engineDescriptors[engineIndex];
                    NvU32 engineClass = ENGDESC_FIELD(descriptor, _CLASS);
                    OBJENGSTATE *engineState;
                    NvBool selectedEngine;

#if defined(NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS)
                    selectedEngine = engineClass ==
                        (NvU32) NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS;
#else
                    selectedEngine = NV_TRUE;
#if defined(NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN)
                    if (engineIndex <
                        (NvU32) NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MIN)
                        selectedEngine = NV_FALSE;
#endif
#if defined(NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX)
                    if (engineIndex >
                        (NvU32) NVX_WIN98_DIAG_UNLOAD_ENGINE_INDEX_MAX)
                        selectedEngine = NV_FALSE;
#endif
#endif
                    if (!selectedEngine)
                        continue;

                    engineFound = NV_TRUE;
                    LogStr("NVX [OPENRM-DIAG]: selected engine unload index=");
                    LogHex(engineIndex);
                    LogStr(" class=");
                    LogHex(engineClass);
                    LogStr("\n");
                    engineState = gpuGetEngstate(gpu, descriptor);
                    if (!engineState) {
                        engineStatus = NV_ERR_OBJECT_NOT_FOUND;
                    } else {
                        engineStatus = engstateStateUnload(
                            gpu, engineState, GPU_STATE_DEFAULT);
                    }
                    LogStr("NVX [OPENRM-DIAG]: selected engine unload status=");
                    LogHex(engineStatus);
                    LogStr("\n");
#if defined(NVX_WIN98_DIAG_UNLOAD_ENGINE_CLASS)
                    break;
#else
                    if (engineStatus != NV_OK)
                        break;
#endif
                }
                rmGpuLocksRelease(GPUS_LOCK_FLAGS_NONE, NULL);
            }
            rmapiLockRelease();
        }
        threadStateFree(&engineThreadState, THREAD_STATE_FLAGS_NONE);
        if (engineStatus != NV_OK || !engineFound) {
            LogStr("NVX [OPENRM-DIAG]: selected engine unload failed or class not found.\n");
            goto fail;
        }
    }
    LogStr("NVX [OPENRM-DIAG]: retaining active GPU state except selected engine.\n");
    return NV_OK;
#endif

#if defined(NVX_WIN98_DIAG_UNLOAD_GPU_STATE_AFTER_RM_INIT)
    /* Keep the RM adapter and API attached but unload the GPU engine state.
     * This isolates GPU state load from later adapter/client teardown. */
    gpu = NV_GET_NV_PRIV_PGPU(nv);
    if (gpu) {
        THREAD_STATE_NODE unloadThreadState;
        NV_STATUS unloadStatus;
        threadStateInit(&unloadThreadState, THREAD_STATE_FLAGS_NONE);
        unloadStatus = rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE,
                                        RM_LOCK_MODULES_DESTROY);
        if (unloadStatus == NV_OK) {
            unloadStatus = rmGpuLocksAcquire(GPUS_LOCK_FLAGS_NONE,
                                             RM_LOCK_MODULES_DESTROY);
            if (unloadStatus == NV_OK) {
                unloadStatus = gpuStateUnload(gpu, GPU_STATE_DEFAULT);
                LogStr("NVX [OPENRM-DIAG]: gpuStateUnload status=");
                LogHex(unloadStatus);
                LogStr("\n");
                if (unloadStatus == NV_OK)
                    owner->OpenRmGpuStateReady = NV_FALSE;
                rmGpuLocksRelease(GPUS_LOCK_FLAGS_NONE, NULL);
            }
            rmapiLockRelease();
        }
        threadStateFree(&unloadThreadState, THREAD_STATE_FLAGS_NONE);
        if (unloadStatus != NV_OK) {
            LogStr("NVX [OPENRM-DIAG]: gpu state unload failed.\n");
            goto fail;
        }
    }
    LogStr("NVX [OPENRM-DIAG]: keeping RM adapter attached with GPU state unloaded.\n");
    return NV_OK;
#endif

#if defined(NVX_WIN98_DIAG_UNLOAD_TIMER_STATE_AFTER_RM_INIT)
    /* Isolate the timer engine from the rest of the active GPU state. Keep
     * FIFO, GR, CE, display and memory engines initialized for the boot and
     * acceleration probes. This is a diagnostic-only partial transition. */
    gpu = NV_GET_NV_PRIV_PGPU(nv);
    if (gpu) {
        THREAD_STATE_NODE timerThreadState;
        NV_STATUS timerStatus;
        PENGDESCRIPTOR unloadDescriptors;
        NvU32 unloadCount;
        NvU32 unloadIndex;
        NvBool timerFound = NV_FALSE;

        threadStateInit(&timerThreadState, THREAD_STATE_FLAGS_NONE);
        timerStatus = rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE,
                                       RM_LOCK_MODULES_DESTROY);
        if (timerStatus == NV_OK) {
            timerStatus = rmGpuLocksAcquire(GPUS_LOCK_FLAGS_NONE,
                                            RM_LOCK_MODULES_DESTROY);
            if (timerStatus == NV_OK) {
                unloadDescriptors = gpuGetUnloadEngineDescriptors(gpu);
                unloadCount = gpuGetNumEngDescriptors(gpu);
                for (unloadIndex = 0; unloadIndex < unloadCount; ++unloadIndex) {
                    ENGDESCRIPTOR descriptor = unloadDescriptors[unloadIndex];
                    OBJENGSTATE *engineState;
                    if (ENGDESC_FIELD(descriptor, _CLASS) != classId(OBJTMR))
                        continue;
                    engineState = gpuGetEngstate(gpu, descriptor);
                    if (!engineState)
                        continue;
                    timerFound = NV_TRUE;
                    timerStatus = engstateStateUnload(gpu, engineState,
                                                      GPU_STATE_DEFAULT);
                    LogStr("NVX [OPENRM-DIAG]: timer engine unload status=");
                    LogHex(timerStatus);
                    LogStr("\n");
                    break;
                }
                rmGpuLocksRelease(GPUS_LOCK_FLAGS_NONE, NULL);
            }
            rmapiLockRelease();
        }
        threadStateFree(&timerThreadState, THREAD_STATE_FLAGS_NONE);
        if (timerStatus != NV_OK || !timerFound) {
            LogStr("NVX [OPENRM-DIAG]: timer engine unload failed or not found.\n");
            goto fail;
        }
    }
    LogStr("NVX [OPENRM-DIAG]: retaining active GPU state except timer engine.\n");
    return NV_OK;
#endif

#if defined(NVX_WIN98_DIAG_RELOAD_GPU_STATE_AFTER_RM_INIT)
    /* Re-run the complete OpenRM state transition once. Unlike the unload
     * diagnostic, this returns with the complete engine set active. */
    gpu = NV_GET_NV_PRIV_PGPU(nv);
    if (gpu) {
        THREAD_STATE_NODE reloadThreadState;
        NV_STATUS reloadStatus;
        threadStateInit(&reloadThreadState, THREAD_STATE_FLAGS_NONE);
        reloadStatus = rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE,
                                        RM_LOCK_MODULES_DESTROY);
        if (reloadStatus == NV_OK) {
            reloadStatus = rmGpuLocksAcquire(GPUS_LOCK_FLAGS_NONE,
                                             RM_LOCK_MODULES_DESTROY);
            if (reloadStatus == NV_OK) {
                reloadStatus = gpuStateUnload(gpu, GPU_STATE_DEFAULT);
                LogStr("NVX [OPENRM-DIAG]: reload-cycle unload status=");
                LogHex(reloadStatus);
                LogStr("\n");
                rmGpuLocksRelease(GPUS_LOCK_FLAGS_NONE, NULL);
            }
            rmapiLockRelease();
        }
        if (reloadStatus == NV_OK) {
            reloadStatus = rmapiLockAcquire(RMAPI_LOCK_FLAGS_NONE,
                                            RM_LOCK_MODULES_INIT);
            if (reloadStatus == NV_OK) {
                reloadStatus = rmGpuLocksAcquire(GPUS_LOCK_FLAGS_NONE,
                                                 RM_LOCK_MODULES_INIT);
                if (reloadStatus == NV_OK) {
                    reloadStatus = gpuStateLoad(gpu, GPU_STATE_DEFAULT);
                    LogStr("NVX [OPENRM-DIAG]: reload-cycle load status=");
                    LogHex(reloadStatus);
                    LogStr("\n");
                    rmGpuLocksRelease(GPUS_LOCK_FLAGS_NONE, NULL);
                }
                rmapiLockRelease();
            }
        }
        threadStateFree(&reloadThreadState, THREAD_STATE_FLAGS_NONE);
        if (reloadStatus != NV_OK) {
            LogStr("NVX [OPENRM-DIAG]: GPU state reload cycle failed.\n");
            goto fail;
        }
    }
    LogStr("NVX [OPENRM-DIAG]: full GPU state unloaded and reloaded.\n");
    return NV_OK;
#endif

#if defined(NVX_WIN98_DIAG_STOP_AFTER_RM_INIT_ADAPTER)
    LogStr("NVX [OPENRM-DIAG]: stopping after RmInitAdapter and unwinding adapter state.\n");
    status = NV_ERR_OPERATING_SYSTEM;
    goto fail;
#endif

    gpu = NV_GET_NV_PRIV_PGPU(nv);
    if (!gpu) {
        status = NV_ERR_INVALID_STATE;
        goto fail;
    }
    if (!nvx_openrm_create_rmapi_objects(owner, state, gpu)) {
        status = NV_ERR_OPERATING_SYSTEM;
        goto fail;
    }
#if defined(NVX_WIN98_DIAG_STOP_AFTER_RMAPI_OBJECTS)
    LogStr("NVX [OPENRM-DIAG]: stopping after RMAPI objects and graphics channels; unwinding adapter state.\n");
    status = NV_ERR_OPERATING_SYSTEM;
    goto fail;
#endif
    /* 620 moved the system address width into GpuArch; mirror upstream
     * RmInitDeviceDma: DMA width when the arch caps it, else the system
     * physical address width. */
    owner->OpenRmDmaAddressBits = gpuarchGetDmaAddrWidth(gpuGetArch(gpu));
    if (owner->OpenRmDmaAddressBits == 0)
        owner->OpenRmDmaAddressBits =
            gpuarchGetSystemPhysAddrWidth_HAL(gpuGetArch(gpu));
    if (owner->OpenRmDmaAddressBits < 32 ||
        owner->OpenRmDmaAddressBits > 63) {
        status = NV_ERR_INVALID_STATE;
        goto fail;
    }
#if defined(NVX_WIN98_DIAG_STOP_AFTER_DMA_WIDTH)
    LogStr("NVX [OPENRM-DIAG]: stopping after DMA address-width query; unwinding adapter state.\n");
    status = NV_ERR_OPERATING_SYSTEM;
    goto fail;
#endif

    {
        NV2080_CTRL_PERF_BOOST_PARAMS boost;
#if defined(NVX_WIN98_DIAG_SKIP_PERF_BOOST)
        owner->OpenRmPerfBoostAccepted = NV_FALSE;
        LogStr("NVX [OPENRM-DIAG]: leaving performance-boost control disabled.\n");
#else
        VideoPortZeroMemory(&boost, sizeof(boost));
        boost.flags = NV2080_CTRL_PERF_BOOST_FLAGS_CMD_BOOST_TO_MAX;
        boost.duration = NV2080_CTRL_PERF_BOOST_DURATION_INFINITE;
        owner->OpenRmPerfBoostAccepted = nvx_openrm_core_control(owner,
            owner->GspSubdeviceHandle, NV2080_CTRL_CMD_PERF_BOOST,
            &boost, sizeof(boost));
        LogStr("NVX [OPENRM-PERF]: max performance boost RM acceptance=");
        LogHex(owner->OpenRmPerfBoostAccepted);
        LogStr(" (actual clocks remain policy/thermal controlled).\n");
#endif
    }
#if defined(NVX_WIN98_DIAG_STOP_AFTER_PERF_BOOST)
    LogStr("NVX [OPENRM-DIAG]: stopping after performance-boost control; unwinding adapter state.\n");
    status = NV_ERR_OPERATING_SYSTEM;
    goto fail;
#endif
    return NV_OK;

fail:
    LogStr("NVX [OPENRM-INIT]: adapter attach failed; releasing partial state.\n");
    nvx_openrm_release_state(owner, state);
    return status;
}

NV_STATUS nvx_openrm_detach_gpu(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;

    if (!owner || owner != nvx_rm_port_get_owner() ||
        !owner->OpenRmLifecycleState)
        return NV_ERR_INVALID_STATE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    nvx_openrm_release_state(owner, state);
    return NV_OK;
}

/* nvx_openrm_policy.c */
NvBool nvx_openrm_gpu_intr_pending(void *bar0,NvU32 barBytes);

BOOLEAN nvx_openrm_isr(PNVX_DEVICE_EXTENSION owner, PBOOLEAN queueDpc)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    static volatile LONG deferredTraceCount;

    if (queueDpc)
        *queueDpc = FALSE;
    if (!owner || owner != nvx_rm_port_get_owner() ||
        !owner->OpenRmLifecycleState)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->Nv || !state->PrivateStateInitialized)
        return FALSE;
    /* An interrupt can arrive while OBJGPU is still being constructed (observed on Win7/WDDM,
     * where dxgkrnl connects the ISR before RM attach): there is no GPU object to mask yet. */
    if (!NV_GET_NV_PRIV_PGPU(state->Nv))
        return FALSE;

    /* The OpenRM boot sanity probe raises a software interrupt and expects
     * osSanityTestIsr to clear it synchronously at DIRQL. The Unix rm_isr
     * wrapper enters this helper directly, which is not safe from VideoPort's
     * ISR callback. Dispatch the HAL-only test handler directly in that case. */
    if (NV_GET_NV_PRIV_PGPU(state->Nv)->testIntr)
        return osSanityTestIsr(NV_GET_NV_PRIV_PGPU(state->Nv)) == NV_OK;

    /* Shared IRQ: only claim the line when this GPU really has an interrupt
     * pending (upstream rm_isr behaviour). Claiming it unconditionally starves
     * other devices on the line (e.g. a LAN adapter) and storms the IRQ. */
    if (owner->Bar0MmioVirtual && owner->Bar0Length &&
        !nvx_openrm_gpu_intr_pending(owner->Bar0MmioVirtual, owner->Bar0Length))
        return FALSE;

    /* Do not call RM's normal ISR at DIRQL. OpenRM can interrupt a thread
     * while it owns RM locks, and osIsr reacquires the GPU lock. Mask the GPU
     * interrupt and run the upstream ISR from VideoPort's DPC after the
     * interrupted RM critical section exits. The synthetic boot sanity IRQ
     * above remains synchronous because RM requires it to complete inline. */
    state->DeferredTopHalfPending = 1;
    osDisableInterrupts(NV_GET_NV_PRIV_PGPU(state->Nv), NV_TRUE);
    if (state->AdapterInitialized && queueDpc)
        *queueDpc = TRUE;
    if (__sync_fetch_and_add(&deferredTraceCount, 1) < 12)
        NvxOpenRmTrace("NVX [OPENRM-ISR]: hardware interrupt masked for RM DPC\r\n");
    return TRUE;
}

BOOLEAN nvx_openrm_isr_top_pending(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;

    if (!owner || owner != nvx_rm_port_get_owner() ||
        !owner->OpenRmLifecycleState)
        return FALSE;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    return state->AdapterInitialized && state->DeferredTopHalfPending ?
        TRUE : FALSE;
}

static VOID nvx_openrm_trace_hex32(NvU32 value)
{
    static const char digits[] = "0123456789ABCDEF";
    char text[11];
    NvU32 i;

    text[0] = '0';
    text[1] = 'x';
    for (i = 0; i < 8; ++i)
        text[2 + i] = digits[(value >> ((7U - i) * 4U)) & 0xfU];
    text[10] = '\0';
    NvxOpenRmTrace(text);
}

VOID nvx_openrm_isr_dpc(PNVX_DEVICE_EXTENSION owner)
{
    NVX_OPENRM_LIFECYCLE_STATE *state;
    NvU32 needBottomHalf = 0;
    NvBool handled;
    static volatile LONG dpcTraceCount;
    LONG dpcTraceSlot = __sync_fetch_and_add(&dpcTraceCount, 1);

    if (!owner || !owner->OpenRmLifecycleState)
        return;
    state = (NVX_OPENRM_LIFECYCLE_STATE *)owner->OpenRmLifecycleState;
    if (!state->Nv || !state->PrivateStateInitialized)
        return;

    if (__sync_lock_test_and_set(&state->DeferredTopHalfPending, 0)) {
        if (rmGpuLocksAreHeld()) {
            state->DeferredTopHalfPending = 1;
            if (dpcTraceSlot < 8)
                NvxOpenRmTrace("NVX [OPENRM-ISR]: DPC deferred until RM GPU lock release\r\n");
            return;
        }
        if (dpcTraceSlot < 8)
            NvxOpenRmTrace("NVX [OPENRM-ISR]: DPC entering upstream rm_isr\r\n");
        if (dpcTraceSlot < 8 && owner->Bar0MmioVirtual) {
            PUCHAR bar0 = (PUCHAR)owner->Bar0MmioVirtual;
            NvxOpenRmTrace("NVX [OPENRM-ISR]: pre-rm_isr DISP intr=");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611ec0)));
            NvxOpenRmTrace(" winExc=");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x61184c)));
            NvxOpenRmTrace(" otherExc=");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611854)));
            NvxOpenRmTrace(" ctrl=");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611848)));
            NvxOpenRmTrace(" coreStat/data/code=");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611020)));
            NvxOpenRmTrace("/");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611024)));
            NvxOpenRmTrace("/");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611028)));
            NvxOpenRmTrace(" corePutGet=");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x680000)));
            NvxOpenRmTrace("/");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x680004)));
            NvxOpenRmTrace("\r\n");
        }
        handled = rm_isr(NULL, state->Nv, &needBottomHalf);
        if (dpcTraceSlot < 8) {
            NvxOpenRmTrace("NVX [OPENRM-ISR]: DPC rm_isr handled=");
            NvxOpenRmTrace(handled ? "1" : "0");
            NvxOpenRmTrace(" bottomHalf=");
            NvxOpenRmTrace(needBottomHalf ? "1\r\n" : "0\r\n");
            if (owner->Bar0MmioVirtual) {
                PUCHAR bar0 = (PUCHAR)owner->Bar0MmioVirtual;
                NvxOpenRmTrace("NVX [OPENRM-ISR]: post-rm_isr coreStat/data/code=");
                nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                    (PULONG)(bar0 + 0x611020)));
                NvxOpenRmTrace("/");
                nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                    (PULONG)(bar0 + 0x611024)));
                NvxOpenRmTrace("/");
                nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                    (PULONG)(bar0 + 0x611028)));
                NvxOpenRmTrace(" corePutGet=");
                nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                    (PULONG)(bar0 + 0x680000)));
                NvxOpenRmTrace("/");
                nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                    (PULONG)(bar0 + 0x680004)));
                NvxOpenRmTrace("\r\n");
            }
        }
        if (needBottomHalf)
            state->DeferredBottomHalfPending = 1;
        else if (!handled && rmGpuLocksAreHeld())
            state->DeferredTopHalfPending = 1;
    }

    if (__sync_lock_test_and_set(&state->DeferredBottomHalfPending, 0)) {
        rm_isr_bh(NULL, state->Nv);
        if (dpcTraceSlot < 8 && owner->Bar0MmioVirtual) {
            PUCHAR bar0 = (PUCHAR)owner->Bar0MmioVirtual;
            NvxOpenRmTrace("NVX [OPENRM-ISR]: post-rm_isr_bh coreStat/data/code=");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611020)));
            NvxOpenRmTrace("/");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611024)));
            NvxOpenRmTrace("/");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x611028)));
            NvxOpenRmTrace(" corePutGet=");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x680000)));
            NvxOpenRmTrace("/");
            nvx_openrm_trace_hex32(VideoPortReadRegisterUlong(
                (PULONG)(bar0 + 0x680004)));
            NvxOpenRmTrace("\r\n");
        }
    }
}
