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

static void nvx_wddm_serial_init(void)
{
    nvx_outb(0x3F8 + 1, 0x00);
    nvx_outb(0x3F8 + 3, 0x80);
    nvx_outb(0x3F8 + 0, 0x01);
    nvx_outb(0x3F8 + 1, 0x00);
    nvx_outb(0x3F8 + 3, 0x03);
    nvx_outb(0x3F8 + 2, 0xC7);
    nvx_outb(0x3F8 + 4, 0x0B);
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

typedef struct _NVX_UNICODE_STRING {
    uint16_t Length;
    uint16_t MaximumLength;
    uint16_t *Buffer;
} NVX_UNICODE_STRING;

typedef struct _NVX_IO_STATUS_BLOCK {
    union {
        NTSTATUS Status;
        void *Pointer;
    };
    uintptr_t Information;
} NVX_IO_STATUS_BLOCK;

typedef struct _NVX_KEVENT {
    uint8_t opaque[32];
} NVX_KEVENT;

extern void __stdcall RtlInitUnicodeString(NVX_UNICODE_STRING *DestinationString, const uint16_t *SourceString);
extern NTSTATUS __stdcall IoGetDeviceObjectPointer(NVX_UNICODE_STRING *ObjectName, uint32_t DesiredAccess,
                                                   void **FileObject, void **DeviceObject);
extern void __stdcall KeInitializeEvent(NVX_KEVENT *Event, uint32_t Type, uint8_t State);
extern void *__stdcall IoBuildDeviceIoControlRequest(uint32_t IoControlCode, void *DeviceObject,
                                                     void *InputBuffer, uint32_t InputBufferLength,
                                                     void *OutputBuffer, uint32_t OutputBufferLength,
                                                     uint8_t InternalDeviceIoControl, NVX_KEVENT *Event,
                                                     NVX_IO_STATUS_BLOCK *IoStatusBlock);
#ifdef __i386__
#define NVX_FASTCALL __attribute__((fastcall))
#else
#define NVX_FASTCALL __stdcall
#endif

extern NTSTATUS NVX_FASTCALL IofCallDriver(void *DeviceObject, void *Irp);
extern NTSTATUS __stdcall KeWaitForSingleObject(void *Object, uint32_t WaitReason, uint32_t WaitMode,
                                                uint8_t Alertable, int64_t *Timeout);
extern void NVX_FASTCALL ObfDereferenceObject(void *Object);
extern NTSTATUS __stdcall ZwLoadDriver(NVX_UNICODE_STRING *DriverServiceName);

typedef NTSTATUS (NVX_API *PFN_DPI_INITIALIZE)(void *DriverObject, void *RegistryPath,
                                                 DXGK_DRIVER_INITIALIZATION_DATA *DriverData);

static void nvx_wddm_serial_hex(uint64_t val)
{
    char buf[19];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 16; ++i) {
        uint8_t nib = (uint8_t)((val >> ((15 - i) * 4)) & 0xF);
        buf[2 + i] = (char)(nib < 10 ? ('0' + nib) : ('a' + nib - 10));
    }
    buf[18] = '\0';
    nvx_wddm_serial_puts(buf);
}

static NTSTATUS NvxDxgkInitializeShim(void *DriverObject, void *RegistryPath,
                                      DXGK_DRIVER_INITIALIZATION_DATA *DriverData)
{
    static const uint16_t dxgSvcPath[] = L"\\Registry\\Machine\\System\\CurrentControlSet\\Services\\DXGKrnl";
    static const uint16_t devPath[] = L"\\Device\\DxgKrnl";
    NVX_UNICODE_STRING svcName;
    NVX_UNICODE_STRING devName;
    void *fileObj = NULL;
    void *devObj = NULL;
    NTSTATUS st;

    RtlInitUnicodeString(&svcName, dxgSvcPath);
    st = ZwLoadDriver(&svcName);
    nvx_wddm_serial_puts("NVX-WDDM: ZwLoadDriver(DXGKrnl) st=");
    nvx_wddm_serial_hex((uint32_t)st);
    nvx_wddm_serial_puts("\n");

    RtlInitUnicodeString(&devName, devPath);
    st = IoGetDeviceObjectPointer(&devName, 0x001F01FF /* FILE_ALL_ACCESS */, &fileObj, &devObj);
    nvx_wddm_serial_puts("NVX-WDDM: IoGetDeviceObjectPointer(\\Device\\DxgKrnl) st=");
    nvx_wddm_serial_hex((uint32_t)st);
    nvx_wddm_serial_puts("\n");
    if (st < 0 || !devObj)
        return st < 0 ? st : STATUS_INVALID_PARAMETER;

    NVX_KEVENT event;
    NVX_IO_STATUS_BLOCK iosb;
    uint8_t inBuf[64];
    uint8_t outBuf[64];
    for (size_t i = 0; i < sizeof(inBuf); ++i) {
        inBuf[i] = 0;
        outBuf[i] = 0;
    }
    iosb.Status = 0;
    iosb.Information = 0;
    KeInitializeEvent(&event, 0, 0);

    void *irp = IoBuildDeviceIoControlRequest(0x23003f, devObj, inBuf, sizeof(inBuf),
                                              outBuf, sizeof(outBuf), 1, &event, &iosb);
    if (!irp) {
        if (fileObj)
            ObfDereferenceObject(fileObj);
        return (NTSTATUS)0xC000009AL;
    }

    st = IofCallDriver(devObj, irp);
    if (st == 0x00000103L) {
        KeWaitForSingleObject(&event, 0, 0, 0, NULL);
        st = iosb.Status;
    }

    nvx_wddm_serial_puts("NVX-WDDM: IOCTL 0x23003f st=");
    nvx_wddm_serial_hex((uint32_t)st);
    nvx_wddm_serial_puts(" DpiInit=");
    nvx_wddm_serial_hex(*(uint64_t *)outBuf);
    nvx_wddm_serial_puts("\n");

    if (fileObj)
        ObfDereferenceObject(fileObj);

    if (st >= 0 && *(void **)outBuf) {
        PFN_DPI_INITIALIZE pfnDpiInit = *(PFN_DPI_INITIALIZE *)outBuf;
        st = pfnDpiInit(DriverObject, RegistryPath, DriverData);
        nvx_wddm_serial_puts("NVX-WDDM: DpiInitialize st=");
        nvx_wddm_serial_hex((uint32_t)st);
        nvx_wddm_serial_puts("\n");
        return st;
    }

    return st < 0 ? st : (NTSTATUS)0xC0000010L;
}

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
    (void)MiniportDeviceContext;
    DXGKARG_QUERYADAPTERINFO *q = (DXGKARG_QUERYADAPTERINFO *)QueryAdapterInfo;
    if (!q || !q->pOutputData)
        return STATUS_INVALID_PARAMETER;

    nvx_wddm_serial_puts("NVX-WDDM: QueryAdapterInfo type=");
    nvx_wddm_serial_hex(q->Type);
    nvx_wddm_serial_puts(" outSize=");
    nvx_wddm_serial_hex(q->OutputDataSize);
    nvx_wddm_serial_puts("\n");

    if (q->Type == DXGKQAITYPE_UMDRIVERPRIVATE) {
        uint8_t *p = (uint8_t *)q->pOutputData;
        for (uint32_t i = 0; i < q->OutputDataSize; ++i)
            p[i] = 0;
        return STATUS_SUCCESS;
    }

    if (q->Type == DXGKQAITYPE_DRIVERCAPS && q->OutputDataSize >= sizeof(DXGK_DRIVERCAPS)) {
        uint8_t *p = (uint8_t *)q->pOutputData;
        for (uint32_t i = 0; i < q->OutputDataSize; ++i)
            p[i] = 0;
        DXGK_DRIVERCAPS *caps = (DXGK_DRIVERCAPS *)q->pOutputData;
        caps->HighestAcceptableAddress = 0xFFFFFFFFFFFFFFFFULL;
        caps->MaxAllocationListSlotId = 64;
        caps->ApertureSegmentCommitLimit = 64U * 1024U * 1024U;
        caps->MaxPointerWidth = 64;
        caps->MaxPointerHeight = 64;
        caps->PointerCaps = 0x7; /* Monochrome | Color | MaskedColor */
        caps->WDDMVersion = 0x1000; /* WDDM 1.0 */
        return STATUS_SUCCESS;
    }

    if (q->Type == DXGKQAITYPE_QUERYSEGMENT && q->OutputDataSize >= sizeof(DXGK_QUERYSEGMENTOUT)) {
        DXGK_QUERYSEGMENTOUT *seg = (DXGK_QUERYSEGMENTOUT *)q->pOutputData;
        seg->NbSegment = 2;
        seg->PagingBufferSegmentId = 2;
        seg->PagingBufferSize = 65536;
        seg->PagingBufferPrivateDataSize = 0;
        if (seg->pSegmentDescriptor) {
            uint8_t *p = (uint8_t *)seg->pSegmentDescriptor;
            for (size_t i = 0; i < 2 * sizeof(DXGK_SEGMENTDESCRIPTOR); ++i)
                p[i] = 0;
            /* Segment 0 (ID 1): PopulatedFromSystemMemory | CpuVisible */
            seg->pSegmentDescriptor[0].BaseAddress = 0;
            seg->pSegmentDescriptor[0].Size = 64ULL * 1024 * 1024;
            seg->pSegmentDescriptor[0].CommitLimit = 64ULL * 1024 * 1024;
            seg->pSegmentDescriptor[0].Flags = 0x44;
            /* Segment 1 (ID 2): Aperture | CpuVisible | CacheCoherent */
            seg->pSegmentDescriptor[1].BaseAddress = 0;
            seg->pSegmentDescriptor[1].Size = 64ULL * 1024 * 1024;
            seg->pSegmentDescriptor[1].CommitLimit = 64ULL * 1024 * 1024;
            seg->pSegmentDescriptor[1].Flags = 0x15;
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
    if (!ChildRelations || ChildRelationsSize < sizeof(DXGK_CHILD_DESCRIPTOR))
        return STATUS_INVALID_PARAMETER;
    DXGK_CHILD_DESCRIPTOR *desc = (DXGK_CHILD_DESCRIPTOR *)ChildRelations;
    uint8_t *p = (uint8_t *)desc;
    for (size_t i = 0; i < sizeof(*desc); ++i)
        p[i] = 0;
    desc[0].ChildDeviceType = 1; /* TypeVideoOutput */
    desc[0].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = 4; /* D3DKMDT_VOT_DVI */
    desc[0].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = 1;
    desc[0].ChildCapabilities.HpdAwareness = 1; /* HpdAwarenessAlwaysConnected */
    desc[0].AcpiUid = 0;
    desc[0].ChildUid = 0x100;
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkQueryChildStatus(void *MiniportDeviceContext, void *ChildStatus,
                                                uint8_t NonDestructiveOnly)
{
    nvx_wddm_serial_puts("NVX-WDDM: QueryChildStatus\n");
    (void)MiniportDeviceContext;
    (void)NonDestructiveOnly;
    DXGK_CHILD_STATUS *cs = (DXGK_CHILD_STATUS *)ChildStatus;
    if (cs && cs->Type == 1 /* StatusConnection */)
        cs->HotPlug.Connected = 0;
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
    DXGKARG_ISSUPPORTEDVIDPN *arg = (DXGKARG_ISSUPPORTEDVIDPN *)IsSupportedVidPn;
    if (arg)
        arg->IsVidPnSupported = 1;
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

static NTSTATUS NVX_API NvxDxgkGenericStub(void)
{
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkNotSupported(void)
{
    return (NTSTATUS)0xC00000BBL; /* STATUS_NOT_SUPPORTED */
}

static void NVX_API NvxDxgkUnload(void)
{
    nvx_wddm_serial_puts("NVX-WDDM: Unload\n");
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
    initData.DxgkDdiDispatchIoRequest = (void *)NvxDxgkNotSupported;
    initData.DxgkDdiSetPowerState = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiNotifyAcpiEvent = (void *)NvxDxgkNotSupported;
    initData.DxgkDdiResetDevice = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiUnload = (void *)NvxDxgkUnload;
    initData.DxgkDdiQueryInterface = (void *)NvxDxgkNotSupported;
    initData.DxgkDdiControlEtwLogging = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiQueryAdapterInfo = (void *)NvxDxgkQueryAdapterInfo;
    initData.DxgkDdiCreateDevice = (void *)NvxDxgkCreateDevice;
    initData.DxgkDdiDestroyDevice = (void *)NvxDxgkDestroyDevice;
    initData.DxgkDdiCreateAllocation = (void *)NvxDxgkCreateAllocation;
    initData.DxgkDdiDestroyAllocation = (void *)NvxDxgkDestroyAllocation;
    initData.DxgkDdiOpenAllocation = (void *)NvxDxgkOpenAllocation;
    initData.DxgkDdiCloseAllocation = (void *)NvxDxgkCloseAllocation;
    initData.DxgkDdiDescribeAllocation = (void *)NvxDxgkDescribeAllocation;
    initData.DxgkDdiGetStandardAllocationDriverData = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiAcquireSwizzlingRange = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiReleaseSwizzlingRange = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiPatch = (void *)NvxDxgkPatch;
    initData.DxgkDdiCreateContext = (void *)NvxDxgkCreateContext;
    initData.DxgkDdiDestroyContext = (void *)NvxDxgkDestroyContext;
    initData.DxgkDdiSubmitCommand = (void *)NvxDxgkSubmitCommand;
    initData.DxgkDdiPreemptCommand = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiBuildPagingBuffer = (void *)NvxDxgkBuildPagingBuffer;
    initData.DxgkDdiSetPalette = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiResetFromTimeout = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiRestartFromTimeout = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiCollectDbgInfo = (void *)NvxDxgkGenericStub;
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
    initData.DxgkDdiStopCapture = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiCreateOverlay = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiUpdateOverlay = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiFlipOverlay = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiDestroyOverlay = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiRender = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiPresent = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiLinkDevice = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiSetDisplayPrivateDriverFormat = (void *)NvxDxgkGenericStub;
    initData.DxgkDdiSetPointerPosition = (void *)NvxDxgkSetPointerPosition;
    initData.DxgkDdiSetPointerShape = (void *)NvxDxgkSetPointerShape;

    nvx_wddm_serial_init();
    nvx_wddm_serial_puts("NVX-WDDM: DriverEntry\n");
    return NvxDxgkInitializeShim(DriverObject, RegistryPath, &initData);
}
