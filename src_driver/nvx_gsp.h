#ifndef _NVX_GSP_H_
#define _NVX_GSP_H_

#include "miniport.h"

#if defined(NVX_NT31)
ULONG NvxNt31ReadPciConfig(ULONG bus, ULONG slot, PVOID buffer,
                           ULONG offset, ULONG length);
ULONG NvxNt31WritePciConfig(ULONG bus, ULONG slot, PVOID buffer,
                            ULONG offset, ULONG length);
#endif
#include "nvx_display.h"
#include "nvx_gr_context.h"
#include "nvx_3d_abi.h"
#include "nvx_openrm_os_services.h"
#include "include/nvx_nvidia_open_shim.h"

#define MAX_NVX_MODES 64

/* Shared scratch buffer ownership across the GR and CE submission helpers. */
extern volatile ULONG NvxGrUserSubmitBusy;

/* GSP Mailbox & Falcon Register Offsets (derived from NVIDIA swref) */
#ifndef NV_PGSP_FALCON_MAILBOX0
#define NV_PGSP_FALCON_MAILBOX0        0x110040
#endif
#ifndef NV_PGSP_FALCON_MAILBOX1
#define NV_PGSP_FALCON_MAILBOX1        0x110044
#endif
#ifndef NV_PGSP_FALCON_OS
#define NV_PGSP_FALCON_OS              0x110080
#endif
#ifndef NV_PGSP_FALCON_DOORBELL
#define NV_PGSP_FALCON_DOORBELL        0x110004
#endif
#ifndef NV_PGSP_FALCON_CPUCTL
#define NV_PGSP_FALCON_CPUCTL          0x110100
#endif
#ifndef NV_PGSP_FALCON_BOOTVEC
#define NV_PGSP_FALCON_BOOTVEC         0x110104
#endif
#ifndef NV_PGSP_FALCON_DMATRFBASE
#define NV_PGSP_FALCON_DMATRFBASE      0x110110
#endif
#ifndef NV_PGSP_FALCON_DMATRFMOFF
#define NV_PGSP_FALCON_DMATRFMOFF      0x110114
#endif
#ifndef NV_PGSP_FALCON_DMATRFCMD
#define NV_PGSP_FALCON_DMATRFCMD       0x110118
#endif
#ifndef NV_PGSP_FALCON_DMATRFFBOFF
#define NV_PGSP_FALCON_DMATRFFBOFF     0x11011C
#endif
#ifndef NV_PGSP_FALCON_DMATRFBASE1
#define NV_PGSP_FALCON_DMATRFBASE1     0x110128
#endif
#ifndef NV_PGSP_FALCON_CPUCTL_ALIAS
#define NV_PGSP_FALCON_CPUCTL_ALIAS    0x110130
#endif
#ifndef NV_PGSP_FALCON_ENGINE
#define NV_PGSP_FALCON_ENGINE          0x1103C0
#endif
#ifndef NV_PGSP_FBIF_BASE
#define NV_PGSP_FBIF_BASE              0x110600
#endif
#ifndef NV_PGSP_MAILBOX_ARG0
#define NV_PGSP_MAILBOX_ARG0           0x110804
#endif
#ifndef NV_PGSP_MAILBOX_ARG1
#define NV_PGSP_MAILBOX_ARG1           0x110808
#endif
#ifndef NV_PGSP_QUEUE_HEAD0
#define NV_PGSP_QUEUE_HEAD0            0x110C00
#endif
#ifndef NV_PGSP_QUEUE_TAIL0
#define NV_PGSP_QUEUE_TAIL0            0x110C04
#endif
#ifndef NV_PGSP_QUEUE_HEAD1
#define NV_PGSP_QUEUE_HEAD1            0x110C08
#endif
#ifndef NV_PGSP_QUEUE_TAIL1
#define NV_PGSP_QUEUE_TAIL1            0x110C0C
#endif
#ifndef NV_PGSP_FALCON_RISCV_STAT
#define NV_PGSP_FALCON_RISCV_STAT      0x111388
#endif
#ifndef NV_PGSP_FALCON_BCR
#define NV_PGSP_FALCON_BCR             0x111668
#endif

/* SEC2 security Falcon register offsets (Ampere family). */
#ifndef NV_PSEC_FALCON_MAILBOX0
#define NV_PSEC_FALCON_MAILBOX0        0x840040
#endif
#ifndef NV_PSEC_FALCON_MAILBOX1
#define NV_PSEC_FALCON_MAILBOX1        0x840044
#endif
#ifndef NV_PSEC_FALCON_CPUCTL
#define NV_PSEC_FALCON_CPUCTL          0x840100
#endif
#ifndef NV_PSEC_FALCON_BOOTVEC
#define NV_PSEC_FALCON_BOOTVEC         0x840104
#endif
#ifndef NV_PSEC_FALCON_DMATRFBASE
#define NV_PSEC_FALCON_DMATRFBASE      0x840110
#endif
#ifndef NV_PSEC_FALCON_DMATRFMOFF
#define NV_PSEC_FALCON_DMATRFMOFF      0x840114
#endif
#ifndef NV_PSEC_FALCON_DMATRFCMD
#define NV_PSEC_FALCON_DMATRFCMD       0x840118
#endif
#ifndef NV_PSEC_FALCON_DMATRFFBOFF
#define NV_PSEC_FALCON_DMATRFFBOFF     0x84011C
#endif
#ifndef NV_PSEC_FALCON_DMATRFBASE1
#define NV_PSEC_FALCON_DMATRFBASE1     0x840128
#endif
#ifndef NV_PSEC_FALCON_CPUCTL_ALIAS
#define NV_PSEC_FALCON_CPUCTL_ALIAS    0x840130
#endif
#ifndef NV_PSEC_FALCON_ENGINE
#define NV_PSEC_FALCON_ENGINE          0x8403C0
#endif
#define NV_PSEC_FBIF_BASE              0x840600
#define NV_PSEC_FALCON2_MOD_SEL        0x841180
#define NV_PSEC_FALCON2_UCODE_ID       0x841198
#define NV_PSEC_FALCON2_ENGIDMASK      0x84119C
#define NV_PSEC_FALCON2_PARAADDR       0x841210

#define GSP_FW_WPR_META_MAGIC          0xdc3aae21371a60b3ULL
#define GSP_FW_WPR_META_REVISION       1
#define GSP_FW_WPR_VERIFIED            0xa0a0a0a0a0a0a0a0ULL

/* GSP Staging Memory Layout Offsets in DMA buffer */
#define GSP_FW_IMAGE_OFFSET            0x00000000ULL
#define GSP_FW_IMAGE_SIZE              0x02448000ULL
#define GSP_RADIX3_LVL0_OFFSET         0x02450000ULL
#define GSP_RADIX3_LVL1_OFFSET         0x02451000ULL
#define GSP_RADIX3_LVL2_OFFSET         0x02452000ULL
#define GSP_SIG_OFFSET                 0x02470000ULL
#define GSP_SIG_SIZE                   0x00001000ULL
#define GSP_BOOTLOADER_OFFSET          0x02480000ULL
#define GSP_BOOTER_LOAD_OFFSET         0x02490000ULL
#define GSP_WPR_META_OFFSET            0x024B0000ULL
#define GSP_SHARED_OFFSET              0x02500000ULL
#define GSP_SHARED_SIZE                0x00081000UL
#define GSP_CMD_QUEUE_OFFSET           0x02501000ULL
#define GSP_STAT_QUEUE_OFFSET          0x02541000ULL
#define GSP_LIBOS_ARGS_OFFSET          0x024E0000ULL
#define GSP_RM_ARGS_OFFSET             0x024E1000ULL
#define GSP_SCRATCH_OFFSET             0x02F00000ULL
#define GSP_SCRATCH_SIZE               0x20000UL
#define GSP_PAGE_TABLES_OFFSET         0x02E00000ULL
#define GSP_VRAM_GPU_VA                0x100000000ULL
#define GSP_VRAM_MAP_BYTES             0x200000000ULL
#define GSP_VRAM_SLICE_BYTES           0x00200000ULL
#define GSP_VRAM_SLICE_COUNT           4096UL
#define GSP_VRAM_PD0_COUNT             16UL
#define GSP_VRAM_TABLE_BYTES           0x110000UL
#define GSP_VRAM_LPT_OFFSET            0x10000UL
#define GSP_UPLOAD_PTE_OFFSET          0xA000UL
#define GSP_PAGE_TABLES_SIZE           0xB000UL
#define GSP_GR_CONTEXT_BYTES           0x00C00000UL
#define GSP_GR_CONTEXT_GPU_VA          0x10200000ULL
#define GSP_GR_CONTEXT_TEST_GPU_VA     0x10E00000ULL
#define GSP_DISPLAY_PUSH_OFFSET        0x02E10000ULL
#define GSP_GR_TEST_PTES_OFFSET        0x02E13000ULL
#define GSP_GR_TEST_PTES_SIZE          0x6000UL
#define GSP_UPLOAD_OFFSET              0x02600000ULL
#define GSP_UPLOAD_SIZE                0x00800000UL
#define GSP_UPLOAD_GPU_VA              0x28000000ULL
#define GSP_UPLOAD_MAX_BYTES           0x0000F000UL
#define NVX_CE_ASYNC_COPY_SLOTS         14U
#define NVX_CE_ASYNC_COPY_BASE          0x11000UL
#define NVX_CE_ASYNC_COPY_STRIDE         0x1000UL
#define NVX_CE_ASYNC_COPY_FENCE_OFFSET   0x0F00UL

#pragma pack(push, 1)
/* Libos Init Argument */
typedef struct _LIBOS_MEMORY_REGION_INIT_ARGUMENT {
    unsigned long long Id8;
    unsigned long long Pa;
    unsigned long long Size;
    unsigned char      Kind;
    unsigned char      Loc;
    unsigned char      Pad[6];
} LIBOS_MEMORY_REGION_INIT_ARGUMENT, *PLIBOS_MEMORY_REGION_INIT_ARGUMENT;

/* Firmware 535.113.01 ABI; newer RM headers are incompatible. */
typedef struct _MESSAGE_QUEUE_INIT_ARGUMENTS {
    ULONG64 SharedMemPhysAddr;
    ULONG PageTableEntryCount;
    ULONG Pad;
    ULONG64 CmdQueueOffset;
    ULONG64 StatQueueOffset;
    ULONG64 LocklessCmdQueueOffset;
    ULONG64 LocklessStatQueueOffset;
} MESSAGE_QUEUE_INIT_ARGUMENTS;

typedef struct _GSP_ARGUMENTS_CACHED {
    MESSAGE_QUEUE_INIT_ARGUMENTS MessageQueueInitArguments;
    ULONG OldLevel;
    ULONG Flags;
    UCHAR InPmTransition;
    UCHAR Reserved[3];
    ULONG GpuInstance;
    ULONG64 ProfilerPa;
    ULONG64 ProfilerSize;
} GSP_ARGUMENTS_CACHED, *PGSP_ARGUMENTS_CACHED;

typedef struct _NVX_MSGQ_HEADER {
    ULONG Version, Size, MsgSize, MsgCount;
    ULONG WritePtr, Flags, RxHdrOff, EntryOff;
    ULONG ReadPtr;
} NVX_MSGQ_HEADER;

/* Use official upstream GspFwWprMeta from open-gpu-kernel-modules (aliased for existing call sites) */
typedef GspFwWprMeta GSP_FW_WPR_META_V1;
typedef GspFwWprMeta *PGSP_FW_WPR_META_V1;

/* VBE 2.0/3.0 Controller Information Block */
typedef struct _VBE_INFO_BLOCK {
    CHAR   VbeSignature[4];       /* "VESA" */
    USHORT VbeVersion;            /* 0x0200, 0x0300 */
    ULONG  OemStringPtr;          /* Real mode far pointer */
    ULONG  Capabilities;
    ULONG  VideoModePtr;          /* Real mode far pointer to mode list */
    USHORT TotalMemory;           /* 64KB blocks */
    USHORT OemSoftwareRev;
    ULONG  OemVendorNamePtr;
    ULONG  OemProductNamePtr;
    ULONG  OemProductRevPtr;
    UCHAR  Reserved[222];
    UCHAR  OemData[256];
} VBE_INFO_BLOCK, *PVBE_INFO_BLOCK;

/* VBE 2.0/3.0 Mode Information Block */
typedef struct _VBE_MODE_INFO {
    USHORT ModeAttributes;        /* bit 0: supported, bit 7: linear buffer */
    UCHAR  WinAAttributes;
    UCHAR  WinBAttributes;
    USHORT WinGranularity;
    USHORT WinSize;
    USHORT WinASegment;
    USHORT WinBSegment;
    ULONG  WinFuncPtr;
    USHORT BytesPerScanLine;      /* Exact hardware scanline stride */
    USHORT XResolution;           /* Width in pixels */
    USHORT YResolution;           /* Height in pixels */
    UCHAR  XCharSize;
    UCHAR  YCharSize;
    UCHAR  NumberOfPlanes;
    UCHAR  BitsPerPixel;          /* BPP (8, 16, 24, 32) */
    UCHAR  NumberOfBanks;
    UCHAR  MemoryModel;
    UCHAR  BankSize;
    UCHAR  NumberOfImagePages;
    UCHAR  Reserved1;
    UCHAR  RedMaskSize;
    UCHAR  RedFieldPosition;
    UCHAR  GreenMaskSize;
    UCHAR  GreenFieldPosition;
    UCHAR  BlueMaskSize;
    UCHAR  BlueFieldPosition;
    UCHAR  RsvdMaskSize;
    UCHAR  RsvdFieldPosition;
    UCHAR  DirectColorModeInfo;
    ULONG  PhysBasePtr;           /* 32-bit physical linear framebuffer address */
    ULONG  OffScreenMemOffset;
    USHORT OffScreenMemSize;
    USHORT LinBytesPerScanLine;
    UCHAR  BnkNumberOfImagePages, LinNumberOfImagePages;
    UCHAR  LinRedMaskSize, LinRedFieldPosition;
    UCHAR  LinGreenMaskSize, LinGreenFieldPosition;
    UCHAR  LinBlueMaskSize, LinBlueFieldPosition;
    UCHAR  LinRsvdMaskSize, LinRsvdFieldPosition;
    ULONG  MaxPixelClock;
    UCHAR  Reserved2[190];
} VBE_MODE_INFO, *PVBE_MODE_INFO;

/* NVIDIA Firmware Container Binary Header */
typedef struct _NVFW_BIN_HDR {
    ULONG  BinMagic;              /* 0x10DE */
    ULONG  BinVer;                /* Version */
    ULONG  BinSize;               /* Total size */
    ULONG  HeaderOffset;          /* Descriptor offset */
    ULONG  DataOffset;            /* Code/payload offset */
    ULONG  DataSize;              /* Payload size */
} NVFW_BIN_HDR, *PNVFW_BIN_HDR;

/* NVIDIA GSP RISC-V Ucode Descriptor Header */
typedef struct _RM_RISCV_UCODE_DESC {
    ULONG  Version;
    ULONG  BootloaderOffset;
    ULONG  BootloaderSize;
    ULONG  BootloaderParamOffset;
    ULONG  BootloaderParamSize;
    ULONG  RiscvElfOffset;
    ULONG  RiscvElfSize;
    ULONG  AppVersion;
    ULONG  ManifestOffset;
    ULONG  ManifestSize;
    ULONG  MonitorDataOffset;
    ULONG  MonitorDataSize;
    ULONG  MonitorCodeOffset;
    ULONG  MonitorCodeSize;
    ULONG  BIsMonitorEnabled;
    ULONG  SwbromCodeOffset, SwbromCodeSize;
    ULONG  SwbromDataOffset, SwbromDataSize;
    ULONG  FbReservedSize;
    ULONG  IsEntireRiscvImageSignedAsCode;
} RM_RISCV_UCODE_DESC, *PRM_RISCV_UCODE_DESC;
#pragma pack(pop)

typedef struct _VIDEO_MODE_DEF {
    ULONG Width;
    ULONG Height;
    ULONG BitsPerPel;
    ULONG Frequency;
    ULONG VbeMode32;
    ULONG VbeModeAlt;
} VIDEO_MODE_DEF;

#ifndef NVX_TRACE_ALLOCATIONS
#define NVX_TRACE_ALLOCATIONS 0
#endif

#ifndef NVX_TRACE_HOTPATH
#define NVX_TRACE_HOTPATH 0
#endif

#ifndef NVX_3D_USER_BUFFER_SLOTS
#if defined(NVX_WIN98)
/* Win9x loads the MiniVDD as one preloaded LE object. 8192 full BO
 * descriptors make each static device extension nearly 4 MiB, which makes
 * the VxD itself too large to load reliably. Keep the 9x registry bounded;
 * NT builds retain 16384 slots to accommodate the 8170 live client BOs
 * observed during XP x86 3DMark05. */
#define NVX_3D_USER_BUFFER_SLOTS 4096U
#else
#define NVX_3D_USER_BUFFER_SLOTS 16384U
#endif
#endif
#ifndef NVX_3D_CLIENT_SESSION_SLOTS
#if defined(NVX_WIN98)
#define NVX_3D_CLIENT_SESSION_SLOTS 8U
#else
#define NVX_3D_CLIENT_SESSION_SLOTS 32U
#endif
#endif
#define NVX_3D_FENCE_TRACK_SLOTS 1024U
#define NVX_3D_MAX_INFLIGHT_BATCHES 256U
#ifndef NVX_NVC0_CAPTURE_BATCH_SLOTS
#if defined(NVX_WIN98)
#define NVX_NVC0_CAPTURE_BATCH_SLOTS 2U
#else
#define NVX_NVC0_CAPTURE_BATCH_SLOTS 4U
#endif
#endif
#ifndef NVX_NVC0_CAPTURE_DWORDS
#if defined(NVX_WIN98)
#define NVX_NVC0_CAPTURE_DWORDS 128U
#else
#define NVX_NVC0_CAPTURE_DWORDS 512U
#endif
#endif
typedef struct _NVX_NVC0_BATCH_CAPTURE {
    ULONG64 FenceValue, PushGpuVa;
    ULONG DwordCount, CapturedDwords, ReferenceCount;
    ULONG64 BufferIds[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG64 BufferGpuVas[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG64 BufferBytes[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG BufferUsage[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG BufferWidth[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG BufferHeight[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG BufferPitchBytes[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG BufferTileMode[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG BufferMemoryKind[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG Dwords[NVX_NVC0_CAPTURE_DWORDS];
} NVX_NVC0_BATCH_CAPTURE;
/* RM resources belong to a client, never to the currently submitting app.
 * GPU VAs are disjoint in the validated shared aperture; contexts and queues
 * are private. Hardware scheduling remains RM's responsibility. */
typedef struct NVX_GR_CLIENT_CHANNEL {
    NvU64 ClientToken;
    ULONG ProcessId;
    ULONG64 BackingBufferId, GpuVa;
    PVOID Virtual;
    PHYSICAL_ADDRESS Physical;
    ULONG Tsg, ContextShare, Channel, Notifier, Memory;
    ULONG Objects[5], ObjectClasses[5], ClassIds[5]; /* 3D, compute, I2M, 2D, CE */
    ULONG SubmitToken, RunlistBase, RunlistId, Put, HardwareChannelId;
    ULONG UserdOffset, UserdAperture, UserdAttribute, GpfifoEntries;
    ULONG UsermodeHandle;
    PVOID UsermodeMapping;
    PVOID UserdMapping;
    ULONG DrawTraceCount, CompletedBatches;
    ULONG64 PerfSubmitCount, PerfDwordCount, PerfSubmitLookupSlots;
    ULONG64 PerfSubmitCycles, PerfSubmitMaxCycles, PerfBufferLookupCycles;
    ULONG64 PerfSubmitIoctlCount, PerfSubmitIoctlCycles;
    ULONG64 PerfSubmitIoctlMaxCycles, PerfSubmitFailures;
    ULONG64 PerfPushCopyCycles;
    ULONG64 PerfBatchCopyCycles, PerfBatchPendingCycles;
    ULONG64 PerfBatchValidationCycles;
    ULONG64 PerfNvc0PacketValidationCycles;
    ULONG64 PerfNvc0BindingValidationCycles;
    ULONG64 PerfBufferReferenceCount, PerfRelocationCount;
    ULONG64 PerfLastPerfReport;
    ULONG64 PerfFenceWaitPolls, PerfFenceWaitMaxPolls;
    ULONG64 PerfFenceWaitCalls;
    ULONG64 PerfFenceFastPolls;
    ULONG64 PerfSubmitLockPolls, PerfDoorbellRetries;
    ULONG Nvc0CaptureHead, Nvc0CaptureCount;
    BOOLEAN Ready, Faulted, FaultRejectLogged, FaultCaptureLogged;
    BOOLEAN Promoted, Scheduled, Submitting;
    BOOLEAN TsgAllocated, NotifierAllocated, MemoryAllocated, HardwareIdAllocated;
    BOOLEAN OpenRmObjects;
    /* Owner process exited: its RM client (and the backing mapping) may
     * already be gone, so Virtual must not be read; fences count as done. */
    BOOLEAN Abandoned;
    ULONG64 LastFence, CompletedFence;
    NVX_NVC0_BATCH_CAPTURE Nvc0Captures[NVX_NVC0_CAPTURE_BATCH_SLOTS];
} NVX_GR_CLIENT_CHANNEL;
#define NVX_GR_CLIENT_USERD_OFFSET 0xb400U /* Legacy direct-GSP path only. */
#define NVX_RM_CLASS_VOLTA_USERMODE_A 0x0000c361U
#define NVX_RM_USERMODE_BYTES 0x00010000U
#define NVX_RM_USERMODE_DOORBELL_OFFSET 0x00000090U
/* Upstream RAMUSERD_GP_GET / GP_PUT occupy dwords 34 and 35. */
#define NVX_RM_USERD_GP_GET_OFFSET 0x00000088U
#define NVX_RM_USERD_GP_PUT_OFFSET 0x0000008cU
#define NVX_GR_CLIENT_CONTEXT_OFFSET 0x200000U
#define NVX_GR_CLIENT_BACKING_BYTES (NVX_GR_CLIENT_CONTEXT_OFFSET + 12U*1024U*1024U)
typedef struct NVX_3D_CLIENT_SESSION_ENTRY {
    ULONG64 ClientToken;
    ULONG ProcessId;
    ULONG OpenRmClientHandle;
    ULONG OpenRmDeviceHandle;
    ULONG OpenRmSubdeviceHandle;
    ULONG OpenRmVaSpaceHandle;
    NVX_GR_CLIENT_CHANNEL Graphics;
    PVOID D3d9BrokerKernel;
    PVOID D3d9BrokerUser;
    PVOID D3d9BrokerMdl;
    ULONG D3d9BrokerBytes;
    ULONG D3d9BrokerNextSequence;
    BOOLEAN D3d9BrokerWorker;
    BOOLEAN Closing;
} NVX_3D_CLIENT_SESSION_ENTRY;
typedef struct _NVX_3D_USER_BUFFER_ENTRY {
    ULONG64 Id;
    ULONG64 GpuVa;
    ULONG64 DepthGpuVa;
    ULONG64 ClientToken;
    ULONG64 AllocationToken;
    ULONG Bytes;
    ULONG Usage;
    ULONG RequestUsage;
    ULONG Width;
    ULONG Height;
    ULONG PitchBytes;
    ULONG TileMode;
    ULONG MemoryKind;
    ULONG Alignment;
    ULONG Busy;
    ULONG InFlightRefs;
    ULONG64 LastFence;
    ULONG CopyRefs;
    ULONG CopySlot;
    ULONG64 CopyFence;
    BOOLEAN PendingFree;
    ULONG GartFirstPage;
    ULONG GartPageCount;
    BOOLEAN GartUnmapPending;
    ULONG RmMemoryHandle;
    ULONG RmVaHandle;
    ULONG RmKernelMemHandle;
    ULONG RmKernelVaHandle;
    ULONG64 RmKernelGpuVa;
    ULONG64 RmPhysicalOffset;
    ULONG64 RmGpuVa;
    BOOLEAN RmMemoryRegistered;
    BOOLEAN RmApiOwned;
    PVOID SystemMdl;
    PVOID SystemVirtual;
    PVOID UserVirtual;
    PVOID UserMapMdl; /* XP: MDL over the RM CPU mapping used for ring-3 maps */
    BOOLEAN RmImported; /* RmMemoryHandle belongs to the client (IMPORT_RM) */
    PHYSICAL_ADDRESS SystemPhysical;
} NVX_3D_USER_BUFFER_ENTRY;
typedef NVX_3D_USER_BUFFER_ENTRY *PNVX_3D_USER_BUFFER_ENTRY;
BOOLEAN Nvx3dBindOpenRmClient(PVOID HwDeviceExtension, ULONG64 clientToken,
    ULONG clientHandle, ULONG deviceHandle, ULONG subdeviceHandle,
    ULONG vaSpaceHandle);
/* RM root clients allocated by user processes through the RMAPI escape:
 * recorded with their owning process so the dead-client reaper can free
 * them (with their BAR1 mappings) after a process exits or is killed. */
VOID Nvx3dTrackUserRmRoot(ULONG rootHandle, ULONG processId);
VOID Nvx3dForgetUserRmRoot(ULONG rootHandle);
BOOLEAN Nvx3dCopyUserBufferGpuRange(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG64 gpuVa, PVOID destination, ULONG bytes,
    ULONG64 *bufferId, ULONG64 *bufferGpuVa, ULONG *bufferBytes);
BOOLEAN Nvx3dOpenRmGetSessionHandles(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG *client, ULONG *device, ULONG *subdevice,
    ULONG *vaSpace);
BOOLEAN Nvx3dOpenRmValidateCurrentSession(PVOID HwDeviceExtension,
    ULONG64 clientToken);
BOOLEAN Nvx3dOpenRmAllocObject(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG parent,
    ULONG object, ULONG classId, PVOID parameters, ULONG parametersSize);
BOOLEAN Nvx3dOpenRmControlObject(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG object,
    ULONG command, PVOID parameters, ULONG parametersSize);
BOOLEAN Nvx3dOpenRmFreeObject(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG parent,
    ULONG object);
BOOLEAN Nvx3dOpenRmFilterSupportedClasses(PVOID HwDeviceExtension,
    ULONG64 clientToken, const ULONG *candidates, ULONG candidateCount,
    ULONG *supportedClasses);
BOOLEAN Nvx3dOpenRmGetUserdLocation(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG *aperture, ULONG *attribute);
BOOLEAN Nvx3dOpenRmMapKernelMemory(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG memoryHandle, ULONG length, PVOID *mapping);
BOOLEAN Nvx3dOpenRmUnmapKernelMemory(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG memoryHandle, PVOID mapping);
typedef struct _NVX_3D_PENDING_BATCH {
    ULONG State; /* 0 free, 1 reserved, 2 queued, 3 being retired */
    ULONG BufferCount;
    ULONG64 ClientToken;
    ULONG64 FenceValue;
    ULONG BufferSlots[NVX_3D_MAX_BATCH_BUFFERS];
    ULONG64 BufferIds[NVX_3D_MAX_BATCH_BUFFERS];
} NVX_3D_PENDING_BATCH;
typedef struct _NVX_3D_PENDING_COPY {
    ULONG State; /* 0 free, 1 reserved, 2 queued, 3 being retired */
    ULONG CopySlot;
    ULONG BufferSlot;
    ULONG64 BufferId;
    ULONG64 ClientToken;
    ULONG64 FenceValue;
} NVX_3D_PENDING_COPY;

typedef struct _NVX_DEVICE_EXTENSION {
    ULONG DeviceId;
    ULONG RevisionId;
    ULONG PmcBoot0;
    ULONG Chipset;
    PHYSICAL_ADDRESS PhysicalBar0;
    ULONG Bar0Length;
    PVOID Bar0MmioVirtual;
    PHYSICAL_ADDRESS PhysicalBar1;
    ULONG Bar1Length;
#if defined(NVX_NT31)
    PVOID Nt31VbeRomVirtual;
    ULONG Nt31NvidiaCandidateCount;
    PHYSICAL_ADDRESS Nt31NvidiaCandidateBar1[16];
    ULONG Nt31NvidiaCandidateBus[16];
    ULONG Nt31NvidiaCandidateSlot[16];
    ULONG Nt31NvidiaCandidateDeviceId[16];
    ULONG Nt31NvidiaCandidateRevision[16];
    BOOLEAN Nt31OpenRmAttempted;
#endif
    PVOID FramebufferVirtual;
    ULONG CurrentModeIndex;
    ULONG NumModes;
    VIDEO_MODE_INFORMATION Modes[MAX_NVX_MODES];
    NVX_DISPLAY_TIMING ModeTimings[MAX_NVX_MODES];
    ULONG ModeVbeIds[MAX_NVX_MODES];
    PHYSICAL_ADDRESS ModeFramebuffer[MAX_NVX_MODES];

    /* Display Resolution Tracking */
    ULONG ActiveWidth;
    ULONG ActiveHeight;
    ULONG ActiveBpp;
    ULONG ActiveFreq;

    /* GSP Subsystem State */
    BOOLEAN GspInitialized; /* Only set after RM INIT_DONE, not WPR verification. */
    BOOLEAN GspBootVerified;
    UCHAR Pad[6];
    PVOID DmaAdapter;
    /* Early reservation for OpenRM's single-range GSP firmware image. */
    PVOID OpenRmGspImageReserveMdl;
    PVOID OpenRmGspImageReserveVirtual;
    PVOID OpenRmGspImageReservePfns;
    ULONG OpenRmGspImageReserveBytes;
    ULONG64 OpenRmGspImageReserveDmaAddress;
    BOOLEAN OpenRmGspImageReserveDmaCommon;
    UCHAR OpenRmGspImageReservePad[7];
    NVX_OPENRM_OS_SERVICES OpenRmOsServices;
    ULONG OpenRmDmaAddressBits;
    /* Guarded OpenRM lifecycle state; owns nv_state_t/nv_priv_t allocations. */
    PVOID OpenRmLifecycleState;
    /* True only while upstream GPU engine state is loaded and safe to submit. */
    BOOLEAN OpenRmGpuStateReady;
    /* Per-adapter upstream DisplayPort connector state. */
    PVOID OpenRmDplibState;
    /* Upstream NVKMS kernel client and allocated device/display handles. */
    PVOID NvkmsPerOpen;
    ULONG NvkmsDeviceHandle;
    ULONG NvkmsNumDisps;
    ULONG NvkmsDispHandles[8];
    ULONG NvkmsSurfaceHandles[2];
    ULONG NvkmsDpyIds[2];
    BOOLEAN NvkmsModuleLoaded;
    BOOLEAN NvkmsDeviceAllocated;
    UCHAR NvkmsReserved[2];
    /* EVO channel classes are selected from the per-device RM class list. */
    ULONG OpenRmDisplayCoreClass;
    ULONG OpenRmDisplayWindowClass;
    ULONG OpenRmDisplayWindowImmClass;
    BOOLEAN OpenRmDisplayChannelsReady;
    BOOLEAN OpenRmPerfBoostAccepted;
    PHYSICAL_ADDRESS GspDmaPhysical;
    PVOID GspDmaVirtual;
    PVOID GspGrContextVirtual;
    PHYSICAL_ADDRESS GspGrContextPhysical;
    ULONG GspGrContextLength;
    ULONG GspFaultBufferHandle;
    PVOID GspFaultQueueVirtual;
    PHYSICAL_ADDRESS GspFaultQueuePhysical;
    ULONG GspFaultQueueLength;
    PVOID GspFaultShadowVirtual;
    PHYSICAL_ADDRESS GspFaultShadowPhysical;
    ULONG GspFaultShadowLength;
    BOOLEAN GspFaultShadowRegistered;
    BOOLEAN GspGrContextAliasMapped;
    BOOLEAN GspGrContextAliasVerified;
    BOOLEAN GspGrPromotionAccepted;
    ULONG GspDmaLength;
    ULONG Reserved6;
    PHYSICAL_ADDRESS CmdQueuePhysical;
    PVOID CmdQueueVirtual;
    ULONG CmdQueueSize;
    ULONG Reserved7;
    PHYSICAL_ADDRESS StatQueuePhysical;
    PVOID StatQueueVirtual;
    ULONG StatQueueSize;
    ULONG Reserved8;
    ULONG RpcSeqNumber;
    /* A timed-out synchronous RPC has an unknown completion state. */
    BOOLEAN GspRpcFaulted;
    /* ALLOC/CONTROL/FREE share one command and one reply queue. */
    volatile ULONG GspRpcBusy;

    /* FWSEC staging is kept alive on ambiguous DMA/Falcon timeouts. */
    PVOID FwsecDmaAdapter;
    PHYSICAL_ADDRESS FwsecDmaPhysical;
    PVOID FwsecDmaVirtual;
    ULONG FwsecDmaLength;
    BOOLEAN FwsecFrtsReady;
    ULONG64 VerifiedFrtsOffset;
    ULONG64 VerifiedWprEnd;
    ULONG64 VerifiedVgaWorkspaceOffset;
    PHYSICAL_ADDRESS PhysicalInstBar;
    ULONG PciBusNumber;
    ULONG PciSlot;
    ULONG PhysicalInstBarLength;
    ULONG GspAssertCount;
    BOOLEAN GspMmuFaultQueued;
    ULONG GspClientHandle;
    ULONG GspDeviceHandle,GspSubdeviceHandle;
    ULONG GspDisplayHandle;
    ULONG GspSupportedDisplays;
    ULONG GspConnectedDisplays;
    ULONG NativeDisplayHandle;
    ULONG NativeDisplayCaps;
    BOOLEAN NativeDisplayAttempted,NativeDisplayChannelsReady;
    /* RM display instance memory is device-global and survives channel teardown. */
    BOOLEAN NativeDisplayInstanceReady;
    ULONG64 NativeDisplayInstance;
    ULONG NativeDisplayChannels[3];
    ULONG NativeDisplayCorePut;
    BOOLEAN NativeDisplayNotifierReady;
    BOOLEAN NativeDisplayFaulted;
    BOOLEAN NativeDualActive;
    ULONG MonitorSor[8],MonitorProtocol[8];
    ULONG MonitorDpMaxLinkRate[8],MonitorDpLaneCount[8];
    BOOLEAN MonitorDpEnhancedFraming[8],MonitorDpTrainingComplete[8];
    BOOLEAN IsSecondaryDisplay;
    PVOID PrimaryDeviceExtension;
    PVOID SecondaryDeviceExtension;
    ULONG SecondaryDpDisplayId;
    BOOLEAN SecondaryDpTrainReady,SecondaryDpEnhancedFraming,SecondaryDpTrainingAttempted;
    ULONG SecondaryDpMaxLinkRate;
    ULONG SecondaryDpLaneCount;
    BOOLEAN DualViewAttached;
    ULONG DisplayWindowMask;
    ULONG DisplayHeadCount;
    ULONG DisplayHeadMask;
    ULONG DisplayActiveIds[4];
    ULONG DisplayRoutableMask;
    ULONG DisplayHeadRoutingMap;
    NVX_DISPLAY_TIMING MonitorTiming[8];
    /* Exact progressive timings decoded from each monitor's EDID. OpenRM
     * mode setting must use the selected mode's full timing, not just the
     * preferred/native timing above. */
    NVX_DISPLAY_TIMING MonitorModes[8][MAX_NVX_MODES];
    ULONG MonitorModeCount[8];
    ULONG MonitorCount;
    ULONG MonitorIds[8];
    ULONG MonitorEdidBytes[8];
    UCHAR MonitorEdid[8][2048];
    ULONG GspVaSpaceHandle;
    ULONG GspScratchMemoryHandle;
    ULONG GspVirtualMemoryHandle;
    ULONG64 GspScratchGpuVa;
    ULONG64 GspVramGpuVa,GspVramMapBytes;
    BOOLEAN GspSecondaryVaMapped;
    ULONG GspChannelGroupHandle;
    ULONG GspContextShareHandle;
    ULONG GspChannelHandle;
    PVOID GspGpfifoVirtual;
    PVOID GspUserdVirtual;
    PVOID GspChannelUserdVirtual;
    ULONG64 GspGpfifoGpuVa;
    ULONG GspCopyEngineHandle;
    ULONG GspCopyEngineType;
    ULONG GspGraphicsTsgHandle;
    ULONG GspGraphicsContextShareHandle;
    ULONG GspGraphicsChannelHandle;
    ULONG GspGraphicsObjectHandle;
    ULONG GspGraphicsClassId;
    ULONG GspGraphicsComputeObjectHandle;
    ULONG GspGraphicsM2mfObjectHandle;
    ULONG GspGraphicsCopyObjectHandle;
    ULONG GspGraphics2dObjectHandle;
    ULONG GspGraphicsObjectClassEngineId;
    ULONG GspGraphicsComputeClassEngineId;
    ULONG GspGraphicsM2mfClassEngineId;
    ULONG GspGraphicsCopyClassEngineId;
    ULONG GspGraphics2dClassEngineId;
    BOOLEAN GspCopyVerified;
    BOOLEAN GspChannelFaulted;
    BOOLEAN GspGraphicsChannelReady;
    BOOLEAN GspGraphicsCommandVerified;
    BOOLEAN GspGraphicsDataWriteVerified;
    BOOLEAN GspGraphicsPixelClearVerified;
    BOOLEAN GspGraphicsTriangleVerified;
    BOOLEAN GspGraphicsClientTriangleVerified;
    BOOLEAN GspGraphicsChannelFaulted;
    BOOLEAN GspGraphicsDeviceFaulted;
    BOOLEAN GspGraphicsUserAllocReady;
    BOOLEAN GspGraphicsUserSubmitReady;
    ULONG64 Nvx3dNextBufferId;
    ULONG64 Nvx3dLastSubmitToken;
    ULONG64 Nvx3dLastSubmitClientToken;
    ULONG Nvx3dLastSubmitReply[20];
    ULONG64 Nvx3dLastFence;
    ULONG64 Nvx3dCompletedFence;
    ULONG64 Nvx3dFenceSequence[NVX_3D_FENCE_TRACK_SLOTS];
    ULONG64 Nvx3dFenceOwner[NVX_3D_FENCE_TRACK_SLOTS];
    /* Reap a rotating window on hot submission; do a full sweep on drain. */
    volatile ULONG Nvx3dBatchReapCursor;
    volatile ULONG Nvx3dPendingCopyCount;
    NVX_3D_PENDING_BATCH Nvx3dPendingBatches[NVX_3D_MAX_INFLIGHT_BATCHES];
    NVX_3D_PENDING_COPY Nvx3dPendingCopies[NVX_3D_MAX_INFLIGHT_BATCHES];
    ULONG64 GspCopySlotFence[NVX_CE_ASYNC_COPY_SLOTS];
    NVX_3D_CLIENT_SESSION_ENTRY Nvx3dClientSessions[NVX_3D_CLIENT_SESSION_SLOTS];
    /* Preserve the newest oversized command batch in full for a later GR
       fault dump. Small batches are already complete in each channel ring. */
    ULONG64 Nvx3dFullCaptureClientToken, Nvx3dFullCaptureFence;
    ULONG Nvx3dFullCaptureDwordCount;
    ULONG Nvx3dFullCaptureDwords[NVX_3D_MAX_PUSH_DWORDS];
    ULONG Nvx3dBufferSlots[NVX_3D_USER_BUFFER_SLOTS];
    NVX_3D_USER_BUFFER_ENTRY Nvx3dBuffers[NVX_3D_USER_BUFFER_SLOTS];
    PVOID BatchScratchBuffer;
    ULONG BatchScratchBytes;
    NVX_GART_HEAP GspGartHeap;
    PVOID GspVramPteVirtual;
    PHYSICAL_ADDRESS GspVramPtePhysical;
    ULONG GspVramPteLength;
    PVOID GspGartPteVirtual;
    PHYSICAL_ADDRESS GspGartPtePhysical;
    ULONG GspGartPteLength;
    BOOLEAN GspGartReady;
    BOOLEAN GspFbLayoutValid;
    ULONG GspFbRegionCount;
    ULONG64 GspFbFreeBase,GspFbFreeLimit;
    ULONG64 GspBar1PageDirectory,GspBar2PageDirectory;
    BOOLEAN GspScanoutMapped;
    ULONG64 GspScanoutPhysical,GspScanoutBytes;
    /* Reusable CE submission queue state */
    ULONG GspGPPut;
    ULONG GspNextFence;
    ULONG GspRunlistBase;
    ULONG GspSubmitToken;
    ULONG GspChannelPut;
    ULONG GspCeChannelHandle;
    PVOID GspCeGpfifoVirtual;
    ULONG64 GspCeGpfifoGpuVa;
    PVOID GspCeUserdVirtual;
    ULONG GspCeSubmitToken;
    ULONG GspCePut;
    ULONG GspCeCopyClassId;
    ULONG GspCeNextFence;
    ULONG GspGraphicsRunlistBase;
    ULONG GspGraphicsSubmitToken;
    ULONG GspGraphicsGPPut;
    NVX_GR_LAYOUT GspClientGrLayout;
    PVOID GspChannelIdHeap;
    ULONG RpcTxSequence,RpcRxSequence;
    NV2080_CTRL_GR_GET_CTX_BUFFER_INFO_PARAMS GrContextInfoParams;
    UCHAR RpcTxRecord[262144];
    UCHAR RpcControlPayload[262144];
    UCHAR RpcRxRecord[270336];
} NVX_DEVICE_EXTENSION, *PNVX_DEVICE_EXTENSION;

NV_STATUS nvx_openrm_attach_gpu(PNVX_DEVICE_EXTENSION owner);
NV_STATUS nvx_openrm_detach_gpu(PNVX_DEVICE_EXTENSION owner);
void *nvx_openrm_get_rmapi(PNVX_DEVICE_EXTENSION owner);
NvU32 nvx_openrm_get_gpu_device_instance(PNVX_DEVICE_EXTENSION owner);
NV_STATUS nvx_openrm_set_gc6_blocked(PNVX_DEVICE_EXTENSION owner,
                                     NvBool blocked);
NvU32 nvx_openrm_get_gpu_id(PNVX_DEVICE_EXTENSION owner);
BOOLEAN nvx_nvkms_attach(PNVX_DEVICE_EXTENSION owner);
void nvx_nvkms_detach(PNVX_DEVICE_EXTENSION owner);
ULONG nvx_nvkms_enum_modes(PNVX_DEVICE_EXTENSION owner,
                           NVX_DISPLAY_TIMING *out, ULONG maxOut);
BOOLEAN nvx_nvkms_set_mode(PNVX_DEVICE_EXTENSION owner, NvU32 displayIndex,
                           NvU32 head, const NVX_DISPLAY_TIMING *timing,
                           NvU32 width, NvU32 height, NvU32 pitch,
                           NvU64 framebufferAddress);
BOOLEAN nvx_openrm_evo_cursor_image(PNVX_DEVICE_EXTENSION owner, ULONG head,
    const ULONG *argbPixels, ULONG width, ULONG height, BOOLEAN visible);
BOOLEAN nvx_openrm_evo_cursor_move(PNVX_DEVICE_EXTENSION owner, ULONG head,
    LONG x, LONG y);
BOOLEAN nvx_nvkms_set_cursor_image(PNVX_DEVICE_EXTENSION owner,
                                   const ULONG *argbPixels, ULONG width,
                                   ULONG height, BOOLEAN visible,
                                   ULONG displayIndex, ULONG head);
BOOLEAN nvx_nvkms_flip_offset(PNVX_DEVICE_EXTENSION owner, const NVX_WDDM_FLIP *f);
BOOLEAN nvx_nvkms_move_cursor(PNVX_DEVICE_EXTENSION owner, LONG x, LONG y,
                              ULONG displayIndex, ULONG head);
BOOLEAN nvx_openrm_get_scanout_surface(PNVX_DEVICE_EXTENSION owner,
    NvU32 slot, NvU64 bytes, NvU32 *rmClient, NvU32 *rmMemory,
    NvU64 *allocationBytes);
BOOLEAN nvx_openrm_map_vram_bo(PNVX_DEVICE_EXTENSION owner,
    NvU32 memoryHandle, NvU64 bytes, NvU64 *gpuVa);
VOID nvx_openrm_unmap_vram_bo(PNVX_DEVICE_EXTENSION owner,
    NvU32 memoryHandle, NvU64 gpuVa);
NV_STATUS nvx_openrm_share_scanout_object_to_client(
    PNVX_DEVICE_EXTENSION owner, NvU32 sourceClient, NvU32 sourceMemory,
    NvU32 targetClient);
BOOLEAN nvx_openrm_isr(PNVX_DEVICE_EXTENSION owner, PBOOLEAN queueDpc);
VOID nvx_openrm_isr_dpc(PNVX_DEVICE_EXTENSION owner);
BOOLEAN nvx_openrm_isr_top_pending(PNVX_DEVICE_EXTENSION owner);
VOID NvxOpenRmGpuLockReleased(VOID);
VOID NvxOpenRmTrace(const char *s);
BOOLEAN nvx_openrm_core_alloc(PNVX_DEVICE_EXTENSION owner, ULONG parent,
    ULONG object, ULONG classId, PVOID parameters, ULONG parametersSize);
BOOLEAN nvx_openrm_core_control(PNVX_DEVICE_EXTENSION owner, ULONG object,
    ULONG command, PVOID parameters, ULONG parametersSize);
BOOLEAN nvx_openrm_core_free(PNVX_DEVICE_EXTENSION owner, ULONG parent,
    ULONG object);
BOOLEAN nvx_openrm_core_map_cpu(PNVX_DEVICE_EXTENSION owner, ULONG target,
    ULONG memory, ULONG64 offset, ULONG64 length, PVOID *address);
BOOLEAN nvx_openrm_core_unmap_cpu(PNVX_DEVICE_EXTENSION owner, ULONG target,
    ULONG memory, PVOID address);
BOOLEAN nvx_openrm_hash_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
    NvU64 offset, NvU32 bytes, NvU32 *hash);
BOOLEAN nvx_openrm_alloc_segment(PNVX_DEVICE_EXTENSION owner, NvU64 bytes,
                                 NvU32 *client, NvU32 *memoryHandle,
                                 NvU64 *gpuVa, NvU64 *barOffset, PVOID *cpu);
NvU64 nvx_openrm_segment_gpu_va(PNVX_DEVICE_EXTENSION owner, NvU64 *size);
BOOLEAN nvx_openrm_get_scanout_cpu_mapping(PNVX_DEVICE_EXTENSION owner,
    NvU32 slot, PVOID *address);
BOOLEAN nvx_openrm_copy_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
                                NvU64 offset, const void *source,
                                NvU32 bytes);
BOOLEAN nvx_openrm_alloc_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
    NvU64 bytes, NvU32 *memoryHandle, NvU32 *contextHandle,
    NvU64 *offset);
BOOLEAN nvx_openrm_share_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
    NvU32 processId, NvU32 *sourceClient, NvU32 *sourceMemory,
    NvU64 *bytes);
BOOLEAN nvx_openrm_program_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 head,
    NvU32 slot, NvU32 width, NvU32 height, NvU32 pitch,
    const NVX_DISPLAY_TIMING *timing);
int NvxOpenRmSetPrimaryMode(PVOID HwDeviceExtension, NvU32 width,
    NvU32 height, NvU32 bpp, NvU32 *framebufferPhysical);
int NvxOpenRmGetPrimaryScanoutCpuMapping(PVOID HwDeviceExtension,
    NvU32 *mappingAddress);
BOOLEAN nvx_openrm_create_evo_channels(PNVX_DEVICE_EXTENSION owner);
BOOLEAN nvx_openrm_release_evo_channels(PNVX_DEVICE_EXTENSION owner);
BOOLEAN nvx_openrm_submit_evo(PNVX_DEVICE_EXTENSION owner, NvU32 channelIndex,
    const NvU32 *packet, NvU32 dwordCount);

/* GSP Firmware Blobs */
#ifdef __VXDKERNEL__
extern const unsigned char *g_pNvxFirmwareStart;
extern const unsigned char *g_pNvxFirmwareEnd;
#define _binary_dist_full_gsp_ga10x_bin_start g_pNvxFirmwareStart
#define _binary_dist_full_gsp_ga10x_bin_end   g_pNvxFirmwareEnd
#else
extern const unsigned char _binary_dist_full_gsp_ga10x_bin_start[];
extern const unsigned char _binary_dist_full_gsp_ga10x_bin_end[];
#endif

/* Logging utilities */
VOID LogStr(const char *s);
VOID LogHex(unsigned long long val);

/* GSP Engine entrypoints */
BOOLEAN NvxGspInitDisplayChannels(PVOID HwDeviceExtension);
BOOLEAN NvxGspReleaseDisplayChannels(PVOID HwDeviceExtension);
BOOLEAN NvxGspVerifyDisplays(PNVX_DEVICE_EXTENSION dev);
VOID NvxGspLogDisplayChannelState(PNVX_DEVICE_EXTENSION dev);
BOOLEAN NvxNativeSetSecondaryScanout(PVOID HwDeviceExtension);
BOOLEAN NvxFlushDmaRange(PVOID Address, ULONG Bytes);
VOID NvxGspWakeSecondaryDpSink(PVOID HwDeviceExtension);
VOID NvxGspTrainSecondaryDpLink(PVOID HwDeviceExtension);
BOOLEAN NvxGspTrainDpLink(PVOID HwDeviceExtension, ULONG displayId,
                          ULONG laneCount, ULONG linkRate,
                          BOOLEAN enhancedFraming);
BOOLEAN NvxGspDiscoverScanout(PVOID HwDeviceExtension,ULONG modeIndex);
VOID NvxOpenRmDiscoverDisplays(PVOID HwDeviceExtension);
#if defined(NVX_OPENRM_OS_WIN98)
BOOLEAN NvxOpenRmBeginKernelMapOverride(ULONG64 length);
VOID NvxOpenRmEndKernelMapOverride(VOID);
#endif
BOOLEAN NvxGspSubmitCopy(PVOID HwDeviceExtension,ULONG64 dstVa,ULONG64 srcVa,ULONG bytes);
typedef struct NVX_GPU_COPY_RECT {
    ULONG64 DstVa, SrcVa;
    ULONG SrcPitch, DstPitch, BytesPerLine, LineCount;
} NVX_GPU_COPY_RECT;
BOOLEAN NvxGspSubmitCopyRects(PVOID extension,const NVX_GPU_COPY_RECT *rects,
                               ULONG count);
BOOLEAN NvxGspSubmitCopyRectsAsync(PVOID extension,
    const NVX_GPU_COPY_RECT *rects,ULONG count,ULONG slot,ULONG64 *fenceValue);
BOOLEAN NvxGspWaitCopyFence(PVOID extension,ULONG slot,ULONG64 fenceValue,
                            ULONG timeoutMs);
BOOLEAN NvxGspUploadSpans(PVOID extension,ULONG64 dstVa,
                          const NVX_3D_UPLOAD_SPANS *request);
BOOLEAN NvxGspSubmitCopy2D(PVOID HwDeviceExtension,ULONG64 dstVa,ULONG64 srcVa,
                           ULONG srcPitch,ULONG dstPitch,ULONG bytesPerLine,ULONG lineCount);
/* Overlap-safe 2D move through reserved CE scratch; reverseRows is TRUE when
 * the destination starts below the source in the same pitched surface. */
BOOLEAN NvxGspSubmitMemmove2D(PVOID HwDeviceExtension,ULONG64 dstVa,
    ULONG64 srcVa,ULONG pitch,ULONG bytesPerLine,ULONG lineCount,
    BOOLEAN reverseRows);
/* Internal variants for callers that already own NvxGrUserSubmitBusy. */
BOOLEAN NvxGspSubmitCopy2DLocked(PVOID HwDeviceExtension,ULONG64 dstVa,
                                 ULONG64 srcVa,ULONG srcPitch,ULONG dstPitch,
                                 ULONG bytesPerLine,ULONG lineCount);
BOOLEAN NvxGspSetVramPageKind(PVOID HwDeviceExtension,ULONG64 gpuVa,
                               ULONG kind,BOOLEAN map);
BOOLEAN NvxGspSetVramRangeKind(PVOID HwDeviceExtension,ULONG64 gpuVa,
                                ULONG bytes,ULONG kind,BOOLEAN map);
BOOLEAN NvxGspMapGartRange(PVOID HwDeviceExtension,ULONG firstPage,
                           ULONG pageCount,ULONG64 physical,ULONG bytes);
BOOLEAN NvxGspMapGartPfnArray(PVOID HwDeviceExtension,ULONG firstPage,
                              ULONG pageCount,PVOID pfnArray,ULONG bytes);
BOOLEAN NvxGspUnmapGartRange(PVOID HwDeviceExtension,ULONG firstPage,
                             ULONG pageCount);
BOOLEAN NvxGspSubmitFill(PVOID HwDeviceExtension,ULONG64 dstVa,ULONG color,ULONG bytes);
BOOLEAN NvxGspSubmitFillLocked(PVOID HwDeviceExtension,ULONG64 dstVa,
                               ULONG color,ULONG bytes);
BOOLEAN NvxGspSubmitFillRect(PVOID HwDeviceExtension,ULONG64 dstVa,
                             ULONG color,ULONG bytesPerLine,ULONG pitch,
                             ULONG lineCount);
BOOLEAN NvxGspSubmitUserClear(PVOID HwDeviceExtension,ULONG64 dstVa,
                              ULONG color,ULONG64 fenceValue,
                              ULONG *matchingPixels);
BOOLEAN NvxGspSubmitUserColorTargetClear(PVOID HwDeviceExtension,
    ULONG64 dstVa,ULONG width,ULONG height,ULONG tileMode,ULONG color,
    ULONG64 fenceValue,ULONG *matchingSamples);
BOOLEAN NvxGspSubmitNvc0ColorTargetClear(PVOID HwDeviceExtension,
    ULONG64 dstVa,ULONG width,ULONG height,ULONG tileMode,ULONG color,
    ULONG64 fenceValue);
BOOLEAN NvxGspSubmitNvc0NativeClear(PVOID HwDeviceExtension,ULONG64 clientToken,
    const uint32_t *nvc0Dwords,ULONG64 fenceValue);
BOOLEAN NvxGspSubmitClientUserClear(PVOID HwDeviceExtension,ULONG64 clientToken,
    ULONG64 dstVa,ULONG bytes,ULONG color,ULONG64 fenceValue);
BOOLEAN NvxGspSubmitClientColorTargetClear(PVOID HwDeviceExtension,
    ULONG64 clientToken,ULONG64 dstVa,ULONG bytes,ULONG width,ULONG height,
    ULONG tileMode,ULONG color,ULONG64 fenceValue);
ULONG NvxGspCountUserClearPixels(const volatile UCHAR *bytes,ULONG color);
BOOLEAN NvxGspSubmitNvc0Batch(PVOID HwDeviceExtension,ULONG64 clientToken,
    const uint32_t *nvc0Dwords,ULONG dwordCount,
    const NVX_3D_ALLOC_BUFFER *allocations,ULONG allocationCount,
    PVOID pushVirtual,ULONG64 pushGpuVa,ULONG pushBytes,ULONG64 *completedFence);
/* NVK_EXEC: append client-VA pushbuffer segments to the client's GPFIFO. */
BOOLEAN NvxGspSubmitNvkExec(PVOID HwDeviceExtension,ULONG64 clientToken,
    const NVX_3D_NVK_EXEC_ENTRY *entries,ULONG count,ULONG64 *completedFence);
VOID NvxGspLogClientSubmissionStats(PVOID HwDeviceExtension,ULONG64 clientToken);
VOID NvxGspLogClientPerfSample(PVOID HwDeviceExtension,ULONG64 clientToken);
BOOLEAN NvxGspSubmitUserColorTargetTriangles(PVOID HwDeviceExtension,
    ULONG64 dstVa,ULONG width,ULONG height,ULONG tileMode,ULONG64 vertexVa,
    ULONG vertexCount,ULONG color,ULONG64 fenceValue,BOOLEAN verifyFullTarget);
BOOLEAN NvxGspSubmitUserColorTargetDepthClear(PVOID HwDeviceExtension,
    ULONG64 depthVa,ULONG bytes,ULONG64 fenceValue);
BOOLEAN NvxGspSubmitUserColorTargetDepthTriangles(PVOID HwDeviceExtension,
    ULONG64 dstVa,ULONG width,ULONG height,ULONG tileMode,ULONG64 depthVa,
    ULONG depthPitchBytes,ULONG64 vertexVa,ULONG vertexCount,ULONG color,
    ULONG depthMode,ULONG64 fenceValue);
BOOLEAN NvxGspSubmitUserTriangle(PVOID HwDeviceExtension,ULONG64 dstVa,
                                 ULONG64 fenceValue,ULONG *greenPixels,
                                 ULONG *whitePixels);
BOOLEAN NvxGspSubmitUserTriangleBuffer(PVOID HwDeviceExtension,ULONG64 dstVa,
                                 ULONG64 depthVa,ULONG64 vertexVa,ULONG color,
                                 ULONG vertexCount,
                                 BOOLEAN preserveTarget,
                                 BOOLEAN depthTest,
                                 ULONG depthFormat,
                                 ULONG64 fenceValue,ULONG *drawPixels,
                                 ULONG *whitePixels);
BOOLEAN NvxGspSubmitUserDepthClear(PVOID HwDeviceExtension,ULONG64 depthVa,
                                   BOOLEAN zf32,ULONG64 fenceValue);
BOOLEAN NvxGspRunZf32Diagnostic(PVOID HwDeviceExtension,ULONG64 dstVa,
                                ULONG64 depthVa,ULONG64 vertexVa,
                                ULONG64 fenceValue);
BOOLEAN NvxGspReadUserSurface(PVOID HwDeviceExtension,ULONG64 srcVa,
                              PULONG output,ULONG outputPixels);
BOOLEAN NvxGspReadUserBuffer(PVOID HwDeviceExtension,ULONG64 srcVa,
                             PVOID output,ULONG bytes);
BOOLEAN NvxGspAllocateVramBo(PVOID HwDeviceExtension,ULONG memoryHandle,
                             ULONG64 physicalOffset,ULONG bytes,
                             ULONG alignment,ULONG64 *gpuVa);
BOOLEAN NvxGspFreeVramBo(PVOID HwDeviceExtension,ULONG memoryHandle,
                         ULONG64 dmaOffset);
BOOLEAN NvxGspReadUserColorTargetTile(PVOID HwDeviceExtension,ULONG64 srcVa,
    ULONG targetWidth,ULONG targetHeight,ULONG tileMode,ULONG tileX,ULONG tileY,
    PULONG output,ULONG outputPixels);
BOOLEAN NvxGspWaitUserFence(PVOID HwDeviceExtension,ULONG64 fenceValue,
                            ULONG timeoutMs);
BOOLEAN NvxGspUpload(PVOID HwDeviceExtension,ULONG64 dstVa,const void *src,ULONG bytes);

NVX_GR_CLIENT_CHANNEL *NvxGspFindClientChannel(PVOID, ULONG64);
BOOLEAN NvxGspOpenClientChannel(PVOID, NVX_3D_CHANNEL_LEASE *, PVOID,
                               PHYSICAL_ADDRESS, ULONG64, ULONG64, ULONG);
BOOLEAN NvxGspCloseClientChannel(PVOID, ULONG64);
BOOLEAN NvxGspGetClientChannel(PVOID, NVX_3D_CHANNEL_LEASE *);
BOOLEAN NvxGspUnregisterFaultShadow(PNVX_DEVICE_EXTENSION dev);
int NvxGspSequencerCore(void *context,unsigned int opcode);

/* Win98 maps device memory with default (cacheable) attributes. After a
 * doorbell store, flush the line so the write reaches the device. No-op
 * elsewhere. */
#if defined(NVX_OPENRM_OS_WIN98) && defined(__i386__)
#define NVX_DOORBELL_FLUSH(p) \
    __asm__ __volatile__("clflush (%0)\n\tmfence" :: "r"((volatile void *)(p)) : "memory")
#else
#define NVX_DOORBELL_FLUSH(p) ((void)(p))
#endif
#endif /* _NVX_GSP_H_ */
