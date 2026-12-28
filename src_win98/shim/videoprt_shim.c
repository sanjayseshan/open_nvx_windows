#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>
#include "videoprt_shim.h"
#include "miniport.h"
#include "nvx_gsp.h"
#include "nvx_firmware_blobs.h"
#include "win98_rm_abi.h"

/* VMM Service Call signatures */
extern void * __attribute__((stdcall)) _MapPhysToLinear(uint32_t physAddr, uint32_t nBytes, uint32_t flags);
extern void * __attribute__((stdcall)) _PageAllocate(uint32_t nPages, uint32_t pType, uint32_t VM, uint32_t AlignMask, uint32_t minPhys, uint32_t maxPhys, uint32_t *PhysAddr, uint32_t flags);
extern int    __attribute__((stdcall)) _PageFree(void *hMem, uint32_t flags);
extern uint32_t __attribute__((stdcall)) _CopyPageTable(uint32_t LinPgNum, uint32_t nPages, void *Buffer, uint32_t Flags);
extern void   __attribute__((stdcall)) Out_Debug_String(const char *str);
int __cdecl _vsnprintf(char *buffer, size_t size, const char *format,
                       va_list args);

/* Device extensions for Primary and Secondary heads */
NVX_DEVICE_EXTENSION *g_pPrimaryDevExt;
#define g_PrimaryDevExt (*g_pPrimaryDevExt)
#if !NVX_WIN98_SINGLE_MONITOR
static NVX_DEVICE_EXTENSION *g_pSecondaryDevExt;
#define g_SecondaryDevExt (*g_pSecondaryDevExt)
#endif

static ULONG g_NvxShimCurrentProcessId = 1;
static PVIDEO_HW_START_IO g_NvxMiniportStartIo;
static volatile ULONG g_NvxMiniportDispatchBusy;
static ULONG64 g_NvxScanoutGpuVa;
static NVX_WIN98_RM_EXPORTS g_RmExports = {0};

typedef struct NVX_WIN98_EVENT {
    PVOID Owner;
    ULONG Semaphore;
    ULONG Type;
    volatile LONG Signaled;
    ULONG Signature;
} NVX_WIN98_EVENT;

typedef struct NVX_WIN98_SPINLOCK {
    ULONG Signature;
    volatile ULONG Locked;
} NVX_WIN98_SPINLOCK;

#define NVX_WIN98_EVENT_SIGNATURE 0x4558564eUL
#define NVX_WIN98_EVENT_TAG       0x4558564eUL
#define NVX_WIN98_SPIN_SIGNATURE  0x4c53584eUL
#define NVX_VMM_BLOCK_SVC_INTS    0x00000001UL
#define NVX_VMM_BLOCK_ENABLE_INTS  0x00000004UL

extern ULONG __attribute__((stdcall)) _NvxVmmCreateSemaphore(ULONG);
extern VOID __attribute__((stdcall)) _NvxVmmDestroySemaphore(ULONG);
extern ULONG __attribute__((stdcall)) _NvxVmmWaitSemaphore(ULONG, ULONG);
extern volatile int32_t g_NvxCritDepth, g_NvxCritMax, g_NvxCritUnderflow;
extern ULONG __attribute__((stdcall)) _NvxVmmSignalSemaphore(ULONG);
extern ULONG __attribute__((stdcall)) _NvxVmmScheduleGlobalEvent(
    PVOID callback, PVOID referenceData);
extern ULONG __attribute__((stdcall)) _NvxVmmGetSystemTime(VOID);
extern uint32_t __attribute__((stdcall)) _NvxCallOnLargeStack(
    void *fn, uint32_t arg1, uint32_t arg2);

uint32_t g_NvxLargeStackBase = 0;
uint32_t g_NvxLargeStackTop = 0;

typedef struct NVX_VXD_POOL_HEADER {
    uint32_t signature;
    uint32_t pages;
} NVX_VXD_POOL_HEADER;

typedef struct NVX_WIN98_DPC_SLOT {
    volatile ULONG Busy;
    PVOID Owner;
    PMINIPORT_DPC_ROUTINE Routine;
    PVOID Context;
} NVX_WIN98_DPC_SLOT;

#define NVX_WIN98_DPC_SLOT_COUNT 16U
static NVX_WIN98_DPC_SLOT g_NvxWin98DpcSlots[NVX_WIN98_DPC_SLOT_COUNT];
extern VOID NvxVmmGlobalDpcCallback(VOID);
extern VOID NvxVmmDplibTimeoutCallback(VOID);

#define NVX_VXD_POOL_SIGNATURE 0x504e584eU
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET) || \
    defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE)
static void NvxShimLog(const char *str);
static void NvxShimLogHex(uint32_t val);
#endif
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET)
#define NVX_WIN98_VMM_LOOKUP_TARGET 0xC1900130UL
#endif
static uint32_t g_NvxVxdPoolCurrentBytes;
static uint32_t g_NvxVxdPoolPeakBytes;
static uint32_t g_NvxVxdPoolLargestRequest;
static uint32_t g_NvxVxdPoolAllocFailures;

#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET) || \
    defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE)
#define NVX_WIN98_VMM_TRACE_RANGE_START 0xC1800000UL
#define NVX_WIN98_VMM_TRACE_RANGE_END   0xC1A00000UL

static int NvxVmmTraceRangeOverlaps(uint32_t base, uint32_t bytes)
{
    if (!bytes || base >= NVX_WIN98_VMM_TRACE_RANGE_END)
        return 0;
    if (base >= NVX_WIN98_VMM_TRACE_RANGE_START)
        return 1;
    return bytes > NVX_WIN98_VMM_TRACE_RANGE_START - base;
}

#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET)
/* The Win98 VMM list-search capture was looking for C1900130. Record whether
 * that address belongs to a VideoPort pool allocation, and whether that pool
 * is later freed. This is deliberately sparse so the serial trace stays
 * useful during early boot. */
static void NvxShimTraceVmmTargetPool(const char *event, uint32_t base,
                                      uint32_t bytes, uint32_t request)
{
    uint32_t target = NVX_WIN98_VMM_LOOKUP_TARGET;
    if (bytes && target >= base && target - base < bytes) {
        NvxShimLog("NVX [WIN98-POOL-TARGET]: ");
        NvxShimLog(event);
        NvxShimLog(" base=");
        NvxShimLogHex(base);
        NvxShimLog(" bytes=");
        NvxShimLogHex(bytes);
        NvxShimLog(" request=");
        NvxShimLogHex(request);
        NvxShimLog(" targetOffset=");
        NvxShimLogHex(target - base);
        NvxShimLog("\n");
    }
}

static uint32_t g_NvxVmmTargetAllocationBase;
static uint32_t g_NvxVmmTargetAllocationPages;
#endif

/* Called by the common VMM service wrappers, so this also observes direct
 * _PageAllocate users in OpenRM and the shim, not only VideoPort pool calls. */
void NvxVmmTracePageAllocation(uint32_t base, uint32_t pages)
{
    uint32_t bytes = pages << 12;
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET)
    uint32_t target = NVX_WIN98_VMM_LOOKUP_TARGET;
    if (base && bytes && target >= base && target - base < bytes) {
        g_NvxVmmTargetAllocationBase = base;
        g_NvxVmmTargetAllocationPages = pages;
        NvxShimLog("NVX [WIN98-VMM-PAGE-TARGET]: ALLOC base=");
        NvxShimLogHex(base);
        NvxShimLog(" pages=");
        NvxShimLogHex(pages);
        NvxShimLog(" offset=");
        NvxShimLogHex(target - base);
        NvxShimLog("\n");
    }
#endif
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE)
    if (base && NvxVmmTraceRangeOverlaps(base, bytes)) {
        NvxShimLog("NVX [WIN98-VMM-PAGE-RANGE]: ALLOC base=");
        NvxShimLogHex(base);
        NvxShimLog(" pages=");
        NvxShimLogHex(pages);
        NvxShimLog("\n");
    }
#endif
}

void NvxVmmTracePageFree(uint32_t base)
{
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET)
    if (base && base == g_NvxVmmTargetAllocationBase) {
        NvxShimLog("NVX [WIN98-VMM-PAGE-TARGET]: FREE base=");
        NvxShimLogHex(base);
        NvxShimLog(" pages=");
        NvxShimLogHex(g_NvxVmmTargetAllocationPages);
        NvxShimLog("\n");
        g_NvxVmmTargetAllocationBase = 0;
        g_NvxVmmTargetAllocationPages = 0;
    }
#endif
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE)
    if (base >= NVX_WIN98_VMM_TRACE_RANGE_START &&
        base < NVX_WIN98_VMM_TRACE_RANGE_END) {
        NvxShimLog("NVX [WIN98-VMM-PAGE-RANGE]: FREE base=");
        NvxShimLogHex(base);
        NvxShimLog("\n");
    }
#endif
}
#endif

#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE)
static void NvxShimTraceVmmRangePool(const char *event, uint32_t base,
                                    uint32_t bytes, uint32_t request)
{
    if (NvxVmmTraceRangeOverlaps(base, bytes)) {
        NvxShimLog("NVX [WIN98-POOL-RANGE]: ");
        NvxShimLog(event);
        NvxShimLog(" base=");
        NvxShimLogHex(base);
        NvxShimLog(" bytes=");
        NvxShimLogHex(bytes);
        NvxShimLog(" request=");
        NvxShimLogHex(request);
        NvxShimLog("\n");
    }
}
#endif

/* I/O Port helpers */
static inline void outl(uint16_t port, uint32_t val) {
    __asm__ __volatile__("outl %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint32_t inl(uint16_t port) {
    uint32_t val;
    __asm__ __volatile__("inl %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}
static inline void outb(uint16_t port, uint8_t val) {
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}
static inline uint8_t inb(uint16_t port) {
    uint8_t val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

/* Logging: every message goes to a resident ring (flushed to C:\NVXLOG.TXT at
 * safe points, for machines without a serial port) and to COM1. COM1 is
 * dropped for good when no UART answers, so a bare-metal boot is not slowed. */
#define NVX_LOG_RING_SIZE 0x80000U
static char g_NvxLogRing[NVX_LOG_RING_SIZE];
static volatile uint32_t g_NvxLogWrite;      /* bytes ever appended */
static volatile uint32_t g_NvxLogFlushed;    /* bytes already in the file */
static volatile uint32_t g_NvxLogDropped;
static uint32_t g_NvxLogFileOff;
static uint32_t g_NvxLogFileOpened;
static volatile uint32_t g_NvxLogBusy;
static volatile uint32_t g_NvxLogAuto;       /* allow flush from inside NvxShimLog */
static uint32_t g_NvxLogSerialDead;
static uint32_t g_NvxLogFileFailures;
static uint32_t g_NvxLogRetry, g_NvxLogSkipIF, g_NvxLogSkipCrit, g_NvxLogSkipBusy;
static uint32_t g_NvxLogFlushOk, g_NvxLogLastErr, g_NvxLogErrReports;
static void NvxShimLogFlush(void);

extern int __attribute__((stdcall)) _R0_OpenLogFile(const char *path, uint32_t truncate, uint32_t *phFile);
extern int __attribute__((stdcall)) _R0_WriteFileAt(uint32_t hFile, uint32_t count, const void *buf, uint32_t fileOffset, uint32_t *pWritten);
extern int __attribute__((stdcall)) _R0_CloseFile(uint32_t hFile);

static int NvxShimLogSerialByte(uint8_t c) {
    if (g_NvxLogSerialDead)
        return 0;
    for (uint32_t to = 0; to < 4096; to++) {
        uint8_t st = inb(0x3FD);
        if (st == 0xFF)
            break;
        if (st & 0x20) {
            outb(0x3F8, c);
            return 1;
        }
    }
    g_NvxLogSerialDead = 1;
    return 0;
}

/* Serial-only status text (never enters the ring), so file-log problems are
 * visible even when the file itself is what is broken. */
static void NvxShimSerialStr(const char *t) {
    while (*t) {
        if (*t == '\n') (void)NvxShimLogSerialByte('\r');
        (void)NvxShimLogSerialByte((uint8_t)*t++);
    }
}
static void NvxShimSerialHex(uint32_t v) {
    static const char hx[] = "0123456789ABCDEF";
    for (int i = 7; i >= 0; i--) (void)NvxShimLogSerialByte((uint8_t)hx[(v >> (i * 4)) & 0xF]);
}

static void NvxShimLogRing(char c) {
    uint32_t pos = __sync_fetch_and_add(&g_NvxLogWrite, 1);
    if (pos - g_NvxLogFlushed >= NVX_LOG_RING_SIZE) {
        __sync_fetch_and_sub(&g_NvxLogWrite, 1);
        g_NvxLogDropped++;
        return;
    }
    g_NvxLogRing[pos & (NVX_LOG_RING_SIZE - 1U)] = c;
}

static void NvxShimLog(const char *str) {
    const char *s = str;
    while (*s) {
        if (*s == '\n') {
            NvxShimLogRing('\r');
            if (NvxShimLogSerialByte('\r')) { }
        }
        NvxShimLogRing(*s);
        (void)NvxShimLogSerialByte((uint8_t)*s);
        s++;
    }
    if (g_NvxLogAuto && g_NvxLogWrite - g_NvxLogFlushed >= 4096U)
        NvxShimLogFlush();
}

/* Ring-only append for text the miniport already sent to COM1 itself. */
void NvxShimLogRingOnlyImpl(const char *str) {
    while (*str) {
        if (*str == '\n')
            NvxShimLogRing('\r');
        NvxShimLogRing(*str++);
    }
    if (g_NvxLogAuto && g_NvxLogWrite - g_NvxLogFlushed >= 4096U)
        NvxShimLogFlush();
}

/* Append pending ring bytes to C:\NVXLOG.TXT. Only from thread context with
 * interrupts enabled and outside RM critical sections; elsewhere it is a no-op
 * and the bytes wait for the next safe point. */
#ifndef NVX_WIN98_LOGFILE
#define NVX_WIN98_LOGFILE 0   /* IFS file I/O from DIOC context; serial is the log */
#endif
static void NvxShimLogFlush(void) {
    static const char path[] = "C:\\NVXLOG.TXT";
    uint32_t flags, pending, hFile = 0;
    if (!NVX_WIN98_LOGFILE) {
        /* Serial already carried the bytes; just recycle the ring. */
        g_NvxLogFlushed = g_NvxLogWrite;
        return;
    }
    if (g_NvxLogFileFailures > 8) {
        /* Never give up for good: retry now and then so a transient IFSMgr
         * failure (file busy, Win16 lock) does not end the disk log. */
        if (++g_NvxLogRetry & 0x1FU)
            return;
        g_NvxLogFileFailures = 6;
    }
    __asm__ __volatile__("pushfl; popl %0" : "=r"(flags));
    if (!(flags & 0x200U)) {
        if ((g_NvxLogSkipIF++ & 0x3FFU) == 0)
            { NvxShimSerialStr("NVX [LOGFILE]: skip IF=0 n="); NvxShimSerialHex(g_NvxLogSkipIF); NvxShimSerialStr("\n"); }
        return;
    }
    if (g_NvxCritDepth != 0) {
        if ((g_NvxLogSkipCrit++ & 0x3FFU) == 0)
            { NvxShimSerialStr("NVX [LOGFILE]: skip critDepth="); NvxShimSerialHex((uint32_t)g_NvxCritDepth); NvxShimSerialStr(" n="); NvxShimSerialHex(g_NvxLogSkipCrit); NvxShimSerialStr("\n"); }
        return;
    }
    if (!__sync_bool_compare_and_swap(&g_NvxLogBusy, 0, 1)) {
        if ((g_NvxLogSkipBusy++ & 0x3FFU) == 0)
            { NvxShimSerialStr("NVX [LOGFILE]: skip busy n="); NvxShimSerialHex(g_NvxLogSkipBusy); NvxShimSerialStr("\n"); }
        return;
    }
    pending = g_NvxLogWrite - g_NvxLogFlushed;
    if (!pending && g_NvxLogFileOpened && !g_NvxLogDropped) {
        g_NvxLogBusy = 0;
        return;
    }
    {
        int orc = _R0_OpenLogFile(path, g_NvxLogFileOpened ? 0 : 1, &hFile);
        if (orc != 0 || !hFile) {
            g_NvxLogFileFailures++;
            g_NvxLogLastErr = (uint32_t)orc;
            if (g_NvxLogErrReports++ < 12) {
                NvxShimSerialStr("NVX [LOGFILE]: open failed err=");
                NvxShimSerialHex((uint32_t)orc);
                NvxShimSerialStr(" pending=");
                NvxShimSerialHex(pending);
                NvxShimSerialStr(" skipIF=");
                NvxShimSerialHex(g_NvxLogSkipIF);
                NvxShimSerialStr(" skipCrit=");
                NvxShimSerialHex(g_NvxLogSkipCrit);
                NvxShimSerialStr("\n");
            }
            g_NvxLogBusy = 0;
            return;
        }
    }
    g_NvxLogFileOpened = 1;
    while (pending) {
        uint32_t start = g_NvxLogFlushed & (NVX_LOG_RING_SIZE - 1U);
        uint32_t chunk = pending;
        uint32_t wrote = 0;
        if (chunk > NVX_LOG_RING_SIZE - start)
            chunk = NVX_LOG_RING_SIZE - start;
        if (chunk > 16384U)
            chunk = 16384U;
        {
            int wrc = _R0_WriteFileAt(hFile, chunk, g_NvxLogRing + start, g_NvxLogFileOff, &wrote);
            if (wrc != 0 || !wrote) {
                g_NvxLogFileFailures++;
                if (g_NvxLogErrReports++ < 12) {
                    NvxShimSerialStr("NVX [LOGFILE]: write failed err=");
                    NvxShimSerialHex((uint32_t)wrc);
                    NvxShimSerialStr(" off=");
                    NvxShimSerialHex(g_NvxLogFileOff);
                    NvxShimSerialStr("\n");
                }
                break;
            }
        }
        g_NvxLogFileOff += wrote;
        g_NvxLogFlushed += wrote;
        pending -= wrote;
    }
    if (g_NvxLogDropped) {
        static const char msg[] = "\r\n[NVXLOG: ring overflow, some messages dropped]\r\n";
        uint32_t wrote = 0;
        if (_R0_WriteFileAt(hFile, sizeof(msg) - 1, msg, g_NvxLogFileOff, &wrote) == 0)
            g_NvxLogFileOff += wrote;
        g_NvxLogDropped = 0;
    }
    _R0_CloseFile(hFile);
    g_NvxLogBusy = 0;
    if (++g_NvxLogFlushOk <= 40U || (g_NvxLogFlushOk & 0xFFU) == 1U) {
        NvxShimSerialStr("NVX [LOGFILE]: flushed total=");
        NvxShimSerialHex(g_NvxLogFileOff);
        NvxShimSerialStr(" pending=");
        NvxShimSerialHex(g_NvxLogWrite - g_NvxLogFlushed);
        NvxShimSerialStr(" skipIF=");
        NvxShimSerialHex(g_NvxLogSkipIF);
        NvxShimSerialStr(" skipCrit=");
        NvxShimSerialHex(g_NvxLogSkipCrit);
        NvxShimSerialStr(" skipBusy=");
        NvxShimSerialHex(g_NvxLogSkipBusy);
        NvxShimSerialStr("\n");
    }
}

static void NvxShimLogHex(uint32_t val) {
    char buf[9];
    const char hex[] = "0123456789ABCDEF";
    for (int i = 7; i >= 0; i--) {
        buf[i] = hex[val & 0xF];
        val >>= 4;
    }
    buf[8] = '\0';
    NvxShimLog(buf);
}

/* Diagnostic: after a failed large _PageAllocate, find out whether the VMM is
 * out of lockable pages or out of a contiguous linear range. Probes single
 * allocations of growing size, then counts how many 64-page chunks it can
 * still lock (all released immediately). Runs for the first few failures. */
static void *g_NvxProbeChunks[4096];
extern volatile uint32_t g_NvxGartLiveBytes, g_NvxGartLiveCount;
extern uint32_t __attribute__((stdcall)) _PageReserve(uint32_t page, uint32_t npages, uint32_t flags);
#define _NvxProbePageReserve _PageReserve
void NvxWin98VmmProbe(uint32_t failedPages) {
    static uint32_t runs;
    static const uint32_t sizes[] = {64, 256, 512, 1024, 2048, 4096};
    uint32_t phys, i, n = 0;
    if (runs++ >= 3) return;
    NvxShimLog("NVX [VMM-PROBE]: gartLiveBytes=");
    NvxShimLogHex(g_NvxGartLiveBytes);
    NvxShimLog(" gartLiveCount=");
    NvxShimLogHex(g_NvxGartLiveCount);
    NvxShimLog(" failed pages=");
    NvxShimLogHex(failedPages);
    NvxShimLog(" single-alloc ok:");
    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        void *m = _PageAllocate(sizes[i], 1, 0, 0, 0, 0xffffffffU, &phys, 0x00000009U);
        NvxShimLog(" ");
        NvxShimLogHex(sizes[i]);
        NvxShimLog(m ? "=Y" : "=N");
        if (m) _PageFree(m, 0);
    }
    while (n < 4096) {
        void *m = _PageAllocate(64, 1, 0, 0, 0, 0xffffffffU, &phys, 0x00000009U);
        if (!m) break;
        g_NvxProbeChunks[n++] = m;
    }
    NvxShimLog(" chunks64-lockable=");
    NvxShimLogHex(n);
    while (n) _PageFree(g_NvxProbeChunks[--n], 0);
    {
        /* Linear-only reservations: if these succeed while the fixed
         * allocations above fail, the limit is lockable physical pages,
         * not system-arena address space. */
        static const uint32_t rs[] = {0x200, 0x1000, 0x4000};
        static const uint32_t arenas[] = {0x80080000U /* PR_SYSTEM */, 0x80060000U /* PR_SHARED */};
        uint32_t a;
        for (a = 0; a < 2; ++a) {
            NvxShimLog(a ? " reserve-shared:" : " reserve-system:");
            for (i = 0; i < 3; ++i) {
                uint32_t r = _NvxProbePageReserve(arenas[a], rs[i], 0);
                NvxShimLog(" ");
                NvxShimLogHex(rs[i]);
                NvxShimLog((r && r != 0xffffffffU) ? "=Y" : "=N");
                if (r && r != 0xffffffffU) _PageFree((void *)(uintptr_t)r, 0);
            }
        }
    }
    NvxShimLog("\n");
}

void NvxShimLogPublic(const char *str) { NvxShimLog(str); }
void NvxShimLogHexPublic(uint32_t val) { NvxShimLogHex(val); }

static void NvxShimLogPoolStats(void) {
    NvxShimLog("NVX [WIN98-POOL]: current=");
    NvxShimLogHex(g_NvxVxdPoolCurrentBytes);
    NvxShimLog(" peak=");
    NvxShimLogHex(g_NvxVxdPoolPeakBytes);
    NvxShimLog(" largest=");
    NvxShimLogHex(g_NvxVxdPoolLargestRequest);
    NvxShimLog(" allocFailures=");
    NvxShimLogHex(g_NvxVxdPoolAllocFailures);
    NvxShimLog(" bytes at Init_Complete return\n");
}

/* VideoPort Register Access */
ULONG VPAPI VideoPortReadRegisterUlong(PULONG Register) {
    return *(volatile ULONG *)Register;
}

/* VideoPort event compatibility backed by VMM semaphores. Notification
 * events are re-signaled after a wake; synchronization events consume the
 * signaled state once. ClearEvent leaves any stale semaphore token to be
 * consumed and ignored by the next waiter, avoiding an unsafe kernel wait
 * while draining the VMM semaphore. */
VP_STATUS NTAPI VideoPortCreateEvent(PVOID HwDeviceExtension, ULONG Type,
                                     PVOID Context, PVOID *Event)
{
    NVX_WIN98_EVENT *event;
    (void)Context;
    if (!Event || Type > 1U)
        return ERROR_INVALID_PARAMETER;
    *Event = NULL;
    event = (NVX_WIN98_EVENT *)VideoPortAllocatePool(HwDeviceExtension,
        VpNonPagedPool, sizeof(*event), NVX_WIN98_EVENT_TAG);
    if (!event)
        return ERROR_NOT_ENOUGH_MEMORY;
    VideoPortZeroMemory(event, sizeof(*event));
    event->Semaphore = _NvxVmmCreateSemaphore(0);
    if (!event->Semaphore) {
        VideoPortFreePool(HwDeviceExtension, event);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    event->Owner = HwDeviceExtension;
    event->Type = Type;
    event->Signature = NVX_WIN98_EVENT_SIGNATURE;
    *Event = event;
    return NO_ERROR;
}

VP_STATUS NTAPI VideoPortDeleteEvent(PVOID HwDeviceExtension, PVOID Event)
{
    NVX_WIN98_EVENT *event = (NVX_WIN98_EVENT *)Event;
    if (!event || event->Signature != NVX_WIN98_EVENT_SIGNATURE ||
        event->Owner != HwDeviceExtension)
        return ERROR_INVALID_PARAMETER;
    event->Signature = 0;
    _NvxVmmDestroySemaphore(event->Semaphore);
    VideoPortFreePool(HwDeviceExtension, event);
    return NO_ERROR;
}

LONG NTAPI VideoPortSetEvent(PVOID HwDeviceExtension, PVOID Event)
{
    NVX_WIN98_EVENT *event = (NVX_WIN98_EVENT *)Event;
    LONG previous;
    if (!event || event->Signature != NVX_WIN98_EVENT_SIGNATURE ||
        event->Owner != HwDeviceExtension)
        return ERROR_INVALID_PARAMETER;
    previous = __sync_lock_test_and_set(&event->Signaled, 1);
    if (!previous && !_NvxVmmSignalSemaphore(event->Semaphore))
        return ERROR_INVALID_PARAMETER;
    return NO_ERROR;
}

VOID NTAPI VideoPortClearEvent(PVOID HwDeviceExtension, PVOID Event)
{
    NVX_WIN98_EVENT *event = (NVX_WIN98_EVENT *)Event;
    if (!event || event->Signature != NVX_WIN98_EVENT_SIGNATURE ||
        event->Owner != HwDeviceExtension)
        return;
    __sync_lock_test_and_set(&event->Signaled, 0);
}

VP_STATUS NTAPI VideoPortWaitForSingleObject(PVOID HwDeviceExtension,
                                              PVOID Event,
                                              PLARGE_INTEGER Timeout)
{
    NVX_WIN98_EVENT *event = (NVX_WIN98_EVENT *)Event;
    if (!event || event->Signature != NVX_WIN98_EVENT_SIGNATURE ||
        event->Owner != HwDeviceExtension || Timeout)
        return ERROR_INVALID_PARAMETER;
    for (;;) {
        if (!_NvxVmmWaitSemaphore(event->Semaphore,
                NVX_VMM_BLOCK_SVC_INTS | NVX_VMM_BLOCK_ENABLE_INTS))
            return ERROR_INVALID_PARAMETER;
        if (!__sync_val_compare_and_swap(&event->Signaled, 0, 0))
            continue;
        if (event->Type == 0U) {
            /* Notification events remain set and wake all waiters. */
            if (!_NvxVmmSignalSemaphore(event->Semaphore))
                return ERROR_INVALID_PARAMETER;
            return NO_ERROR;
        }
        if (__sync_lock_test_and_set(&event->Signaled, 0))
            return NO_ERROR;
    }
}

VP_STATUS NTAPI VideoPortCreateSpinLock(PVOID HwDeviceExtension,
                                        PVOID *SpinLock)
{
    NVX_WIN98_SPINLOCK *lock;
    if (!SpinLock)
        return ERROR_INVALID_PARAMETER;
    *SpinLock = NULL;
    lock = (NVX_WIN98_SPINLOCK *)VideoPortAllocatePool(HwDeviceExtension,
        VpNonPagedPool, sizeof(*lock), NVX_WIN98_SPIN_SIGNATURE);
    if (!lock)
        return ERROR_NOT_ENOUGH_MEMORY;
    VideoPortZeroMemory(lock, sizeof(*lock));
    lock->Signature = NVX_WIN98_SPIN_SIGNATURE;
    *SpinLock = lock;
    return NO_ERROR;
}

VP_STATUS NTAPI VideoPortDeleteSpinLock(PVOID HwDeviceExtension,
                                        PVOID SpinLock)
{
    NVX_WIN98_SPINLOCK *lock = (NVX_WIN98_SPINLOCK *)SpinLock;
    if (!lock || lock->Signature != NVX_WIN98_SPIN_SIGNATURE || lock->Locked)
        return ERROR_INVALID_PARAMETER;
    lock->Signature = 0;
    VideoPortFreePool(HwDeviceExtension, lock);
    return NO_ERROR;
}

UCHAR NTAPI VideoPortGetCurrentIrql(VOID)
{
    ULONG flags;
    __asm__ __volatile__("pushfl; popl %0" : "=r"(flags));
    return (flags & 0x200U) ? 0U : 2U;
}

VOID NTAPI VideoPortAcquireSpinLock(PVOID HwDeviceExtension, PVOID SpinLock,
                                    PUCHAR OldIrql)
{
    NVX_WIN98_SPINLOCK *lock = (NVX_WIN98_SPINLOCK *)SpinLock;
    ULONG flags;
    (void)HwDeviceExtension;
    if (!lock || lock->Signature != NVX_WIN98_SPIN_SIGNATURE || !OldIrql)
        return;
    __asm__ __volatile__("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    *OldIrql = (UCHAR)((flags & 0x200U) ? 0U : 2U);
    while (__sync_lock_test_and_set(&lock->Locked, 1U)) {
        while (lock->Locked)
            __asm__ __volatile__("pause" : : : "memory");
    }
}

VOID NTAPI VideoPortReleaseSpinLock(PVOID HwDeviceExtension, PVOID SpinLock,
                                    UCHAR OldIrql)
{
    NVX_WIN98_SPINLOCK *lock = (NVX_WIN98_SPINLOCK *)SpinLock;
    (void)HwDeviceExtension;
    if (!lock || lock->Signature != NVX_WIN98_SPIN_SIGNATURE)
        return;
    __sync_lock_release(&lock->Locked);
    if (OldIrql == 0U)
        __asm__ __volatile__("sti" : : : "memory");
}

VOID VPAPI VideoPortWriteRegisterUlong(PULONG Register, ULONG Value) {
    *(volatile ULONG *)Register = Value;
}

UCHAR VPAPI VideoPortReadRegisterUchar(PUCHAR Register) {
    return *(volatile UCHAR *)Register;
}

VOID VPAPI VideoPortWriteRegisterUchar(PUCHAR Register, UCHAR Value) {
    *(volatile UCHAR *)Register = Value;
}

USHORT VPAPI VideoPortReadRegisterUshort(PUSHORT Register) {
    return *(volatile USHORT *)Register;
}

VOID VPAPI VideoPortWriteRegisterUshort(PUSHORT Register, USHORT Value) {
    *(volatile USHORT *)Register = Value;
}

/* VideoPort Memory / Device Base */
/* The VMM has no service to release a _MapPhysToLinear window, so every
 * mapping is permanent. Reuse existing windows instead of exhausting the
 * linear address space when RM maps the same range repeatedly. */
#define NVX_PHYSMAP_CACHE 96
static struct { uint32_t phys, bytes; void *virt; } g_NvxPhysMap[NVX_PHYSMAP_CACHE];
static volatile LONG g_NvxPhysMapLock;

static void *NvxMapPhysCached(uint32_t phys, uint32_t bytes)
{
    void *virt = (void *)0xFFFFFFFF;
    int i, freeSlot = -1;
#ifdef NVX_WIN98_NO_PHYSMAP_CACHE
    return _MapPhysToLinear(phys, bytes, 0);
#endif
    while (__sync_lock_test_and_set(&g_NvxPhysMapLock, 1)) ;
    for (i = 0; i < NVX_PHYSMAP_CACHE; ++i) {
        if (g_NvxPhysMap[i].virt && phys >= g_NvxPhysMap[i].phys &&
            (uint64_t)phys + bytes <=
                (uint64_t)g_NvxPhysMap[i].phys + g_NvxPhysMap[i].bytes) {
            virt = (void *)((uint8_t *)g_NvxPhysMap[i].virt +
                            (phys - g_NvxPhysMap[i].phys));
            __sync_lock_release(&g_NvxPhysMapLock);
            return virt;
        }
        if (!g_NvxPhysMap[i].virt && freeSlot < 0) freeSlot = i;
    }
    virt = _MapPhysToLinear(phys, bytes, 0);
    if (virt != (void *)0xFFFFFFFF && virt && freeSlot >= 0) {
        g_NvxPhysMap[freeSlot].phys = phys;
        g_NvxPhysMap[freeSlot].bytes = bytes;
        g_NvxPhysMap[freeSlot].virt = virt;
    }
    __sync_lock_release(&g_NvxPhysMapLock);
    return virt;
}

PVOID VPAPI VideoPortGetDeviceBase(PVOID HwDeviceExtension, PHYSICAL_ADDRESS IoAddress, ULONG NumberOfBytes, UCHAR InIoSpace) {
    (void)HwDeviceExtension; (void)InIoSpace;
    uint32_t phys = IoAddress.LowPart;
    void *virt = NvxMapPhysCached(phys, NumberOfBytes);
    if (virt == (void *)0xFFFFFFFF) {
        NvxShimLog("NVX [SHIM]: _MapPhysToLinear failed for phys=0x");
        NvxShimLogHex(phys);
        NvxShimLog("\n");
        return NULL;
    }
    return virt;
}

VOID VPAPI VideoPortFreeDeviceBase(PVOID HwDeviceExtension, PVOID MappedAddress) {
    (void)HwDeviceExtension; (void)MappedAddress;
}

extern void *NvxWin98MapPagesUser(const ULONG_PTR *pfns, uint32_t firstPfn,
                                  uint32_t pages);
extern int NvxWin98UnmapPagesUser(void *address);

VP_STATUS VPAPI VideoPortMapMemory(PVOID HwDeviceExtension, PHYSICAL_ADDRESS PhysicalAddress, PULONG Length, PULONG InIoSpace, PVOID *VirtualAddress) {
    (void)HwDeviceExtension;
    if (!VirtualAddress || !Length) return ERROR_INVALID_PARAMETER;
    /* _MapPhysToLinear yields ring-0 only addresses. A user-mode request
     * gets a shared-arena alias with ring-3 PTEs instead (nvx_mdl_win98.c). */
    if (InIoSpace && (*InIoSpace & 0x2UL /* VIDEO_MEMORY_SPACE_USER_MODE */)) {
        uint32_t physUser = PhysicalAddress.LowPart;
        uint32_t offsetUser = physUser & 0xfffU;
        uint32_t pagesUser = (offsetUser + *Length + 0xfffU) >> 12;
        void *userVa;
        if (PhysicalAddress.HighPart || !*Length) {
            *VirtualAddress = NULL;
            return ERROR_NOT_SUPPORTED;
        }
        userVa = NvxWin98MapPagesUser(NULL, physUser >> 12, pagesUser);
        if (!userVa) {
            *VirtualAddress = NULL;
            return ERROR_INVALID_PARAMETER;
        }
        *VirtualAddress = (uint8_t *)userVa + offsetUser;
        *Length = pagesUser << 12;
        return NO_ERROR;
    }
    uint32_t phys = PhysicalAddress.LowPart;
    *VirtualAddress = NvxMapPhysCached(phys, *Length);
    return (*VirtualAddress != (PVOID)-1 && *VirtualAddress != NULL) ? NO_ERROR : ERROR_INVALID_PARAMETER;
}

VP_STATUS VPAPI VideoPortUnmapMemory(PVOID HwDeviceExtension, PVOID VirtualAddress, HANDLE ProcessHandle) {
    (void)HwDeviceExtension; (void)ProcessHandle;
    /* Ring-0 windows are permanent; ring-3 aliases are released. */
    if (VirtualAddress)
        (void)NvxWin98UnmapPagesUser(VirtualAddress);
    return NO_ERROR;
}

/* VideoPort DMA Common Buffer Allocation using VMM _PageAllocate */
/* Contiguous arena for multi-MB common buffers. _PageAllocate(PAGECONTIG)
 * fails for 2-4 MB once the Win98 pool is fragmented, which broke NVK buffer
 * allocation mid-benchmark (NULL map -> crash in the 3D app). The arena is
 * reserved at the first request, while memory is still unfragmented, and
 * sub-allocated with a page bitmap. */
#define NVX_ARENA_MIN_BYTES   (256U * 1024U)
#define NVX_ARENA_MAX_BYTES   (16U * 1024U * 1024U)
#define NVX_ARENA_MAX_PAGES   32768U
static uint8_t *g_NvxArena;
static uint32_t g_NvxArenaPhys, g_NvxArenaPages, g_NvxArenaTried;
static uint32_t g_NvxArenaBitmap[NVX_ARENA_MAX_PAGES / 32];

static void NvxArenaInit(void) {
    static const uint32_t sizesMb[] = { 32, 24, 16 };
    uint32_t i;
    if (g_NvxArenaTried) return;
    g_NvxArenaTried = 1;
    for (i = 0; i < 3 && !g_NvxArena; ++i) {
        uint32_t pages = sizesMb[i] * 256U, phys = 0;
        void *v = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x0000000F);
        if (!v) continue;
        if (phys && phys < 0x100000) phys <<= 12;
        if (!phys) {
            uint32_t pte = 0;
            if (_CopyPageTable(((uint32_t)v) >> 12, 1, &pte, 0) > 0)
                phys = pte & 0xFFFFF000;
        }
        if (!phys) { _PageFree(v, 0); continue; }
        g_NvxArena = (uint8_t *)v; g_NvxArenaPhys = phys; g_NvxArenaPages = pages;
    }
    NvxShimLog("NVX [SHIM]: contiguous arena pages=0x");
    NvxShimLogHex(g_NvxArenaPages);
    NvxShimLog(" phys=0x");
    NvxShimLogHex(g_NvxArenaPhys);
    NvxShimLog("\n");
}

static void *NvxArenaAlloc(uint32_t pages, uint32_t *physOut) {
    uint32_t start = 0, run = 0, p;
    if (!g_NvxArena || pages == 0 || pages > g_NvxArenaPages) return NULL;
    for (p = 0; p < g_NvxArenaPages; ++p) {
        if (g_NvxArenaBitmap[p >> 5] & (1U << (p & 31))) { run = 0; start = p + 1; continue; }
        if (++run == pages) {
            uint32_t q;
            for (q = start; q < start + pages; ++q) g_NvxArenaBitmap[q >> 5] |= 1U << (q & 31);
            *physOut = g_NvxArenaPhys + start * 4096U;
            {   /* RM expects zeroed common buffers */
                uint8_t *v = g_NvxArena + (size_t)start * 4096U;
                uint32_t n = pages * 4096U / 4U, *d = (uint32_t *)v;
                while (n--) *d++ = 0;
                return v;
            }
        }
    }
    return NULL;
}

static int NvxArenaFree(void *virt, uint32_t bytes) {
    uint32_t start, pages, q;
    if (!g_NvxArena || (uint8_t *)virt < g_NvxArena ||
        (uint8_t *)virt >= g_NvxArena + (size_t)g_NvxArenaPages * 4096U)
        return 0;
    start = (uint32_t)(((uint8_t *)virt - g_NvxArena) / 4096U);
    pages = (bytes + 4095U) / 4096U;
    for (q = start; q < start + pages && q < g_NvxArenaPages; ++q)
        g_NvxArenaBitmap[q >> 5] &= ~(1U << (q & 31));
    return 1;
}

PVOID VPAPI VideoPortAllocateCommonBuffer(PVOID HwDeviceExtension, PVOID DmaAdapter, ULONG DesiredLength, PPHYSICAL_ADDRESS LogicalAddress, BOOLEAN CacheEnabled, PVOID Reserved) {
    (void)HwDeviceExtension; (void)DmaAdapter; (void)CacheEnabled; (void)Reserved;
    uint32_t pages = (DesiredLength + 4095) / 4096;
    uint32_t phys = 0;
    if (DesiredLength >= NVX_ARENA_MIN_BYTES && DesiredLength <= NVX_ARENA_MAX_BYTES) {
        uint32_t ap = 0;
        void *av;
        NvxArenaInit();
        av = NvxArenaAlloc(pages, &ap);
        if (av) {
            if (LogicalAddress) { LogicalAddress->LowPart = ap; LogicalAddress->HighPart = 0; }
            return av;
        }
    }

    /* VMM _PageAllocate flags:
     * PAGEZEROINIT (0x0001) | PAGEUSEALIGN (0x0002) | PAGECONTIG (0x0004) | PAGEFIXED (0x0008) = 0x000F
     * pType = 1 (PG_SYS: system global non-pageable memory)
     * minPhys = 0, maxPhys = 0x000FFFFF (pages up to 4GB)
     */
    void *virt = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x0000000F);
    if (!virt) {
        /* Fallback without zero-init */
        virt = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x0000000E);
    }
    if (!virt) {
        /* Fallback with unconstrained pages */
        virt = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x0000000B);
    }
    if (!virt) {
        NvxShimLog("NVX [SHIM]: _PageAllocate failed!\n");
        return NULL;
    }

    uint32_t physAddr = (phys != 0 && phys < 0x100000) ? (phys << 12) : phys;

    /* If phys is still 0, query PTE via _CopyPageTable */
    if (physAddr == 0) {
        uint32_t pte = 0;
        uint32_t ret = _CopyPageTable(((uint32_t)virt) >> 12, 1, &pte, 0);
        NvxShimLog("NVX [SHIM]: _CopyPageTable ret=0x");
        NvxShimLogHex(ret);
        NvxShimLog(" pte=0x");
        NvxShimLogHex(pte);
        NvxShimLog("\n");
        if (ret > 0 && (pte & 0xFFFFF000)) {
            physAddr = (pte & 0xFFFFF000);
        }
    }

    if (LogicalAddress) {
        LogicalAddress->LowPart = physAddr;
        LogicalAddress->HighPart = 0;
    }
    NvxShimLog("NVX [SHIM]: CommonBuffer Virt=0x");
    NvxShimLogHex((uint32_t)virt);
    NvxShimLog(" Phys=0x");
    NvxShimLogHex(physAddr);
    NvxShimLog("\n");
    return virt;
}

VOID VPAPI VideoPortFreeCommonBuffer(PVOID HwDeviceExtension, ULONG Length, PVOID VirtualAddress, PHYSICAL_ADDRESS LogicalAddress, BOOLEAN CacheEnabled) {
    (void)HwDeviceExtension; (void)Length; (void)LogicalAddress; (void)CacheEnabled;
    if (VirtualAddress && NvxArenaFree(VirtualAddress, Length))
        return;
    if (VirtualAddress) {
        _PageFree(VirtualAddress, 0);
    }
}

BOOLEAN VPAPI VideoPortQueueDpc(PVOID HwDeviceExtension,
                                PMINIPORT_DPC_ROUTINE CallbackRoutine,
                                PVOID Context)
{
    static volatile ULONG traceCount;
    ULONG i;
    ULONG traceSlot = __sync_fetch_and_add(&traceCount, 1);
    if (!HwDeviceExtension || !CallbackRoutine)
        return FALSE;
    for (i = 0; i < NVX_WIN98_DPC_SLOT_COUNT; ++i) {
        NVX_WIN98_DPC_SLOT *slot = &g_NvxWin98DpcSlots[i];
        if (__sync_bool_compare_and_swap(&slot->Busy, 0, 1)) {
            slot->Owner = HwDeviceExtension;
            slot->Routine = CallbackRoutine;
            slot->Context = Context;
            if (traceSlot < 64) {
                NvxShimLog("NVX [WIN98-DPC]: queue routine=");
                NvxShimLogHex((uint32_t)(uintptr_t)CallbackRoutine);
                NvxShimLog(" context=");
                NvxShimLogHex((uint32_t)(uintptr_t)Context);
                NvxShimLog(" owner=");
                NvxShimLogHex((uint32_t)(uintptr_t)HwDeviceExtension);
                NvxShimLog("\n");
            }
            if (_NvxVmmScheduleGlobalEvent(
                    (PVOID)NvxVmmGlobalDpcCallback, slot)) {
                if (traceSlot < 64)
                    NvxShimLog("NVX [WIN98-DPC]: global event scheduled\n");
                return TRUE;
            }
            slot->Owner = NULL;
            slot->Routine = NULL;
            slot->Context = NULL;
            __sync_lock_release(&slot->Busy);
            if (traceSlot < 64)
                NvxShimLog("NVX [WIN98-DPC]: global event scheduling failed\n");
            return FALSE;
        }
    }
    if (traceSlot < 64)
        NvxShimLog("NVX [WIN98-DPC]: no free callback slot\n");
    return FALSE;
}

static void NvxEnsureLargeStack(void);
static void NvxMaskGpuIntx(void);
static uint32_t __cdecl NvxRunQueuedDpcBody(uint32_t slotArg, uint32_t unused);
static uint32_t __cdecl NvxRunDplibTimeoutBody(uint32_t ctxArg, uint32_t unused);

/* RM callbacks need the 64 KiB stack; VMM event/timer contexts are tiny. */
VOID __attribute__((stdcall)) NvxVxDRunQueuedDpc(NVX_WIN98_DPC_SLOT *slot)
{
#if defined(NVX_WIN98_DIAG_NO_EVENT_STACK)
    (void)NvxRunQueuedDpcBody((uint32_t)(uintptr_t)slot, 0);
#else
    NvxEnsureLargeStack();
    (void)_NvxCallOnLargeStack((void *)NvxRunQueuedDpcBody, (uint32_t)(uintptr_t)slot, 0);
#endif
}

static VOID NvxVxDRunQueuedDpcImpl(NVX_WIN98_DPC_SLOT *slot)
{
    static volatile ULONG traceCount;
    PMINIPORT_DPC_ROUTINE routine;
    PVOID owner, context;
    ULONG traceSlot;
    if (!slot || !slot->Busy)
        return;
    traceSlot = __sync_fetch_and_add(&traceCount, 1);
    routine = slot->Routine;
    owner = slot->Owner;
    context = slot->Context;
    slot->Routine = NULL;
    slot->Owner = NULL;
    slot->Context = NULL;
    if (traceSlot < 64) {
        NvxShimLog("NVX [WIN98-DPC]: running routine=");
        NvxShimLogHex((uint32_t)(uintptr_t)routine);
        NvxShimLog(" context=");
        NvxShimLogHex((uint32_t)(uintptr_t)context);
        NvxShimLog(" owner=");
        NvxShimLogHex((uint32_t)(uintptr_t)owner);
        NvxShimLog("\n");
    }
    if (routine && owner)
        routine(owner, context);
    __sync_lock_release(&slot->Busy);
    if (traceSlot < 64) {
        NvxShimLog("NVX [WIN98-DPC]: deferred callback returned crit=");
        NvxShimLogHex((uint32_t)g_NvxCritDepth);
        NvxShimLog("\n");
    }
}

VOID __attribute__((stdcall)) NvxVxDRunDplibTimeout(PVOID context)
{
#if defined(NVX_WIN98_DIAG_NO_EVENT_STACK)
    (void)NvxRunDplibTimeoutBody((uint32_t)(uintptr_t)context, 0);
#else
    NvxEnsureLargeStack();
    (void)_NvxCallOnLargeStack((void *)NvxRunDplibTimeoutBody, (uint32_t)(uintptr_t)context, 0);
#endif
}

static VOID NvxVxDRunDplibTimeoutImpl(PVOID context)
{
#if defined(NVX_WIN98_DIAG_SKIP_DPLIB_TIMEOUT_CALLBACK)
    static volatile ULONG traceCount;
    if (__sync_fetch_and_add(&traceCount, 1) < 16) {
        NvxShimLog("NVX [WIN98-DPLIB-TIMER]: diagnostic suppressed RM callback context=");
        NvxShimLogHex((uint32_t)(uintptr_t)context);
        NvxShimLog("\n");
    }
    (void)context;
#else
    if (g_RmExports.NvxDplibTimeoutCallback)
        g_RmExports.NvxDplibTimeoutCallback(context);
#endif
}

static uint32_t __cdecl NvxRunQueuedDpcBody(uint32_t slotArg, uint32_t unused)
{ (void)unused; NvxVxDRunQueuedDpcImpl((NVX_WIN98_DPC_SLOT *)(uintptr_t)slotArg); return 0; }
static uint32_t __cdecl NvxRunDplibTimeoutBody(uint32_t ctxArg, uint32_t unused)
{ (void)unused; NvxVxDRunDplibTimeoutImpl((PVOID)(uintptr_t)ctxArg); return 0; }

PVOID VPAPI VideoPortGetDmaAdapter(PVOID HwDeviceExtension, PVP_DEVICE_DESCRIPTION DeviceDescription) {
    (void)HwDeviceExtension; (void)DeviceDescription;
    return (PVOID)1; /* non-NULL dummy handle */
}

VOID VPAPI VideoPortPutDmaAdapter(PVOID HwDeviceExtension, PVOID DmaAdapter) {
    (void)HwDeviceExtension; (void)DmaAdapter;
}

/* VideoPort PCI Bus Data via Port 0xCF8 / 0xCFC */
static uint32_t PciReadConfig32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t addr = 0x80000000UL | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    outl(0xCF8, addr);
    return inl(0xCFC);
}

static void PciWriteConfig32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val) {
    uint32_t addr = 0x80000000UL | ((uint32_t)bus << 16) | ((uint32_t)dev << 11) | ((uint32_t)func << 8) | (offset & 0xFC);
    outl(0xCF8, addr);
    outl(0xCFC, val);
}

/* The GPU is on bus 0 in the QEMU guest but behind a PCIe root port (bus >= 1)
 * on real hardware, so locate the first NVIDIA display-class function on any
 * bus and remember it. */
static uint8_t g_NvxGpuBus, g_NvxGpuDev, g_NvxGpuFunc;
static int g_NvxGpuFound;

static int NvxFindGpuFunction(uint8_t *pBus, uint8_t *pDev, uint8_t *pFunc) {
    if (!g_NvxGpuFound) {
        for (uint32_t b = 0; b < 256 && !g_NvxGpuFound; ++b) {
            for (uint32_t d = 0; d < 32 && !g_NvxGpuFound; ++d) {
                uint32_t id0 = PciReadConfig32((uint8_t)b, (uint8_t)d, 0, 0x00);
                uint32_t nfunc;
                if ((id0 & 0xffffU) == 0xffffU)
                    continue;
                nfunc = (PciReadConfig32((uint8_t)b, (uint8_t)d, 0, 0x0C) & 0x00800000U) ? 8 : 1;
                for (uint32_t f = 0; f < nfunc; ++f) {
                    uint32_t id = PciReadConfig32((uint8_t)b, (uint8_t)d, (uint8_t)f, 0x00);
                    uint32_t cls = PciReadConfig32((uint8_t)b, (uint8_t)d, (uint8_t)f, 0x08);
                    if ((id & 0xffffU) == 0x10deU && ((cls >> 16) & 0xffffU) == 0x0300U) {
                        g_NvxGpuBus = (uint8_t)b;
                        g_NvxGpuDev = (uint8_t)d;
                        g_NvxGpuFunc = (uint8_t)f;
                        g_NvxGpuFound = 1;
                        NvxShimLog("NVX [PCI]: GPU at bus=");
                        NvxShimLogHex(b);
                        NvxShimLog(" dev=");
                        NvxShimLogHex(d);
                        NvxShimLog(" func=");
                        NvxShimLogHex(f);
                        NvxShimLog(" id=");
                        NvxShimLogHex(id);
                        NvxShimLog("\n");
                        break;
                    }
                }
            }
        }
        if (!g_NvxGpuFound)
            NvxShimLog("NVX [PCI]: no NVIDIA display-class function found on any bus\n");
    }
    if (!g_NvxGpuFound)
        return 0;
    *pBus = g_NvxGpuBus; *pDev = g_NvxGpuDev; *pFunc = g_NvxGpuFunc;
    return 1;
}

/* Config-space accesses from the miniport name only dev/func: route the GPU's
 * slot to the bus it was found on, everything else stays on bus 0. */
static uint8_t NvxPciBusForSlot(uint8_t dev, uint8_t func) {
    uint8_t b, d, f;
    if (NvxFindGpuFunction(&b, &d, &f) && d == dev && f == func)
        return b;
    return 0;
}

ULONG VPAPI VideoPortGetBusData(PVOID HwDeviceExtension, BUS_DATA_TYPE BusDataType, ULONG SlotNumber, PVOID Buffer, ULONG Offset, ULONG Length) {
    (void)HwDeviceExtension; (void)BusDataType;
    uint8_t dev = (SlotNumber >> 3) & 0x1F;
    uint8_t func = SlotNumber & 0x07;
    uint8_t bus = NvxPciBusForSlot(dev, func);
    uint8_t *dest = (uint8_t *)Buffer;

    for (ULONG i = 0; i < Length; i++) {
        uint8_t curOff = (uint8_t)(Offset + i);
        uint32_t dwordVal = PciReadConfig32(bus, dev, func, curOff & ~3);
        dest[i] = (uint8_t)(dwordVal >> ((curOff & 3) * 8));
    }
    return Length;
}

ULONG VPAPI VideoPortSetBusData(PVOID HwDeviceExtension, BUS_DATA_TYPE BusDataType, ULONG SlotNumber, PVOID Buffer, ULONG Offset, ULONG Length) {
    (void)HwDeviceExtension; (void)BusDataType;
    uint8_t dev = (SlotNumber >> 3) & 0x1F;
    uint8_t func = SlotNumber & 0x07;
    uint8_t bus = NvxPciBusForSlot(dev, func);
    const uint8_t *src = (const uint8_t *)Buffer;

    for (ULONG i = 0; i < Length; i++) {
        uint8_t curOff = (uint8_t)(Offset + i);
        uint32_t regOff = curOff & ~3;
        uint32_t dwordVal = PciReadConfig32(bus, dev, func, regOff);
        uint32_t shift = (curOff & 3) * 8;
        dwordVal &= ~(0xFFUL << shift);
        dwordVal |= ((uint32_t)src[i] << shift);
        PciWriteConfig32(bus, dev, func, regOff, dwordVal);
    }
    return Length;
}

/* VideoPort Access Ranges */
VP_STATUS VPAPI VideoPortGetAccessRanges(
    PVOID HwDeviceExtension,
    ULONG NumPathRanges,
    PVOID PathRange,
    ULONG NumAccessRanges,
    PVIDEO_ACCESS_RANGE AccessRanges,
    PVOID VendorId,
    PVOID DeviceId,
    PULONG Slot
) {
    (void)HwDeviceExtension; (void)NumPathRanges; (void)PathRange;
    (void)VendorId; (void)DeviceId;
    if (!AccessRanges || NumAccessRanges < 4) return ERROR_INVALID_PARAMETER;

    /* The miniport is loaded for a PCI ID from NVX.INF. Locate its NVIDIA
       display-class function instead of assuming a particular slot or GPU. */
    uint8_t bus = 0, dev = 0, func = 0;
    if (!NvxFindGpuFunction(&bus, &dev, &func))
        return ERROR_DEV_NOT_EXIST;

    uint32_t bar0 = PciReadConfig32(bus, dev, func, 0x10) & ~0xF;
    uint32_t bar1 = PciReadConfig32(bus, dev, func, 0x14) & ~0xF;
    uint32_t bar2 = PciReadConfig32(bus, dev, func, 0x1C) & ~0xF;
    uint32_t bar3 = PciReadConfig32(bus, dev, func, 0x24) & ~0x3;

    NvxShimLog("NVX [PCI]: BAR0=");
    NvxShimLogHex(PciReadConfig32(bus, dev, func, 0x10));
    NvxShimLog(" BAR1=");
    NvxShimLogHex(PciReadConfig32(bus, dev, func, 0x14));
    NvxShimLog("/");
    NvxShimLogHex(PciReadConfig32(bus, dev, func, 0x18));
    NvxShimLog(" BAR3=");
    NvxShimLogHex(PciReadConfig32(bus, dev, func, 0x1C));
    NvxShimLog("/");
    NvxShimLogHex(PciReadConfig32(bus, dev, func, 0x20));
    NvxShimLog(" BAR5=");
    NvxShimLogHex(PciReadConfig32(bus, dev, func, 0x24));
    NvxShimLog(" cmd=");
    NvxShimLogHex(PciReadConfig32(bus, dev, func, 0x04));
    NvxShimLog("\n");

    if (Slot) *Slot = (dev << 3) | func;

    AccessRanges[0].RangeStart.LowPart = bar0 ? bar0 : 0xFD000000;
    AccessRanges[0].RangeStart.HighPart = 0;
    AccessRanges[0].RangeLength = 0x01000000; /* 16 MB */
    AccessRanges[0].RangeInIoSpace = 0;

    AccessRanges[1].RangeStart.LowPart = bar1 ? bar1 : 0xE0000000;
    AccessRanges[1].RangeStart.HighPart = 0;
    AccessRanges[1].RangeLength = 0x10000000; /* 256 MB */
    AccessRanges[1].RangeInIoSpace = 0;

    AccessRanges[2].RangeStart.LowPart = bar2 ? bar2 : 0xF0000000;
    AccessRanges[2].RangeStart.HighPart = 0;
    AccessRanges[2].RangeLength = 0x02000000; /* 32 MB */
    AccessRanges[2].RangeInIoSpace = 0;

    AccessRanges[3].RangeStart.LowPart = bar3 ? bar3 : 0xC000;
    AccessRanges[3].RangeStart.HighPart = 0;
    AccessRanges[3].RangeLength = 0x80;
    AccessRanges[3].RangeInIoSpace = 1;

    return NO_ERROR;
}

VP_STATUS VPAPI VideoPortCreateSecondaryDisplay(PVOID HwDeviceExtension, PVOID *SecondaryDeviceExtension, ULONG Flag) {
    (void)HwDeviceExtension; (void)Flag;
    if (!SecondaryDeviceExtension) return ERROR_INVALID_PARAMETER;
#if NVX_WIN98_SINGLE_MONITOR
    *SecondaryDeviceExtension = NULL;
    return ERROR_NOT_SUPPORTED;
#else
    *SecondaryDeviceExtension = (PVOID)&g_SecondaryDevExt;
    return NO_ERROR;
#endif
}

VP_STATUS VPAPI VideoPortEnumerateChildren(PVOID HwDeviceExtension, PVOID Reserved) {
    (void)HwDeviceExtension; (void)Reserved;
    return NO_ERROR;
}

VOID VPAPI VideoPortStallExecution(ULONG Microseconds) {
    for (volatile ULONG i = 0; i < Microseconds * 20; i++) {
        __asm__ __volatile__("outb %%al, $0x80" : : : "memory");
    }
}

VOID VPAPI VideoPortZeroMemory(PVOID Destination, ULONG Length) {
    if (Destination && Length) {
        uint8_t *d = (uint8_t *)Destination;
        while (Length--) *d++ = 0;
    }
}

VOID VPAPI VideoPortMoveMemory(PVOID Destination, PVOID Source, ULONG Length) {
    if (Destination && Source && Length) {
        uint8_t *d = (uint8_t *)Destination;
        const uint8_t *s = (const uint8_t *)Source;
        if (d < s) {
            while (Length--) *d++ = *s++;
        } else {
            d += Length; s += Length;
            while (Length--) *--d = *--s;
        }
    }
}

VOID VideoPortDebugPrint(VIDEO_DEBUG_LEVEL DebugPrintLevel, PCSTR DebugMessage, ...) {
#if defined(NVX_WIN98_DIAG_SERIAL_RM_DEBUG)
    static uint32_t emitted;
    char buffer[512];
    va_list args;
    if (!DebugMessage || DebugPrintLevel > Warn || emitted >= 128U)
        return;
    va_start(args, DebugMessage);
    _vsnprintf(buffer, sizeof(buffer), DebugMessage, args);
    va_end(args);
    ++emitted;
    NvxShimLog("NVX [RM-DBG]: ");
    NvxShimLog(buffer);
#else
    (void)DebugPrintLevel;
    (void)DebugMessage;
#endif
}

/* Win98 / NT Shims */
UCHAR __attribute__((stdcall)) KeGetCurrentIrql(VOID) {
    return 0;
}

uint32_t __attribute__((stdcall)) ZwCreateFile(void *a, uint32_t b, void *c, void *d, void *e, uint32_t f, uint32_t g, uint32_t h, uint32_t i, void *j, uint32_t k) {
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h;(void)i;(void)j;(void)k;
    return 0xC0000002;
}

uint32_t __attribute__((stdcall)) ZwWriteFile(void *a, void *b, void *c, void *d, void *e, void *f, uint32_t g, void *h, void *i) {
    (void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;(void)h;(void)i;
    return 0xC0000002;
}

/* Basic C runtime memory routines */
void *memset(void *s, int c, size_t n) {
    uint8_t *p = (uint8_t *)s;
    while (n--) *p++ = (uint8_t)c;
    return s;
}

void *memmove(void *dest, const void *src, size_t n) {
    VideoPortMoveMemory(dest, (PVOID)src, n);
    return dest;
}

void *memcpy(void *dest, const void *src, size_t n) {
    return memmove(dest, src, n);
}

size_t strlen(const char *s) {
    size_t len = 0;
    while (*s++) len++;
    return len;
}

int strcmp(const char *s1, const char *s2) {
    while (*s1 && (*s1 == *s2)) { s1++; s2++; }
    return *(const unsigned char *)s1 - *(const unsigned char *)s2;
}

int strncmp(const char *s1, const char *s2, size_t n) {
    while (n && *s1 && (*s1 == *s2)) { s1++; s2++; n--; }
    if (n == 0) return 0;
    return *(const unsigned char *)s1 - *(const unsigned char *)s2;
}

/* VideoPortInitialize for Windows 98 SE */
ULONG VPAPI VideoPortInitialize(PVOID Context1, PVOID Context2, PVIDEO_HW_INITIALIZATION_DATA HwInitData, PVOID HwContext) {
    (void)Context1; (void)Context2; (void)HwContext;
    NvxShimLog("NVX [SHIM]: VideoPortInitialize entered\n");
    if (!HwInitData || !HwInitData->HwFindAdapter ||
        !HwInitData->HwInitialize || !HwInitData->HwStartIO)
        return ERROR_INVALID_PARAMETER;
    g_NvxMiniportStartIo = HwInitData->HwStartIO;
    g_NvxScanoutGpuVa = 0;
    VIDEO_PORT_CONFIG_INFO configInfo;
    VideoPortZeroMemory(&configInfo, sizeof(configInfo));
    configInfo.Length = sizeof(configInfo);
    configInfo.SystemIoBusNumber = 0;

    VideoPortZeroMemory(&g_PrimaryDevExt, sizeof(g_PrimaryDevExt));
#if !NVX_WIN98_SINGLE_MONITOR
    VideoPortZeroMemory(&g_SecondaryDevExt, sizeof(g_SecondaryDevExt));
#endif

    /* 1. Find Primary Adapter */
    UCHAR again = 0;
    ULONG status = HwInitData->HwFindAdapter(&g_PrimaryDevExt, NULL, NULL, &configInfo, &again);
    if (status != NO_ERROR) {
        NvxShimLog("NVX [SHIM]: HwFindAdapter failed!\n");
        return status;
    }

    /* 2. Initialize Primary Head (Head 0, Dell 1080p) */
    if (!HwInitData->HwInitialize(&g_PrimaryDevExt)) {
        NvxShimLog("NVX [SHIM]: Primary HwInitialize failed!\n");
        return 1;
    }

    /* Secondary adapter support is deliberately disabled in the first Win98
       target. The second 16-bit display driver is not attached. */
#if !NVX_WIN98_SINGLE_MONITOR
    if (g_PrimaryDevExt.SecondaryDeviceExtension) {
        if (!HwInitData->HwInitialize(g_PrimaryDevExt.SecondaryDeviceExtension)) {
            NvxShimLog("NVX [SHIM]: Secondary HwInitialize failed!\n");
        }
    }
#endif

    return NO_ERROR;
}


/* Live-pool registry: catches double/false frees before touching memory
 * (a free of an already-released page would fault in ring 0). */
#define NVX_POOL_REG_SLOTS 8192U
static void *g_NvxPoolReg[NVX_POOL_REG_SLOTS];
static volatile uint32_t g_NvxPoolRegLock;
static uint32_t g_NvxPoolRegLive, g_NvxPoolRegFull, g_NvxPoolBadFrees;
#define NVX_POOL_TOMB ((void *)1)
static void NvxPoolRegLock(void) { while (__sync_lock_test_and_set(&g_NvxPoolRegLock, 1)) ; }
static void NvxPoolRegUnlock(void) { __sync_lock_release(&g_NvxPoolRegLock); }
static uint32_t NvxPoolRegHash(void *p) { return (((uint32_t)(uintptr_t)p >> 4) * 2654435761U) % NVX_POOL_REG_SLOTS; }
static void NvxPoolRegAdd(void *p) {
    uint32_t i, n;
    NvxPoolRegLock();
    i = NvxPoolRegHash(p);
    for (n = 0; n < NVX_POOL_REG_SLOTS; ++n, i = (i + 1) % NVX_POOL_REG_SLOTS) {
        if (!g_NvxPoolReg[i] || g_NvxPoolReg[i] == NVX_POOL_TOMB) {
            g_NvxPoolReg[i] = p; ++g_NvxPoolRegLive; NvxPoolRegUnlock(); return;
        }
    }
    ++g_NvxPoolRegFull;
    NvxPoolRegUnlock();
}
/* 1 = was live (removed), 0 = unknown/double/false free. */
static int NvxPoolRegRemove(void *p) {
    uint32_t i, n;
    NvxPoolRegLock();
    i = NvxPoolRegHash(p);
    for (n = 0; n < NVX_POOL_REG_SLOTS; ++n, i = (i + 1) % NVX_POOL_REG_SLOTS) {
        if (!g_NvxPoolReg[i]) break;
        if (g_NvxPoolReg[i] == p) {
            g_NvxPoolReg[i] = NVX_POOL_TOMB; --g_NvxPoolRegLive;
            NvxPoolRegUnlock(); return 1;
        }
    }
    NvxPoolRegUnlock();
    return 0;
}

extern volatile uint32_t g_NvxGartLiveBytes, g_NvxGartLiveCount;

/* Small-allocation slabs. RM issues tens of thousands of tiny allocations;
 * giving each its own 4 KB VMM page consumed >200 MiB and starved the VMM
 * (ERROR_NOT_ENOUGH_MEMORY for the next buffer). Carve small requests from
 * 64 KiB chunks by size class; blocks carry the usual 8-byte header. */
#define NVX_SLAB_CLASSES 6
#define NVX_SLAB_CHUNK_PAGES 16U
#define NVX_SLAB_FLAG 0x80000000U
static const uint32_t g_NvxSlabBlock[NVX_SLAB_CLASSES] = {64, 128, 256, 512, 1024, 2048};
static uint8_t *g_NvxSlabFree[NVX_SLAB_CLASSES];
static volatile LONG g_NvxSlabLock;

static void *NvxSlabAlloc(uint32_t bytesWithHeader, uint32_t *classOut)
{
    uint32_t cls;
    uint8_t *block = NULL;
    for (cls = 0; cls < NVX_SLAB_CLASSES; ++cls)
        if (bytesWithHeader <= g_NvxSlabBlock[cls]) break;
    if (cls == NVX_SLAB_CLASSES) return NULL;
    while (__sync_lock_test_and_set(&g_NvxSlabLock, 1)) ;
    if (!g_NvxSlabFree[cls]) {
        uint32_t physical = 0, i, n;
        uint8_t *chunk = (uint8_t *)_PageAllocate(NVX_SLAB_CHUNK_PAGES, 1, 0, 0, 0,
            0xffffffffU, &physical, 0x00000009U);
        if (chunk) {
            n = (NVX_SLAB_CHUNK_PAGES * 4096U) / g_NvxSlabBlock[cls];
            for (i = 0; i < n; ++i) {
                uint8_t *b = chunk + (uint32_t)i * g_NvxSlabBlock[cls];
                *(uint8_t **)(b + 8) = g_NvxSlabFree[cls];
                g_NvxSlabFree[cls] = b;
            }
            g_NvxVxdPoolCurrentBytes += NVX_SLAB_CHUNK_PAGES * 4096U;
            if (g_NvxVxdPoolCurrentBytes > g_NvxVxdPoolPeakBytes)
                g_NvxVxdPoolPeakBytes = g_NvxVxdPoolCurrentBytes;
        }
    }
    block = g_NvxSlabFree[cls];
    if (block) g_NvxSlabFree[cls] = *(uint8_t **)(block + 8);
    __sync_lock_release(&g_NvxSlabLock);
    if (!block) return NULL;
    {   /* fresh VMM pages were zeroed; recycled blocks must match. */
        uint32_t k;
        for (k = 0; k < g_NvxSlabBlock[cls]; ++k) block[k] = 0;
    }
    *classOut = cls;
    return block;
}

static void NvxSlabFreeBlock(void *block, uint32_t cls)
{
    while (__sync_lock_test_and_set(&g_NvxSlabLock, 1)) ;
    *(uint8_t **)((uint8_t *)block + 8) = g_NvxSlabFree[cls];
    g_NvxSlabFree[cls] = (uint8_t *)block;
    __sync_lock_release(&g_NvxSlabLock);
}

PVOID NTAPI VideoPortAllocatePool(PVOID HwDeviceExtension,
                                  VP_POOL_TYPE PoolType,
                                  SIZE_T NumberOfBytes, ULONG Tag)
{
    uint32_t pages, physical = 0;
    NVX_VXD_POOL_HEADER *header;
    (void)HwDeviceExtension; (void)Tag;
    if (!NumberOfBytes || NumberOfBytes > 0xffffffffU - sizeof(*header))
        return NULL;
    if (NumberOfBytes + sizeof(*header) <= g_NvxSlabBlock[NVX_SLAB_CLASSES - 1]) {
        uint32_t cls = 0;
        header = (NVX_VXD_POOL_HEADER *)NvxSlabAlloc(
            (uint32_t)(NumberOfBytes + sizeof(*header)), &cls);
        if (header) {
            header->signature = NVX_VXD_POOL_SIGNATURE;
            header->pages = NVX_SLAB_FLAG | cls;
            if ((uint32_t)NumberOfBytes > g_NvxVxdPoolLargestRequest)
                g_NvxVxdPoolLargestRequest = (uint32_t)NumberOfBytes;
            NvxPoolRegAdd(header + 1);
            return header + 1;
        }
    }
    pages = (uint32_t)((NumberOfBytes + sizeof(*header) + 4095U) >> 12);
    /* Pool allocations need contiguous virtual addresses, not contiguous
       physical pages. XP's nonpaged pool has the same distinction. Requiring
       PAGECONTIG here fragmented scarce Win98 low memory under Nine's many
       small metadata allocations, even though GART backing maps PFNs one by
       one. Keep pages fixed/nonpageable but allow physical scatter. */
    /* PAGEUSEALIGN (0x2) makes VMM treat the request as a physically
       aligned allocation; drop it so pool pages stay plain fixed+zeroed. */
    header = (NVX_VXD_POOL_HEADER *)_PageAllocate(pages, 1, 0, 0, 0,
        0xffffffffU, &physical, 0x00000009U);
    if (!header) {
        g_NvxVxdPoolAllocFailures++;
        NvxShimLog("NVX [WIN98-POOL]: allocation failed bytes=");
        NvxShimLogHex((uint32_t)NumberOfBytes);
        NvxShimLog(" pages=");
        NvxShimLogHex(pages);
        NvxShimLog(" poolType=");
        NvxShimLogHex((uint32_t)PoolType);
        NvxShimLog(" failures=");
        NvxShimLogHex(g_NvxVxdPoolAllocFailures);
        NvxShimLog(" poolLive=");
        NvxShimLogHex(g_NvxVxdPoolCurrentBytes);
        NvxShimLog(" gartLive=");
        NvxShimLogHex(g_NvxGartLiveBytes);
        NvxShimLog(" gartCount=");
        NvxShimLogHex(g_NvxGartLiveCount);
        NvxShimLog("\n");
        return NULL;
    }
    header->signature = NVX_VXD_POOL_SIGNATURE;
    header->pages = pages;
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET)
    NvxShimTraceVmmTargetPool("ALLOC", (uint32_t)(uintptr_t)(header + 1),
                              pages * 4096U - sizeof(*header),
                              (uint32_t)NumberOfBytes);
#endif
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE)
    NvxShimTraceVmmRangePool("ALLOC", (uint32_t)(uintptr_t)(header + 1),
                             pages * 4096U - sizeof(*header),
                             (uint32_t)NumberOfBytes);
#endif
    g_NvxVxdPoolCurrentBytes += pages * 4096U;
    if (g_NvxVxdPoolCurrentBytes > g_NvxVxdPoolPeakBytes)
        g_NvxVxdPoolPeakBytes = g_NvxVxdPoolCurrentBytes;
    if ((uint32_t)NumberOfBytes > g_NvxVxdPoolLargestRequest)
        g_NvxVxdPoolLargestRequest = (uint32_t)NumberOfBytes;
    NvxPoolRegAdd(header + 1);
    return header + 1;
}

VOID NTAPI VideoPortFreePool(PVOID HwDeviceExtension, PVOID Ptr)
{
    NVX_VXD_POOL_HEADER *header;
    (void)HwDeviceExtension;
    if (!Ptr) return;
    if (!g_NvxPoolRegFull && !NvxPoolRegRemove(Ptr)) {
        if (g_NvxPoolBadFrees++ < 16) {
            NvxShimLog("NVX [WIN98-POOL]: BAD FREE (double/false) ptr=");
            NvxShimLogHex((uint32_t)(uintptr_t)Ptr);
            NvxShimLog(" ret=");
            NvxShimLogHex((uint32_t)(uintptr_t)__builtin_return_address(0));
            NvxShimLog("\n");
        }
        return;
    }
    header = ((NVX_VXD_POOL_HEADER *)Ptr) - 1;
    if (header->signature != NVX_VXD_POOL_SIGNATURE) return;
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET)
    NvxShimTraceVmmTargetPool("FREE", (uint32_t)(uintptr_t)Ptr,
                              header->pages * 4096U - sizeof(*header), 0);
#endif
#if defined(NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE)
    NvxShimTraceVmmRangePool("FREE", (uint32_t)(uintptr_t)Ptr,
                             header->pages * 4096U - sizeof(*header), 0);
#endif
    if (header->pages & NVX_SLAB_FLAG) {
        uint32_t cls = header->pages & ~NVX_SLAB_FLAG;
        header->signature = 0;
        if (cls < NVX_SLAB_CLASSES) NvxSlabFreeBlock(header, cls);
        return;
    }
    header->signature = 0;
    if (g_NvxVxdPoolCurrentBytes >= header->pages * 4096U)
        g_NvxVxdPoolCurrentBytes -= header->pages * 4096U;
    else
        g_NvxVxdPoolCurrentBytes = 0;
    _PageFree(header, 0);
}

HANDLE NTAPI PsGetCurrentProcessId(VOID)
{
    return (HANDLE)(ULONG_PTR)g_NvxShimCurrentProcessId;
}

/* NT entry points used by the shared XDDM/OpenRM adapter. On Win9x, mappings
 * created by VideoPortMapMemory are global VxD linear mappings, so process
 * handles are represented by the caller tag already supplied to the DIOC. */
PVOID NTAPI IoGetCurrentProcess(VOID)
{
    return (PVOID)(ULONG_PTR)PsGetCurrentProcessId();
}

LONG_PTR __fastcall ObfReferenceObject(PVOID object)
{
    return object ? 1 : 0;
}

LONG_PTR __fastcall ObfDereferenceObject(PVOID object)
{
    return object ? 1 : 0;
}

VOID NTAPI KeStackAttachProcess(PVOID process, PVOID apcState)
{
    (void)process;
    (void)apcState;
}

VOID NTAPI KeUnstackDetachProcess(PVOID apcState)
{
    (void)apcState;
}

BOOLEAN NTAPI PsGetVersion(PULONG majorVersion, PULONG minorVersion,
                           PULONG buildNumber, PVOID servicePackVersion)
{
    if (majorVersion) *majorVersion = 4;
    if (minorVersion) *minorVersion = 10;
    if (buildNumber) *buildNumber = 2222;
    if (servicePackVersion) *(PCHAR)servicePackVersion = 0;
    return TRUE;
}

CHAR KeNumberProcessors = 1;
BOOLEAN KdDebuggerEnabled = FALSE;
PVOID MmHighestUserAddress = (PVOID)(ULONG_PTR)0x7fffffffUL;

VOID NTAPI DbgBreakPoint(VOID)
{
    NvxShimLog("NVX [OPENRM]: debug breakpoint requested.\n");
}

VOID NTAPI KeBugCheckEx(ULONG bugCode, ULONG_PTR p1, ULONG_PTR p2,
                        ULONG_PTR p3, ULONG_PTR p4)
{
    (void)p1; (void)p2; (void)p3; (void)p4;
    NvxShimLog("NVX [OPENRM]: fatal RM bugcheck 0x");
    NvxShimLogHex(bugCode);
    NvxShimLog("; halting VxD.\n");
    __asm__ __volatile__("cli" : : : "memory");
    for (;;) __asm__ __volatile__("hlt");
}

LONGLONG NTAPI VideoPortQueryPerformanceCounter(PVOID HwDeviceExtension,
                                                 PLONGLONG Frequency)
{
    (void)HwDeviceExtension;
    if (Frequency)
        *Frequency = 1000;
    return (LONGLONG)_NvxVmmGetSystemTime();
}

VOID NTAPI VideoPortQuerySystemTime(PLARGE_INTEGER SystemTime)
{
    if (SystemTime)
        SystemTime->QuadPart = (LONGLONG)_NvxVmmGetSystemTime() * 10000;
}

typedef VP_STATUS (NTAPI *NVX_VIDEO_PORT_REGISTRY_CALLBACK)(
    PVOID, PVOID, PWSTR, PVOID, ULONG);

VP_STATUS NTAPI VideoPortGetRegistryParameters(
    PVOID HwDeviceExtension, PWSTR ValueName, UCHAR IsDriverParameter,
    NVX_VIDEO_PORT_REGISTRY_CALLBACK Callback, PVOID Context)
{
    (void)HwDeviceExtension; (void)ValueName; (void)IsDriverParameter;
    (void)Callback; (void)Context;
    return ERROR_FILE_NOT_FOUND;
}

VP_STATUS NTAPI VideoPortSetRegistryParameters(PVOID HwDeviceExtension,
                                                PWSTR ValueName,
                                                PVOID ValueData,
                                                ULONG ValueLength)
{
    (void)HwDeviceExtension; (void)ValueName; (void)ValueData;
    (void)ValueLength;
    /* OpenRM's internal defaults are runtime-only on the VxD target. */
    return NO_ERROR;
}

static void nvx_fmt_put(char *buffer, size_t size, size_t *length, char ch)
{
    if (*length + 1 < size)
        buffer[*length] = ch;
    ++*length;
}

/* Small kernel-safe formatter for RM diagnostics. The OpenRM strings use
 * integer, pointer, character, and string conversions; no CRT is linked into
 * a VxD. */
int __cdecl _vsnprintf(char *buffer, size_t size, const char *format,
                       va_list args)
{
    size_t length = 0;
    const char *p;
    if (!buffer || !size || !format)
        return -1;
    for (p = format; *p; ++p) {
        unsigned width = 0, precision = 0;
        char pad = ' ', spec, lengthKind = 0;
        if (*p != '%') {
            nvx_fmt_put(buffer, size, &length, *p);
            continue;
        }
        ++p;
        if (*p == '%') {
            nvx_fmt_put(buffer, size, &length, '%');
            continue;
        }
        if (*p == '0') { pad = '0'; ++p; }
        while (*p >= '0' && *p <= '9')
            width = width * 10U + (unsigned)(*p++ - '0');
        if (*p == '.') {
            ++p;
            while (*p >= '0' && *p <= '9')
                precision = precision * 10U + (unsigned)(*p++ - '0');
            pad = ' ';
        }
        if (*p == 'h' || *p == 'l' || *p == 'z' || *p == 'I') {
            lengthKind = *p++;
            if (lengthKind == 'l' && *p == 'l') { ++p; lengthKind = 'L'; }
            else if (lengthKind == 'I' && *p == '6' && p[1] == '4') {
                p += 2; lengthKind = 'L';
            }
        }
        spec = *p;
        if (spec == 's') {
            const char *s = va_arg(args, const char *);
            size_t n = 0, i;
            if (!s) s = "(null)";
            while (s[n] && (!precision || n < precision)) ++n;
            for (i = n; i < width; ++i)
                nvx_fmt_put(buffer, size, &length, ' ');
            for (i = 0; i < n; ++i)
                nvx_fmt_put(buffer, size, &length, s[i]);
        } else if (spec == 'c') {
            nvx_fmt_put(buffer, size, &length, (char)va_arg(args, int));
        } else if (spec == 'd' || spec == 'i' || spec == 'u' ||
                   spec == 'x' || spec == 'X' || spec == 'o' ||
                   spec == 'p') {
            char digits[32];
            size_t n = 0, i;
            NvU64 value;
            unsigned base = (spec == 'x' || spec == 'X' || spec == 'p') ? 16U :
                            (spec == 'o' ? 8U : 10U);
            NvBool negative = NV_FALSE;
            if (spec == 'p')
                value = (NvU64)(NvUPtr)va_arg(args, void *);
            else if (spec == 'd' || spec == 'i') {
                NvS64 signedValue;
                if (lengthKind == 'L') signedValue = va_arg(args, long long);
                else if (lengthKind == 'l' || lengthKind == 'z')
                    signedValue = va_arg(args, long);
                else signedValue = va_arg(args, int);
                negative = signedValue < 0;
                value = negative ? (NvU64)(-(signedValue + 1)) + 1U :
                                   (NvU64)signedValue;
            } else if (lengthKind == 'L') value = va_arg(args, unsigned long long);
            else if (lengthKind == 'l' || lengthKind == 'z')
                value = va_arg(args, unsigned long);
            else value = va_arg(args, unsigned int);
            do {
                unsigned d = (unsigned)(value % base);
                digits[n++] = (char)(d < 10U ? '0' + d :
                    (spec == 'X' ? 'A' : 'a') + d - 10U);
                value /= base;
            } while (value && n < sizeof(digits));
            if (precision > n)
                while (n < precision && n < sizeof(digits)) digits[n++] = '0';
            if (negative) digits[n++] = '-';
            while (n < width && n < sizeof(digits)) digits[n++] = pad;
            for (i = 0; i < n; ++i)
                nvx_fmt_put(buffer, size, &length, digits[n - i - 1]);
        } else {
            nvx_fmt_put(buffer, size, &length, '%');
            if (spec)
                nvx_fmt_put(buffer, size, &length, spec);
        }
    }
    buffer[length < size ? length : size - 1] = '\0';
    return length >= size ? -1 : (int)length;
}

ULONG NTAPI RtlRandomEx(PULONG Seed)
{
    ULONG value;
    if (!Seed) return 0;
    value = *Seed * 214013U + 2531011U;
    *Seed = value;
    return (value >> 16) & 0x7fffU;
}

PVOID NTAPI ExAllocatePoolWithTag(ULONG PoolType, ULONG_PTR NumberOfBytes,
                                  ULONG Tag)
{
    return VideoPortAllocatePool(&g_PrimaryDevExt, (VP_POOL_TYPE)PoolType,
                                 (SIZE_T)NumberOfBytes, Tag);
}

VOID NTAPI ExFreePool(PVOID Pointer)
{
    VideoPortFreePool(&g_PrimaryDevExt, Pointer);
}

VP_STATUS VPAPI VideoPortInt10(PVOID HwDeviceExtension,
                               PVIDEO_X86_BIOS_ARGUMENTS BiosArguments)
{
    (void)HwDeviceExtension; (void)BiosArguments;
    return ERROR_NOT_SUPPORTED;
}

/* GSP Firmware Dynamic Pointers */
const unsigned char *g_pNvxFirmwareStart = NULL;
const unsigned char *g_pNvxFirmwareEnd = NULL;
/* ucodes_ga10x.bin: booter/FWSEC/scrubber ucodes that 620 GSP-RM reads as
   external bindata (NV_FIRMWARE_TYPE_UCODES). */
const unsigned char *g_pNvxUcodesStart = NULL;
const unsigned char *g_pNvxUcodesEnd = NULL;
static volatile ULONG g_NvxOpenRmAttached;

extern int __attribute__((stdcall)) _R0_OpenFile(const char *path, uint32_t *phFile);
extern int __attribute__((stdcall)) _R0_ReadFileAt(uint32_t hFile, uint32_t count, void *buf, uint32_t fileOffset, uint32_t *pBytesRead);
extern int __attribute__((stdcall)) _R0_CloseFile(uint32_t hFile);

static int NvxLoadBlobIntoMemory(const char *fileName, uint32_t totalBytes,
                                 const unsigned char **pStart,
                                 const unsigned char **pEnd) {
    char paths[2][64];
    uint32_t hFile = 0;
    int found = 0;
    int i;

    if (*pStart) return 1;

    for (i = 0; i < 2; i++) {
        const char *prefix = i == 0 ? "C:\\WINDOWS\\SYSTEM\\" : "C:\\";
        uint32_t n = 0, k = 0;
        while (prefix[k] && n < sizeof(paths[i]) - 1) paths[i][n++] = prefix[k++];
        k = 0;
        while (fileName[k] && n < sizeof(paths[i]) - 1) paths[i][n++] = fileName[k++];
        paths[i][n] = 0;
    }

    for (i = 0; i < 2; i++) {
        NvxShimLog("NVX [FIRMWARE]: Probing for GSP container: ");
        NvxShimLog(paths[i]);
        NvxShimLog("\n");
        if (_R0_OpenFile(paths[i], &hFile) == 0 && hFile != 0) {
            found = 1;
            break;
        }
    }

    if (!found) {
        NvxShimLog("NVX [FIRMWARE]: GSP container not found on disk!\n");
        return 0;
    }

    uint32_t pages = (totalBytes + 4095) / 4096;
    uint32_t phys = 0;

    void *fwBuf = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x00000009);
    if (!fwBuf) {
        fwBuf = _PageAllocate(pages, 1 /* PG_SYS */, 0, 0, 0, 0x000FFFFF, &phys, 0x00000001);
    }
    if (!fwBuf) {
        NvxShimLog("NVX [FIRMWARE]: _PageAllocate failed for firmware staging buffer!\n");
        _R0_CloseFile(hFile);
        return 0;
    }

    /* Keep the firmware image virtual-to-physical mapping observable. The
       Win98 VMM may scatter the pages even though the staging VA is linear;
       logging only the base address cannot identify which page backs a
       suspicious instruction address after the allocation is released. */
    {
        const uint32_t offsets[] = { 0, (totalBytes / 2) & ~0xFFFU };
        uint32_t j;
        for (j = 0; j < sizeof(offsets) / sizeof(offsets[0]); ++j) {
            uint32_t linear = (uint32_t)(uintptr_t)fwBuf + offsets[j];
            uint32_t pte = 0;
            uint32_t copied = _CopyPageTable(linear >> 12, 1, &pte, 0);
            NvxShimLog("NVX [FIRMWARE-PFN]: offset=");
            NvxShimLogHex(offsets[j]);
            NvxShimLog(" linear=");
            NvxShimLogHex(linear);
            NvxShimLog(" copied=");
            NvxShimLogHex(copied);
            NvxShimLog(" pte=");
            NvxShimLogHex(pte);
            NvxShimLog("\n");
        }
    }

    NvxShimLog("NVX [FIRMWARE]: Staging buffer allocated at 0x");
    NvxShimLogHex((uint32_t)fwBuf);
    NvxShimLog(", reading firmware payload...\n");
    uint8_t *dst = (uint8_t *)fwBuf;
    uint32_t bytesRemaining = totalBytes;
    uint32_t totalRead = 0;
    uint32_t lastDot = 0;

    while (bytesRemaining > 0) {
        uint32_t chunk = (bytesRemaining > 32768) ? 32768 : bytesRemaining;
        uint32_t bytesRead = 0;
        int err = _R0_ReadFileAt(hFile, chunk, dst + totalRead, totalRead, &bytesRead);
        if (err != 0 || bytesRead == 0) {
            NvxShimLog("\nNVX [FIRMWARE]: ReadFile failed! err=0x");
            NvxShimLogHex((uint32_t)err);
            NvxShimLog(" bytesRead=0x");
            NvxShimLogHex(bytesRead);
            NvxShimLog(" at totalRead=0x");
            NvxShimLogHex(totalRead);
            NvxShimLog("\n");
            break;
        }
        totalRead += bytesRead;
        bytesRemaining -= bytesRead;
        if (totalRead - lastDot >= 4 * 1024 * 1024) {
            NvxShimLog(".");
            lastDot = totalRead;
        }
    }
    NvxShimLog("\n");

#if defined(NVX_WIN98_DIAG_SKIP_R0_CLOSEFILE)
    /* Diagnostic A/B: determine whether closing the firmware's IFSMgr handle
       triggers the later VMM object-list failure. The guest is rebooted after
       each run, so the intentionally leaked handle is temporary. */
    NvxShimLog("NVX [FIRMWARE-DIAG]: leaving IFSMgr handle open for A/B boot.\n");
#else
    _R0_CloseFile(hFile);
#endif

    if (totalRead != totalBytes) {
        NvxShimLog("NVX [FIRMWARE]: Incomplete firmware read!\n");
        _PageFree(fwBuf, 0);
        return 0;
    }

    NvxShimLog("NVX [FIRMWARE]: GSP container loaded: ");
    NvxShimLog(fileName);
    NvxShimLog(" bytes=0x");
    NvxShimLogHex(totalRead);
    NvxShimLog("\n");
    *pStart = (const unsigned char *)fwBuf;
    *pEnd = (const unsigned char *)fwBuf + totalRead;
    return 1;
}

static void NvxFreeFirmwareStaging(void) {
    if (g_pNvxFirmwareStart) {
        _PageFree((void *)g_pNvxFirmwareStart, 0);
        g_pNvxFirmwareStart = NULL;
        g_pNvxFirmwareEnd = NULL;
    }
    if (g_pNvxUcodesStart) {
        _PageFree((void *)g_pNvxUcodesStart, 0);
        g_pNvxUcodesStart = NULL;
        g_pNvxUcodesEnd = NULL;
    }
}

static int NvxLoadFirmwareIntoMemory(VOID) {
    if (!NvxLoadBlobIntoMemory("GSPGA10X.BIN", NVX_FW_GSP_GA10X_SIZE,
                               &g_pNvxFirmwareStart, &g_pNvxFirmwareEnd))
        return 0;
    if (!NvxLoadBlobIntoMemory("UCGA10X.BIN", NVX_FW_UCODES_GA10X_SIZE,
                               &g_pNvxUcodesStart, &g_pNvxUcodesEnd)) {
        NvxFreeFirmwareStaging();
        return 0;
    }
    return 1;
}

/* VxD Device Init Entry Point (called from vxd_entry.asm) */
extern ULONG NTAPI DriverEntry(PVOID Context1, PVOID Context2);

static void NvxEnableWriteCombining(uint32_t base, uint32_t size) {
    if (!base || !size) return;
    uint32_t cap_lo = 0, cap_hi = 0;
    __asm__ __volatile__("rdmsr" : "=a"(cap_lo), "=d"(cap_hi) : "c"(0xFE));
    if (!(cap_lo & 0x400)) {
        NvxShimLog("NVX [MTRR]: WC not supported by CPU MTRRcap\n");
        return;
    }
    uint32_t vcnt = cap_lo & 0xFF;
    for (uint32_t i = 0; i < vcnt && i < 16; i++) {
        uint32_t mask_lo = 0, mask_hi = 0;
        __asm__ __volatile__("rdmsr" : "=a"(mask_lo), "=d"(mask_hi) : "c"(0x201 + 2 * i));
        if (!(mask_lo & 0x800)) { /* Found an unallocated variable MTRR */
            uint32_t base_val = (base & 0xFFFFF000) | 1; /* Type 1 = Write Combining */
            uint32_t mask_val = (~(size - 1) & 0xFFFFF000) | 0x800; /* Valid bit 11 */
            __asm__ __volatile__("wrmsr" : : "a"(base_val), "d"(0), "c"(0x200 + 2 * i));
            __asm__ __volatile__("wrmsr" : : "a"(mask_val), "d"(0x0F), "c"(0x201 + 2 * i));
            NvxShimLog("NVX [MTRR]: Hardware Write Combining enabled for 0x");
            NvxShimLogHex(base);
            NvxShimLog(" (size 0x");
            NvxShimLogHex(size);
            NvxShimLog(") in MTRR ");
            NvxShimLogHex(i);
            NvxShimLog("\n");
            return;
        }
    }
}

extern void __stdcall _NvxVmmBeginCriticalSection(void);
extern void __stdcall _NvxVmmEndCriticalSection(void);
#if defined(NVX_WIN98_DIAG_NO_CRITSEC)
static void __stdcall NvxDiagNoCritSec(void) {}
#endif
/* Count VMM critical-section nesting so an unbalanced Begin/End or a
   callback that exits while holding the section shows up in the log. */
volatile int32_t g_NvxCritDepth, g_NvxCritMax, g_NvxCritUnderflow;
static void __stdcall NvxCountedBeginCritSec(void) {
    int32_t d = __sync_add_and_fetch(&g_NvxCritDepth, 1);
    if (d > g_NvxCritMax) g_NvxCritMax = d;
    _NvxVmmBeginCriticalSection();
}
static void __stdcall NvxCountedEndCritSec(void) {
    if (__sync_sub_and_fetch(&g_NvxCritDepth, 1) < 0) {
        g_NvxCritDepth = 0;
        g_NvxCritUnderflow++;
    }
    _NvxVmmEndCriticalSection();
}
extern uint32_t __stdcall _NvxVmmSetGlobalTimeout(uint32_t, void *, void *);
extern void __stdcall _NvxVmmCancelGlobalTimeout(uint32_t);
extern void __stdcall KeFlushWriteBuffer(void);
extern void *NvxMdlAllocateRmBacking(uint32_t, uint32_t, uint32_t, uint64_t *);
extern void *NvxMdlAllocateRmDmaBacking(uint32_t, uint32_t, uint64_t *);
extern void NvxMdlFreeRmBacking(void *);
extern void NvxMdlFreeRmDmaBacking(void *);
extern void *NvxMdlMapRmBacking(void *);
extern void NvxMdlUnmapRmBacking(void *, void *);
extern void *NvxMdlMapUser(void *);
extern void NvxMdlUnmapUser(void *, void *);
extern void *NvxMdlAllocateGartBacking(uint32_t, uint32_t, uint64_t *);
extern void NvxMdlFreeGartBacking(void *);

void __stdcall KeFlushWriteBuffer(void) {
    __asm__ volatile("lock addl $0, (%%esp)" ::: "memory");
}

NV_STATUS nvx_openrm_attach_gpu(PNVX_DEVICE_EXTENSION owner) {
    return g_RmExports.nvx_openrm_attach_gpu ? (NV_STATUS)g_RmExports.nvx_openrm_attach_gpu(owner) : 0;
}

BOOLEAN NvxNativeSetSecondaryScanout(PVOID HwDeviceExtension) {
    return g_RmExports.NvxNativeSetSecondaryScanout ? (BOOLEAN)g_RmExports.NvxNativeSetSecondaryScanout(HwDeviceExtension, 0, 0, 0, 0) : FALSE;
}

static int NvxVxDOpenRmSetPrimaryMode(PVOID HwDeviceExtension, uint32_t width,
                                      uint32_t height, uint32_t bpp,
                                      uint32_t *framebufferPhysical) {
    return g_RmExports.NvxOpenRmSetPrimaryMode ?
        g_RmExports.NvxOpenRmSetPrimaryMode(HwDeviceExtension, width, height,
                                            bpp, framebufferPhysical) : 0;
}

static int NvxVxDOpenRmGetPrimaryScanoutCpuMapping(
    PVOID HwDeviceExtension, uint32_t *mappingAddress) {
    return g_RmExports.NvxOpenRmGetPrimaryScanoutCpuMapping ?
        g_RmExports.NvxOpenRmGetPrimaryScanoutCpuMapping(HwDeviceExtension,
                                                          mappingAddress) : 0;
}

static uint32_t __cdecl NvxOpenRmTimeoutBody(uint32_t ctxArg, uint32_t unused) {
    (void)unused;
    if (g_RmExports.NvxOpenRmTimeoutCallback)
        g_RmExports.NvxOpenRmTimeoutCallback((PVOID)(uintptr_t)ctxArg);
    return 0;
}

/* RM timer callbacks are deep RM code; never run them on the small VMM
   interrupt/timeout stack. */
VOID __stdcall NvxOpenRmTimeoutCallback(PVOID ctx) {
#if defined(NVX_WIN98_DIAG_NO_EVENT_STACK)
    (void)NvxOpenRmTimeoutBody((uint32_t)(uintptr_t)ctx, 0);
#else
    NvxEnsureLargeStack();
    (void)_NvxCallOnLargeStack((void *)NvxOpenRmTimeoutBody,
                               (uint32_t)(uintptr_t)ctx, 0);
#endif
}

static BOOLEAN NvxLoadRmDll(VOID) {
    static const char *paths[] = {
        "C:\\WINDOWS\\SYSTEM\\NVXRM.DLL",
        "C:\\NVXRM.DLL"
    };
    uint32_t hFile = 0;
    for (int i = 0; i < 2; i++) {
        if (_R0_OpenFile(paths[i], &hFile) == 0 && hFile != 0) {
            NvxShimLog("NVX [SHIM]: Opened RM DLL: ");
            NvxShimLog(paths[i]);
            NvxShimLog("\n");
            break;
        }
        hFile = 0;
    }
    if (!hFile) {
        NvxShimLog("NVX [SHIM]: Failed to open NVXRM.DLL\n");
        return FALSE;
    }

    static uint8_t hdrBuf[4096];
    uint32_t bytesRead = 0;
    if (_R0_ReadFileAt(hFile, sizeof(hdrBuf), hdrBuf, 0, &bytesRead) != 0 || bytesRead < 0x100) {
        NvxShimLog("NVX [SHIM]: Failed to read NVXRM.DLL headers\n");
        _R0_CloseFile(hFile);
        return FALSE;
    }
    if (hdrBuf[0] != 'M' || hdrBuf[1] != 'Z') {
        _R0_CloseFile(hFile);
        return FALSE;
    }
    uint32_t e_lfanew = *(uint32_t *)(hdrBuf + 0x3C);
    if (e_lfanew + 0x100 > bytesRead || *(uint32_t *)(hdrBuf + e_lfanew) != 0x00004550U) {
        _R0_CloseFile(hFile);
        return FALSE;
    }
    uint16_t numSections = *(uint16_t *)(hdrBuf + e_lfanew + 6);
    uint16_t optSize = *(uint16_t *)(hdrBuf + e_lfanew + 20);
    uint32_t optOff = e_lfanew + 24;
    uint32_t entryRva = *(uint32_t *)(hdrBuf + optOff + 16);
    uint32_t imageBase = *(uint32_t *)(hdrBuf + optOff + 28);
    uint32_t sizeOfImage = *(uint32_t *)(hdrBuf + optOff + 56);
    uint32_t sizeOfHeaders = *(uint32_t *)(hdrBuf + optOff + 60);
    uint32_t relocRva = *(uint32_t *)(hdrBuf + optOff + 96 + 5 * 8);
    uint32_t relocSize = *(uint32_t *)(hdrBuf + optOff + 96 + 5 * 8 + 4);

    /* PE images are based on 64KB boundaries. VideoPortAllocatePool returns
       an 8-byte pool-header offset from the page allocation, so using its
       return value directly produces a misaligned image base. Over-allocate
       enough room to align the mapped image while retaining the original
       pool allocation for its lifetime. */
    if (sizeOfImage == 0 || sizeOfImage > 0xffffffffU - 0xffffU) {
        NvxShimLog("NVX [SHIM]: Invalid NVXRM.DLL image size\n");
        _R0_CloseFile(hFile);
        return FALSE;
    }
    uint8_t *allocation = (uint8_t *)VideoPortAllocatePool(NULL,
        (VP_POOL_TYPE)0, sizeOfImage + 0xffffU, 0x4D52564EU);
    if (!allocation) {
        NvxShimLog("NVX [SHIM]: Failed to allocate NVXRM.DLL image\n");
        _R0_CloseFile(hFile);
        return FALSE;
    }
    uint8_t *base = (uint8_t *)(((uintptr_t)allocation + 0xffffU) &
                                ~(uintptr_t)0xffffU);
    NvxShimLog("NVX [SHIM]: NVXRM image base=");
    NvxShimLogHex((uint32_t)(uintptr_t)base);
    NvxShimLog(" allocation=");
    NvxShimLogHex((uint32_t)(uintptr_t)allocation);
    NvxShimLog(" bytes=");
    NvxShimLogHex(sizeOfImage);
    NvxShimLog(" preferred=");
    NvxShimLogHex(imageBase);
    NvxShimLog(" entryRva=");
    NvxShimLogHex(entryRva);
    NvxShimLog(" relocRva=");
    NvxShimLogHex(relocRva);
    NvxShimLog(" relocBytes=");
    NvxShimLogHex(relocSize);
    NvxShimLog("\n");
    VideoPortZeroMemory(base, sizeOfImage);
    if (sizeOfHeaders > sizeof(hdrBuf)) sizeOfHeaders = sizeof(hdrBuf);
    VideoPortMoveMemory(base, hdrBuf, sizeOfHeaders);

    uint32_t secOff = optOff + optSize;
    for (uint16_t s = 0; s < numSections; s++) {
        uint8_t *sec = hdrBuf + secOff + s * 40;
        uint32_t virtualSize = *(uint32_t *)(sec + 8);
        uint32_t vaddr = *(uint32_t *)(sec + 12);
        uint32_t rawSize = *(uint32_t *)(sec + 16);
        uint32_t rawPtr = *(uint32_t *)(sec + 20);
        uint32_t characteristics = *(uint32_t *)(sec + 36);
        NvxShimLog("NVX [SHIM]: NVXRM section ");
        for (uint32_t n = 0; n < 8 && sec[n]; n++) {
            char c[2] = {(char)sec[n], 0};
            NvxShimLog(c);
        }
        NvxShimLog(" RVA=");
        NvxShimLogHex(vaddr);
        NvxShimLog(" virtual=");
        NvxShimLogHex(virtualSize);
        NvxShimLog(" raw=");
        NvxShimLogHex(rawSize);
        NvxShimLog(" flags=");
        NvxShimLogHex(characteristics);
        NvxShimLog("\n");
        if (rawSize > 0 && rawPtr > 0 && vaddr + rawSize <= sizeOfImage) {
            uint32_t off = 0;
            while (off < rawSize) {
                uint32_t chunk = rawSize - off;
                if (chunk > 65536) chunk = 65536;
                uint32_t r = 0;
                if (_R0_ReadFileAt(hFile, chunk, base + vaddr + off, rawPtr + off, &r) != 0 || r == 0) {
                    break;
                }
                off += r;
            }
        }
    }
#if defined(NVX_WIN98_DIAG_SKIP_R0_DLL_CLOSEFILE)
    NvxShimLog("NVX [DLL-DIAG]: leaving NVXRM.DLL IFSMgr handle open for A/B boot.\n");
#else
    _R0_CloseFile(hFile);
#endif

    uint32_t delta = (uint32_t)base - imageBase;
    if (delta != 0 && relocRva != 0 && relocSize != 0) {
        uint32_t pos = 0;
        while (pos + 8 <= relocSize) {
            uint32_t blkVa = *(uint32_t *)(base + relocRva + pos);
            uint32_t blkSz = *(uint32_t *)(base + relocRva + pos + 4);
            if (blkSz < 8) break;
            uint32_t cnt = (blkSz - 8) / 2;
            uint16_t *entries = (uint16_t *)(base + relocRva + pos + 8);
            for (uint32_t j = 0; j < cnt; j++) {
                uint16_t e = entries[j];
                if ((e >> 12) == 3) {
                    uint32_t *patch = (uint32_t *)(base + blkVa + (e & 0xFFF));
                    *patch += delta;
                }
            }
            pos += blkSz;
        }
    }

    static NVX_WIN98_IMPORT_TABLE imp;
    imp.Size = sizeof(imp);
    imp.LogStr = (void (*)(const char *))NvxShimLog;
    imp.LogHex = (void (*)(uint32_t))NvxShimLogHex;
    imp.LogRingOnly = NvxShimLogRingOnlyImpl;
    imp.DbgBreakPoint = (void (__stdcall *)(void))DbgBreakPoint;
    imp.IoGetCurrentProcess = (void *(__stdcall *)(void))IoGetCurrentProcess;
    imp.KeBugCheckEx = (void (__stdcall *)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t))KeBugCheckEx;
    imp.KeGetCurrentIrql = (uint8_t (__stdcall *)(void))KeGetCurrentIrql;
    imp.KeStackAttachProcess = (void (__stdcall *)(void *, void *))KeStackAttachProcess;
    imp.KeUnstackDetachProcess = (void (__stdcall *)(void *))KeUnstackDetachProcess;
    imp.ObfDereferenceObject = (void (__fastcall *)(void *))ObfDereferenceObject;
    imp.ObfReferenceObject = (void (__fastcall *)(void *))ObfReferenceObject;
    imp.PsGetCurrentProcessId = (void *(__stdcall *)(void))PsGetCurrentProcessId;
    imp.PsGetVersion = (uint32_t (__stdcall *)(void *, void *, void *, void *))PsGetVersion;
#if defined(NVX_WIN98_DIAG_NO_CRITSEC)
    imp.NvxVmmBeginCriticalSection = NvxDiagNoCritSec;
    imp.NvxVmmEndCriticalSection = NvxDiagNoCritSec;
#else
    imp.NvxVmmBeginCriticalSection = NvxCountedBeginCritSec;
    imp.NvxVmmEndCriticalSection = NvxCountedEndCritSec;
#endif
    imp.NvxVmmSetGlobalTimeout = _NvxVmmSetGlobalTimeout;
    imp.NvxVmmCancelGlobalTimeout = _NvxVmmCancelGlobalTimeout;
    imp.NvxVmmDplibTimeoutCallback = (PVOID)NvxVmmDplibTimeoutCallback;
    imp.VideoPortAcquireSpinLock = (void (__stdcall *)(void *, void *, void *))VideoPortAcquireSpinLock;
    imp.VideoPortAllocatePool = (void *(__stdcall *)(void *, uint32_t, uint32_t, uint32_t))VideoPortAllocatePool;
    imp.VideoPortClearEvent = (void (__stdcall *)(void *, void *))VideoPortClearEvent;
    imp.VideoPortCreateEvent = (uint32_t (__stdcall *)(void *, uint32_t, void *, void **))VideoPortCreateEvent;
    imp.VideoPortCreateSpinLock = (uint32_t (__stdcall *)(void *, void **))VideoPortCreateSpinLock;
    imp.VideoPortDebugPrint = (void (*)(uint32_t, const char *, ...))VideoPortDebugPrint;
    imp.VideoPortDeleteEvent = (uint32_t (__stdcall *)(void *, void *))VideoPortDeleteEvent;
    imp.VideoPortDeleteSpinLock = (uint32_t (__stdcall *)(void *, void *))VideoPortDeleteSpinLock;
    imp.VideoPortFreePool = (void (__stdcall *)(void *, void *))VideoPortFreePool;
    imp.VideoPortGetCurrentIrql = (uint8_t (__stdcall *)(void))VideoPortGetCurrentIrql;
    imp.VideoPortGetDmaAdapter = (void *(__stdcall *)(void *, void *))VideoPortGetDmaAdapter;
    imp.VideoPortGetRegistryParameters = (uint32_t (__stdcall *)(void *, void *, uint8_t, void *, void *))VideoPortGetRegistryParameters;
    imp.VideoPortInitialize = (uint32_t (__stdcall *)(void *, void *, void *, void *))VideoPortInitialize;
    imp.VideoPortMapMemory = (void *(__stdcall *)(void *, uint64_t, uint32_t *, uint8_t *, void *))VideoPortMapMemory;
    imp.VideoPortMoveMemory = (void (__stdcall *)(void *, void *, uint32_t))VideoPortMoveMemory;
    imp.VideoPortPutDmaAdapter = (void (__stdcall *)(void *, void *))VideoPortPutDmaAdapter;
    imp.VideoPortQueryPerformanceCounter = (int64_t (__stdcall *)(void *, void *))VideoPortQueryPerformanceCounter;
    imp.VideoPortQuerySystemTime = (void (__stdcall *)(void *))VideoPortQuerySystemTime;
    imp.VideoPortReadRegisterUchar = (uint8_t (__stdcall *)(void *))VideoPortReadRegisterUchar;
    imp.VideoPortReadRegisterUlong = (uint32_t (__stdcall *)(void *))VideoPortReadRegisterUlong;
    imp.VideoPortReleaseSpinLock = (void (__stdcall *)(void *, void *, uint8_t))VideoPortReleaseSpinLock;
    imp.VideoPortSetEvent = (uint32_t (__stdcall *)(void *, void *))VideoPortSetEvent;
    imp.VideoPortSetRegistryParameters = (uint32_t (__stdcall *)(void *, void *, void *, uint32_t))VideoPortSetRegistryParameters;
    imp.VideoPortStallExecution = (void (__stdcall *)(uint32_t))VideoPortStallExecution;
    imp.VideoPortUnmapMemory = (uint32_t (__stdcall *)(void *, void *, void *))VideoPortUnmapMemory;
    imp.VideoPortWaitForSingleObject = (uint32_t (__stdcall *)(void *, void *, void *))VideoPortWaitForSingleObject;
    imp.VideoPortWriteRegisterUchar = (void (__stdcall *)(void *, uint8_t))VideoPortWriteRegisterUchar;
    imp.VideoPortWriteRegisterUlong = (void (__stdcall *)(void *, uint32_t))VideoPortWriteRegisterUlong;
    imp.VideoPortZeroMemory = (void (__stdcall *)(void *, uint32_t))VideoPortZeroMemory;
    imp.VideoPortAllocateCommonBuffer = (void *(__stdcall *)(void *, void *, uint32_t, void *, uint8_t, void *))VideoPortAllocateCommonBuffer;
    imp.VideoPortFreeCommonBuffer = (void (__stdcall *)(void *, void *, uint32_t, void *, void *, uint8_t))VideoPortFreeCommonBuffer;
    imp.VideoPortQueueDpc = (uint8_t (__stdcall *)(void *, void *, void *))VideoPortQueueDpc;
    imp.VideoPortGetAccessRanges = (uint32_t (__stdcall *)(void *, uint32_t, void *, uint32_t, void *, void *, void *, void *))VideoPortGetAccessRanges;
    imp.VideoPortGetBusData = (uint32_t (__stdcall *)(void *, uint32_t, uint32_t, void *, uint32_t, uint32_t))VideoPortGetBusData;
    imp.VideoPortSetBusData = (uint32_t (__stdcall *)(void *, uint32_t, uint32_t, void *, uint32_t, uint32_t))VideoPortSetBusData;
    imp.VideoPortCreateSecondaryDisplay = (uint32_t (__stdcall *)(void *, void **, uint32_t))VideoPortCreateSecondaryDisplay;
    imp.VideoPortEnumerateChildren = (uint32_t (__stdcall *)(void *, void *))VideoPortEnumerateChildren;
    imp.VideoPortGetDeviceBase = (void *(__stdcall *)(void *, uint64_t, uint32_t, uint8_t))VideoPortGetDeviceBase;
    imp.RtlRandomEx = (uint32_t (__stdcall *)(uint32_t *))RtlRandomEx;
    imp.KeFlushWriteBuffer = (void (__stdcall *)(void))KeFlushWriteBuffer;
    imp.g_pNvxFirmwareStart = g_pNvxFirmwareStart;
    imp.g_pNvxFirmwareEnd = g_pNvxFirmwareEnd;
    imp.g_pNvxUcodesStart = g_pNvxUcodesStart;
    imp.g_pNvxUcodesEnd = g_pNvxUcodesEnd;
    imp.NvxMdlAllocateRmBacking = (void *(*)(uint32_t, uint32_t, uint32_t, uint64_t *))NvxMdlAllocateRmBacking;
    imp.NvxMdlAllocateRmDmaBacking = (void *(*)(uint32_t, uint32_t, uint64_t *))NvxMdlAllocateRmDmaBacking;
    imp.NvxMdlFreeRmBacking = NvxMdlFreeRmBacking;
    imp.NvxMdlFreeRmDmaBacking = NvxMdlFreeRmDmaBacking;
    imp.NvxMdlMapRmBacking = NvxMdlMapRmBacking;
    imp.NvxMdlUnmapRmBacking = NvxMdlUnmapRmBacking;
    imp.NvxMdlMapUser = NvxMdlMapUser;
    imp.NvxMdlUnmapUser = NvxMdlUnmapUser;
    imp.NvxMdlAllocateGartBacking = (void *(*)(uint32_t, uint32_t, uint64_t *))NvxMdlAllocateGartBacking;
    imp.NvxMdlFreeGartBacking = NvxMdlFreeGartBacking;

    g_RmExports.Size = sizeof(g_RmExports);
    PFN_NVX_RM_DLL_ENTRY entry = (PFN_NVX_RM_DLL_ENTRY)(base + entryRva);
    if (entry(&imp, &g_RmExports) != 0 || !g_RmExports.DriverEntry) {
        NvxShimLog("NVX [SHIM]: NVXRM.DLL entry failed\n");
        return FALSE;
    }
    NvxShimLog("NVX [SHIM]: NVXRM.DLL loaded successfully\n");
    return TRUE;
}

VOID NvxVxDLogControlMsg(uint32_t msg) {
    uint32_t *sp = (uint32_t *)&msg;
    NvxShimLog("NVX [VMM-CTRL]: crit depth=");
    NvxShimLogHex((uint32_t)g_NvxCritDepth);
    NvxShimLog(" max=");
    NvxShimLogHex((uint32_t)g_NvxCritMax);
    NvxShimLog(" underflow=");
    NvxShimLogHex((uint32_t)g_NvxCritUnderflow);
    NvxShimLog("\n");
    NvxShimLog("NVX [VMM-CTRL]: msg=0x");
    NvxShimLogHex(msg);
    NvxShimLog(" stack=");
    for (int i = 0; i < 20; ++i) {
        NvxShimLogHex(sp[i]);
        NvxShimLog(i == 19 ? "\n" : " ");
    }
    if (msg == 5U || msg == 6U) {
        if (msg == 5U) {
            uint32_t pte = 0;
            extern uint32_t __attribute__((stdcall)) _CopyPageTable(uint32_t LinPgNum, uint32_t nPages, void *Buffer, uint32_t Flags);
            if (_CopyPageTable(0xC2001U, 1U, &pte, 0U) && (pte & 1U)) {
                const uint8_t *p = (const uint8_t *)0xC20019F0U;
                NvxShimLog("NVX [VMM-003B]: pte=");
                NvxShimLogHex(pte);
                NvxShimLog(" bytes=");
                for (int i = 0; i < 32; ++i) {
                    static const char hex[] = "0123456789ABCDEF";
                    char buf[4];
                    buf[0] = hex[(p[i] >> 4) & 0xF];
                    buf[1] = hex[p[i] & 0xF];
                    buf[2] = ' ';
                    buf[3] = '\0';
                    NvxShimLog(buf);
                }
                NvxShimLog("\n");
            } else {
                NvxShimLog("NVX [VMM-003B]: unmapped pte=");
                NvxShimLogHex(pte);
                NvxShimLog("\n");
            }
        }
        volatile uint8_t *vga = (volatile uint8_t *)_MapPhysToLinear(0xB8000U, 4000U, 0);
        if (vga && vga != (volatile uint8_t *)(uintptr_t)-1) {
            char line[81];
            NvxShimLog("NVX [VMM-VGA-TEXT]:\n");
            for (int row = 0; row < 25; ++row) {
                int last = -1;
                for (int col = 0; col < 80; ++col) {
                    uint8_t ch = vga[(row * 80 + col) * 2];
                    if (ch < 0x20 || ch > 0x7E)
                        ch = ' ';
                    line[col] = (char)ch;
                    if (ch != ' ')
                        last = col;
                }
                if (last >= 0) {
                    line[last + 1] = '\0';
                    NvxShimLog("  ");
                    NvxShimLog(line);
                    NvxShimLog("\n");
                }
            }
        }
    }
    NvxShimLogFlush();
}

VOID NvxVxDDeviceInit(VOID) {
    NvxShimLog("\n========================================\n");
    NvxShimLog(" NVX Miniport Driver (Win98 Ring 0 GSP)\n");
    NvxShimLog("========================================\n");
    /* Keep the LE image small and allocate large adapter state through VMM.
       Win9x locks preloaded VxD objects; embedding the full BO/session tables
       there made the loader reject the module before this entry point ran. */
    g_pPrimaryDevExt = (NVX_DEVICE_EXTENSION *)VideoPortAllocatePool(NULL,
        (VP_POOL_TYPE)0, sizeof(*g_pPrimaryDevExt), 0x58564E50U);
    if (!g_pPrimaryDevExt) {
        NvxShimLog("NVX [SHIM]: Primary device-extension allocation failed\n");
        return;
    }
#if !NVX_WIN98_SINGLE_MONITOR
    g_pSecondaryDevExt = (NVX_DEVICE_EXTENSION *)VideoPortAllocatePool(NULL,
        (VP_POOL_TYPE)0, sizeof(*g_pSecondaryDevExt), 0x58564E53U);
    if (!g_pSecondaryDevExt) {
        NvxShimLog("NVX [SHIM]: Secondary device-extension allocation failed\n");
        VideoPortFreePool(NULL, g_pPrimaryDevExt);
        g_pPrimaryDevExt = NULL;
        return;
    }
#endif
    NvxShimLog("NVX [SHIM]: Device_Init complete (deferring NVXRM.DLL load to Init_Complete)\n");
}

#define NVX_LARGE_STACK_SLOTS 4
#define NVX_LARGE_STACK_PAGES 16U
static uint32_t g_NvxStackBase[NVX_LARGE_STACK_SLOTS];
static uint32_t g_NvxStackTopArr[NVX_LARGE_STACK_SLOTS];
static volatile uint32_t g_NvxStackBusy[NVX_LARGE_STACK_SLOTS];
static uint32_t g_NvxStackSavedEsp[NVX_LARGE_STACK_SLOTS];

/* Called from the trampoline with the current ESP. Returns the top of a free
   private stack (marked busy), or 0 when the caller is already on one of them
   (nested entry) or none is available. */
uint32_t __attribute__((cdecl)) NvxLargeStackAcquire(uint32_t curEsp)
{
    uint32_t i;
    if (!g_NvxLargeStackTop)
        return 0;
    for (i = 0; i < NVX_LARGE_STACK_SLOTS; ++i)
        if (curEsp >= g_NvxStackBase[i] && curEsp <= g_NvxStackTopArr[i])
            return 0;
    for (i = 0; i < NVX_LARGE_STACK_SLOTS; ++i)
        if (__sync_bool_compare_and_swap(&g_NvxStackBusy[i], 0, 1)) {
            g_NvxStackSavedEsp[i] = curEsp;
            return g_NvxStackTopArr[i];
        }
    NvxShimLog("NVX [STACK]: no free private stack; staying on caller stack.\n");
    return 0;
}

uint32_t __attribute__((cdecl)) NvxLargeStackRelease(uint32_t top, uint32_t espAtReturn)
{
    uint32_t i, saved = 0;
    for (i = 0; i < NVX_LARGE_STACK_SLOTS; ++i)
        if (g_NvxStackTopArr[i] == top) {
            saved = g_NvxStackSavedEsp[i];
            if (espAtReturn != top - 8U) {
                NvxShimLog("NVX [STACK]: IMBALANCE slot top=");
                NvxShimLogHex(top);
                NvxShimLog(" espAtReturn=");
                NvxShimLogHex(espAtReturn);
                NvxShimLog(" expected=");
                NvxShimLogHex(top - 8U);
                NvxShimLog("\n");
            }
            __sync_lock_release(&g_NvxStackBusy[i]);
            break;
        }
    return saved;
}

static void NvxEnsureLargeStack(void) {
    uint32_t i;
    if (g_NvxLargeStackTop)
        return;
    for (i = 0; i < NVX_LARGE_STACK_SLOTS; ++i) {
        uint32_t phys = 0;
        void *mem = _PageAllocate(NVX_LARGE_STACK_PAGES, 1 /* PG_SYS */, 0, 0, 0,
                                  0x000FFFFF, &phys, 0x0000000B);
        if (!mem)
            mem = _PageAllocate(NVX_LARGE_STACK_PAGES, 1, 0, 0, 0, 0x000FFFFF, &phys, 0x00000009);
        if (!mem)
            break;
        g_NvxStackBase[i] = (uint32_t)(uintptr_t)mem;
        g_NvxStackTopArr[i] = (g_NvxStackBase[i] + (NVX_LARGE_STACK_PAGES * 4096U) - 16U) & ~15U;
        NvxShimLog("NVX [STACK]: private stack base=");
        NvxShimLogHex(g_NvxStackBase[i]);
        NvxShimLog(" top=");
        NvxShimLogHex(g_NvxStackTopArr[i]);
        NvxShimLog("\n");
    }
    if (i == NVX_LARGE_STACK_SLOTS) {
        g_NvxLargeStackBase = g_NvxStackBase[0];
        g_NvxLargeStackTop = g_NvxStackTopArr[0];   /* non-zero: pool ready */
    }
}

static uint32_t NvxInitWork(void) {
    /* NVXRM.DLL snapshots the firmware pointers from the import table in its
       entry point, so load the GSP image before loading the DLL. */
    g_NvxLogAuto = 1;
    NvxShimLog("NVX [OPENRM]: Loading firmware before NVXRM.DLL.\n");
    NvxShimLogFlush();
    if (!NvxLoadFirmwareIntoMemory()) {
        NvxShimLog("NVX [OPENRM]: Firmware load failed; adapter remains detached.\n");
        g_NvxLogAuto = 0;
        NvxShimLogFlush();
        return 0;
    }
    NvxShimLog("NVX [SHIM]: Loading NVXRM.DLL...\n");
    NvxShimLogFlush();
    if (!NvxLoadRmDll()) {
        NvxShimLog("NVX [SHIM]: Failed to load NVXRM.DLL\n");
        g_NvxLogAuto = 0;
        NvxShimLogFlush();
        return 0;
    }
    NvxShimLog("NVX [SHIM]: Calling DriverEntry...\n");
    NvxShimLogFlush();
    ULONG st = g_RmExports.DriverEntry(NULL, NULL);
    NvxShimLog("NVX [SHIM]: DriverEntry returned: 0x");
    NvxShimLogHex(st);
    NvxShimLog("\n");
    NvxShimLogFlush();
#if defined(NVX_WIN98_DIAG_NO_ATTACH)
    NvxShimLog("NVX [DIAG]: DLL loaded and DriverEntry done; skipping RM attach.\n");
    return 0;
#endif
    {
        NV_STATUS status = nvx_openrm_attach_gpu(&g_PrimaryDevExt);
        NvxShimLog("NVX [OPENRM]: upstream adapter attach status=0x");
        NvxShimLogHex((uint32_t)status);
        NvxShimLog("\n");
        if (status == NV_OK) {
            g_NvxOpenRmAttached = 1;
            NvxShimLog("NVX [OPENRM]: upstream RM initialized.\n");
            if (g_pNvxFirmwareStart) {
#if defined(NVX_WIN98_DIAG_KEEP_FW_STAGING)
                NvxShimLog("NVX [FIRMWARE-DIAG]: retaining staging buffer for A/B boot.\n");
#else
                NvxShimLog("NVX [FIRMWARE]: freeing staging buffer after RM attach.\n");
                NvxFreeFirmwareStaging();
#endif
            }
            if (!g_RmExports.NvxOpenRmPostAttach ||
                !g_RmExports.NvxOpenRmPostAttach(&g_PrimaryDevExt)) {
                NvxShimLog("NVX [OPENRM]: post-attach display discovery/mode setup failed.\n");
            }
        } else if (g_pNvxFirmwareStart) {
#if defined(NVX_WIN98_DIAG_KEEP_FW_STAGING)
            NvxShimLog("NVX [FIRMWARE-DIAG]: retaining staging buffer after failed attach.\n");
#else
            NvxShimLog("NVX [FIRMWARE]: freeing staging buffer after failed RM attach.\n");
            NvxFreeFirmwareStaging();
#endif
        }
    }
#ifndef NVX_WIN98_NO_INTX_MASK
    NvxMaskGpuIntx();
#endif
    NvxShimLogPoolStats();
    NvxShimLog("NVX [SHIM]: Init_Complete returning to VMM.\n");
    g_NvxLogAuto = 0;
    NvxShimLogFlush();
    return 0;
}

extern uint32_t __stdcall _NvxVmmSetGlobalTimeout(uint32_t, void *, void *);
extern VOID NvxVmmDeferredAttachTimeoutCallback(VOID);

static uint32_t __cdecl NvxInitWorkBody(uint32_t a, uint32_t b) { (void)a; (void)b; return NvxInitWork(); }

#if defined(NVX_WIN98_DEFER_ATTACH_MS)
/* Runs from a VMM global event once the system has finished booting. */
static VOID NTAPI NvxDeferredAttachDpc(PVOID owner, PVOID context)
{
    (void)owner; (void)context;
    NvxShimLog("NVX [DEFER]: running deferred firmware/DLL/RM attach.\n");
    NvxEnsureLargeStack();
    (void)_NvxCallOnLargeStack((void *)NvxInitWorkBody, 0, 0);
    NvxShimLog("NVX [DEFER]: deferred attach finished.\n");
}

/* VMM timeout thunk target; keep it tiny and hand the work to an event. */
VOID __stdcall NvxVxDDeferredAttachTimeout(PVOID ref)
{
    (void)ref;
    (void)VideoPortQueueDpc(&g_PrimaryDevExt, NvxDeferredAttachDpc, NULL);
}
#else
VOID __stdcall NvxVxDDeferredAttachTimeout(PVOID ref) { (void)ref; }
#endif

static uint32_t __cdecl NvxVxDInitCompleteOnLargeStack(uint32_t unused1, uint32_t unused2) {
    (void)unused1;
    (void)unused2;
    NvxShimLog("NVX: Init_Complete message received (64KB stack)!\n");
#if defined(NVX_WIN98_DEFER_ATTACH_MS)
    NvxShimLog("NVX [DEFER]: postponing firmware/DLL/RM attach until after boot.\n");
    (void)_NvxVmmSetGlobalTimeout(NVX_WIN98_DEFER_ATTACH_MS,
                                  (void *)NvxVmmDeferredAttachTimeoutCallback, NULL);
    return 0;
#elif defined(NVX_WIN98_ATTACH_IN_INIT_COMPLETE)
    return NvxInitWork();
#else
    /* A synchronous RM attach takes tens of seconds. Running it inside the
       Init_Complete control message, or in a VMM global event during boot,
       stalls Windows startup and Windows exits (System_Exit). Wait for the
       first IOCTL_NVX_INIT_GSP from a normal thread context instead. */
    NvxShimLog("NVX [OPENRM]: RM attach waits for IOCTL_NVX_INIT_GSP.\n");
    NvxShimLogFlush();
    return 0;
#endif
}

/* The Win98 VxD registers no GPU ISR. A live GSP raises INTx, which Windows
   would deliver unhandled on a shared line. Set PCI COMMAND.InterruptDisable
   (bit 10) on the NVIDIA display function so the line stays quiet. */
static void NvxMaskGpuIntx(void)
{
    uint8_t bus, dev, func;
    if (NvxFindGpuFunction(&bus, &dev, &func)) {
        uint32_t cmd = PciReadConfig32(bus, dev, func, 0x04);
#if defined(NVX_WIN98_DIAG_CLEAR_BUSMASTER)
        cmd &= ~0x0004U;   /* diagnostic: stop all GPU DMA */
#endif
        PciWriteConfig32(bus, dev, func, 0x04, cmd | 0x0400U);
        NvxShimLog("NVX [SHIM]: GPU INTx masked via PCI command bit 10.\n");
    }
}

VOID NvxVxDInitComplete(VOID) {
    NvxEnsureLargeStack();
    (void)_NvxCallOnLargeStack((void *)NvxVxDInitCompleteOnLargeStack, 0, 0);
}

/* Attach OpenRM from a normal thread context (DIOC or the WINVBE PM API),
   never from a boot-time VMM event: a multi-second attach there stalls
   Windows startup and Windows exits. Returns 1 when attached. */
static int NvxVxDEnsureAttached(void)
{
    static volatile uint32_t attachBusy;
    if (g_NvxOpenRmAttached)
        return 1;
    if (!__sync_bool_compare_and_swap(&attachBusy, 0, 1))
        return 0;   /* another caller is already attaching */
    NvxShimLog("NVX [OPENRM]: firmware/DLL/RM attach in caller context.\n");
    NvxShimLogFlush();
    NvxEnsureLargeStack();
    (void)_NvxCallOnLargeStack((void *)NvxInitWorkBody, 0, 0);
    NvxMaskGpuIntx();
    NvxShimLog("NVX [OPENRM]: attach in caller context finished, attached=");
    NvxShimLogHex((uint32_t)g_NvxOpenRmAttached);
    NvxShimLog("\n");
    NvxShimLogFlush();
    __sync_lock_release(&attachBusy);
    return g_NvxOpenRmAttached ? 1 : 0;
}

/* VxD DeviceIOControl Entry Point (called from vxd_entry.asm) */
#define IOCTL_NVX_GET_HEAD0_INFO  0x0001
#define IOCTL_NVX_GET_HEAD1_INFO  0x0002
#define IOCTL_NVX_GPU_COPY        0x0003
#define IOCTL_NVX_INIT_GSP        0x0004
#define IOCTL_NVX_TRAIN_DP        0x0005
#define IOCTL_NVX_SET_SECONDARY_SCANOUT 0x0006

typedef struct _NVX_HEAD_INFO {
    uint32_t PhysLfb;
    uint32_t Width;
    uint32_t Height;
    uint32_t Pitch;
    uint32_t Bpp;
} NVX_HEAD_INFO;

/* Win9x ABI adapter: pass the shared request unchanged to the same miniport
 * handler used by the XP XDDM path. Keep policy, validation, and GPU packet
 * construction in nvxmp.c / NvxGspSubmit* rather than cloning them here. */
static int NvxShimDispatchMiniportIoctlForProcess(uint32_t ioctlCode,
                                void *inBuffer, uint32_t inBytes,
                                void *outBuffer, uint32_t outBytes,
                                uint32_t *bytesReturned,
                                ULONG processId) {
    VIDEO_REQUEST_PACKET request;
    STATUS_BLOCK statusBlock;
    BOOLEAN started;

    if (!g_NvxMiniportStartIo || (inBytes && !inBuffer) ||
        (outBytes && !outBuffer)) {
        static uint32_t preLogs;
        if (preLogs++ < 20U) {
            NvxShimLog("NVX [DISPATCH-PRE]: code=");
            NvxShimLogHex(ioctlCode);
            NvxShimLog(" in=");NvxShimLogHex((uint32_t)(uintptr_t)inBuffer);
            NvxShimLog(" out=");NvxShimLogHex((uint32_t)(uintptr_t)outBuffer);
            NvxShimLog("\n");
        }
        return -1;
    }

    /* The miniport's client/BO tables are keyed by the current process
       context. Win9x DIOC calls can arrive from different applications, so
       keep the process tag and synchronous HwStartIO request atomic. */
    /* GDI can re-enter through a cursor DDI while a synchronous miniport
       request owns this lock. Spinning there prevents the interrupted
       request from returning on Win9x. Fail the cursor update so GDI can
       fall back; never enter HwStartIO with another request's process tag. */
    if (ioctlCode == 0x00230880UL || ioctlCode == 0x00230884UL) {
        if (__sync_lock_test_and_set(&g_NvxMiniportDispatchBusy, 1U)) {
            if (bytesReturned)
                *bytesReturned = 0;
            return -1;
        }
    } else {
        while (__sync_lock_test_and_set(&g_NvxMiniportDispatchBusy, 1U)) { }
    }
    g_NvxShimCurrentProcessId = processId ? processId : 1U;

    VideoPortZeroMemory(&request, sizeof(request));
    VideoPortZeroMemory(&statusBlock, sizeof(statusBlock));
    request.IoControlCode = ioctlCode;
    request.StatusBlock = &statusBlock;
    request.InputBuffer = inBuffer;
    request.InputBufferLength = inBytes;
    request.OutputBuffer = outBuffer;
    request.OutputBufferLength = outBytes;

    started = g_NvxMiniportStartIo(&g_PrimaryDevExt, &request);
    if (bytesReturned)
        *bytesReturned = (uint32_t)statusBlock.Information;
    __sync_lock_release(&g_NvxMiniportDispatchBusy);
    if (!(started && statusBlock.Status == NO_ERROR)) {
        static uint32_t failLogs, waitFails;
        /* TEMP stall diagnosis: every failed timed wait (not the polls). */
        if (ioctlCode == 0x00230984UL && inBytes == sizeof(NVX_3D_NVK_WAIT) &&
            ((NVX_3D_NVK_WAIT *)inBuffer)->TimeoutMs) {
            static uint32_t timedLogs;
            const NVX_3D_NVK_WAIT *w = (const NVX_3D_NVK_WAIT *)inBuffer;
            if (timedLogs++ < 40U) {
                NvxShimLog("NVX [TIMED-WAIT-FAIL]: ms=");
                NvxShimLogHex(w->TimeoutMs);
                NvxShimLog(" fence=");NvxShimLogHex((uint32_t)w->FenceValue);
                NvxShimLog(" status=");NvxShimLogHex(statusBlock.Status);
                NvxShimLog(" started=");NvxShimLogHex((uint32_t)started);
                NvxShimLog("\n");
            }
        }
        /* Fence waits (0x230984) fail routinely while polling: sample them. */
        if (ioctlCode == 0x00230984UL ? (++waitFails % 2000U) == 0U
                                      : failLogs++ < 40U) {
            NvxShimLog("NVX [DISPATCH-FAIL]: code=");
            NvxShimLogHex(ioctlCode);
            NvxShimLog(" started=");
            NvxShimLogHex((uint32_t)started);
            NvxShimLog(" status=");
            NvxShimLogHex((uint32_t)statusBlock.Status);
            NvxShimLog("\n");
        }
    }
    return started && statusBlock.Status == NO_ERROR ? 0 : -1;
}

int NvxShimDispatchMiniportIoctl(uint32_t ioctlCode,
                                void *inBuffer, uint32_t inBytes,
                                void *outBuffer, uint32_t outBytes,
                                uint32_t *bytesReturned) {
    return NvxShimDispatchMiniportIoctlForProcess(ioctlCode, inBuffer,
        inBytes, outBuffer, outBytes, bytesReturned,
        g_NvxShimCurrentProcessId);
}

/* The VxD DIOC boundary is not an I/O-manager METHOD_BUFFERED boundary.
 * Accept only known fixed ABI packets and bound all variable payloads before
 * exposing caller buffers to HwStartIO. Buffer mappings are tied to the
 * DIOC caller's process context by the miniport's client token. */
static int NvxVxDValidate3dDio(uint32_t code, uint32_t inBytes,
                               uint32_t outBytes) {
    switch (code) {
    case IOCTL_NVX_OPENRM_RMAPI:
        /* Unlike XP's METHOD_BUFFERED path, DIOC does not marshal a system
         * buffer. Bound the fixed envelope here; the RMAPI bridge validates
         * its operation-specific payload in nvx_openrm_rmapi.c. */
        return inBytes == sizeof(NVX_OPENRM_RMAPI_REQUEST) &&
               outBytes >= sizeof(NVX_OPENRM_RMAPI_REQUEST);
    case IOCTL_NVX_3D_QUERY_CAPS:
        return inBytes == 0 && outBytes >= sizeof(NVX_3D_QUERY_CAPS);
    case IOCTL_NVX_3D_ALLOC_BUFFER:
        return inBytes == sizeof(NVX_3D_ALLOC_BUFFER) &&
               outBytes >= sizeof(NVX_3D_ALLOC_BUFFER);
    case IOCTL_NVX_3D_MAP_BUFFER:
        return inBytes == sizeof(NVX_3D_MAP_BUFFER) &&
               outBytes >= sizeof(NVX_3D_MAP_BUFFER);
    case IOCTL_NVX_3D_SUBMIT:
        return inBytes == sizeof(NVX_3D_SUBMIT) &&
               outBytes >= sizeof(NVX_3D_SUBMIT);
    case IOCTL_NVX_3D_WAIT_FENCE:
        return inBytes == sizeof(NVX_3D_WAIT_FENCE) &&
               outBytes >= sizeof(NVX_3D_WAIT_FENCE);
    case IOCTL_NVX_3D_FREE_BUFFER:
        return inBytes == sizeof(NVX_3D_FREE_BUFFER) && outBytes == 0;
    case IOCTL_NVX_3D_UPLOAD_BUFFER:
        return inBytes >= sizeof(NVX_3D_UPLOAD_BUFFER) &&
               inBytes <= sizeof(NVX_3D_UPLOAD_BUFFER) + NVX_3D_MAX_UPLOAD_BYTES &&
               outBytes == 0;
    case IOCTL_NVX_3D_READBACK_BUFFER:
        return inBytes == sizeof(NVX_3D_READBACK) &&
               outBytes >= NVX_3D_READBACK_BYTES &&
               outBytes <= NVX_3D_MAX_DOWNLOAD_BYTES;
    case IOCTL_NVX_3D_NVC0_CLEAR:
    case IOCTL_NVX_3D_NVC0_NATIVE_CLEAR:
        return inBytes == sizeof(NVX_3D_NVC0_CLEAR) &&
               outBytes >= sizeof(NVX_3D_NVC0_CLEAR);
    case IOCTL_NVX_3D_DOWNLOAD_BUFFER:
        return inBytes == sizeof(NVX_3D_DOWNLOAD_BUFFER) &&
               outBytes > 0 && outBytes <= NVX_3D_MAX_DOWNLOAD_BYTES;
    case IOCTL_NVX_SCANOUT_READBACK:
        return inBytes == sizeof(NVX_SCANOUT_READBACK) &&
               outBytes >= sizeof(NVX_SCANOUT_READBACK);
    case IOCTL_NVX_3D_VALIDATE_BATCH:
        return inBytes >= sizeof(NVX_3D_BATCH_HEADER) &&
               inBytes <= NVX_3D_MAX_BATCH_BYTES && outBytes == 0;
    case IOCTL_NVX_3D_CLIENT_OPEN:
        return inBytes == sizeof(NVX_3D_CLIENT_SESSION) &&
               outBytes >= sizeof(NVX_3D_CLIENT_SESSION);
    case IOCTL_NVX_3D_CLIENT_CLOSE:
        return inBytes == sizeof(NVX_3D_CLIENT_SESSION) && outBytes == 0;
    case IOCTL_NVX_3D_CHANNEL_LEASE:
        return inBytes == sizeof(NVX_3D_CHANNEL_LEASE) &&
               outBytes >= sizeof(NVX_3D_CHANNEL_LEASE);
    case IOCTL_NVX_3D_SUBMIT_BATCH:
        return inBytes >= sizeof(NVX_3D_BATCH_HEADER) &&
               inBytes <= NVX_3D_MAX_BATCH_BYTES &&
               outBytes >= sizeof(NVX_3D_BATCH_RESULT);
    case IOCTL_NVX_3D_NVK_EXEC:
        return inBytes >= sizeof(NVX_3D_NVK_EXEC) &&
               inBytes <= sizeof(NVX_3D_NVK_EXEC) +
                   NVX_3D_NVK_MAX_ENTRIES * sizeof(NVX_3D_NVK_EXEC_ENTRY) &&
               outBytes >= sizeof(NVX_3D_NVK_EXEC_RESULT);
    case IOCTL_NVX_3D_NVK_WAIT:
        return inBytes == sizeof(NVX_3D_NVK_WAIT) &&
               outBytes >= sizeof(NVX_3D_NVK_WAIT);
    case IOCTL_NVX_3D_IMPORT_RM:
        return inBytes == sizeof(NVX_3D_IMPORT_RM) &&
               outBytes >= sizeof(NVX_3D_IMPORT_RM);
    case IOCTL_NVX_3D_PRESENT_COPY:
        return inBytes == sizeof(NVX_3D_PRESENT_COPY) && outBytes == 0;
    case IOCTL_NVX_3D_UPLOAD_SPANS:
        return inBytes >= sizeof(NVX_3D_UPLOAD_SPANS) &&
               inBytes <= sizeof(NVX_3D_UPLOAD_SPANS) + NVX_3D_MAX_UPLOAD_BYTES &&
               outBytes == 0;
    case IOCTL_NVX_3D_PRESENT_BATCH:
        return inBytes == sizeof(NVX_3D_PRESENT_BATCH) && outBytes == 0;
    default:
        return 0;
    }
}

/* Shared GPU path for the narrow Win98 PM API: validate screen-space values,
 * query the shared miniport's current scanout VA, then forward a standard
 * miniport rectangle-fill request. No caller-supplied GPU pointer is trusted. */
static int NvxVxDSubmitSolidRect(uint32_t x, uint32_t y,
                                uint32_t width, uint32_t height,
                                uint32_t color) {
    PVIDEO_MODE_INFORMATION mode;
    ULONG64 scanoutGpuVa;
    uint32_t bytesReturned = 0;
    NVX_ACCEL_FILL_RECT_PARAMS params;

    if (!g_pPrimaryDevExt ||
        g_PrimaryDevExt.CurrentModeIndex >= g_PrimaryDevExt.NumModes ||
        !width || !height || x > 0xffffU || y > 0xffffU ||
        width > 0xffffU || height > 0xffffU)
        return -1;
    mode = &g_PrimaryDevExt.Modes[g_PrimaryDevExt.CurrentModeIndex];
    if (mode->BitsPerPlane * mode->NumberOfPlanes != 32U ||
        x >= mode->VisScreenWidth || y >= mode->VisScreenHeight ||
        width > mode->VisScreenWidth - x ||
        height > mode->VisScreenHeight - y ||
        width > 0x3fffffffU || mode->ScreenStride < width * 4U)
        return -1;

    /* The GSP VA is stable across Win98 mode changes. Query it once, and
       invalidate if the miniport's initialized scanout base changes. */
    if (g_NvxScanoutGpuVa != g_PrimaryDevExt.GspVramGpuVa)
        g_NvxScanoutGpuVa = 0;
    if (!g_NvxScanoutGpuVa) {
        scanoutGpuVa = 0;
        if (NvxShimDispatchMiniportIoctl(IOCTL_NVX_SCANOUT_GPU_VA,
                                         NULL, 0, &scanoutGpuVa,
                                         sizeof(scanoutGpuVa), &bytesReturned) ||
            bytesReturned != sizeof(scanoutGpuVa) || !scanoutGpuVa)
            return -1;
        g_NvxScanoutGpuVa = scanoutGpuVa;
    }
    scanoutGpuVa = g_NvxScanoutGpuVa;

    params.DstGpuVa = scanoutGpuVa + (ULONG64)y * mode->ScreenStride +
                      (ULONG64)x * 4ULL;
    params.Color = color;
    params.Pitch = mode->ScreenStride;
    params.BytesPerLine = width * 4U;
    params.LineCount = height;
    return NvxShimDispatchMiniportIoctl(IOCTL_NVX_ACCEL_FILL_RECT,
                                        &params, sizeof(params), NULL, 0,
                                        NULL);
}

/* Screen copies use the same verified CE engine as the XP miniport. The
 * miniport stages intersecting rectangles through reserved scratch memory,
 * retaining BitBlt's overlap/memmove behavior without CPU reads from VRAM. */
static int NvxVxDSubmitCopyRect(uint32_t sx, uint32_t sy,
                                uint32_t dx, uint32_t dy,
                                uint32_t width, uint32_t height) {
    PVIDEO_MODE_INFORMATION mode;
    NVX_ACCEL_COPY_PARAMS params;
    ULONG64 scanoutGpuVa, srcOffset, dstOffset, srcSpan, dstSpan, rowBytes;
    uint32_t bytesReturned = 0;
    if (!g_pPrimaryDevExt ||
        g_PrimaryDevExt.CurrentModeIndex >= g_PrimaryDevExt.NumModes ||
        /* OpenRM never sets the legacy GspInitialized flag; the CE channel is
           tracked by GspCopyVerified there. */
        !(g_PrimaryDevExt.GspInitialized || g_PrimaryDevExt.OpenRmLifecycleState) ||
        !g_PrimaryDevExt.GspCopyVerified ||
        g_PrimaryDevExt.GspChannelFaulted || !width || !height ||
        width > 4096U || height > 4096U)
        return -1;
    mode = &g_PrimaryDevExt.Modes[g_PrimaryDevExt.CurrentModeIndex];
    if (mode->BitsPerPlane * mode->NumberOfPlanes != 32U ||
        sx > mode->VisScreenWidth || dx > mode->VisScreenWidth ||
        sy > mode->VisScreenHeight || dy > mode->VisScreenHeight ||
        width > mode->VisScreenWidth - sx ||
        width > mode->VisScreenWidth - dx ||
        height > mode->VisScreenHeight - sy ||
        height > mode->VisScreenHeight - dy ||
        mode->ScreenStride < mode->VisScreenWidth * 4U)
        return -1;
    rowBytes = (ULONG64)width * 4ULL;
    srcOffset = (ULONG64)sy * mode->ScreenStride + (ULONG64)sx * 4ULL;
    dstOffset = (ULONG64)dy * mode->ScreenStride + (ULONG64)dx * 4ULL;
    srcSpan = (ULONG64)(height - 1U) * mode->ScreenStride + rowBytes;
    dstSpan = srcSpan;
    if (rowBytes * height < 4096ULL || srcSpan > 0x01000000ULL ||
        dstSpan > 0x01000000ULL)
        return -1;

    if (g_NvxScanoutGpuVa != g_PrimaryDevExt.GspVramGpuVa)
        g_NvxScanoutGpuVa = 0;
    if (!g_NvxScanoutGpuVa) {
        ULONG64 queried = 0;
        if (NvxShimDispatchMiniportIoctl(IOCTL_NVX_SCANOUT_GPU_VA,
                                         NULL, 0, &queried, sizeof(queried),
                                         &bytesReturned) ||
            bytesReturned != sizeof(queried) || !queried)
            return -1;
        g_NvxScanoutGpuVa = queried;
    }
    scanoutGpuVa = g_NvxScanoutGpuVa;
    params.SrcGpuVa = scanoutGpuVa + srcOffset;
    params.DstGpuVa = scanoutGpuVa + dstOffset;
    params.BytesPerLine = (ULONG)rowBytes;
    params.SrcPitch = mode->ScreenStride;
    params.DstPitch = mode->ScreenStride;
    params.LineCount = height;
    return NvxShimDispatchMiniportIoctl(IOCTL_NVX_ACCEL_COPY,
                                        &params, sizeof(params), NULL, 0,
                                        NULL);
}

/* Verify a GDI-written pixel against the active scanout allocation. This is
 * deliberately a one-pixel readback: it checks the actual surface after the
 * CPU or GPU fill without turning ordinary GDI drawing into a bulk readback. */
static int NvxVxDReadbackScanoutPixel(uint32_t x, uint32_t y,
                                      uint32_t color) {
    NVX_SCANOUT_READBACK request;
    NVX_SCANOUT_READBACK result;
    PVIDEO_MODE_INFORMATION mode;
    uint8_t pixel[4];
    uint32_t hash = 2166136261UL;
    uint32_t bytesReturned = 0;
    int dispatchStatus;
    static uint32_t readbackLogCount;
    unsigned i;

    if (!g_pPrimaryDevExt ||
        g_PrimaryDevExt.CurrentModeIndex >= g_PrimaryDevExt.NumModes ||
        x > 0xffffU || y > 0xffffU)
        return -1;
    mode = &g_PrimaryDevExt.Modes[g_PrimaryDevExt.CurrentModeIndex];
    if (mode->BitsPerPlane * mode->NumberOfPlanes != 32U ||
        x >= mode->VisScreenWidth || y >= mode->VisScreenHeight ||
        mode->ScreenStride < mode->VisScreenWidth * 4U)
        return -1;

    pixel[0] = (uint8_t)color;
    pixel[1] = (uint8_t)(color >> 8);
    pixel[2] = (uint8_t)(color >> 16);
    pixel[3] = (uint8_t)(color >> 24);
    for (i = 0; i < sizeof(pixel); ++i) {
        hash ^= pixel[i];
        hash *= 16777619UL;
    }
    request.Offset = (uint64_t)y * mode->ScreenStride + (uint64_t)x * 4ULL;
    request.Bytes = sizeof(pixel);
    request.ExpectedHash = hash;
    request.ActualHash = 0;
    request.Reserved = 0;
    dispatchStatus = NvxShimDispatchMiniportIoctl(
        IOCTL_NVX_SCANOUT_READBACK, &request, sizeof(request),
        &result, sizeof(result), &bytesReturned);
    if (readbackLogCount < 16) {
        ++readbackLogCount;
        NvxShimLog("NVX [GDI-SCANOUT-READBACK]: x=");
        NvxShimLogHex(x);
        NvxShimLog(" y=");
        NvxShimLogHex(y);
        NvxShimLog(" expected=");
        NvxShimLogHex(hash);
        NvxShimLog(" status=");
        NvxShimLogHex((uint32_t)dispatchStatus);
        NvxShimLog(" bytes=");
        NvxShimLogHex(bytesReturned);
        if (!dispatchStatus && bytesReturned == sizeof(result)) {
            NvxShimLog(" actual=");
            NvxShimLogHex(result.ActualHash);
        }
        NvxShimLog("\n");
    }
    if (dispatchStatus || bytesReturned != sizeof(result))
        return -1;
    return result.ActualHash == hash ? 0 : -1;
}

/* Primary mode changes arrive from WINVBE's protected-mode VxD API. Keep
 * mode discovery/validation in the shared miniport state, and submit the
 * same native EVO scanout transaction used by the XP path. */
static int NvxVxDSetPrimaryNativeMode(uint32_t width, uint32_t height,
                                      uint32_t bpp) {
    PNVX_DEVICE_EXTENSION dev = &g_PrimaryDevExt;
    ULONG index, oldIndex, oldWidth, oldHeight, oldBpp, oldFreq;
    PVOID oldMapping;

    if (!g_pPrimaryDevExt) {
        NvxShimLog("NVX [MODE]: native modeset rejected: primary extension unavailable\n");
        return -1;
    }
    if (bpp != 32 || width < 640 || height < 480 || width > 4096 || height > 4096) {
        NvxShimLog("NVX [MODE]: native modeset rejected: invalid request\n");
        return -1;
    }
    if ((!g_NvxOpenRmAttached && !dev->GspInitialized) ||
        dev->NativeDisplayFaulted || !dev->MonitorCount) {
        NvxShimLog("NVX [MODE]: native modeset rejected: OpenRM/GSP display state unavailable\n");
        return -1;
    }
    for (index = 0; index < dev->NumModes; ++index) {
        if (dev->Modes[index].VisScreenWidth == width &&
            dev->Modes[index].VisScreenHeight == height &&
            dev->Modes[index].BitsPerPlane == bpp)
            break;
    }
    if (index == dev->NumModes) {
        NvxShimLog("NVX [MODE]: native modeset rejected: no exact framebuffer mode\n");
        return -1;
    }

    oldIndex = dev->CurrentModeIndex;
    oldWidth = dev->ActiveWidth;
    oldHeight = dev->ActiveHeight;
    oldBpp = dev->ActiveBpp;
    oldFreq = dev->ActiveFreq;
    oldMapping = dev->FramebufferVirtual;

    if (g_NvxOpenRmAttached) {
        uint32_t framebufferPhysical = 0;
        uint32_t scanoutCpuMapping = 0;
        if (!NvxVxDOpenRmSetPrimaryMode(dev, width, height, bpp,
                                       &framebufferPhysical) ||
            !framebufferPhysical ||
#ifdef NVX_WIN98_DIAG_FB_BAR1
            !(scanoutCpuMapping = (uint32_t)(uintptr_t)_MapPhysToLinear(
                  framebufferPhysical, 0x01000000, 0)) ||
#else
            !NvxVxDOpenRmGetPrimaryScanoutCpuMapping(dev,
                                                       &scanoutCpuMapping) ||
#endif
            !scanoutCpuMapping) {
            NvxShimLog("NVX [MODE]: OpenRM primary scanout commit failed\n");
            return -1;
        }
#ifdef NVX_WIN98_DIAG_FAIL_AFTER_MODESET
        NvxShimLog("NVX [MODE]: diag: modeset applied, reporting failure to WINVBE\n");
        return -1;
#endif
        NvxMaskGpuIntx();
        dev->ModeFramebuffer[index].LowPart = framebufferPhysical;
        dev->ModeFramebuffer[index].HighPart = 0;
        dev->FramebufferVirtual = (PVOID)(uintptr_t)scanoutCpuMapping;
        NvxShimLog("NVX [MODE]: GDI uses the OpenRM scanout CPU mapping\n");
    } else
    if (!dev->FramebufferVirtual && dev->PhysicalBar1.LowPart) {
        /* QHD 32bpp is 14.1 MiB; leave margin for the mapped LFB window. */
        dev->FramebufferVirtual = _MapPhysToLinear(
            dev->PhysicalBar1.LowPart, 0x01000000, 0);
    }
    if (!dev->FramebufferVirtual) {
        NvxShimLog("NVX [MODE]: native modeset rejected: framebuffer mapping failed\n");
        return -1;
    }

    dev->CurrentModeIndex = index;
    dev->ActiveWidth = width;
    dev->ActiveHeight = height;
    dev->ActiveBpp = bpp;
    dev->ActiveFreq = dev->Modes[index].Frequency;

    if (!g_NvxOpenRmAttached && !NvxNativeSetSecondaryScanout(dev)) {
        dev->CurrentModeIndex = oldIndex;
        dev->ActiveWidth = oldWidth;
        dev->ActiveHeight = oldHeight;
        dev->ActiveBpp = oldBpp;
        dev->ActiveFreq = oldFreq;
        dev->FramebufferVirtual = oldMapping;
        NvxShimLog("NVX [MODE]: native primary mode commit failed\n");
        return -1;
    }

    NvxShimLog("NVX [MODE]: native primary mode active ");
    NvxShimLogHex(width);
    NvxShimLog("x");
    NvxShimLogHex(height);
    NvxShimLog("x32\n");
    return 0;
}

/* Hardware pointer for the 16-bit display driver: PM API operations 10-12.
   The image is kept here so a visibility-only call can resend it. The
   miniport takes the same cursor IOCTLs as the XP display driver. */
static struct {
    uint32_t Width, Height, Visible, Reserved;
    uint32_t Pixels[64 * 64];
} g_NvxHwCursor;
static uint32_t g_NvxHwCursorValid;

static uint32_t NvxVxDCursorImage(uint32_t linear, uint32_t whPacked, uint32_t visible) {
    uint32_t w = whPacked & 0xffffU, h = whPacked >> 16, i;
    uint32_t bytes;
    if (!g_pPrimaryDevExt || !g_NvxOpenRmAttached) return 1U;
    if (linear) {
        if (!w || !h || w > 64U || h > 64U) return 1U;
        for (i = 0; i < w * h; i++)
            g_NvxHwCursor.Pixels[i] = ((const uint32_t *)(uintptr_t)linear)[i];
        g_NvxHwCursor.Width = w;
        g_NvxHwCursor.Height = h;
        g_NvxHwCursorValid = 1U;
    } else if (!g_NvxHwCursorValid) {
        return 1U;
    }
    g_NvxHwCursor.Visible = visible ? 1U : 0U;
    bytes = 16U + g_NvxHwCursor.Width * g_NvxHwCursor.Height * 4U;
    return NvxShimDispatchMiniportIoctlForProcess(0x00230880UL,
        &g_NvxHwCursor, bytes, NULL, 0, NULL, 1U) == 0 ? 0U : 1U;
}

static uint32_t NvxVxDCursorMove(int32_t x, int32_t y) {
    int32_t pos[2];
    if (!g_pPrimaryDevExt || !g_NvxOpenRmAttached) return 1U;
    pos[0] = x;
    pos[1] = y;
    return NvxShimDispatchMiniportIoctlForProcess(0x00230884UL,
        pos, sizeof(pos), NULL, 0, NULL, 1U) == 0 ? 0U : 1U;
}

static uint32_t __cdecl NvxVxDPMDispatchBody(uint32_t vmHandle, uint32_t clientRegsArg) {
    NVX_CLIENT_REGS32 *clientRegs = (NVX_CLIENT_REGS32 *)(uintptr_t)clientRegsArg;
    uint32_t result = 1U;
    (void)vmHandle;
    if (clientRegs && clientRegs->ebx == 1U) {
        result = NvxVxDSubmitSolidRect(
            clientRegs->ecx, clientRegs->edx,
            clientRegs->esi, clientRegs->edi, clientRegs->eax) == 0 ? 0U : 1U;
        clientRegs->eax = result;
    } else if (clientRegs && clientRegs->ebx == 2U) {
        NvxShimLog("NVX [PM]: SetPrimaryNativeMode\n");
        result = NvxVxDSetPrimaryNativeMode(clientRegs->ecx,
                                            clientRegs->edx,
                                            clientRegs->esi) == 0 ? 0U : 1U;
        clientRegs->eax = result;
    } else if (clientRegs && clientRegs->ebx == 3U) {
        NvxShimLog("NVX [PM]: QueryNativeMode\n");
        PNVX_DEVICE_EXTENSION dev = &g_PrimaryDevExt;
#if defined(NVX_OPENRM_FULL_RM) && !defined(NVX_WIN98_NO_ATTACH_ON_QUERY)
        (void)NvxVxDEnsureAttached();   /* display driver's first query attaches */
#endif

        if (g_pPrimaryDevExt &&
            (g_NvxOpenRmAttached || dev->GspInitialized) && dev->MonitorCount &&
            dev->MonitorTiming[0].hActive >= 640 &&
            dev->MonitorTiming[0].vActive >= 480 &&
            dev->MonitorTiming[0].hActive <= 4096 &&
            dev->MonitorTiming[0].vActive <= 4096) {
            clientRegs->eax = (dev->MonitorTiming[0].hActive << 16) |
                               (dev->MonitorTiming[0].vActive & 0xffffU);
        } else {
            clientRegs->eax = 0;
        }
        NvxShimLog("NVX [PM]: QueryNativeMode -> ");
        NvxShimLogHex(clientRegs->eax);
        NvxShimLog(" attached=");
        NvxShimLogHex((uint32_t)g_NvxOpenRmAttached);
        NvxShimLog(" monitors=");
        NvxShimLogHex(g_pPrimaryDevExt ? (uint32_t)g_PrimaryDevExt.MonitorCount : 0xFFFFFFFFU);
        NvxShimLog("\n");
    } else if (clientRegs && clientRegs->ebx == 9U) {
        /* EnumNativeMode: ecx = index; eax = (w<<16)|h, 0 past the end. */
        PNVX_DEVICE_EXTENSION dev = &g_PrimaryDevExt;
        clientRegs->eax = 0;
        if (g_pPrimaryDevExt && clientRegs->ecx < dev->NumModes &&
            dev->Modes[clientRegs->ecx].BitsPerPlane == 32)
            clientRegs->eax = (dev->Modes[clientRegs->ecx].VisScreenWidth << 16) |
                              (dev->Modes[clientRegs->ecx].VisScreenHeight & 0xffffU);
    } else if (clientRegs && clientRegs->ebx == 8U) {
        NvxShimLog("NVX [PM]: AttachAdapter\n");
        clientRegs->eax = NvxVxDEnsureAttached() ? 0U : 1U;
        result = clientRegs->eax;
    } else if (clientRegs && clientRegs->ebx == 4U) {
        result = NvxVxDSubmitCopyRect(
            clientRegs->ecx & 0xffffU, clientRegs->ecx >> 16,
            clientRegs->edx & 0xffffU, clientRegs->edx >> 16,
            clientRegs->esi & 0xffffU, clientRegs->esi >> 16) == 0 ? 0U : 1U;
        clientRegs->eax = result;
    } else if (clientRegs && clientRegs->ebx == 5U) {
        result = NvxVxDReadbackScanoutPixel(clientRegs->ecx,
                                            clientRegs->edx,
                                            clientRegs->eax) == 0 ? 0U : 1U;
        clientRegs->eax = result;
    } else if (clientRegs && clientRegs->ebx == 6U) {
        PNVX_DEVICE_EXTENSION dev = &g_PrimaryDevExt;
        if (g_pPrimaryDevExt && dev->CurrentModeIndex < dev->NumModes &&
            dev->ModeFramebuffer[dev->CurrentModeIndex].QuadPart <= 0xffffffffULL)
            clientRegs->eax = (uint32_t)dev->ModeFramebuffer[dev->CurrentModeIndex].QuadPart;
        else
            clientRegs->eax = 0;
    } else if (clientRegs && clientRegs->ebx == 7U) {
        PNVX_DEVICE_EXTENSION dev = &g_PrimaryDevExt;
        clientRegs->eax = g_pPrimaryDevExt && dev->FramebufferVirtual ?
            (uint32_t)(uintptr_t)dev->FramebufferVirtual : 0;
    } else if (clientRegs && clientRegs->ebx == 10U) {
        /* DefineCursor: ecx = linear address of w*h XRGB/ARGB pixels (0 =
           keep the stored image), edx = (h<<16)|w, esi = visible. */
        clientRegs->eax = NvxVxDCursorImage(clientRegs->ecx, clientRegs->edx,
                                            clientRegs->esi);
    } else if (clientRegs && clientRegs->ebx == 11U) {
        /* MoveCursor: ecx = x, edx = y (signed top-left of the image). */
        clientRegs->eax = NvxVxDCursorMove((int32_t)clientRegs->ecx,
                                           (int32_t)clientRegs->edx);
    } else if (clientRegs && clientRegs->ebx == 12U) {
        /* QueryHwCursor: 0 when the native adapter can take cursor IOCTLs. */
        clientRegs->eax = (g_pPrimaryDevExt && g_NvxOpenRmAttached &&
                           g_NvxMiniportStartIo) ? 0U : 1U;
    } else if (clientRegs && clientRegs->ebx == 13U) {
        /* DriverLog: ecx = linear address of text, edx = length. The 16-bit
           driver already wrote it to COM1; append it to the disk-log ring. */
        const char *t = (const char *)(uintptr_t)clientRegs->ecx;
        uint32_t n = clientRegs->edx, i;
        if (t && n && n <= 512U)
            for (i = 0; i < n && t[i]; i++) {
                if (t[i] == '\n') NvxShimLogRing('\r');
                NvxShimLogRing(t[i]);
            }
        clientRegs->eax = 0;
    } else if (clientRegs) {
        clientRegs->eax = result;
    }
    return 0;
}

void NvxVxDPMDispatch(uint32_t vmHandle, NVX_CLIENT_REGS32 *clientRegs) {
    NvxEnsureLargeStack();
    (void)_NvxCallOnLargeStack((void *)NvxVxDPMDispatchBody, vmHandle,
                               (uint32_t)(uintptr_t)clientRegs);
    NvxShimLogFlush();
}

/* Per-process DIOC handle counts: when the last handle of a process closes,
   close every 3D client it left open so exited programs do not leak kernel
   buffers (the ICD normally closes its client, but crashes/kills do not). */
static uint32_t NvxShimDiocProcessId(const DIOCParams *params) {
    return params->tagProcess ? params->tagProcess :
           (params->VMHandle ? params->VMHandle : 1);
}

#define NVX_SHIM_DIOC_PROCS 64
static struct { uint32_t pid; int32_t count; } g_diocProcs[NVX_SHIM_DIOC_PROCS];

static int32_t NvxShimDiocOpenCount(const DIOCParams *params, int32_t delta) {
    uint32_t pid = NvxShimDiocProcessId(params);
    int i, freeSlot = -1;
    for (i = 0; i < NVX_SHIM_DIOC_PROCS; i++) {
        if (g_diocProcs[i].count > 0 && g_diocProcs[i].pid == pid) {
            g_diocProcs[i].count += delta;
            if (g_diocProcs[i].count < 0) g_diocProcs[i].count = 0;
            return g_diocProcs[i].count;
        }
        if (g_diocProcs[i].count <= 0 && freeSlot < 0) freeSlot = i;
    }
    if (delta > 0 && freeSlot >= 0) {
        g_diocProcs[freeSlot].pid = pid;
        g_diocProcs[freeSlot].count = delta;
        return delta;
    }
    /* Untracked process: never trigger cleanup from a guess. */
    return delta > 0 ? delta : 1;
}

static void NvxShimCloseProcessClients(uint32_t pid) {
    int i, n;
    for (i = 0; i < 64; i++) {
        NVX_3D_CLIENT_SESSION req;
        uint64_t token = 0;
        for (n = 0; n < (int)NVX_3D_CLIENT_SESSION_SLOTS; n++) {
            if (g_PrimaryDevExt.Nvx3dClientSessions[n].ClientToken &&
                g_PrimaryDevExt.Nvx3dClientSessions[n].ProcessId == pid &&
                !g_PrimaryDevExt.Nvx3dClientSessions[n].Closing) {
                token = g_PrimaryDevExt.Nvx3dClientSessions[n].ClientToken;
                break;
            }
        }
        if (!token) return;
        VideoPortZeroMemory(&req, sizeof(req));
        req.Size = sizeof(req);
        req.Version = NVX_3D_ABI_VERSION;
        req.Operation = NVX_3D_CLIENT_CLOSE;
        req.ClientToken = token;
        NvxShimLog("NVX [DIOC-CLEANUP]: closing leaked client pid=");
        NvxShimLogHex(pid);
        NvxShimLog("\n");
        NvxShimDispatchMiniportIoctlForProcess(IOCTL_NVX_3D_CLIENT_CLOSE, &req,
            sizeof(req), NULL, 0, NULL, pid);
    }
}

static uint32_t __cdecl NvxVxDDeviceIoControlBody(uint32_t paramsArg, uint32_t unused2) {
    DIOCParams *params = (DIOCParams *)(uintptr_t)paramsArg;
    (void)unused2;
    static uint32_t g_diocOpenTraceCount;
    if (!params) return -1;
    /* CreateFile probes DIOC_OPEN/DIOC_GETVERSION synchronously. Some Win9x
       builds populate the overlapped slot even for that handshake; do not
       reject the VxD open before we can acknowledge the required probe. */
    if ((params->dwIoControlCode == 0 ||
         params->dwIoControlCode == 0xFFFFFFFFUL) &&
        g_diocOpenTraceCount < 400) {
        ++g_diocOpenTraceCount;
        NvxShimLog("NVX [DIOC]: open/close code=");
        NvxShimLogHex(params->dwIoControlCode);
        NvxShimLog(" overlapped=");
        NvxShimLogHex((uint32_t)(uintptr_t)params->lpoOverlapped);
        NvxShimLog(" input=");
        NvxShimLogHex(params->cbInBuffer);
        NvxShimLog(" output=");
        NvxShimLogHex(params->cbOutBuffer);
        NvxShimLog(" pid=");
        NvxShimLogHex(NvxShimDiocProcessId(params));
        NvxShimLog("\n");
    }
    if (params->lpoOverlapped && params->dwIoControlCode != 0 &&
        params->dwIoControlCode != 0xFFFFFFFFUL) {
        static uint32_t ovLogs;
        if (ovLogs++ < 20U) {
            NvxShimLog("NVX [DIOC]: overlapped reject code=");
            NvxShimLogHex(params->dwIoControlCode);
            NvxShimLog(" ov=");
            NvxShimLogHex((uint32_t)(uintptr_t)params->lpoOverlapped);
            NvxShimLog("\n");
        }
        return -1;
    }
    switch (params->dwIoControlCode) {
        case 0: /* DIOC_OPEN */
            NvxShimDiocOpenCount(params, 1);
            return 0;
        case -1: /* DIOC_CLOSEHANDLE */
            if (NvxShimDiocOpenCount(params, -1) == 0)
                NvxShimCloseProcessClients(NvxShimDiocProcessId(params));
            return 0;

        case IOCTL_NVX_GET_HEAD0_INFO: {
            if (params->lpvOutBuffer && params->cbOutBuffer >= sizeof(NVX_HEAD_INFO)) {
                NVX_HEAD_INFO *info = (NVX_HEAD_INFO *)params->lpvOutBuffer;
                info->PhysLfb = g_PrimaryDevExt.PhysicalBar1.LowPart;
                info->Width = g_PrimaryDevExt.ActiveWidth ? g_PrimaryDevExt.ActiveWidth : 1920;
                info->Height = g_PrimaryDevExt.ActiveHeight ? g_PrimaryDevExt.ActiveHeight : 1080;
                info->Pitch = info->Width * 4;
                info->Bpp = 32;
                if (params->lpcbBytesReturned) *params->lpcbBytesReturned = sizeof(NVX_HEAD_INFO);
                return 0;
            }
            return -1;
        }

        case IOCTL_NVX_GET_HEAD1_INFO: {
#if NVX_WIN98_SINGLE_MONITOR
            return -1;
#else
            if (params->lpvOutBuffer && params->cbOutBuffer >= sizeof(NVX_HEAD_INFO)) {
                NVX_HEAD_INFO *info = (NVX_HEAD_INFO *)params->lpvOutBuffer;
                info->PhysLfb = g_SecondaryDevExt.PhysicalBar1.LowPart;
                info->Width = g_SecondaryDevExt.ActiveWidth ? g_SecondaryDevExt.ActiveWidth : 2560;
                info->Height = g_SecondaryDevExt.ActiveHeight ? g_SecondaryDevExt.ActiveHeight : 1440;
                info->Pitch = info->Width * 4;
                info->Bpp = 32;
                if (params->lpcbBytesReturned) *params->lpcbBytesReturned = sizeof(NVX_HEAD_INFO);
                return 0;
            }
            return -1;
#endif
        }

        case IOCTL_NVX_GPU_COPY:
        case IOCTL_NVX_INIT_GSP:
            if (g_NvxOpenRmAttached)
                return 0;
            (void)NvxVxDEnsureAttached();
            return g_NvxOpenRmAttached ? 0 : -1;

        case IOCTL_NVX_TRAIN_DP:
#if NVX_WIN98_SINGLE_MONITOR
            return -1;
#else
            if (g_PrimaryDevExt.GspInitialized && g_PrimaryDevExt.SecondaryDpTrainReady) {
                NvxShimLog("NVX [DP]: Secondary DP link training requested via IOCTL.\n");
                NvxGspTrainSecondaryDpLink(&g_PrimaryDevExt);
                return 0;
            }
            return -1;
#endif

        case IOCTL_NVX_SET_SECONDARY_SCANOUT:
#if NVX_WIN98_SINGLE_MONITOR
            return -1;
#else
            NvxShimLog("NVX [IOCTL]: Triggering dual hardware scanout...\n");
            if (!g_PrimaryDevExt.FramebufferVirtual && g_PrimaryDevExt.PhysicalBar1.LowPart) {
                g_PrimaryDevExt.FramebufferVirtual = _MapPhysToLinear(g_PrimaryDevExt.PhysicalBar1.LowPart, 0x01000000, 0);
            }
            BOOLEAN scanOk = NvxNativeSetSecondaryScanout(&g_PrimaryDevExt);
            NvxShimLog("NVX [IOCTL]: NvxNativeSetSecondaryScanout returned: ");
            NvxShimLogHex(scanOk);
            NvxShimLog("\n");
            return scanOk ? 0 : -1;
#endif

        default:
            /* Windows 9x's VxD DIOC is the transport for the shared miniport
               ABI. Keep the existing narrow 2D route and add bounded 3D
               packets for a future user-mode Nine winsys adapter. */
            if (params->dwIoControlCode >= IOCTL_NVX_ACCEL_COPY &&
                params->dwIoControlCode <= IOCTL_NVX_ACCEL_FILL_RECT &&
                (params->dwIoControlCode & 3U) == 0U) {
                ULONG processId = params->tagProcess ? params->tagProcess :
                                  (params->VMHandle ? params->VMHandle : 1U);
                return NvxShimDispatchMiniportIoctlForProcess(
                    params->dwIoControlCode,
                    params->lpvInBuffer, params->cbInBuffer,
                    params->lpvOutBuffer, params->cbOutBuffer,
                    params->lpcbBytesReturned, processId);
            }
            if (NvxVxDValidate3dDio(params->dwIoControlCode,
                                    params->cbInBuffer,
                                    params->cbOutBuffer)) {
                ULONG processId = params->tagProcess ? params->tagProcess :
                                  (params->VMHandle ? params->VMHandle : 1U);
                return NvxShimDispatchMiniportIoctlForProcess(
                    params->dwIoControlCode,
                    params->lpvInBuffer, params->cbInBuffer,
                    params->lpvOutBuffer, params->cbOutBuffer,
                    params->lpcbBytesReturned, processId);
            }
            {
                static uint32_t rejects;
                if (rejects++ < 12) {
                    NvxShimLog("NVX [DIOC]: rejected code=");
                    NvxShimLogHex(params->dwIoControlCode);
                    NvxShimLog(" in=");
                    NvxShimLogHex(params->cbInBuffer);
                    NvxShimLog(" out=");
                    NvxShimLogHex(params->cbOutBuffer);
                    NvxShimLog("\n");
                }
            }
            return -1;
    }
}

int NvxVxDDeviceIoControl(DIOCParams *params) {
    if (!params)
        return -1;
    /* DIOC_OPEN / DIOC_CLOSEHANDLE are fast VMM probes that need no 64KB stack. */
    if (params->dwIoControlCode == 0) {
        return (int)NvxVxDDeviceIoControlBody((uint32_t)(uintptr_t)params, 0);
    }
    NvxEnsureLargeStack();
    {
        int rc = (int)_NvxCallOnLargeStack((void *)NvxVxDDeviceIoControlBody,
                                           (uint32_t)(uintptr_t)params, 0);
        if (rc != 0 && params->dwIoControlCode != 0x00230984UL) {
            static uint32_t rcLogs;
            if (rcLogs++ < 30U) {
                NvxShimLog("NVX [DIOC-RC]: code=");
                NvxShimLogHex(params->dwIoControlCode);
                NvxShimLog(" rc=");
                NvxShimLogHex((uint32_t)rc);
                NvxShimLog("\n");
            }
        }
        NvxShimLogFlush();
        return rc;
    }
}
