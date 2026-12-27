#include "wddm_shim_abi.h"
#include "nvx_wddm_vidpn.h"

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

void nvx_wddm_serial_hex(uint64_t val)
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

/* Hosted XP/OpenRM miniport (src_driver/nvxmp.c) via the VideoPort shim. */
/* stdcall: on x86 an undecorated weak reference would silently stay unresolved. */
extern uint32_t NVX_API NvxMiniportDriverEntry(void *DriverObject, void *RegistryPath) __attribute__((weak));
extern void nvx_openrm_prereserve_gsp_image(void) __attribute__((weak));
extern void NvxVpSetDxgkInterface(void *DxgkInterface, void *DeviceHandle, void *Pdo) __attribute__((weak));
extern uint32_t NvxVpStartAdapter(void) __attribute__((weak));
extern void *NvxVpDeviceExtension(void) __attribute__((weak));
extern uint8_t NvxVpInterrupt(void) __attribute__((weak));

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
    void *DxgkInterface;        /* points at DxgkInterfaceCopy */
    uint8_t DxgkInterfaceCopy[1024];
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
        /* dxgkrnl only guarantees the DXGKRNL_INTERFACE for the duration of this call. */
        {
            uint32_t n = DxgkInterface ? *(uint32_t *)DxgkInterface : 0;
            if (n > sizeof(dev->DxgkInterfaceCopy))
                n = sizeof(dev->DxgkInterfaceCopy);
            for (uint32_t i = 0; i < n; ++i)
                dev->DxgkInterfaceCopy[i] = ((uint8_t *)DxgkInterface)[i];
            dev->DxgkInterface = dev->DxgkInterfaceCopy;
            nvx_wddm_serial_puts("NVX-WDDM: DXGKRNL_INTERFACE size=");
            nvx_wddm_serial_hex(n);
            nvx_wddm_serial_puts("\n");
        }
        nvx_wddm_serial_puts("NVX-WDDM: StartDevice\n");
        if (NvxVpStartAdapter && NvxVpSetDxgkInterface) {
            /* DeviceHandle is the HANDLE member right after Size/Version. */
            NvxVpSetDxgkInterface(dev->DxgkInterface, *(void **)((uint8_t *)dev->DxgkInterface + 8), dev->PhysicalDeviceObject);
            if (NvxVpStartAdapter() == 0) {
                dev->OpenRmInitialized = 1;
                nvx_wddm_serial_puts("NVX-WDDM: hosted miniport started (OpenRM)\n");
            } else {
                nvx_wddm_serial_puts("NVX-WDDM: hosted miniport start FAILED\n");
            }
        } else if (nvx_openrm_attach_gpu) {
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
        *NumberOfVideoPresentSources = 2;
    if (NumberOfChildren)
        *NumberOfChildren = 2;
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

extern void NvxLogPagingBuffer(void *);
extern long NvxCreateDeviceFill(void *);
extern long NvxDestroyDeviceFree(void *);
extern long NvxCreateContextFill(void *, void *);
extern long NvxDestroyContextFree(void *);
extern long NvxFillDriverCaps(void *, unsigned);
extern long NvxFillQuerySegment(void *, unsigned);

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

    if (q->Type == DXGKQAITYPE_DRIVERCAPS)
        return (NTSTATUS)NvxFillDriverCaps(q->pOutputData, q->OutputDataSize);
    if (q->Type == DXGKQAITYPE_QUERYSEGMENT)
        return (NTSTATUS)NvxFillQuerySegment(q->pOutputData, q->OutputDataSize);

    return STATUS_SUCCESS;
}

static uint32_t g_NvxWddmFence = 0;

extern long NvxCreateAllocationFill(void *), NvxDescribeAllocationFill(void *), NvxDestroyAllocationFree(void *);
extern void NvxLogCreateAlloc(void *), NvxLogOpenAlloc(void *);
extern long NvxOpenAllocationFill(void *), NvxCloseAllocationFree(void *);
static NTSTATUS NVX_API NvxDxgkCreateAllocation(void *ctx, void *arg)
{
    (void)ctx;
    nvx_wddm_serial_puts("NVX-WDDM: CreateAllocation\n");
    NvxLogCreateAlloc(arg);
    return (NTSTATUS)NvxCreateAllocationFill(arg);
}

static NTSTATUS NVX_API NvxDxgkDestroyAllocation(void *ctx, void *arg)
{
    (void)ctx;
    nvx_wddm_serial_puts("NVX-WDDM: DestroyAllocation\n");
    return (NTSTATUS)NvxDestroyAllocationFree(arg);
}

static NTSTATUS NVX_API NvxDxgkCreateContext(void *Device, void *CreateContext)
{
    nvx_wddm_serial_puts("NVX-WDDM: CreateContext\n");
    return (NTSTATUS)NvxCreateContextFill(Device, CreateContext);
}

static NTSTATUS NVX_API NvxDxgkDestroyContext(void *Context)
{
    nvx_wddm_serial_puts("NVX-WDDM: DestroyContext\n");
    return (NTSTATUS)NvxDestroyContextFree(Context);
}

extern unsigned NvxSubmitCommandComplete(void *, void *);
extern void NvxNotifyDpc(void *);
extern long NvxPresentFill(void *);
static NTSTATUS NVX_API NvxDxgkSubmitCommand(void *MiniportDeviceContext, void *SubmitCommand)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    g_NvxWddmFence = NvxSubmitCommandComplete(dev ? dev->DxgkInterface : 0, SubmitCommand);
    return STATUS_SUCCESS;
}

extern long NvxGetStandardAllocation(void *);
static NTSTATUS NVX_API NvxDxgkGetStdAlloc(void *hAdapter, void *args)
{
    (void)hAdapter;
    nvx_wddm_serial_puts("NVX-WDDM: GetStandardAllocationDriverData\n");
    return (NTSTATUS)NvxGetStandardAllocation(args);
}

extern long NvxDoPaging(void *);
static NTSTATUS NVX_API NvxDxgkBuildPagingBuffer(void *MiniportDeviceContext, void *BuildPagingBuffer)
{
    (void)MiniportDeviceContext;
    NvxLogPagingBuffer(BuildPagingBuffer);
    return (NTSTATUS)NvxDoPaging(BuildPagingBuffer);
}

static NTSTATUS NVX_API NvxDxgkCreateDevice(void *MiniportDeviceContext, void *CreateDevice)
{
    nvx_wddm_serial_puts("NVX-WDDM: CreateDevice\n");
    (void)MiniportDeviceContext;
    return (NTSTATUS)NvxCreateDeviceFill(CreateDevice);
}

static NTSTATUS NVX_API NvxDxgkDestroyDevice(void *Device)
{
    nvx_wddm_serial_puts("NVX-WDDM: DestroyDevice\n");
    return (NTSTATUS)NvxDestroyDeviceFree(Device);
}

static NTSTATUS NVX_API NvxDxgkOpenAllocation(void *Device, void *OpenAllocation)
{
    nvx_wddm_serial_puts("NVX-WDDM: OpenAllocation\n");
    NvxLogOpenAlloc(OpenAllocation);
    (void)Device;
    return (NTSTATUS)NvxOpenAllocationFill(OpenAllocation);
}

static NTSTATUS NVX_API NvxDxgkCloseAllocation(void *Device, void *CloseAllocation)
{
    nvx_wddm_serial_puts("NVX-WDDM: CloseAllocation\n");
    (void)Device;
    return (NTSTATUS)NvxCloseAllocationFree(CloseAllocation);
}

static NTSTATUS NVX_API NvxDxgkDescribeAllocation(void *MiniportDeviceContext, void *DescribeAllocation)
{
    nvx_wddm_serial_puts("NVX-WDDM: DescribeAllocation\n");
    (void)MiniportDeviceContext;
    return (NTSTATUS)NvxDescribeAllocationFill(DescribeAllocation);
}

extern long NvxPatchFill(void *);

static NTSTATUS NVX_API NvxDxgkPatch(void *MiniportDeviceContext, void *Patch)
{
    (void)MiniportDeviceContext;
    return (NTSTATUS)NvxPatchFill(Patch);
}

extern volatile unsigned int g_NvxDoneFence;
static NTSTATUS NVX_API NvxDxgkQueryCurrentFence(void *MiniportDeviceContext, uint32_t *CurrentFence)
{
    nvx_wddm_serial_puts("NVX-WDDM: QueryCurrentFence done=");
    nvx_wddm_serial_hex(g_NvxDoneFence);
    nvx_wddm_serial_puts(" submitted=");
    nvx_wddm_serial_hex(g_NvxWddmFence);
    nvx_wddm_serial_puts("\n");
    (void)MiniportDeviceContext;
    if (CurrentFence)
        *CurrentFence = g_NvxDoneFence; /* completed, not merely submitted */
    return STATUS_SUCCESS;
}

extern void NvxVsyncControl(void *, unsigned, unsigned char);
extern long NvxFillScanLine(void *);
static NTSTATUS NVX_API NvxDxgkControlInterrupt(void *MiniportDeviceContext, uint32_t InterruptType, uint8_t Enable)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    if (dev) NvxVsyncControl(dev->DxgkInterface, InterruptType, Enable);
    if (Enable)
        nvx_wddm_serial_puts("NVX-WDDM: ControlInterrupt enable\n");
    return STATUS_SUCCESS;
}

#include "../include/nvx_escape.h"
extern unsigned g_NvxHeadCount;
extern void NvxWddmXddmEscape(NVX_ESCAPE *e, uint32_t privBytes);
extern void NvxWddmPresentGpuEscape(NVX_ESCAPE *e, uint32_t privBytes);
static NTSTATUS NVX_API NvxDxgkEscape(void *MiniportDeviceContext, void *Escape)
{
    /* DXGKARG_ESCAPE (x64): hDevice@0 Flags@8 pPrivateDriverData@16 PrivateDriverDataSize@24 */
    /* x86: hDevice@0 Flags@4 pPrivateDriverData@8 PrivateDriverDataSize@12 (pointer-size multiples on both) */
    NVX_ESCAPE *e = Escape ? *(NVX_ESCAPE **)((uint8_t *)Escape + 2 * sizeof(void *)) : NULL;
    uint32_t sz = Escape ? *(uint32_t *)((uint8_t *)Escape + 3 * sizeof(void *)) : 0;
    (void)MiniportDeviceContext;
    if (e && sz >= sizeof(*e) && e->magic == NVX_ESC_MAGIC && e->op == NVX_ESC_PRESENT_GPU) {
        NvxWddmPresentGpuEscape(e, sz);
        return STATUS_SUCCESS;
    }
    if (e && sz >= sizeof(*e) && e->magic == NVX_ESC_MAGIC && e->op == NVX_ESC_XDDM) {
        NvxWddmXddmEscape(e, sz);
        return STATUS_SUCCESS;
    }
    if (!(e && sz >= sizeof(*e) && e->magic == NVX_ESC_MAGIC && e->op == NVX_ESC_LOG))
        nvx_wddm_serial_puts("NVX-WDDM: Escape\n");
    if (e && sz >= sizeof(*e) && e->magic == NVX_ESC_MAGIC) {
        if (e->op == NVX_ESC_PING) {
            e->arg0 = 1;
            e->arg1 = g_NvxHeadCount;
            e->status = 0;
            nvx_wddm_serial_puts("NVX-WDDM: Escape PING ok\n");
        } else if (e->op == NVX_ESC_LOG) {
            char line[NVX_ESC_LOG_MAX + 1];
            uint32_t n = e->arg2, i;
            if (n > NVX_ESC_LOG_MAX) n = NVX_ESC_LOG_MAX;
            if (n > sz - sizeof(*e)) n = sz - (uint32_t)sizeof(*e);
            for (i = 0; i < n; i++) {
                char c = ((const char *)(e + 1))[i];
                line[i] = (c == '\r' || c == '\n' || c == 0) ? ' ' : c;
            }
            line[n] = 0;
            nvx_wddm_serial_puts("NVX-UM: ");
            nvx_wddm_serial_puts(line);
            nvx_wddm_serial_puts("\n");
            e->status = 0;
        } else {
            e->status = 0xC00000BBu; /* STATUS_NOT_SUPPORTED */
        }
    }
    return STATUS_SUCCESS;
}

static uint8_t NVX_API NvxDxgkInterruptRoutine(void *MiniportDeviceContext, uint32_t MessageNumber)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    uint8_t queueDpc = 0;
    (void)MessageNumber;
    if (dev && dev->OpenRmInitialized && NvxVpInterrupt)
        return NvxVpInterrupt();
    if (dev && dev->OpenRmInitialized && nvx_openrm_isr)
        return nvx_openrm_isr(dev->XddmExt, &queueDpc);
    return 0;
}

static void NVX_API NvxDxgkDpcForIsr(void *MiniportDeviceContext)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    NvxNotifyDpc(dev ? dev->DxgkInterface : 0);
    /* Hosted build: the miniport's own DPCs run through the VideoPort shim (NvxVpInterrupt path). */
    if (!NvxVpInterrupt && dev && dev->OpenRmInitialized && nvx_openrm_isr_dpc)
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
    for (size_t i = 0; i < ChildRelationsSize; ++i)
        p[i] = 0; /* includes the zeroed terminator entry */
    desc[0].ChildDeviceType = 1; /* TypeVideoOutput */
    desc[0].ChildCapabilities.Type.VideoOutput.InterfaceTechnology = 4; /* D3DKMDT_VOT_DVI */
    desc[0].ChildCapabilities.Type.VideoOutput.MonitorOrientationAwareness = 1;
    desc[0].ChildCapabilities.HpdAwareness = 4; /* HpdAwarenessInterruptible (as VBox WDDM) */
    desc[0].AcpiUid = 0;
    desc[0].ChildUid = 0; /* dxgkrnl uses ChildUid as VidPnTargetId */
    if (ChildRelationsSize >= 3 * sizeof(DXGK_CHILD_DESCRIPTOR)) { /* second head (dual-view); connection reported later */
        desc[1] = desc[0];
        desc[1].AcpiUid = 1;
        desc[1].ChildUid = 1;
    }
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
        cs->HotPlug.Connected = (cs->ChildUid == 0) ? 1 : (g_NvxHeadCount > 1);
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkQueryDeviceDescriptor(void *MiniportDeviceContext, uint32_t ChildUid,
                                                      void *DeviceDescriptor)
{
    struct { uint32_t Offset; uint32_t Length; void *Buffer; } *d = DeviceDescriptor;
    long st;
    (void)MiniportDeviceContext;
    nvx_wddm_serial_puts("NVX-WDDM: QueryDeviceDescriptor uid="); nvx_wddm_serial_hex(ChildUid);
    nvx_wddm_serial_puts(" off=");
    nvx_wddm_serial_hex(d ? d->Offset : 0);
    nvx_wddm_serial_puts("\n");
    if (!d || !d->Buffer)
        return STATUS_INVALID_PARAMETER;
    st = NvxVidPnQueryEdid(ChildUid, d->Offset, d->Length, (unsigned char *)d->Buffer);
    return (NTSTATUS)st;
}

static NTSTATUS NVX_API NvxDxgkIsSupportedVidPn(void *MiniportDeviceContext, void *IsSupportedVidPn)
{
    nvx_wddm_serial_puts("NVX-WDDM: IsSupportedVidPn\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    return (NTSTATUS)NvxVidPnIsSupported(dev ? dev->DxgkInterface : 0, IsSupportedVidPn);
}

static NTSTATUS NVX_API NvxDxgkRecommendFunctionalVidPn(void *MiniportDeviceContext, void *RecommendFunctionalVidPn)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    unsigned w = 0, h = 0;
    long st;
    nvx_wddm_serial_puts("NVX-WDDM: RecommendFunctionalVidPn\n");
    st = NvxVidPnRecommendFunctional(dev ? dev->DxgkInterface : 0, RecommendFunctionalVidPn, &w, &h);
    nvx_wddm_serial_puts("NVX-WDDM:   -> st=");
    nvx_wddm_serial_hex((uint32_t)st);
    nvx_wddm_serial_puts("\n");
    return (NTSTATUS)st;
}

static NTSTATUS NVX_API NvxDxgkEnumVidPnCofuncModality(void *MiniportDeviceContext, void *EnumCofuncModality)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    unsigned w = 0, h = 0;
    long st;
    nvx_wddm_serial_puts("NVX-WDDM: EnumVidPnCofuncModality\n");
    st = NvxVidPnEnumCofunc(dev ? dev->DxgkInterface : 0, EnumCofuncModality, &w, &h);
    nvx_wddm_serial_puts("NVX-WDDM:   -> st=");
    nvx_wddm_serial_hex((uint32_t)st);
    nvx_wddm_serial_puts("\n");
    return (NTSTATUS)st;
}

extern void NvxNoteSourceAddress(void *);
static NTSTATUS NVX_API NvxDxgkSetVidPnSourceAddress(void *MiniportDeviceContext, void *SetVidPnSourceAddress)
{
    nvx_wddm_serial_puts("NVX-WDDM: SetVidPnSourceAddress\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    NvxNoteSourceAddress(SetVidPnSourceAddress);
    /* Scanout stays on the NVKMS modeset done at init; pixel path goes through the miniport interface. */
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkSetVidPnSourceVisibility(void *MiniportDeviceContext, void *SetVidPnSourceVisibility)
{
    nvx_wddm_serial_puts("NVX-WDDM: SetVidPnSourceVisibility\n");
    (void)MiniportDeviceContext;
    if (SetVidPnSourceVisibility) { /* DXGKARG_SETVIDPNSOURCEVISIBILITY { UINT VidPnSourceId; BOOLEAN Visible; } */
        nvx_wddm_serial_puts("NVX-WDDM:   vis source,visible=");
        nvx_wddm_serial_hex(((uint64_t)*(uint32_t *)SetVidPnSourceVisibility << 32) | *((uint8_t *)SetVidPnSourceVisibility + 4));
        nvx_wddm_serial_puts("\n");
    }
    return STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkCommitVidPn(void *MiniportDeviceContext, void *CommitVidPn)
{
    nvx_wddm_serial_puts("NVX-WDDM: CommitVidPn\n");
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    {
        unsigned w = 0, h = 0;
        long cst = NvxVidPnCommit(dev ? dev->DxgkInterface : 0, CommitVidPn, &w, &h);
        nvx_wddm_serial_puts("NVX-WDDM:   commit st=");
        nvx_wddm_serial_hex((uint32_t)cst);
        nvx_wddm_serial_puts(" size=");
        nvx_wddm_serial_hex(((uint64_t)w << 32) | h);
        nvx_wddm_serial_puts("\n");
        nvx_wddm_serial_puts("NVX-WDDM:   commit head1 size=");
        nvx_wddm_serial_hex(((uint64_t)g_NvxCommitW[1] << 32) | g_NvxCommitH[1]);
        nvx_wddm_serial_puts("\n");
        if (dev && w && h) { dev->ActiveWidth = w; dev->ActiveHeight = h; }
    }
    /* Scanout stays on the NVKMS modeset done at init; pixel path goes through the miniport interface. */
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
    return (NTSTATUS)NvxVidPnRecommendMonitorModes(0, RecommendMonitorModes);
}

static NTSTATUS NVX_API NvxDxgkRecommendVidPnTopology(void *MiniportDeviceContext, void *RecommendVidPnTopology)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    long st;
    nvx_wddm_serial_puts("NVX-WDDM: RecommendVidPnTopology\n");
    st = NvxVidPnRecommendTopology(dev ? dev->DxgkInterface : 0, RecommendVidPnTopology);
    nvx_wddm_serial_puts("NVX-WDDM:   -> st=");
    nvx_wddm_serial_hex((uint32_t)st);
    nvx_wddm_serial_puts("\n");
    return (NTSTATUS)st;
}

static NTSTATUS NVX_API NvxDxgkGetScanLine(void *MiniportDeviceContext, void *GetScanLine)
{
    (void)MiniportDeviceContext;
    if (GetScanLine) NvxFillScanLine(GetScanLine);
    return STATUS_SUCCESS;
}

extern int NvxWddmSetPointerPosition(const void *a);
extern int NvxWddmSetPointerShape(const void *a);
static NTSTATUS NVX_API NvxDxgkSetPointerPosition(void *MiniportDeviceContext, void *SetPointerPosition)
{
    (void)MiniportDeviceContext;
    return SetPointerPosition ? (NTSTATUS)NvxWddmSetPointerPosition(SetPointerPosition) : STATUS_SUCCESS;
}

static NTSTATUS NVX_API NvxDxgkSetPointerShape(void *MiniportDeviceContext, void *SetPointerShape)
{
    (void)MiniportDeviceContext;
    return SetPointerShape ? (NTSTATUS)NvxWddmSetPointerShape(SetPointerShape) : STATUS_SUCCESS;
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

/* x86 is stdcall (the callee pops its arguments): every stub takes exactly what dxgkrnl pushes. */
static NTSTATUS NVX_API NvxLog_DispatchIoRequest(void *a0, void *a1, void *a2) { (void)a0; (void)a1; (void)a2; nvx_wddm_serial_puts("NVX-WDDM: DDI DispatchIoRequest\n"); return (NTSTATUS)0xC00000BBL; }
/* HwVidResetHw (src_driver/nvxmp.c) masks GPU interrupts and clears bus master,
 * like the upstream PCI shutdown handler. */
extern uint8_t NVX_API HwVidResetHw(void *ext, uint32_t cols, uint32_t rows) __attribute__((weak));

/* DxgkDdiSetPowerState(MiniportDeviceContext, DeviceUid, DevicePowerState,
 * ActionType): D3 with a shutdown/restart action is the last call before the
 * platform powers off or resets. */
static NTSTATUS NVX_API NvxDxgkSetPowerState(void *MiniportDeviceContext, uint32_t DeviceUid,
                                             uint32_t DevicePowerState, uint32_t ActionType)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)MiniportDeviceContext;
    (void)DeviceUid;
    nvx_wddm_serial_puts("NVX-WDDM: DDI SetPowerState\n");
    /* PowerDeviceD3 == 4; PowerActionShutdown/ShutdownReset/ShutdownOff == 6/7/8 */
    if (dev && DevicePowerState == 4 && ActionType >= 6 && ActionType <= 8 && HwVidResetHw) {
        nvx_wddm_serial_puts("NVX-WDDM: shutdown power state; quiescing GPU\n");
        (void)HwVidResetHw(dev->XddmExt, 0, 0);
    }
    return 0;
}
static NTSTATUS NVX_API NvxLog_NotifyAcpiEvent(void *a0, void *a1, void *a2, void *a3, void *a4) { (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; nvx_wddm_serial_puts("NVX-WDDM: DDI NotifyAcpiEvent\n"); return (NTSTATUS)0xC00000BBL; }
static NTSTATUS NVX_API NvxLog_ResetDevice(void *a0) { (void)a0; nvx_wddm_serial_puts("NVX-WDDM: DDI ResetDevice\n"); return 0; }
static NTSTATUS NVX_API NvxLog_QueryInterface(void *ctx, void *qi)
{
    /* QUERY_INTERFACE: const GUID *InterfaceType; USHORT Size, Version; ... */
    const uint8_t *g = qi ? *(const uint8_t *const *)qi : 0;
    (void)ctx;
    nvx_wddm_serial_puts("NVX-WDDM: DDI QueryInterface guid=");
    if (g) {
        nvx_wddm_serial_hex(*(const uint32_t *)g);
        nvx_wddm_serial_puts(" ");
        nvx_wddm_serial_hex(*(const uint64_t *)(g + 8));
    }
    nvx_wddm_serial_puts("\n");
    return (NTSTATUS)0xC00000BBL;
}
static NTSTATUS NVX_API NvxLog_ControlEtwLogging(void *a0, void *a1, void *a2) { (void)a0; (void)a1; (void)a2; nvx_wddm_serial_puts("NVX-WDDM: DDI ControlEtwLogging\n"); return 0; }
static NTSTATUS NVX_API NvxLog_GetStandardAllocationDriverData(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI GetStandardAllocationDriverData\n"); return 0; }
static NTSTATUS NVX_API NvxLog_AcquireSwizzlingRange(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI AcquireSwizzlingRange\n"); return 0; }
static NTSTATUS NVX_API NvxLog_ReleaseSwizzlingRange(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI ReleaseSwizzlingRange\n"); return 0; }
extern long NvxPreemptCommandQueue(void *, void *);
static NTSTATUS NVX_API NvxLog_PreemptCommand(void *a0, void *a1)
{
    NVX_WDDM_DEVICE *dev = (NVX_WDDM_DEVICE *)a0;
    return (NTSTATUS)NvxPreemptCommandQueue(dev ? dev->DxgkInterface : 0, a1);
}
static NTSTATUS NVX_API NvxLog_SetPalette(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI SetPalette\n"); return 0; }
static NTSTATUS NVX_API NvxLog_ResetFromTimeout(void *a0) { (void)a0; nvx_wddm_serial_puts("NVX-WDDM: DDI ResetFromTimeout\n"); return 0; }
static NTSTATUS NVX_API NvxLog_RestartFromTimeout(void *a0) { (void)a0; nvx_wddm_serial_puts("NVX-WDDM: DDI RestartFromTimeout\n"); return 0; }
static NTSTATUS NVX_API NvxLog_CollectDbgInfo(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI CollectDbgInfo\n"); return 0; }
static NTSTATUS NVX_API NvxLog_StopCapture(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI StopCapture\n"); return 0; }
static NTSTATUS NVX_API NvxLog_CreateOverlay(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI CreateOverlay\n"); return 0; }
static NTSTATUS NVX_API NvxLog_UpdateOverlay(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI UpdateOverlay\n"); return 0; }
static NTSTATUS NVX_API NvxLog_FlipOverlay(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI FlipOverlay\n"); return 0; }
static NTSTATUS NVX_API NvxLog_DestroyOverlay(void *a0) { (void)a0; nvx_wddm_serial_puts("NVX-WDDM: DDI DestroyOverlay\n"); return 0; }
extern long NvxRenderFill(void *);
static NTSTATUS NVX_API NvxLog_Render(void *a0, void *a1) { (void)a0; return (NTSTATUS)NvxRenderFill(a1); }
static NTSTATUS NVX_API NvxDxgkPresent(void *hContext, void *arg) { (void)hContext; return (NTSTATUS)NvxPresentFill(arg); }
static NTSTATUS NVX_API NvxLog_LinkDevice(void *a0, void *a1, void *a2) { (void)a0; (void)a1; (void)a2; nvx_wddm_serial_puts("NVX-WDDM: DDI LinkDevice\n"); return 0; }
static NTSTATUS NVX_API NvxLog_SetDisplayPrivateDriverFormat(void *a0, void *a1) { (void)a0; (void)a1; nvx_wddm_serial_puts("NVX-WDDM: DDI SetDisplayPrivateDriverFormat\n"); return 0; }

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
    initData.DxgkDdiDispatchIoRequest = (void *)NvxLog_DispatchIoRequest;
    initData.DxgkDdiSetPowerState = (void *)NvxDxgkSetPowerState;
    initData.DxgkDdiNotifyAcpiEvent = (void *)NvxLog_NotifyAcpiEvent;
    initData.DxgkDdiResetDevice = (void *)NvxLog_ResetDevice;
    initData.DxgkDdiUnload = (void *)NvxDxgkUnload;
    initData.DxgkDdiQueryInterface = (void *)NvxLog_QueryInterface;
    initData.DxgkDdiControlEtwLogging = (void *)NvxLog_ControlEtwLogging;
    initData.DxgkDdiQueryAdapterInfo = (void *)NvxDxgkQueryAdapterInfo;
    initData.DxgkDdiCreateDevice = (void *)NvxDxgkCreateDevice;
    initData.DxgkDdiDestroyDevice = (void *)NvxDxgkDestroyDevice;
    initData.DxgkDdiCreateAllocation = (void *)NvxDxgkCreateAllocation;
    initData.DxgkDdiDestroyAllocation = (void *)NvxDxgkDestroyAllocation;
    initData.DxgkDdiOpenAllocation = (void *)NvxDxgkOpenAllocation;
    initData.DxgkDdiCloseAllocation = (void *)NvxDxgkCloseAllocation;
    initData.DxgkDdiDescribeAllocation = (void *)NvxDxgkDescribeAllocation;
    initData.DxgkDdiGetStandardAllocationDriverData = (void *)NvxDxgkGetStdAlloc;
    initData.DxgkDdiAcquireSwizzlingRange = (void *)NvxLog_AcquireSwizzlingRange;
    initData.DxgkDdiReleaseSwizzlingRange = (void *)NvxLog_ReleaseSwizzlingRange;
    initData.DxgkDdiPatch = (void *)NvxDxgkPatch;
    initData.DxgkDdiCreateContext = (void *)NvxDxgkCreateContext;
    initData.DxgkDdiDestroyContext = (void *)NvxDxgkDestroyContext;
    initData.DxgkDdiSubmitCommand = (void *)NvxDxgkSubmitCommand;
    initData.DxgkDdiPreemptCommand = (void *)NvxLog_PreemptCommand;
    initData.DxgkDdiBuildPagingBuffer = (void *)NvxDxgkBuildPagingBuffer;
    initData.DxgkDdiSetPalette = (void *)NvxLog_SetPalette;
    initData.DxgkDdiResetFromTimeout = (void *)NvxLog_ResetFromTimeout;
    initData.DxgkDdiRestartFromTimeout = (void *)NvxLog_RestartFromTimeout;
    initData.DxgkDdiCollectDbgInfo = (void *)NvxLog_CollectDbgInfo;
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
    initData.DxgkDdiStopCapture = (void *)NvxLog_StopCapture;
    initData.DxgkDdiCreateOverlay = (void *)NvxLog_CreateOverlay;
    initData.DxgkDdiUpdateOverlay = (void *)NvxLog_UpdateOverlay;
    initData.DxgkDdiFlipOverlay = (void *)NvxLog_FlipOverlay;
    initData.DxgkDdiDestroyOverlay = (void *)NvxLog_DestroyOverlay;
    initData.DxgkDdiRender = (void *)NvxLog_Render;
    initData.DxgkDdiPresent = (void *)NvxDxgkPresent;
    initData.DxgkDdiLinkDevice = (void *)NvxLog_LinkDevice;
    initData.DxgkDdiSetDisplayPrivateDriverFormat = (void *)NvxLog_SetDisplayPrivateDriverFormat;
    initData.DxgkDdiSetPointerPosition = (void *)NvxDxgkSetPointerPosition;
    initData.DxgkDdiSetPointerShape = (void *)NvxDxgkSetPointerShape;

    nvx_wddm_serial_init();
    nvx_wddm_serial_puts("NVX-WDDM: DriverEntry image base=");
    #ifdef __i386__
    nvx_wddm_serial_hex((uint64_t)*(uint32_t *)((uint8_t *)DriverObject + 0x0C)); /* DRIVER_OBJECT.DriverStart */
#else
    nvx_wddm_serial_hex(*(uint64_t *)((uint8_t *)DriverObject + 0x18)); /* DRIVER_OBJECT.DriverStart */
#endif
    nvx_wddm_serial_puts("\n");
    if (nvx_openrm_prereserve_gsp_image)
        nvx_openrm_prereserve_gsp_image();
    if (NvxMiniportDriverEntry) {
        uint32_t mst = NvxMiniportDriverEntry(DriverObject, RegistryPath);
        nvx_wddm_serial_puts("NVX-WDDM: hosted miniport DriverEntry st=");
        nvx_wddm_serial_hex(mst);
        nvx_wddm_serial_puts("\n");
    }
    return NvxDxgkInitializeShim(DriverObject, RegistryPath, &initData);
}
