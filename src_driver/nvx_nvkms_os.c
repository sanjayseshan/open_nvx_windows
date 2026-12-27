/* XP kernel-interface services consumed by upstream OpenRM 535 NVKMS. */
#include "miniport.h"
#include "nvx_gsp.h"

#include <nvkms.h>
#include <nvkms-api.h>
#include <nvidia-modeset-os-interface.h>
#include <nv-gpu-info.h>
#include <nv_dpy_id.h>
#include <nv_mode_timings.h>

#ifndef MAXULONG
#define MAXULONG 0xffffffffU
#endif
#ifndef PASSIVE_LEVEL
#define PASSIVE_LEVEL 0U
#endif
#ifndef NV_VERSION_STRING
#define NV_VERSION_STRING "620.85.02"
#endif
typedef LONG NTSTATUS;
#ifndef NT_SUCCESS
#define NT_SUCCESS(status) ((NTSTATUS)(status) >= 0)
#endif

/* miniport.h already imports the curated Win32/VideoPort declarations. Keep
 * the XP kernel ABI opaque here instead of including WDM's duplicate Win32
 * type definitions. The buffers are deliberately oversized and aligned for
 * the NT 5.x dispatcher objects initialized by these exports. */
typedef struct { __attribute__((aligned(sizeof(PVOID)))) UCHAR Bytes[(sizeof(PVOID) == 8) ? 24 : 16]; } NVX_KEVENT;
typedef struct {
    LONG Count;
    PVOID Owner;
    ULONG Contention;
    NVX_KEVENT Event;
    ULONG OldIrql;
} NVX_FAST_MUTEX;
typedef struct { __attribute__((aligned(8))) UCHAR Bytes[64]; } NVX_KTIMER;
typedef struct { __attribute__((aligned(8))) UCHAR Bytes[64]; } NVX_KDPC;
typedef struct { __attribute__((aligned(8))) UCHAR Bytes[32]; } NVX_KSEMAPHORE;
typedef struct _NVX_WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    VOID (NTAPI *WorkerRoutine)(PVOID);
    PVOID Parameter;
} NVX_WORK_QUEUE_ITEM;

extern PVOID NTAPI ExAllocatePoolWithTag(ULONG, SIZE_T, ULONG);
extern VOID NTAPI ExFreePool(PVOID);
#if defined(__i386__)
#define NVX_FASTCALL __attribute__((fastcall))
#else
#define NVX_FASTCALL
#endif
extern VOID NVX_FASTCALL ExAcquireFastMutexUnsafe(PVOID);
extern VOID NVX_FASTCALL ExReleaseFastMutexUnsafe(PVOID);
extern VOID NTAPI KeEnterCriticalRegion(VOID);
extern VOID NTAPI KeLeaveCriticalRegion(VOID);
extern VOID NTAPI KeInitializeTimerEx(PVOID, ULONG);
extern VOID NTAPI KeInitializeDpc(PVOID, VOID (NTAPI *)(PVOID,PVOID,PVOID,PVOID), PVOID);
extern BOOLEAN NTAPI KeSetTimer(PVOID, LARGE_INTEGER, PVOID);
extern BOOLEAN NTAPI KeCancelTimer(PVOID);
extern VOID NTAPI KeInitializeEvent(PVOID, ULONG, BOOLEAN);
extern LONG NTAPI KeSetEvent(PVOID, LONG, BOOLEAN);
extern VOID NTAPI KeInitializeSemaphore(PVOID, LONG, LONG);
extern LONG NTAPI KeReleaseSemaphore(PVOID, LONG, LONG, BOOLEAN);
extern LONG NTAPI KeWaitForSingleObject(PVOID, ULONG, ULONG, BOOLEAN, PLARGE_INTEGER);
extern VOID NTAPI ExQueueWorkItem(PVOID, ULONG);
extern UCHAR NTAPI KeGetCurrentIrql(VOID);
extern VOID NTAPI KeStallExecutionProcessor(ULONG);
extern LONG NTAPI KeDelayExecutionThread(ULONG, BOOLEAN, PLARGE_INTEGER);
#if defined(NVX_NT31)
extern ULONG g_NvxNvkmsSpinLock;
extern UCHAR g_NvxNvkmsOldIrql;
#endif
extern LONGLONG NTAPI VideoPortQueryPerformanceCounter(PVOID, PLARGE_INTEGER);
extern int __cdecl _vsnprintf(char *, size_t, const char *, va_list);

#define NonPagedPool 0U
#define NotificationTimer 0U
#define NotificationEvent 0U
#define SynchronizationEvent 1U
#define KernelMode 0U
#define Executive 0U
#define IO_NO_INCREMENT 0

extern void *nvx_rm_port_get_owner(void);
extern void nvx_nvkms_lock_enter(void);
extern void nvx_nvkms_lock_leave(void);

const char *const pNV_KMS_ID = "NVX XP NVKMS 535";

/* Match upstream Linux's coherent-DMA ordering for EVO pushbuffers. OpenRM
 * selected write-back memory and a CACHE_SNOOP_ENABLE context DMA for this
 * allocation, so CPU cache-line eviction is neither required nor part of the
 * upstream contract. NVKMS's sfence before PUT is sufficient here. Keep the
 * CLFLUSH helper for the independent legacy/custom DMA paths. */
NvBool nvx_nvkms_sync_evo_dma(void *address, NvU32 bytes)
{
    (void)address;
    if (bytes == 0)
        return NV_TRUE;
#if defined(_M_AMD64) || defined(_M_X64) || defined(__x86_64__)
    __asm__ __volatile__("sfence" : : : "memory");
#else
    __sync_synchronize();
#endif
    return NV_TRUE;
}

/* Scoped RM-bridge tracing for the upstream surface-registration ioctl. */
volatile LONG g_NvxNvkmsSurfaceRegistration;

typedef struct _NVX_NVKMS_REF {
    volatile LONG References;
    PVOID Pointer;
} NVX_NVKMS_REF;

typedef struct _NVX_NVKMS_TIMER {
    NVX_KTIMER Timer;
    NVX_KDPC Dpc;
    NVX_WORK_QUEUE_ITEM Work;
    NVX_KEVENT Done;
    nvkms_timer_proc_t *Proc;
    PVOID Data;
    NvU32 DataU32;
    NvBool IsRef;
    volatile LONG Queued;
    volatile LONG Cancelled;
    volatile LONG Complete;
} NVX_NVKMS_TIMER;

typedef struct _NVX_NVKMS_SEMA {
    NVX_KSEMAPHORE Semaphore;
} NVX_NVKMS_SEMA;

#define NVX_NVKMS_TAG 0x734b6d4eU
#define NVX_NVKMS_DELAYED_WORK_QUEUE 1U

static PVOID nvx_nvkms_alloc(size_t size, NvBool zero)
{
    PVOID memory;

    if (size == 0 || size > MAXULONG) {
        LogStr("NVX [NVKMS-OS]: rejected allocation size=");
        LogHex((ULONG)size);LogStr("\n");
        return NULL;
    }
    memory = ExAllocatePoolWithTag(NonPagedPool, size, NVX_NVKMS_TAG);
    if (memory && zero)
        VideoPortZeroMemory(memory, size);
    if (!memory) {
        LogStr("NVX [NVKMS-OS]: pool allocation failed size=");
        LogHex((ULONG)size);LogStr("\n");
    }
    return memory;
}

static void nvx_nvkms_free(PVOID memory)
{
    if (memory)
        ExFreePool(memory);
}

void nvx_nvkms_lock_enter(void)
{
#if defined(NVX_NT31)
    extern VOID NTAPI KeAcquireSpinLock(PULONG, PUCHAR);
    KeAcquireSpinLock(&g_NvxNvkmsSpinLock, &g_NvxNvkmsOldIrql);
#else
    extern NVX_FAST_MUTEX g_NvxNvkmsMutex;
    KeEnterCriticalRegion();
    ExAcquireFastMutexUnsafe(&g_NvxNvkmsMutex);
#endif
}

void nvx_nvkms_lock_leave(void)
{
#if defined(NVX_NT31)
    extern VOID NTAPI KeReleaseSpinLock(PULONG, UCHAR);
    KeReleaseSpinLock(&g_NvxNvkmsSpinLock, g_NvxNvkmsOldIrql);
#else
    extern NVX_FAST_MUTEX g_NvxNvkmsMutex;
    ExReleaseFastMutexUnsafe(&g_NvxNvkmsMutex);
    KeLeaveCriticalRegion();
#endif
}

void nvx_nvkms_diag_evo_fault(const NvU32 *words, NvU32 count,
                              NvU32 put, NvU32 get, NvU32 value)
{
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    NvU32 i, scan, end = get / sizeof(NvU32), start;
    /* UPDATE faults can be caused by state programmed far earlier in this
     * stream. Keep the complete submitted ring in the failure log so the
     * class-specific method sequence can be compared with upstream NVKMS. */
    NvU32 limit;

    if (end > count)
        end = count;
    limit = end;
    start = end > limit ? end - limit : 0;

    LogStr("NVX [NVKMS-EVO-FAULT]: channel PUT=");LogHex(put);
    LogStr(" GET=");LogHex(get);LogStr(" notifier=");LogHex(value);
    LogStr(" pushbuffer-full dwords=");LogHex(start);
    LogStr("..");LogHex(end);LogStr(":");
    for (i = start; words && i < end; ++i) {
        if ((i & 3U) == 0) LogStr("\n");
        LogHex(i);LogStr("=");LogHex(words[i]);LogStr(" ");
    }
    LogStr("\n");
    scan = put / sizeof(NvU32);
    if (scan > count)
        scan = count;
    for (i = 0; words && i < scan;) {
        NvU32 header = words[i];
        NvU32 opcode = header >> 29;
        NvU32 methodCount = (header >> 18) & 0x3FFU;
        /* The EVO DMA header stores the method offset in dword units, so
         * UPDATE (byte offset 0x200) is encoded as 0x80 in bits 13:2. */
        if (opcode == 0 && methodCount != 0 && methodCount < scan - i &&
            ((header >> 2) & 0xFFFU) == (0x200U >> 2)) {
            LogStr("NVX [NVKMS-EVO-FAULT]: UPDATE index=");LogHex(i);
            LogStr(" count=");LogHex(methodCount);
            LogStr(" data=");LogHex(words[i + 1U]);LogStr("\n");
        }
        if (opcode == 0 && methodCount < scan - i)
            i += methodCount + 1U;
        else
            ++i;
    }
    if (owner)
        NvxGspLogDisplayChannelState(owner);
}

#if defined(NVX_NT31)
ULONG g_NvxNvkmsSpinLock;
UCHAR g_NvxNvkmsOldIrql;
#else
NVX_FAST_MUTEX g_NvxNvkmsMutex;
#endif
static volatile LONG g_NvxNvkmsMutexReady;

#if defined(__i386__) && !defined(NVX_OPENRM_OS_WIN98) && !defined(NVX_NT31)
typedef VOID (NTAPI *NVX_BUGCHECK_CB)(PVOID, ULONG);
extern BOOLEAN NTAPI KeRegisterBugCheckCallback(PVOID, NVX_BUGCHECK_CB, PVOID, ULONG, PUCHAR);
__declspec(dllimport) extern ULONG_PTR KiBugCheckData[5];
static struct { ULONG_PTR Words[16]; } g_NvxBugcheckRecord;
static UCHAR g_NvxBugcheckComponent[] = "nvxmp";

static VOID NTAPI nvx_bugcheck_callback(PVOID buffer, ULONG length)
{
    (void)buffer;
    (void)length;
    LogStr("NVX [BUGCHECK]: code=");LogHex((NvU64)KiBugCheckData[0]);
    LogStr(" p1=");LogHex((NvU64)KiBugCheckData[1]);
    LogStr(" p2=");LogHex((NvU64)KiBugCheckData[2]);
    LogStr(" p3=");LogHex((NvU64)KiBugCheckData[3]);
    LogStr(" p4=");LogHex((NvU64)KiBugCheckData[4]);
    LogStr("\n");
}
#endif

BOOLEAN nvx_nvkms_lock_initialize(void)
{
    if (InterlockedCompareExchange(&g_NvxNvkmsMutexReady, 1, 0) == 0) {
#if defined(NVX_NT31)
        extern VOID NTAPI KeInitializeSpinLock(PULONG);
        KeInitializeSpinLock(&g_NvxNvkmsSpinLock);
#else
        g_NvxNvkmsMutex.Count = 1;
        g_NvxNvkmsMutex.Owner = NULL;
        g_NvxNvkmsMutex.Contention = 0;
        KeInitializeEvent(&g_NvxNvkmsMutex.Event, SynchronizationEvent, FALSE);
        g_NvxNvkmsMutex.OldIrql = 0;
#endif
#if defined(__i386__) && !defined(NVX_OPENRM_OS_WIN98) && !defined(NVX_NT31)
        VideoPortZeroMemory(&g_NvxBugcheckRecord, sizeof(g_NvxBugcheckRecord));
        KeRegisterBugCheckCallback(&g_NvxBugcheckRecord, nvx_bugcheck_callback,
                                   NULL, 0, g_NvxBugcheckComponent);
#endif
        InterlockedExchange(&g_NvxNvkmsMutexReady, 2);
    } else {
        while (InterlockedCompareExchange(&g_NvxNvkmsMutexReady, 2, 2) != 2)
            KeStallExecutionProcessor(1);
    }
    return TRUE;
}

void *nvkms_alloc(size_t size, NvBool zero)
{
    return nvx_nvkms_alloc(size, zero);
}

void nvkms_free(void *ptr, size_t size)
{
    (void)size;
    nvx_nvkms_free(ptr);
}

void *nvkms_memset(void *ptr, NvU8 byte, size_t size)
{
    if (ptr && size)
        RtlFillMemory(ptr, size, byte);
    return ptr;
}

void *nvkms_memcpy(void *dst, const void *src, size_t size)
{
    if (dst && src && size)
        RtlCopyMemory(dst, src, size);
    return dst;
}

void *nvkms_memmove(void *dst, const void *src, size_t size)
{
    if (dst && src && size)
        RtlMoveMemory(dst, src, size);
    return dst;
}

int nvkms_memcmp(const void *left, const void *right, size_t size)
{
    const NvU8 *a = left, *b = right;
    size_t i;
    for (i = 0; i < size; ++i) {
        if (a[i] != b[i]) return (int)a[i] - (int)b[i];
    }
    return 0;
}

size_t nvkms_strlen(const char *str)
{
    size_t n = 0;
    if (str) while (str[n]) ++n;
    return n;
}

int nvkms_strcmp(const char *a, const char *b)
{
    if (!a || !b) return (a != b) ? 1 : 0;
    while (*a && *a == *b) { ++a; ++b; }
    return (NvU8)*a - (NvU8)*b;
}

char *nvkms_strncpy(char *dst, const char *src, size_t n)
{
    size_t i = 0;
    if (!dst || !src) return dst;
    while (i < n && src[i]) { dst[i] = src[i]; ++i; }
    while (i < n) dst[i++] = '\0';
    return dst;
}

void nvkms_usleep(NvU64 usec)
{
    if (KeGetCurrentIrql() == PASSIVE_LEVEL && usec >= 1000) {
        LARGE_INTEGER interval;
        interval.QuadPart = -(LONGLONG)(usec * 10U);
        (void)KeDelayExecutionThread(KernelMode, FALSE, &interval);
    } else {
        while (usec) {
            ULONG chunk = (ULONG)(usec > 1000 ? 1000 : usec);
            KeStallExecutionProcessor(chunk);
            usec -= chunk;
        }
    }
}

NvU64 nvkms_get_usec(void)
{
    PVOID owner = nvx_rm_port_get_owner();
    LARGE_INTEGER frequency;
    LONGLONG counter;
    NvU64 ticks, hz;
    if (!owner)
        return 0;
    frequency.QuadPart = 0;
    counter = VideoPortQueryPerformanceCounter(owner, &frequency);
    if (counter < 0 || frequency.QuadPart <= 0)
        return 0;
    ticks = (NvU64)counter;
    hz = (NvU64)frequency.QuadPart;
    return (ticks / hz) * 1000000ULL +
           ((ticks % hz) * 1000000ULL) / hz;
}

int nvkms_copyin(void *kernel, NvU64 user, size_t size)
{
    (void)kernel; (void)user; (void)size;
    /* XDDM only submits kernel-client NVKMS requests. User-client ioctls
     * require an OS process-copy contract that this miniport does not expose. */
    return -1;
}

int nvkms_copyout(NvU64 user, const void *kernel, size_t size)
{
    (void)kernel; (void)user; (void)size;
    return -1;
}

void nvkms_yield(void)
{
    if (KeGetCurrentIrql() == PASSIVE_LEVEL) {
        LARGE_INTEGER interval;
        interval.QuadPart = 0;
        (void)KeDelayExecutionThread(KernelMode, FALSE, &interval);
    } else {
        KeStallExecutionProcessor(1);
    }
}

void nvkms_dump_stack(void)
{
    LogStr("NVX [NVKMS]: stack dump requested; XP miniport has no safe unwind service.\n");
}

int nvkms_vsnprintf(char *dst, size_t size, const char *format, va_list args)
{
    if (!dst || size == 0 || !format || size > MAXULONG)
        return -1;
    {
        int result = _vsnprintf(dst, size, format, args);
        if (result < 0 || (size_t)result >= size) {
            dst[size - 1] = '\0';
            return -1;
        }
        return result;
    }
}

int nvkms_snprintf(char *dst, size_t size, const char *format, ...)
{
    va_list args;
    int result;
    va_start(args, format);
    result = nvkms_vsnprintf(dst, size, format, args);
    va_end(args);
    return result;
}

void nvkms_log(const int level, const char *gpuPrefix, const char *message)
{
    (void)level;
    if (gpuPrefix) LogStr(gpuPrefix);
    if (message) LogStr(message);
}

NvBool nvkms_output_rounding_fix(void) { return NV_TRUE; }
NvBool nvkms_disable_vrr_memclk_switch(void) { return NV_FALSE; }

/* 620 NVKMS module parameters; values are the Linux module defaults
 * (kernel-open/nvidia-modeset/nvidia-modeset-linux.c). */
NvBool nvkms_test_fail_alloc_core_channel(
    enum NvKmsFailAllocCoreChannelMethod method)
{ (void)method; return NV_FALSE; }
enum NvKmsFrlRateForce nvkms_force_frl_rate(void)
{ return NVKMS_FRL_RATE_FORCE_NONE; }
NvBool nvkms_conceal_vrr_caps(void) { return NV_FALSE; }
NvBool nvkms_enhanced_pcon_support(void) { return NV_FALSE; }
NvBool nvkms_disable_hdmi_frl(void) { return NV_FALSE; }
NvBool nvkms_hdmi_deepcolor(void) { return NV_TRUE; }
NvU32 nvkms_max_output_color_bpc(void) { return 10; }
NvBool nvkms_opportunistic_display_sync(void) { return NV_TRUE; }
enum NvKmsDebugForceColorSpace nvkms_debug_force_color_space(void)
{ return NVKMS_DEBUG_FORCE_COLOR_SPACE_NONE; }
NvBool nvkms_enable_overlay_layers(void) { return NV_TRUE; }
NvBool nvkms_opportunistic_flip_sync(void) { return NV_TRUE; }
NvBool nvkms_debug_logging(void) { return NV_FALSE; }
/* No Tegra syncpoints and no Linux extcon device on Windows. */
NvBool nvkms_kernel_supports_syncpts(void) { return NV_FALSE; }
void nvkms_extcon_report_hdmi(NvBool state) { (void)state; }
void nvkms_extcon_report_hdmi_audio(NvBool state) { (void)state; }
/* There is no suspend/resume PM lock in the XP host: the NVKMS module lock
 * already serializes callers, so the KAPI PM lock is a no-op. */
void nvkms_lock_pm_from_kapi(void) { }
void nvkms_unlock_pm_from_kapi(void) { }

struct nvkms_ref_ptr *nvkms_alloc_ref_ptr(void *ptr)
{
    NVX_NVKMS_REF *ref = nvx_nvkms_alloc(sizeof(*ref), NV_TRUE);
    if (!ref) return NULL;
    ref->References = 1;
    ref->Pointer = ptr;
    return (struct nvkms_ref_ptr *)ref;
}

void nvkms_inc_ref(struct nvkms_ref_ptr *opaque)
{
    NVX_NVKMS_REF *ref = (NVX_NVKMS_REF *)opaque;
    if (ref) (void)InterlockedIncrement(&ref->References);
}

void *nvkms_dec_ref(struct nvkms_ref_ptr *opaque)
{
    NVX_NVKMS_REF *ref = (NVX_NVKMS_REF *)opaque;
    PVOID ptr;
    if (!ref) return NULL;
    ptr = ref->Pointer;
    if (InterlockedDecrement(&ref->References) == 0)
        nvx_nvkms_free(ref);
    return ptr;
}

void nvkms_free_ref_ptr(struct nvkms_ref_ptr *opaque)
{
    NVX_NVKMS_REF *ref = (NVX_NVKMS_REF *)opaque;
    if (ref) {
        ref->Pointer = NULL;
        (void)nvkms_dec_ref(opaque);
    }
}

static VOID NTAPI nvx_nvkms_timer_worker(PVOID context)
{
    NVX_NVKMS_TIMER *timer = context;
    PVOID data = timer->Data;
    NvBool freeAfterCallback;

    nvx_nvkms_lock_enter();
    if (!timer->Cancelled) {
        if (timer->IsRef) {
            data = nvkms_dec_ref((struct nvkms_ref_ptr *)timer->Data);
            if (!data) timer->Cancelled = NV_TRUE;
        }
        if (!timer->Cancelled && timer->Proc)
            timer->Proc(data, timer->DataU32);
    }
    freeAfterCallback = timer->IsRef || timer->Cancelled;
    InterlockedExchange(&timer->Complete, freeAfterCallback ? 2 : 1);
    KeSetEvent(&timer->Done, IO_NO_INCREMENT, FALSE);
    nvx_nvkms_lock_leave();

    if (freeAfterCallback) {
        nvx_nvkms_free(timer);
    }
}

static VOID NTAPI nvx_nvkms_timer_dpc(PVOID dpc, PVOID context,
                                      PVOID arg1, PVOID arg2)
{
    NVX_NVKMS_TIMER *timer = context;
    (void)dpc; (void)arg1; (void)arg2;
    if (!timer)
        return;
    if (timer->Cancelled) {
        InterlockedExchange(&timer->Complete, 2);
        KeSetEvent(&timer->Done, IO_NO_INCREMENT, FALSE);
        nvx_nvkms_free(timer);
        return;
    }
    if (InterlockedCompareExchange(&timer->Queued, 1, 0) != 0)
        return;
    timer->Work.List.Flink = &timer->Work.List;
    timer->Work.List.Blink = &timer->Work.List;
    timer->Work.WorkerRoutine = nvx_nvkms_timer_worker;
    timer->Work.Parameter = timer;
    ExQueueWorkItem(&timer->Work, NVX_NVKMS_DELAYED_WORK_QUEUE);
}

static NVX_NVKMS_TIMER *nvx_nvkms_timer_create(nvkms_timer_proc_t *proc,
        void *data, NvU32 dataU32, NvBool isRef, NvU64 usec)
{
    NVX_NVKMS_TIMER *timer;
    LARGE_INTEGER due;
    timer = nvx_nvkms_alloc(sizeof(*timer), NV_TRUE);
    if (!timer) return NULL;
    timer->Proc = proc;
    timer->Data = data;
    timer->DataU32 = dataU32;
    timer->IsRef = isRef;
    KeInitializeEvent(&timer->Done, NotificationEvent, FALSE);
    KeInitializeTimerEx(&timer->Timer, NotificationTimer);
    KeInitializeDpc(&timer->Dpc, nvx_nvkms_timer_dpc, timer);
    due.QuadPart = -(LONGLONG)(usec ? usec * 10U : 1U);
    (void)KeSetTimer(&timer->Timer, due, &timer->Dpc);
    return timer;
}

nvkms_timer_handle_t *nvkms_alloc_timer(nvkms_timer_proc_t *proc,
        void *data, NvU32 dataU32, NvU64 usec)
{
    if (!proc) return NULL;
    return (nvkms_timer_handle_t *)nvx_nvkms_timer_create(
        proc, data, dataU32, NV_FALSE, usec);
}

NvBool nvkms_alloc_timer_with_ref_ptr(nvkms_timer_proc_t *proc,
        struct nvkms_ref_ptr *ref, NvU32 dataU32, NvU64 usec)
{
    NVX_NVKMS_TIMER *timer;
    if (!proc || !ref) return NV_FALSE;
    nvkms_inc_ref(ref);
    timer = nvx_nvkms_timer_create(proc, ref, dataU32, NV_TRUE, usec);
    if (!timer) {
        (void)nvkms_dec_ref(ref);
        return NV_FALSE;
    }
    return NV_TRUE;
}

void nvkms_free_timer(nvkms_timer_handle_t *opaque)
{
    NVX_NVKMS_TIMER *timer = (NVX_NVKMS_TIMER *)opaque;
    LONG complete;
    if (!timer) return;
    complete = InterlockedCompareExchange(&timer->Complete, 2, 1);
    if (complete == 1) {
        nvx_nvkms_free(timer);
        return;
    }
    if (complete == 2)
        return;
    InterlockedExchange(&timer->Cancelled, 1);
    if (KeCancelTimer(&timer->Timer) &&
        InterlockedCompareExchange(&timer->Queued, 1, 0) == 0) {
        if (InterlockedCompareExchange(&timer->Complete, 2, 0) == 0) {
            KeSetEvent(&timer->Done, IO_NO_INCREMENT, FALSE);
            nvx_nvkms_free(timer);
        }
    }
}

NvBool nvkms_syncpt_op(enum NvKmsSyncPtOp op, NvKmsSyncPtOpParams *params)
{
    (void)op; (void)params;
    /* These operations are Tegra nvhost syncpoints, not dGPU RM objects. */
    return NV_FALSE;
}

void nvkms_event_queue_changed(nvkms_per_open_handle_t *open, NvBool available)
{
    (void)open; (void)available;
}

void *nvkms_get_per_open_data(int fd) { (void)fd; return NULL; }
NvBool nvkms_fd_is_nvidia_chardev(int fd) { (void)fd; return NV_FALSE; }

NvU32 nvkms_enumerate_gpus(nv_gpu_info_t *info)
{
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    NvU32 id;
    if (!owner || !info || owner->IsSecondaryDisplay)
        return 0;
    /* nvkms_enumerate_gpus() returns RM's stable gpu_id, while
     * NvKmsAllocDeviceRequest.deviceId is the RM device instance. */
    id = nvx_openrm_get_gpu_id(owner);
    if (id == 0xffffffffU)
        return 0;
    RtlZeroMemory(info, sizeof(*info));
    info->gpu_id = id;
    info->pci_info.domain = 0;
    info->pci_info.bus = (NvU8)owner->PciBusNumber;
    info->pci_info.slot = (NvU8)(owner->PciSlot & 0x1fU);
    info->pci_info.function = (NvU8)((owner->PciSlot >> 5) & 7U);
    info->os_device_ptr = owner;
    return 1;
}

NvBool nvkms_open_gpu(NvU32 gpuId, NvBool reset_aware)
{
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    (void)reset_aware;
    return owner && !owner->IsSecondaryDisplay &&
           nvx_openrm_get_gpu_id(owner) == gpuId;
}

void nvkms_close_gpu(NvU32 gpuId, NvBool reset_aware) { (void)gpuId; (void)reset_aware; }
NvBool nvkms_allow_write_combining(void) { return NV_FALSE; }

struct nvkms_per_open *nvkms_open_from_kapi(struct NvKmsKapiDevice *device)
{
    (void)device;
    return NULL;
}

void nvkms_close_from_kapi(struct nvkms_per_open *open) { (void)open; }

NvBool nvkms_ioctl_from_kapi(struct nvkms_per_open *open, NvU32 cmd,
                             void *params, const size_t size)
{
    (void)open; (void)cmd; (void)params; (void)size;
    return NV_FALSE;
}

NvBool nvkms_ioctl_from_kapi_try_pmlock(struct nvkms_per_open *open,
                                        NvU32 cmd, void *params,
                                        const size_t size)
{
    return nvkms_ioctl_from_kapi(open, cmd, params, size);
}

nvkms_sema_handle_t *nvkms_sema_alloc(void)
{
    NVX_NVKMS_SEMA *sema = nvx_nvkms_alloc(sizeof(*sema), NV_TRUE);
    if (sema) KeInitializeSemaphore(&sema->Semaphore, 1, MAXLONG);
    return (nvkms_sema_handle_t *)sema;
}

void nvkms_sema_free(nvkms_sema_handle_t *opaque)
{
    nvx_nvkms_free(opaque);
}

void nvkms_sema_down(nvkms_sema_handle_t *opaque)
{
    NVX_NVKMS_SEMA *sema = (NVX_NVKMS_SEMA *)opaque;
    if (sema)
        (void)KeWaitForSingleObject(&sema->Semaphore, Executive, KernelMode,
                                    FALSE, NULL);
}

void nvkms_sema_up(nvkms_sema_handle_t *opaque)
{
    NVX_NVKMS_SEMA *sema = (NVX_NVKMS_SEMA *)opaque;
    if (sema) KeReleaseSemaphore(&sema->Semaphore, IO_NO_INCREMENT, 1, FALSE);
}

struct nvkms_backlight_device *nvkms_register_backlight(
    NvU32 gpu, NvU32 display, void *priv, NvU32 brightness)
{
    (void)gpu; (void)display; (void)priv; (void)brightness;
    return NULL;
}

void nvkms_unregister_backlight(struct nvkms_backlight_device *device)
{
    (void)device;
}

/* NVKMS is linked into the miniport and uses its kernel-client API directly.
 * This mirrors the Linux modeset module's internal client: open once per
 * adapter, allocate the RM-backed display device, then issue ioctl requests
 * against kernel addresses (so copyin/copyout are not involved). */
static LONG g_NvxNvkmsModuleLoaded;
static LONG g_NvxNvkmsAdapterCount;

static void nvx_nvkms_unload_if_unused(void)
{
    if (g_NvxNvkmsAdapterCount == 0 && g_NvxNvkmsModuleLoaded) {
        nvKmsModuleUnload();
        g_NvxNvkmsModuleLoaded = 0;
    }
}

BOOLEAN nvx_nvkms_attach(PNVX_DEVICE_EXTENSION owner)
{
    nvkms_per_open_handle_t *open;
    struct NvKmsAllocDeviceParams *params;
    NvU32 deviceInstance, i, numDisps;

    if (!owner || owner->IsSecondaryDisplay ||
        !nvx_openrm_get_rmapi(owner))
        return FALSE;
    if (owner->NvkmsModuleLoaded)
        return TRUE;
    if (!nvx_nvkms_lock_initialize())
        return FALSE;

    nvx_nvkms_lock_enter();
    if (!g_NvxNvkmsModuleLoaded) {
        if (!nvKmsModuleLoad()) {
            nvx_nvkms_lock_leave();
            LogStr("NVX [NVKMS]: upstream module load failed.\n");
            return FALSE;
        }
        g_NvxNvkmsModuleLoaded = 1;
    }

    deviceInstance = nvx_openrm_get_gpu_device_instance(owner);
    if (deviceInstance == 0xffffffffU) {
        nvx_nvkms_unload_if_unused();
        nvx_nvkms_lock_leave();
        LogStr("NVX [NVKMS]: OpenRM returned no device instance.\n");
        return FALSE;
    }

    open = (nvkms_per_open_handle_t *)nvKmsOpen(
        0, NVKMS_CLIENT_KERNEL_SPACE, NULL);
    if (!open) {
        nvx_nvkms_unload_if_unused();
        nvx_nvkms_lock_leave();
        LogStr("NVX [NVKMS]: kernel client open failed.\n");
        return FALSE;
    }

    params = nvx_nvkms_alloc(sizeof(*params), NV_TRUE);
    if (!params) {
        nvKmsClose(open);
        nvx_nvkms_unload_if_unused();
        nvx_nvkms_lock_leave();
        return FALSE;
    }
    nvkms_strncpy(params->request.versionString, NV_VERSION_STRING,
                  sizeof(params->request.versionString));
    params->request.deviceId.rmDeviceId = deviceInstance;
    params->request.no3d = NV_FALSE;
    params->request.enableConsoleHotplugHandling = NV_TRUE;

    if (!nvKmsIoctl(open, NVKMS_IOCTL_ALLOC_DEVICE,
                    (NvU64)(ULONG_PTR)params, sizeof(*params)) ||
        params->reply.status != NVKMS_ALLOC_DEVICE_STATUS_SUCCESS) {
        nvKmsClose(open);
        nvx_nvkms_unload_if_unused();
        nvx_nvkms_lock_leave();
        LogStr("NVX [NVKMS]: upstream device allocation failed status=");
        LogHex(params->reply.status);
        LogStr("\n");
        nvx_nvkms_free(params);
        return FALSE;
    }

    owner->NvkmsPerOpen = open;
    owner->NvkmsDeviceHandle = params->reply.deviceHandle;
    numDisps = params->reply.numDisps;
    if (numDisps > sizeof(owner->NvkmsDispHandles) /
                   sizeof(owner->NvkmsDispHandles[0]))
        numDisps = sizeof(owner->NvkmsDispHandles) /
                   sizeof(owner->NvkmsDispHandles[0]);
    owner->NvkmsNumDisps = numDisps;
    owner->NvkmsDpyIds[0] = 0;
    owner->NvkmsDpyIds[1] = 0;
    for (i = 0; i < numDisps; ++i) {
        struct NvKmsQueryDispParams *query;
        NVDpyId dpyId;
        owner->NvkmsDispHandles[i] = params->reply.dispHandles[i];
        query = nvx_nvkms_alloc(sizeof(*query), NV_TRUE);
        if (!query)
            continue;
        query->request.deviceHandle = params->reply.deviceHandle;
        query->request.dispHandle = params->reply.dispHandles[i];
        if (nvKmsIoctl(open, NVKMS_IOCTL_QUERY_DISP,
                       (NvU64)(ULONG_PTR)query, sizeof(*query))) {
            LogStr("NVX [NVKMS]: upstream disp=");LogHex(i);
            LogStr(" connectors=");LogHex(query->reply.numConnectors);
            FOR_ALL_DPY_IDS(dpyId, query->reply.validDpys) {
                struct NvKmsQueryDpyDynamicDataParams *dynamic;
                dynamic = nvx_nvkms_alloc(sizeof(*dynamic), NV_TRUE);
                if (!dynamic)
                    break;
                dynamic->request.deviceHandle = params->reply.deviceHandle;
                dynamic->request.dispHandle = params->reply.dispHandles[i];
                dynamic->request.dpyId = dpyId;
                if (nvKmsIoctl(open, NVKMS_IOCTL_QUERY_DPY_DYNAMIC_DATA,
                               (NvU64)(ULONG_PTR)dynamic,
                               sizeof(*dynamic)) && dynamic->reply.connected) {
                    NvU32 slot;
                    for (slot = 0; slot < 2; ++slot) {
                        if (!owner->NvkmsDpyIds[slot]) {
                            owner->NvkmsDpyIds[slot] =
                                nvDpyIdToNvU32(dpyId);
                            LogStr(" connected dpy=");
                            LogHex(owner->NvkmsDpyIds[slot]);
                            LogStr(" slot=");LogHex(slot);
                            LogStr("\n");
                            break;
                        }
                    }
                    if (slot == 2) {
                        nvx_nvkms_free(dynamic);
                        break;
                    }
                }
                nvx_nvkms_free(dynamic);
            }
            LogStr("\n");
        } else {
            LogStr("NVX [NVKMS]: upstream QUERY_DISP failed index=");
            LogHex(i);LogStr("\n");
        }
        nvx_nvkms_free(query);
    }
    nvx_nvkms_free(params);
    owner->NvkmsModuleLoaded = TRUE;
    owner->NvkmsDeviceAllocated = TRUE;
    InterlockedIncrement(&g_NvxNvkmsAdapterCount);
    nvx_nvkms_lock_leave();

    LogStr("NVX [NVKMS]: upstream device allocated instance=");
    LogHex(deviceInstance);
    LogStr(" handle=");LogHex(owner->NvkmsDeviceHandle);
    LogStr("\n");
    return TRUE;
}

/* Resolve the miniport's requested resolution against NVKMS's own modepool.
 * NVKMS's EDID parser is authoritative for timing identity: locally decoded
 * EDID/CTA timings may be equivalent at the resolution level yet fail its
 * exact EDID timing match during modeset validation. */
static BOOLEAN nvx_nvkms_resolve_mode(nvkms_per_open_handle_t *open,
                                      NvKmsDeviceHandle deviceHandle,
                                      NvKmsDispHandle dispHandle,
                                      NVDpyId dpyId,
                                      const NVX_DISPLAY_TIMING *requested,
                                      NvU32 width, NvU32 height,
                                      struct NvKmsMode *resolved)
{
    NvU32 modeIndex;
    NvU32 requestedRefresh;
    NvU32 bestRefreshDelta = MAXULONG;
    NvU32 bestSource = 0;
    NvBool found = NV_FALSE;

    if (!open || !requested || !resolved || nvDpyIdToNvU32(dpyId) == 0 || !width || !height)
        return FALSE;

    requestedRefresh = requested->refreshMilliHz;

    /* Follow NVKMS's modepool enumeration contract. The KAPI uses the same
       NO_RRX1K_CHECK override because client refresh fields can be rounded. */
    for (modeIndex = 0; ; ++modeIndex) {
        struct NvKmsValidateModeIndexParams params;
        NvU32 refresh;
        NvU32 refreshDelta;
        NvModeTimings *mode;

        RtlZeroMemory(&params, sizeof(params));
        params.request.deviceHandle = deviceHandle;
        params.request.dispHandle = dispHandle;
        params.request.dpyId = dpyId;
        params.request.modeValidation.overrides =
            NVKMS_MODE_VALIDATION_NO_RRX1K_CHECK;
        params.request.modeIndex = modeIndex;
        if (!nvKmsIoctl(open, NVKMS_IOCTL_VALIDATE_MODE_INDEX,
                        (NvU64)(ULONG_PTR)&params, sizeof(params)))
            return FALSE;
        if (params.reply.end)
            break;

        mode = &params.reply.mode.timings;
        if (!params.reply.valid || mode->hVisible != width ||
            mode->vVisible != height)
            continue;

        refresh = mode->RRx1k;
        refreshDelta = (refresh >= requestedRefresh) ?
                       (refresh - requestedRefresh) :
                       (requestedRefresh - refresh);
        if (found && refreshDelta >= bestRefreshDelta)
            continue;

        *resolved = params.reply.mode;
        bestRefreshDelta = refreshDelta;
        bestSource = params.reply.source;
        found = NV_TRUE;
        if (modeIndex == MAXULONG)
            break;
    }

    if (found) {
        LogStr("NVX [NVKMS]: selected upstream modepool timing ");
        LogHex(resolved->timings.hVisible);LogStr("x");
        LogHex(resolved->timings.vVisible);
        LogStr(" refreshMilliHz=");LogHex(resolved->timings.RRx1k);
        LogStr(" clockHz=");LogHex(resolved->timings.pixelClockHz);
        LogStr(" source=");LogHex(bestSource);LogStr("\n");
    }
    return found;
}

/* The scanout mode list advertises each mode at 32 bpp (stride >= 4*width)
 * and at 16 bpp (stride < 4*width). Pick the NVKMS surface format from that
 * so the format reaches NVKMS without widening the set_mode trampoline. */
static enum NvKmsSurfaceMemoryFormat nvx_nvkms_scanout_format(NvU32 width, NvU32 pitch)
{
    return (width && pitch < width * 4U) ? NvKmsSurfaceMemoryFormatR5G6B5
                                         : NvKmsSurfaceMemoryFormatX8R8G8B8;
}

/* Enumerate NVKMS's validated modepool for the primary display: one entry
 * per resolution (refresh closest to 60 Hz), so callers can advertise more
 * than the EDID-native resolution. Returns the number of entries written. */
ULONG nvx_nvkms_enum_modes(PNVX_DEVICE_EXTENSION owner,
                           NVX_DISPLAY_TIMING *out, ULONG maxOut)
{
    nvkms_per_open_handle_t *open;
    struct NvKmsValidateModeIndexParams *params;
    ULONG count = 0, modeIndex, i;

    if (!owner || !out || !maxOut || !owner->NvkmsModuleLoaded ||
        !owner->NvkmsDeviceAllocated || !owner->NvkmsDpyIds[0] ||
        !owner->NvkmsNumDisps)
        return 0;
    open = (nvkms_per_open_handle_t *)owner->NvkmsPerOpen;
    if (!open)
        return 0;
    params = nvx_nvkms_alloc(sizeof(*params), NV_TRUE);
    if (!params)
        return 0;
    nvx_nvkms_lock_enter();
    for (modeIndex = 0; modeIndex < 4096; ++modeIndex) {
        NvModeTimings *t;
        NvU32 w, h, rr;
        RtlZeroMemory(params, sizeof(*params));
        params->request.deviceHandle = owner->NvkmsDeviceHandle;
        params->request.dispHandle = owner->NvkmsDispHandles[0];
        params->request.dpyId = nvNvU32ToDpyId(owner->NvkmsDpyIds[0]);
        params->request.modeValidation.overrides =
            NVKMS_MODE_VALIDATION_NO_RRX1K_CHECK;
        params->request.modeIndex = modeIndex;
        if (!nvKmsIoctl(open, NVKMS_IOCTL_VALIDATE_MODE_INDEX,
                        (NvU64)(ULONG_PTR)params, sizeof(*params)) ||
            params->reply.end)
            break;
        t = &params->reply.mode.timings;
        w = t->hVisible; h = t->vVisible; rr = t->RRx1k;
        if (!params->reply.valid || w < 640 || h < 480 || w > 0x7fffU ||
            h > 0x7fffU || !rr)
            continue;
        for (i = 0; i < count; ++i)
            if (out[i].hActive == w && out[i].vActive == h &&
                out[i].refreshMilliHz == rr)
                break;
        if (i != count)
            continue;
        if (count >= maxOut)
            continue;
        ++count;
        RtlZeroMemory(&out[i], sizeof(out[i]));
        out[i].hActive = w;
        out[i].vActive = h;
        out[i].refreshMilliHz = rr;
        out[i].pixelClockHz = t->pixelClockHz;
    }
    nvx_nvkms_lock_leave();
    nvx_nvkms_free(params);
    return count;
}

#if defined(__i386__) && !defined(NVX_OPENRM_OS_WIN98)
static BOOLEAN nvx_nvkms_set_mode_impl(PNVX_DEVICE_EXTENSION owner,
    NvU32 displayIndex, NvU32 head, const NVX_DISPLAY_TIMING *timing,
    NvU32 width, NvU32 height, NvU32 pitch, NvU64 framebufferAddress);

extern int nvx_i386_call_expanded(void (__attribute__((stdcall)) *fn)(void *),
                                  void *ctx);
typedef struct {
    PNVX_DEVICE_EXTENSION owner;
    const NVX_DISPLAY_TIMING *timing;
    NvU32 displayIndex, head, width, height, pitch;
    NvU64 framebufferAddress;
    BOOLEAN result;
} NVX_I386_SET_MODE_CTX;
static void __attribute__((stdcall)) nvx_i386_set_mode_thunk(void *p)
{
    NVX_I386_SET_MODE_CTX *c = (NVX_I386_SET_MODE_CTX *)p;
    c->result = nvx_nvkms_set_mode_impl(c->owner, c->displayIndex, c->head,
        c->timing, c->width, c->height, c->pitch, c->framebufferAddress);
}

BOOLEAN nvx_nvkms_set_mode(PNVX_DEVICE_EXTENSION owner, NvU32 displayIndex,
                           NvU32 head, const NVX_DISPLAY_TIMING *timing,
                           NvU32 width, NvU32 height, NvU32 pitch,
                           NvU64 framebufferAddress)
{
    enum { NVX_NVKMS_STACK_BYTES = 65536U };
    UCHAR *stackMem;
    NvU32 stackTop;
    NvU32 *args;
    BOOLEAN result;
    NVX_I386_SET_MODE_CTX ctx = { owner, timing, displayIndex, head, width,
                                  height, pitch, framebufferAddress, FALSE };

    if (nvx_i386_call_expanded(nvx_i386_set_mode_thunk, &ctx))
        return ctx.result;
    stackMem = (UCHAR *)nvx_nvkms_alloc(NVX_NVKMS_STACK_BYTES, NV_FALSE);
    if (!stackMem) {
        return nvx_nvkms_set_mode_impl(owner, displayIndex, head, timing,
                                       width, height, pitch, framebufferAddress);
    }
    stackTop = ((NvU32)(ULONG_PTR)(stackMem + NVX_NVKMS_STACK_BYTES)) & ~15U;
    args = (NvU32 *)(ULONG_PTR)(stackTop - 36U);
    args[0] = (NvU32)(ULONG_PTR)owner;
    args[1] = displayIndex;
    args[2] = head;
    args[3] = (NvU32)(ULONG_PTR)timing;
    args[4] = width;
    args[5] = height;
    args[6] = pitch;
    args[7] = (NvU32)(framebufferAddress & 0xFFFFFFFFULL);
    args[8] = (NvU32)(framebufferAddress >> 32);
    __asm__ __volatile__(
        "mov %%esp, %%esi\n\t"
        "mov %1, %%esp\n\t"
        "call *%2\n\t"
        "mov %%esi, %%esp\n\t"
        : "=a"(result)
        : "r"(args), "r"(nvx_nvkms_set_mode_impl)
        : "ecx", "edx", "esi", "memory", "cc");
    nvx_nvkms_free(stackMem);
    return result;
}

static BOOLEAN nvx_nvkms_set_mode_impl(PNVX_DEVICE_EXTENSION owner,
                           NvU32 displayIndex, NvU32 head,
                           const NVX_DISPLAY_TIMING *timing, NvU32 width,
                           NvU32 height, NvU32 pitch, NvU64 framebufferAddress)
#else
BOOLEAN nvx_nvkms_set_mode(PNVX_DEVICE_EXTENSION owner, NvU32 displayIndex,
                           NvU32 head, const NVX_DISPLAY_TIMING *timing,
                           NvU32 width, NvU32 height, NvU32 pitch,
                           NvU64 framebufferAddress)
#endif
{
    nvkms_per_open_handle_t *open;
    struct NvKmsRegisterSurfaceParams surface;
    struct NvKmsSetModeParams *setMode;
    NvU32 rmClient, rmMemory, slot, dispIndex;
    NvU64 allocationBytes, requiredBytes, allocBytes;
    NvU32 modeIndex;
    NvKmsSurfaceHandle surfaceHandle;
    NvKmsDeviceHandle deviceHandle;
    NvBool ioctlOk;
    struct NvKmsMode resolvedMode;

    (void)framebufferAddress;
    if (!owner || !owner->NvkmsModuleLoaded || !owner->NvkmsDeviceAllocated ||
        !timing || !width || !height || !pitch || displayIndex >= 2 ||
        head >= NVKMS_MAX_HEADS_PER_DISP || !owner->NvkmsDpyIds[displayIndex] ||
        !owner->NvkmsNumDisps || pitch < width * 2U)
        return FALSE;

    open = (nvkms_per_open_handle_t *)owner->NvkmsPerOpen;
    if (!open)
        return FALSE;
    dispIndex = 0;
    deviceHandle = owner->NvkmsDeviceHandle;
    slot = displayIndex;
    requiredBytes = (NvU64)pitch * height;
    if (requiredBytes / height != pitch)
        return FALSE;

    nvx_nvkms_lock_enter();
    if (!nvx_nvkms_resolve_mode(open, deviceHandle,
                                owner->NvkmsDispHandles[dispIndex],
                                nvNvU32ToDpyId(owner->NvkmsDpyIds[displayIndex]),
                                timing, width, height, &resolvedMode) &&
        !nvx_nvkms_resolve_mode(open, deviceHandle,
                                owner->NvkmsDispHandles[dispIndex],
                                nvNvU32ToDpyId(owner->NvkmsDpyIds[displayIndex]),
                                timing, 1920U, 1080U, &resolvedMode)) {
        nvx_nvkms_lock_leave();
        LogStr("NVX [NVKMS]: no valid upstream modepool timing for ");
        LogHex(width);LogStr("x");LogHex(height);LogStr(" dpy=");
        LogHex(owner->NvkmsDpyIds[displayIndex]);LogStr("\n");
        return FALSE;
    }
    /* The scanout slot is allocated once and reused, so size it for the
     * largest advertised mode. Sizing it for the first mode (NT4 starts at its
     * registry default, e.g. 1024x768) made every later, larger mode fail. */
    /* Each slot belongs to one head's mode list: slot 1 is the DualView
     * secondary, whose modes live in its own extension. Sizing slot 1 from
     * the primary's list (535.113.01.512) disagreed with MAP_VIDEO_MEMORY,
     * which sizes it from the secondary's list, so whichever call came
     * second was rejected and the second monitor never came up. */
    {
        PNVX_DEVICE_EXTENSION modeOwner = owner;
        if (slot == 1U && owner->SecondaryDeviceExtension)
            modeOwner = (PNVX_DEVICE_EXTENSION)owner->SecondaryDeviceExtension;
        allocBytes = requiredBytes;
        for (modeIndex = 0; modeIndex < modeOwner->NumModes; ++modeIndex) {
            NvU64 modeBytes =
                (NvU64)modeOwner->Modes[modeIndex].ScreenStride *
                modeOwner->Modes[modeIndex].VisScreenHeight;
            if (modeBytes > allocBytes)
                allocBytes = modeBytes;
        }
    }
    /* An existing slot only has to hold the requested mode. */
    if (!nvx_openrm_get_scanout_surface(owner, slot, allocBytes,
                                        &rmClient, &rmMemory,
                                        &allocationBytes) &&
        (allocBytes == requiredBytes ||
         !nvx_openrm_get_scanout_surface(owner, slot, requiredBytes,
                                         &rmClient, &rmMemory,
                                         &allocationBytes))) {
        nvx_nvkms_lock_leave();
        LogStr("NVX [NVKMS]: RM scanout surface allocation failed bytes=");
        LogHex(requiredBytes);LogStr("\n");
        return FALSE;
    }

    if (owner->NvkmsSurfaceHandles[slot]) {
        struct NvKmsUnregisterSurfaceParams unregister;
        RtlZeroMemory(&unregister, sizeof(unregister));
        unregister.request.deviceHandle = deviceHandle;
        unregister.request.surfaceHandle = owner->NvkmsSurfaceHandles[slot];
        (void)nvKmsIoctl(open, NVKMS_IOCTL_UNREGISTER_SURFACE,
                         (NvU64)(ULONG_PTR)&unregister, sizeof(unregister));
        owner->NvkmsSurfaceHandles[slot] = 0;
    }

    RtlZeroMemory(&surface, sizeof(surface));
    surface.request.deviceHandle = deviceHandle;
    surface.request.useFd = NV_FALSE;
    surface.request.rmClient = rmClient;
    surface.request.planes[0].u.rmObject = rmMemory;
    surface.request.planes[0].offset = 0;
    surface.request.planes[0].pitch = pitch;
    surface.request.planes[0].rmObjectSizeInBytes = allocationBytes;
    surface.request.widthInPixels = width;
    surface.request.heightInPixels = height;
    surface.request.layout = NvKmsSurfaceMemoryLayoutPitch;
    surface.request.format = nvx_nvkms_scanout_format(width, pitch);
    surface.request.noDisplayCaching = NV_TRUE;
    /* Display flips require an ISO scanout surface; NVKMS rejects NISO here. */
    surface.request.isoType = NVKMS_MEMORY_ISO;
    LogStr("NVX [NVKMS]: register-surface begin rmClient=");
    LogHex(rmClient);LogStr(" rmMemory=");LogHex(rmMemory);
    LogStr(" size=");LogHex(allocationBytes);
    LogStr(" pitch=");LogHex(pitch);LogStr(" dimensions=");
    LogHex(width);LogStr("x");LogHex(height);LogStr(" iso=");
    LogHex(surface.request.isoType);LogStr("\n");
    InterlockedExchange(&g_NvxNvkmsSurfaceRegistration, 1);
    ioctlOk = nvKmsIoctl(open, NVKMS_IOCTL_REGISTER_SURFACE,
                         (NvU64)(ULONG_PTR)&surface, sizeof(surface));
    InterlockedExchange(&g_NvxNvkmsSurfaceRegistration, 0);
    LogStr("NVX [NVKMS]: register-surface returned ioctl=");
    LogHex(ioctlOk);LogStr(" handle=");
    LogHex(surface.reply.surfaceHandle);LogStr("\n");
    if (!ioctlOk || !surface.reply.surfaceHandle) {
        nvx_nvkms_lock_leave();
        LogStr("NVX [NVKMS]: surface registration failed ioctl=");
        LogHex(ioctlOk);LogStr(" bytes=");LogHex(allocationBytes);
        LogStr("\n");
        return FALSE;
    }
    surfaceHandle = surface.reply.surfaceHandle;
    owner->NvkmsSurfaceHandles[slot] = surfaceHandle;

    if (head == 0) {
        struct NvKmsGrabOwnershipParams ownership;
        NvBool ownershipOk;
        RtlZeroMemory(&ownership, sizeof(ownership));
        ownership.request.deviceHandle = deviceHandle;
        LogStr("NVX [NVKMS]: grab-ownership begin device=");
        LogHex(deviceHandle);LogStr("\n");
        ownershipOk = nvKmsIoctl(open, NVKMS_IOCTL_GRAB_OWNERSHIP,
                                 (NvU64)(ULONG_PTR)&ownership,
                                 sizeof(ownership));
        if (!ownershipOk) {
            nvx_nvkms_lock_leave();
            LogStr("NVX [NVKMS]: could not acquire modeset ownership.\n");
            return FALSE;
        }
        LogStr("NVX [NVKMS]: grab-ownership returned ioctl=");
        LogHex(ownershipOk);LogStr("\n");
    }

    setMode = nvx_nvkms_alloc(sizeof(*setMode), NV_TRUE);
    if (!setMode) {
        nvx_nvkms_lock_leave();
        return FALSE;
    }
    setMode->request.deviceHandle = deviceHandle;
    setMode->request.commit = NV_TRUE;
    setMode->request.requestedDispsBitMask = 1U << dispIndex;
    setMode->request.disp[dispIndex].requestedHeadsBitMask = 1U << head;
    /* Present the registered RM surface directly. The optional NVKMS
       head-surface composition pipeline is not part of this miniport path. */
    setMode->request.allowHeadSurfaceInNvKms = NV_FALSE;
    {
        struct NvKmsSetModeOneHeadRequest *headRequest =
            &setMode->request.disp[dispIndex].head[head];
        NVDpyId dpyId = nvNvU32ToDpyId(owner->NvkmsDpyIds[displayIndex]);
        headRequest->dpyIdList = nvAddDpyIdToEmptyDpyIdList(dpyId);
        headRequest->mode = resolvedMode;
        headRequest->viewPortSizeIn.width = width;
        headRequest->viewPortSizeIn.height = height;
        headRequest->flip.layer[0].surface.handle[0] = surfaceHandle;
        headRequest->flip.layer[0].surface.specified = NV_TRUE;
        headRequest->flip.layer[0].sizeIn.val.width = width;
        headRequest->flip.layer[0].sizeIn.val.height = height;
        headRequest->flip.layer[0].sizeIn.specified = NV_TRUE;
        headRequest->flip.layer[0].sizeOut.val.width = width;
        headRequest->flip.layer[0].sizeOut.val.height = height;
        headRequest->flip.layer[0].sizeOut.specified = NV_TRUE;
        /* Match the upstream NVKMS KAPI's clean surface-flip request. */
        headRequest->flip.layer[0].completionNotifier.specified = NV_TRUE;
        headRequest->flip.layer[0].syncObjects.specified = NV_TRUE;
    }

    LogStr("NVX [NVKMS]: set-mode begin head=");LogHex(head);
    LogStr(" dpy=");LogHex(owner->NvkmsDpyIds[displayIndex]);
    LogStr(" resolution=");LogHex(width);LogStr("x");LogHex(height);
    LogStr("\n");
    ioctlOk = nvKmsIoctl(open, NVKMS_IOCTL_SET_MODE,
                         (NvU64)(ULONG_PTR)setMode, sizeof(*setMode));
    nvx_nvkms_lock_leave();
    LogStr("NVX [NVKMS]: set-mode ioctl=");LogHex(ioctlOk);
    LogStr(" top=");LogHex(setMode->reply.status);
    LogStr(" disp=");LogHex(setMode->reply.disp[dispIndex].status);
    LogStr(" head=");
    LogHex(setMode->reply.disp[dispIndex].head[head].status);
    LogStr(" dpy=");LogHex(owner->NvkmsDpyIds[displayIndex]);
    LogStr(" mode=");LogHex(width);LogStr("x");LogHex(height);
    LogStr("\n");
    {
        NvBool success = ioctlOk &&
        setMode->reply.status == NVKMS_SET_MODE_STATUS_SUCCESS &&
        setMode->reply.disp[dispIndex].status ==
            NVKMS_SET_MODE_ONE_DISP_STATUS_SUCCESS &&
        setMode->reply.disp[dispIndex].head[head].status ==
            NVKMS_SET_MODE_ONE_HEAD_STATUS_SUCCESS;
        nvx_nvkms_free(setMode);
        return success;
    }
}

/* WDDM primary scanout from a memory segment (DxgkDdiSetVidPnSourceAddress): register an NVKMS surface at `offset` inside the RM
 * memory object and flip the head's main layer to it with NVKMS_IOCTL_FLIP. Surfaces are cached per (memory, offset, pitch, size);
 * the entry a head is showing is never evicted. */
#define NVX_WDDM_FLIP_SURFACES 16U
static struct {
    NvKmsSurfaceHandle Handle;
    NvU32 RmClient, RmMemory, Pitch, Width, Height, Age;
    NvU64 Offset;
} g_NvxFlipSurf[NVX_WDDM_FLIP_SURFACES];
static NvU32 g_NvxFlipShown[2] = { 0xFFFFFFFFU, 0xFFFFFFFFU };
static NvU32 g_NvxFlipAge;

BOOLEAN nvx_nvkms_flip_offset(PNVX_DEVICE_EXTENSION owner, const NVX_WDDM_FLIP *f)
{
    nvkms_per_open_handle_t *open;
    struct NvKmsFlipParams *flip;
    struct NvKmsFlipRequestOneHead *one;
    NvU32 i, slot = NVX_WDDM_FLIP_SURFACES, victim = NVX_WDDM_FLIP_SURFACES, head;
    NvBool ok;

    if (!owner || !f || !owner->NvkmsModuleLoaded || !owner->NvkmsDeviceAllocated || !owner->NvkmsNumDisps ||
        f->Display >= 2 || !f->RmMemory || !f->Pitch || !f->Width || !f->Height || f->Pitch < f->Width * 2U ||
        f->Offset > f->MemoryBytes || (NvU64)f->Pitch * f->Height > f->MemoryBytes - f->Offset)
        return FALSE;
    open = (nvkms_per_open_handle_t *)owner->NvkmsPerOpen;
    if (!open)
        return FALSE;
    head = f->Display; /* display 0 -> head 0, display 1 -> head 1 (as in IOCTL_VIDEO_SET_CURRENT_MODE) */
    flip = nvx_nvkms_alloc(sizeof(*flip) + sizeof(*one), NV_TRUE);
    if (!flip)
        return FALSE;
    one = (struct NvKmsFlipRequestOneHead *)(flip + 1);

    nvx_nvkms_lock_enter();
    for (i = 0; i < NVX_WDDM_FLIP_SURFACES; i++) {
        if (g_NvxFlipSurf[i].Handle && g_NvxFlipSurf[i].RmClient == f->RmClient && g_NvxFlipSurf[i].RmMemory == f->RmMemory &&
            g_NvxFlipSurf[i].Offset == f->Offset && g_NvxFlipSurf[i].Pitch == f->Pitch &&
            g_NvxFlipSurf[i].Width == f->Width && g_NvxFlipSurf[i].Height == f->Height) {
            slot = i;
            break;
        }
        if (i == g_NvxFlipShown[0] || i == g_NvxFlipShown[1])
            continue;
        if (victim == NVX_WDDM_FLIP_SURFACES || !g_NvxFlipSurf[i].Handle ||
            (g_NvxFlipSurf[victim].Handle && g_NvxFlipSurf[i].Age < g_NvxFlipSurf[victim].Age))
            victim = i;
    }
    if (slot == NVX_WDDM_FLIP_SURFACES) {
        struct NvKmsRegisterSurfaceParams reg;
        if (victim == NVX_WDDM_FLIP_SURFACES) {
            nvx_nvkms_lock_leave();
            nvx_nvkms_free(flip);
            return FALSE;
        }
        if (g_NvxFlipSurf[victim].Handle) {
            struct NvKmsUnregisterSurfaceParams unreg;
            RtlZeroMemory(&unreg, sizeof(unreg));
            unreg.request.deviceHandle = owner->NvkmsDeviceHandle;
            unreg.request.surfaceHandle = g_NvxFlipSurf[victim].Handle;
            (void)nvKmsIoctl(open, NVKMS_IOCTL_UNREGISTER_SURFACE, (NvU64)(ULONG_PTR)&unreg, sizeof(unreg));
            g_NvxFlipSurf[victim].Handle = 0;
        }
        RtlZeroMemory(&reg, sizeof(reg));
        reg.request.deviceHandle = owner->NvkmsDeviceHandle;
        reg.request.useFd = NV_FALSE;
        reg.request.rmClient = f->RmClient;
        reg.request.planes[0].u.rmObject = f->RmMemory;
        reg.request.planes[0].offset = f->Offset;
        reg.request.planes[0].pitch = f->Pitch;
        reg.request.planes[0].rmObjectSizeInBytes = f->MemoryBytes;
        reg.request.widthInPixels = f->Width;
        reg.request.heightInPixels = f->Height;
        reg.request.layout = NvKmsSurfaceMemoryLayoutPitch;
        reg.request.format = nvx_nvkms_scanout_format(f->Width, f->Pitch);
        reg.request.noDisplayCaching = NV_TRUE;
        reg.request.isoType = NVKMS_MEMORY_ISO;
        InterlockedExchange(&g_NvxNvkmsSurfaceRegistration, 1);
        ok = nvKmsIoctl(open, NVKMS_IOCTL_REGISTER_SURFACE, (NvU64)(ULONG_PTR)&reg, sizeof(reg));
        InterlockedExchange(&g_NvxNvkmsSurfaceRegistration, 0);
        if (!ok || !reg.reply.surfaceHandle) {
            nvx_nvkms_lock_leave();
            nvx_nvkms_free(flip);
            LogStr("NVX [NVKMS]: WDDM flip surface registration failed offset=");
            LogHex(f->Offset);LogStr(" pitch=");LogHex(f->Pitch);LogStr("\n");
            return FALSE;
        }
        slot = victim;
        g_NvxFlipSurf[slot].Handle = reg.reply.surfaceHandle;
        g_NvxFlipSurf[slot].RmClient = f->RmClient;
        g_NvxFlipSurf[slot].RmMemory = f->RmMemory;
        g_NvxFlipSurf[slot].Offset = f->Offset;
        g_NvxFlipSurf[slot].Pitch = f->Pitch;
        g_NvxFlipSurf[slot].Width = f->Width;
        g_NvxFlipSurf[slot].Height = f->Height;
    }
    g_NvxFlipSurf[slot].Age = ++g_NvxFlipAge;

    flip->request.deviceHandle = owner->NvkmsDeviceHandle;
    flip->request.pFlipHead = (NvU64)(ULONG_PTR)one;
    flip->request.numFlipHeads = 1;
    flip->request.commit = NV_TRUE;
    one->head = head;
    one->flip.layer[0].surface.handle[0] = g_NvxFlipSurf[slot].Handle;
    one->flip.layer[0].surface.specified = NV_TRUE;
    one->flip.layer[0].sizeIn.val.width = f->Width;
    one->flip.layer[0].sizeIn.val.height = f->Height;
    one->flip.layer[0].sizeIn.specified = NV_TRUE;
    one->flip.layer[0].sizeOut.val.width = f->Width;
    one->flip.layer[0].sizeOut.val.height = f->Height;
    one->flip.layer[0].sizeOut.specified = NV_TRUE;
    one->flip.layer[0].completionNotifier.specified = NV_TRUE;
    one->flip.layer[0].syncObjects.specified = NV_TRUE;
    ok = nvKmsIoctl(open, NVKMS_IOCTL_FLIP, (NvU64)(ULONG_PTR)flip, sizeof(*flip));
    if (ok)
        g_NvxFlipShown[head] = slot;
    nvx_nvkms_lock_leave();
    {
        static volatile LONG flipLog;
        if (!ok || __sync_fetch_and_add(&flipLog, 1) < 8) {
            LogStr("NVX [NVKMS]: WDDM flip ok=");LogHex(ok);LogStr(" head=");LogHex(head);
            LogStr(" offset=");LogHex(f->Offset);LogStr(" surf=");LogHex(g_NvxFlipSurf[slot].Handle);LogStr("\n");
        }
    }
    nvx_nvkms_free(flip);
    return ok ? TRUE : FALSE;
}

static NvKmsSurfaceHandle g_NvxCursorSurfaceHandle;
static ULONG g_NvxCursorRmClient;
static ULONG g_NvxCursorRmMemory;
static PVOID g_NvxCursorCpuPtr;
extern BOOLEAN nvx_openrm_alloc_cursor_surface(PNVX_DEVICE_EXTENSION owner,
    ULONG *rmClientOut, ULONG *rmMemoryOut, PVOID *cpuPtrOut);

BOOLEAN nvx_nvkms_set_cursor_image(PNVX_DEVICE_EXTENSION owner,
                                   const ULONG *argbPixels, ULONG width,
                                   ULONG height, BOOLEAN visible,
                                   ULONG displayIndex, ULONG head)
{
    nvkms_per_open_handle_t *open;
    struct NvKmsSetCursorImageParams params;
    NvU32 y;

    if (!owner || !owner->NvkmsModuleLoaded || !owner->NvkmsDeviceAllocated ||
        !owner->NvkmsNumDisps || !owner->OpenRmLifecycleState ||
        displayIndex >= 2 || head >= NVKMS_MAX_HEADS_PER_DISP)
        return FALSE;
    open = (nvkms_per_open_handle_t *)owner->NvkmsPerOpen;
    if (!open)
        return FALSE;

    nvx_nvkms_lock_enter();
    if ((visible || (argbPixels && width && height)) &&
        !g_NvxCursorSurfaceHandle) {
        BOOLEAN allocOk = TRUE;
        BOOLEAN regOk = FALSE;
        if (!g_NvxCursorRmMemory) {
            allocOk = nvx_openrm_alloc_cursor_surface(owner, &g_NvxCursorRmClient,
                &g_NvxCursorRmMemory, &g_NvxCursorCpuPtr);
        }
        if (g_NvxCursorRmMemory && g_NvxCursorCpuPtr && g_NvxCursorRmClient) {
            struct NvKmsRegisterSurfaceParams reg;
            RtlZeroMemory(&reg, sizeof(reg));
            reg.request.deviceHandle = owner->NvkmsDeviceHandle;
            reg.request.useFd = NV_FALSE;
            reg.request.rmClient = g_NvxCursorRmClient;
            reg.request.planes[0].u.rmObject = g_NvxCursorRmMemory;
            reg.request.planes[0].offset = 0;
            reg.request.planes[0].pitch = 64U * 4U;
            reg.request.planes[0].rmObjectSizeInBytes = 64U * 64U * 4U;
            reg.request.widthInPixels = 64U;
            reg.request.heightInPixels = 64U;
            reg.request.layout = NvKmsSurfaceMemoryLayoutPitch;
            reg.request.format = NvKmsSurfaceMemoryFormatA8R8G8B8;
            reg.request.noDisplayCaching = NV_TRUE;
            reg.request.isoType = NVKMS_MEMORY_ISO;
            regOk = nvKmsIoctl(open, NVKMS_IOCTL_REGISTER_SURFACE,
                               (NvU64)(ULONG_PTR)&reg, sizeof(reg));
            if (regOk) {
                g_NvxCursorSurfaceHandle = reg.reply.surfaceHandle;
            }
        }
        {
            static volatile LONG cursorInitLog;
            if (__sync_fetch_and_add(&cursorInitLog, 1) < 4) {
                LogStr("NVX [CURSOR]: init allocOk=");LogHex(allocOk);
                LogStr(" rmMem=");LogHex(g_NvxCursorRmMemory);
                LogStr(" regOk=");LogHex(regOk);
                LogStr(" surf=");LogHex(g_NvxCursorSurfaceHandle);
                LogStr("\n");
            }
        }
    }

    /* A zero-size request only restores visibility. Preserve the previously
     * uploaded pixels when Windows moves the pointer back onto this PDEV. */
    if (g_NvxCursorCpuPtr && argbPixels && width && height) {
        NvU32 *dst = (NvU32 *)g_NvxCursorCpuPtr;
        NvU32 copyW = width > 64U ? 64U : (NvU32)width;
        NvU32 copyH = height > 64U ? 64U : (NvU32)height;
        RtlZeroMemory(dst, 64U * 64U * 4U);
        for (y = 0; y < copyH; ++y) {
            RtlCopyMemory(dst + y * 64U, argbPixels + y * width, copyW * 4U);
        }
    }

    if ((visible || (argbPixels && width && height)) &&
        !g_NvxCursorSurfaceHandle) {
        nvx_nvkms_lock_leave();
        return FALSE;
    }

    RtlZeroMemory(&params, sizeof(params));
    params.request.deviceHandle = owner->NvkmsDeviceHandle;
    /* Mode setting maps both DpyIds through dispHandles[0]; preserve that
       mapping for cursor requests and select the Dpy's assigned NVKMS head. */
    params.request.dispHandle = owner->NvkmsDispHandles[0];
    params.request.head = head;
    params.request.common.surfaceHandle[0] =
        visible ? g_NvxCursorSurfaceHandle : 0;
    if (visible && g_NvxCursorSurfaceHandle) {
        params.request.common.cursorCompParams.colorKeySelect =
            NVKMS_COMPOSITION_COLOR_KEY_SELECT_DISABLE;
        /* Match upstream NVKMS/KAPI: cursor alpha mode is blendingMode[1]. */
        params.request.common.cursorCompParams.blendingMode[1] =
            NVKMS_COMPOSITION_BLENDING_MODE_PREMULT_ALPHA;
    }
    {
        static volatile LONG cursorSetLog;
        NvBool ok = nvKmsIoctl(open, NVKMS_IOCTL_SET_CURSOR_IMAGE,
                               (NvU64)(ULONG_PTR)&params, sizeof(params));
        if (__sync_fetch_and_add(&cursorSetLog, 1) < 4) {
            LogStr("NVX [CURSOR]: set ok=");LogHex(ok);
            LogStr(" visible=");LogHex(visible);
            LogStr(" display=");LogHex(displayIndex);
            LogStr(" dispHandle=");LogHex(params.request.dispHandle);
            LogStr(" head=");LogHex(head);
            LogStr(" surf=");LogHex(g_NvxCursorSurfaceHandle);LogStr("\n");
        }
        nvx_nvkms_lock_leave();
        return ok ? TRUE : FALSE;
    }
}

BOOLEAN nvx_nvkms_move_cursor(PNVX_DEVICE_EXTENSION owner, LONG x, LONG y,
                              ULONG displayIndex, ULONG head)
{
    nvkms_per_open_handle_t *open;
    struct NvKmsMoveCursorParams params;
    NvBool ok;

    if (!owner || !owner->NvkmsModuleLoaded || !owner->NvkmsDeviceAllocated ||
        !owner->NvkmsNumDisps || displayIndex >= 2 ||
        head >= NVKMS_MAX_HEADS_PER_DISP)
        return FALSE;
    open = (nvkms_per_open_handle_t *)owner->NvkmsPerOpen;
    if (!open)
        return FALSE;

    nvx_nvkms_lock_enter();
    RtlZeroMemory(&params, sizeof(params));
    params.request.deviceHandle = owner->NvkmsDeviceHandle;
    params.request.dispHandle = owner->NvkmsDispHandles[0];
    params.request.head = head;
    params.request.common.x = x;
    params.request.common.y = y;
    ok = nvKmsIoctl(open, NVKMS_IOCTL_MOVE_CURSOR,
                    (NvU64)(ULONG_PTR)&params, sizeof(params));
    {
        static volatile LONG cursorMoveLogCount;
        if (__sync_fetch_and_add(&cursorMoveLogCount, 1) < 16) {
            LogStr("NVX [CURSOR]: move ok=");LogHex(ok);
            LogStr(" display=");LogHex(displayIndex);
            LogStr(" dispHandle=");LogHex(params.request.dispHandle);
            LogStr(" head=");LogHex(head);
            LogStr(" x=");LogHex(x);LogStr(" y=");LogHex(y);LogStr("\n");
        }
    }
    nvx_nvkms_lock_leave();
    return ok ? TRUE : FALSE;
}

void nvx_nvkms_detach(PNVX_DEVICE_EXTENSION owner)
{
    nvkms_per_open_handle_t *open;
    LONG adapters;

    if (!owner || !owner->NvkmsModuleLoaded)
        return;
    open = (nvkms_per_open_handle_t *)owner->NvkmsPerOpen;
    nvx_nvkms_lock_enter();
    if (owner->NvkmsDeviceAllocated && open) {
        struct NvKmsFreeDeviceParams params;
        RtlZeroMemory(&params, sizeof(params));
        params.request.deviceHandle = owner->NvkmsDeviceHandle;
        (void)nvKmsIoctl(open, NVKMS_IOCTL_FREE_DEVICE,
                         (NvU64)(ULONG_PTR)&params, sizeof(params));
    }
    if (open)
        nvKmsClose(open);
    owner->NvkmsPerOpen = NULL;
    owner->NvkmsDeviceHandle = 0;
    owner->NvkmsDeviceAllocated = FALSE;
    owner->NvkmsModuleLoaded = FALSE;
    adapters = InterlockedDecrement(&g_NvxNvkmsAdapterCount);
    if (adapters == 0)
        nvx_nvkms_unload_if_unused();
    nvx_nvkms_lock_leave();
}
