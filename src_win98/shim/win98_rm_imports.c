#include "win98_rm_abi.h"
#include <stddef.h>

static const NVX_WIN98_IMPORT_TABLE *g_Imp = NULL;

extern uint32_t __stdcall DriverEntry(void *DriverObject, void *RegistryPath);
extern void __stdcall NvxOpenRmTimeoutCallback(void *ctx);
extern void NvxOpenRmGpuLockReleased(void *devExt);
extern void NvxOpenRmTrace(const char *s);
extern int nvx_openrm_attach_gpu(void *devExt);
extern uint8_t NvxOpenRmPostAttach(void *devExt);
extern int NvxOpenRmSetPrimaryMode(void *devExt, uint32_t width,
                                   uint32_t height, uint32_t bpp,
                                   uint32_t *framebufferPhysical);
extern int NvxOpenRmGetPrimaryScanoutCpuMapping(void *devExt,
                                                uint32_t *mappingAddress);
extern void __stdcall nvx_dplib_timer_timeout(void *ctx);
extern int NvxNativeSetSecondaryScanout(void *devExt, uint32_t a, uint32_t b, uint32_t c, uint32_t d);

/* Miniport LogStr (already on COM1) -> the VxD's disk-log ring. */
void NvxShimLogRingOnly(const char *s) {
    if (g_Imp && g_Imp->LogRingOnly)
        g_Imp->LogRingOnly(s);
}

void *g_pNvxFirmwareStart = NULL;
void *g_pNvxFirmwareEnd = NULL;
void *g_pNvxUcodesStart = NULL;
void *g_pNvxUcodesEnd = NULL;
void *MmHighestUserAddress = (void *)0x7FFEFFFFU;
uint8_t KeNumberProcessors = 1;

uint32_t __stdcall NvxRmDllEntry(const NVX_WIN98_IMPORT_TABLE *imp, NVX_WIN98_RM_EXPORTS *exp) {
    if (!imp || !exp || imp->Size < sizeof(*imp) || exp->Size < sizeof(*exp)) {
        return 1;
    }
    g_Imp = imp;
    g_pNvxFirmwareStart = imp->g_pNvxFirmwareStart;
    g_pNvxFirmwareEnd = imp->g_pNvxFirmwareEnd;
    g_pNvxUcodesStart = imp->g_pNvxUcodesStart;
    g_pNvxUcodesEnd = imp->g_pNvxUcodesEnd;
    exp->DriverEntry = DriverEntry;
    exp->NvxOpenRmTimeoutCallback = NvxOpenRmTimeoutCallback;
    exp->NvxOpenRmGpuLockReleased = NvxOpenRmGpuLockReleased;
    exp->nvx_openrm_attach_gpu = nvx_openrm_attach_gpu;
    exp->NvxOpenRmPostAttach = NvxOpenRmPostAttach;
    exp->NvxOpenRmSetPrimaryMode = NvxOpenRmSetPrimaryMode;
    exp->NvxOpenRmGetPrimaryScanoutCpuMapping =
        NvxOpenRmGetPrimaryScanoutCpuMapping;
    exp->NvxDplibTimeoutCallback = nvx_dplib_timer_timeout;
    exp->NvxNativeSetSecondaryScanout = NvxNativeSetSecondaryScanout;
    return 0;
}

size_t strlen(const char *s) {
    size_t n = 0;
    if (s) while (s[n]) n++;
    return n;
}

void *memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0) return dst;
    if (d < s) {
        for (size_t i = 0; i < n; i++) d[i] = s[i];
    } else {
        for (size_t i = n; i > 0; i--) d[i - 1] = s[i - 1];
    }
    return dst;
}

int _vsnprintf(char *buf, size_t size, const char *fmt, __builtin_va_list ap) {
    (void)ap;
    if (!buf || size == 0) return 0;
    size_t i = 0;
    if (fmt) {
        while (fmt[i] && i + 1 < size) {
            buf[i] = fmt[i];
            i++;
        }
    }
    buf[i] = '\0';
    return (int)i;
}

uint32_t os_semaphore_may_sleep(void) { return 0; }
int NvxGspCopySmokeTest(void *a) { (void)a; return 1; }
extern void *nvx_rm_port_get_owner(void);
/* WORK_QUEUE_ITEM (x86): LIST_ENTRY, routine, parameter. Win98 has no worker
 * thread, so run the routine from the VMM event that backs VideoPortQueueDpc. */
static uint8_t __stdcall NvxWorkItemThunk(void *hwExt, void *item)
{
    void (__stdcall *routine)(void *) = (void (__stdcall *)(void *))((void **)item)[2];
    (void)hwExt;
    if (routine) routine(((void **)item)[3]);
    return 1;
}
void __stdcall ExQueueWorkItem(void *a, uint32_t b) {
    static volatile uint32_t calls;
    uint32_t slot = __sync_fetch_and_add(&calls, 1);
    (void)b;
    if (!a) return;
#ifndef NVX_WIN98_RUN_WORK_ITEMS
    /* Running RM work items from the VMM event breaks RmInitNvDevice
     * (initStatus 0x24); keep them undispatched until that is understood. */
    if (slot < 8)
        NvxOpenRmTrace("NVX [WIN98-WORK]: ExQueueWorkItem called; callback not dispatched\r\n");
    return;
#endif
    if (!g_Imp || !g_Imp->VideoPortQueueDpc ||
        !g_Imp->VideoPortQueueDpc(nvx_rm_port_get_owner(), (void *)NvxWorkItemThunk, a)) {
        if (slot < 8)
            NvxOpenRmTrace("NVX [WIN98-WORK]: ExQueueWorkItem could not queue; callback dropped\r\n");
    }
}
uint8_t KdDebuggerEnabled = 0;
void NvxVmmGlobalTimeoutCallback(void) {}
void __stdcall DbgBreakPoint(void) { if (g_Imp && g_Imp->DbgBreakPoint) g_Imp->DbgBreakPoint(); }
void *__stdcall IoGetCurrentProcess(void) { return g_Imp ? g_Imp->IoGetCurrentProcess() : NULL; }
void __stdcall KeBugCheckEx(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) {
    if (g_Imp && g_Imp->KeBugCheckEx) g_Imp->KeBugCheckEx(a, b, c, d, e);
}
uint8_t __stdcall KeGetCurrentIrql(void) { return g_Imp ? g_Imp->KeGetCurrentIrql() : 0; }
void __stdcall KeStackAttachProcess(void *a, void *b) { if (g_Imp) g_Imp->KeStackAttachProcess(a, b); }
void __stdcall KeUnstackDetachProcess(void *a) { if (g_Imp) g_Imp->KeUnstackDetachProcess(a); }
void __fastcall ObfDereferenceObject(void *a) { if (g_Imp) g_Imp->ObfDereferenceObject(a); }
void __fastcall ObfReferenceObject(void *a) { if (g_Imp) g_Imp->ObfReferenceObject(a); }
void *__stdcall PsGetCurrentProcessId(void) { return g_Imp ? g_Imp->PsGetCurrentProcessId() : NULL; }
uint32_t __stdcall PsGetVersion(void *a, void *b, void *c, void *d) { return g_Imp ? g_Imp->PsGetVersion(a, b, c, d) : 0; }
void __stdcall _NvxVmmBeginCriticalSection(void) { if (g_Imp) g_Imp->NvxVmmBeginCriticalSection(); }
void __stdcall _NvxVmmEndCriticalSection(void) { if (g_Imp) g_Imp->NvxVmmEndCriticalSection(); }
uint32_t __stdcall _NvxVmmSetGlobalTimeout(uint32_t a, void *b, void *c) { return g_Imp ? g_Imp->NvxVmmSetGlobalTimeout(a, b, c) : 0; }
void __stdcall _NvxVmmCancelGlobalTimeout(uint32_t a) { if (g_Imp) g_Imp->NvxVmmCancelGlobalTimeout(a); }
uint32_t __stdcall _NvxVmmSetDplibTimeout(uint32_t delayMs, void *context) {
#if defined(NVX_WIN98_DIAG_NO_DPLIB_TIMERS)
    (void)delayMs; (void)context;
    return 0;
#endif
    if (!g_Imp || !g_Imp->NvxVmmSetGlobalTimeout ||
        !g_Imp->NvxVmmDplibTimeoutCallback) return 0;
    return g_Imp->NvxVmmSetGlobalTimeout(delayMs,
        g_Imp->NvxVmmDplibTimeoutCallback, context);
}

void __stdcall VideoPortAcquireSpinLock(void *a, void *b, void *c) { if (g_Imp) g_Imp->VideoPortAcquireSpinLock(a, b, c); }
void *__stdcall VideoPortAllocatePool(void *a, uint32_t b, uint32_t c, uint32_t d) { return g_Imp ? g_Imp->VideoPortAllocatePool(a, b, c, d) : NULL; }
void __stdcall VideoPortClearEvent(void *a, void *b) { if (g_Imp) g_Imp->VideoPortClearEvent(a, b); }
uint32_t __stdcall VideoPortCreateEvent(void *a, uint32_t b, void *c, void **d) { return g_Imp ? g_Imp->VideoPortCreateEvent(a, b, c, d) : 0; }
uint32_t __stdcall VideoPortCreateSpinLock(void *a, void **b) { return g_Imp ? g_Imp->VideoPortCreateSpinLock(a, b) : 0; }
void VideoPortDebugPrint(uint32_t lvl, const char *fmt, ...) { (void)lvl; (void)fmt; }
uint32_t __stdcall VideoPortDeleteEvent(void *a, void *b) { return g_Imp ? g_Imp->VideoPortDeleteEvent(a, b) : 0; }
uint32_t __stdcall VideoPortDeleteSpinLock(void *a, void *b) { return g_Imp ? g_Imp->VideoPortDeleteSpinLock(a, b) : 0; }
void __stdcall VideoPortFreePool(void *a, void *b) { if (g_Imp) g_Imp->VideoPortFreePool(a, b); }
uint8_t __stdcall VideoPortGetCurrentIrql(void) { return g_Imp ? g_Imp->VideoPortGetCurrentIrql() : 0; }
void *__stdcall VideoPortGetDmaAdapter(void *a, void *b) { return g_Imp ? g_Imp->VideoPortGetDmaAdapter(a, b) : NULL; }
uint32_t __stdcall VideoPortGetRegistryParameters(void *a, void *b, uint8_t c, void *d, void *e) { return g_Imp ? g_Imp->VideoPortGetRegistryParameters(a, b, c, d, e) : 0; }
uint32_t __stdcall VideoPortInitialize(void *a, void *b, void *c, void *d) { return g_Imp ? g_Imp->VideoPortInitialize(a, b, c, d) : 0; }
void *__stdcall VideoPortMapMemory(void *a, uint64_t b, uint32_t *c, uint8_t *d, void *e) { return g_Imp ? g_Imp->VideoPortMapMemory(a, b, c, d, e) : NULL; }
void __stdcall VideoPortMoveMemory(void *a, void *b, uint32_t c) { if (g_Imp) g_Imp->VideoPortMoveMemory(a, b, c); }
void __stdcall VideoPortPutDmaAdapter(void *a, void *b) { if (g_Imp) g_Imp->VideoPortPutDmaAdapter(a, b); }
int64_t __stdcall VideoPortQueryPerformanceCounter(void *a, void *b) { return g_Imp ? g_Imp->VideoPortQueryPerformanceCounter(a, b) : -1; }
void __stdcall VideoPortQuerySystemTime(void *a) { if (g_Imp) g_Imp->VideoPortQuerySystemTime(a); }
uint8_t __stdcall VideoPortReadRegisterUchar(void *a) { return g_Imp ? g_Imp->VideoPortReadRegisterUchar(a) : 0; }
uint32_t __stdcall VideoPortReadRegisterUlong(void *a) { return g_Imp ? g_Imp->VideoPortReadRegisterUlong(a) : 0; }
void __stdcall VideoPortReleaseSpinLock(void *a, void *b, uint8_t c) { if (g_Imp) g_Imp->VideoPortReleaseSpinLock(a, b, c); }
uint32_t __stdcall VideoPortSetEvent(void *a, void *b) { return g_Imp ? g_Imp->VideoPortSetEvent(a, b) : 0; }
uint32_t __stdcall VideoPortSetRegistryParameters(void *a, void *b, void *c, uint32_t d) { return g_Imp ? g_Imp->VideoPortSetRegistryParameters(a, b, c, d) : 0; }
void __stdcall VideoPortStallExecution(uint32_t a) { if (g_Imp) g_Imp->VideoPortStallExecution(a); }
uint32_t __stdcall VideoPortUnmapMemory(void *a, void *b, void *c) { return g_Imp ? g_Imp->VideoPortUnmapMemory(a, b, c) : 0; }
uint32_t __stdcall VideoPortWaitForSingleObject(void *a, void *b, void *c) { return g_Imp ? g_Imp->VideoPortWaitForSingleObject(a, b, c) : 0; }
void __stdcall VideoPortWriteRegisterUchar(void *a, uint8_t b) { if (g_Imp) g_Imp->VideoPortWriteRegisterUchar(a, b); }
void __stdcall VideoPortWriteRegisterUlong(void *a, uint32_t b) { if (g_Imp) g_Imp->VideoPortWriteRegisterUlong(a, b); }
void __stdcall VideoPortZeroMemory(void *a, uint32_t b) { if (g_Imp) g_Imp->VideoPortZeroMemory(a, b); }
void *__stdcall VideoPortAllocateCommonBuffer(void *a, void *b, uint32_t c, void *d, uint8_t e, void *f) { return g_Imp ? g_Imp->VideoPortAllocateCommonBuffer(a, b, c, d, e, f) : NULL; }
void __stdcall VideoPortFreeCommonBuffer(void *a, void *b, uint32_t c, void *d, void *e, uint8_t f) { if (g_Imp) g_Imp->VideoPortFreeCommonBuffer(a, b, c, d, e, f); }
uint8_t __stdcall VideoPortQueueDpc(void *a, void *b, void *c) { return g_Imp ? g_Imp->VideoPortQueueDpc(a, b, c) : 0; }
uint32_t __stdcall VideoPortGetAccessRanges(void *a, uint32_t b, void *c, uint32_t d, void *e, void *f, void *g, void *h) { return g_Imp ? g_Imp->VideoPortGetAccessRanges(a, b, c, d, e, f, g, h) : 0; }
uint32_t __stdcall VideoPortGetBusData(void *a, uint32_t b, uint32_t c, void *d, uint32_t e, uint32_t f) { return g_Imp ? g_Imp->VideoPortGetBusData(a, b, c, d, e, f) : 0; }
uint32_t __stdcall VideoPortSetBusData(void *a, uint32_t b, uint32_t c, void *d, uint32_t e, uint32_t f) { return g_Imp ? g_Imp->VideoPortSetBusData(a, b, c, d, e, f) : 0; }
uint32_t __stdcall VideoPortCreateSecondaryDisplay(void *a, void **b, uint32_t c) { return g_Imp ? g_Imp->VideoPortCreateSecondaryDisplay(a, b, c) : 0; }
uint32_t __stdcall VideoPortEnumerateChildren(void *a, void *b) { return g_Imp ? g_Imp->VideoPortEnumerateChildren(a, b) : 0; }
void *__stdcall VideoPortGetDeviceBase(void *a, uint64_t b, uint32_t c, uint8_t d) { return g_Imp ? g_Imp->VideoPortGetDeviceBase(a, b, c, d) : NULL; }
uint32_t __stdcall RtlRandomEx(uint32_t *a) { return g_Imp ? g_Imp->RtlRandomEx(a) : 0; }
void __stdcall KeFlushWriteBuffer(void) { if (g_Imp) g_Imp->KeFlushWriteBuffer(); }

void *NvxMdlAllocateRmBacking(uint32_t a, uint32_t b, uint32_t c, uint64_t *d) { return g_Imp ? g_Imp->NvxMdlAllocateRmBacking(a, b, c, d) : NULL; }
void *NvxMdlAllocateRmDmaBacking(uint32_t a, uint32_t b, uint64_t *c) { return g_Imp ? g_Imp->NvxMdlAllocateRmDmaBacking(a, b, c) : NULL; }
void NvxMdlFreeRmBacking(void *a) { if (g_Imp) g_Imp->NvxMdlFreeRmBacking(a); }
void NvxMdlFreeRmDmaBacking(void *a) { if (g_Imp) g_Imp->NvxMdlFreeRmDmaBacking(a); }
void *NvxMdlMapRmBacking(void *a) { return g_Imp ? g_Imp->NvxMdlMapRmBacking(a) : NULL; }
void NvxMdlUnmapRmBacking(void *a, void *b) { if (g_Imp) g_Imp->NvxMdlUnmapRmBacking(a, b); }
void *NvxMdlMapUser(void *a) { return g_Imp ? g_Imp->NvxMdlMapUser(a) : NULL; }
void NvxMdlUnmapUser(void *a, void *b) { if (g_Imp) g_Imp->NvxMdlUnmapUser(a, b); }
void *NvxMdlAllocateGartBacking(uint32_t a, uint32_t b, uint64_t *c) { return g_Imp ? g_Imp->NvxMdlAllocateGartBacking(a, b, c) : NULL; }
void NvxMdlFreeGartBacking(void *a) { if (g_Imp) g_Imp->NvxMdlFreeGartBacking(a); }
