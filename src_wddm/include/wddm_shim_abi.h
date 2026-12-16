#ifndef NVX_WDDM_SHIM_ABI_H
#define NVX_WDDM_SHIM_ABI_H

#include <stdint.h>
#include <stddef.h>

typedef int32_t NTSTATUS;

#ifndef STATUS_SUCCESS
#define STATUS_SUCCESS ((NTSTATUS)0x00000000L)
#endif

#ifndef STATUS_NOT_IMPLEMENTED
#define STATUS_NOT_IMPLEMENTED ((NTSTATUS)0xC0000002L)
#endif

#ifndef STATUS_INVALID_PARAMETER
#define STATUS_INVALID_PARAMETER ((NTSTATUS)0xC000000DL)
#endif

#define DXGK_INTERFACE_VERSION_VISTA 0x1052

typedef void *HANDLE;
typedef uint32_t D3DDDI_VIDEO_PRESENT_SOURCE_ID;
typedef uint32_t D3DDDI_VIDEO_PRESENT_TARGET_ID;

typedef struct _DXGK_DRIVER_INITIALIZATION_DATA {
    uint32_t Version;
    void *DxgkDdiAddDevice;
    void *DxgkDdiStartDevice;
    void *DxgkDdiStopDevice;
    void *DxgkDdiRemoveDevice;
    void *DxgkDdiDispatchIoRequest;
    void *DxgkDdiInterruptRoutine;
    void *DxgkDdiDpcForIsr;
    void *DxgkDdiQueryChildRelations;
    void *DxgkDdiQueryChildStatus;
    void *DxgkDdiQueryDeviceDescriptor;
    void *DxgkDdiSetPowerState;
    void *DxgkDdiNotifyAcpiEvent;
    void *DxgkDdiResetDevice;
    void *DxgkDdiUnload;
    void *DxgkDdiQueryInterface;
    void *DxgkDdiControlEtwLogging;
    void *DxgkDdiQueryAdapterInfo;
    void *DxgkDdiCreateDevice;
    void *DxgkDdiCreateAllocation;
    void *DxgkDdiDestroyAllocation;
    void *DxgkDdiDescribeAllocation;
    void *DxgkDdiGetStandardAllocationDriverData;
    void *DxgkDdiAcquireSwizzlingRange;
    void *DxgkDdiReleaseSwizzlingRange;
    void *DxgkDdiPatch;
    void *DxgkDdiSubmitCommand;
    void *DxgkDdiPreemptCommand;
    void *DxgkDdiBuildPagingBuffer;
    void *DxgkDdiSetPalette;
    void *DxgkDdiSetPointerPosition;
    void *DxgkDdiSetPointerShape;
    void *DxgkDdiResetFromTimeout;
    void *DxgkDdiRestartFromTimeout;
    void *DxgkDdiEscape;
    void *DxgkDdiCollectDbgInfo;
    void *DxgkDdiQueryCurrentFence;
    void *DxgkDdiIsSupportedVidPn;
    void *DxgkDdiRecommendFunctionalVidPn;
    void *DxgkDdiEnumVidPnCofuncModality;
    void *DxgkDdiSetVidPnSourceAddress;
    void *DxgkDdiSetVidPnSourceVisibility;
    void *DxgkDdiCommitVidPn;
    void *DxgkDdiUpdateActiveVidPnPresentPath;
    void *DxgkDdiRecommendMonitorModes;
    void *DxgkDdiRecommendVidPnTopology;
    void *DxgkDdiGetScanLine;
    void *DxgkDdiStopCapture;
    void *DxgkDdiControlInterrupt;
    void *DxgkDdiCreateOverlay;
    void *DxgkDdiDestroyDevice;
    void *DxgkDdiOpenAllocation;
    void *DxgkDdiCloseAllocation;
    void *DxgkDdiRender;
    void *DxgkDdiPresent;
    void *DxgkDdiUpdateOverlay;
    void *DxgkDdiFlipOverlay;
    void *DxgkDdiDestroyOverlay;
    void *DxgkDdiCreateContext;
    void *DxgkDdiDestroyContext;
    void *DxgkDdiLinkDevice;
    void *DxgkDdiSetDisplayPrivateDriverFormat;
} DXGK_DRIVER_INITIALIZATION_DATA;

/* UMD OpenAdapter interface */
typedef struct _D3DDDIARG_OPENADAPTER {
    HANDLE hAdapter;
    uint32_t Interface;
    uint32_t Version;
    const void *pAdapterCallbacks;
    void *pAdapterFuncs;
    uint32_t DriverVersion;
} D3DDDIARG_OPENADAPTER;

typedef struct _D3DDDI_ADAPTERFUNCS {
    void *pfnGetCaps;
    void *pfnCreateDevice;
    void *pfnCloseAdapter;
} D3DDDI_ADAPTERFUNCS;

typedef struct _D3DDDI_DEVICEFUNCS {
    void *pfnSetRenderState;
    void *pfnUpdateWInfo;
    void *pfnValidateDevice;
    void *pfnSetTextureStageState;
    void *pfnSetTexture;
    void *pfnSetPixelShader;
    void *pfnSetPixelShaderConst;
    void *pfnSetStreamSourceUm;
    void *pfnSetIndices;
    void *pfnSetIndicesUm;
    void *pfnDrawPrimitive;
    void *pfnDrawIndexedPrimitive;
    void *pfnDrawRectPatch;
    void *pfnDrawTriPatch;
    void *pfnDrawPrimitive2;
    void *pfnDrawIndexedPrimitive2;
    void *pfnVolBlt;
    void *pfnBufBlt;
    void *pfnTexBlt;
    void *pfnStateSet;
    void *pfnSetPriority;
    void *pfnClear;
    void *pfnUpdatePalette;
    void *pfnSetPalette;
    void *pfnSetVertexShaderConst;
    void *pfnMultiplyTransform;
    void *pfnSetTransform;
    void *pfnSetViewport;
    void *pfnSetZRange;
    void *pfnSetMaterial;
    void *pfnSetLight;
    void *pfnCreateLight;
    void *pfnDestroyLight;
    void *pfnSetClipPlane;
    void *pfnGetInfo;
    void *pfnLock;
    void *pfnUnlock;
    void *pfnCreateResource;
    void *pfnDestroyResource;
    void *pfnSetDisplayMode;
    void *pfnPresent;
    void *pfnFlush;
    void *pfnCreateVertexShaderFunc;
    void *pfnDeleteVertexShaderFunc;
    void *pfnSetVertexShaderFunc;
    void *pfnCreateVertexShaderDecl;
    void *pfnDeleteVertexShaderDecl;
    void *pfnSetVertexShaderDecl;
    void *pfnSetVertexShaderConstI;
    void *pfnSetVertexShaderConstB;
    void *pfnSetScissorRect;
    void *pfnSetStreamSource;
    void *pfnSetStreamSourceFreq;
    void *pfnSetConvolutionKernelMono;
    void *pfnComposeRects;
    void *pfnBlt;
    void *pfnColorFill;
    void *pfnDepthFill;
    void *pfnCreateQuery;
    void *pfnDestroyQuery;
    void *pfnIssueQuery;
    void *pfnGetQueryData;
    void *pfnSetRenderTarget;
    void *pfnSetDepthStencil;
    void *pfnGenerateMipSubLevels;
    void *pfnSetPixelShaderConstI;
    void *pfnSetPixelShaderConstB;
    void *pfnCreatePixelShader;
    void *pfnDeletePixelShader;
    void *pfnCreateDecodeDevice;
    void *pfnDestroyDecodeDevice;
    void *pfnSetDecodeRenderTarget;
    void *pfnDecodeBeginFrame;
    void *pfnDecodeEndFrame;
    void *pfnDecodeExecute;
    void *pfnDecodeExtensionExecute;
    void *pfnCreateVideoProcessDevice;
    void *pfnDestroyVideoProcessDevice;
    void *pfnVideoProcessBeginFrame;
    void *pfnVideoProcessEndFrame;
    void *pfnSetVideoProcessRenderTarget;
    void *pfnVideoProcessBlt;
    void *pfnCreateExtensionDevice;
    void *pfnDestroyExtensionDevice;
    void *pfnExtensionExecute;
    void *pfnCreateOverlay;
    void *pfnUpdateOverlay;
    void *pfnFlipOverlay;
    void *pfnGetOverlayColorControls;
    void *pfnSetOverlayColorControls;
    void *pfnDestroyOverlay;
    void *pfnDestroyDevice;
    void *pfnQueryResourceResidency;
    void *pfnOpenResource;
    void *pfnGetCaptureAllocationHandle;
    void *pfnCaptureToSysMem;
    void *pfnLockAsync;
    void *pfnUnlockAsync;
    void *pfnRename;
} D3DDDI_DEVICEFUNCS;

typedef struct _D3DDDIARG_CREATEDEVICE {
    HANDLE hDevice;
    uint32_t Interface;
    uint32_t Version;
    const void *pCallbacks;
    void *pCommandBuffer;
    uint32_t CommandBufferSize;
    void *pAllocationList;
    uint32_t AllocationListSize;
    void *pPatchLocationList;
    uint32_t PatchLocationListSize;
    D3DDDI_DEVICEFUNCS *pDeviceFuncs;
    uint32_t Flags;
} D3DDDIARG_CREATEDEVICE;

/* WDDM 1.0 QueryAdapterInfo types */
typedef enum _DXGK_QUERYADAPTERINFOTYPE {
    DXGKQAITYPE_UMDRIVERPRIVATE = 0,
    DXGKQAITYPE_DRIVERCAPS      = 1,
    DXGKQAITYPE_QUERYSEGMENT    = 2
} DXGK_QUERYADAPTERINFOTYPE;

typedef struct _DXGKARG_QUERYADAPTERINFO {
    DXGK_QUERYADAPTERINFOTYPE Type;
    void *pInputData;
    uint32_t InputDataSize;
    void *pOutputData;
    uint32_t OutputDataSize;
} DXGKARG_QUERYADAPTERINFO;

typedef struct _DXGK_DRIVERCAPS {
    uint64_t HighestAcceptableAddress;
    uint32_t MaxAllocationListSlotId;
    uint32_t ApertureSegmentCommitLimit;
    uint32_t MaxPointerWidth;
    uint32_t MaxPointerHeight;
    uint32_t PointerCaps;
    uint32_t InterruptMessageLimit;
    uint32_t NumberOfSwizzlingRanges;
    uint32_t MaxOverlays;
    uint32_t GammarampCaps;
    uint32_t PresentationCaps;
    uint32_t MaxQueuedFlipOnVSync;
    uint32_t FlipCaps;
    uint32_t SchedulingCaps;
    uint32_t MemoryManagementCaps;
    uint32_t GpuEngineTopology;
    uint32_t WDDMVersion;
} DXGK_DRIVERCAPS;

typedef struct _DXGK_SEGMENTDESCRIPTOR {
    uint64_t BaseAddress;
    uint64_t CpuTranslatedAddress;
    size_t Size;
    uint32_t NbOfBanks;
    size_t *pBankRangeTable;
    size_t CommitLimit;
    uint32_t Flags;
} DXGK_SEGMENTDESCRIPTOR;

typedef struct _DXGK_QUERYSEGMENTOUT {
    uint32_t NbSegment;
    DXGK_SEGMENTDESCRIPTOR *pSegmentDescriptor;
    uint32_t PagingBufferSegmentId;
    uint32_t PagingBufferSize;
    uint32_t PagingBufferPrivateDataSize;
} DXGK_QUERYSEGMENTOUT;

typedef struct _DXGK_CHILD_DESCRIPTOR {
    uint32_t ChildDeviceType;
    struct {
        union {
            struct {
                uint32_t InterfaceTechnology;
                uint32_t MonitorOrientationAwareness;
                uint8_t SupportsSdtvModes;
            } VideoOutput;
            uint32_t Raw[3];
        } Type;
        uint32_t HpdAwareness;
    } ChildCapabilities;
    uint32_t AcpiUid;
    uint32_t ChildUid;
} DXGK_CHILD_DESCRIPTOR;

typedef struct _DXGK_CHILD_STATUS {
    uint32_t Type;
    uint32_t ChildUid;
    union {
        struct {
            uint8_t Connected;
        } HotPlug;
        struct {
            uint8_t MiracastConnected;
        } Miracast;
    };
} DXGK_CHILD_STATUS;

typedef struct _DXGKARG_ISSUPPORTEDVIDPN {
    void *hDesiredVidPn;
    uint8_t IsVidPnSupported;
} DXGKARG_ISSUPPORTEDVIDPN;

/* UMD runtime callbacks (from d3d9.dll) */
typedef struct _D3DDDI_DEVICECALLBACKS {
    void *pfnAllocateCb;
    void *pfnDeallocateCb;
    void *pfnSetPriorityCb;
    void *pfnQueryResidencyCb;
    void *pfnSetDisplayModeCb;
    void *pfnPresentCb;
    void *pfnRenderCb;
    void *pfnLockCb;
    void *pfnUnlockCb;
    void *pfnEscapeCb;
    void *pfnCreateSynchronizationObjectCb;
    void *pfnDestroySynchronizationObjectCb;
    void *pfnWaitForSynchronizationObjectCb;
    void *pfnSignalSynchronizationObjectCb;
    void *pfnSetRenderTargetCb;
    void *pfnCreateContextCb;
    void *pfnDestroyContextCb;
    void *pfnSetContextCb;
} D3DDDI_DEVICECALLBACKS;

#endif /* NVX_WDDM_SHIM_ABI_H */
