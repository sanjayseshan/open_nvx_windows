#include <stdint.h>
#include <stddef.h>

/*
 * Windows NT 4.0 compatibility shims for XP XDDM miniport/display exports
 * that are absent in NT 4.0 videoprt.sys / ntoskrnl.exe, with bounded COM1 logging.
 */

static inline uint8_t nvx_nt4_inb(uint16_t port)
{
    uint8_t val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void nvx_nt4_outb(uint16_t port, uint8_t val)
{
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}

static void nvx_nt4_serial_putc(char c)
{
    for (int i = 0; i < 64; ++i) {
        uint8_t lsr = nvx_nt4_inb(0x3FD);
        if (lsr == 0xFF)
            return;
        if (lsr & 0x20) {
            nvx_nt4_outb(0x3F8, (uint8_t)c);
            return;
        }
    }
}

void nvx_nt4_serial_puts(const char *s)
{
    if (!s)
        return;
    while (*s) {
        if (*s == '\n')
            nvx_nt4_serial_putc('\r');
        nvx_nt4_serial_putc(*s++);
    }
}

/* --- NT 4.0 ntoskrnl.exe / HAL.dll imports --- */

typedef struct _NT4_MDL {
    struct _NT4_MDL *Next;
    int16_t Size;
    int16_t MdlFlags;
    void *Process;
    void *MappedSystemVa;
    void *StartVa;
    uint32_t ByteCount;
    uint32_t ByteOffset;
} NT4_MDL;

typedef struct _NT4_KDPC {
    int16_t Type;
    uint8_t Number;
    uint8_t Importance;
    void *DpcListEntry[2];
    void *DeferredRoutine;
    void *DeferredContext;
    void *SystemArgument1;
    void *SystemArgument2;
    void *Lock;
} NT4_KDPC;

extern void *__stdcall ExAllocatePoolWithTag(uint32_t PoolType, size_t NumberOfBytes, uint32_t Tag);
extern void __stdcall ExFreePool(void *P);
extern NT4_MDL *__stdcall IoAllocateMdl(void *VirtualAddress, uint32_t Length, uint8_t SecondaryBuffer, uint8_t ChargeQuota, void *Irp);
extern void __stdcall MmBuildMdlForNonPagedPool(NT4_MDL *MemoryDescriptorList);
extern void *__stdcall MmAllocateContiguousMemory(size_t NumberOfBytes, uint64_t HighestAcceptableAddress);
extern void __stdcall MmFreeContiguousMemory(void *BaseAddress);
extern uint64_t __stdcall MmGetPhysicalAddress(void *BaseAddress);
extern void __stdcall KeAttachProcess(void *Process);
extern void __stdcall KeDetachProcess(void);
extern void __stdcall KeInitializeSpinLock(uint32_t *SpinLock);
extern uint8_t __attribute__((fastcall)) KfAcquireSpinLock(uint32_t *SpinLock);
extern void __attribute__((fastcall)) KfReleaseSpinLock(uint32_t *SpinLock, uint8_t NewIrql);
extern void __stdcall KeInitializeEvent(void *Event, uint32_t Type, uint8_t State);
extern int32_t __stdcall KeSetEvent(void *Event, int32_t Increment, uint8_t Wait);
extern void __stdcall KeClearEvent(void *Event);
extern int32_t __stdcall KeWaitForSingleObject(void *Object, uint32_t WaitReason, uint32_t WaitMode, uint8_t Alertable, int64_t *Timeout);
extern uint64_t __stdcall KeQueryPerformanceCounter(uint64_t *PerformanceFrequency);
extern void __stdcall KeQuerySystemTime(uint64_t *CurrentTime);
extern void __stdcall KeInitializeDpc(NT4_KDPC *Dpc, void *DeferredRoutine, void *DeferredContext);
extern uint8_t __stdcall KeInsertQueueDpc(NT4_KDPC *Dpc, void *SystemArgument1, void *SystemArgument2);
extern uint32_t __stdcall RtlRandom(uint32_t *Seed);

/* --- ntoskrnl.exe XP-only shims --- */

#define NT4_IMP(sym) \
    __asm__(".section .rdata,\"dr\"\n" \
            ".globl __imp__" #sym "\n" \
            "__imp__" #sym ": .long _" #sym "\n" \
            ".text\n")

void __stdcall KeFlushQueuedDpcs(void)
{
}
NT4_IMP(KeFlushQueuedDpcs@0);

void __stdcall KeStackAttachProcess(void *Process, void *ApcState)
{
    (void)ApcState;
    KeAttachProcess(Process);
}
NT4_IMP(KeStackAttachProcess@8);

void __stdcall KeUnstackDetachProcess(void *ApcState)
{
    (void)ApcState;
    KeDetachProcess();
}
NT4_IMP(KeUnstackDetachProcess@4);

void *__stdcall MmAllocateContiguousMemorySpecifyCache(size_t NumberOfBytes,
                                                       uint64_t LowestAcceptableAddress,
                                                       uint64_t HighestAcceptableAddress,
                                                       uint64_t BoundaryAddressMultiple,
                                                       uint32_t CacheType)
{
    (void)LowestAcceptableAddress;
    (void)BoundaryAddressMultiple;
    (void)CacheType;
    return MmAllocateContiguousMemory(NumberOfBytes, HighestAcceptableAddress);
}
NT4_IMP(MmAllocateContiguousMemorySpecifyCache@32);

void __stdcall MmFreeContiguousMemorySpecifyCache(void *BaseAddress,
                                                   size_t NumberOfBytes,
                                                   uint32_t CacheType)
{
    (void)NumberOfBytes;
    (void)CacheType;
    MmFreeContiguousMemory(BaseAddress);
}
NT4_IMP(MmFreeContiguousMemorySpecifyCache@12);

/*
 * NT4 has no MmAllocatePagesForMdl. Non-paged pool alone is far too small
 * for RM/GSP plus Mesa's system buffers (every allocation, even 4 KiB,
 * failed with NO_MEMORY a few frames into WGL gears). At IRQL <= APC_LEVEL
 * back the MDL with paged pool locked by MmProbeAndLockPages; fall back to
 * non-paged pool otherwise. Both kinds keep a valid system VA, so the MDL
 * is marked MDL_SOURCE_IS_NONPAGED_POOL and kernel maps reuse that VA.
 */
#define NT4_MDL_PAGES_LOCKED 0x0002
#define NT4_MDL_SOURCE_IS_NONPAGED_POOL 0x0004
#define NT4_PAGED_LOCK_CAP (256u * 1024u * 1024u)

extern void __stdcall MmProbeAndLockPages(NT4_MDL *Mdl, uint8_t AccessMode, uint32_t Operation);
extern void __stdcall MmUnlockPages(NT4_MDL *Mdl);
extern uint8_t __stdcall KeGetCurrentIrql(void);
extern void LogStr(const char *s);
extern void LogHex(uint64_t v);

static volatile long g_nt4PagedLockedBytes;
static volatile long g_nt4NonPagedBytes;
static volatile long g_nt4AllocFailLogs;

static void nt4_log_alloc_failure(size_t bytes)
{
    if (__sync_fetch_and_add(&g_nt4AllocFailLogs, 1) >= 16)
        return;
    LogStr("NVX [NT4-PAGES]: allocation failed bytes=");
    LogHex(bytes);
    LogStr(" paged-locked=");
    LogHex((uint32_t)g_nt4PagedLockedBytes);
    LogStr(" nonpaged=");
    LogHex((uint32_t)g_nt4NonPagedBytes);
    LogStr("\n");
}

NT4_MDL *__stdcall MmAllocatePagesForMdl(uint64_t LowAddress,
                                         uint64_t HighAddress,
                                         uint64_t SkipBytes,
                                         size_t TotalBytes)
{
    (void)LowAddress;
    (void)HighAddress;
    (void)SkipBytes;
    if (TotalBytes == 0)
        return NULL;
    TotalBytes = (TotalBytes + 0xFFFu) & ~(size_t)0xFFFu;

    if (KeGetCurrentIrql() <= 1 /* APC_LEVEL */ &&
        (uint32_t)g_nt4PagedLockedBytes + TotalBytes <= NT4_PAGED_LOCK_CAP) {
        void *va = ExAllocatePoolWithTag(1 /* PagedPool */, TotalBytes, 0x5034544EU);
        if (va) {
            NT4_MDL *mdl = IoAllocateMdl(va, (uint32_t)TotalBytes, 0, 0, NULL);
            if (mdl) {
                /* Fault every page in first so the lock below only pins
                 * resident pages. */
                for (size_t off = 0; off < TotalBytes; off += 0x1000)
                    ((volatile uint8_t *)va)[off] = 0;
                MmProbeAndLockPages(mdl, 0 /* KernelMode */, 2 /* IoModifyAccess */);
                mdl->MappedSystemVa = va;
                mdl->MdlFlags |= NT4_MDL_SOURCE_IS_NONPAGED_POOL;
                __sync_fetch_and_add(&g_nt4PagedLockedBytes, (long)TotalBytes);
                return mdl;
            }
            ExFreePool(va);
        }
    }

    void *va = ExAllocatePoolWithTag(0 /* NonPagedPool */, TotalBytes, 0x4D34544EU);
    if (!va) {
        nt4_log_alloc_failure(TotalBytes);
        return NULL;
    }
    NT4_MDL *mdl = IoAllocateMdl(va, (uint32_t)TotalBytes, 0, 0, NULL);
    if (!mdl) {
        ExFreePool(va);
        return NULL;
    }
    MmBuildMdlForNonPagedPool(mdl);
    __sync_fetch_and_add(&g_nt4NonPagedBytes, (long)TotalBytes);
    return mdl;
}
NT4_IMP(MmAllocatePagesForMdl@28);

void __stdcall MmFreePagesFromMdl(NT4_MDL *MemoryDescriptorList)
{
    NT4_MDL *mdl = MemoryDescriptorList;
    if (!mdl)
        return;
    void *va = (void *)((uint8_t *)mdl->StartVa + mdl->ByteOffset);
    long bytes = (long)((mdl->ByteCount + 0xFFFu) & ~0xFFFu);
    if (mdl->MdlFlags & NT4_MDL_PAGES_LOCKED) {
        mdl->MdlFlags &= ~NT4_MDL_SOURCE_IS_NONPAGED_POOL;
        MmUnlockPages(mdl);
        __sync_fetch_and_sub(&g_nt4PagedLockedBytes, bytes);
    } else {
        __sync_fetch_and_sub(&g_nt4NonPagedBytes, bytes);
    }
    if (va)
        ExFreePool(va);
}
NT4_IMP(MmFreePagesFromMdl@4);

uint32_t __stdcall RtlRandomEx(uint32_t *Seed)
{
    return RtlRandom(Seed);
}
NT4_IMP(RtlRandomEx@4);

/* XP-only export used by the dead-3D-client reaper. NT4 has no stable
 * EPROCESS ExitStatus offset; the miniport's process-exit notification
 * (nvx_mdl.c) records exiting processes instead. Report exited (0) for
 * those and STATUS_PENDING (still running) for every other process. */
extern int NvxMdlProcessHasExited(void *process);
int32_t __stdcall PsGetProcessExitStatus(void *Process)
{
    return NvxMdlProcessHasExited(Process) ? 0 : 0x103;
}
NT4_IMP(PsGetProcessExitStatus@4);

/* NT4 cannot resolve kernel exports at run time (that export is newer). The
 * callers only look up optional routines and fall back when given NULL. */
void *__stdcall MmGetSystemRoutineAddress(void *SystemRoutineName)
{
    (void)SystemRoutineName;
    return NULL;
}
NT4_IMP(MmGetSystemRoutineAddress@4);

/* --- videoprt.sys XP-only shims --- */

void *__stdcall VideoPortAllocatePool(void *HwDeviceExtension,
                                      uint32_t PoolType,
                                      size_t NumberOfBytes,
                                      uint32_t Tag)
{
    (void)HwDeviceExtension;
    return ExAllocatePoolWithTag(PoolType, NumberOfBytes, Tag);
}

void __stdcall VideoPortFreePool(void *HwDeviceExtension, void *Ptr)
{
    (void)HwDeviceExtension;
    if (Ptr)
        ExFreePool(Ptr);
}

uint32_t __stdcall VideoPortCreateSpinLock(void *HwDeviceExtension, void **SpinLock)
{
    (void)HwDeviceExtension;
    if (!SpinLock)
        return 87; /* ERROR_INVALID_PARAMETER */
    uint32_t *sl = (uint32_t *)ExAllocatePoolWithTag(0, sizeof(uint32_t), 0x4C53564EU);
    if (!sl)
        return 8; /* ERROR_NOT_ENOUGH_MEMORY */
    KeInitializeSpinLock(sl);
    *SpinLock = sl;
    return 0; /* NO_ERROR */
}

uint32_t __stdcall VideoPortDeleteSpinLock(void *HwDeviceExtension, void *SpinLock)
{
    (void)HwDeviceExtension;
    if (SpinLock)
        ExFreePool(SpinLock);
    return 0;
}

void __stdcall VideoPortAcquireSpinLock(void *HwDeviceExtension,
                                        void *SpinLock,
                                        uint8_t *OldIrql)
{
    (void)HwDeviceExtension;
    uint8_t irql = KfAcquireSpinLock((uint32_t *)SpinLock);
    if (OldIrql)
        *OldIrql = irql;
}

void __stdcall VideoPortReleaseSpinLock(void *HwDeviceExtension,
                                        void *SpinLock,
                                        uint8_t NewIrql)
{
    (void)HwDeviceExtension;
    KfReleaseSpinLock((uint32_t *)SpinLock, NewIrql);
}

uint32_t __stdcall VideoPortCreateEvent(void *HwDeviceExtension,
                                        uint32_t EventFlag,
                                        void *Unused,
                                        void **ppEvent)
{
    (void)HwDeviceExtension;
    (void)Unused;
    if (!ppEvent)
        return 87;
    void *ev = ExAllocatePoolWithTag(0, 32, 0x5645564EU);
    if (!ev)
        return 8;
    /* EventFlag bit 0 = NOTIFICATION_EVENT -> KeInitializeEvent Type 0; else 1 (Synchronization) */
    uint32_t ev_type = (EventFlag & 1U) ? 0U : 1U;
    uint8_t init_state = (EventFlag & 2U) ? 1U : 0U;
    KeInitializeEvent(ev, ev_type, init_state);
    *ppEvent = ev;
    return 0;
}

uint32_t __stdcall VideoPortDeleteEvent(void *HwDeviceExtension, void *pEvent)
{
    (void)HwDeviceExtension;
    if (pEvent)
        ExFreePool(pEvent);
    return 0;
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

int32_t __stdcall VideoPortWaitForSingleObject(void *HwDeviceExtension,
                                               void *Object,
                                               int64_t *Timeout)
{
    (void)HwDeviceExtension;
    return KeWaitForSingleObject(Object, 0, 0, 0, Timeout);
}

/* Some NT4 HALs (seen with the patched NTKRCPU kernel under KVM) report a
 * performance-counter frequency far below the counter's real rate, so RM time
 * ran many times faster than wall time and the shared init deadline expired
 * during FWSEC. Calibrate once against KeQuerySystemTime (100 ns units, advanced
 * by the clock interrupt). The spins are bounded so a caller with interrupts
 * masked falls back to the HAL's reported frequency instead of hanging. */
static volatile uint64_t nvx_nt4_qpc_freq;
static volatile int32_t nvx_nt4_qpc_calibrated;

static void nvx_nt4_put_hex(uint64_t v)
{
    char text[19];
    text[0] = '0'; text[1] = 'x';
    for (int i = 0; i < 16; ++i)
        text[2 + i] = "0123456789ABCDEF"[(v >> ((15 - i) * 4)) & 0xF];
    text[18] = '\0';
    nvx_nt4_serial_puts(text);
}

static uint64_t nvx_nt4_calibrate_qpc(uint64_t reported)
{
    uint64_t st0, st1, st, q0, q1, f = 0;
    uint32_t spins;

    KeQuerySystemTime(&st0);
    for (spins = 0; spins < 200000000U; ++spins) {
        KeQuerySystemTime(&st);
        if (st != st0)
            break;
    }
    if (st == st0)
        return reported;
    st0 = st;
    q0 = KeQueryPerformanceCounter(&f);
    for (spins = 0; spins < 2000000000U; ++spins) {
        KeQuerySystemTime(&st1);
        if (st1 - st0 >= 1000000ULL) /* 100 ms */
            break;
    }
    q1 = KeQueryPerformanceCounter(&f);
    if (st1 - st0 < 1000000ULL || q1 <= q0)
        return reported;
    return (q1 - q0) * 10000000ULL / (st1 - st0);
}

uint64_t __stdcall VideoPortQueryPerformanceCounter(void *HwDeviceExtension,
                                                   uint64_t *PerformanceFrequency)
{
    uint64_t reported = 0;
    uint64_t counter;

    (void)HwDeviceExtension;
    if (!nvx_nt4_qpc_calibrated) {
        nvx_nt4_qpc_calibrated = 1;
        (void)KeQueryPerformanceCounter(&reported);
        nvx_nt4_qpc_freq = nvx_nt4_calibrate_qpc(reported);
        nvx_nt4_serial_puts("NVX [NT4-QPC]: reported freq=");
        nvx_nt4_put_hex(reported);
        nvx_nt4_serial_puts(" calibrated freq=");
        nvx_nt4_put_hex(nvx_nt4_qpc_freq);
        nvx_nt4_serial_puts("\n");
    }
    counter = KeQueryPerformanceCounter(&reported);
    if (PerformanceFrequency)
        *PerformanceFrequency = nvx_nt4_qpc_freq ? nvx_nt4_qpc_freq : reported;
    return counter;
}

void __stdcall VideoPortQuerySystemTime(uint64_t *CurrentTime)
{
    KeQuerySystemTime(CurrentTime);
}

typedef struct _NVX_NT4_DPC_WRAP {
    NT4_KDPC Dpc;
    void (__stdcall *Callback)(void *HwDeviceExtension, void *Context);
    void *HwDeviceExtension;
    void *Context;
} NVX_NT4_DPC_WRAP;

static void __stdcall nvx_nt4_dpc_trampoline(NT4_KDPC *Dpc,
                                             void *DeferredContext,
                                             void *SystemArgument1,
                                             void *SystemArgument2)
{
    (void)Dpc;
    (void)SystemArgument1;
    (void)SystemArgument2;
    NVX_NT4_DPC_WRAP *wrap = (NVX_NT4_DPC_WRAP *)DeferredContext;
    void (__stdcall *cb)(void *, void *) = wrap->Callback;
    void *ext = wrap->HwDeviceExtension;
    void *ctx = wrap->Context;
    ExFreePool(wrap);
    if (cb)
        cb(ext, ctx);
}

uint8_t __stdcall VideoPortQueueDpc(void *HwDeviceExtension,
                                    void (__stdcall *CallbackRoutine)(void *, void *),
                                    void *Context)
{
    NVX_NT4_DPC_WRAP *wrap = (NVX_NT4_DPC_WRAP *)ExAllocatePoolWithTag(0, sizeof(*wrap), 0x4350444EU);
    if (!wrap)
        return 0;
    wrap->Callback = CallbackRoutine;
    wrap->HwDeviceExtension = HwDeviceExtension;
    wrap->Context = Context;
    KeInitializeDpc(&wrap->Dpc, (void *)nvx_nt4_dpc_trampoline, wrap);
    if (!KeInsertQueueDpc(&wrap->Dpc, NULL, NULL)) {
        ExFreePool(wrap);
        return 0;
    }
    return 1;
}

void *__stdcall VideoPortGetDmaAdapter(void *HwDeviceExtension, void *VpDeviceDescription)
{
    (void)VpDeviceDescription;
    return HwDeviceExtension ? HwDeviceExtension : (void *)1;
}

void __stdcall VideoPortPutDmaAdapter(void *HwDeviceExtension, void *VpDmaAdapter)
{
    (void)HwDeviceExtension;
    (void)VpDmaAdapter;
}

void *__stdcall VideoPortAllocateCommonBuffer(void *HwDeviceExtension,
                                              void *VpDmaAdapter,
                                              uint32_t DesiredLength,
                                              uint64_t *LogicalAddress,
                                              uint8_t CacheEnabled,
                                              void *Reserved)
{
    (void)HwDeviceExtension;
    (void)VpDmaAdapter;
    (void)CacheEnabled;
    (void)Reserved;
    void *va = MmAllocateContiguousMemory(DesiredLength, 0xFFFFFFFFULL);
    if (va && LogicalAddress)
        *LogicalAddress = MmGetPhysicalAddress(va);
    return va;
}

void __stdcall VideoPortFreeCommonBuffer(void *HwDeviceExtension,
                                         void *VpDmaAdapter,
                                         uint32_t Length,
                                         uint32_t LogicalAddress,
                                         void *VirtualAddress,
                                         uint8_t CacheEnabled)
{
    (void)HwDeviceExtension;
    (void)VpDmaAdapter;
    (void)Length;
    (void)LogicalAddress;
    (void)CacheEnabled;
    if (VirtualAddress)
        MmFreeContiguousMemory(VirtualAddress);
}

uint32_t __stdcall VideoPortEnumerateChildren(void *HwDeviceExtension, void *Reserved)
{
    (void)HwDeviceExtension;
    (void)Reserved;
    return 0;
}

uint32_t __stdcall VideoPortCreateSecondaryDisplay(void *HwDeviceExtension,
                                                   void **SecondaryDeviceExtension,
                                                   uint32_t Flag)
{
    (void)HwDeviceExtension;
    (void)SecondaryDeviceExtension;
    (void)Flag;
    nvx_nt4_serial_puts("NVX-NT4: VideoPortCreateSecondaryDisplay (unsupported on NT4)\n");
    return 1; /* ERROR_INVALID_FUNCTION */
}

uint32_t __stdcall VideoPortQueryServices(void *HwDeviceExtension,
                                          uint32_t ServicesType,
                                          void *Services)
{
    (void)HwDeviceExtension;
    (void)ServicesType;
    (void)Services;
    nvx_nt4_serial_puts("NVX-NT4: VideoPortQueryServices (unsupported on NT4)\n");
    return 1;
}

void *__stdcall VideoPortGetAssociatedDeviceExtension(void *DeviceObject)
{
    (void)DeviceObject;
    nvx_nt4_serial_puts("NVX-NT4: VideoPortGetAssociatedDeviceExtension\n");
    return NULL;
}

uint8_t __stdcall VideoPortCheckForDeviceExistence(void *HwDeviceExtension,
                                                   uint16_t VendorId,
                                                   uint16_t DeviceId,
                                                   uint8_t SubVendorId,
                                                   uint8_t SubSystemId,
                                                   uint8_t RevisionId,
                                                   uint32_t Flags)
{
    (void)HwDeviceExtension;
    (void)VendorId;
    (void)DeviceId;
    (void)SubVendorId;
    (void)SubSystemId;
    (void)RevisionId;
    (void)Flags;
    nvx_nt4_serial_puts("NVX-NT4: VideoPortCheckForDeviceExistence\n");
    return 0;
}
