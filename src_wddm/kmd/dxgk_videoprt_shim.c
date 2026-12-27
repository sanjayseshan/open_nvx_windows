#include <stdint.h>
#include <stddef.h>

/*
 * videoprt.sys-over-dxgkrnl shim (x64 only for now).
 *
 * The unchanged XP/OpenRM miniport (nvxmp.c + OpenRM 535 + NVKMS) is linked into
 * the WDDM KMD. Its DriverEntry calls VideoPortInitialize; here that only
 * captures the HW_INITIALIZATION_DATA. The WDDM StartDevice then calls
 * NvxVpStartAdapter(), which runs HwFindAdapter/HwInitialize with a
 * VIDEO_PORT_CONFIG_INFO built from the dxgkrnl-provided resources. Every
 * VideoPort* service the miniport uses is implemented here on ntoskrnl and the
 * DXGKRNL_INTERFACE callbacks.
 */

typedef int32_t  NTSTATUS_T;
typedef uint64_t PA_T;

extern void *__stdcall ExAllocatePoolWithTag(uint32_t PoolType, size_t NumberOfBytes, uint32_t Tag);
extern void __stdcall ExFreePoolWithTag(void *P, uint32_t Tag);
extern void *__stdcall MmMapIoSpace(PA_T PhysicalAddress, size_t NumberOfBytes, uint32_t CacheType);
extern void __stdcall MmUnmapIoSpace(void *BaseAddress, size_t NumberOfBytes);
extern void *__stdcall MmAllocateContiguousMemory(size_t NumberOfBytes, PA_T HighestAcceptableAddress);
extern void __stdcall MmFreeContiguousMemory(void *BaseAddress);
extern PA_T __stdcall MmGetPhysicalAddress(void *BaseAddress);
extern void __stdcall KeStallExecutionProcessor(uint32_t Microseconds);
extern uint8_t __stdcall MmIsAddressValid(void *VirtualAddress);
extern uint64_t __stdcall KeQueryPerformanceCounter(uint64_t *PerformanceFrequency);
extern uint8_t __stdcall KeGetCurrentIrql(void);
extern void __stdcall KeInitializeEvent(void *Event, uint32_t Type, uint8_t State);
extern int32_t __stdcall KeSetEvent(void *Event, int32_t Increment, uint8_t Wait);
extern void __stdcall KeClearEvent(void *Event);
extern NTSTATUS_T __stdcall KeWaitForSingleObject(void *Object, uint32_t WaitReason, uint32_t WaitMode,
                                                  uint8_t Alertable, int64_t *Timeout);
#if defined(__i386__)
/* x86 ntoskrnl has no KeAcquireSpinLockRaiseToDpc export: the x86 kernel
 * routines are HAL fastcalls (wdm.h maps KeAcquireSpinLock onto them). */
extern uint8_t __attribute__((fastcall)) KfAcquireSpinLock(uint64_t *SpinLock);
extern void __attribute__((fastcall)) KfReleaseSpinLock(uint64_t *SpinLock, uint8_t NewIrql);
#define KeAcquireSpinLockRaiseToDpc(l) KfAcquireSpinLock(l)
#define KeReleaseSpinLock(l, i) KfReleaseSpinLock((l), (i))
#else
extern uint8_t __stdcall KeAcquireSpinLockRaiseToDpc(uint64_t *SpinLock);
extern void __stdcall KeReleaseSpinLock(uint64_t *SpinLock, uint8_t NewIrql);
#endif
extern void __stdcall KeInitializeDpc(void *Dpc, void *DeferredRoutine, void *DeferredContext);
extern uint8_t __stdcall KeInsertQueueDpc(void *Dpc, void *SystemArgument1, void *SystemArgument2);

static inline void KeInitializeSpinLock(uint64_t *SpinLock) { *SpinLock = 0; }
/* KUSER_SHARED_DATA.SystemTime (KSYSTEM_TIME { LowPart, High1Time, High2Time } at +0x14). */
static inline void KeQuerySystemTime(uint64_t *CurrentTime)
{
#if defined(__i386__)
    volatile uint32_t *t = (volatile uint32_t *)0xFFDF0014u;
    uint32_t hi, lo;
    do { hi = t[1]; lo = t[0]; } while (hi != t[2]);
    *CurrentTime = ((uint64_t)hi << 32) | lo;
#else
    *CurrentTime = *(volatile uint64_t *)0xFFFFF78000000014ULL;
#endif
}

extern NTSTATUS_T __stdcall PsCreateSystemThread(void **ThreadHandle, uint32_t DesiredAccess, void *ObjectAttributes,
                                                 void *ProcessHandle, void *ClientId, void *StartRoutine, void *StartContext);
extern NTSTATUS_T __stdcall PsTerminateSystemThread(NTSTATUS_T ExitStatus);
extern NTSTATUS_T __stdcall ZwClose(void *Handle);
extern NTSTATUS_T __stdcall KeDelayExecutionThread(uint32_t WaitMode, uint8_t Alertable, int64_t *Interval);

extern void nvx_wddm_serial_puts(const char *s);
extern void nvx_wddm_serial_hex(uint64_t v);

#define VP_NO_ERROR 0u
#define VP_ERROR_INVALID_PARAMETER 87u
#define VP_ERROR_NOT_FOUND 1168u

/* ------------------------------------------------------------------------ */
/* Captured miniport entry points                                            */
/* ------------------------------------------------------------------------ */

/* Prefix of VIDEO_HW_INITIALIZATION_DATA (src_driver/miniport.h). */
typedef struct _NVX_VP_HWINIT {
    uint32_t HwInitDataSize;
    uint32_t AdapterInterfaceType;
    uint32_t (__stdcall *HwFindAdapter)(void *Ext, void *Ctx, uint16_t *Arg, void *Cfg, uint8_t *Again);
    uint8_t  (__stdcall *HwInitialize)(void *Ext);
    uint8_t  (__stdcall *HwInterrupt)(void *Ext);
    uint8_t  (__stdcall *HwStartIO)(void *Ext, void *Vrp);
    uint32_t HwDeviceExtensionSize;
    /* the real structure continues; we keep a full copy below */
} NVX_VP_HWINIT;

static uint8_t g_HwInitRaw[512];
static NVX_VP_HWINIT *g_Hw;

typedef struct _NVX_VP_STATE {
    void *DxgkInterface;
    void *DeviceHandle;
    void *HwExt;
    uint32_t HwExtSize;
    /* translated resources */
    PA_T MemStart[8];
    uint32_t MemLen[8];
    uint32_t MemCount;
    uint32_t IntLevel;
    uint32_t IntVector;
    uint32_t Found;
    uint32_t Initialized;
} NVX_VP_STATE;

static NVX_VP_STATE g_Vp;
static void *g_Pdo;

uint32_t __stdcall VideoPortInitialize(void *Argument1, void *Argument2, void *HwInitializationData, void *HwContext)
{
    (void)Argument1;
    (void)Argument2;
    (void)HwContext;
    uint32_t sz = *(uint32_t *)HwInitializationData;
    if (sz > sizeof(g_HwInitRaw))
        sz = sizeof(g_HwInitRaw);
    for (uint32_t i = 0; i < sz; ++i)
        g_HwInitRaw[i] = ((uint8_t *)HwInitializationData)[i];
    g_Hw = (NVX_VP_HWINIT *)g_HwInitRaw;
    return VP_NO_ERROR;
}

/* ------------------------------------------------------------------------ */
/* DXGKRNL_INTERFACE callbacks used (offsets match dispmprt.h on x64)        */
/* ------------------------------------------------------------------------ */

/*
 * DXGKRNL_INTERFACE (x64): Size(4) Version(4) DeviceHandle(8) then the
 * callback table. The offsets below were taken from the documented member order
 * (DxgkCbEvictAllocation ... ) and are verified at runtime by the serial log.
 */
typedef struct _NVX_DXGK_DEVICE_INFO {
    void *MiniportDeviceContext;
    void *DeviceObject;
    void *PhysicalDeviceObject;
    uint16_t *DeviceRegistryPath;
    void *TranslatedResourceList; /* PCM_RESOURCE_LIST */
    void *AccessRangeList;
    uint32_t Reserved[16];
} NVX_DXGK_DEVICE_INFO;

typedef int32_t (__stdcall *PFN_DXGKCB_GETDEVICEINFO)(void *DeviceHandle, NVX_DXGK_DEVICE_INFO *Info);
typedef int32_t (__stdcall *PFN_DXGKCB_READDEVSPACE)(void *DeviceHandle, uint32_t DataType, void *Buffer,
                                                      uint32_t Offset, uint32_t Length, uint32_t *BytesRead);
typedef int32_t (__stdcall *PFN_DXGKCB_WRITEDEVSPACE)(void *DeviceHandle, uint32_t DataType, void *Buffer,
                                                       uint32_t Offset, uint32_t Length, uint32_t *BytesWritten);

/* DXGKRNL_INTERFACE: ULONG Size, ULONG Version, HANDLE DeviceHandle, then pointer-sized callbacks. */
#define DXGKRNL_CB(iface, idx) (((void **)((uint8_t *)(iface) + 8 + sizeof(void *)))[(idx)])
enum { /* same order as NVX_DXGKRNL_INTERFACE in nvx_wddm_vidpn.c */
    NVX_CB_EVAL_ACPI = 0, NVX_CB_GET_DEVICE_INFO, NVX_CB_INDICATE_CHILD_STATUS, NVX_CB_MAP_MEMORY,
    NVX_CB_QUEUE_DPC, NVX_CB_QUERY_SERVICES, NVX_CB_READ_DEVICE_SPACE, NVX_CB_SYNCHRONIZE_EXECUTION,
    NVX_CB_UNMAP_MEMORY, NVX_CB_WRITE_DEVICE_SPACE,
};

void NvxVpSetDxgkInterface(void *DxgkInterface, void *DeviceHandle, void *Pdo)
{
    g_Pdo = Pdo;
    g_Vp.DxgkInterface = DxgkInterface;
    g_Vp.DeviceHandle = DeviceHandle;
}

#pragma pack(push, 4) /* CM_RESOURCE_LIST structures are 4-byte packed */
/* CM_PARTIAL_RESOURCE_DESCRIPTOR: Type(1) Share(1) Flags(2) then union (16 bytes on x64, 12 on x86). */
typedef struct _NVX_CM_PARTIAL {
    uint8_t Type;
    uint8_t ShareDisposition;
    uint16_t Flags;
    union {
        struct { PA_T Start; uint32_t Length; } Generic;
        struct { uint32_t Level; uint32_t Vector; uintptr_t Affinity; } Interrupt;
        struct { uint16_t Group; uint16_t MessageCount; uint32_t Vector; uintptr_t Affinity; } MsgInterrupt;
        uint32_t Raw[3];
    } u;
} NVX_CM_PARTIAL;

typedef struct _NVX_CM_PARTIAL_LIST {
    uint16_t Version;
    uint16_t Revision;
    uint32_t Count;
    NVX_CM_PARTIAL Descriptors[1];
} NVX_CM_PARTIAL_LIST;

typedef struct _NVX_CM_FULL {
    uint32_t InterfaceType;
    uint32_t BusNumber;
    NVX_CM_PARTIAL_LIST PartialResourceList;
} NVX_CM_FULL;

typedef struct _NVX_CM_LIST {
    uint32_t Count;
    NVX_CM_FULL List[1];
} NVX_CM_LIST;

#pragma pack(pop)

static void LoadTranslatedResources(void)
{
    NVX_DXGK_DEVICE_INFO info;
    PFN_DXGKCB_GETDEVICEINFO fn;
    NVX_CM_LIST *rl;
    uint32_t i;

    for (i = 0; i < sizeof(info); ++i)
        ((uint8_t *)&info)[i] = 0;
    fn = (PFN_DXGKCB_GETDEVICEINFO)DXGKRNL_CB(g_Vp.DxgkInterface, NVX_CB_GET_DEVICE_INFO);
    if (!fn)
        return;
    if (fn(g_Vp.DeviceHandle, &info) < 0) {
        nvx_wddm_serial_puts("NVX-WDDM: DxgkCbGetDeviceInformation failed\n");
        return;
    }
    /* DXGK_DEVICE_INFO's exact layout is not in our headers; locate the
       PCM_RESOURCE_LIST by shape: Count==1, InterfaceType==PCIBus(5), sane partial count. */
    rl = NULL;
    for (i = 0; i < 12; ++i) {
        uint8_t *cand = ((uint8_t **)&info)[i];
        NVX_CM_LIST *c;
        /* kernel addresses only; some neighbouring fields are integers, so check the page too */
#if defined(__i386__)
        if ((uintptr_t)cand < 0x80000000u || !MmIsAddressValid(cand))
#else
        if ((uintptr_t)cand < 0xFFFF800000000000ULL || !MmIsAddressValid(cand))
#endif
            continue;
        c = (NVX_CM_LIST *)cand;
        if (c->Count == 1 && c->List[0].InterfaceType == 5 && c->List[0].PartialResourceList.Count >= 2 &&
            c->List[0].PartialResourceList.Count <= 32) {
            rl = c;
            nvx_wddm_serial_puts("NVX-WDDM: resource list at DXGK_DEVICE_INFO field ");
            nvx_wddm_serial_hex(i);
            nvx_wddm_serial_puts("\n");
            break;
        }
    }
    if (!rl) {
        nvx_wddm_serial_puts("NVX-WDDM: no PCM_RESOURCE_LIST found in DXGK_DEVICE_INFO\n");
        return;
    }
    if (rl->Count < 1)
        return;
    {
        NVX_CM_PARTIAL_LIST *pl = &rl->List[0].PartialResourceList;
        for (i = 0; i < pl->Count; ++i) {
            NVX_CM_PARTIAL *d = &pl->Descriptors[i];
            nvx_wddm_serial_puts("NVX-WDDM: res type=");
            nvx_wddm_serial_hex(d->Type);
            nvx_wddm_serial_puts(" start/lvl=");
            nvx_wddm_serial_hex(d->Type == 2 ? d->u.Interrupt.Level : d->u.Generic.Start);
            nvx_wddm_serial_puts(" len/vec=");
            nvx_wddm_serial_hex(d->Type == 2 ? d->u.Interrupt.Vector : d->u.Generic.Length);
            nvx_wddm_serial_puts("\n");
            if ((d->Type == 3 /* Memory */ || d->Type == 1 /* Port */) && g_Vp.MemCount < 8) {
                g_Vp.MemStart[g_Vp.MemCount] = d->u.Generic.Start;
                g_Vp.MemLen[g_Vp.MemCount] = d->u.Generic.Length;
                /* flag port ranges in the top bit of the length slot sidecar */
                if (d->Type == 1)
                    g_Vp.MemLen[g_Vp.MemCount] |= 0x80000000u;
                g_Vp.MemCount++;
            } else if (d->Type == 2) {
                g_Vp.IntLevel = d->u.Interrupt.Level;
                g_Vp.IntVector = d->u.Interrupt.Vector;
            }
        }
    }
}

/* ------------------------------------------------------------------------ */
/* Startup / entry-point bridging used by nvx_wddm_kmd.c                     */
/* ------------------------------------------------------------------------ */

/* Prefix of VIDEO_PORT_CONFIG_INFO (src_driver/miniport.h); 168 bytes is ample. */
static uint8_t g_CfgRaw[256];

static void NvxVpStartWorker(void);
extern void *g_NvxVpSecExt;
static int g_NvxSecReady;
extern unsigned g_NvxHeadCount;

/* Dual-view: after the primary is up, bring up the miniport's secondary extension and tell dxgkrnl child 1 is connected. */
static int NvxVpEnsureMode(uint32_t head, uint32_t w, uint32_t h);
extern void NvxRefreshAll(void);
int NvxVpQueueJob(void (*fn)(void *), void *ctx);
/* Modesets are slow (verbose NVKMS tracing); do them up front on the worker so the first Present does not outlive dxgkrnl's TDR timeout. */
extern int nvx_nvkms_vblank_register(unsigned head);
extern int nvx_nvkms_query_fb(unsigned long long out[4]);
extern void NvxVsyncRealRegistered(unsigned head);
/* Set once RM init, the modeset and the real NVKMS vblank hook are done. D3D contexts wait for it so that DWM never starts
 * before a real vblank source exists (a wait with no vblank times out and DWM gets disabled by the system after repeated exits). */
static uint64_t g_NvxReadyEvt[4];
static volatile int g_NvxReadyInit;
void NvxVpWaitReady(void)
{
    int64_t to = -2000000000LL; /* 200 s relative */
    NTSTATUS_T st;
    if (!g_NvxReadyInit || KeGetCurrentIrql() != 0) return;
    st = KeWaitForSingleObject(g_NvxReadyEvt, 0, 0, 0, &to);
    if (st != 0) nvx_wddm_serial_puts("NVX-WDDM: ready wait timed out\n");
}
static void NvxVpSignalReady(void) { if (g_NvxReadyInit) KeSetEvent(g_NvxReadyEvt, 0, 0); }
static void NvxVpModeJob(void *ctx)
{
    (void)ctx;
    NvxVpEnsureMode(0, 2560, 1440);
    if (g_NvxSecReady)
        NvxVpEnsureMode(1, 2560, 1440);
    {   /* hook NVKMS' real vblank callback to DXGK CRTC_VSYNC */
        unsigned h;
        for (h = 0; h < (g_NvxSecReady ? 2u : 1u); h++) {
            int rv = nvx_nvkms_vblank_register(h);
            if (rv > 0) NvxVsyncRealRegistered(h);
            else {
                nvx_wddm_serial_puts("NVX-WDDM: vblank registration failed, result="); nvx_wddm_serial_hex((unsigned long long)(long long)rv);
                nvx_wddm_serial_puts("\n");
            }
        }
    }
    {   /* real framebuffer size from RM (not yet reported as a DXGK segment: nothing backs it) */
        unsigned long long fb[4];
        if (nvx_nvkms_query_fb(fb)) {
            nvx_wddm_serial_puts("NVX-WDDM: RM FB ram_KiB="); nvx_wddm_serial_hex(fb[0]);
            nvx_wddm_serial_puts(" total_KiB="); nvx_wddm_serial_hex(fb[1]);
            nvx_wddm_serial_puts(" usable_KiB="); nvx_wddm_serial_hex(fb[2]);
            nvx_wddm_serial_puts(" bar1="); nvx_wddm_serial_hex(fb[3]); nvx_wddm_serial_puts("\n");
        } else nvx_wddm_serial_puts("NVX-WDDM: RM FB query failed\n");
    }
    NvxRefreshAll(); /* show the current primaries: flip to them in the VRAM segment (or upload them in the host-RAM fallback) */
    NvxVpSignalReady();
}

static void NvxVpBringUpSecondary(void)
{
    int i;
    for (i = 0; i < 20 && !g_NvxVpSecExt; ++i) { int64_t d = -5000000LL; KeDelayExecutionThread(0, 0, &d); }
    if (!g_NvxVpSecExt) { nvx_wddm_serial_puts("NVX-WDDM: no secondary display\n"); return; }
    {
        uint8_t ok = g_Hw->HwInitialize ? g_Hw->HwInitialize(g_NvxVpSecExt) : 1;
        nvx_wddm_serial_puts("NVX-WDDM: secondary HwInitialize ok="); nvx_wddm_serial_hex(ok); nvx_wddm_serial_puts("\n");
        if (!ok) return;
    }
    g_NvxSecReady = 1;
    g_NvxHeadCount = 2;
    if (g_Vp.DxgkInterface) {
        typedef long (__stdcall *IND)(void *, void *);
        struct { uint32_t Type; uint32_t ChildUid; uint32_t Connected; uint32_t pad[5]; } cs;
        long r;
        for (i = 0; i < 8; ++i) ((uint32_t *)&cs)[i] = 0;
        cs.Type = 1; /* StatusConnection */
        cs.ChildUid = 1;
        cs.Connected = 1;
        r = ((IND)DXGKRNL_CB(g_Vp.DxgkInterface, 2 /* IndicateChildStatus */))(g_Vp.DeviceHandle, &cs);
        nvx_wddm_serial_puts("NVX-WDDM: IndicateChildStatus(1) st="); nvx_wddm_serial_hex((unsigned)r); nvx_wddm_serial_puts("\n");
    }
}

static void __stdcall NvxVpInitThread(void *Ctx)
{
    int64_t delay = -40000000LL; /* 4 s: let dxgkrnl connect the interrupt */
    uint8_t ok;
    (void)Ctx;
    NvxVpStartWorker();
    KeDelayExecutionThread(0, 0, &delay);
    nvx_wddm_serial_puts("NVX-WDDM: running deferred HwInitialize\n");
    g_Vp.Initialized = 1; /* ISR may fire during RM's interrupt self-test */
    ok = g_Hw->HwInitialize ? g_Hw->HwInitialize(g_Vp.HwExt) : 1;
    nvx_wddm_serial_puts("NVX-WDDM: HwInitialize ok=");
    nvx_wddm_serial_hex(ok);
    nvx_wddm_serial_puts("\n");
    if (!ok) {
        g_Vp.Initialized = 0;
        NvxVpSignalReady();
    } else {
        NvxVpBringUpSecondary();
        NvxVpQueueJob(NvxVpModeJob, 0);
    }
    PsTerminateSystemThread(0);
}

uint32_t NvxVpStartAdapter(void)
{
    uint32_t st;
    uint8_t again = 0;
    uint32_t i;

    KeInitializeEvent(g_NvxReadyEvt, 0 /* NotificationEvent */, 0);
    g_NvxReadyInit = 1;
    if (!g_Hw || !g_Hw->HwFindAdapter) {
        nvx_wddm_serial_puts("NVX-WDDM: miniport did not register (VideoPortInitialize not called)\n");
        return (uint32_t)0xC0000001u;
    }
    LoadTranslatedResources();
    g_Vp.HwExtSize = g_Hw->HwDeviceExtensionSize;
    g_Vp.HwExt = ExAllocatePoolWithTag(0 /* NonPagedPool */, g_Vp.HwExtSize, 'xvNx');
    if (!g_Vp.HwExt)
        return (uint32_t)0xC000009Au;
    for (i = 0; i < g_Vp.HwExtSize; ++i)
        ((uint8_t *)g_Vp.HwExt)[i] = 0;
    for (i = 0; i < sizeof(g_CfgRaw); ++i)
        g_CfgRaw[i] = 0;
    {
        uint32_t *cfg = (uint32_t *)g_CfgRaw;
        cfg[0] = 0xA8;       /* Length (nominal) */
        cfg[1] = 0;          /* SystemIoBusNumber */
        cfg[2] = 5;          /* AdapterInterfaceType = PCIBus */
        cfg[3] = g_Vp.IntLevel;
        cfg[4] = g_Vp.IntVector;
    }
    nvx_wddm_serial_puts("NVX-WDDM: calling miniport HwFindAdapter\n");
    st = g_Hw->HwFindAdapter(g_Vp.HwExt, NULL, NULL, g_CfgRaw, &again);
    nvx_wddm_serial_puts("NVX-WDDM: HwFindAdapter st=");
    nvx_wddm_serial_hex(st);
    nvx_wddm_serial_puts("\n");
    if (st != VP_NO_ERROR)
        return st;
    g_Vp.Found = 1;
    /*
     * RmInitAdapter verifies that the GPU interrupt actually fires, but dxgkrnl
     * only connects the ISR after DxgkDdiStartDevice returns. Run HwInitialize
     * from a system thread once StartDevice has completed.
     */
    {
        void *h = NULL;
        NTSTATUS_T pst = PsCreateSystemThread(&h, 0x1FFFFF, NULL, NULL, NULL, (void *)NvxVpInitThread, NULL);
        nvx_wddm_serial_puts("NVX-WDDM: deferred HwInitialize thread st=");
        nvx_wddm_serial_hex((uint32_t)pst);
        nvx_wddm_serial_puts("\n");
        if (pst < 0)
            return (uint32_t)pst;
        if (h)
            ZwClose(h);
    }
    return 0;
}


/* ------------------------------------------------------------------------ */
/* Present worker: runs jobs at PASSIVE_LEVEL and uploads pixels to scanout   */
/* through the miniport's own IOCTLs (QUERY_AVAIL_MODES / SET_CURRENT_MODE /   */
/* MAP_VIDEO_MEMORY / SCANOUT_UPLOAD), i.e. the XDDM interface.               */
/* ------------------------------------------------------------------------ */
uint32_t NvxVpStartIo(void *Vrp);
/* Must match the miniport's STATUS_BLOCK: Information is pointer-sized, so on
 * x86 it sits at offset 4, not at the 8 a uint64_t would take. */
typedef struct { uint32_t Status; uintptr_t Information; } NVX_SB;
typedef struct { uint32_t IoControlCode; NVX_SB *StatusBlock; void *In; uint32_t InLen; void *Out; uint32_t OutLen; } NVX_VRP;
#define NVX_IOCTL_QUERY_AVAIL_MODES 0x00230400u
#define NVX_IOCTL_SET_CURRENT_MODE  0x0023040Cu
#define NVX_IOCTL_MAP_VIDEO_MEMORY  0x00230458u
#define NVX_IOCTL_SCANOUT_UPLOAD    0x00230874u
#define NVX_UPLOAD_MAX 0xF000u

typedef struct { void (*Fn)(void *); void *Ctx; } NVX_JOB;
#define NVX_JOBQ 256
static NVX_JOB g_JobQ[NVX_JOBQ];
static uint32_t g_JobHead, g_JobTail;
static uint64_t g_JobLock;
static uint64_t g_JobEvent[4];
static int g_WorkerStarted;

uint32_t NvxVpStartIoHead(uint32_t head, void *Vrp);
static volatile uint32_t g_IoHead, g_IoActive, g_IoSeq;
static volatile uint32_t g_NvxVpPollOn = 1;
/* XP VideoPort serializes miniport StartIo calls; WDDM escapes from user threads
 * (the nouveau winsys) now race the worker thread, so do the same here with a
 * synchronization event used as a lock (PASSIVE_LEVEL callers only). */
static uint64_t g_IoLockEvt[4];
static volatile long g_IoLockInit;
static void NvxVpIoLock(int *held)
{
    *held = 0;
    if (KeGetCurrentIrql() != 0) return;
    if (__sync_val_compare_and_swap(&g_IoLockInit, 0, 1) == 0) {
        KeInitializeEvent(g_IoLockEvt, 1 /* SynchronizationEvent */, 1);
        __sync_synchronize();
        g_IoLockInit = 2;
    }
    while (g_IoLockInit != 2) ;
    KeWaitForSingleObject(g_IoLockEvt, 0, 0, 0, 0);
    *held = 1;
}
static void NvxVpIoUnlock(int held) { if (held) KeSetEvent(g_IoLockEvt, 0, 0); }

static uint32_t NvxVpIoctl(uint32_t head, uint32_t code, void *in, uint32_t inLen, void *out, uint32_t outLen, uint64_t *info)
{
    NVX_SB sb = {0, 0};
    NVX_VRP v = { code, &sb, in, inLen, out, outLen };
    uint32_t ok;
    int held;
    NvxVpIoLock(&held);
    g_IoHead = head; g_IoActive = code; g_IoSeq++;
    ok = NvxVpStartIoHead(head, &v);
    g_IoActive = 0;
    NvxVpIoUnlock(held);
    if (info) *info = sb.Information;
    return ok ? sb.Status : 0xFFFFFFFFu;
}

/* Miniport 3D / OpenRM RMAPI IOCTL for the UMD's nouveau winsys (DxgkDdiEscape).
 * Runs in the calling process context, as XP's EngDeviceIoControl does, so
 * MAP_BUFFER / RMAPI maps land in that process. Returns the NTSTATUS. */
uint32_t NvxVp3dIoctl(uint32_t code, void *buf, uint32_t inLen, uint32_t outLen, uint64_t *info)
{
    NvxVpWaitReady();
    return NvxVpIoctl(0, code, inLen ? buf : 0, inLen, outLen ? buf : 0, outLen, info);
}

/* WDDM VRAM segment under the OpenRM client (IOCTL_NVX_WDDM_SEGMENT = 0x2308c0). */
typedef struct { uint64_t Bytes, CpuVa, GpuVa, BarOffset; uint32_t Client, Memory; } NVX_VP_SEGMENT;
int NvxVpSegmentAlloc(uint64_t bytes, void **cpu, uint32_t *client, uint32_t *memory)
{
    NVX_VP_SEGMENT s;
    uint64_t info = 0;
    uint32_t st;
    s.Bytes = bytes; s.CpuVa = s.GpuVa = s.BarOffset = 0; s.Client = s.Memory = 0;
    st = NvxVpIoctl(0, 0x002308C0u, &s, sizeof(s), &s, sizeof(s), &info);
    if (st || !s.CpuVa || !s.Memory) return 0;
    *cpu = (void *)(uintptr_t)s.CpuVa; *client = s.Client; *memory = s.Memory;
    return 1;
}

static uint32_t g_ScanWa[2], g_ScanHa[2], g_ScanStridea[2];

static int NvxVpEnsureMode(uint32_t head, uint32_t w, uint32_t h)
{
    uint8_t *modes; uint64_t bytes = 0; uint32_t i, n;
    uint32_t mode, st;
    uint8_t mem[64];
    if (g_ScanWa[head] == w && g_ScanHa[head] == h) return 1;
    modes = (uint8_t *)ExAllocatePoolWithTag(0, 80 * 64, 'mdNx');
    if (!modes) return 0;
    st = NvxVpIoctl(head, NVX_IOCTL_QUERY_AVAIL_MODES, 0, 0, modes, 80 * 64, &bytes);
    if (st) { ExFreePoolWithTag(modes, 'mdNx'); return 0; }
    n = (uint32_t)(bytes / 80);
    mode = 0xFFFFFFFFu;
    if (n == 0) { ExFreePoolWithTag(modes, 'mdNx'); return 0; }
    nvx_wddm_serial_puts("NVX-WDDM: avail modes bytes="); nvx_wddm_serial_hex(bytes); nvx_wddm_serial_puts(" n="); nvx_wddm_serial_hex(n); nvx_wddm_serial_puts("\n");
    for (i = 0; i < n && i < 24; i++) {
        uint32_t *m = (uint32_t *)(modes + 80 * i);
        nvx_wddm_serial_puts("NVX-WDDM:   mode idx="); nvx_wddm_serial_hex(m[1]);
        nvx_wddm_serial_puts(" wh="); nvx_wddm_serial_hex(((uint64_t)m[2] << 32) | m[3]);
        nvx_wddm_serial_puts(" bpp="); nvx_wddm_serial_hex(m[6]); nvx_wddm_serial_puts("\n");
    }
    for (i = 0; i < n; i++) {
        uint32_t *m = (uint32_t *)(modes + 80 * i);
        if (m[2] == w && m[3] == h && m[6] == 32) { mode = m[1]; g_ScanStridea[head] = m[4]; break; }
    }
    ExFreePoolWithTag(modes, 'mdNx');
    if (mode == 0xFFFFFFFFu) {
        nvx_wddm_serial_puts("NVX-WDDM: scanout mode not found\n");
        return 0;
    }
    st = NvxVpIoctl(head, NVX_IOCTL_SET_CURRENT_MODE, &mode, 4, 0, 0, 0);
    nvx_wddm_serial_puts("NVX-WDDM: SET_CURRENT_MODE st="); nvx_wddm_serial_hex(st); nvx_wddm_serial_puts("\n");
    if (st) return 0;
    for (i = 0; i < sizeof(mem); i++) mem[i] = 0;
    st = NvxVpIoctl(head, NVX_IOCTL_MAP_VIDEO_MEMORY, mem, 8, mem + 16, 32, 0);
    nvx_wddm_serial_puts("NVX-WDDM: MAP_VIDEO_MEMORY st="); nvx_wddm_serial_hex(st); nvx_wddm_serial_puts("\n");
    if (st) return 0;
    g_ScanWa[head] = w; g_ScanHa[head] = h;
    return 1;
}

#define NVX_IOCTL_WDDM_SEGCOPY      0x002308C8u
/* Copy-engine rectangle copy inside the VRAM segment (NVX_WDDM_SEGCOPY). Returns 1 when done. */
int NvxVpSegmentCopy2(unsigned long long dstOff, unsigned long long srcOff, unsigned pitch, unsigned srcPitch, unsigned bytesPerLine, unsigned lines)
{
    struct { uint64_t Dst, Src; uint32_t Pitch, Bpl, Lines, Reserved; } c;
    uint64_t info = 0;
    c.Dst = dstOff; c.Src = srcOff; c.Pitch = pitch; c.Bpl = bytesPerLine; c.Lines = lines; c.Reserved = srcPitch;
    return NvxVpIoctl(0, NVX_IOCTL_WDDM_SEGCOPY, &c, sizeof(c), 0, 0, &info) == VP_NO_ERROR;
}

int NvxVpSegmentCopy(unsigned long long dstOff, unsigned long long srcOff, unsigned pitch, unsigned bytesPerLine, unsigned lines)
{
    return NvxVpSegmentCopy2(dstOff, srcOff, pitch, 0, bytesPerLine, lines);
}

#define NVX_IOCTL_WDDM_FLIP         0x00230878u
/* Scans head `head` out in place from `off` inside the RM video-memory object backing the memory segment (miniport IOCTL_NVX_WDDM_FLIP:
 * NVKMS register-surface + NVKMS_IOCTL_FLIP). Returns 1 on success. Passive level (worker thread). */
uint32_t NvxVpFlip(uint32_t head, uint32_t client, uint32_t mem, uint64_t memBytes, uint64_t off, uint32_t pitch, uint32_t w, uint32_t h)
{
    struct { uint32_t RmClient, RmMemory; uint64_t MemoryBytes, Offset; uint32_t Pitch, Width, Height, Display; } f;
    uint32_t st;
    if (head > 1 || !NvxVpEnsureMode(head, w, h)) return 0;
    f.RmClient = client; f.RmMemory = mem; f.MemoryBytes = memBytes; f.Offset = off;
    f.Pitch = pitch; f.Width = w; f.Height = h; f.Display = head;
    st = NvxVpIoctl(head, NVX_IOCTL_WDDM_FLIP, &f, sizeof(f), 0, 0, 0);
    if (st) { nvx_wddm_serial_puts("NVX-WDDM: flip failed st="); nvx_wddm_serial_hex(st); nvx_wddm_serial_puts("\n"); }
    return st == 0;
}

/* Uploads rows [top,bottom) of a linear surface (pitch bytes/row) to the RM scanout surface. */
uint32_t NvxVpScanoutUpload(uint32_t head, uint32_t w, uint32_t h, const uint8_t *base, uint32_t pitch, uint32_t top, uint32_t bottom)
{
    static uint8_t *buf;
    uint64_t off, end, total;
    uint32_t st = 0, chunks = 0;
    if (head > 1 || !NvxVpEnsureMode(head, w, h)) return 0;
    if (bottom > h) bottom = h;
    if (top >= bottom || pitch != g_ScanStridea[head]) return 0;
    if (!buf) buf = (uint8_t *)ExAllocatePoolWithTag(0, NVX_UPLOAD_MAX + 16, 'upNx');
    if (!buf) return 0;
    off = (uint64_t)top * pitch; end = (uint64_t)bottom * pitch; total = end - off;
    (void)total;
    while (off < end) {
        uint32_t n = (uint32_t)((end - off) > NVX_UPLOAD_MAX ? NVX_UPLOAD_MAX : (end - off));
        uint32_t i;
        *(uint64_t *)buf = off; *(uint32_t *)(buf + 8) = n; *(uint32_t *)(buf + 12) = 0;
        for (i = 0; i < n; i++) buf[16 + i] = base[off + i];
        st = NvxVpIoctl(head, NVX_IOCTL_SCANOUT_UPLOAD, buf, 16 + n, 0, 0, 0);
        if (st) break;
        off += n; chunks++;
    }
    {
        static uint32_t count;
        if (count < 4 || st) {
            nvx_wddm_serial_puts("NVX-WDDM: scanout upload chunks="); nvx_wddm_serial_hex(chunks);
            nvx_wddm_serial_puts(" st="); nvx_wddm_serial_hex(st); nvx_wddm_serial_puts("\n");
        }
        count++;
    }
    return st == 0;
}

static void __stdcall NvxVpWorker(void *Ctx)
{
    (void)Ctx;
    for (;;) {
        NVX_JOB j; uint8_t irql; int have = 0;
        KeWaitForSingleObject(g_JobEvent, 0, 0, 0, 0);
        for (;;) {
            irql = KeAcquireSpinLockRaiseToDpc(&g_JobLock);
            if (g_JobHead != g_JobTail) { j = g_JobQ[g_JobTail % NVX_JOBQ]; g_JobTail++; have = 1; } else have = 0;
            KeReleaseSpinLock(&g_JobLock, irql);
            if (!have) break;
            j.Fn(j.Ctx);
        }
    }
}

/* Returns 1 if queued. May be called at DISPATCH_LEVEL. */
int NvxVpQueueJob(void (*fn)(void *), void *ctx)
{
    uint8_t irql; int ok = 0;
    if (!g_WorkerStarted) return 0;
    irql = KeAcquireSpinLockRaiseToDpc(&g_JobLock);
    if (g_JobHead - g_JobTail < NVX_JOBQ) { g_JobQ[g_JobHead % NVX_JOBQ].Fn = fn; g_JobQ[g_JobHead % NVX_JOBQ].Ctx = ctx; g_JobHead++; ok = 1; }
    KeReleaseSpinLock(&g_JobLock, irql);
    if (ok) KeSetEvent(g_JobEvent, 0, 0);
    return ok;
}

extern void NvxPollTick(void);
static void __stdcall NvxVpPoll(void *Ctx)
{
    (void)Ctx;
    for (;;) {
        int64_t d = -1000000LL; /* 100 ms */
        KeDelayExecutionThread(0, 0, &d);
        if (g_NvxVpPollOn)
            NvxPollTick();
    }
}


/* Watchdog: reports a miniport IOCTL that never returns, or a stalled present queue. */
static void __stdcall NvxVpWatchdog(void *Ctx)
{
    uint32_t lastSeq = 0, lastTail = 0, rep = 0;
    (void)Ctx;
    for (;;) {
        int64_t d = -30000000LL; /* 3 s */
        KeDelayExecutionThread(0, 0, &d);
        if (g_IoActive && g_IoSeq == lastSeq && rep < 8) {
            nvx_wddm_serial_puts("NVX-WDDM: WATCHDOG stuck ioctl code="); nvx_wddm_serial_hex(g_IoActive);
            nvx_wddm_serial_puts(" head="); nvx_wddm_serial_hex(g_IoHead); nvx_wddm_serial_puts("\n");
            rep++;
        } else if (!g_IoActive && g_JobHead != g_JobTail && g_JobTail == lastTail && rep < 8) {
            nvx_wddm_serial_puts("NVX-WDDM: WATCHDOG job queue stalled depth="); nvx_wddm_serial_hex(g_JobHead - g_JobTail); nvx_wddm_serial_puts("\n");
            rep++;
        }
        lastSeq = g_IoSeq; lastTail = g_JobTail;
    }
}

static void NvxVpStartWorker(void)
{
    void *h = 0;
    if (g_WorkerStarted) return;
    KeInitializeSpinLock(&g_JobLock);
    KeInitializeEvent(g_JobEvent, 1 /* SynchronizationEvent */, 0);
    g_WorkerStarted = 1;
    if (PsCreateSystemThread(&h, 0x1FFFFF, NULL, NULL, NULL, (void *)NvxVpWorker, NULL) < 0) { g_WorkerStarted = 0; return; }
    if (h) ZwClose(h);
    h = 0;
    if (PsCreateSystemThread(&h, 0x1FFFFF, NULL, NULL, NULL, (void *)NvxVpWatchdog, NULL) >= 0 && h) ZwClose(h);
    h = 0;
    if (PsCreateSystemThread(&h, 0x1FFFFF, NULL, NULL, NULL, (void *)NvxVpPoll, NULL) >= 0 && h) ZwClose(h);
}

void *NvxVpDeviceExtension(void) { return g_Vp.HwExt; }

uint8_t NvxVpInterrupt(void)
{
    if (g_Vp.Initialized && g_Hw && g_Hw->HwInterrupt)
        return g_Hw->HwInterrupt(g_Vp.HwExt);
    return 0;
}

uint32_t NvxVpStartIoHead(uint32_t head, void *Vrp)
{
    if (head == 1) {
        if (g_Vp.Initialized && g_Hw && g_Hw->HwStartIO && g_NvxVpSecExt && g_NvxSecReady)
            return g_Hw->HwStartIO(g_NvxVpSecExt, Vrp);
        return 0;
    }
    return NvxVpStartIo(Vrp);
}

uint32_t NvxVpStartIo(void *Vrp)
{
    if (g_Vp.Initialized && g_Hw && g_Hw->HwStartIO)
        return g_Hw->HwStartIO(g_Vp.HwExt, Vrp);
    return 1;
}

/* ------------------------------------------------------------------------ */
/* VideoPort services                                                        */
/* ------------------------------------------------------------------------ */

void __stdcall VideoPortZeroMemory(void *Destination, uint32_t Length)
{
    uint8_t *p = (uint8_t *)Destination;
    for (uint32_t i = 0; i < Length; ++i)
        p[i] = 0;
}

void __stdcall VideoPortMoveMemory(void *Destination, const void *Source, uint32_t Length)
{
    uint8_t *dst = (uint8_t *)Destination;
    const uint8_t *src = (const uint8_t *)Source;
    if (dst <= src || dst >= src + Length) {
        for (uint32_t i = 0; i < Length; ++i)
            dst[i] = src[i];
    } else {
        for (uint32_t i = Length; i > 0; --i)
            dst[i - 1] = src[i - 1];
    }
}

void *__stdcall VideoPortGetDeviceBase(void *HwDeviceExtension, PA_T IoAddress, uint32_t NumberOfUchars, uint8_t InIoSpace)
{
    (void)HwDeviceExtension;
    if (InIoSpace & 1)
        return (void *)(uintptr_t)IoAddress; /* port number */
    return MmMapIoSpace(IoAddress, NumberOfUchars, 0 /* MmNonCached */);
}

void __stdcall VideoPortFreeDeviceBase(void *HwDeviceExtension, void *MappedAddress)
{
    (void)HwDeviceExtension;
    (void)MappedAddress; /* length unknown; leaked until unload */
}

/* User-mode mappings, as XP's videoprt makes them: a view of
 * \Device\PhysicalMemory in the calling process. Process teardown removes any
 * view a client leaves behind. NVK maps its BAR1 buffers this way. */
typedef struct {
    uint16_t Length, MaximumLength;
    const uint16_t *Buffer;
} NVX_USTR;
typedef struct {
    uint32_t Length;
    void *RootDirectory;
    NVX_USTR *ObjectName;
    uint32_t Attributes;
    void *SecurityDescriptor, *SecurityQualityOfService;
} NVX_OBJATTR;
extern int32_t __stdcall ZwOpenSection(void **Handle, uint32_t Access, NVX_OBJATTR *Attributes);
extern int32_t __stdcall ZwMapViewOfSection(void *Section, void *Process, void **Base, uintptr_t ZeroBits,
                                            size_t CommitSize, int64_t *Offset, size_t *ViewSize,
                                            uint32_t Inherit, uint32_t AllocationType, uint32_t Protect);
extern int32_t __stdcall ZwUnmapViewOfSection(void *Process, void *Base);
extern int32_t __stdcall ZwClose(void *Handle);
#define NVX_CURRENT_PROCESS ((void *)(intptr_t)-1)

static void *nvx_map_user_physical(uint64_t physical, uint32_t length, int writeCombined)
{
    static const uint16_t name[] = L"\\Device\\PhysicalMemory";
    NVX_USTR ustr = { sizeof(name) - 2, sizeof(name), name };
    NVX_OBJATTR attr = { sizeof(attr), NULL, &ustr,
                         0x40 /* case insensitive */ | 0x200 /* kernel handle */, NULL, NULL };
    void *section = NULL, *base = NULL;
    uint32_t delta = (uint32_t)(physical & 0xffffULL); /* views start on 64 KiB */
    int64_t offset = (int64_t)(physical - delta);
    size_t size = (size_t)length + delta;
    int32_t st;

    if (!length || ZwOpenSection(&section, 0x6 /* map read|write */, &attr) < 0)
        return NULL;
    st = ZwMapViewOfSection(section, NVX_CURRENT_PROCESS, &base, 0, size, &offset, &size,
                            2 /* ViewUnmap */, 0,
                            0x04 /* RW */ | (writeCombined ? 0x400u : 0x200u /* no cache */));
    ZwClose(section);
    if (st < 0 || !base) {
        nvx_wddm_serial_puts("NVX-WDDM: user map failed status=");
        nvx_wddm_serial_hex((uint32_t)st);
        nvx_wddm_serial_puts("\n");
        return NULL;
    }
    return (uint8_t *)base + delta;
}

uint32_t __stdcall VideoPortMapMemory(void *HwDeviceExtension, PA_T PhysicalAddress, uint32_t *Length,
                                      uint32_t *InIoSpace, void **VirtualAddress)
{
    (void)HwDeviceExtension;
    if (!VirtualAddress || !Length)
        return VP_ERROR_INVALID_PARAMETER;
    /* Bit 0x1 = in I/O space; 0x2 = user mode; 0x4 = dense; 0x8 = write combined. */
    if (InIoSpace && (*InIoSpace & 0x2)) {
        *VirtualAddress = nvx_map_user_physical(PhysicalAddress, *Length,
                                                (*InIoSpace & 0x8) != 0);
        return *VirtualAddress ? VP_NO_ERROR : VP_ERROR_INVALID_PARAMETER;
    }
    *VirtualAddress = MmMapIoSpace(PhysicalAddress, *Length, (InIoSpace && (*InIoSpace & 0x8)) ? 2 /* WC */ : 0);
    return *VirtualAddress ? VP_NO_ERROR : VP_ERROR_INVALID_PARAMETER;
}

uint32_t __stdcall VideoPortUnmapMemory(void *HwDeviceExtension, void *VirtualAddress, void *ProcessHandle)
{
    (void)HwDeviceExtension;
    (void)ProcessHandle;
    /* Kernel mappings stay (length unknown); user views are removed from the
       current process, which the caller has attached to. */
    if (VirtualAddress && (uintptr_t)VirtualAddress <
            (sizeof(void *) == 8 ? (uintptr_t)0x0000800000000000ULL : (uintptr_t)0x80000000UL))
        return ZwUnmapViewOfSection(NVX_CURRENT_PROCESS, VirtualAddress) < 0 ?
                   VP_ERROR_INVALID_PARAMETER : VP_NO_ERROR;
    return VP_NO_ERROR;
}

uint32_t __stdcall VideoPortGetBusData(void *HwDeviceExtension, uint32_t BusDataType, uint32_t SlotNumber,
                                       void *Buffer, uint32_t Offset, uint32_t Length)
{
    PFN_DXGKCB_READDEVSPACE fn;
    uint32_t got = 0;
    (void)HwDeviceExtension;
    (void)BusDataType;
    (void)SlotNumber;
    if (!g_Vp.DxgkInterface)
        return 0;
    fn = (PFN_DXGKCB_READDEVSPACE)DXGKRNL_CB(g_Vp.DxgkInterface, NVX_CB_READ_DEVICE_SPACE);
    if (!fn)
        return 0;
    {
        int32_t st = fn(g_Vp.DeviceHandle, 0 /* DXGK_WHICHSPACE_CONFIG */, Buffer, Offset, Length, &got);
        if (st < 0) {
            nvx_wddm_serial_puts("NVX-WDDM: ReadDeviceSpace failed status=");
            nvx_wddm_serial_hex((uint32_t)st);
            nvx_wddm_serial_puts("\n");
            return 0;
        }
    }
    return got;
}

uint32_t __stdcall VideoPortSetBusData(void *HwDeviceExtension, uint32_t BusDataType, uint32_t SlotNumber,
                                       void *Buffer, uint32_t Offset, uint32_t Length)
{
    PFN_DXGKCB_WRITEDEVSPACE fn;
    uint32_t got = 0;
    (void)HwDeviceExtension;
    (void)BusDataType;
    (void)SlotNumber;
    if (!g_Vp.DxgkInterface)
        return 0;
    fn = (PFN_DXGKCB_WRITEDEVSPACE)DXGKRNL_CB(g_Vp.DxgkInterface, NVX_CB_WRITE_DEVICE_SPACE);
    if (!fn)
        return 0;
    if (fn(g_Vp.DeviceHandle, 0, Buffer, Offset, Length, &got) < 0)
        return 0;
    return got;
}

void VideoPortDebugPrint(uint32_t DebugPrintLevel, const char *DebugMessage, ...)
{
    (void)DebugPrintLevel;
    (void)DebugMessage;
}

uint32_t __stdcall VideoPortVerifyAccessRanges(void *HwDeviceExtension, uint32_t NumAccessRanges, void *AccessRanges)
{
    (void)HwDeviceExtension;
    (void)NumAccessRanges;
    (void)AccessRanges;
    return VP_NO_ERROR;
}

/* VIDEO_ACCESS_RANGE: PHYSICAL_ADDRESS(8) ULONG(4) 4xUCHAR = 16 bytes. */
typedef struct _NVX_VP_ACCESS_RANGE {
    PA_T RangeStart;
    uint32_t RangeLength;
    uint8_t RangeInIoSpace;
    uint8_t RangeVisible;
    uint8_t RangeShareable;
    uint8_t RangePassiveDecode;
} NVX_VP_ACCESS_RANGE;

uint32_t __stdcall VideoPortGetAccessRanges(void *HwDeviceExtension, uint32_t NumRequestedResources,
                                            void *RequestedResources, uint32_t NumAccessRanges,
                                            void *AccessRanges, void *VendorId, void *DeviceId, uint32_t *Slot)
{
    NVX_VP_ACCESS_RANGE *r = (NVX_VP_ACCESS_RANGE *)AccessRanges;
    uint32_t i;
    (void)HwDeviceExtension;
    (void)NumRequestedResources;
    (void)RequestedResources;
    (void)VendorId;
    (void)DeviceId;
    if (Slot)
        *Slot = 0;
    for (i = 0; i < g_Vp.MemCount && i < NumAccessRanges; ++i) {
        r[i].RangeStart = g_Vp.MemStart[i];
        r[i].RangeLength = g_Vp.MemLen[i] & 0x7FFFFFFFu;
        r[i].RangeInIoSpace = (g_Vp.MemLen[i] & 0x80000000u) ? 1 : 0;
        r[i].RangeVisible = 1;
        r[i].RangeShareable = 0;
        r[i].RangePassiveDecode = 0;
    }
    return g_Vp.MemCount ? VP_NO_ERROR : VP_ERROR_NOT_FOUND;
}

/* DPC bridge: a small pool of KDPCs, one per in-flight request. */
#define NVX_VP_DPC_SLOTS 16
typedef struct _NVX_VP_DPC {
    uint8_t Kdpc[128];
    void (__stdcall *Routine)(void *Ext, void *Ctx);
    void *Ctx;
    volatile int32_t Busy;
} NVX_VP_DPC;
static NVX_VP_DPC g_Dpcs[NVX_VP_DPC_SLOTS];
static uint8_t g_DpcInit;

static void __stdcall NvxVpDpcTrampoline(void *Dpc, void *DeferredContext, void *Arg1, void *Arg2)
{
    NVX_VP_DPC *d = (NVX_VP_DPC *)DeferredContext;
    (void)Dpc;
    (void)Arg1;
    (void)Arg2;
    d->Routine(g_Vp.HwExt, d->Ctx);
    d->Busy = 0;
}

uint8_t __stdcall VideoPortQueueDpc(void *HwDeviceExtension, void *CallbackRoutine, void *Context)
{
    uint32_t i;
    (void)HwDeviceExtension;
    if (!g_DpcInit) {
        for (i = 0; i < NVX_VP_DPC_SLOTS; ++i)
            KeInitializeDpc(g_Dpcs[i].Kdpc, (void *)NvxVpDpcTrampoline, &g_Dpcs[i]);
        g_DpcInit = 1;
    }
    for (i = 0; i < NVX_VP_DPC_SLOTS; ++i) {
        if (__sync_bool_compare_and_swap(&g_Dpcs[i].Busy, 0, 1)) {
            g_Dpcs[i].Routine = (void (__stdcall *)(void *, void *))CallbackRoutine;
            g_Dpcs[i].Ctx = Context;
            if (KeInsertQueueDpc(g_Dpcs[i].Kdpc, NULL, NULL))
                return 1;
            g_Dpcs[i].Busy = 0;
            return 0;
        }
    }
    return 0;
}

uint32_t __stdcall VideoPortInt10(void *HwDeviceExtension, void *BiosArguments)
{
    (void)HwDeviceExtension;
    (void)BiosArguments;
    return VP_ERROR_INVALID_PARAMETER;
}

void *__stdcall VideoPortGetDmaAdapter(void *HwDeviceExtension, void *VpDeviceDescription)
{
    (void)HwDeviceExtension;
    (void)VpDeviceDescription;
    return (void *)&g_Vp; /* opaque non-null token */
}

void __stdcall VideoPortPutDmaAdapter(void *HwDeviceExtension, void *VpDmaAdapter)
{
    (void)HwDeviceExtension;
    (void)VpDmaAdapter;
}

void *__stdcall VideoPortAllocateCommonBuffer(void *HwDeviceExtension, void *VpDmaAdapter, uint32_t DesiredLength,
                                              PA_T *LogicalAddress, uint8_t CacheEnabled, void *Reserved)
{
    void *va;
    (void)HwDeviceExtension;
    (void)VpDmaAdapter;
    (void)CacheEnabled;
    (void)Reserved;
    va = MmAllocateContiguousMemory(DesiredLength, 0xFFFFFFFFULL); /* 32-bit DMA adapter */
    if (!va)
        return NULL;
    if (LogicalAddress)
        *LogicalAddress = MmGetPhysicalAddress(va);
    return va;
}

void __stdcall VideoPortFreeCommonBuffer(void *HwDeviceExtension, uint32_t Length, void *VirtualAddress,
                                         PA_T LogicalAddress, uint8_t CacheEnabled)
{
    (void)HwDeviceExtension;
    (void)Length;
    (void)LogicalAddress;
    (void)CacheEnabled;
    if (VirtualAddress)
        MmFreeContiguousMemory(VirtualAddress);
}

void __stdcall VideoPortStallExecution(uint32_t Microseconds)
{
    KeStallExecutionProcessor(Microseconds);
}

/* Events: EventFlag bit0 NOTIFICATION, bit1 SYNCHRONIZATION; 0x100 = initially signaled. */
uint32_t __stdcall VideoPortCreateEvent(void *HwDeviceExtension, uint32_t EventFlag, void *Unused, void **ppEvent)
{
    void *ev;
    (void)HwDeviceExtension;
    (void)Unused;
    ev = ExAllocatePoolWithTag(0, 32, 'evNx');
    if (!ev)
        return VP_ERROR_INVALID_PARAMETER;
    KeInitializeEvent(ev, (EventFlag & 2) ? 1 /* SynchronizationEvent */ : 0 /* NotificationEvent */,
                      (EventFlag & 0x100) ? 1 : 0);
    *ppEvent = ev;
    return VP_NO_ERROR;
}

uint32_t __stdcall VideoPortDeleteEvent(void *HwDeviceExtension, void *pEvent)
{
    (void)HwDeviceExtension;
    if (pEvent)
        ExFreePoolWithTag(pEvent, 'evNx');
    return VP_NO_ERROR;
}

int32_t __stdcall VideoPortSetEvent(void *HwDeviceExtension, void *pEvent)
{
    (void)HwDeviceExtension;
    return KeSetEvent(pEvent, 0, 0);
}

void __stdcall VideoPortClearEvent(void *HwDeviceExtension, void *pEvent)
{
    (void)HwDeviceExtension;
    KeClearEvent(pEvent);
}

uint32_t __stdcall VideoPortWaitForSingleObject(void *HwDeviceExtension, void *Object, int64_t *Timeout)
{
    NTSTATUS_T st;
    (void)HwDeviceExtension;
    st = KeWaitForSingleObject(Object, 0, 0, 0, Timeout);
    return st == 0x102 ? 0x102u : VP_NO_ERROR;
}

uint64_t __stdcall VideoPortQueryPerformanceCounter(void *HwDeviceExtension, uint64_t *PerformanceFrequency)
{
    (void)HwDeviceExtension;
    return KeQueryPerformanceCounter(PerformanceFrequency);
}

uint32_t __stdcall VideoPortReadRegisterUlong(volatile uint32_t *Register) { return *Register; }
void __stdcall VideoPortWriteRegisterUlong(volatile uint32_t *Register, uint32_t Value) { *Register = Value; }
uint8_t __stdcall VideoPortReadRegisterUchar(volatile uint8_t *Register) { return *Register; }
void __stdcall VideoPortWriteRegisterUchar(volatile uint8_t *Register, uint8_t Value) { *Register = Value; }

uint32_t __stdcall VideoPortQueryServices(void *HwDeviceExtension, uint32_t ServicesType, void *Services)
{
    (void)HwDeviceExtension;
    (void)ServicesType;
    (void)Services;
    return VP_ERROR_INVALID_PARAMETER;
}

void *g_NvxVpSecExt; /* second head's HW device extension (dual-view), NULL if none */

uint32_t __stdcall VideoPortCreateSecondaryDisplay(void *HwDeviceExtension, void **SecondaryDeviceExtension, uint32_t Flag)
{
    uint32_t i;
    (void)HwDeviceExtension;
    (void)Flag;
    if (!SecondaryDeviceExtension || !g_Hw)
        return VP_ERROR_INVALID_PARAMETER;
    if (!g_NvxVpSecExt) {
        g_NvxVpSecExt = ExAllocatePoolWithTag(0 /* NonPagedPool */, g_Hw->HwDeviceExtensionSize, 'sxNx');
        if (!g_NvxVpSecExt)
            return 0x0000000E /* ERROR_NOT_ENOUGH_MEMORY */;
        for (i = 0; i < g_Hw->HwDeviceExtensionSize; ++i)
            ((uint8_t *)g_NvxVpSecExt)[i] = 0;
    }
    *SecondaryDeviceExtension = g_NvxVpSecExt;
    return VP_NO_ERROR;
}

uint32_t __stdcall VideoPortEnumerateChildren(void *HwDeviceExtension, void *Reserved)
{
    (void)HwDeviceExtension;
    (void)Reserved;
    return VP_NO_ERROR; /* children are reported through DxgkDdiQueryChildRelations */
}

void *__stdcall VideoPortAllocatePool(void *HwDeviceExtension, uint32_t PoolType, size_t NumberOfBytes, uint32_t Tag)
{
    (void)HwDeviceExtension;
    /* VpNonPagedPool = 0, VpPagedPool = 1, VpNonPagedPoolCacheAligned = 2 */
    return ExAllocatePoolWithTag(PoolType == 1 ? 1 : 0, NumberOfBytes, Tag ? Tag : 'pvNx');
}

void __stdcall VideoPortFreePool(void *HwDeviceExtension, void *Ptr)
{
    (void)HwDeviceExtension;
    if (Ptr)
        ExFreePoolWithTag(Ptr, 0);
}

uint32_t __stdcall VideoPortCreateSpinLock(void *HwDeviceExtension, void **SpinLock)
{
    uint64_t *l;
    (void)HwDeviceExtension;
    l = (uint64_t *)ExAllocatePoolWithTag(0, 16, 'slNx');
    if (!l)
        return VP_ERROR_INVALID_PARAMETER;
    KeInitializeSpinLock(l);
    *SpinLock = l;
    return VP_NO_ERROR;
}

uint32_t __stdcall VideoPortDeleteSpinLock(void *HwDeviceExtension, void *SpinLock)
{
    (void)HwDeviceExtension;
    if (SpinLock)
        ExFreePoolWithTag(SpinLock, 'slNx');
    return VP_NO_ERROR;
}

void __stdcall VideoPortAcquireSpinLock(void *HwDeviceExtension, void *SpinLock, uint8_t *OldIrql)
{
    (void)HwDeviceExtension;
    *OldIrql = KeAcquireSpinLockRaiseToDpc((uint64_t *)SpinLock);
}

void __stdcall VideoPortReleaseSpinLock(void *HwDeviceExtension, void *SpinLock, uint8_t NewIrql)
{
    (void)HwDeviceExtension;
    KeReleaseSpinLock((uint64_t *)SpinLock, NewIrql);
}

uint8_t __stdcall VideoPortGetCurrentIrql(void) { return KeGetCurrentIrql(); }

void __stdcall VideoPortQuerySystemTime(uint64_t *CurrentTime) { KeQuerySystemTime(CurrentTime); }

uint32_t __stdcall VideoPortGetRegistryParameters(void *HwDeviceExtension, void *ParameterName,
                                                  uint8_t IsParameterFileName, void *GetRegistryCallback, void *Context)
{
    (void)HwDeviceExtension;
    (void)ParameterName;
    (void)IsParameterFileName;
    (void)GetRegistryCallback;
    (void)Context;
    return VP_ERROR_NOT_FOUND;
}

uint32_t __stdcall VideoPortSetRegistryParameters(void *HwDeviceExtension, void *ValueName, void *ValueData,
                                                  uint32_t ValueLength)
{
    (void)HwDeviceExtension;
    (void)ValueName;
    (void)ValueData;
    (void)ValueLength;
    return VP_NO_ERROR;
}

/*
 * Windows 7 bugchecks (0xE4 WORKER_INVALID, param 1 = 1) when a raw
 * ExQueueWorkItem item is freed from inside its own routine, which the XP-era
 * RM work queue does. Replace ExQueueWorkItem with IO work items: the routine
 * and parameter are copied, so the caller's item may be freed freely.
 */
extern void *__stdcall IoAllocateWorkItem(void *DeviceObject);
extern void __stdcall IoFreeWorkItem(void *IoWorkItem);
extern void __stdcall IoQueueWorkItem(void *IoWorkItem, void *WorkerRoutine, uint32_t QueueType, void *Context);

typedef struct _NVX_VP_WORK {
    void *Io;
    void (__stdcall *Routine)(void *);
    void *Param;
} NVX_VP_WORK;

static void __stdcall NvxVpWorkTrampoline(void *DeviceObject, void *Context)
{
    NVX_VP_WORK *w = (NVX_VP_WORK *)Context;
    void (__stdcall *routine)(void *) = w->Routine;
    void *param = w->Param;
    (void)DeviceObject;
    IoFreeWorkItem(w->Io);
    ExFreePoolWithTag(w, 'kwNx');
    routine(param);
}

/* WORK_QUEUE_ITEM: LIST_ENTRY(16) WorkerRoutine(8) Parameter(8) on x64. */
void __stdcall NvxVpQueueWorkItem(void *WorkItem, uint32_t QueueType)
{
    void **words = (void **)WorkItem;
    NVX_VP_WORK *w = (NVX_VP_WORK *)ExAllocatePoolWithTag(0, sizeof(*w), 'kwNx');
    if (!w)
        return;
    w->Routine = (void (__stdcall *)(void *))words[2];
    w->Param = words[3];
    w->Io = IoAllocateWorkItem(g_Pdo);
    if (!w->Io) {
        ExFreePoolWithTag(w, 'kwNx');
        return;
    }
    IoQueueWorkItem(w->Io, (void *)NvxVpWorkTrampoline, QueueType, w);
}

/* Objects compiled against the WDK's dllimport ExQueueWorkItem call through the IAT slot. */
#ifdef __i386__
void *__imp_NvxVpQueueWorkItem __asm__("__imp__NvxVpQueueWorkItem@8") = (void *)NvxVpQueueWorkItem;
#else
void *__imp_NvxVpQueueWorkItem = (void *)NvxVpQueueWorkItem;
#endif
