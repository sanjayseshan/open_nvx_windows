#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winioctl.h>
#include "nvx_3d_abi.h"

#if defined(NVX_NT31)
UCHAR NTAPI NvxNt31GetCurrentIrql(VOID);
VOID NTAPI NvxNt31FlushWriteBuffer(VOID);
PVOID NTAPI NvxNt31AllocatePoolWithTag(ULONG PoolType, SIZE_T Bytes,
                                      ULONG Tag);
#define VideoPortGetCurrentIrql NvxNt31GetCurrentIrql
#define KeGetCurrentIrql NvxNt31GetCurrentIrql
#define KeStallExecutionProcessor VideoPortStallExecution
#define ExAllocatePoolWithTag NvxNt31AllocatePoolWithTag
#undef InterlockedCompareExchange
#undef InterlockedDecrement
#undef InterlockedExchange
#undef InterlockedIncrement
#undef InterlockedCompareExchangePointer
#undef InterlockedExchangePointer
#define InterlockedCompareExchange(Destination, Exchange, Comparand) \
    __sync_val_compare_and_swap((Destination), (Comparand), (Exchange))
#define InterlockedDecrement(Addend) __sync_sub_and_fetch((Addend), 1)
#define InterlockedExchange(Target, Value) \
    __sync_lock_test_and_set((Target), (Value))
#define InterlockedIncrement(Addend) __sync_add_and_fetch((Addend), 1)
#define InterlockedCompareExchangePointer(Destination, Exchange, Comparand) \
    __sync_val_compare_and_swap((Destination), (Comparand), (Exchange))
#define InterlockedExchangePointer(Target, Value) \
    __sync_lock_test_and_set((Target), (Value))
#endif
#include "include/nvx_openrm_rmapi_abi.h"

#ifndef NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP
#define NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP 0
#endif
#define NVX_XP_D3D9_OFFSCREEN_HEAP_BYTES (16UL * 1024UL * 1024UL)

#define FILE_DEVICE_VIDEO 0x00000023

typedef LARGE_INTEGER PHYSICAL_ADDRESS, *PPHYSICAL_ADDRESS;
typedef LONG VP_STATUS;

/* Keep the small VideoPort pool API declaration here: this project uses a
   curated DDK surface rather than including the full video.h header. */
typedef enum _VP_POOL_TYPE {
    VpNonPagedPool = 0,
    VpPagedPool = 1,
    VpNonPagedPoolCacheAligned = 4,
    VpPagedPoolCacheAligned = 5
} VP_POOL_TYPE;
PVOID NTAPI VideoPortAllocatePool(PVOID HwDeviceExtension,
                                  VP_POOL_TYPE PoolType,
                                  SIZE_T NumberOfBytes, ULONG Tag);
VOID NTAPI VideoPortFreePool(PVOID HwDeviceExtension, PVOID Ptr);

#ifndef NO_ERROR
#define NO_ERROR 0
#endif
#ifndef ERROR_INVALID_FUNCTION
#define ERROR_INVALID_FUNCTION 1
#endif
#ifndef ERROR_DEV_NOT_EXIST
#define ERROR_DEV_NOT_EXIST 55
#endif
#ifndef ERROR_INVALID_PARAMETER
#define ERROR_INVALID_PARAMETER 87
#endif
#ifndef ERROR_INSUFFICIENT_BUFFER
#define ERROR_INSUFFICIENT_BUFFER 122
#endif
#ifndef ERROR_NOT_SUPPORTED
#define ERROR_NOT_SUPPORTED 50
#endif
#ifndef ERROR_DEVICE_NOT_READY
#define ERROR_DEVICE_NOT_READY 21
#endif
#ifndef VIDEO_MEMORY_SPACE_MEMORY
#define VIDEO_MEMORY_SPACE_MEMORY 0x00
#endif
#ifndef VIDEO_MEMORY_SPACE_USER_MODE
#define VIDEO_MEMORY_SPACE_USER_MODE 0x02
#endif
#ifndef VIDEO_MEMORY_SPACE_P6CACHE
#define VIDEO_MEMORY_SPACE_P6CACHE 0x08
#endif

#define VIDEO_ENUM_MORE_DEVICES    234  /* ERROR_MORE_DATA (0xEA) */
#define VIDEO_ENUM_NO_MORE_DEVICES 259  /* ERROR_NO_MORE_ITEMS (0x103) */
#define VIDEO_ENUM_INVALID_DEVICE  123  /* ERROR_INVALID_NAME */

typedef enum _INTERFACE_TYPE {
    InterfaceTypeUndefined = -1,
    Internal,
    Isa,
    Eisa,
    MicroChannel,
    TurboChannel,
    PCIBus,
    VMEBus,
    NuBus,
    PCMCIABus,
    CBus,
    MPIBus,
    MPSABus,
    ProcessorInternal,
    InternalPowerBus,
    PNPISABus,
    PNPBus,
    MaximumInterfaceType
} INTERFACE_TYPE, *PINTERFACE_TYPE;

typedef enum _VIDEO_DEBUG_LEVEL {
    Error = 0,
    Warn,
    Trace,
    Info
} VIDEO_DEBUG_LEVEL, *PVIDEO_DEBUG_LEVEL;

typedef struct _VIDEO_ACCESS_RANGE {
    PHYSICAL_ADDRESS RangeStart;
    ULONG RangeLength;
    UCHAR RangeInIoSpace;
    UCHAR RangeVisible;
    UCHAR RangeShareable;
    UCHAR RangePassiveDecode;
} VIDEO_ACCESS_RANGE, *PVIDEO_ACCESS_RANGE;

typedef struct _VIDEO_PORT_CONFIG_INFO {
    ULONG Length;
    ULONG SystemIoBusNumber;
    INTERFACE_TYPE AdapterInterfaceType;
    ULONG BusInterruptLevel;
    ULONG BusInterruptVector;
    ULONG InterruptMode;
    ULONG NumEmulatorAccessEntries;
    PVOID EmulatorAccessEntries;
    ULONG_PTR EmulatorAccessEntriesContext;
    PHYSICAL_ADDRESS VdmPhysicalVideoMemoryAddress;
    ULONG VdmPhysicalVideoMemoryLength;
    ULONG HardwareStateSize;
    ULONG DmaChannel;
    ULONG DmaPort;
    UCHAR DmaShareable;
    UCHAR InterruptShareable;
    BOOLEAN Master;
    ULONG DmaWidth;
    ULONG DmaSpeed;
    BOOLEAN bMapBuffers;
    BOOLEAN NeedPhysicalAddresses;
    BOOLEAN DemandMode;
    ULONG MaximumTransferLength;
    ULONG NumberOfPhysicalBreaks;
    BOOLEAN ScatterGather;
    ULONG MaximumScatterGatherChunkSize;
    PVOID VideoPortGetProcAddress;
    PWSTR DriverRegistryPath;
    ULONGLONG SystemMemorySize;
} VIDEO_PORT_CONFIG_INFO, *PVIDEO_PORT_CONFIG_INFO;

typedef struct _VIDEO_CHILD_ENUM_INFO {
    ULONG Size;
    ULONG ChildDescriptorSize;
    ULONG ChildIndex;
    ULONG ACPIHwId;
    PVOID ChildHwDeviceExtension;
} VIDEO_CHILD_ENUM_INFO, *PVIDEO_CHILD_ENUM_INFO;

typedef enum _VIDEO_CHILD_TYPE {
    Monitor = 1,
    NonPrimaryChip,
    VideoChip,
    Other
} VIDEO_CHILD_TYPE, *PVIDEO_CHILD_TYPE;

typedef enum _VIDEO_POWER_STATE {
    VideoPowerUnspecified = 0,
    VideoPowerOn = 1,
    VideoPowerStandBy,
    VideoPowerSuspend,
    VideoPowerOff,
    VideoPowerHibernate,
    VideoPowerShutdown,
    VideoPowerMaximum
} VIDEO_POWER_STATE, *PVIDEO_POWER_STATE;

typedef struct _VIDEO_POWER_MANAGEMENT {
    ULONG Length;
    ULONG DPMSVersion;
    ULONG PowerState;
} VIDEO_POWER_MANAGEMENT, *PVIDEO_POWER_MANAGEMENT;

#ifndef NTAPI
#define NTAPI __stdcall
#endif
#ifndef VPAPI
#define VPAPI NTAPI
#endif

typedef VP_STATUS (NTAPI *PVIDEO_HW_FIND_ADAPTER)(
    PVOID HwDeviceExtension,
    PVOID HwContext,
    PWSTR ArgumentString,
    PVIDEO_PORT_CONFIG_INFO ConfigInfo,
    PUCHAR Again
);

typedef BOOLEAN (NTAPI *PVIDEO_HW_INITIALIZE)(PVOID HwDeviceExtension);
typedef BOOLEAN (NTAPI *PVIDEO_HW_INTERRUPT)(PVOID HwDeviceExtension);

typedef struct _STATUS_BLOCK {
    VP_STATUS Status;
    ULONG_PTR Information;
} STATUS_BLOCK, *PSTATUS_BLOCK;

typedef struct _VIDEO_REQUEST_PACKET {
    ULONG IoControlCode;
    PSTATUS_BLOCK StatusBlock;
    PVOID InputBuffer;
    ULONG InputBufferLength;
    PVOID OutputBuffer;
    ULONG OutputBufferLength;
} VIDEO_REQUEST_PACKET, *PVIDEO_REQUEST_PACKET;

typedef BOOLEAN (NTAPI *PVIDEO_HW_START_IO)(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
);

typedef BOOLEAN (NTAPI *PVIDEO_HW_RESET_HW)(
    PVOID HwDeviceExtension,
    ULONG Columns,
    ULONG Rows
);

typedef VP_STATUS (NTAPI *PVIDEO_HW_SET_POWER_STATE)(
    PVOID HwDeviceExtension,
    ULONG HwId,
    PVIDEO_POWER_MANAGEMENT VideoPowerControl
);

typedef VP_STATUS (NTAPI *PVIDEO_HW_GET_POWER_STATE)(
    PVOID HwDeviceExtension,
    ULONG HwId,
    PVIDEO_POWER_MANAGEMENT VideoPowerControl
);

typedef VP_STATUS (NTAPI *PVIDEO_HW_GET_CHILD_DESCRIPTOR)(
    PVOID HwDeviceExtension,
    PVIDEO_CHILD_ENUM_INFO ChildEnumInfo,
    PVIDEO_CHILD_TYPE VideoChildType,
    PUCHAR pChildDescriptor,
    PULONG UId,
    PULONG pUnused
);

typedef VOID (NTAPI *PMINIPORT_DPC_ROUTINE)(PVOID HwDeviceExtension,
                                            PVOID Context);

/*
 * Standard 64-bit VIDEO_HW_INITIALIZATION_DATA (144 bytes = 0x90)
 */
typedef struct _VIDEO_HW_INITIALIZATION_DATA {
    ULONG HwInitDataSize;
    INTERFACE_TYPE AdapterInterfaceType;
    PVIDEO_HW_FIND_ADAPTER HwFindAdapter;
    PVIDEO_HW_INITIALIZE HwInitialize;
    PVIDEO_HW_INTERRUPT HwInterrupt;
    PVIDEO_HW_START_IO HwStartIO;
    ULONG HwDeviceExtensionSize;
    ULONG StartingDeviceNumber;
    PVIDEO_HW_RESET_HW HwResetHw;
    PVOID HwTimer;
    PVOID HwStartDma;
    PVIDEO_HW_SET_POWER_STATE HwSetPowerState;
    PVIDEO_HW_GET_POWER_STATE HwGetPowerState;
    PVIDEO_HW_GET_CHILD_DESCRIPTOR HwGetVideoChildDescriptor;
    PVOID HwQueryInterface;
    ULONG HwChildDeviceExtensionSize;
    PVIDEO_ACCESS_RANGE HwLegacyResourceList;
    ULONG HwLegacyResourceCount;
    PVOID HwGetLegacyResources;
    BOOLEAN AllowEarlyEnumeration;
    ULONG Reserved;
} VIDEO_HW_INITIALIZATION_DATA, *PVIDEO_HW_INITIALIZATION_DATA;

typedef struct _VIDEO_NUM_MODES {
    ULONG NumModes;
    ULONG ModeInformationLength;
} VIDEO_NUM_MODES, *PVIDEO_NUM_MODES;

typedef struct _VIDEO_MODE_INFORMATION {
    ULONG Length;
    ULONG ModeIndex;
    ULONG VisScreenWidth;
    ULONG VisScreenHeight;
    ULONG ScreenStride;
    ULONG NumberOfPlanes;
    ULONG BitsPerPlane;
    ULONG Frequency;
    ULONG XMillimeter;
    ULONG YMillimeter;
    ULONG NumberRedBits;
    ULONG NumberGreenBits;
    ULONG NumberBlueBits;
    ULONG RedMask;
    ULONG GreenMask;
    ULONG BlueMask;
    ULONG AttributeFlags;
    ULONG VideoMemoryBitmapWidth;
    ULONG VideoMemoryBitmapHeight;
    ULONG DriverSpecificAttributeFlags;
} VIDEO_MODE_INFORMATION, *PVIDEO_MODE_INFORMATION;

#define VIDEO_MODE_COLOR    0x0001
#define VIDEO_MODE_GRAPHICS 0x0002
#define VIDEO_MODE_PALETTE_DRIVEN 0x0004
#define VIDEO_MODE_MANAGED_PALETTE 0x0008

typedef struct _VIDEO_MODE {
    ULONG RequestedMode;
} VIDEO_MODE, *PVIDEO_MODE;

typedef struct _VIDEO_MEMORY {
    PVOID RequestedVirtualAddress;
} VIDEO_MEMORY, *PVIDEO_MEMORY;

typedef struct _VIDEO_MEMORY_INFORMATION {
    PVOID VideoRamBase;
    ULONG VideoRamLength;
    PVOID FrameBufferBase;
    ULONG FrameBufferLength;
} VIDEO_MEMORY_INFORMATION, *PVIDEO_MEMORY_INFORMATION;

typedef struct _VIDEO_SHARE_MEMORY {
    PVOID RequestedVirtualAddress;
    ULONG RequestedLength;
    PVOID VirtualAddress;
    ULONG SharedViewOffset;
    ULONG SharedViewSize;
} VIDEO_SHARE_MEMORY, *PVIDEO_SHARE_MEMORY;

#define IOCTL_VIDEO_QUERY_AVAIL_MODES     CTL_CODE(FILE_DEVICE_VIDEO, 0x100, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x00230400 */
#define IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES CTL_CODE(FILE_DEVICE_VIDEO, 0x101, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x00230404 */
#define IOCTL_VIDEO_QUERY_CURRENT_MODE   CTL_CODE(FILE_DEVICE_VIDEO, 0x102, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x00230408 */
#define IOCTL_VIDEO_SET_CURRENT_MODE     CTL_CODE(FILE_DEVICE_VIDEO, 0x103, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x0023040C */
#define IOCTL_VIDEO_RESET_DEVICE         CTL_CODE(FILE_DEVICE_VIDEO, 0x104, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x00230410 */
#define IOCTL_VIDEO_SET_COLOR_REGISTERS  CTL_CODE(FILE_DEVICE_VIDEO, 0x107, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x0023041C */
#define IOCTL_VIDEO_MAP_VIDEO_MEMORY     CTL_CODE(FILE_DEVICE_VIDEO, 0x116, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x00230458 */
#define IOCTL_VIDEO_UNMAP_VIDEO_MEMORY   CTL_CODE(FILE_DEVICE_VIDEO, 0x117, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x0023045C */
#define IOCTL_VIDEO_SWITCH_DUALVIEW      CTL_CODE(FILE_DEVICE_VIDEO, 0x123, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x0023048C */

#define VIDEO_DUALVIEW_REMOVABLE 0x00000001UL

/* Custom Miniport Hardware Acceleration IOCTLs */
#define IOCTL_NVX_ACCEL_COPY             CTL_CODE(FILE_DEVICE_VIDEO, 0x200, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_ACCEL_FILL             CTL_CODE(FILE_DEVICE_VIDEO, 0x201, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_ACCEL_UPLOAD           CTL_CODE(FILE_DEVICE_VIDEO, 0x202, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_SCANOUT_GPU_VA         CTL_CODE(FILE_DEVICE_VIDEO, 0x203, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_DIAGNOSTIC_TRACE       CTL_CODE(FILE_DEVICE_VIDEO, 0x204, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_SCANOUT_READBACK       CTL_CODE(FILE_DEVICE_VIDEO, 0x21C, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_SCANOUT_UPLOAD         CTL_CODE(FILE_DEVICE_VIDEO, 0x21D, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_SCANOUT_UPLOAD_SPANS   CTL_CODE(FILE_DEVICE_VIDEO, 0x240, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* WDDM: flip a head to a surface at an offset inside an RM video-memory object (NVX_WDDM_FLIP). */
#define IOCTL_NVX_WDDM_SEGMENT           CTL_CODE(FILE_DEVICE_VIDEO, 0x230, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* WDDM: copy-engine 2D copy inside the video-memory segment (In: NVX_WDDM_SEGCOPY). */
#define IOCTL_NVX_WDDM_SEGCOPY           CTL_CODE(FILE_DEVICE_VIDEO, 0x232, METHOD_BUFFERED, FILE_ANY_ACCESS) /* 0x002308C8 */
#define IOCTL_NVX_WDDM_PRESENT           CTL_CODE(FILE_DEVICE_VIDEO, 0x231, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_WDDM_FLIP              CTL_CODE(FILE_DEVICE_VIDEO, 0x21E, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_DIAGNOSTIC_STATE       CTL_CODE(FILE_DEVICE_VIDEO, 0x205, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_GET_LOG                CTL_CODE(FILE_DEVICE_VIDEO, 0x206, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_QUERY_CAPS          CTL_CODE(FILE_DEVICE_VIDEO, 0x207, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_ALLOC_BUFFER        CTL_CODE(FILE_DEVICE_VIDEO, 0x208, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_SUBMIT              CTL_CODE(FILE_DEVICE_VIDEO, 0x209, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_WAIT_FENCE          CTL_CODE(FILE_DEVICE_VIDEO, 0x20A, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_FREE_BUFFER          CTL_CODE(FILE_DEVICE_VIDEO, 0x20B, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_UPLOAD_BUFFER        CTL_CODE(FILE_DEVICE_VIDEO, 0x20C, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_READBACK_BUFFER      CTL_CODE(FILE_DEVICE_VIDEO, 0x20D, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_NVC0_CLEAR           CTL_CODE(FILE_DEVICE_VIDEO, 0x20E, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_DOWNLOAD_BUFFER      CTL_CODE(FILE_DEVICE_VIDEO, 0x20F, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_VALIDATE_BATCH       CTL_CODE(FILE_DEVICE_VIDEO, 0x210, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_NVC0_NATIVE_CLEAR    CTL_CODE(FILE_DEVICE_VIDEO, 0x211, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_CLIENT_OPEN          CTL_CODE(FILE_DEVICE_VIDEO, 0x212, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_CLIENT_CLOSE         CTL_CODE(FILE_DEVICE_VIDEO, 0x213, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_CHANNEL_LEASE        CTL_CODE(FILE_DEVICE_VIDEO, 0x214, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_SUBMIT_BATCH         CTL_CODE(FILE_DEVICE_VIDEO, 0x215, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_PRESENT_COPY         CTL_CODE(FILE_DEVICE_VIDEO, 0x216, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_UPLOAD_SPANS         CTL_CODE(FILE_DEVICE_VIDEO, 0x217, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_PRESENT_BATCH        CTL_CODE(FILE_DEVICE_VIDEO, 0x218, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_MAP_BUFFER           CTL_CODE(FILE_DEVICE_VIDEO, 0x219, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_OPEN   CTL_CODE(FILE_DEVICE_VIDEO, 0x250, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_CLOSE  CTL_CODE(FILE_DEVICE_VIDEO, 0x251, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_REGISTER CTL_CODE(FILE_DEVICE_VIDEO, 0x252, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_SUBMIT CTL_CODE(FILE_DEVICE_VIDEO, 0x253, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_ACK    CTL_CODE(FILE_DEVICE_VIDEO, 0x254, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* NVK-style raw GPFIFO submit / fence wait (NVX_3D_FEATURE_NVK_EXEC). */
#define IOCTL_NVX_3D_NVK_EXEC             CTL_CODE(FILE_DEVICE_VIDEO, 0x260, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_NVK_WAIT             CTL_CODE(FILE_DEVICE_VIDEO, 0x261, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_IMPORT_RM           CTL_CODE(FILE_DEVICE_VIDEO, 0x262, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_SHARED_COPY         CTL_CODE(FILE_DEVICE_VIDEO, 0x263, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_ACCEL_FILL_RECT         CTL_CODE(FILE_DEVICE_VIDEO, 0x21A, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* Several screen-space solid fills with one color in a single request. */
#define IOCTL_NVX_ACCEL_FILL_RECTS        CTL_CODE(FILE_DEVICE_VIDEO, 0x21F, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define NVX_ACCEL_FILL_RECTS_MAX          64U
#define IOCTL_NVX_OPENRM_RMAPI             CTL_CODE(FILE_DEVICE_VIDEO, NVX_OPENRM_RMAPI_IOCTL_FUNCTION, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define NVX_UPLOAD_KIND_COPYBITS         1UL
#define NVX_UPLOAD_KIND_BITBLT           2UL
#define NVX_UPLOAD_KIND_TEXTOUT          3UL

typedef struct _NVX_ACCEL_COPY_PARAMS {
    ULONG64 DstGpuVa;
    ULONG64 SrcGpuVa;
    ULONG   BytesPerLine;
    ULONG   SrcPitch;
    ULONG   DstPitch;
    ULONG   LineCount;
} NVX_ACCEL_COPY_PARAMS, *PNVX_ACCEL_COPY_PARAMS;

typedef struct _NVX_ACCEL_FILL_PARAMS {
    ULONG64 DstGpuVa;
    ULONG   Color;
    ULONG   Bytes;
} NVX_ACCEL_FILL_PARAMS, *PNVX_ACCEL_FILL_PARAMS;

/* Screen-space solid fill. The miniport validates the scanout base, pitch,
 * row span and height, then reuses the existing NVC0 fill submission path. */
typedef struct _NVX_ACCEL_FILL_RECT_PARAMS {
    ULONG64 DstGpuVa;
    ULONG   Color;
    ULONG   Pitch;
    ULONG   BytesPerLine;
    ULONG   LineCount;
} NVX_ACCEL_FILL_RECT_PARAMS, *PNVX_ACCEL_FILL_RECT_PARAMS;

typedef struct _NVX_ACCEL_FILL_RECTS_PARAMS {
    ULONG64 BaseGpuVa;   /* GPU VA of the scanout origin */
    ULONG   Color;
    ULONG   Pitch;       /* must equal the mode stride */
    ULONG   Count;       /* 1..NVX_ACCEL_FILL_RECTS_MAX */
    ULONG   Reserved;
    LONG    Rects[1][4]; /* left, top, right, bottom (32bpp pixels) */
} NVX_ACCEL_FILL_RECTS_PARAMS, *PNVX_ACCEL_FILL_RECTS_PARAMS;

typedef struct _NVX_ACCEL_UPLOAD_PARAMS {
    ULONG64 DstGpuVa;
    ULONG   Bytes;
    ULONG   Reserved;
    UCHAR   Data[1];
} NVX_ACCEL_UPLOAD_PARAMS, *PNVX_ACCEL_UPLOAD_PARAMS;

typedef struct _NVX_DIAGNOSTIC_STATE {
    ULONG Flags;
    ULONG NumModes;
    ULONG CurrentModeIndex;
    ULONG MonitorCount;
    ULONG64 GspVramGpuVa;
} NVX_DIAGNOSTIC_STATE, *PNVX_DIAGNOSTIC_STATE;

typedef enum _BUS_DATA_TYPE {
    ConfigurationSpaceUndefined = -1,
    Cmos,
    EisaConfiguration,
    Pos,
    CbusConfiguration,
    PCIConfiguration,
    VMEConfiguration,
    NuBusConfiguration,
    PCMCIAConfiguration,
    MPIConfiguration,
    MPSAConfiguration,
    PNPISAConfiguration,
    SgiInternalConfiguration,
    MaximumBusDataType
} BUS_DATA_TYPE, *PBUS_DATA_TYPE;

typedef struct _PCI_COMMON_CONFIG {
    USHORT VendorID;
    USHORT DeviceID;
    USHORT Command;
    USHORT Status;
    UCHAR RevisionID;
    UCHAR ProgIf;
    UCHAR SubClass;
    UCHAR BaseClass;
    UCHAR CacheLineSize;
    UCHAR LatencyTimer;
    UCHAR HeaderType;
    UCHAR BIST;
    ULONG BaseAddresses[6];
    ULONG CIS;
    USHORT SubVendorID;
    USHORT SubSystemID;
    ULONG ROMBaseAddress;
    UCHAR CapabilitiesPtr;
    UCHAR Reserved1[3];
    ULONG Reserved2;
    UCHAR InterruptLine;
    UCHAR InterruptPin;
    UCHAR MinimumGrant;
    UCHAR MaximumLatency;
} PCI_COMMON_CONFIG, *PPCI_COMMON_CONFIG;

/* VideoPort API function prototypes */
ULONG VPAPI VideoPortInitialize(
    PVOID Context1,
    PVOID Context2,
    PVIDEO_HW_INITIALIZATION_DATA HwInitializationData,
    PVOID HwContext
);

ULONG nvx_openrm_dispatch_rmapi(const void *input, ULONG inputBytes,
                                void *output, ULONG outputBytes);

VOID VPAPI VideoPortZeroMemory(PVOID Destination, ULONG Length);
VOID VPAPI VideoPortMoveMemory(PVOID Destination, PVOID Source, ULONG Length);

PVOID VPAPI VideoPortGetDeviceBase(
    PVOID HwDeviceExtension,
    PHYSICAL_ADDRESS IoAddress,
    ULONG NumberOfBytes,
    UCHAR InIoSpace
);

VOID VPAPI VideoPortFreeDeviceBase(
    PVOID HwDeviceExtension,
    PVOID MappedAddress
);

typedef struct _VP_DEVICE_DESCRIPTION {
    BOOLEAN ScatterGather;
    BOOLEAN Dma32BitAddresses;
    BOOLEAN Dma64BitAddresses;
    ULONG MaximumLength;
} VP_DEVICE_DESCRIPTION, *PVP_DEVICE_DESCRIPTION;


PVOID VPAPI VideoPortGetDmaAdapter(
    PVOID HwDeviceExtension,
    PVP_DEVICE_DESCRIPTION DeviceDescription
);

VOID VPAPI VideoPortPutDmaAdapter(
    PVOID HwDeviceExtension,
    PVOID DmaAdapter
);

PVOID VPAPI VideoPortAllocateCommonBuffer(
    PVOID HwDeviceExtension,
    PVOID DmaAdapter,
    ULONG DesiredLength,
    PPHYSICAL_ADDRESS LogicalAddress,
    BOOLEAN CacheEnabled,
    PVOID Reserved
);

VOID VPAPI VideoPortFreeCommonBuffer(
    PVOID HwDeviceExtension,
    ULONG Length,
    PVOID VirtualAddress,
    PHYSICAL_ADDRESS LogicalAddress,
    BOOLEAN CacheEnabled
);

VOID VPAPI VideoPortStallExecution(
    ULONG Microseconds
);

ULONG VPAPI VideoPortReadRegisterUlong(
    PULONG Register
);

VOID VPAPI VideoPortWriteRegisterUlong(
    PULONG Register,
    ULONG Value
);

UCHAR VPAPI VideoPortReadRegisterUchar(
    PUCHAR Register
);

VOID VPAPI VideoPortWriteRegisterUchar(
    PUCHAR Register,
    UCHAR Value
);

VP_STATUS VPAPI VideoPortMapMemory(
    PVOID HwDeviceExtension,
    PHYSICAL_ADDRESS PhysicalAddress,
    PULONG Length,
    PULONG InIoSpace,
    PVOID *VirtualAddress
);

VP_STATUS VPAPI VideoPortUnmapMemory(
    PVOID HwDeviceExtension,
    PVOID VirtualAddress,
    HANDLE ProcessHandle
);

ULONG VPAPI VideoPortGetBusData(
    PVOID HwDeviceExtension,
    BUS_DATA_TYPE BusDataType,
    ULONG SlotNumber,
    PVOID Buffer,
    ULONG Offset,
    ULONG Length
);

ULONG VPAPI VideoPortSetBusData(
    PVOID HwDeviceExtension,
    BUS_DATA_TYPE BusDataType,
    ULONG SlotNumber,
    PVOID Buffer,
    ULONG Offset,
    ULONG Length
);

BOOLEAN VPAPI VideoPortQueueDpc(PVOID HwDeviceExtension,
                                PMINIPORT_DPC_ROUTINE CallbackRoutine,
                                PVOID Context);

VP_STATUS VPAPI VideoPortGetAccessRanges(
    PVOID HwDeviceExtension,
    ULONG NumRequestedResources,
    PVOID RequestedResources,
    ULONG NumAccessRanges,
    PVIDEO_ACCESS_RANGE AccessRanges,
    PVOID VendorId,
    PVOID DeviceId,
    PULONG Slot
);

VP_STATUS VPAPI VideoPortVerifyAccessRanges(
    PVOID HwDeviceExtension,
    ULONG NumAccessRanges,
    PVIDEO_ACCESS_RANGE AccessRanges
);

VOID VideoPortDebugPrint(
    VIDEO_DEBUG_LEVEL DebugPrintLevel,
    PCSTR DebugMessage,
    ...
);

#if defined(NVX_NT31)
/* NT 3.1 has no VideoPortDebugPrint export; serial diagnostics remain active. */
VOID NTAPI NvxNt31DebugPrint(VIDEO_DEBUG_LEVEL DebugPrintLevel,
                             PCSTR DebugMessage, ...);
#define VideoPortDebugPrint NvxNt31DebugPrint
#endif

typedef struct _VIDEO_X86_BIOS_ARGUMENTS {
    ULONG Eax;
    ULONG Ebx;
    ULONG Ecx;
    ULONG Edx;
    ULONG Esi;
    ULONG Edi;
    ULONG Ebp;
} VIDEO_X86_BIOS_ARGUMENTS, *PVIDEO_X86_BIOS_ARGUMENTS;

VP_STATUS VPAPI VideoPortInt10(
    PVOID HwDeviceExtension,
    PVIDEO_X86_BIOS_ARGUMENTS BiosArguments
);

VP_STATUS VPAPI VideoPortCreateSecondaryDisplay(
    PVOID HwDeviceExtension,
    PVOID *SecondaryDeviceExtension,
    ULONG ulFlag
);
VP_STATUS VPAPI VideoPortEnumerateChildren(PVOID HwDeviceExtension, PVOID Reserved);
