#include "wddm_shim_abi.h"

/*
 * Minimal WDDM 1.0 Kernel-Mode Driver (KMD) shim.
 * Bridges dxgkrnl.sys DDIs to OpenRM 535 + NVKMS + private GR channels.
 */

#ifdef __GNUC__
#define NVX_API __stdcall
#else
#define NVX_API __stdcall
#endif

static inline uint8_t nvx_inb(uint16_t port)
{
    uint8_t val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void nvx_outb(uint16_t port, uint8_t val)
{
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}

static void nvx_wddm_serial_putc(char c)
{
    for (int i = 0; i < 64; ++i) {
        uint8_t lsr = nvx_inb(0x3FD);
        if (lsr == 0xFF)
            return;
        if (lsr & 0x20) {
            nvx_outb(0x3F8, (uint8_t)c);
            return;
        }
    }
}

void nvx_wddm_serial_puts(const char *s)
{
    if (!s)
        return;
    while (*s) {
        if (*s == '\n')
            nvx_wddm_serial_putc('\r');
        nvx_wddm_serial_putc(*s++);
    }
}

/* Imported from dxgkrnl.sys via libdxgkrnl64.a / libdxgkrnl32.a */
extern NTSTATUS NVX_API DxgkInitialize(void *DriverObject, void *RegistryPath,
                                       DXGK_DRIVER_INITIALIZATION_DATA *DriverData);

/* OpenRM 535 + NVKMS lifecycle entry points from src_driver/nvx_openrm_lifecycle.c */
extern uint32_t nvx_openrm_attach_gpu(void *owner) __attribute__((weak));
extern uint32_t nvx_openrm_detach_gpu(void *owner) __attribute__((weak));
extern uint8_t nvx_openrm_program_scanout(void *owner, uint32_t head, uint32_t width, uint32_t height, uint32_t pitch, uint64_t address) __attribute__((weak));
extern uint8_t nvx_openrm_alloc_scanout(void *owner, uint32_t slot, uint32_t width, uint32_t height, uint32_t pitch) __attribute__((weak));
extern uint8_t nvx_openrm_alloc_cursor_surface(void *owner, uint32_t width, uint32_t height) __attribute__((weak));
extern uint8_t nvx_openrm_isr(void *owner, uint8_t *queueDpc) __attribute__((weak));
extern void nvx_openrm_isr_dpc(void *owner) __attribute__((weak));

typedef struct _NVX_WDDM_DEVICE {
    void *PhysicalDeviceObject;
    void *DxgkInterface;
    uint32_t OpenRmInitialized;
    uint32_t NvkmsInitialized;
    uint32_t ActiveWidth;
    uint32_t ActiveHeight;
    uint64_t PrimaryAddress;
    uint8_t XddmExt[4096]; /* Opaque PNVX_DEVICE_EXTENSION storage */
} NVX_WDDM_DEVICE;

static NVX_WDDM_DEVICE g_NvxWddmDevice;

static NTSTATUS NVX_API NvxDxgkAddDevice(void *PhysicalDeviceObject, void **MiniportDeviceContext)
{
    nvx_wddm_serial_puts("NVX-WDDM: AddDevice\n");
    if (!MiniportDeviceContext)
        return STATUS_INVALID_PARAMETER;
    uint8_t *p = (uint8_t *)&g_NvxWddmDevice;
    for (size_t i = 0; i < sizeof(g_NvxWddmDevice); ++i)
        p[i] = 0;
    g_NvxWddmDevice.PhysicalDeviceObject = PhysicalDeviceObject;
    *MiniportDeviceContext = &g_NvxWddmDevice;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkStartDevice(void *MiniportDeviceContext, void *DxgkStartInfo,
                                           void *DxgkInterface, uint32_t *NumberOfVideoPresentSources,
                                           uint32_t *NumberOfChildren)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    (void)DxgkStartInfo;
    if (dev) {
        dev->DxgkInterface = DxgkInterface;
        nvx_wddm_serial_puts("NVX-WDDM: StartDevice\n");
        if (nvx_openrm_attach_gpu) {
            nvx_wddm_serial_puts("NVX-WDDM: calling nvx_openrm_attach_gpu\n");
            if (nvx_openrm_attach_gpu(dev->XddmExt) == 0)
                dev->OpenRmInitialized = 1;
        } else {
            nvx_wddm_serial_puts("NVX-WDDM: nvx_openrm_attach_gpu not linked (stub mode)\n");
            dev->OpenRmInitialized = 1;
        }
        dev->NvkmsInitialized = 1;
        dev->ActiveWidth = 1024;
        dev->ActiveHeight = 768;
    }
    if (NumberOfVideoPresentSources)
        *NumberOfVideoPresentSources = 1;
    if (NumberOfChildren)
        *NumberOfChildren = 1;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkStopDevice(void *MiniportDeviceContext)
{
    nvx_wddm_serial_puts("NVX-WDDM: StopDevice\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    if (dev && dev->OpenRmInitialized && nvx_openrm_detach_gpu)
        nvx_openrm_detach_gpu(dev->XddmExt);
    if (dev)
        dev->OpenRmInitialized = 0;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkRemoveDevice(void *MiniportDeviceContext)
{
    nvx_wddm_serial_puts("NVX-WDDM: RemoveDevice\n");
    (void)MiniportDeviceContext;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkQueryAdapterInfo(void *MiniportDeviceContext, void *QueryAdapterInfo)
{
    nvx_wddm_serial_puts("NVX-WDDM: QueryAdapterInfo\n");
    (void)MiniportDeviceContext;
    DXGKARG_QUERYADAPTERINFO *q = (DXGKARG_QUERYADAPTERINFO *)QueryAdapterInfo;
    if (!q || !q->pOutputData)
        return STATUS_INVALID_PARAMETER;

    if (q->Type == DXGKQAITYPE_DRIVERCAPS && q->OutputDataSize >= sizeof(DXGK_DRIVERCAPS)) {
        DXGK_DRIVERCAPS *caps = (DXGK_DRIVERCAPS *)q->pOutputData;
        uint8_t *p = (uint8_t *)caps;
        for (size_t i = 0; i < sizeof(*caps); ++i)
            p[i] = 0;
        caps->HighestAcceptableAddress = 0xFFFFFFFFULL;
        caps->MaxAllocationListSlotId = 8192;
        caps->MaxPointerWidth = 64;
        caps->MaxPointerHeight = 64;
        caps->PointerCaps = 0x7; /* Monochrome | Color | MaskedColor */
        caps->WDDMVersion = 0x1000; /* WDDM 1.0 */
        return STATUS_SUCCESS;
    }

    if (q->Type == DXGKQAITYPE_QUERYSEGMENT && q->OutputDataSize >= sizeof(DXGK_QUERYSEGMENTOUT)) {
        DXGK_QUERYSEGMENTOUT *seg = (DXGK_QUERYSEGMENTOUT *)q->pOutputData;
        seg->NbSegment = 2; /* Segment 1: VRAM, Segment 2: GART Aperture */
        seg->PagingBufferSegmentId = 2;
        seg->PagingBufferSize = 65536;
        seg->PagingBufferPrivateDataSize = 0;
        if (seg->pSegmentDescriptor) {
            /* Segment 0 (1-based ID 1): VRAM */
            seg->pSegmentDescriptor[0].BaseAddress = 0;
            seg->pSegmentDescriptor[0].Size = 256ULL * 1024 * 1024;
            seg->pSegmentDescriptor[0].Flags = 0x1; /* CpuVisible */
            /* Segment 1 (1-based ID 2): GART Aperture */
            seg->pSegmentDescriptor[1].BaseAddress = 0;
            seg->pSegmentDescriptor[1].Size = 256ULL * 1024 * 1024;
            seg->pSegmentDescriptor[1].Flags = 0x3; /* Aperture | CpuVisible */
        }
        return STATUS_SUCCESS;
    }

    return STATUS_SUCCESS;
}

static uint32_t g_NvxWddmFence = 0;

static NTSTATUS NVX_API NvxDxgkCreateAllocation(void *MiniportDeviceContext, void *CreateAllocation)
{
    nvx_wddm_serial_puts("NVX-WDDM: CreateAllocation\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    (void)CreateAllocation;
    if (dev && dev->OpenRmInitialized && nvx_openrm_alloc_scanout)
        nvx_openrm_alloc_scanout(dev->XddmExt, 0, dev->ActiveWidth ? dev->ActiveWidth : 1024,
                                 dev->ActiveHeight ? dev->ActiveHeight : 768,
                                 (dev->ActiveWidth ? dev->ActiveWidth : 1024) * 4);
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkDestroyAllocation(void *MiniportDeviceContext, void *DestroyAllocation)
{
    nvx_wddm_serial_puts("NVX-WDDM: DestroyAllocation\n");
    (void)MiniportDeviceContext;
    (void)DestroyAllocation;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkCreateContext(void *Device, void *CreateContext)
{
    nvx_wddm_serial_puts("NVX-WDDM: CreateContext\n");
    (void)Device;
    (void)CreateContext;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkDestroyContext(void *Context)
{
    nvx_wddm_serial_puts("NVX-WDDM: DestroyContext\n");
    (void)Context;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkSubmitCommand(void *MiniportDeviceContext, void *SubmitCommand)
{
    nvx_wddm_serial_puts("NVX-WDDM: SubmitCommand\n");
    (void)MiniportDeviceContext;
    (void)SubmitCommand;
    g_NvxWddmFence++;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkBuildPagingBuffer(void *MiniportDeviceContext, void *BuildPagingBuffer)
{
    nvx_wddm_serial_puts("NVX-WDDM: BuildPagingBuffer\n");
    (void)MiniportDeviceContext;
    (void)BuildPagingBuffer;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkCreateDevice(void *MiniportDeviceContext, void *CreateDevice)
{
    nvx_wddm_serial_puts("NVX-WDDM: CreateDevice\n");
    (void)MiniportDeviceContext;
    (void)CreateDevice;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkDestroyDevice(void *Device)
{
    nvx_wddm_serial_puts("NVX-WDDM: DestroyDevice\n");
    (void)Device;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkOpenAllocation(void *Device, void *OpenAllocation)
{
    nvx_wddm_serial_puts("NVX-WDDM: OpenAllocation\n");
    (void)Device;
    (void)OpenAllocation;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkCloseAllocation(void *Device, void *CloseAllocation)
{
    nvx_wddm_serial_puts("NVX-WDDM: CloseAllocation\n");
    (void)Device;
    (void)CloseAllocation;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkDescribeAllocation(void *MiniportDeviceContext, void *DescribeAllocation)
{
    nvx_wddm_serial_puts("NVX-WDDM: DescribeAllocation\n");
    (void)MiniportDeviceContext;
    (void)DescribeAllocation;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkPatch(void *MiniportDeviceContext, void *Patch)
{
    nvx_wddm_serial_puts("NVX-WDDM: Patch\n");
    (void)MiniportDeviceContext;
    (void)Patch;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkQueryCurrentFence(void *MiniportDeviceContext, uint32_t *CurrentFence)
{
    nvx_wddm_serial_puts("NVX-WDDM: QueryCurrentFence\n");
    (void)MiniportDeviceContext;
    if (CurrentFence)
        *CurrentFence = g_NvxWddmFence;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkControlInterrupt(void *MiniportDeviceContext, uint32_t InterruptType, uint8_t Enable)
{
    (void)MiniportDeviceContext;
    (void)InterruptType;
    if (Enable)
        nvx_wddm_serial_puts("NVX-WDDM: ControlInterrupt enable\n");
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkEscape(void *MiniportDeviceContext, void *Escape)
{
    nvx_wddm_serial_puts("NVX-WDDM: Escape\n");
    (void)MiniportDeviceContext;
    (void)Escape;
    return STATUS_SUCCESS;
}

static uint8_t NVX_API NvxDxgkInterruptRoutine(void *MiniportDeviceContext, uint32_t MessageNumber)
{
    nvx_wddm_serial_puts("NVX-WDDM: InterruptRoutine\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    uint8_t queueDpc = 0;
    (void)MessageNumber;
    if (dev && dev->OpenRmInitialized && nvx_openrm_isr)
        return nvx_openrm_isr(dev->XddmExt, &queueDpc);
    return 0;
}

static void NVX_API NvxDxgkDpcForIsr(void *MiniportDeviceContext)
{
    nvx_wddm_serial_puts("NVX-WDDM: DpcForIsr\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    if (dev && dev->OpenRmInitialized && nvx_openrm_isr_dpc)
        nvx_openrm_isr_dpc(dev->XddmExt);
}

/* VidPN, Scanout & Cursor DDIs (to be wired to NVKMS) */
static NTSTATUS NVX_API NvxDxgkQueryChildRelations(void *MiniportDeviceContext, void *ChildRelations,
                                                   uint32_t ChildRelationsSize)
{
    nvx_wddm_serial_puts("NVX-WDDM: QueryChildRelations\n");
    (void)MiniportDeviceContext;
    (void)ChildRelations;
    (void)ChildRelationsSize;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkQueryChildStatus(void *MiniportDeviceContext, void *ChildStatus,
                                                uint8_t NonDestructiveOnly)
{
    nvx_wddm_serial_puts("NVX-WDDM: QueryChildStatus\n");
    (void)MiniportDeviceContext;
    (void)ChildStatus;
    (void)NonDestructiveOnly;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkQueryDeviceDescriptor(void *MiniportDeviceContext, uint32_t ChildUid,
                                                      void *DeviceDescriptor)
{
    nvx_wddm_serial_puts("NVX-WDDM: QueryDeviceDescriptor\n");
    (void)MiniportDeviceContext;
    (void)ChildUid;
    (void)DeviceDescriptor;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkIsSupportedVidPn(void *MiniportDeviceContext, void *IsSupportedVidPn)
{
    nvx_wddm_serial_puts("NVX-WDDM: IsSupportedVidPn\n");
    (void)MiniportDeviceContext;
    (void)IsSupportedVidPn;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkRecommendFunctionalVidPn(void *MiniportDeviceContext, void *RecommendFunctionalVidPn)
{
    nvx_wddm_serial_puts("NVX-WDDM: RecommendFunctionalVidPn\n");
    (void)MiniportDeviceContext;
    (void)RecommendFunctionalVidPn;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkEnumVidPnCofuncModality(void *MiniportDeviceContext, void *EnumCofuncModality)
{
    nvx_wddm_serial_puts("NVX-WDDM: EnumVidPnCofuncModality\n");
    (void)MiniportDeviceContext;
    (void)EnumCofuncModality;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkSetVidPnSourceAddress(void *MiniportDeviceContext, void *SetVidPnSourceAddress)
{
    nvx_wddm_serial_puts("NVX-WDDM: SetVidPnSourceAddress\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    (void)SetVidPnSourceAddress;
    if (dev && dev->OpenRmInitialized && nvx_openrm_program_scanout)
        nvx_openrm_program_scanout(dev->XddmExt, 0, dev->ActiveWidth ? dev->ActiveWidth : 1024,
                                   dev->ActiveHeight ? dev->ActiveHeight : 768,
                                   (dev->ActiveWidth ? dev->ActiveWidth : 1024) * 4,
                                   dev->PrimaryAddress);
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkSetVidPnSourceVisibility(void *MiniportDeviceContext, void *SetVidPnSourceVisibility)
{
    nvx_wddm_serial_puts("NVX-WDDM: SetVidPnSourceVisibility\n");
    (void)MiniportDeviceContext;
    (void)SetVidPnSourceVisibility;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkCommitVidPn(void *MiniportDeviceContext, void *CommitVidPn)
{
    nvx_wddm_serial_puts("NVX-WDDM: CommitVidPn\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    (void)CommitVidPn;
    if (dev && dev->OpenRmInitialized && nvx_openrm_program_scanout)
        nvx_openrm_program_scanout(dev->XddmExt, 0, dev->ActiveWidth ? dev->ActiveWidth : 1024,
                                   dev->ActiveHeight ? dev->ActiveHeight : 768,
                                   (dev->ActiveWidth ? dev->ActiveWidth : 1024) * 4,
                                   dev->PrimaryAddress);
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkUpdateActiveVidPnPresentPath(void *MiniportDeviceContext, void *UpdateActiveVidPnPresentPath)
{
    nvx_wddm_serial_puts("NVX-WDDM: UpdateActiveVidPnPresentPath\n");
    (void)MiniportDeviceContext;
    (void)UpdateActiveVidPnPresentPath;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkRecommendMonitorModes(void *MiniportDeviceContext, void *RecommendMonitorModes)
{
    nvx_wddm_serial_puts("NVX-WDDM: RecommendMonitorModes\n");
    (void)MiniportDeviceContext;
    (void)RecommendMonitorModes;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkRecommendVidPnTopology(void *MiniportDeviceContext, void *RecommendVidPnTopology)
{
    nvx_wddm_serial_puts("NVX-WDDM: RecommendVidPnTopology\n");
    (void)MiniportDeviceContext;
    (void)RecommendVidPnTopology;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkGetScanLine(void *MiniportDeviceContext, void *GetScanLine)
{
    nvx_wddm_serial_puts("NVX-WDDM: GetScanLine\n");
    (void)MiniportDeviceContext;
    (void)GetScanLine;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkSetPointerPosition(void *MiniportDeviceContext, void *SetPointerPosition)
{
    nvx_wddm_serial_puts("NVX-WDDM: SetPointerPosition\n");
    (void)MiniportDeviceContext;
    (void)SetPointerPosition;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkSetPointerShape(void *MiniportDeviceContext, void *SetPointerShape)
{
    nvx_wddm_serial_puts("NVX-WDDM: SetPointerShape\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    (void)SetPointerShape;
    if (dev && dev->OpenRmInitialized && nvx_openrm_alloc_cursor_surface)
        nvx_openrm_alloc_cursor_surface(dev->XddmExt, 64, 64);
    return STATUS_SUCCESS;
}

NTSTATUS NVX_API DriverEntry(void *DriverObject, void *RegistryPath)
{
    DXGK_DRIVER_INITIALIZATION_DATA initData;
    uint8_t *p = (uint8_t *)&initData;
    for (size_t i = 0; i < sizeof(initData); ++i)
        p[i] = 0;

    initData.Version = DXGK_INTERFACE_VERSION_VISTA;
    initData.DxgkDdiAddDevice = (void *)NvxDxgkAddDevice;
    initData.DxgkDdiStartDevice = (void *)NvxDxgkStartDevice;
    initData.DxgkDdiStopDevice = (void *)NvxDxgkStopDevice;
    initData.DxgkDdiRemoveDevice = (void *)NvxDxgkRemoveDevice;
    initData.DxgkDdiQueryAdapterInfo = (void *)NvxDxgkQueryAdapterInfo;
    initData.DxgkDdiCreateDevice = (void *)NvxDxgkCreateDevice;
    initData.DxgkDdiDestroyDevice = (void *)NvxDxgkDestroyDevice;
    initData.DxgkDdiCreateAllocation = (void *)NvxDxgkCreateAllocation;
    initData.DxgkDdiDestroyAllocation = (void *)NvxDxgkDestroyAllocation;
    initData.DxgkDdiOpenAllocation = (void *)NvxDxgkOpenAllocation;
    initData.DxgkDdiCloseAllocation = (void *)NvxDxgkCloseAllocation;
    initData.DxgkDdiDescribeAllocation = (void *)NvxDxgkDescribeAllocation;
    initData.DxgkDdiPatch = (void *)NvxDxgkPatch;
    initData.DxgkDdiCreateContext = (void *)NvxDxgkCreateContext;
    initData.DxgkDdiDestroyContext = (void *)NvxDxgkDestroyContext;
    initData.DxgkDdiSubmitCommand = (void *)NvxDxgkSubmitCommand;
    initData.DxgkDdiBuildPagingBuffer = (void *)NvxDxgkBuildPagingBuffer;
    initData.DxgkDdiQueryCurrentFence = (void *)NvxDxgkQueryCurrentFence;
    initData.DxgkDdiControlInterrupt = (void *)NvxDxgkControlInterrupt;
    initData.DxgkDdiEscape = (void *)NvxDxgkEscape;
    initData.DxgkDdiInterruptRoutine = (void *)NvxDxgkInterruptRoutine;
    initData.DxgkDdiDpcForIsr = (void *)NvxDxgkDpcForIsr;
    initData.DxgkDdiQueryChildRelations = (void *)NvxDxgkQueryChildRelations;
    initData.DxgkDdiQueryChildStatus = (void *)NvxDxgkQueryChildStatus;
    initData.DxgkDdiQueryDeviceDescriptor = (void *)NvxDxgkQueryDeviceDescriptor;
    initData.DxgkDdiIsSupportedVidPn = (void *)NvxDxgkIsSupportedVidPn;
    initData.DxgkDdiRecommendFunctionalVidPn = (void *)NvxDxgkRecommendFunctionalVidPn;
    initData.DxgkDdiEnumVidPnCofuncModality = (void *)NvxDxgkEnumVidPnCofuncModality;
    initData.DxgkDdiSetVidPnSourceAddress = (void *)NvxDxgkSetVidPnSourceAddress;
    initData.DxgkDdiSetVidPnSourceVisibility = (void *)NvxDxgkSetVidPnSourceVisibility;
    initData.DxgkDdiCommitVidPn = (void *)NvxDxgkCommitVidPn;
    initData.DxgkDdiUpdateActiveVidPnPresentPath = (void *)NvxDxgkUpdateActiveVidPnPresentPath;
    initData.DxgkDdiRecommendMonitorModes = (void *)NvxDxgkRecommendMonitorModes;
    initData.DxgkDdiRecommendVidPnTopology = (void *)NvxDxgkRecommendVidPnTopology;
    initData.DxgkDdiGetScanLine = (void *)NvxDxgkGetScanLine;
    initData.DxgkDdiSetPointerPosition = (void *)NvxDxgkSetPointerPosition;
    initData.DxgkDdiSetPointerShape = (void *)NvxDxgkSetPointerShape;

    nvx_wddm_serial_puts("NVX-WDDM: DriverEntry\n");
    return DxgkInitialize(DriverObject, RegistryPath, &initData);
}
