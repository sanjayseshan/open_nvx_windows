/*
 * NVIDIA XDDM Video Miniport Driver
 * Target: Windows XP Professional x64 Edition / Server 2003 x64 (NT 5.2)
 *
 * Driver Version: NVX_VERSION_STRING
 */

#include "miniport.h"
/* Let the GDI DDI use CE fills/copies on OpenRM (uploads stay CPU copies).
   On only for Win98 (see below); XP/NT stay on CPU uploads until validated. */
#if !NVX_GDI_CE_ACCEL
#undef NVX_GDI_CE_ACCEL
#ifdef NVX_OPENRM_OS_WIN98
/* Win98: validated on hardware (multi-line CE fill lands in scanout). */
#define NVX_GDI_CE_ACCEL 1
#else
/* XP/NT: off by default. CE works (the earlier fence timeouts were a CE channel
   fault from filling the unmapped secondary scanout VA, now mapped in
   nvx_openrm_alloc_scanout), but with the shadow-bitmap DDI each synchronous CE
   job is slower than the CPU shadow update (XP x64 drag 3.8 vs 1.0 ms/op).
   Enable once the VRAM-authoritative surface path (Phase 2) lands. */
#define NVX_GDI_CE_ACCEL 0
#endif
#endif
#include "nvx_gsp.h"
#include "../src_disp/xddm_d3d9/nvx_xpdm_d3d9_broker.h"
#include "nvx_openrm_shim.h"
#include "openrm_xp/nvport/nvport.h"
#include "nvx_mdl.h"
#include "nvx_vbe.h"
#include "nvx_vbios.h"
#include "../build/nvx_version.h"

#ifndef NVX_TRACE_FUNCTIONS
#define NVX_TRACE_FUNCTIONS 0
#endif

#include <nvos.h>
#include <class/cl003e.h>
#include <class/cl0070.h>
#include <class/cl0040.h>
#include <class/cl50a0.h>
#include <ctrl/ctrl0080/ctrl0080gpu.h>
#include <ctrl/ctrl2080/ctrl2080gpu.h>
#include <ctrl/ctrl2080/ctrl2080fifo.h>
#include <g_heap_nvoc.h>
#include <kernel/rmapi/exports.h>

#define NV_VENDOR_ID 0x10DE
#define NVX_3D_INTERNAL_CHANNEL_ALLOCATION_TOKEN UINT64_C(0x47524348414e0000)
#ifndef NVX_NVC0_PERF_SAMPLE_INTERVAL
#define NVX_NVC0_PERF_SAMPLE_INTERVAL 16384U
#endif

/* Compare the video-port callback's process context with the user-mode NVX
 * client token during XP channel bring-up diagnostics. */
extern HANDLE NTAPI PsGetCurrentProcessId(VOID);
extern ULONG NTAPI RtlRandomEx(PULONG Seed);

static __inline ULONG64 Nvx3dReadTsc(VOID)
{
    ULONG low,high;
    __asm__ __volatile__("rdtsc" : "=a"(low), "=d"(high));
    return ((ULONG64)high<<32)|low;
}

/* NT kernel file APIs used by the optional boot diagnostic log. */
typedef struct _NVX_OBJECT_ATTRIBUTES {
    ULONG Length;
    HANDLE RootDirectory;
    struct _NVX_UNICODE_STRING *ObjectName;
    ULONG Attributes;
    PVOID SecurityDescriptor;
    PVOID SecurityQualityOfService;
} NVX_OBJECT_ATTRIBUTES, *PNVX_OBJECT_ATTRIBUTES;

typedef struct _NVX_UNICODE_STRING {
    USHORT Length;
    USHORT MaximumLength;
    PWSTR Buffer;
} NVX_UNICODE_STRING;

typedef struct _NVX_IO_STATUS_BLOCK {
    union { LONG Status; PVOID Pointer; } u;
    ULONG_PTR Information;
} NVX_IO_STATUS_BLOCK, *PNVX_IO_STATUS_BLOCK;

extern LONG NTAPI ZwCreateFile(PHANDLE, ACCESS_MASK, PNVX_OBJECT_ATTRIBUTES,
    PNVX_IO_STATUS_BLOCK, PLARGE_INTEGER, ULONG, ULONG, ULONG, ULONG, PVOID, ULONG);
extern LONG NTAPI ZwWriteFile(HANDLE, HANDLE, PVOID, PVOID, PNVX_IO_STATUS_BLOCK,
    PVOID, ULONG, PLARGE_INTEGER, PULONG);
extern LONG NTAPI ZwClose(HANDLE);
extern LONG NTAPI KeDelayExecutionThread(ULONG, BOOLEAN, PLARGE_INTEGER);
extern PVOID NTAPI MmGetSystemRoutineAddress(NVX_UNICODE_STRING *);
extern LONG NTAPI PsCreateSystemThread(PHANDLE, ACCESS_MASK,
    PNVX_OBJECT_ATTRIBUTES, HANDLE, PVOID, VOID (NTAPI *)(PVOID), PVOID);
extern VOID NTAPI PsTerminateSystemThread(LONG);
/* Always ask the HAL. On x86 APIC/ACPI multiprocessor HALs the IRQL lives in
 * the local APIC TPR and KPCR.Irql (fs:0x24) is not maintained, so reading the
 * PCR reported PASSIVE inside the RM ISR DPC; NvxLogFlush then called
 * ZwWriteFile at DISPATCH_LEVEL (bugcheck 0xA in IopUpdateWriteOperationCount). */
extern UCHAR NTAPI KeGetCurrentIrql(VOID);

#if defined(__i386__)
/* Run fn on a large stack that the kernel knows about. Exception dispatch only
 * walks frames inside the thread's recorded stack limits, so on a hand-switched
 * pool stack any raised status (even one the file system means to catch) is an
 * unhandled-exception bugcheck. Returns 0 if fn was not run: XP and older have
 * no KeExpandKernelStackAndCallout and keep the manual switch. */
typedef LONG (NTAPI *NVX_PFN_EXPAND_KERNEL_STACK_I386)(
    VOID (NTAPI *)(PVOID), PVOID, SIZE_T);

int nvx_i386_call_expanded(VOID (NTAPI *fn)(PVOID), PVOID ctx)
{
#if !defined(NVX_NT31) && !defined(__VXDKERNEL__) && !defined(NVX_OPENRM_OS_WIN98)
    static WCHAR expandNameBuffer[] = L"KeExpandKernelStackAndCallout";
    NVX_UNICODE_STRING expandName;
    NVX_PFN_EXPAND_KERNEL_STACK_I386 expand;

    if (KeGetCurrentIrql() > 1 /* APC_LEVEL */)
        return 0;
    expandName.Length = (USHORT)(sizeof(expandNameBuffer) - sizeof(WCHAR));
    expandName.MaximumLength = sizeof(expandNameBuffer);
    expandName.Buffer = expandNameBuffer;
    expand = (NVX_PFN_EXPAND_KERNEL_STACK_I386)
        MmGetSystemRoutineAddress(&expandName);
    return expand && expand(fn, ctx, 0xC000) >= 0;
#else
    (void)fn; (void)ctx;
    return 0;
#endif
}
#endif

#ifndef __VXDKERNEL__
#if NVX_TRACE_FUNCTIONS
#define NVX_LOG_RING_BYTES 2097152UL
#else
#define NVX_LOG_RING_BYTES 1048576UL
#endif
#define NVX_LOG_FLUSH_CHUNK 1024UL
#define NVX_LOG_PASSIVE_LEVEL 0
static HANDLE g_LogFile;
static UCHAR g_LogRing[NVX_LOG_RING_BYTES];
static volatile ULONG64 g_LogWriteSequence;
static ULONG64 g_LogReadSequence;
static ULONG g_LogOpenRetry;
static BOOLEAN g_LogMarkerWritten;
static volatile LONG g_LogFlushBusy;
static volatile LONG g_LogDeferFlush;
static VOID NvxLogAppend(const CHAR *text, ULONG length);

#if NVX_TRACE_FUNCTIONS
#define NVX_FUNCTION_TRACE_SLOTS 16384UL
typedef struct _NVX_FUNCTION_TRACE_RECORD {
    volatile ULONG Commit;
    ULONG_PTR Function;
    ULONG_PTR Caller;
    ULONG Event;
} NVX_FUNCTION_TRACE_RECORD;
static NVX_FUNCTION_TRACE_RECORD g_NvxFunctionTrace[NVX_FUNCTION_TRACE_SLOTS];
static volatile ULONG g_NvxFunctionTraceSequence;
static volatile ULONG g_NvxFunctionTraceDrained;
static volatile LONG g_NvxFunctionTraceDrainBusy;

static __attribute__((no_instrument_function)) VOID
NvxTraceAppendHex(CHAR *line, ULONG *offset, ULONG_PTR value)
{
    static const CHAR digits[] = "0123456789ABCDEF";
    ULONG i;
    line[(*offset)++] = '0';
    line[(*offset)++] = 'x';
    for (i = 0; i < sizeof(ULONG_PTR) * 2U; ++i) {
        ULONG shift = (ULONG)((sizeof(ULONG_PTR) * 2U - i - 1U) * 4U);
        line[(*offset)++] = digits[(value >> shift) & 0xFU];
    }
}

static __attribute__((no_instrument_function)) VOID
NvxTraceAppendU32(CHAR *line, ULONG *offset, ULONG value)
{
    static const CHAR digits[] = "0123456789ABCDEF";
    LONG i;
    for (i = 7; i >= 0; --i)
        line[(*offset)++] = digits[(value >> ((ULONG)i * 4U)) & 0xFU];
}

static __attribute__((no_instrument_function)) VOID
NvxRecordFunctionTrace(VOID *function, VOID *caller, ULONG event)
{
    ULONG sequence = __sync_fetch_and_add(&g_NvxFunctionTraceSequence, 1U);
    NVX_FUNCTION_TRACE_RECORD *record =
        &g_NvxFunctionTrace[sequence % NVX_FUNCTION_TRACE_SLOTS];
    record->Function = (ULONG_PTR)function;
    record->Caller = (ULONG_PTR)caller;
    record->Event = event;
    __sync_synchronize();
    record->Commit = sequence + 1U;
}

void __attribute__((no_instrument_function))
__cyg_profile_func_enter(VOID *function, VOID *caller)
{
    NvxRecordFunctionTrace(function, caller, 1U);
}

void __attribute__((no_instrument_function))
__cyg_profile_func_exit(VOID *function, VOID *caller)
{
    NvxRecordFunctionTrace(function, caller, 2U);
}

static __attribute__((no_instrument_function)) VOID
NvxDumpFunctionTrace(VOID)
{
    static const CHAR header[] =
        "\r\nNVX [FUNC-TRACE]: recent instrumented function calls; E=enter X=return; resolve addresses with matching map.\r\n";
    static const CHAR lost[] =
        "NVX [FUNC-TRACE]: record overwritten before drain seq=";
    static const CHAR footer[] = "NVX [FUNC-TRACE]: end\r\n";
    ULONG end = __sync_fetch_and_add(&g_NvxFunctionTraceSequence, 0U);
    ULONG first;
    ULONG sequence;
    CHAR line[128];
    ULONG offset;
    extern UCHAR __ImageBase;

    if (__sync_lock_test_and_set(&g_NvxFunctionTraceDrainBusy, 1))
        return;
    first = g_NvxFunctionTraceDrained;
    if (end - first > NVX_FUNCTION_TRACE_SLOTS)
        first = end - NVX_FUNCTION_TRACE_SLOTS;

    NvxLogAppend(header, (ULONG)sizeof(header) - 1U);
    offset = 0;
    {
        static const CHAR baseLabel[] =
            "NVX [FUNC-TRACE]: runtime image base=";
        ULONG i;
        for (i = 0; i < sizeof(baseLabel) - 1U; ++i)
            line[offset++] = baseLabel[i];
    }
    NvxTraceAppendHex(line, &offset, (ULONG_PTR)&__ImageBase);
    {
        static const CHAR mapNote[] =
            " map-link-base=0x00010000\r\n";
        ULONG i;
        for (i = 0; i < sizeof(mapNote) - 1U; ++i)
            line[offset++] = mapNote[i];
    }
    NvxLogAppend(line, offset);
    for (sequence = first; sequence < end; ++sequence) {
        NVX_FUNCTION_TRACE_RECORD *record =
            &g_NvxFunctionTrace[sequence % NVX_FUNCTION_TRACE_SLOTS];
        if (record->Commit != sequence + 1U) {
            offset = 0;
            while (lost[offset]) { line[offset] = lost[offset]; ++offset; }
            NvxTraceAppendU32(line, &offset, sequence);
            line[offset++] = '\r'; line[offset++] = '\n';
            NvxLogAppend(line, offset);
            continue;
        }
        offset = 0;
        line[offset++] = 'N'; line[offset++] = 'V'; line[offset++] = 'X';
        line[offset++] = ' '; line[offset++] = '[';
        line[offset++] = 'F'; line[offset++] = 'U'; line[offset++] = 'N';
        line[offset++] = 'C'; line[offset++] = ']'; line[offset++] = ' ';
        NvxTraceAppendU32(line, &offset, sequence);
        line[offset++] = ' ';
        line[offset++] = record->Event == 1U ? 'E' : 'X';
        line[offset++] = ' ';
        NvxTraceAppendHex(line, &offset, record->Function);
        line[offset++] = ' ';
        NvxTraceAppendHex(line, &offset, record->Caller);
        line[offset++] = '\r'; line[offset++] = '\n';
        NvxLogAppend(line, offset);
    }
    NvxLogAppend(footer, (ULONG)sizeof(footer) - 1U);
    g_NvxFunctionTraceDrained = end;
    __sync_lock_release(&g_NvxFunctionTraceDrainBusy);
}
#endif

static VOID __attribute__((no_instrument_function))
NvxLogAppend(const CHAR *text, ULONG length)
{
    ULONG i;
    for (i = 0; i < length; ++i) {
        ULONG64 sequence=__sync_fetch_and_add(&g_LogWriteSequence,1);
        g_LogRing[sequence % NVX_LOG_RING_BYTES]=(UCHAR)text[i];
    }
}

/* File I/O is only attempted from PASSIVE_LEVEL. LogStr itself is also used
 * by callbacks that may run at elevated IRQL, so every message first enters
 * the resident ring and disk flushing is opportunistic. */
static VOID NvxLogFlush(VOID)
{
    static WCHAR pathBuffer[] = L"\\SystemRoot\\nvxmp.log";
    static const CHAR marker[] = "\r\n===== NVX diagnostic run =====\r\n";
    static const CHAR overflowPrefix[] = "NVX [LOG]: ring overflow; dropped bytes=";
    NVX_UNICODE_STRING path;
    NVX_OBJECT_ATTRIBUTES attributes;
    NVX_IO_STATUS_BLOCK io;
    LARGE_INTEGER append;
    CHAR chunk[NVX_LOG_FLUSH_CHUNK];
    ULONG count, dropped, i;
    ULONG64 end;
    LONG status;

    if (g_LogDeferFlush || KeGetCurrentIrql() != NVX_LOG_PASSIVE_LEVEL ||
        __sync_lock_test_and_set(&g_LogFlushBusy, 1))
        return;

#if defined(__i386__) && !defined(NVX_OPENRM_OS_WIN98)
    {
        /* No file I/O on a hand-switched stack (see nvx_i386_call_expanded):
         * the text stays in the ring until the next flush. */
        ULONG sp, top, limit;
        __asm__ __volatile__("movl %%esp, %0" : "=r"(sp));
        __asm__ __volatile__("movl %%fs:4, %0" : "=r"(top));
        __asm__ __volatile__("movl %%fs:8, %0" : "=r"(limit));
        if (sp < limit || sp >= top) {
            __sync_lock_release(&g_LogFlushBusy);
            return;
        }
    }
#endif

    if (!g_LogFile) {
        if (g_LogOpenRetry) {
            --g_LogOpenRetry;
            __sync_lock_release(&g_LogFlushBusy);
            return;
        }
        path.Buffer = pathBuffer;
        path.Length = (USHORT)(sizeof(pathBuffer) - sizeof(WCHAR));
        path.MaximumLength = sizeof(pathBuffer);
        attributes.Length = sizeof(attributes);
        attributes.RootDirectory = NULL;
        attributes.ObjectName = &path;
        /* PnP can start us in the installing application's process, whereas
         * later callbacks run in System or another process. The persistent
         * handle must belong to the kernel handle table. */
        attributes.Attributes = 0x240; /* OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE */
        attributes.SecurityDescriptor = NULL;
        attributes.SecurityQualityOfService = NULL;
        status = ZwCreateFile(&g_LogFile, 0x00100004, &attributes, &io, NULL,
            0x80, 0x00000007, 0x00000003, 0x00000020, NULL, 0);
        if (status < 0) {
            g_LogFile = NULL;
            g_LogOpenRetry = 31; /* retry after 32 safe flush opportunities */
            __sync_lock_release(&g_LogFlushBusy);
            return;
        }
    }

    append.QuadPart = -1;
    if (!g_LogMarkerWritten) {
        status = ZwWriteFile(g_LogFile, NULL, NULL, NULL, &io, (PVOID)marker,
            sizeof(marker) - 1, &append, NULL);
        if (status < 0) {
            __sync_lock_release(&g_LogFlushBusy);
            return;
        }
        g_LogMarkerWritten = TRUE;
    }

    end=__sync_fetch_and_add(&g_LogWriteSequence,0);
    dropped=0;
    if (end-g_LogReadSequence > NVX_LOG_RING_BYTES) {
        dropped=(ULONG)((end-g_LogReadSequence)-NVX_LOG_RING_BYTES);
        g_LogReadSequence=end-NVX_LOG_RING_BYTES;
    }
    if (dropped) {
        CHAR line[sizeof(overflowPrefix) + 20];
        ULONG at = sizeof(overflowPrefix) - 1;
        for (i = 0; i < at; ++i) line[i] = overflowPrefix[i];
        line[at++] = '0'; line[at++] = 'x';
        for (i = 0; i < 16; ++i) {
            ULONG shift = (15 - i) * 4;
            ULONG nibble = (dropped >> shift) & 0xFUL;
            line[at++] = (CHAR)(nibble < 10 ? '0' + nibble : 'A' + nibble - 10);
        }
        line[at++] = '\r'; line[at++] = '\n';
        status = ZwWriteFile(g_LogFile, NULL, NULL, NULL, &io, line, at,
            &append, NULL);
        if (status < 0) {
            __sync_lock_release(&g_LogFlushBusy);
            return;
        }
    }

    for (;;) {
        end=__sync_fetch_and_add(&g_LogWriteSequence,0);
        count=(ULONG)(end-g_LogReadSequence);
        if (count > sizeof(chunk)) count = sizeof(chunk);
        for (i = 0; i < count; ++i)
            chunk[i] = (CHAR)g_LogRing[(g_LogReadSequence + i) % NVX_LOG_RING_BYTES];
        if (!count) break;

        status = ZwWriteFile(g_LogFile, NULL, NULL, NULL, &io, chunk, count,
            &append, NULL);
        if (status < 0 || io.Information != count) break;

        g_LogReadSequence+=count;
    }
    __sync_lock_release(&g_LogFlushBusy);
}
#else
static VOID NvxLogAppend(const CHAR *text, ULONG length) { (void)text; (void)length; }
static VOID NvxLogFlush(VOID) {}
#endif

/* COM1 Direct Serial Logging (I/O Port 0x3F8) for QEMU VM */
static inline unsigned char inb(unsigned short port) {
    unsigned char val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void outb(unsigned short port, unsigned char val) {
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}

/* A missing or stalled bare-metal UART must not consume the RM timeout on
 * every character. Keep the file/debugger sinks independent of COM1. */
static volatile LONG g_LogSerialUnavailable;
static volatile LONG g_LogSerialInitialized;

static VOID NvxLogSerialInitialize(VOID) {
    if (__sync_lock_test_and_set(&g_LogSerialInitialized, 1))
        return;
    /* QEMU's file-backed COM1 exposes a UART, but NT 3.1 does not guarantee
     * that firmware left it configured. Set 9600 8N1 and enable the TX path
     * before the first DriverEntry log line. */
    outb(0x3F9, 0x00); /* disable UART interrupts */
    outb(0x3FB, 0x80); /* divisor latch access */
    outb(0x3F8, 0x01); /* 115200 baud */
    outb(0x3F9, 0x00);
    outb(0x3FB, 0x03); /* 8 data bits, no parity, one stop bit */
    outb(0x3FA, 0xC7); /* enable and clear FIFOs */
    outb(0x3FC, 0x0B); /* DTR, RTS, and OUT2 */
}

static BOOLEAN NvxLogSerialByte(unsigned char value) {
    ULONG poll;
    if (g_LogSerialUnavailable)
        return FALSE;
    for (poll = 0; poll < 4096; ++poll) {
        unsigned char status = inb(0x3FD);
        if (status == 0xff) {
            /* floating bus: no UART at all */
            g_LogSerialUnavailable = 1;
            return FALSE;
        }
        if (status & 0x20) {
            outb(0x3F8, value);
            return TRUE;
        }
    }
    /* A busy UART (heavy RM init output) must only cost this byte: latching
       here silently dropped every later log line, including the video
       IOCTL trace. */
    return FALSE;
}

static void NvxLogSerial(const char *s, ULONG length) {
    ULONG i;
    for (i = 0; i < length; ++i) {
        if (s[i] == '\n' && !NvxLogSerialByte('\r'))
            return;
        if (!NvxLogSerialByte((unsigned char)s[i]))
            return;
    }
}

/* OpenRM lock-release diagnostics can run with interrupts disabled. Keep this
 * serial-only entrypoint free of the normal log ring and file flush path. */
void NvxOpenRmTrace(const char *s) {
    if (s)
        NvxLogSerial(s, (ULONG)__builtin_strlen(s));
}

void LogStr(const char *s) {
    ULONG length = (ULONG)__builtin_strlen(s);
    NvxLogSerial(s, length);
    NvxLogAppend(s, length);
#ifdef __VXDKERNEL__
    {
        /* Weak: also linked into the nvxrm.dll PE module, which has no ring. */
        extern void NvxShimLogRingOnly(const char *) __attribute__((weak));
        if (NvxShimLogRingOnly)
            NvxShimLogRingOnly(s);
    }
#endif
    /* VideoPortDebugPrint remains available for debugger capture. */
    VideoPortDebugPrint(Info, "%s", s);
    if (length && s[length - 1] == '\n') NvxLogFlush();
}

#if defined(NVX_NT31)
VOID NTAPI NvxNt31DebugPrint(VIDEO_DEBUG_LEVEL level,
                             PCSTR format, ...)
{
    (void)level;
    (void)format;
    /* LogStr's COM1 path is available on NT 3.1; VideoPort debug output is not. */
}
#endif

void LogHex(unsigned long long val) {
    char buf[19];
    int i;
    buf[0] = '0';
    buf[1] = 'x';
    for (i = 15; i >= 0; i--) {
        int nibble = val & 0xF;
        buf[2 + i] = (nibble < 10) ? ('0' + nibble) : ('A' + nibble - 10);
        val >>= 4;
    }
    buf[18] = '\0';
    LogStr(buf);
}


static VOID NTAPI NvxHwVidDpcRoutine(PVOID HwDeviceExtension, PVOID Context)
{
    (void)Context;
    nvx_openrm_isr_dpc((PNVX_DEVICE_EXTENSION)HwDeviceExtension);
}

#if defined(NVX_NT31) && !defined(_WIN64)
/* NT 3.1 VideoPort has no PCI bus-data helpers. Use PCI config mechanism #1
 * to identify the adapter, then claim legacy VGA ranges through VideoPort. */
static ULONG g_NvxNt31PciConfigLock;

static ULONG NvxNt31PciRead32(ULONG bus, ULONG slot, ULONG reg)
{
    ULONG device = slot & 0x1F;
    ULONG function = (slot >> 5) & 7;
    ULONG address = 0x80000000UL | ((bus & 0xFF) << 16) |
                    ((device & 0x1F) << 11) | (function << 8) | (reg & 0xFC);
    ULONG value, previousAddress;
    UCHAR oldIrql;
    extern VOID NTAPI KeAcquireSpinLock(PULONG, PUCHAR);
    extern VOID NTAPI KeReleaseSpinLock(PULONG, UCHAR);
    KeAcquireSpinLock(&g_NvxNt31PciConfigLock, &oldIrql);
    __asm__ __volatile__("inl %%dx, %0" : "=a"(previousAddress) : "d"(0xCF8));
    __asm__ __volatile__("outl %0, %%dx" : : "a"(address), "d"(0xCF8));
    __asm__ __volatile__("inl %%dx, %0" : "=a"(value) : "d"(0xCFC));
    __asm__ __volatile__("outl %0, %%dx" : : "a"(previousAddress), "d"(0xCF8));
    KeReleaseSpinLock(&g_NvxNt31PciConfigLock, oldIrql);
    return value;
}

/* NT 3.1 x86 has no KeGetCurrentIrql/VideoPortGetCurrentIrql export.
 * Its x86 PCR keeps the current IRQL at offset 0x24 (the later XP path does
 * not use this because HALs with APIC/ACPI need KeGetCurrentIrql). */
UCHAR NTAPI NvxNt31GetCurrentIrql(VOID)
{
    UCHAR irql;
    __asm__ __volatile__("movb %%fs:0x24, %0" : "=q"(irql));
    return irql;
}

VOID NTAPI NvxNt31FlushWriteBuffer(VOID)
{
    /* Turing-capable x86 hosts support SFENCE; drain write-combined stores. */
    __asm__ __volatile__("sfence" : : : "memory");
}

ULONG NvxNt31ReadPciConfig(ULONG bus, ULONG slot, PVOID buffer,
                           ULONG offset, ULONG length)
{
    ULONG done;
    UCHAR *bytes = (UCHAR *)buffer;
    if (!buffer || offset > 256 || length > 256 - offset)
        return 0;
    for (done = 0; done < length; ++done) {
        ULONG reg = offset + done;
        ULONG value = NvxNt31PciRead32(bus, slot, reg);
        bytes[done] = (UCHAR)(value >> ((reg & 3) * 8));
    }
    return length;
}

ULONG NvxNt31WritePciConfig(ULONG bus, ULONG slot, PVOID buffer,
                            ULONG offset, ULONG length)
{
    ULONG done, previousAddress;
    const UCHAR *bytes = (const UCHAR *)buffer;
    UCHAR oldIrql;
    extern VOID NTAPI KeAcquireSpinLock(PULONG, PUCHAR);
    extern VOID NTAPI KeReleaseSpinLock(PULONG, UCHAR);
    if (!buffer || offset > 256 || length > 256 - offset ||
        (offset < 0x28 && offset + length > 0x10))
        return 0;
    KeAcquireSpinLock(&g_NvxNt31PciConfigLock, &oldIrql);
    __asm__ __volatile__("inl %%dx, %0" : "=a"(previousAddress) : "d"(0xCF8));
    for (done = 0; done < length; ++done) {
        ULONG reg = offset + done;
        ULONG address = 0x80000000UL | ((bus & 0xFF) << 16) |
                        ((slot & 0x1F) << 11) |
                        (((slot >> 5) & 7) << 8) | (reg & 0xFC);
        __asm__ __volatile__("outl %0, %%dx" : : "a"(address), "d"(0xCF8));
        __asm__ __volatile__("outb %0, %%dx" : : "a"(bytes[done]),
                             "d"(0xCFC + (reg & 3)));
    }
    __asm__ __volatile__("outl %0, %%dx" : : "a"(previousAddress), "d"(0xCF8));
    KeReleaseSpinLock(&g_NvxNt31PciConfigLock, oldIrql);
    return length;
}

#ifndef NVX_NT31_BAR1_LENGTH
/* The current VFIO platform presents the RTX 3070's BAR1 as 256 MiB. */
#define NVX_NT31_BAR1_LENGTH 0x10000000UL
#endif

static BOOLEAN NvxNt31AttachOpenRm(PNVX_DEVICE_EXTENSION devExt)
{
    ULONG bar0[2] = {0, 0}, bar3[2] = {0, 0};
    USHORT command = 0;
    ULONG64 bar0Base, bar3Base;
    NV_STATUS rmStatus;

    if (!devExt || !devExt->PhysicalBar1.QuadPart)
        return FALSE;
    if (devExt->Nt31OpenRmAttempted)
        return devExt->OpenRmGpuStateReady ? TRUE : FALSE;
    devExt->Nt31OpenRmAttempted = TRUE;

    if (NvxNt31ReadPciConfig(devExt->PciBusNumber, devExt->PciSlot,
                             bar0, 0x10, sizeof(bar0)) != sizeof(bar0) ||
        NvxNt31ReadPciConfig(devExt->PciBusNumber, devExt->PciSlot,
                             bar3, 0x1c, sizeof(bar3)) != sizeof(bar3)) {
        LogStr("NVX [OPENRM-NT31]: PCI BAR reads failed.\n");
        return FALSE;
    }
    bar0Base = (ULONG64)(bar0[0] & ~0x0fUL);
    if ((bar0[0] & 0x06UL) == 0x04UL)
        bar0Base |= (ULONG64)bar0[1] << 32;
    bar3Base = (ULONG64)(bar3[0] & ~0x0fUL);
    if ((bar3[0] & 0x06UL) == 0x04UL)
        bar3Base |= (ULONG64)bar3[1] << 32;
    if (!bar0Base || bar0Base == 0xfffffff0ULL || (bar0[0] & 1UL) ||
        !bar3Base || bar3Base == 0xfffffff0ULL) {
        LogStr("NVX [OPENRM-NT31]: unusable BAR0/BAR3 values: ");
        LogHex(bar0[0]); LogStr(" / "); LogHex(bar3[0]); LogStr("\n");
        return FALSE;
    }

    /* These lengths match the BAR apertures exposed by the active VFIO GPU;
     * only the existing bases are read, never rewritten or resized. */
    devExt->PhysicalBar0.QuadPart = (LONGLONG)bar0Base;
    devExt->Bar0Length = 0x01000000UL;
    devExt->Bar1Length = NVX_NT31_BAR1_LENGTH;
    devExt->PhysicalInstBar.QuadPart = (LONGLONG)bar3Base;
    devExt->PhysicalInstBarLength = 0x02000000UL;
    devExt->Bar0MmioVirtual = VideoPortGetDeviceBase(
        devExt, devExt->PhysicalBar0, devExt->Bar0Length, FALSE);
    LogStr("NVX [OPENRM-NT31]: BAR0 physical/virtual=");
    LogHex(bar0Base); LogStr("/");
    LogHex((NvU64)(NvUPtr)devExt->Bar0MmioVirtual);
    LogStr(" BAR1 bytes="); LogHex(devExt->Bar1Length);
    LogStr(" BAR3 physical="); LogHex(bar3Base); LogStr("\n");
    if (!devExt->Bar0MmioVirtual) {
        LogStr("NVX [OPENRM-NT31]: BAR0 mapping failed.\n");
        return FALSE;
    }

    if (NvxNt31ReadPciConfig(devExt->PciBusNumber, devExt->PciSlot,
                             &command, 0x04, sizeof(command)) != sizeof(command)) {
        LogStr("NVX [OPENRM-NT31]: PCI command read failed.\n");
        return FALSE;
    }
    if ((command & 0x0006U) != 0x0006U) {
        USHORT enabled = (USHORT)(command | 0x0006U);
        if (NvxNt31WritePciConfig(devExt->PciBusNumber, devExt->PciSlot,
                                  &enabled, 0x04, sizeof(enabled)) != sizeof(enabled)) {
            LogStr("NVX [OPENRM-NT31]: PCI MMIO/BUSMASTER enable failed.\n");
            return FALSE;
        }
        LogStr("NVX [OPENRM-NT31]: PCI MMIO/BUSMASTER decode enabled: ");
        LogHex(enabled); LogStr("\n");
    }

    nvx_rm_port_bind(devExt);
    nvx_openrm_init_os_services(&devExt->OpenRmOsServices, devExt);
    LogStr("NVX [OPENRM-NT31]: calling upstream adapter attach.\n");
    rmStatus = nvx_openrm_attach_gpu(devExt);
    LogStr("NVX [OPENRM-NT31]: upstream adapter status=");
    LogHex(rmStatus); LogStr("\n");
    if (rmStatus == NV_OK && !nvx_nvkms_attach(devExt))
        LogStr("NVX [NVKMS-NT31]: upstream display attach unavailable.\n");
    if (rmStatus == NV_OK)
        NvxOpenRmDiscoverDisplays(devExt);
    NvxLogFlush();
    return rmStatus == NV_OK;
}


#endif

VOID NvxOpenRmGpuLockReleased(VOID)
{
    PNVX_DEVICE_EXTENSION owner = nvx_rm_port_get_owner();

    if (owner && nvx_openrm_isr_top_pending(owner))
        (void)VideoPortQueueDpc(owner, NvxHwVidDpcRoutine, NULL);
}

BOOLEAN NTAPI HwVidInterrupt(PVOID HwDeviceExtension) {
    PNVX_DEVICE_EXTENSION devExt = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    BOOLEAN queueDpc = FALSE;
    static volatile LONG traceCount;
    LONG traceSlot = __sync_fetch_and_add(&traceCount, 1);

    if (traceSlot < 8)
        NvxOpenRmTrace("NVX [OPENRM-ISR]: callback enter\r\n");
    if (!nvx_openrm_isr(devExt, &queueDpc)) {
        if (traceSlot < 8)
            NvxOpenRmTrace("NVX [OPENRM-ISR]: callback not handled\r\n");
        return FALSE;
    }
    if (queueDpc)
        (void)VideoPortQueueDpc(HwDeviceExtension, NvxHwVidDpcRoutine, NULL);
    if (traceSlot < 8)
        NvxOpenRmTrace("NVX [OPENRM-ISR]: callback returned handled\r\n");
    return TRUE;
}

/* Quiesce like the upstream PCI shutdown handler (nv-pci.c): stop the GPU
 * from raising interrupts and from mastering the bus, so the firmware's
 * next POST (restart) does not race a still-running GSP-RM. Only plain
 * register accesses are used, so it is safe at high IRQL. */
static VOID NvxQuiesceGpuForShutdown(PNVX_DEVICE_EXTENSION devExt) {
    PNVX_DEVICE_EXTENSION owner = nvx_rm_port_get_owner();
    if (devExt && owner && devExt == owner && owner->Bar0MmioVirtual &&
        owner->Bar0Length) {
        nvx_openrm_gpu_intr_mask_all(owner->Bar0MmioVirtual, owner->Bar0Length);
#if defined(NVX_NT31)
        /* NT 3.1 videoprt has no PCI bus-data helpers: interrupt mask only. */
        LogStr("NVX [RESET]: GPU interrupts masked (NT 3.1, PCI cmd untouched).\n");
#else
        if (KeGetCurrentIrql() <= 2 /* DISPATCH_LEVEL */) {
            USHORT pciCmd = 0;
            if (VideoPortGetBusData(devExt, PCIConfiguration,
                                    devExt->PciSlot, &pciCmd, 0x04,
                                    sizeof(pciCmd)) == sizeof(pciCmd)) {
                pciCmd &= (USHORT)~0x0004; /* clear Bus Master Enable */
                VideoPortSetBusData(devExt, PCIConfiguration,
                                    devExt->PciSlot, &pciCmd, 0x04,
                                    sizeof(pciCmd));
                LogStr("NVX [RESET]: GPU interrupts masked, bus master cleared.\n");
            } else {
                LogStr("NVX [RESET]: GPU interrupts masked (PCI command unreadable).\n");
            }
        } else {
            LogStr("NVX [RESET]: GPU interrupts masked (high IRQL, PCI cmd untouched).\n");
        }
#endif
    }
}

BOOLEAN NTAPI HwVidResetHw(PVOID HwDeviceExtension, ULONG Columns, ULONG Rows) {
    PNVX_DEVICE_EXTENSION devExt = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    (void)Columns;
    (void)Rows;
    /* VideoPort can call this at bugcheck/high IRQL.  Do not stall, reset a
       Falcon, release common buffers, or destroy a DMA adapter here. */
    LogStr("NVX [RESET]: HwVidResetHw invoked; allocations left intact.\n");

    NvxQuiesceGpuForShutdown(devExt);
    return TRUE;
}

VP_STATUS NTAPI HwVidSetPowerState(
    PVOID HwDeviceExtension,
    ULONG HwId,
    PVIDEO_POWER_MANAGEMENT VideoPowerControl
) {
    (void)HwDeviceExtension;
    (void)HwId;
    (void)VideoPowerControl;
    return NO_ERROR;
}

VP_STATUS NTAPI HwVidGetPowerState(
    PVOID HwDeviceExtension,
    ULONG HwId,
    PVIDEO_POWER_MANAGEMENT VideoPowerControl
) {
    (void)HwDeviceExtension;
    (void)HwId;
    if (VideoPowerControl) {
        VideoPowerControl->PowerState = VideoPowerOn;
    }
    return NO_ERROR;
}

VP_STATUS NTAPI HwVidGetVideoChildDescriptor(
    PVOID HwDeviceExtension,
    PVIDEO_CHILD_ENUM_INFO ChildEnumInfo,
    PVIDEO_CHILD_TYPE VideoChildType,
    PUCHAR pChildDescriptor,
    PULONG UId,
    PULONG pUnused
) {
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    ULONG index;
    if(pUnused) *pUnused=0;
    if(!ChildEnumInfo || !VideoChildType || !UId)
        return VIDEO_ENUM_INVALID_DEVICE;
    LogStr("NVX: HwVidGetVideoChildDescriptor ChildIndex: ");
    LogHex(ChildEnumInfo->ChildIndex);
    LogStr(" IsSecondary: ");
    LogHex(dev->IsSecondaryDisplay);
    LogStr(" MonitorCount: ");
    LogHex(dev->MonitorCount);
    LogStr("\n");
    if(ChildEnumInfo->ChildIndex==0xffffffffUL) {
        *VideoChildType=VideoChip;*UId=0xffffffffUL;
        return VIDEO_ENUM_MORE_DEVICES;
    }

    if (dev->IsSecondaryDisplay) {
        /* Secondary adapter enumerates the second physical monitor (display 1) */
        PNVX_DEVICE_EXTENSION prim = (PNVX_DEVICE_EXTENSION)dev->PrimaryDeviceExtension;
        if (!prim || prim->MonitorCount < 2)
            return VIDEO_ENUM_NO_MORE_DEVICES;

        if (ChildEnumInfo->ChildIndex != 0)
            return VIDEO_ENUM_NO_MORE_DEVICES;

        if (!pChildDescriptor || ChildEnumInfo->ChildDescriptorSize < 128)
            return VIDEO_ENUM_INVALID_DEVICE;

        VideoPortMoveMemory(pChildDescriptor, prim->MonitorEdid[1], 128);
        *VideoChildType = Monitor;
        *UId = prim->MonitorIds[1];
        LogStr("NVX [DUALVIEW]: Secondary enumerate monitor id=");
        LogHex(*UId);
        LogStr("\n");
        return VIDEO_ENUM_MORE_DEVICES;
    }

    /* Primary adapter enumerates attached primary monitor only (DualView architecture) */
    if (ChildEnumInfo->ChildIndex == 0) {
        if (dev->MonitorCount == 0 || !dev->MonitorIds[0] ||
            dev->MonitorEdidBytes[0] < 128)
            return VIDEO_ENUM_NO_MORE_DEVICES;
        index = 0;
    } else {
        return VIDEO_ENUM_NO_MORE_DEVICES;
    }

    if (!pChildDescriptor || ChildEnumInfo->ChildDescriptorSize < 128)
        return VIDEO_ENUM_INVALID_DEVICE;
    /* XP's monitor child descriptor is the validated base EDID block. */
    VideoPortMoveMemory(pChildDescriptor, dev->MonitorEdid[index], 128);
    *VideoChildType = Monitor;
    *UId = dev->MonitorIds[index];
    LogStr("NVX [DISPLAY]: enumerate monitor id=");
    LogHex(*UId);
    LogStr(" index=");
    LogHex(index);
    LogStr("\n");
    return VIDEO_ENUM_MORE_DEVICES;
}

static ULONG NvxInitOpenRmEdidModes(PNVX_DEVICE_EXTENSION dev,
                                    ULONG monitorIndex,
                                    ULONG framebufferOffset) {
    ULONG i, count;
    NVX_EVO_RASTER raster;
    NVX_DP_CONFIG_STREAM_PARAMS dpStream;
    if (!dev || monitorIndex >= 8) return 0;
    count = dev->MonitorModeCount[monitorIndex];
    if (count > MAX_NVX_MODES) count = MAX_NVX_MODES;
    dev->NumModes = 0;
    for (i = 0; i < count; ++i) {
        const NVX_DISPLAY_TIMING *t = &dev->MonitorModes[monitorIndex][i];
        VIDEO_MODE_INFORMATION *m = &dev->Modes[i];
        ULONG hz = (t->refreshMilliHz + 500U) / 1000U;
        if (t->hActive < 640 || t->vActive < 480 ||
            t->hActive > 0x7fffU || t->vActive > 0x7fffU || !hz ||
            !NvxEncodeEvoRaster(t, &raster))
            continue;
        if (NvxIsDisplayPortProtocol(dev->MonitorProtocol[monitorIndex]) &&
            dev->MonitorDpLaneCount[monitorIndex] != 0 &&
            (dev->MonitorDpLaneCount[monitorIndex] != 4 ||
             !NvxDpBuildSstRate(t, dev->MonitorSor[monitorIndex],
                NvxDisplayPortLink(dev->MonitorProtocol[monitorIndex]),
                dev->MonitorDpMaxLinkRate[monitorIndex], &dpStream)))
            continue;
        VideoPortZeroMemory(m, sizeof(*m));
        dev->ModeTimings[dev->NumModes] = *t;
        m->Length = sizeof(*m);
        m->ModeIndex = dev->NumModes;
        m->VisScreenWidth = t->hActive;
        m->VisScreenHeight = t->vActive;
        m->ScreenStride = (t->hActive * 4U + 63U) & ~63U;
        m->NumberOfPlanes = 1;
        m->BitsPerPlane = 32;
        m->Frequency = hz;
        m->NumberRedBits = m->NumberGreenBits = m->NumberBlueBits = 8;
        m->RedMask = 0x00FF0000;
        m->GreenMask = 0x0000FF00;
        m->BlueMask = 0x000000FF;
        m->AttributeFlags = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS;
        m->VideoMemoryBitmapWidth = t->hActive;
        m->VideoMemoryBitmapHeight = t->vActive;
        dev->ModeFramebuffer[dev->NumModes].QuadPart =
            dev->PhysicalBar1.QuadPart + framebufferOffset;
        ++dev->NumModes;
    }
    dev->CurrentModeIndex = 0;
    dev->ActiveBpp = 32;
    if (dev->NumModes) {
        dev->ActiveWidth = dev->Modes[0].VisScreenWidth;
        dev->ActiveHeight = dev->Modes[0].VisScreenHeight;
        dev->ActiveFreq = dev->Modes[0].Frequency;
    }
    return dev->NumModes;
}

static VOID NvxInitSecondaryDisplayModes(PNVX_DEVICE_EXTENSION sec) {
    PNVX_DEVICE_EXTENSION prim;
    VIDEO_MODE_INFORMATION *m;
    ULONG idx = 0;
    ULONG edidW = 0, edidH = 0, edidHz = 60;
    if (!sec || !sec->IsSecondaryDisplay || sec->NumModes > 0) return;
    prim = (PNVX_DEVICE_EXTENSION)sec->PrimaryDeviceExtension;
    if (!prim || prim->MonitorCount < 2 || !prim->MonitorIds[1] ||
        prim->MonitorEdidBytes[1] < 128)
        return;
    if (prim && prim->MonitorCount >= 2 && sec->MonitorModeCount[0] == 0) {
        sec->MonitorCount = 1;
        sec->MonitorIds[0] = prim->MonitorIds[1];
        sec->MonitorEdidBytes[0] = prim->MonitorEdidBytes[1];
        sec->MonitorTiming[0] = prim->MonitorTiming[1];
        sec->MonitorModeCount[0] = prim->MonitorModeCount[1];
        VideoPortMoveMemory(sec->MonitorModes[0], prim->MonitorModes[1],
            sizeof(sec->MonitorModes[0]));
        sec->MonitorSor[0] = prim->MonitorSor[1];
        sec->MonitorProtocol[0] = prim->MonitorProtocol[1];
        sec->MonitorDpMaxLinkRate[0] = prim->MonitorDpMaxLinkRate[1];
        sec->MonitorDpLaneCount[0] = prim->MonitorDpLaneCount[1];
        VideoPortMoveMemory(sec->MonitorEdid[0], prim->MonitorEdid[1],
            sizeof(sec->MonitorEdid[0]));
    }
    (void)NvxInitOpenRmEdidModes(sec, 0, 0x2000000UL);
    if (!sec->NumModes) {
        LogStr("NVX [OPENRM]: secondary EDID has no exact usable detailed timings. count=");
        LogHex(sec->MonitorModeCount[0]);
        LogStr(" proto=");
        LogHex(sec->MonitorProtocol[0]);
        LogStr(" sor=");
        LogHex(sec->MonitorSor[0]);
        LogStr(" lanes=");
        LogHex(sec->MonitorDpLaneCount[0]);
        LogStr("\n");
    }
    return;

    /* If EDID detailed timing was discovered for secondary head, prioritize it as Mode 0 */
    if (sec->MonitorTiming[0].hActive >= 640 && sec->MonitorTiming[0].vActive >= 480) {
        edidW = sec->MonitorTiming[0].hActive;
        edidH = sec->MonitorTiming[0].vActive;
        if (sec->MonitorTiming[0].refreshMilliHz >= 20000)
            edidHz = (sec->MonitorTiming[0].refreshMilliHz + 500) / 1000;
        LogStr("NVX [DUALVIEW]: Secondary EDID detailed timing found: ");
        LogHex(edidW); LogStr("x"); LogHex(edidH); LogStr("@"); LogHex(edidHz); LogStr("Hz\n");
    }

    /* Standard resolution candidates for secondary display */
    static const struct {
        ULONG w, h;
    } standardModes[] = {
        { 2560, 1440 },
        { 1920, 1080 },
        { 1920, 1200 },
        { 3840, 2160 },
        { 1680, 1050 },
        { 1600, 900 },
        { 1440, 900 },
        { 1366, 768 },
        { 1280, 1024 },
        { 1280, 720 },
        { 1024, 768 },
        { 800, 600 },
        { 640, 480 }
    };

    /* Add EDID preferred native mode first if present */
    if (edidW && edidH) {
        m = &sec->Modes[idx];
        VideoPortZeroMemory(m, sizeof(*m));
        m->Length = sizeof(*m);
        m->ModeIndex = idx;
        m->VisScreenWidth = edidW;
        m->VisScreenHeight = edidH;
        m->ScreenStride = (edidW * 4 + 63U) & ~63U;
        m->NumberOfPlanes = 1;
        m->BitsPerPlane = 32;
        m->Frequency = edidHz;
        m->NumberRedBits = 8;
        m->NumberGreenBits = 8;
        m->NumberBlueBits = 8;
        m->RedMask = 0x00FF0000;
        m->GreenMask = 0x0000FF00;
        m->BlueMask = 0x000000FF;
        m->AttributeFlags = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS;
        m->VideoMemoryBitmapWidth = edidW;
        m->VideoMemoryBitmapHeight = edidH;
        sec->ModeFramebuffer[idx].QuadPart = prim->PhysicalBar1.QuadPart + 0x2000000ULL; /* +32MB */
        idx++;
    }

    /* Populate standard DMT/VESA modes (skipping duplicate of EDID mode) */
    for (ULONG i = 0; i < sizeof(standardModes)/sizeof(standardModes[0]) && idx < MAX_NVX_MODES; i++) {
        if (standardModes[i].w == edidW && standardModes[i].h == edidH) continue;
        m = &sec->Modes[idx];
        VideoPortZeroMemory(m, sizeof(*m));
        m->Length = sizeof(*m);
        m->ModeIndex = idx;
        m->VisScreenWidth = standardModes[i].w;
        m->VisScreenHeight = standardModes[i].h;
        m->ScreenStride = (standardModes[i].w * 4 + 63U) & ~63U;
        m->NumberOfPlanes = 1;
        m->BitsPerPlane = 32;
        m->Frequency = 60;
        m->NumberRedBits = 8;
        m->NumberGreenBits = 8;
        m->NumberBlueBits = 8;
        m->RedMask = 0x00FF0000;
        m->GreenMask = 0x0000FF00;
        m->BlueMask = 0x000000FF;
        m->AttributeFlags = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS;
        m->VideoMemoryBitmapWidth = standardModes[i].w;
        m->VideoMemoryBitmapHeight = standardModes[i].h;
        sec->ModeFramebuffer[idx].QuadPart = prim->PhysicalBar1.QuadPart + 0x2000000ULL; /* +32MB */
        idx++;
    }

    sec->NumModes = idx;
    sec->CurrentModeIndex = 0;
    sec->ActiveBpp = 32;
    if (!sec->NumModes) {
        LogStr("NVX [OPENRM]: secondary has no EDID detailed timing; no mode advertised.\n");
        return;
    }
    LogStr("NVX [DUALVIEW]: Initialized secondary modes count: ");
    LogHex(sec->NumModes);
    LogStr(" preferred native: ");
    LogHex(sec->Modes[0].VisScreenWidth);
    LogStr("x");
    LogHex(sec->Modes[0].VisScreenHeight);
    LogStr("\n");
}

static VOID NvxInitPrimaryDisplayModes(PNVX_DEVICE_EXTENSION devExt) {
    VIDEO_MODE_INFORMATION *m;
    ULONG idx = 0;
    ULONG edidW = 0, edidH = 0, edidHz = 60;
    if (!devExt || devExt->IsSecondaryDisplay || devExt->NumModes > 0) return;
    (void)NvxInitOpenRmEdidModes(devExt, 0, 0);
    if (!devExt->NumModes)
        LogStr("NVX [OPENRM]: primary EDID has no exact usable detailed timings.\n");
    return;

    /* Check if Head 0 EDID detailed timing is available */
    if (devExt->MonitorTiming[0].hActive >= 640 && devExt->MonitorTiming[0].vActive >= 480) {
        edidW = devExt->MonitorTiming[0].hActive;
        edidH = devExt->MonitorTiming[0].vActive;
        if (devExt->MonitorTiming[0].refreshMilliHz >= 20000)
            edidHz = (devExt->MonitorTiming[0].refreshMilliHz + 500) / 1000;
        LogStr("NVX [NATIVE]: Primary EDID detailed timing found: ");
        LogHex(edidW); LogStr("x"); LogHex(edidH); LogStr("@"); LogHex(edidHz); LogStr("Hz\n");
    }

    static const struct {
        ULONG w, h;
    } standardModes[] = {
        { 2560, 1440 },
        { 1920, 1080 },
        { 1920, 1200 },
        { 3840, 2160 },
        { 1680, 1050 },
        { 1600, 900 },
        { 1440, 900 },
        { 1366, 768 },
        { 1280, 1024 },
        { 1280, 720 },
        { 1024, 768 },
        { 800, 600 },
        { 640, 480 }
    };

    /* Add EDID preferred native mode first if present */
    if (edidW && edidH) {
        m = &devExt->Modes[idx];
        VideoPortZeroMemory(m, sizeof(*m));
        m->Length = sizeof(*m);
        m->ModeIndex = idx;
        m->VisScreenWidth = edidW;
        m->VisScreenHeight = edidH;
        m->ScreenStride = (edidW * 4 + 63U) & ~63U;
        m->NumberOfPlanes = 1;
        m->BitsPerPlane = 32;
        m->Frequency = edidHz;
        m->NumberRedBits = 8;
        m->NumberGreenBits = 8;
        m->NumberBlueBits = 8;
        m->RedMask = 0x00FF0000;
        m->GreenMask = 0x0000FF00;
        m->BlueMask = 0x000000FF;
        m->AttributeFlags = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS;
        m->VideoMemoryBitmapWidth = edidW;
        m->VideoMemoryBitmapHeight = edidH;
        devExt->ModeFramebuffer[idx].QuadPart = devExt->PhysicalBar1.QuadPart;
        idx++;
    }

    /* Populate standard DMT/VESA modes (skipping duplicate of EDID mode) */
    for (ULONG i = 0; i < sizeof(standardModes)/sizeof(standardModes[0]) && idx < MAX_NVX_MODES; i++) {
        if (standardModes[i].w == edidW && standardModes[i].h == edidH) continue;
        m = &devExt->Modes[idx];
        VideoPortZeroMemory(m, sizeof(*m));
        m->Length = sizeof(*m);
        m->ModeIndex = idx;
        m->VisScreenWidth = standardModes[i].w;
        m->VisScreenHeight = standardModes[i].h;
        m->ScreenStride = (standardModes[i].w * 4 + 63U) & ~63U;
        m->NumberOfPlanes = 1;
        m->BitsPerPlane = 32;
        m->Frequency = 60;
        m->NumberRedBits = 8;
        m->NumberGreenBits = 8;
        m->NumberBlueBits = 8;
        m->RedMask = 0x00FF0000;
        m->GreenMask = 0x0000FF00;
        m->BlueMask = 0x000000FF;
        m->AttributeFlags = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS;
        m->VideoMemoryBitmapWidth = standardModes[i].w;
        m->VideoMemoryBitmapHeight = standardModes[i].h;
        devExt->ModeFramebuffer[idx].QuadPart = devExt->PhysicalBar1.QuadPart;
        idx++;
    }

    devExt->NumModes = idx;
    devExt->CurrentModeIndex = 0;
    devExt->ActiveBpp = 32;
    devExt->ActiveWidth = devExt->Modes[0].VisScreenWidth;
    devExt->ActiveHeight = devExt->Modes[0].VisScreenHeight;
    LogStr("NVX [NATIVE]: Initialized primary modes count: ");
    LogHex(devExt->NumModes);
    LogStr(" preferred native: ");
    LogHex(devExt->ActiveWidth);
    LogStr("x");
    LogHex(devExt->ActiveHeight);
    LogStr("\n");
}

/* Create VideoPort's DualView adapter only after OpenRM has discovered a
 * second EDID-backed connector. Creating it in HwFindAdapter unconditionally
 * leaves XP with a phantom Video1/display even on a single-monitor system. */
static PNVX_DEVICE_EXTENSION NvxAllocSecondaryDisplay(PNVX_DEVICE_EXTENSION prim,
                                                     const char *when) {
    VP_STATUS status;
    PNVX_DEVICE_EXTENSION sec;
    status = VideoPortCreateSecondaryDisplay(
        prim, &prim->SecondaryDeviceExtension, VIDEO_DUALVIEW_REMOVABLE);
    LogStr("NVX [DUALVIEW]: ");LogStr(when);
    LogStr(" VideoPortCreateSecondaryDisplay status=");
    LogHex(status);
    LogStr(" sec=");
    LogHex((unsigned long long)prim->SecondaryDeviceExtension);
    LogStr("\n");
    if (status != NO_ERROR || !prim->SecondaryDeviceExtension) {
        prim->SecondaryDeviceExtension = NULL;
        return NULL;
    }
    sec = (PNVX_DEVICE_EXTENSION)prim->SecondaryDeviceExtension;
    sec->IsSecondaryDisplay = TRUE;
    sec->PrimaryDeviceExtension = prim;
    sec->PhysicalBar0 = prim->PhysicalBar0;
    sec->Bar0Length = prim->Bar0Length;
    sec->PhysicalBar1 = prim->PhysicalBar1;
    sec->Bar1Length = prim->Bar1Length;
    sec->PhysicalInstBar = prim->PhysicalInstBar;
    sec->PhysicalInstBarLength = prim->PhysicalInstBarLength;
    sec->PciSlot = prim->PciSlot;
    sec->PciBusNumber = prim->PciBusNumber;
    sec->ActiveBpp = 32;
    return sec;
}

static BOOLEAN NvxCreateSecondaryDisplay(PNVX_DEVICE_EXTENSION prim) {
    PNVX_DEVICE_EXTENSION sec;
    if (!prim || prim->IsSecondaryDisplay || prim->MonitorCount < 2 ||
        !prim->MonitorIds[1] || prim->MonitorEdidBytes[1] < 128)
        return FALSE;
    if (prim->SecondaryDeviceExtension)
        return TRUE;

    sec = NvxAllocSecondaryDisplay(prim, "deferred");
    if (!sec)
        return FALSE;
    sec->MonitorCount = 1;
    sec->MonitorIds[0] = prim->MonitorIds[1];
    sec->MonitorEdidBytes[0] = prim->MonitorEdidBytes[1];
    sec->MonitorTiming[0] = prim->MonitorTiming[1];
    sec->MonitorModeCount[0] = prim->MonitorModeCount[1];
    VideoPortMoveMemory(sec->MonitorModes[0], prim->MonitorModes[1],
        sizeof(sec->MonitorModes[0]));
    sec->MonitorSor[0] = prim->MonitorSor[1];
    sec->MonitorProtocol[0] = prim->MonitorProtocol[1];
    sec->MonitorDpMaxLinkRate[0] = prim->MonitorDpMaxLinkRate[1];
    sec->MonitorDpLaneCount[0] = prim->MonitorDpLaneCount[1];
    VideoPortMoveMemory(sec->MonitorEdid[0], prim->MonitorEdid[1],
        sizeof(sec->MonitorEdid[0]));
    NvxInitSecondaryDisplayModes(sec);
    return TRUE;
}

/* Old DirectDraw/Direct3D titles need 16 bpp. NVKMS scans out R5G6B5
 * natively, so advertise a 16 bpp copy of every 32 bpp mode (same timing)
 * after the 32 bpp list; the 32 bpp entries keep their indices. */
static VOID NvxAppendHighColorModes(PNVX_DEVICE_EXTENSION devExt) {
#if !defined(NVX_NT31) && !defined(NVX_OPENRM_OS_WIN98)
    ULONG n = devExt->NumModes, i;
    for (i = 0; i < n && devExt->NumModes < MAX_NVX_MODES; ++i) {
        ULONG idx = devExt->NumModes;
        VIDEO_MODE_INFORMATION *m;
        if (devExt->Modes[i].BitsPerPlane != 32)
            continue;
        devExt->Modes[idx] = devExt->Modes[i];
        devExt->ModeTimings[idx] = devExt->ModeTimings[i];
        devExt->ModeFramebuffer[idx] = devExt->ModeFramebuffer[i];
        m = &devExt->Modes[idx];
        m->ModeIndex = idx;
        m->BitsPerPlane = 16;
        m->ScreenStride = (m->VisScreenWidth * 2U + 63U) & ~63U;
        m->NumberRedBits = 5; m->NumberGreenBits = 6; m->NumberBlueBits = 5;
        m->RedMask = 0xF800; m->GreenMask = 0x07E0; m->BlueMask = 0x001F;
        ++devExt->NumModes;
    }
#else
    (void)devExt;
#endif
}

/* EDID DTDs alone usually give only the native resolution (often several
 * refresh rates). Add NVKMS-validated lower resolutions so applications can
 * pick 1024x768, 640x480 etc.: 3DMark05's CPU tests require 640x480
 * fullscreen, and a failed mode change made their device creation fail. */
static VOID NvxAppendNvkmsModepoolModes(PNVX_DEVICE_EXTENSION devExt) {
    static NVX_DISPLAY_TIMING extra[256];
    ULONG n = nvx_nvkms_enum_modes(devExt, extra, 256), k, j, pass, o;
    /* Pass 0 adds one mode per new resolution (so the 32-entry table keeps
     * 640x480 etc.); pass 1 fills what is left with extra refresh rates. */
    for (pass = 0; pass < 2; ++pass)
    for (k = 0; k < n && devExt->NumModes < MAX_NVX_MODES; ++k) {
        VIDEO_MODE_INFORMATION *m;
        ULONG idx = devExt->NumModes;
        if (pass == 0) {
            /* One mode per resolution first: the refresh closest to 60 Hz. */
            ULONG dk = extra[k].refreshMilliHz > 60000U ?
                extra[k].refreshMilliHz - 60000U : 60000U - extra[k].refreshMilliHz;
            for (o = 0; o < n; ++o) {
                ULONG d;
                if (extra[o].hActive != extra[k].hActive ||
                    extra[o].vActive != extra[k].vActive)
                    continue;
                d = extra[o].refreshMilliHz > 60000U ?
                    extra[o].refreshMilliHz - 60000U : 60000U - extra[o].refreshMilliHz;
                if (d < dk || (d == dk && o < k))
                    break;
            }
            if (o != n)
                continue;
        }
        for (j = 0; j < devExt->NumModes; ++j)
            if (devExt->Modes[j].VisScreenWidth == extra[k].hActive &&
                devExt->Modes[j].VisScreenHeight == extra[k].vActive &&
                (pass == 0 ||
                 devExt->Modes[j].Frequency ==
                     (extra[k].refreshMilliHz + 500U) / 1000U))
                break;
        if (j != devExt->NumModes)
            continue;
        m = &devExt->Modes[idx];
        VideoPortZeroMemory(m, sizeof(*m));
        devExt->ModeTimings[idx] = extra[k];
        m->Length = sizeof(*m);
        m->ModeIndex = idx;
        m->VisScreenWidth = extra[k].hActive;
        m->VisScreenHeight = extra[k].vActive;
        m->ScreenStride = (extra[k].hActive * 4U + 63U) & ~63U;
        m->NumberOfPlanes = 1;
        m->BitsPerPlane = 32;
        m->Frequency = (extra[k].refreshMilliHz + 500U) / 1000U;
        m->NumberRedBits = m->NumberGreenBits = m->NumberBlueBits = 8;
        m->RedMask = 0x00FF0000;
        m->GreenMask = 0x0000FF00;
        m->BlueMask = 0x000000FF;
        m->AttributeFlags = VIDEO_MODE_COLOR | VIDEO_MODE_GRAPHICS;
        m->VideoMemoryBitmapWidth = extra[k].hActive;
        m->VideoMemoryBitmapHeight = extra[k].vActive;
        devExt->ModeFramebuffer[idx].QuadPart = devExt->PhysicalBar1.QuadPart;
        ++devExt->NumModes;
    }
    LogStr("NVX [OPENRM]: NVKMS modepool resolutions=");LogHex(n);
    LogStr(" total modes=");LogHex(devExt->NumModes);LogStr("\n");
}

/* Win98 defers OpenRM attach until Init_Complete so firmware and the RM DLL
 * are available. Finish the display-discovery half of HwInitialize here,
 * after RM is live; otherwise VideoPort sees NumModes==0 and never requests
 * the framebuffer mapping used by GDI. */
BOOLEAN NvxOpenRmPostAttach(PVOID HwDeviceExtension) {
    PNVX_DEVICE_EXTENSION devExt = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    if (!devExt || !devExt->OpenRmLifecycleState)
        return FALSE;
#ifdef NVX_OPENRM_OS_WIN98
    if (!nvx_nvkms_attach(devExt))
        LogStr("NVX [NVKMS]: upstream display attach unavailable on Win98.\n");
#endif
    NvxOpenRmDiscoverDisplays(devExt);
    devExt->NumModes = 0;
    devExt->CurrentModeIndex = 0;
    NvxInitPrimaryDisplayModes(devExt);
    NvxAppendNvkmsModepoolModes(devExt);
    NvxAppendHighColorModes(devExt);
    LogStr("NVX [OPENRM]: post-attach primary mode count=");
    LogHex(devExt->NumModes);
    if (devExt->NumModes)
        LogStr(" first=");
    if (devExt->NumModes) {
        LogHex(devExt->Modes[0].VisScreenWidth);
        LogStr("x");
        LogHex(devExt->Modes[0].VisScreenHeight);
    }
    LogStr("\n");
    return devExt->NumModes != 0;
}

VP_STATUS NTAPI HwVidFindAdapter(
    PVOID HwDeviceExtension,
    PVOID HwContext,
    PWSTR ArgumentString,
    PVIDEO_PORT_CONFIG_INFO ConfigInfo,
    PUCHAR Again
) {
#if defined(NVX_NT31)
    PNVX_DEVICE_EXTENSION devExt = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    static VIDEO_ACCESS_RANGE legacyRanges[3] = {
        { { { 0x3B0, 0 } }, 0x0C, 1, 1, 1, 0 },
        { { { 0x3C0, 0 } }, 0x20, 1, 1, 1, 0 },
        { { { 0xA0000, 0 } }, 0x20000, 0, 1, 1, 0 },
    };
    ULONG busNum, devNum, function, functionCount;
    ULONG candidateCount = 0;
    ULONG bar1[2], bar1Low, bar1High;

    (void)HwContext;
    (void)ArgumentString;
    VideoPortZeroMemory(devExt, sizeof(*devExt));
    NvxLogFlush();
    if (Again) *Again = 0;
    LogStr("NVX [NT31]: probing PCI display adapters\n");

    /* NT 3.1 VideoPort has no PCI bus-data service. Search PCI config
     * mechanism #1 directly, including PCIe buses beyond bus zero and
     * functions of multifunction endpoints. */
    for (busNum = 0; busNum < 256; ++busNum) {
        for (devNum = 0; devNum < 32; ++devNum) {
            ULONG id0 = NvxNt31PciRead32(busNum, devNum, 0x00);
            if ((id0 & 0xFFFF) == 0xFFFF)
                continue;
            functionCount =
                (NvxNt31PciRead32(busNum, devNum, 0x0C) & 0x00800000UL)
                    ? 8 : 1;
            for (function = 0; function < functionCount; ++function) {
                ULONG slot = devNum | (function << 5);
                ULONG id = function ? NvxNt31PciRead32(busNum, slot, 0x00) : id0;
                ULONG candidateClass;
                if ((id & 0xFFFF) != NV_VENDOR_ID || (id >> 16) == 0xFFFF)
                    continue;
                candidateClass = NvxNt31PciRead32(busNum, slot, 0x08);
                LogStr("NVX [NT31-PCI]: NVIDIA bus/devfn/id/class=");
                LogHex(busNum); LogStr("/"); LogHex(slot); LogStr("/");
                LogHex(id); LogStr("/"); LogHex(candidateClass); LogStr("\n");
                if (((candidateClass >> 24) & 0xFF) != 0x03)
                    continue;
                if (candidateCount >= 16)
                    continue;
                if (NvxNt31ReadPciConfig(busNum, slot, bar1, 0x14,
                                         sizeof(bar1)) != sizeof(bar1)) {
                    LogStr("NVX [NT31-PCI]: BAR1 config read failed.\n");
                    continue;
                }
                bar1Low = bar1[0];
                bar1High = bar1[1];
                LogStr("NVX [NT31-PCI]: BAR1 raw low/high=");
                LogHex(bar1Low); LogStr("/"); LogHex(bar1High); LogStr("\n");
                if ((bar1Low & 1U) || bar1Low == 0 || bar1Low == 0xffffffffUL ||
                    ((bar1Low >> 1) & 3U) == 1U ||
                    ((bar1Low >> 1) & 3U) == 3U ||
                    (((bar1Low >> 1) & 3U) == 2U && bar1High != 0))
                    continue;
                devExt->Nt31NvidiaCandidateBar1[candidateCount].QuadPart =
                    (bar1Low & ~0x0fUL) |
                    ((((bar1Low >> 1) & 3U) == 2U) ?
                        ((ULONG64)bar1High << 32) : 0);
                devExt->Nt31NvidiaCandidateBus[candidateCount] = busNum;
                devExt->Nt31NvidiaCandidateSlot[candidateCount] = slot;
                devExt->Nt31NvidiaCandidateDeviceId[candidateCount] = id >> 16;
                devExt->Nt31NvidiaCandidateRevision[candidateCount] =
                    candidateClass & 0xff;
                ++candidateCount;
            }
        }
    }
    devExt->Nt31NvidiaCandidateCount = candidateCount;
    if (!candidateCount) {
        LogStr("NVX [NT31]: no NVIDIA display adapter with usable BAR1 found\n");
        /* This target is registered as an ISA-style legacy miniport because
         * NT 3.1 has no PCI PnP resource path.  VideoPort treats a missing
         * adapter on that re-enumerable bus as a normal probe miss; reserve
         * ERROR_INVALID_PARAMETER for a detected adapter we cannot use. */
        return ERROR_DEV_NOT_EXIST;
    }

    LogStr("NVX [NT31]: recorded NVIDIA display candidates=");
    LogHex(candidateCount);
    LogStr("; VBE LFB will select the active adapter\n");

    /* Match WINVBE's NT3X resource contract. VBE supplies the LFB address;
     * NT 3.1 has no PCI resource arbiter API to hand out GPU BARs. */
    if (VideoPortVerifyAccessRanges(HwDeviceExtension, 3, legacyRanges) != NO_ERROR)
        LogStr("NVX [NT31]: legacy VGA access ranges were not claimed\n");
    ConfigInfo->VdmPhysicalVideoMemoryAddress.QuadPart = 0;
    ConfigInfo->VdmPhysicalVideoMemoryLength = 0;
    devExt->NumModes = 0;
    devExt->CurrentModeIndex = 0;
    LogStr("NVX [NT31]: adapter probe complete\n");
    NvxLogFlush();
    return NO_ERROR;
#else
    PNVX_DEVICE_EXTENSION devExt = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    VIDEO_ACCESS_RANGE accessRanges[8];
    VP_STATUS status;
    ULONG i;

    (void)HwContext;
    (void)ArgumentString;

    /* VideoPort owns the allocation, but every field is driver state. Clear
     * it before the first adapter probe, including retained DMA reservations. */
    VideoPortZeroMemory(devExt, sizeof(*devExt));
    NvxLogFlush();
    if (Again) *Again = 0;

    LogStr("NVX: HwVidFindAdapter entered\n");

    VideoPortZeroMemory(accessRanges, sizeof(accessRanges));

    {
        ULONG ntMajor = 0, ntMinor = 0;
        extern BOOLEAN NTAPI PsGetVersion(PULONG, PULONG, PULONG, PVOID);
        (void)PsGetVersion(&ntMajor, &ntMinor, NULL, NULL);
        if (ntMajor > 0 && ntMajor < 5) {
            USHORT nt4Vendor = 0x10DE;
            USHORT nt4Device = 0;
            ULONG devNum;
            for (devNum = 0; devNum < 32 && nt4Device == 0; ++devNum) {
                USHORT ids[2] = {0, 0};
                ULONG classRev = 0;
                VideoPortGetBusData(HwDeviceExtension, PCIConfiguration, devNum,
                                    ids, 0x00, sizeof(ids));
                if (ids[0] == 0x10DE && ids[1] != 0xFFFF) {
                    VideoPortGetBusData(HwDeviceExtension, PCIConfiguration, devNum,
                                        &classRev, 0x08, sizeof(classRev));
                    if (((classRev >> 24) & 0xFF) == 0x03) {
                        nt4Device = ids[1];
                        devExt->PciSlot = devNum;
                    }
                }
            }
            if (nt4Device == 0) {
                LogStr("NVX: NT4 no NVIDIA display adapter found on PCI\n");
                return ERROR_INVALID_PARAMETER;
            }
            LogStr("NVX: NT4 found PCI 10DE:");
            LogHex(nt4Device);
            LogStr(" slot=");
            LogHex(devExt->PciSlot);
            LogStr("\n");
            status = VideoPortGetAccessRanges(
                HwDeviceExtension,
                0,
                NULL,
                8,
                accessRanges,
                &nt4Vendor,
                &nt4Device,
                &devExt->PciSlot
            );
        } else {
            status = VideoPortGetAccessRanges(
                HwDeviceExtension,
                0,
                NULL,
                8,
                accessRanges,
                NULL,
                NULL,
                &devExt->PciSlot
            );
        }
    }
    devExt->PciBusNumber=ConfigInfo->SystemIoBusNumber;

    LogStr("NVX: VideoPortGetAccessRanges status: ");
    LogHex(status);
    LogStr("\n");
    LogStr("NVX [IRQ]: port level=");
    LogHex(ConfigInfo->BusInterruptLevel);
    LogStr(" vector=");
    LogHex(ConfigInfo->BusInterruptVector);
    LogStr(" mode=");
    LogHex(ConfigInfo->InterruptMode);
    LogStr(" shareable=");
    LogHex(ConfigInfo->InterruptShareable);
    LogStr("\n");

    /* Read PCI Device ID and query Upstream OpenRM Database */
    {
        USHORT pciDev[2] = {0, 0};
        UCHAR pciRevision = 0;
        UCHAR pciInterrupt[2] = {0, 0};
        VideoPortGetBusData(HwDeviceExtension, PCIConfiguration, devExt->PciSlot, pciDev, 0x00, sizeof(pciDev));
        VideoPortGetBusData(HwDeviceExtension, PCIConfiguration, devExt->PciSlot,
                            &pciRevision, 0x08, sizeof(pciRevision));
        VideoPortGetBusData(HwDeviceExtension, PCIConfiguration, devExt->PciSlot,
                            pciInterrupt, 0x3c, sizeof(pciInterrupt));
        devExt->DeviceId=pciDev[1];
        devExt->RevisionId=pciRevision;
        LogStr("NVX: PCI Vendor: 0x");
        LogHex(pciDev[0]);
        LogStr(" Device: 0x");
        LogHex(pciDev[1]);
        if (pciDev[0] == 0x10DE) {
            const char *gpuName = NvxLookupGpuName(pciDev[1]);
            if (gpuName) {
                LogStr(" ('");
                LogStr(gpuName);
                LogStr("')");
            }
        }
        LogStr("\n");
        LogStr("NVX [IRQ]: PCI line=");
        LogHex(pciInterrupt[0]);
        LogStr(" pin=");
        LogHex(pciInterrupt[1]);
        LogStr("\n");
    }

    /* Ensure PCI Command Register has Memory Space & Bus Master enabled */
    {
        USHORT pciCmd = 0;
        VideoPortGetBusData(HwDeviceExtension, PCIConfiguration, devExt->PciSlot,
                            &pciCmd, 0x04, sizeof(pciCmd));
        LogStr("NVX: Initial PCI Command: 0x");
        LogHex(pciCmd);
        LogStr("\n");
        if ((pciCmd & 0x0006) != 0x0006) {
            pciCmd |= 0x0007; /* I/O + Memory + Bus Master */
            VideoPortSetBusData(HwDeviceExtension, PCIConfiguration, devExt->PciSlot,
                                &pciCmd, 0x04, sizeof(pciCmd));
            LogStr("NVX: Enabled PCI Memory & BusMastering: 0x");
            LogHex(pciCmd);
            LogStr("\n");
        }
    }

    for (i = 0; i < 8; i++) {
        if (accessRanges[i].RangeLength != 0) {
            LogStr("  Range: Start=");
            LogHex(accessRanges[i].RangeStart.QuadPart);
            LogStr(" Len=");
            LogHex(accessRanges[i].RangeLength);
            LogStr(" Io=");
            LogHex(accessRanges[i].RangeInIoSpace);
            LogStr("\n");
        }
    }

    /*
     * Identify BAR0 (MMIO <= 32MB) and BAR1 (VRAM aperture >= 64MB)
     */
    for (i = 0; i < 8; i++) {
        if (accessRanges[i].RangeLength == 0) continue;
        if (accessRanges[i].RangeInIoSpace == 0) {
            if (devExt->PhysicalBar0.QuadPart == 0 && accessRanges[i].RangeLength <= 0x2000000) {
                devExt->PhysicalBar0 = accessRanges[i].RangeStart;
                devExt->Bar0Length = accessRanges[i].RangeLength;
            } else if (devExt->PhysicalBar1.QuadPart == 0 && accessRanges[i].RangeLength >= 0x4000000) {
                devExt->PhysicalBar1 = accessRanges[i].RangeStart;
                devExt->Bar1Length = accessRanges[i].RangeLength;
            } else if (devExt->PhysicalInstBar.QuadPart==0) {
                devExt->PhysicalInstBar=accessRanges[i].RangeStart;
                devExt->PhysicalInstBarLength=accessRanges[i].RangeLength;
            }
        }
    }

    /* BAR locations are assigned by PCI resource arbitration. Never invent
       physical addresses when VideoPort did not grant the device a range. */
    if (!devExt->PhysicalBar0.QuadPart || !devExt->Bar0Length) {
        LogStr("NVX: VideoPort did not grant a usable BAR0 resource.\n");
        return ERROR_INVALID_PARAMETER;
    }

    LogStr("NVX: Selected BAR0=");
    LogHex(devExt->PhysicalBar0.QuadPart);
    LogStr(" BAR1=");
    LogHex(devExt->PhysicalBar1.QuadPart);
    LogStr("\n");

    /* Keep the interrupt resources supplied by VideoPort so it can connect
     * HwVidInterrupt.  RM owns acknowledgement and deferred servicing. */
    if (ConfigInfo->BusInterruptLevel || ConfigInfo->BusInterruptVector)
        ConfigInfo->InterruptShareable = TRUE;

    /* HwInitialize builds this table from BIOS mode information. */
    devExt->NumModes = 0;
    devExt->CurrentModeIndex = 0;

    ConfigInfo->VdmPhysicalVideoMemoryAddress.QuadPart = 0;
    ConfigInfo->VdmPhysicalVideoMemoryLength = 0;

    if (!devExt->IsSecondaryDisplay) {
        devExt->SecondaryDeviceExtension = NULL;
#if !defined(__VXDKERNEL__) && !defined(NVX_NT31)
        /* XP/2003 VideoPort only wires a DualView secondary into the display
         * stack when it is created here, in HwFindAdapter (.501 did this).
         * Creating it later from HwInitialize (.507-.513) returns success but
         * XP never attaches a display to it: the second monitor stayed dark.
         * Its monitor data and modes are filled in after OpenRM discovery.
         * NT 6 (the WDDM VideoPort shim) keeps the deferred creation, which
         * only creates the second head when a second monitor is connected;
         * NT4 has no DualView. On a single-monitor XP system the secondary
         * exists with no modes. */
        {
            ULONG ntMajor = 0, ntMinor = 0;
            extern BOOLEAN NTAPI PsGetVersion(PULONG, PULONG, PULONG, PVOID);
            (void)PsGetVersion(&ntMajor, &ntMinor, NULL, NULL);
            if (ntMajor == 5)
                (void)NvxAllocSecondaryDisplay(devExt, "find-adapter");
        }
#endif
    }

    LogStr("NVX: HwVidFindAdapter returning NO_ERROR\n");
    NvxLogFlush();
    return NO_ERROR;
#endif /* !NVX_NT31 */
}

#if !defined(_WIN64) && !defined(NVX_NT31) && !defined(__VXDKERNEL__) && !defined(NVX_NT4)
#define NVX_HWVID_STACK_WRAP 1
/* 32-bit XP has a 12 KB kernel stack. When the adapter is started through PnP
 * (INF-bound), HwVidInitialize runs deep in the PnP/IRP chain and the OpenRM +
 * NVKMS display bring-up overflows it (0x7F double fault). Run the body on an
 * expanded stack. */
static BOOLEAN NTAPI HwVidInitializeBody(PVOID HwDeviceExtension);
typedef struct {
    PVOID ext;
    BOOLEAN result;
    volatile LONG done;
} NVX_INIT_STACK_CTX;
typedef LONG (NTAPI *NVX_PFN_EXPAND_KERNEL_STACK)(
    VOID (NTAPI *)(PVOID), PVOID, SIZE_T);
static VOID NTAPI HwVidInitializeStackThunk(PVOID p) {
    NVX_INIT_STACK_CTX *c = (NVX_INIT_STACK_CTX *)p;
    c->result = HwVidInitializeBody(c->ext);
    InterlockedExchange(&c->done, 1);
}
static VOID NTAPI HwVidInitializeSystemThread(PVOID p) {
    NVX_INIT_STACK_CTX *c = (NVX_INIT_STACK_CTX *)p;
    c->result = HwVidInitializeBody(c->ext);
    InterlockedExchange(&c->done, 1);
    PsTerminateSystemThread(0);
}
BOOLEAN NTAPI HwVidInitialize(PVOID HwDeviceExtension) {
    PNVX_DEVICE_EXTENSION devExt = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    static WCHAR expandNameBuffer[] = L"KeExpandKernelStackAndCallout";
    NVX_UNICODE_STRING expandName;
    NVX_PFN_EXPAND_KERNEL_STACK expand;
    VP_DEVICE_DESCRIPTION dmaDescription;
    NVX_INIT_STACK_CTX ctx;
    NVX_OBJECT_ATTRIBUTES attributes;
    LARGE_INTEGER pollInterval;
    HANDLE thread = NULL;
    LONG status;

    ctx.ext = HwDeviceExtension;
    ctx.result = FALSE;
    ctx.done = 0;

    /* VideoPortGetDmaAdapter can block when called from a helper thread while
     * the PnP HwInitialize callback is still active. Acquire this adapter on
     * the callback thread before moving the deep OpenRM work to a fresh stack. */
    if (!devExt->IsSecondaryDisplay && !devExt->DmaAdapter) {
        LogStr("NVX [OPENRM-INIT]: requesting VideoPort DMA adapter on callback thread.\n");
        ZeroMemory(&dmaDescription, sizeof(dmaDescription));
        dmaDescription.ScatterGather = TRUE;
        dmaDescription.Dma32BitAddresses = TRUE;
        dmaDescription.Dma64BitAddresses = FALSE;
        dmaDescription.MaximumLength = 0x03000000UL;
        devExt->DmaAdapter = VideoPortGetDmaAdapter(devExt, &dmaDescription);
        LogStr("NVX [OPENRM-INIT]: callback-thread DMA adapter request returned.");
        LogStr(devExt->DmaAdapter ? " success.\n" : " failure.\n");
        if (!devExt->DmaAdapter)
            return FALSE;
    }

    /* KeExpandKernelStackAndCallout is not exported by XP x86 or Windows
     * 2000. Resolve it at runtime so those kernels can load this miniport. */
    expandName.Length = (USHORT)(sizeof(expandNameBuffer) - sizeof(WCHAR));
    expandName.MaximumLength = sizeof(expandNameBuffer);
    expandName.Buffer = expandNameBuffer;
    expand = (NVX_PFN_EXPAND_KERNEL_STACK)
        MmGetSystemRoutineAddress(&expandName);
    if (expand) {
        status = expand(HwVidInitializeStackThunk, &ctx, 0xE000);
        if (status >= 0)
            return ctx.result;
        LogStr("NVX: expanded kernel stack callout failed: ");
        LogHex((ULONG)status);
        LogStr("; retrying on a system thread\n");
    } else {
        LogStr("NVX: expanded kernel stack API unavailable; using system thread\n");
    }

    /* XP/2000 do not have the expanded-stack API. Start the same synchronous
     * initialization body on a fresh system-thread stack, then wait for its
     * result. This avoids a direct import that would prevent the miniport
     * image from loading on those systems. */
    ZeroMemory(&attributes, sizeof(attributes));
    attributes.Length = sizeof(attributes);
    attributes.Attributes = 0x200; /* OBJ_KERNEL_HANDLE */
    status = PsCreateSystemThread(&thread, 0x00100000, &attributes,
        NULL, NULL, HwVidInitializeSystemThread, &ctx);
    if (status < 0) /* NT 4.0 rejects OBJ_KERNEL_HANDLE. */
        status = PsCreateSystemThread(&thread, 0x00100000, NULL,
            NULL, NULL, HwVidInitializeSystemThread, &ctx);
    if (status < 0) {
        LogStr("NVX: HwVidInitialize system thread creation failed: ");
        LogHex((ULONG)status);
        LogStr("\n");
        return FALSE;
    }
    pollInterval.QuadPart = -10000; /* one millisecond */
    while (InterlockedCompareExchange(&ctx.done, 0, 0) == 0)
        (void)KeDelayExecutionThread(0, FALSE, &pollInterval);
    (void)ZwClose(thread);
    return ctx.result;
}
#endif /* 32-bit XP stack wrapper */
#ifdef NVX_HWVID_STACK_WRAP
static BOOLEAN NTAPI HwVidInitializeBody(PVOID HwDeviceExtension) {
#else
BOOLEAN NTAPI HwVidInitialize(PVOID HwDeviceExtension) {
#endif
    PNVX_DEVICE_EXTENSION devExt = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    VP_STATUS enumStatus;

    NvxLogFlush();
    LogStr("NVX: HwVidInitialize entered, IsSecondary: ");
    LogHex(devExt->IsSecondaryDisplay);
    LogStr("\n");

#if !defined(NVX_NT31)
    /* OpenRM NvPort allocations are owned by VideoPort and require the
       adapter extension for both allocation and release. */
    if (!devExt->IsSecondaryDisplay)
        nvx_rm_port_bind(HwDeviceExtension);
    if (!devExt->IsSecondaryDisplay)
        nvx_openrm_init_os_services(&devExt->OpenRmOsServices,
                                    HwDeviceExtension);
#endif

#if !defined(NVX_NT31)
    if (devExt->IsSecondaryDisplay) {
        PNVX_DEVICE_EXTENSION prim = (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension;
        NvxInitSecondaryDisplayModes(devExt);
        LogStr("NVX [DUALVIEW]: Secondary initialized with ");
        LogHex(devExt->NumModes);
        LogStr(" modes\n");
        if (prim && prim->MonitorCount >= 2) {
            devExt->MonitorCount = 1;
            LogStr("NVX [DUALVIEW]: re-enumerating secondary children\n");
            enumStatus = VideoPortEnumerateChildren(HwDeviceExtension, NULL);
            LogStr("NVX [DUALVIEW]: secondary VideoPortEnumerateChildren status=");
            LogHex(enumStatus);
            LogStr("\n");
        }
        NvxLogFlush();
        return TRUE;
    }
#endif

#if defined(NVX_NT31)
    /* NT 3.1's BIOS low-memory mapping is available in CSRSS. Defer VBE
     * discovery and OpenRM attach to the first mode-query IOCTL, when VBE
     * identifies the NVIDIA PCI function that owns scanout. */
    LogStr("NVX [NT31]: deferring VBE discovery until the display DDI queries modes.\n");
    LogStr("NVX [OPENRM]: attach deferred until NT 3.1 VBE selects the scanout adapter.\n");
    NvxLogFlush();
    return TRUE;
#elif defined(__VXDKERNEL__) || !defined(_WIN64)
    /*
     * On 32-bit Windows XP, INT10 real-mode services via HAL/BIOS corrupt
     * kernel mode or fail on modern UEFI/PCI GPUs. Bypass VBE and expose the
     * driver's generic native display modes.
     */
    LogStr("NVX [NATIVE]: Native display modes selected (VBE bypassed)\n");
    NvxInitPrimaryDisplayModes(devExt);
#else
    /* Read real-mode information through VideoPort's INT10 service.
       If VBE INT10 is unavailable, or if VBE only reports low/standard modes (<=1080p)
       while the display or hardware supports higher native resolutions (such as 1440p/4K),
       upgrade to the driver's native display modes so higher resolutions remain available. */
    if (!NvxVbeInitialize(HwDeviceExtension)) {
        LogStr("NVX [VBE]: VBE INT10 unavailable or rejected; falling back directly to native primary display modes.\n");
        NvxInitPrimaryDisplayModes(devExt);
    } else {
        /* Check if VBE max resolution is below 1440p (e.g. 1080p). If so, replace with full native/DMT modes */
        ULONG maxVbeW = 0, maxVbeH = 0;
        for (ULONG vi = 0; vi < devExt->NumModes; vi++) {
            if (devExt->Modes[vi].VisScreenWidth > maxVbeW) {
                maxVbeW = devExt->Modes[vi].VisScreenWidth;
                maxVbeH = devExt->Modes[vi].VisScreenHeight;
            }
        }
        if (devExt->NumModes <= 4 || maxVbeW < 2560) {
            LogStr("NVX [NATIVE]: VBE capped at ");
            LogHex(maxVbeW); LogStr("x"); LogHex(maxVbeH);
            LogStr("; upgrading primary head to full native/DMT modes (up to 2560x1440/4K)\n");
            devExt->NumModes = 0;
            NvxInitPrimaryDisplayModes(devExt);
        }
    }
#endif

    if (devExt->PhysicalBar0.QuadPart != 0 && devExt->Bar0Length != 0) {
        devExt->Bar0MmioVirtual = VideoPortGetDeviceBase(
            HwDeviceExtension,
            devExt->PhysicalBar0,
            devExt->Bar0Length,
            FALSE
        );
        LogStr("NVX: VideoPortGetDeviceBase BAR0 Virtual: ");
        LogHex((unsigned long long)devExt->Bar0MmioVirtual);
        LogStr("\n");

        if (devExt->Bar0MmioVirtual) {
            ULONG pmcBoot0 = VideoPortReadRegisterUlong((PULONG)devExt->Bar0MmioVirtual);
            devExt->PmcBoot0=pmcBoot0;
            devExt->Chipset=Nvx3dChipsetFromBoot0(pmcBoot0);
            LogStr("NVX: NV_PMC_BOOT_0 (GPU Arch): 0x");
            LogHex(pmcBoot0);
            LogStr(" chipset=0x");LogHex(devExt->Chipset);LogStr("\n");
        }

#if defined(__VXDKERNEL__)
        LogStr("NVX [OPENRM]: Win98 VxD defers upstream RM attach until Init_Complete loads firmware.\n");
#else
        {
            NV_STATUS rmStatus;
            /* RM's GPU_TIMEOUT_DEFAULT includes elapsed time across the
             * initialization stack. Preserve all messages in the resident
             * ring, but keep synchronous filesystem I/O outside that stack. */
            __sync_fetch_and_add(&g_LogDeferFlush, 1);
            rmStatus = nvx_openrm_attach_gpu(devExt);
#if NVX_TRACE_FUNCTIONS
            /* Drain compact function records into the resident text ring
             * while disk I/O is still deferred. The next ordinary log flush
             * persists them after the timed OpenRM attach has returned. */
            NvxDumpFunctionTrace();
#endif
            __sync_fetch_and_sub(&g_LogDeferFlush, 1);
            LogStr("NVX [OPENRM]: upstream adapter initialization status=");
            LogHex(rmStatus);
            LogStr("\n");
            if (rmStatus != NV_OK) {
                NvxLogFlush();
                return FALSE;
            }
            /* Use upstream NVKMS' kernel API over the OpenRM instance for
             * connector/mode ownership. Keep miniport initialization alive
             * if its OS shim cannot initialize NVKMS yet, so the current
             * diagnostic scanout path remains available during bring-up. */
            if (!nvx_nvkms_attach(devExt)) {
                LogStr("NVX [NVKMS]: upstream display attach unavailable; retaining diagnostic display path.\n");
            }
            NvxOpenRmDiscoverDisplays(HwDeviceExtension);
            if (devExt->MonitorCount >= 2)
                (void)NvxCreateSecondaryDisplay(devExt);
            if (devExt->SecondaryDeviceExtension) {
                PNVX_DEVICE_EXTENSION sec =
                    (PNVX_DEVICE_EXTENSION)devExt->SecondaryDeviceExtension;
                sec->NumModes = 0;
                if (devExt->MonitorCount >= 2) {
                    sec->MonitorCount = 1;
                    sec->MonitorIds[0] = devExt->MonitorIds[1];
                    sec->MonitorEdidBytes[0] = devExt->MonitorEdidBytes[1];
                    sec->MonitorTiming[0] = devExt->MonitorTiming[1];
                    sec->MonitorModeCount[0] = devExt->MonitorModeCount[1];
                    VideoPortMoveMemory(sec->MonitorModes[0], devExt->MonitorModes[1],
                        sizeof(sec->MonitorModes[0]));
                    sec->MonitorSor[0] = devExt->MonitorSor[1];
                    sec->MonitorProtocol[0] = devExt->MonitorProtocol[1];
                    sec->MonitorDpMaxLinkRate[0] = devExt->MonitorDpMaxLinkRate[1];
                    sec->MonitorDpLaneCount[0] = devExt->MonitorDpLaneCount[1];
                    VideoPortMoveMemory(sec->MonitorEdid[0],
                        devExt->MonitorEdid[1], sizeof(sec->MonitorEdid[0]));
                    NvxInitSecondaryDisplayModes(sec);
                } else {
                    sec->MonitorCount = 0;
                }
            }
            devExt->NumModes = 0;
            devExt->CurrentModeIndex = 0;
            NvxInitPrimaryDisplayModes(devExt);
            if (devExt->MonitorTiming[0].hActive < 640 ||
                devExt->MonitorTiming[0].vActive < 480) {
                devExt->NumModes = 0;
                LogStr("NVX [OPENRM]: no usable EDID detailed timing; no native mode advertised.\n");
            } else {
                LogStr("NVX [OPENRM]: EDID DTD/CTA progressive mode count=");
                LogHex(devExt->NumModes);
                LogStr(" (modes are filtered by the current DP/SOR rate ceiling).\n");
                NvxAppendNvkmsModepoolModes(devExt);
                NvxAppendHighColorModes(devExt);
            }
        }
#endif
    }

    LogStr("NVX [GSP-STATE]: after-init fwsec_frts=");
    LogHex(devExt->FwsecFrtsReady);
    LogStr(" boot_verified=");LogHex(devExt->GspBootVerified);
    LogStr(" initialized=");LogHex(devExt->GspInitialized);
    LogStr(" copy_verified=");LogHex(devExt->GspCopyVerified);
    LogStr(" channel_faulted=");LogHex(devExt->GspChannelFaulted);
    LogStr(" fb_layout=");LogHex(devExt->GspFbLayoutValid);
    LogStr(" scanout_mapped=");LogHex(devExt->GspScanoutMapped);
    LogStr(" gpu_va=");LogHex(devExt->GspVramGpuVa);LogStr("\n");

    /* Match the working order: BIOS selects the primary desktop mode
       before creating native channels.
       Initializing here lets the later VBE modeset overwrite live state. */
    if (devExt->GspCopyVerified)
        LogStr("NVX [NATIVE]: channel initialization deferred until after primary BIOS modeset.\n");

    /* Connector/EDID discovery runs after VideoPort's initial PnP child query.
       Ask XP to enumerate again now that MonitorCount and EDIDs are populated. */
    if (devExt->MonitorCount) {
        LogStr("NVX [DISPLAY]: re-enumerating children after discovery; count=");
        LogHex(devExt->MonitorCount);
        LogStr("\n");
        enumStatus=VideoPortEnumerateChildren(HwDeviceExtension,NULL);
        LogStr("NVX [DISPLAY]: VideoPortEnumerateChildren status=");
        LogHex(enumStatus);
        LogStr("\n");
        if (devExt->SecondaryDeviceExtension && devExt->MonitorCount >= 2) {
            PNVX_DEVICE_EXTENSION sec = (PNVX_DEVICE_EXTENSION)devExt->SecondaryDeviceExtension;
            sec->MonitorCount = 1;
            LogStr("NVX [DUALVIEW]: re-enumerating secondary children from primary init\n");
            enumStatus = VideoPortEnumerateChildren(devExt->SecondaryDeviceExtension, NULL);
            LogStr("NVX [DUALVIEW]: secondary VideoPortEnumerateChildren status=");
            LogHex(enumStatus);
            LogStr("\n");
        }
    }

    if (!devExt->IsSecondaryDisplay && !devExt->BatchScratchBuffer) {
        devExt->BatchScratchBytes = (ULONG)(NVX_3D_MAX_BATCH_BYTES +
            NVX_3D_MAX_BATCH_BUFFERS * sizeof(NVX_3D_ALLOC_BUFFER) + 1024U);
        devExt->BatchScratchBuffer = VideoPortAllocatePool(devExt, VpNonPagedPool,
            devExt->BatchScratchBytes, 0x4258564eUL);
        if (devExt->BatchScratchBuffer) {
            VideoPortZeroMemory(devExt->BatchScratchBuffer, devExt->BatchScratchBytes);
            LogStr("NVX [3D]: preallocated BatchScratchBuffer bytes=");
            LogHex(devExt->BatchScratchBytes);LogStr("\n");
        }
    }

    LogStr("NVX: HwVidInitialize returning TRUE\n");
    NvxLogFlush();
    return TRUE;
}

static volatile ULONG g_Nvx3dBufferLock=0;
static volatile LONG g_Nvx3dProcessContextLogged=0;
static volatile LONG g_Nvx3dCapsLogged=0;
static ULONG g_Nvx3dSessionSeed=0;
static ULONG g_Nvx3dSessionSequence=0;
static volatile ULONG g_NvxOpenRmObjectHandle=0xE0000000UL;
static BOOLEAN Nvx3dLockBuffers(VOID);
static VOID Nvx3dUnlockBuffers(VOID);
static PNVX_3D_USER_BUFFER_ENTRY Nvx3dFindBuffer(
    PNVX_DEVICE_EXTENSION engine, ULONG64 id);

typedef struct _NVX_OPENRM_CLIENT_HANDLES {
    ULONG Client;
    ULONG Device;
    ULONG Subdevice;
    ULONG VaSpace;
} NVX_OPENRM_CLIENT_HANDLES;

static BOOLEAN Nvx3dOpenRmFreeHandle(ULONG client, ULONG parent,
    ULONG object);

static BOOLEAN Nvx3dGetOpenRmClientLocked(PNVX_DEVICE_EXTENSION engine,
    ULONG64 token, NVX_OPENRM_CLIENT_HANDLES *handles)
{
    ULONG i;
    if (!engine || !token || !handles) return FALSE;
    for (i=0; i<NVX_3D_CLIENT_SESSION_SLOTS; ++i) {
        NVX_3D_CLIENT_SESSION_ENTRY *session=&engine->Nvx3dClientSessions[i];
        if (session->ClientToken==token &&
            session->OpenRmClientHandle && session->OpenRmDeviceHandle &&
            session->OpenRmSubdeviceHandle && session->OpenRmVaSpaceHandle) {
            handles->Client=session->OpenRmClientHandle;
            handles->Device=session->OpenRmDeviceHandle;
            handles->Subdevice=session->OpenRmSubdeviceHandle;
            handles->VaSpace=session->OpenRmVaSpaceHandle;
            return TRUE;
        }
    }
    if (engine->OpenRmLifecycleState && engine->GspClientHandle &&
        engine->GspDeviceHandle && engine->GspSubdeviceHandle) {
        handles->Client=engine->GspClientHandle;
        handles->Device=engine->GspDeviceHandle;
        handles->Subdevice=engine->GspSubdeviceHandle;
        handles->VaSpace=engine->GspVaSpaceHandle;
        return TRUE;
    }
    return FALSE;
}

/* A buffer's RM memory handle belongs to the RM client of the session that
 * allocated it; map/unmap through that client, not the engine's boot client. */
#if defined(NVX_OPENRM_OS_WIN98)
static ULONG g_CopyN[3],g_CopyB[3],g_CopyTick;
static ULONG g_BufAllocGart,g_BufAllocVram,g_BufFreeOk,g_BufFreeFail;
static ULONGLONG g_BufAllocBytes[2];
static ULONG g_BufCensusTick;
static VOID NvxCopyStat(ULONG k,ULONG bytes){
    g_CopyN[k]++;g_CopyB[k]+=bytes;
    if((++g_CopyTick&255)==0){
        LogStr("NVX [COPYSTAT]: spans n=");LogHex(g_CopyN[0]);LogStr(" B=");LogHex(g_CopyB[0]);
        LogStr(" up n=");LogHex(g_CopyN[1]);LogStr(" B=");LogHex(g_CopyB[1]);
        LogStr(" down n=");LogHex(g_CopyN[2]);LogStr(" B=");LogHex(g_CopyB[2]);LogStr("\n");
        LogStr("NVX [BUFSTAT]: alloc gart n=");LogHex(g_BufAllocGart);
        LogStr(" B=");LogHex(g_BufAllocBytes[0]);
        LogStr(" vram n=");LogHex(g_BufAllocVram);
        LogStr(" B=");LogHex(g_BufAllocBytes[1]);
        LogStr(" free ok=");LogHex(g_BufFreeOk);
        LogStr(" fail=");LogHex(g_BufFreeFail);LogStr("\n");
    }
}

static VOID NvxBufCensus(PNVX_DEVICE_EXTENSION engine,const char *why){
    ULONG j,live=0,pend=0,busy=0,infl=0,cop=0,gn=0,vn=0,clients=0,small=0;
    ULONGLONG gb=0,vb=0;ULONG64 tok[8];ULONG nt=0,k;
    if(!engine||!Nvx3dLockBuffers()) return;
    for(j=0;j<NVX_3D_USER_BUFFER_SLOTS;j++){
        NVX_3D_USER_BUFFER_ENTRY *e=&engine->Nvx3dBuffers[j];
        if(!e->Id) continue;
        live++;
        if(e->PendingFree) pend++;
        if(e->Busy) busy++;
        if(e->InFlightRefs) infl++;
        if(e->CopyRefs) cop++;
        if(e->Bytes<=0x1000) small++;
        if(e->Usage&NVX_3D_USAGE_GART_BUFFER){gn++;gb+=e->Bytes;}else{vn++;vb+=e->Bytes;}
        for(k=0;k<nt;k++) if(tok[k]==e->ClientToken) break;
        if(k==nt){ if(nt<8) tok[nt++]=e->ClientToken; clients++; }
    }
    Nvx3dUnlockBuffers();
    LogStr("NVX [BUFCENSUS]: ");LogStr(why);
    LogStr(" live=");LogHex(live);LogStr(" gart n=");LogHex(gn);LogStr(" B=");LogHex((ULONG)(gb>>10));
    LogStr("K vram n=");LogHex(vn);LogStr(" B=");LogHex((ULONG)(vb>>10));
    LogStr("K pendfree=");LogHex(pend);LogStr(" busy=");LogHex(busy);
    LogStr(" inflight=");LogHex(infl);LogStr(" copyrefs=");LogHex(cop);
    LogStr(" le4k=");LogHex(small);LogStr(" clients=");LogHex(clients);LogStr("\n");
}

#define NVX_COPYSTAT(k,b) NvxCopyStat(k,b)
#define NVX_BUFCENSUS(e,w) do{ if((++g_BufCensusTick&511)==0) NvxBufCensus(e,w); }while(0)
#define NVX_BUFCENSUS_FAIL(e) do{ static ULONG f; if((f++&31)==0) NvxBufCensus(e,"allocfail"); }while(0)
#define NVX_BUFSTAT_ALLOC(u,b) do{ if((u)&NVX_3D_USAGE_GART_BUFFER){g_BufAllocGart++;g_BufAllocBytes[0]+=(b);}else{g_BufAllocVram++;g_BufAllocBytes[1]+=(b);} }while(0)
#define NVX_BUFSTAT_FREE(ok) do{ if(ok) g_BufFreeOk++; else g_BufFreeFail++; }while(0)
#else
#define NVX_COPYSTAT(k,b) ((void)0)
#define NVX_BUFSTAT_ALLOC(u,b) ((void)0)
#define NVX_BUFSTAT_FREE(ok) ((void)0)
#define NVX_BUFCENSUS(e,w) ((void)0)
#define NVX_BUFCENSUS_FAIL(e) ((void)0)
#endif
static VOID Nvx3dBufferRmHandles(PNVX_DEVICE_EXTENSION engine,
    ULONG64 token, ULONG *client, ULONG *subdevice)
{
    NVX_OPENRM_CLIENT_HANDLES h;
    *client=engine->GspClientHandle;
    *subdevice=engine->GspSubdeviceHandle;
#if defined(NVX_OPENRM_OS_WIN98)
    /* Win98 buffers live in the session's RM client. On XP the kernel maps
       through the boot client; using the (user-privilege) session client
       there broke render-target readback (x86 Nine access violation). */
    if(Nvx3dLockBuffers()) {
        if(Nvx3dGetOpenRmClientLocked(engine,token,&h)) {
            *client=h.Client;*subdevice=h.Subdevice;
        }
        Nvx3dUnlockBuffers();
    }
#else
    (void)h;(void)token;
#endif
}

BOOLEAN Nvx3dOpenRmGetSessionHandles(PVOID HwDeviceExtension,
    ULONG64 token, ULONG *clientHandle, ULONG *deviceHandle,
    ULONG *subdeviceHandle, ULONG *vaSpaceHandle)
{
    NVX_OPENRM_CLIENT_HANDLES client;
    PNVX_DEVICE_EXTENSION engine = HwDeviceExtension;
    BOOLEAN locked;

    if (!engine || !engine->OpenRmGpuStateReady || !token ||
        !clientHandle || !deviceHandle ||
        !subdeviceHandle || !vaSpaceHandle)
        return FALSE;
    locked = Nvx3dLockBuffers();
    if (!locked)
        return FALSE;
    if (!Nvx3dGetOpenRmClientLocked(engine, token, &client)) {
        Nvx3dUnlockBuffers();
        return FALSE;
    }
    Nvx3dUnlockBuffers();
    *clientHandle = client.Client;
    *deviceHandle = client.Device;
    *subdeviceHandle = client.Subdevice;
    *vaSpaceHandle = client.VaSpace;
    return client.Subdevice != 0;
}

/* Keep object ownership in the RM client already bound to this XP graphics
 * session. Channel adapters use these wrappers instead of opening another RM
 * root or tunneling alloc/control/free back through handwritten GSP RPC. */
BOOLEAN Nvx3dOpenRmAllocObject(PVOID HwDeviceExtension, ULONG64 token,
    ULONG parent, ULONG object,
    ULONG classId, PVOID parameters, ULONG parametersSize)
{
    NVX_OPENRM_CLIENT_HANDLES client;
    NVOS21_PARAMETERS api;
    PNVX_DEVICE_EXTENSION engine = HwDeviceExtension;
    BOOLEAN locked;

    if (!engine || !token || !object || !classId ||
        (parametersSize && !parameters))
        return FALSE;
    locked = Nvx3dLockBuffers();
    if (!locked)
        return FALSE;
    if (!Nvx3dGetOpenRmClientLocked(engine, token, &client)) {
        Nvx3dUnlockBuffers();
        return FALSE;
    }
    Nvx3dUnlockBuffers();

    VideoPortZeroMemory(&api, sizeof(api));
    api.hRoot = client.Client;
    api.hObjectParent = parent ? parent : client.Device;
    api.hObjectNew = object;
    api.hClass = classId;
    api.pAllocParms = (NvP64)(ULONG_PTR)parameters;
    api.paramsSize = parametersSize;
    Nv04AllocKernel(&api);
    if(api.status) {
        LogStr("NVX [3D-SESSION]: RM object allocation failed class=");
        LogHex(classId);LogStr(" object=");LogHex(object);
        LogStr(" parent=");LogHex(parent);LogStr(" status=");
        LogHex(api.status);LogStr("\n");
    }
    return api.status == 0;
}

static ULONG g_Nvx3dOpenRmLastStatus;
ULONG Nvx3dOpenRmLastStatus(VOID) { return g_Nvx3dOpenRmLastStatus; }

BOOLEAN Nvx3dOpenRmControlObject(PVOID HwDeviceExtension, ULONG64 token,
    ULONG object,
    ULONG command, PVOID parameters, ULONG parametersSize)
{
    NVX_OPENRM_CLIENT_HANDLES client;
    NVOS54_PARAMETERS api;
    PNVX_DEVICE_EXTENSION engine = HwDeviceExtension;
    BOOLEAN locked;

    g_Nvx3dOpenRmLastStatus = 0;
    if (!engine || !token || !object || !command || !parameters ||
        !parametersSize)
        return FALSE;
    locked = Nvx3dLockBuffers();
    if (!locked)
        return FALSE;
    if (!Nvx3dGetOpenRmClientLocked(engine, token, &client)) {
        Nvx3dUnlockBuffers();
        return FALSE;
    }
    Nvx3dUnlockBuffers();

    VideoPortZeroMemory(&api, sizeof(api));
    api.hClient = client.Client;
    api.hObject = object;
    api.cmd = command;
    api.params = (NvP64)(ULONG_PTR)parameters;
    api.paramsSize = parametersSize;
    Nv04ControlKernel(&api);
    g_Nvx3dOpenRmLastStatus = api.status;
    if(api.status) {
        LogStr("NVX [3D-SESSION]: RM object control failed command=");
        LogHex(command);LogStr(" object=");LogHex(object);
        LogStr(" status=");LogHex(api.status);LogStr("\n");
    }
    return api.status == 0;
}

BOOLEAN Nvx3dOpenRmFilterSupportedClasses(PVOID HwDeviceExtension,
    ULONG64 token, const ULONG *candidates, ULONG candidateCount,
    ULONG *supportedClasses)
{
    ULONG client, device, subdevice, vaSpace;
    NV0080_CTRL_GPU_GET_CLASSLIST_V2_PARAMS params;
    NVOS54_PARAMETERS api;
    ULONG i, j;

    if (!candidates || !candidateCount || !supportedClasses ||
        !Nvx3dOpenRmGetSessionHandles(HwDeviceExtension, token, &client,
            &device, &subdevice, &vaSpace))
        return FALSE;
    (void)subdevice;
    (void)vaSpace;
    VideoPortZeroMemory(&params, sizeof(params));
    VideoPortZeroMemory(&api, sizeof(api));
    api.hClient = client;
    api.hObject = device;
    api.cmd = NV0080_CTRL_CMD_GPU_GET_CLASSLIST_V2;
    api.params = (NvP64)(ULONG_PTR)&params;
    api.paramsSize = sizeof(params);
    Nv04ControlKernel(&api);
    if (api.status || !params.numClasses ||
        params.numClasses > NV0080_CTRL_GPU_CLASSLIST_MAX_SIZE)
        return FALSE;
    for (i = 0; i < candidateCount; ++i) {
        supportedClasses[i] = 0;
        for (j = 0; j < params.numClasses; ++j) {
            if (candidates[i] == params.classList[j]) {
                supportedClasses[i] = candidates[i];
                break;
            }
        }
    }
    return TRUE;
}

extern int nvx_nvkms_query_fb(unsigned long long out[4]);
BOOLEAN Nvx3dOpenRmGetUserdLocation(PVOID HwDeviceExtension, ULONG64 token,
    ULONG *aperture, ULONG *attribute)
{
    ULONG client, device, subdevice, vaSpace;
    NV2080_CTRL_CMD_FIFO_GET_USERD_LOCATION_PARAMS params;
    NVOS54_PARAMETERS api;
    if (!aperture || !attribute ||
        !Nvx3dOpenRmGetSessionHandles(HwDeviceExtension, token, &client,
            &device, &subdevice, &vaSpace))
        return FALSE;
    (void)device;
    (void)vaSpace;
    VideoPortZeroMemory(&params, sizeof(params));
    VideoPortZeroMemory(&api, sizeof(api));
    api.hClient=client;
    api.hObject=subdevice;
    api.cmd=NV2080_CTRL_CMD_FIFO_GET_USERD_LOCATION;
    api.params=(NvP64)(ULONG_PTR)&params;
    api.paramsSize=sizeof(params);
    Nv04ControlKernel(&api);
    if(api.status==0x56U) {
        /* OpenRM 620 only wires NV2080_CTRL_CMD_FIFO_GET_USERD_LOCATION for
         * Turing; on Ampere/Ada USERD stays in vidmem, write-combined (the
         * answer OpenRM 535 reported for GA10x). */
        api.status=0;
        params.aperture=NV2080_CTRL_CMD_FIFO_GET_USERD_LOCATION_APERTURE_VIDMEM;
        params.attribute=NV2080_CTRL_CMD_FIFO_GET_USERD_LOCATION_ATTRIBUTE_WRITECOMBINED;
    }
    if(api.status ||
       (params.aperture!=NV2080_CTRL_CMD_FIFO_GET_USERD_LOCATION_APERTURE_SYSMEM &&
        params.aperture!=NV2080_CTRL_CMD_FIFO_GET_USERD_LOCATION_APERTURE_VIDMEM) ||
       params.attribute>NV2080_CTRL_CMD_FIFO_GET_USERD_LOCATION_ATTRIBUTE_WRITECOMBINED)
        return FALSE;
    *aperture=params.aperture;
    *attribute=params.attribute;
    return TRUE;
}

static BOOLEAN Nvx3dMapOpenRmMemoryKernel(NVOS33_PARAMETERS *api)
{
    if (!api)
        return FALSE;
    if (!NvxOpenRmBeginKernelMapOverride(api->length)) {
        api->status = 0x51U; /* NV_ERR_NO_MEMORY */
        return FALSE;
    }
    Nv04MapMemoryKernel(api);
    NvxOpenRmEndKernelMapOverride();
    return api->status == 0 && api->pLinearAddress != 0;
}



/* CPU-map an OpenRM-owned buffer for a kernel read. XP maps through the boot
   client (see Nvx3dBufferRmHandles); a session-client allocation is not
   visible there (NV_ERR_OBJECT_NOT_FOUND), so retry through its owner. */
static BOOLEAN Nvx3dMapBufferForRead(PNVX_DEVICE_EXTENSION engine,
    const NVX_3D_USER_BUFFER_ENTRY *saved, ULONG64 offset, ULONG64 length,
    NVOS33_PARAMETERS *mapCpu)
{
    ULONG rmCli, rmSub;
    VideoPortZeroMemory(mapCpu, sizeof(*mapCpu));
    Nvx3dBufferRmHandles(engine, saved->ClientToken, &rmCli, &rmSub);
    mapCpu->hClient = rmCli; mapCpu->hDevice = rmSub;
    mapCpu->hMemory = saved->RmMemoryHandle;
    mapCpu->offset = offset;
    mapCpu->length = length;
    (void)Nvx3dMapOpenRmMemoryKernel(mapCpu);
    if (mapCpu->status == NV_ERR_OBJECT_NOT_FOUND) {
        NVX_OPENRM_CLIENT_HANDLES h;
        BOOLEAN haveSession = FALSE;
        if (Nvx3dLockBuffers()) {
            haveSession = Nvx3dGetOpenRmClientLocked(engine, saved->ClientToken, &h);
            Nvx3dUnlockBuffers();
        }
        if (haveSession && h.Client) {
            mapCpu->hClient = h.Client; mapCpu->hDevice = h.Subdevice;
            mapCpu->status = 0; mapCpu->pLinearAddress = 0;
            (void)Nvx3dMapOpenRmMemoryKernel(mapCpu);
        }
    }
    return !mapCpu->status && mapCpu->pLinearAddress;
}

static VOID Nvx3dUnmapBufferForRead(const NVX_3D_USER_BUFFER_ENTRY *saved,
    const NVOS33_PARAMETERS *mapCpu)
{
    NVOS34_PARAMETERS unmapCpu;
    VideoPortZeroMemory(&unmapCpu, sizeof(unmapCpu));
    unmapCpu.hClient = mapCpu->hClient; unmapCpu.hDevice = mapCpu->hDevice;
    unmapCpu.hMemory = saved->RmMemoryHandle;
    unmapCpu.pLinearAddress = mapCpu->pLinearAddress;
    Nv04UnmapMemoryKernel(&unmapCpu);
}

BOOLEAN Nvx3dOpenRmMapKernelMemory(PVOID HwDeviceExtension, ULONG64 token,
    ULONG memoryHandle, ULONG length, PVOID *mapping)
{
    ULONG client, device, subdevice, vaSpace;
    NVOS33_PARAMETERS api;
    if(mapping) *mapping=NULL;
    if(!mapping||!memoryHandle||!length||
       !Nvx3dOpenRmGetSessionHandles(HwDeviceExtension,token,&client,&device,
            &subdevice,&vaSpace))
        return FALSE;
    (void)subdevice;
    (void)vaSpace;
    VideoPortZeroMemory(&api,sizeof(api));
    api.hClient=client;
    api.hDevice=device;
    api.hMemory=memoryHandle;
    api.length=length;
    api.flags=DRF_DEF(OS33,_FLAGS,_ACCESS,_WRITE_ONLY);
    if(!Nvx3dMapOpenRmMemoryKernel(&api)) return FALSE;
    *mapping=(PVOID)(ULONG_PTR)api.pLinearAddress;
    return TRUE;
}

BOOLEAN Nvx3dOpenRmUnmapKernelMemory(PVOID HwDeviceExtension, ULONG64 token,
    ULONG memoryHandle, PVOID mapping)
{
    ULONG client, device, subdevice, vaSpace;
    NVOS34_PARAMETERS api;
    if(!memoryHandle||!mapping||
       !Nvx3dOpenRmGetSessionHandles(HwDeviceExtension,token,&client,&device,
            &subdevice,&vaSpace))
        return FALSE;
    (void)subdevice;
    (void)vaSpace;
    VideoPortZeroMemory(&api,sizeof(api));
    api.hClient=client;
    api.hDevice=device;
    api.hMemory=memoryHandle;
    api.pLinearAddress=(NvP64)(ULONG_PTR)mapping;
    Nv04UnmapMemoryKernel(&api);
    return api.status==0;
}

BOOLEAN Nvx3dOpenRmFreeObject(PVOID HwDeviceExtension, ULONG64 token,
    ULONG parent, ULONG object)
{
    NVX_OPENRM_CLIENT_HANDLES client;
    PNVX_DEVICE_EXTENSION engine = HwDeviceExtension;
    BOOLEAN locked;

    g_Nvx3dOpenRmLastStatus = 0;
    if (!engine || !token || !object)
        return FALSE;
    locked = Nvx3dLockBuffers();
    if (!locked)
        return FALSE;
    if (!Nvx3dGetOpenRmClientLocked(engine, token, &client)) {
        Nvx3dUnlockBuffers();
        return FALSE;
    }
    Nvx3dUnlockBuffers();
    return Nvx3dOpenRmFreeHandle(client.Client,
        parent ? parent : client.Device, object);
}

static BOOLEAN Nvx3dOpenRmFreeHandle(ULONG client, ULONG parent, ULONG object)
{
    NVOS00_PARAMETERS api;
    if (!client || !object) return FALSE;
    VideoPortZeroMemory(&api,sizeof(api));
    api.hRoot=client;
    api.hObjectParent=parent;
    api.hObjectOld=object;
    Nv01FreeKernel(&api);
    g_Nvx3dOpenRmLastStatus = api.status;
    return api.status==0;
}

static BOOLEAN Nvx3dOpenRmMapUserMemory(ULONG client, ULONG device,
    ULONG memory, ULONG bytes, PVOID *address)
{
    NVOS33_PARAMETERS api;
    if (address) *address=NULL;
    if (!client || !device || !memory || !bytes || !address) return FALSE;
    VideoPortZeroMemory(&api,sizeof(api));
    api.hClient=client;
    api.hDevice=device;
    api.hMemory=memory;
    api.length=bytes;
    api.flags=DRF_DEF(OS33,_FLAGS,_MEM_SPACE,_USER);
    /* This runs in the video miniport, which owns the RM call as a kernel
       client. The returned mapping is a process VA only when the OS mapping
       service supports it; the current XP path uses the MDL fallback below. */
    Nv04MapMemoryKernel(&api);
    if (api.status || !api.pLinearAddress) {
        static ULONG s_mapUserFailCount = 0;
        if (s_mapUserFailCount < 64U) {
            s_mapUserFailCount++;
            LogStr("NVX [OPENRM-MAPUSER]: failed st="); LogHex(api.status);
            LogStr(" dev="); LogHex(device); LogStr(" mem="); LogHex(memory);
            LogStr(" bytes="); LogHex(bytes); LogStr("\n");
        }
        return FALSE;
    }
    *address=(PVOID)(ULONG_PTR)api.pLinearAddress;
    return TRUE;
}

static BOOLEAN Nvx3dOpenRmUnmapUserMemory(ULONG client, ULONG device,
    ULONG memory, PVOID address)
{
    NVOS34_PARAMETERS api;
    if (!client || !device || !memory || !address) return FALSE;
    VideoPortZeroMemory(&api,sizeof(api));
    api.hClient=client;
    api.hDevice=device;
    api.hMemory=memory;
    api.pLinearAddress=(NvP64)(ULONG_PTR)address;
    Nv04UnmapMemoryKernel(&api);
    return api.status==0;
}

static BOOLEAN Nvx3dEnsureKernelGartAlias(PNVX_DEVICE_EXTENSION engine,
    const NVX_3D_USER_BUFFER_ENTRY *saved, ULONG64 *kernelGpuVa)
{
    NVX_OPENRM_CLIENT_HANDLES rmClient;
    NVOS55_PARAMETERS dup;
    NV_MEMORY_ALLOCATION_PARAMS virtAlloc;
    NVOS21_PARAMETERS api;
    NVOS46_PARAMETERS mapDma;
    ULONG dupMem, dupVa;
    ULONG64 mappedVa = 0;
    BOOLEAN haveClient = FALSE;

    if (!engine || !saved || !kernelGpuVa)
        return FALSE;
    if (saved->RmKernelGpuVa) {
        *kernelGpuVa = saved->RmKernelGpuVa;
        return TRUE;
    }
    if (!engine->OpenRmLifecycleState || !engine->GspClientHandle ||
        !engine->GspDeviceHandle || !engine->GspVaSpaceHandle ||
        !saved->RmApiOwned || !saved->RmMemoryHandle || !saved->Bytes)
        return FALSE;

    if (Nvx3dLockBuffers()) {
        haveClient = Nvx3dGetOpenRmClientLocked(engine, saved->ClientToken, &rmClient);
        Nvx3dUnlockBuffers();
    }
    if (!haveClient || !rmClient.Client ||
        rmClient.Client == engine->GspClientHandle) {
        static ULONG aliasSameLog;
        if (aliasSameLog++ < 8U) {
            LogStr("NVX [PRESENT-ALIAS]: no alias needed id="); LogHex(saved->Id);
            LogStr(" haveClient="); LogHex(haveClient);
            LogStr(" client="); LogHex(haveClient ? rmClient.Client : 0);
            LogStr(" boot="); LogHex(engine->GspClientHandle); LogStr("\n");
        }
        *kernelGpuVa = saved->GpuVa;
        return saved->GpuVa != 0;
    }

    dupMem = 0x7A000000U | ((ULONG)saved->Id & 0x01ffffffU);
    dupVa  = 0x7C000000U | ((ULONG)saved->Id & 0x01ffffffU);

    VideoPortZeroMemory(&dup, sizeof(dup));
    dup.hClient = engine->GspClientHandle;
    dup.hParent = engine->GspDeviceHandle;
    dup.hObject = dupMem;
    dup.hClientSrc = rmClient.Client;
    dup.hObjectSrc = saved->RmMemoryHandle;
    Nv04DupObjectKernel(&dup);
    if (dup.status) {
        LogStr("NVX [PRESENT-ALIAS]: DupObject failed st="); LogHex(dup.status);
        LogStr(" id="); LogHex(saved->Id); LogStr("\n");
        return FALSE;
    }

    VideoPortZeroMemory(&virtAlloc, sizeof(virtAlloc));
    virtAlloc.owner = HEAP_OWNER_RM_KERNEL_CLIENT;
    virtAlloc.type = NVOS32_TYPE_IMAGE;
    virtAlloc.size = saved->Bytes;
    /* 64 KiB minimum: the boot-channel C797 clear needs a 64 KiB-aligned
       color target, and larger alignment is harmless for CE copies. */
    virtAlloc.alignment = saved->Alignment >= 0x10000U ? saved->Alignment : 0x10000U;
    virtAlloc.attr = (NVOS32_ATTR_PAGE_SIZE_4KB << 23) |
                     (NVOS32_ATTR_LOCATION_PCI << 25) |
                     (NVOS32_ATTR_PHYSICALITY_NONCONTIGUOUS << 27);
    virtAlloc.flags = NVOS32_ALLOC_FLAGS_VIRTUAL |
                      NVOS32_ALLOC_FLAGS_ALIGNMENT_FORCE;
    virtAlloc.hVASpace = engine->GspVaSpaceHandle;
    VideoPortZeroMemory(&api, sizeof(api));
    api.hRoot = engine->GspClientHandle;
    api.hObjectParent = engine->GspDeviceHandle;
    api.hObjectNew = dupVa;
    api.hClass = NV50_MEMORY_VIRTUAL;
    api.pAllocParms = (NvP64)(ULONG_PTR)&virtAlloc;
    api.paramsSize = sizeof(virtAlloc);
    Nv04AllocKernel(&api);
    if (api.status || !virtAlloc.size) {
        LogStr("NVX [PRESENT-ALIAS]: virt alloc failed st="); LogHex(api.status);
        LogStr(" id="); LogHex(saved->Id); LogStr("\n");
        (void)Nvx3dOpenRmFreeHandle(engine->GspClientHandle,
                                    engine->GspDeviceHandle, dupMem);
        return FALSE;
    }

    VideoPortZeroMemory(&mapDma, sizeof(mapDma));
    mapDma.hClient = engine->GspClientHandle;
    mapDma.hDevice = engine->GspDeviceHandle;
    mapDma.hDma = dupVa;
    mapDma.hMemory = dupMem;
    mapDma.length = saved->Bytes;
    mapDma.flags = (NVOS46_FLAGS_PAGE_SIZE_4KB << 8) |
                   (NVOS46_FLAGS_DMA_OFFSET_FIXED_TRUE << 15);
    mapDma.dmaOffset = virtAlloc.offset;
    Nv04MapMemoryDmaKernel(&mapDma);
    if (mapDma.status || !mapDma.dmaOffset) {
        LogStr("NVX [PRESENT-ALIAS]: mapDma failed st="); LogHex(mapDma.status);
        LogStr(" id="); LogHex(saved->Id); LogStr("\n");
        (void)Nvx3dOpenRmFreeHandle(engine->GspClientHandle,
                                    engine->GspDeviceHandle, dupVa);
        (void)Nvx3dOpenRmFreeHandle(engine->GspClientHandle,
                                    engine->GspDeviceHandle, dupMem);
        return FALSE;
    }

    mappedVa = mapDma.dmaOffset;
    if (Nvx3dLockBuffers()) {
        PNVX_3D_USER_BUFFER_ENTRY entry = Nvx3dFindBuffer(engine, saved->Id);
        if (entry && entry->RmMemoryHandle == saved->RmMemoryHandle) {
            entry->RmKernelMemHandle = dupMem;
            entry->RmKernelVaHandle = dupVa;
            entry->RmKernelGpuVa = mappedVa;
        }
        Nvx3dUnlockBuffers();
    }
    LogStr("NVX [PRESENT-ALIAS]: mapped CE alias id="); LogHex(saved->Id);
    LogStr(" srcVa="); LogHex(saved->GpuVa);
    LogStr(" kernelVa="); LogHex(mappedVa);
    LogStr(" bytes="); LogHex(saved->Bytes); LogStr("\n");
    *kernelGpuVa = mappedVa;
    return TRUE;
}

/* Allocate the GPU mapping through RM while retaining the existing BO table
 * entry, client ownership, and retirement accounting. OpenRM's system-memory
 * allocator reaches NvxMdlAllocateRmBacking in the XP OS layer, so this path
 * reuses the driver's tested MDL/PFN and process-mapping contracts. */
static BOOLEAN Nvx3dAllocateOpenRmSystemBuffer(
    PNVX_DEVICE_EXTENSION engine, NVX_3D_ALLOC_BUFFER *request, ULONG slot)
{
    NVX_3D_USER_BUFFER_ENTRY *entry;
    NVX_OPENRM_CLIENT_HANDLES client;
    NV_MEMORY_ALLOCATION_PARAMS virtualAlloc, physicalAlloc;
    NVOS21_PARAMETERS api;
    NVOS46_PARAMETERS mapDma;
    NVOS33_PARAMETERS mapCpu;
    ULONG64 id, gpuVa=0;
    ULONG memoryHandle=0, vaHandle=0, next;
    PVOID systemAddress=NULL;

    if (!Nvx3dGetOpenRmClientLocked(engine,request->ClientToken,&client))
        return FALSE;
    id=++engine->Nvx3dNextBufferId;
    if (!id) id=++engine->Nvx3dNextBufferId;
    entry=&engine->Nvx3dBuffers[slot];
    VideoPortZeroMemory(entry,sizeof(*entry));
    entry->Id=id;
    entry->Bytes=request->Bytes;
    entry->Usage=NVX_3D_USAGE_GART_BUFFER;
    entry->RequestUsage=request->Usage;
    entry->Alignment=request->Alignment;
    entry->Busy=TRUE;
    Nvx3dUnlockBuffers();

    /* RM object handles belong to this RM client. Keep them in a high range
     * separate from the small, automatically generated user object handles. */
    next=__sync_add_and_fetch(&g_NvxOpenRmObjectHandle,2UL);
    if (!next || next>0xFFFFFFFDU) {
        __sync_lock_test_and_set(&g_NvxOpenRmObjectHandle,0xE0000000UL);
        next=0xE0000002UL;
    }
    memoryHandle=next;
    vaHandle=next+1UL;

    VideoPortZeroMemory(&virtualAlloc,sizeof(virtualAlloc));
    virtualAlloc.owner=HEAP_OWNER_RM_CLIENT_GENERIC;
    virtualAlloc.type=NVOS32_TYPE_IMAGE;
    virtualAlloc.size=request->Bytes;
    virtualAlloc.alignment=request->Alignment;
    virtualAlloc.attr=(NVOS32_ATTR_PAGE_SIZE_4KB<<23) |
        (NVOS32_ATTR_LOCATION_PCI<<25) |
        (NVOS32_ATTR_PHYSICALITY_NONCONTIGUOUS<<27);
    virtualAlloc.flags=NVOS32_ALLOC_FLAGS_VIRTUAL |
        NVOS32_ALLOC_FLAGS_ALIGNMENT_FORCE;
    virtualAlloc.hVASpace=client.VaSpace;
    VideoPortZeroMemory(&api,sizeof(api));
    api.hRoot=client.Client;
    api.hObjectParent=client.Device;
    api.hObjectNew=vaHandle;
    api.hClass=NV50_MEMORY_VIRTUAL;
    api.pAllocParms=(NvP64)(ULONG_PTR)&virtualAlloc;
    api.paramsSize=sizeof(virtualAlloc);
    Nv04AllocKernel(&api);
    if (api.status || !virtualAlloc.size) { LogStr("NVX [OPENRM-SYS]: virt failed st="); LogHex(api.status); LogStr("\n"); goto done; }

    VideoPortZeroMemory(&physicalAlloc,sizeof(physicalAlloc));
    physicalAlloc.owner=HEAP_OWNER_RM_CLIENT_GENERIC;
    physicalAlloc.type=NVOS32_TYPE_IMAGE;
    physicalAlloc.size=request->Bytes;
    physicalAlloc.alignment=request->Alignment;
    physicalAlloc.attr=(NVOS32_ATTR_PAGE_SIZE_4KB<<23) |
        (NVOS32_ATTR_LOCATION_PCI<<25) |
        (NVOS32_ATTR_PHYSICALITY_NONCONTIGUOUS<<27) |
        (NVOS32_ATTR_COHERENCY_WRITE_COMBINE<<29);
    VideoPortZeroMemory(&api,sizeof(api));
    api.hRoot=client.Client;
    api.hObjectParent=client.Device;
    api.hObjectNew=memoryHandle;
    api.hClass=NV01_MEMORY_SYSTEM;
    api.pAllocParms=(NvP64)(ULONG_PTR)&physicalAlloc;
    api.paramsSize=sizeof(physicalAlloc);
    Nv04AllocKernel(&api);
    if (api.status || !physicalAlloc.size) { LogStr("NVX [OPENRM-SYS]: phys failed st="); LogHex(api.status); LogStr("\n"); goto done; }

    VideoPortZeroMemory(&mapDma,sizeof(mapDma));
    mapDma.hClient=client.Client;
    mapDma.hDevice=client.Device;
    mapDma.hDma=vaHandle;
    mapDma.hMemory=memoryHandle;
    mapDma.length=request->Bytes;
    mapDma.flags=(NVOS46_FLAGS_PAGE_SIZE_4KB<<8) |
        (NVOS46_FLAGS_DMA_OFFSET_FIXED_TRUE<<15);
    mapDma.dmaOffset=virtualAlloc.offset;
    Nv04MapMemoryDmaKernel(&mapDma);
    if (mapDma.status) { LogStr("NVX [OPENRM-SYS]: mapDma failed st="); LogHex(mapDma.status); LogStr("\n"); goto done; }
    gpuVa=mapDma.dmaOffset;
    if (!gpuVa || gpuVa>~0ULL-request->Bytes) goto done;
    if(request->Bytes>=NVX_GR_CLIENT_BACKING_BYTES) {
        LogStr("NVX [OPENRM-CHANNEL-BACKING]: memory=");LogHex(memoryHandle);
        LogStr(" bytes=");LogHex(request->Bytes);LogStr(" gpuVa=");
        LogHex(gpuVa);LogStr(" virtualAttr=");LogHex(virtualAlloc.attr);
        LogStr(" physicalAttr=");LogHex(physicalAlloc.attr);
        LogStr(" pageAlignment=");LogHex(request->Alignment);LogStr("\n");
    }

    VideoPortZeroMemory(&mapCpu,sizeof(mapCpu));
    mapCpu.hClient=client.Client;
    /* MapMemory's hDevice is the RM device object. The GPU subdevice is used
       by NVKMS MapToCpu for display-owned scanout allocations, not by this
       client-owned NV01_MEMORY_SYSTEM mapping. Keep it consistent with the
       matching Nv04UnmapMemoryKernel call below. */
    mapCpu.hDevice=client.Device;
    mapCpu.hMemory=memoryHandle;
    mapCpu.length=request->Bytes;
#if NVX_TRACE_HOTPATH
    LogStr("NVX [OPENRM-SYS]: mapCpu begin client=");LogHex(client.Client);
    LogStr(" device=");LogHex(client.Device);
    LogStr(" subdevice=");LogHex(client.Subdevice);
    LogStr(" memory=");LogHex(memoryHandle);
    LogStr(" length=");LogHex(mapCpu.length);
    LogStr(" flags=");LogHex(mapCpu.flags);LogStr("\n");
#endif
    (void)Nvx3dMapOpenRmMemoryKernel(&mapCpu);
#if NVX_TRACE_HOTPATH
    LogStr("NVX [OPENRM-SYS]: mapCpu done st=");LogHex(mapCpu.status);
    LogStr(" address=");LogHex((ULONG64)NvP64_VALUE(mapCpu.pLinearAddress));
    LogStr("\n");
#endif
    if (mapCpu.status || !mapCpu.pLinearAddress) { LogStr("NVX [OPENRM-SYS]: mapCpu failed st="); LogHex(mapCpu.status); LogStr("\n"); goto done; }
    systemAddress=(PVOID)(ULONG_PTR)mapCpu.pLinearAddress;
    VideoPortZeroMemory(systemAddress,request->Bytes);

    if (!Nvx3dLockBuffers()) goto done;
    entry=Nvx3dFindBuffer(engine,id);
    if (!entry || !entry->Busy || entry->ClientToken) {
        Nvx3dUnlockBuffers();
        goto done;
    }
    entry->RmMemoryHandle=memoryHandle;
    entry->RmVaHandle=vaHandle;
    entry->RmGpuVa=gpuVa;
    entry->GpuVa=gpuVa;
    entry->SystemVirtual=systemAddress;
    entry->RmApiOwned=TRUE;
    entry->RmMemoryRegistered=TRUE;
    entry->ClientToken=request->ClientToken;
    entry->AllocationToken=request->AllocationToken;
    entry->Busy=FALSE;
    request->BufferId=id;
    request->GpuVa=gpuVa;
    Nvx3dUnlockBuffers();
    engine->GspGraphicsUserAllocReady=TRUE;
    return TRUE;

done:
    if (systemAddress) {
        NVOS34_PARAMETERS unmap;
        VideoPortZeroMemory(&unmap,sizeof(unmap));
        unmap.hClient=client.Client;
        unmap.hDevice=client.Device;
        unmap.hMemory=memoryHandle;
        unmap.pLinearAddress=(NvP64)(ULONG_PTR)systemAddress;
        Nv04UnmapMemoryKernel(&unmap);
    }
    if (gpuVa) {
        NVOS47_PARAMETERS unmap;
        VideoPortZeroMemory(&unmap,sizeof(unmap));
        unmap.hClient=client.Client;
        unmap.hDevice=client.Device;
        unmap.hDma=vaHandle;
        unmap.hMemory=memoryHandle;
        unmap.dmaOffset=mapDma.dmaOffset;
        Nv04UnmapMemoryDmaKernel(&unmap);
    }
    if (memoryHandle)
        (void)Nvx3dOpenRmFreeHandle(client.Client,client.Device,memoryHandle);
    if (vaHandle)
        (void)Nvx3dOpenRmFreeHandle(client.Client,client.Device,vaHandle);
    if (Nvx3dLockBuffers()) {
        entry=Nvx3dFindBuffer(engine,id);
        if (entry && entry->Busy && !entry->ClientToken)
            VideoPortZeroMemory(entry,sizeof(*entry));
        Nvx3dUnlockBuffers();
    }
    request->BufferId=request->GpuVa=0;
    return FALSE;
}

static BOOLEAN Nvx3dLockBuffers(VOID)
{
    ULONG wait;
    for(wait=0;wait<100000;wait++) {
        if(!__sync_lock_test_and_set(&g_Nvx3dBufferLock,1)) return TRUE;
        if(wait<100) {
            #if defined(__i386__) || defined(__x86_64__)
            __builtin_ia32_pause();
            #endif
        } else {
            VideoPortStallExecution(1);
        }
    }
    return FALSE;
}

static VOID Nvx3dUnlockBuffers(VOID)
{
    __sync_lock_release(&g_Nvx3dBufferLock);
}

static BOOLEAN Nvx3dClientSessionActiveLocked(
    PNVX_DEVICE_EXTENSION engine,ULONG64 clientToken)
{
    ULONG i;
    if(!engine||!clientToken) return FALSE;
    for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++)
        if(engine->Nvx3dClientSessions[i].ClientToken==clientToken)
            return TRUE;
    return FALSE;
}

BOOLEAN Nvx3dBindOpenRmClient(PVOID HwDeviceExtension, ULONG64 clientToken,
    ULONG clientHandle, ULONG deviceHandle, ULONG subdeviceHandle,
    ULONG vaSpaceHandle)
{
    PNVX_DEVICE_EXTENSION engine =
        (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    ULONG processId = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
    ULONG i;
    BOOLEAN bound = FALSE;
    BOOLEAN tokenFound = FALSE;
    ULONG sessionProcessId = 0;
    ULONG sessionFlags = 0;

    if (!engine || engine->IsSecondaryDisplay || !clientToken ||
        !clientHandle || !deviceHandle || !subdeviceHandle || !vaSpaceHandle ||
        !processId || !Nvx3dLockBuffers()) {
        LogStr("NVX [3D-BIND]: rejected arguments engine=");
        LogHex(engine != NULL);LogStr(" secondary=");
        LogHex(engine ? engine->IsSecondaryDisplay : 0);
        LogStr(" pid=");LogHex(processId);LogStr(" token=");
        LogHex(clientToken);LogStr(" handles=");LogHex(clientHandle);
        LogStr(",");LogHex(deviceHandle);LogStr(",");
        LogHex(subdeviceHandle);LogStr(",");LogHex(vaSpaceHandle);
        LogStr("\n");
        return FALSE;
    }
    for (i = 0; i < NVX_3D_CLIENT_SESSION_SLOTS; ++i) {
        NVX_3D_CLIENT_SESSION_ENTRY *session =
            &engine->Nvx3dClientSessions[i];
        if (session->ClientToken != clientToken)
            continue;
        tokenFound = TRUE;
        sessionProcessId = session->ProcessId;
        sessionFlags = (session->Closing ? 1U : 0U) |
            (session->OpenRmClientHandle ? 2U : 0U) |
            (session->OpenRmDeviceHandle ? 4U : 0U) |
            (session->OpenRmSubdeviceHandle ? 8U : 0U) |
            (session->OpenRmVaSpaceHandle ? 16U : 0U);
        if (session->Closing || session->ProcessId != processId)
            break;
        if (session->OpenRmClientHandle || session->OpenRmDeviceHandle ||
            session->OpenRmSubdeviceHandle || session->OpenRmVaSpaceHandle)
            break;
        session->OpenRmClientHandle = clientHandle;
        session->OpenRmDeviceHandle = deviceHandle;
        session->OpenRmSubdeviceHandle = subdeviceHandle;
        session->OpenRmVaSpaceHandle = vaSpaceHandle;
        bound = TRUE;
        break;
    }
    Nvx3dUnlockBuffers();
    if (!bound) {
        LogStr("NVX [3D-BIND]: rejected token=");LogHex(clientToken);
        LogStr(" pid=");LogHex(processId);LogStr(" token_found=");
        LogHex(tokenFound);LogStr(" session_pid=");LogHex(sessionProcessId);
        LogStr(" session_flags=");LogHex(sessionFlags);LogStr(" slot=");
        LogHex(i);LogStr("\n");
    } else {
        LogStr("NVX [3D-BIND]: bound token=");LogHex(clientToken);
        LogStr(" pid=");LogHex(processId);LogStr(" client=");
        LogHex(clientHandle);LogStr(" device=");LogHex(deviceHandle);
        LogStr(" subdevice=");LogHex(subdeviceHandle);LogStr(" va=");
        LogHex(vaSpaceHandle);LogStr("\n");
    }
    return bound;
}

BOOLEAN Nvx3dCopyUserBufferGpuRange(PVOID HwDeviceExtension,
    ULONG64 clientToken, ULONG64 gpuVa, PVOID destination, ULONG bytes,
    ULONG64 *bufferId, ULONG64 *bufferGpuVa, ULONG *bufferBytes)
{
    PNVX_DEVICE_EXTENSION engine=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    BOOLEAN copied=FALSE;
    ULONG i;
    if(bufferId) *bufferId=0;
    if(bufferGpuVa) *bufferGpuVa=0;
    if(bufferBytes) *bufferBytes=0;
    if(!engine||!clientToken||!gpuVa||!destination||!bytes||
       !Nvx3dLockBuffers()) return FALSE;
    for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++) {
        NVX_3D_USER_BUFFER_ENTRY *bo=&engine->Nvx3dBuffers[i];
        ULONG64 offset;
        if(!bo->Id||bo->ClientToken!=clientToken||!bo->SystemVirtual||
           !bo->GpuVa||!bo->Bytes||gpuVa<bo->GpuVa) continue;
        offset=gpuVa-bo->GpuVa;
        if(offset>bo->Bytes||bytes>bo->Bytes-offset) continue;
        VideoPortMoveMemory(destination,(PUCHAR)bo->SystemVirtual+(ULONG)offset,bytes);
        if(bufferId) *bufferId=bo->Id;
        if(bufferGpuVa) *bufferGpuVa=bo->GpuVa;
        if(bufferBytes) *bufferBytes=bo->Bytes;
        copied=TRUE;
        break;
    }
    Nvx3dUnlockBuffers();
    return copied;
}

BOOLEAN Nvx3dOpenRmValidateCurrentSession(PVOID HwDeviceExtension,
    ULONG64 clientToken)
{
    PNVX_DEVICE_EXTENSION engine = HwDeviceExtension;
    ULONG processId = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
    ULONG i;
    BOOLEAN valid = FALSE;

    if (!engine || !clientToken || !processId || !Nvx3dLockBuffers())
        return FALSE;
    for (i = 0; i < NVX_3D_CLIENT_SESSION_SLOTS; ++i) {
        NVX_3D_CLIENT_SESSION_ENTRY *session =
            &engine->Nvx3dClientSessions[i];
        if (session->ClientToken == clientToken &&
            session->ProcessId == processId && !session->Closing &&
            session->OpenRmClientHandle && session->OpenRmDeviceHandle &&
            session->OpenRmSubdeviceHandle && session->OpenRmVaSpaceHandle) {
            valid = TRUE;
            break;
        }
    }
    Nvx3dUnlockBuffers();
    return valid;
}

static BOOLEAN Nvx3dClientAcceptsWorkLocked(PNVX_DEVICE_EXTENSION engine,ULONG64 token)
{
    if(!engine||!token) return FALSE;
    for(ULONG i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++)
        if(engine->Nvx3dClientSessions[i].ClientToken==token)
            return !engine->Nvx3dClientSessions[i].Closing;
    return FALSE;
}

static ULONG64 Nvx3dMaxSurfaceBytes(PNVX_DEVICE_EXTENSION dev)
{
    /* Only the currently allocated scanout occupies framebuffer memory.
       Reserving the largest advertised mode for both heads can consume more
       than the mapped VRAM window even though those modes are never allocated
       simultaneously, incorrectly disabling all user allocations. */
    if(!dev||dev->CurrentModeIndex>=dev->NumModes||
       dev->CurrentModeIndex>=MAX_NVX_MODES) return 0;
    return (ULONG64)dev->Modes[dev->CurrentModeIndex].ScreenStride*
           dev->Modes[dev->CurrentModeIndex].VisScreenHeight;
}

static BOOLEAN Nvx3dHeapBounds(PNVX_DEVICE_EXTENSION engine,
                               ULONG64 *start,ULONG64 *end)
{
    PNVX_DEVICE_EXTENSION primary,secondary;
    ULONG64 reserved,aligned,limit,secondaryBytes;
    if(!engine||!start||!end||!engine->GspFbLayoutValid||
       !engine->GspVramGpuVa||!engine->GspVramMapBytes||
       engine->GspFbFreeLimit==~0ULL) return FALSE;
    primary=engine->IsSecondaryDisplay?
        (PNVX_DEVICE_EXTENSION)engine->PrimaryDeviceExtension:engine;
    secondary=primary?(PNVX_DEVICE_EXTENSION)primary->SecondaryDeviceExtension:NULL;
    reserved=Nvx3dMaxSurfaceBytes(primary);
    secondaryBytes=Nvx3dMaxSurfaceBytes(secondary);
    if(secondaryBytes && 0x2000000ULL+secondaryBytes>reserved)
        reserved=0x2000000ULL+secondaryBytes;
    if(reserved<engine->GspFbFreeBase) reserved=engine->GspFbFreeBase;
    if(reserved>~0ULL-0xffffULL) return FALSE;
    aligned=(reserved+0xffffULL)&~0xffffULL;
    limit=engine->GspFbFreeLimit+1;
    if(limit>engine->GspVramMapBytes) limit=engine->GspVramMapBytes;
    if(aligned>=limit) return FALSE;
    *start=aligned;*end=limit;
    return TRUE;
}

static PNVX_3D_USER_BUFFER_ENTRY Nvx3dFindBufferCounted(
    PNVX_DEVICE_EXTENSION engine,ULONG64 id,ULONG64 *slotScans)
{
    ULONG i,bucket;
    if(!engine||!id) return NULL;
    bucket=(ULONG)(id%NVX_3D_USER_BUFFER_SLOTS);
    i=engine->Nvx3dBufferSlots[bucket];
    if(i&&i<=NVX_3D_USER_BUFFER_SLOTS) {
        if(slotScans) (*slotScans)++;
        if(engine->Nvx3dBuffers[i-1U].Id==id)
            return &engine->Nvx3dBuffers[i-1U];
    }
    for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++) {
        if(slotScans) (*slotScans)++;
        if(engine->Nvx3dBuffers[i].Id==id) {
            engine->Nvx3dBufferSlots[bucket]=i+1U;
            return &engine->Nvx3dBuffers[i];
        }
    }
    return NULL;
}

static PNVX_3D_USER_BUFFER_ENTRY Nvx3dFindBuffer(PNVX_DEVICE_EXTENSION engine,
                                                ULONG64 id)
{
    return Nvx3dFindBufferCounted(engine,id,NULL);
}

static BOOLEAN Nvx3dFreeBuffer(PNVX_DEVICE_EXTENSION engine,ULONG64 id,
                               ULONG64 clientToken);

/* Nouveau retires pushbuffers from fences. Keep the miniport BO allocation
 * alive until its last queued use signals, then drop one reference per batch. */
static VOID Nvx3dReapPendingBatchesRange(PNVX_DEVICE_EXTENSION engine,
                                        ULONG start,ULONG count)
{
    ULONG n;
    if(!engine) return;
    if(count>NVX_3D_MAX_INFLIGHT_BATCHES)
        count=NVX_3D_MAX_INFLIGHT_BATCHES;
    for(n=0;n<count;n++) {
        ULONG slot=(start+n)%NVX_3D_MAX_INFLIGHT_BATCHES;
        ULONG64 fenceValue,clientToken,freeIds[NVX_3D_MAX_BATCH_BUFFERS];
        ULONG bufferCount=0,i,freeCount=0;
        NVX_3D_PENDING_BATCH *batch;
        /* Submission calls this on every kick. Most retirement slots are
         * empty, so test State atomically before taking the global BO lock.
         * Pending-copy retirement uses the same pattern. */
        if(__sync_fetch_and_add(
             &engine->Nvx3dPendingBatches[slot].State,0U)!=2U)
            continue;
        if(!Nvx3dLockBuffers()) return;
        batch=&engine->Nvx3dPendingBatches[slot];
        if(batch->State!=2U) {
            Nvx3dUnlockBuffers();continue;
        }
        batch->State=3U;fenceValue=batch->FenceValue;
        clientToken=batch->ClientToken;bufferCount=batch->BufferCount;
        Nvx3dUnlockBuffers();
        if(!NvxGspWaitUserFence(engine,fenceValue,0U)) {
            if(Nvx3dLockBuffers()) {
                batch=&engine->Nvx3dPendingBatches[slot];
                if(batch->State==3U&&batch->FenceValue==fenceValue)
                    batch->State=2U;
                Nvx3dUnlockBuffers();
            }
            continue;
        }
        if(!Nvx3dLockBuffers()) return;
        batch=&engine->Nvx3dPendingBatches[slot];
        if(batch->State==3U&&batch->FenceValue==fenceValue) {
            for(i=0;i<bufferCount;i++) {
                ULONG bufferSlot=batch->BufferSlots[i];
                PNVX_3D_USER_BUFFER_ENTRY entry=
                    bufferSlot<NVX_3D_USER_BUFFER_SLOTS?
                    &engine->Nvx3dBuffers[bufferSlot]:NULL;
                if(entry&&entry->Id==batch->BufferIds[i]&&
                   entry->ClientToken==clientToken&&
                   entry->InFlightRefs) {
                    entry->InFlightRefs--;
                    if(entry->PendingFree&&!entry->Busy&&
                       !entry->InFlightRefs&&freeCount<NVX_3D_MAX_BATCH_BUFFERS)
                        freeIds[freeCount++]=entry->Id;
                }
            }
            VideoPortZeroMemory(batch,sizeof(*batch));
        }
        Nvx3dUnlockBuffers();
        for(i=0;i<freeCount;i++)
            (void)Nvx3dFreeBuffer(engine,freeIds[i],clientToken);
    }
}

static VOID Nvx3dReapPendingBatches(PNVX_DEVICE_EXTENSION engine)
{
    Nvx3dReapPendingBatchesRange(engine,0U,
                                 NVX_3D_MAX_INFLIGHT_BATCHES);
}

/* Most submits have no reason to scan all 256 retirement entries. */
static VOID Nvx3dReapPendingBatchesHot(PNVX_DEVICE_EXTENSION engine)
{
    const ULONG budget=16U;
    ULONG start;
    if(!engine) return;
    start=__sync_fetch_and_add(&engine->Nvx3dBatchReapCursor,budget);
    Nvx3dReapPendingBatchesRange(engine,start,budget);
}

static VOID Nvx3dReapPendingCopies(PNVX_DEVICE_EXTENSION engine)
{
    static volatile ULONG s_retiredCopies;
    ULONG i;
    if(!engine) return;
    for(i=0;i<NVX_3D_MAX_INFLIGHT_BATCHES;i++) {
        NVX_3D_PENDING_COPY saved;
        BOOLEAN retired=FALSE;
        /* Most rendering batches have no presentation-copy references. Avoid
           taking the global buffer lock for every empty retirement slot. */
        if(__sync_fetch_and_add(
             &engine->Nvx3dPendingCopies[i].State,0U)!=2U)
            continue;
        if(!Nvx3dLockBuffers()) return;
        if(engine->Nvx3dPendingCopies[i].State!=2U) {
            Nvx3dUnlockBuffers();continue;
        }
        engine->Nvx3dPendingCopies[i].State=3U;
        saved=engine->Nvx3dPendingCopies[i];
        Nvx3dUnlockBuffers();
        if(!NvxGspWaitCopyFence(engine,saved.CopySlot,saved.FenceValue,0U)) {
            if(Nvx3dLockBuffers()) {
                if(engine->Nvx3dPendingCopies[i].State==3U&&
                   engine->Nvx3dPendingCopies[i].FenceValue==saved.FenceValue)
                    engine->Nvx3dPendingCopies[i].State=2U;
                Nvx3dUnlockBuffers();
            }
            continue;
        }
        if(!Nvx3dLockBuffers()) return;
        if(engine->Nvx3dPendingCopies[i].State==3U&&
           engine->Nvx3dPendingCopies[i].FenceValue==saved.FenceValue) {
            PNVX_3D_USER_BUFFER_ENTRY entry=saved.BufferSlot<
                NVX_3D_USER_BUFFER_SLOTS?
                &engine->Nvx3dBuffers[saved.BufferSlot]:NULL;
            if(entry&&entry->Id==saved.BufferId&&
               entry->ClientToken==saved.ClientToken&&entry->CopyRefs) {
                entry->CopyRefs--;
                if(!entry->CopyRefs) {
                    entry->CopyFence=0;
                    entry->CopySlot=0;
                }
            }
            engine->GspCopySlotFence[saved.CopySlot]=0;
            if(engine->Nvx3dPendingCopyCount)
                __sync_sub_and_fetch(&engine->Nvx3dPendingCopyCount,1U);
            VideoPortZeroMemory(&engine->Nvx3dPendingCopies[i],
                                sizeof(engine->Nvx3dPendingCopies[i]));
            retired=TRUE;
        }
        Nvx3dUnlockBuffers();
        if(retired) {
            ULONG count=__sync_add_and_fetch(&s_retiredCopies,1U);
            if(count<=5U||count%10000U==0U) {
                LogStr("NVX [COPY-ASYNC]: retired batch #");LogHex(count);
                LogStr(" slot=");LogHex(saved.CopySlot);
                LogStr(" fence=");LogHex(saved.FenceValue);LogStr("\n");
            }
        }
    }
}

static BOOLEAN Nvx3dReservePendingCopy(PNVX_DEVICE_EXTENSION engine,
    ULONG64 bufferId,ULONG64 clientToken,ULONG *pendingIndex,ULONG *copySlot)
{
    ULONG tries;
    if(!engine||!bufferId||!clientToken||!pendingIndex||!copySlot)
        return FALSE;
    for(tries=0;tries<5000U;tries++) {
        ULONG i,freePending=NVX_3D_MAX_INFLIGHT_BATCHES;
        ULONG freeCopy=NVX_CE_ASYNC_COPY_SLOTS;
        ULONG waitSlot=NVX_CE_ASYNC_COPY_SLOTS;
        ULONG64 waitFence=0;
        Nvx3dReapPendingCopies(engine);
        if(!Nvx3dLockBuffers()) return FALSE;
        for(i=0;i<NVX_3D_MAX_INFLIGHT_BATCHES;i++)
            if(!engine->Nvx3dPendingCopies[i].State) {freePending=i;break;}
        for(i=0;i<NVX_CE_ASYNC_COPY_SLOTS;i++)
            if(!engine->GspCopySlotFence[i]) {freeCopy=i;break;}
        if(freePending<NVX_3D_MAX_INFLIGHT_BATCHES&&
           freeCopy<NVX_CE_ASYNC_COPY_SLOTS) {
            PNVX_3D_USER_BUFFER_ENTRY entry=Nvx3dFindBuffer(engine,bufferId);
            if(!entry||entry->ClientToken!=clientToken||entry->CopyRefs) {
                Nvx3dUnlockBuffers();return FALSE;
            }
            engine->Nvx3dPendingCopies[freePending].State=1U;
            engine->Nvx3dPendingCopies[freePending].CopySlot=freeCopy;
            engine->Nvx3dPendingCopies[freePending].BufferSlot=
                (ULONG)(entry-engine->Nvx3dBuffers);
            engine->Nvx3dPendingCopies[freePending].BufferId=bufferId;
            engine->Nvx3dPendingCopies[freePending].ClientToken=clientToken;
            __sync_add_and_fetch(&engine->Nvx3dPendingCopyCount,1U);
            engine->GspCopySlotFence[freeCopy]=~0ULL;
            *pendingIndex=freePending;*copySlot=freeCopy;
            Nvx3dUnlockBuffers();return TRUE;
        }
        for(i=0;i<NVX_3D_MAX_INFLIGHT_BATCHES;i++) {
            NVX_3D_PENDING_COPY *p=&engine->Nvx3dPendingCopies[i];
            if(p->State==2U&&(!waitFence||p->FenceValue<waitFence)) {
                waitFence=p->FenceValue;waitSlot=p->CopySlot;
            }
        }
        Nvx3dUnlockBuffers();
        if(waitFence) {
            if(!NvxGspWaitCopyFence(engine,waitSlot,waitFence,5000U))
                return FALSE;
            Nvx3dReapPendingCopies(engine);
        } else VideoPortStallExecution(1000U);
    }
    return FALSE;
}

static VOID Nvx3dCancelPendingCopy(PNVX_DEVICE_EXTENSION engine,
                                   ULONG pendingIndex,ULONG copySlot)
{
    if(!engine||pendingIndex>=NVX_3D_MAX_INFLIGHT_BATCHES||
       copySlot>=NVX_CE_ASYNC_COPY_SLOTS||!Nvx3dLockBuffers()) return;
    if(engine->Nvx3dPendingCopies[pendingIndex].State==1U) {
        if(engine->Nvx3dPendingCopyCount)
            __sync_sub_and_fetch(&engine->Nvx3dPendingCopyCount,1U);
        VideoPortZeroMemory(&engine->Nvx3dPendingCopies[pendingIndex],
                            sizeof(engine->Nvx3dPendingCopies[pendingIndex]));
        engine->GspCopySlotFence[copySlot]=0;
    }
    Nvx3dUnlockBuffers();
}

static BOOLEAN Nvx3dWaitBufferCopy(PNVX_DEVICE_EXTENSION engine,
                                    ULONG64 bufferId,ULONG64 clientToken)
{
    ULONG tries;
    if(!engine||!bufferId||!clientToken) return FALSE;
    /* Most draw/vertex BOs have no scanout-copy reference. Check the requested
       BO first so ordinary batches skip the global retirement scan entirely. */
    if(!Nvx3dLockBuffers()) return FALSE;
    {
        PNVX_3D_USER_BUFFER_ENTRY entry=Nvx3dFindBuffer(engine,bufferId);
        if(!entry||entry->ClientToken!=clientToken) {
            Nvx3dUnlockBuffers();return FALSE;
        }
        if(!entry->CopyRefs) {
            Nvx3dUnlockBuffers();return TRUE;
        }
    }
    Nvx3dUnlockBuffers();
    for(tries=0;tries<NVX_3D_MAX_INFLIGHT_BATCHES;tries++) {
        ULONG slot=0;ULONG64 fence=0;
        Nvx3dReapPendingCopies(engine);
        if(!Nvx3dLockBuffers()) return FALSE;
        {
            PNVX_3D_USER_BUFFER_ENTRY entry=Nvx3dFindBuffer(engine,bufferId);
            if(!entry||entry->ClientToken!=clientToken) {
                Nvx3dUnlockBuffers();return FALSE;
            }
            if(!entry->CopyRefs) {Nvx3dUnlockBuffers();return TRUE;}
            slot=entry->CopySlot;fence=entry->CopyFence;
        }
        Nvx3dUnlockBuffers();
        if(!fence||!NvxGspWaitCopyFence(engine,slot,fence,5000U))
            return FALSE;
    }
    return FALSE;
}

static BOOLEAN Nvx3dWaitBatchCopies(PNVX_DEVICE_EXTENSION engine,
    const VOID *batch,const NVX_3D_BATCH_HEADER *header)
{
    const NVX_3D_BUFFER_REFERENCE *refs;
    ULONG i;
    if(!engine||!batch||!header) return FALSE;
    if(!header->BufferReferenceCount) return TRUE;
    if(!__sync_fetch_and_add(&engine->Nvx3dPendingCopyCount,0U))
        return TRUE;
    refs=(const NVX_3D_BUFFER_REFERENCE *)((const UCHAR *)batch+
                                            sizeof(*header));
    for(i=0;i<header->BufferReferenceCount;i++)
        if(!Nvx3dWaitBufferCopy(engine,refs[i].BufferId,header->ClientToken))
            return FALSE;
    return TRUE;
}

static BOOLEAN Nvx3dReservePendingBatch(PNVX_DEVICE_EXTENSION engine,
                                        ULONG *reservedSlot)
{
    ULONG tries;
    if(!engine||!reservedSlot) return FALSE;
    for(tries=0;tries<5000U;tries++) {
        ULONG i,freeSlot=NVX_3D_MAX_INFLIGHT_BATCHES;
        ULONG64 oldestFence=~0ULL;
        Nvx3dReapPendingBatchesHot(engine);
        if(!Nvx3dLockBuffers()) return FALSE;
        for(i=0;i<NVX_3D_MAX_INFLIGHT_BATCHES;i++) {
            NVX_3D_PENDING_BATCH *batch=&engine->Nvx3dPendingBatches[i];
            if(!batch->State) {freeSlot=i;break;}
            if(batch->State==2U&&batch->FenceValue<oldestFence)
                oldestFence=batch->FenceValue;
        }
        if(freeSlot<NVX_3D_MAX_INFLIGHT_BATCHES) {
            engine->Nvx3dPendingBatches[freeSlot].State=1U;
            *reservedSlot=freeSlot;Nvx3dUnlockBuffers();return TRUE;
        }
        Nvx3dUnlockBuffers();
        if(oldestFence!=~0ULL) {
            if(!NvxGspWaitUserFence(engine,oldestFence,5000U)) return FALSE;
            /* Queue pressure is uncommon; sweep completed entries after the
             * wait so the next reservation can reuse the retired slots. */
            Nvx3dReapPendingBatches(engine);
            continue;
        }
        /* Another submitter has reserved its slot and is between validation
         * and the GPU kick. Give it a short window to publish the fence. */
        VideoPortStallExecution(1000U);
    }
    return FALSE;
}

/* The validator needs ownership metadata only for buffers named by this
 * batch. Gathering the first NVX_3D_MAX_BATCH_BUFFERS live allocations is
 * incorrect once the client's much larger BO table has more than 64 entries:
 * a valid referenced allocation may be later in the table and would appear
 * unowned. Resolve the exact reference list while the buffer lock is held. */
static BOOLEAN Nvx3dCollectBatchAllocations(
    PNVX_DEVICE_EXTENSION engine,const void *input,
    const NVX_3D_BATCH_HEADER *header,ULONG64 clientToken,
    NVX_3D_ALLOC_BUFFER *allocations,ULONG *allocationCount,
    PNVX_3D_USER_BUFFER_ENTRY *entries,ULONG64 *slotScans)
{
    const UCHAR *references=(const UCHAR *)input+sizeof(*header);
    ULONG i;
    if(!engine||!input||!header||!allocations||!allocationCount||
       header->BufferReferenceCount>NVX_3D_MAX_BATCH_BUFFERS)
        return FALSE;
    *allocationCount=0;
    for(i=0;i<header->BufferReferenceCount;i++) {
        NVX_3D_BUFFER_REFERENCE reference;
        NVX_3D_ALLOC_BUFFER *allocation;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        VideoPortMoveMemory(&reference,(PVOID)(references+
            (ULONG64)i*sizeof(reference)),sizeof(reference));
        entry=Nvx3dFindBufferCounted(engine,reference.BufferId,slotScans);
        if(!entry||entry->Busy||entry->PendingFree||
           entry->ClientToken!=clientToken)
            return FALSE;
        allocation=&allocations[(*allocationCount)++];
        VideoPortZeroMemory(allocation,sizeof(*allocation));
        allocation->Size=sizeof(*allocation);
        allocation->Version=NVX_3D_ABI_VERSION;
        allocation->Usage=entry->Usage;
        allocation->Bytes=entry->Bytes;
        allocation->BufferId=entry->Id;
        allocation->GpuVa=entry->GpuVa;
        allocation->Width=entry->Width;
        allocation->Height=entry->Height;
        allocation->PitchBytes=entry->PitchBytes;
        allocation->TileMode=entry->TileMode;
        allocation->MemoryKind=entry->MemoryKind;
        allocation->ClientToken=entry->ClientToken;
        if(entries) entries[i]=entry;
    }
    return TRUE;
}

static BOOLEAN Nvx3dFillBuffer(PNVX_DEVICE_EXTENSION engine,ULONG64 gpuVa,
                               ULONG bytes,ULONG usage)
{
    ULONG offset=0,depthEnd=bytes;
    BOOLEAN depth=(usage&NVX_3D_USAGE_DEPTH_TARGET)!=0;
    while(offset<bytes) {
        ULONG chunk=bytes-offset;
        if(depth&&offset>=NVX_3D_DEPTH_TARGET_OFFSET&&offset<depthEnd) {
            offset=depthEnd;
            continue;
        }
        if(chunk>0x01000000U) chunk=0x01000000U;
        if(depth&&offset<NVX_3D_DEPTH_TARGET_OFFSET&&
           chunk>NVX_3D_DEPTH_TARGET_OFFSET-offset)
            chunk=NVX_3D_DEPTH_TARGET_OFFSET-offset;
        if(!chunk||!NvxGspSubmitFill(engine,gpuVa+offset,0,chunk))
            return FALSE;
        offset+=chunk;
    }
    return TRUE;
}

#if !defined(NVX_OPENRM_OS_WIN98)
static VOID Nvx3dReleaseUserMapMdl(PVOID mdl,PVOID userVa)
{
    NvxMdlReleaseKernelRangeUser(mdl,userVa);
}
#else
static VOID Nvx3dReleaseUserMapMdl(PVOID mdl,PVOID userVa){(void)mdl;(void)userVa;}
#endif
static VOID Nvx3dFreeGartBacking(PNVX_DEVICE_EXTENSION engine,ULONG bytes,
    PVOID systemMdl,PVOID systemVirtual,PVOID userVirtual,PHYSICAL_ADDRESS systemPhysical)
{
    if(userVirtual) {
        if(systemMdl)
            NvxMdlUnmapUser(systemMdl,userVirtual);
        else
            VideoPortUnmapMemory(engine,userVirtual,0);
    }
    if(systemMdl)
        NvxMdlFreeGartBacking(systemMdl,systemVirtual);
    else if(systemVirtual)
        VideoPortFreeCommonBuffer(engine,bytes,systemVirtual,systemPhysical,FALSE);
}

static ULONG NvxGartBackingFailureCount;
static ULONG NvxMdlGartLogged;

static VOID Nvx3dLogGartBackingPressure(PNVX_DEVICE_EXTENSION engine,
                                       ULONG64 clientToken)
{
    ULONG index,count=0;
    ULONG64 liveBytes=0,clientBytes=0,otherBytes=0;
    if(!engine||!Nvx3dLockBuffers()) return;
    for(index=0;index<NVX_3D_USER_BUFFER_SLOTS;index++) {
        NVX_3D_USER_BUFFER_ENTRY *entry=&engine->Nvx3dBuffers[index];
        if(!entry->Id||!(entry->Usage&NVX_3D_USAGE_GART_BUFFER)||
           !entry->SystemVirtual)
            continue;
        count++;
        liveBytes+=entry->Bytes;
        if(entry->ClientToken==clientToken) clientBytes+=entry->Bytes;
        else otherBytes+=entry->Bytes;
    }
    Nvx3dUnlockBuffers();
    NvxGartBackingFailureCount++;
    if(NvxGartBackingFailureCount==1U||
       (NvxGartBackingFailureCount&31U)==0U) {
        LogStr("NVX [GART-BACKING-PRESSURE]: failures=");
        LogHex(NvxGartBackingFailureCount);LogStr(" live_bytes=");
        LogHex(liveBytes);LogStr(" live_buffers=");LogHex(count);
        LogStr(" client_bytes=");LogHex(clientBytes);
        LogStr(" other_client_bytes=");LogHex(otherBytes);
        LogStr("\n");
    }
}

/* Called with Nvx3dBuffersLock held. Report pressure sparsely so a full table
 * does not turn a repeated allocation failure into a serial-log storm. */
static VOID Nvx3dLogUserBufferTablePressureLocked(
    PNVX_DEVICE_EXTENSION engine,ULONG64 clientToken)
{
    ULONG index,used=0,busy=0,gart=0,client=0;
    ULONG64 liveBytes=0,gartBytes=0,clientBytes=0;
    ULONG sz4k=0,sz64k=0,sz1m=0,szBig=0,mappedUser=0,vidmem=0;
    static ULONG failures;
    failures++;
    if(failures!=1U&&(failures&127U)!=0U) return;
    for(index=0;index<NVX_3D_USER_BUFFER_SLOTS;index++) {
        NVX_3D_USER_BUFFER_ENTRY *entry=&engine->Nvx3dBuffers[index];
        if(!entry->Id) continue;
        used++;
        liveBytes+=entry->Bytes;
        if(entry->Busy) busy++;
        if(entry->Usage&NVX_3D_USAGE_GART_BUFFER) {
            gart++;
            gartBytes+=entry->Bytes;
        }
        if(entry->ClientToken==clientToken) {
            client++;
            clientBytes+=entry->Bytes;
            if(entry->Bytes<=0x1000) sz4k++;
            else if(entry->Bytes<=0x10000) sz64k++;
            else if(entry->Bytes<=0x100000) sz1m++;
            else szBig++;
            if(entry->UserVirtual) mappedUser++;
            if(!(entry->Usage&NVX_3D_USAGE_GART_BUFFER)) vidmem++;
        }
    }
    if(failures==1U) {
        LogStr("NVX [3D-BUFFER-PRESSURE-HIST]: client=");LogHex(clientToken);
        LogStr(" le4k=");LogHex(sz4k);LogStr(" le64k=");LogHex(sz64k);
        LogStr(" le1m=");LogHex(sz1m);LogStr(" big=");LogHex(szBig);
        LogStr(" userMapped=");LogHex(mappedUser);LogStr(" vidmem=");LogHex(vidmem);
        LogStr("\n");
    }
    LogStr("NVX [3D-BUFFER-PRESSURE]: failures=");LogHex(failures);
    LogStr(" capacity=");LogHex(NVX_3D_USER_BUFFER_SLOTS);
    LogStr(" live=");LogHex(used);LogStr(" busy=");LogHex(busy);
    LogStr(" gart=");LogHex(gart);LogStr(" client=");LogHex(client);
    LogStr(" live_bytes=");LogHex(liveBytes);
    LogStr(" gart_bytes=");LogHex(gartBytes);
    LogStr(" client_bytes=");LogHex(clientBytes);LogStr("\n");
}

/* The caller holds the global buffer lock. Publish the allocation only after
 * the common buffer is mapped and the RM TLB invalidate is confirmed. */
static BOOLEAN Nvx3dAllocateGartBuffer(PNVX_DEVICE_EXTENSION engine,
    NVX_3D_ALLOC_BUFFER *request,ULONG slot,ULONG *failureStage)
{
    NVX_3D_USER_BUFFER_ENTRY *entry=&engine->Nvx3dBuffers[slot];
    PHYSICAL_ADDRESS physical;
    PVOID virtualAddress,mdl=NULL,pfnArray=NULL;
    uint32_t firstPage,pageCount;
    ULONG backingFailureStage=0;
    uint32_t vaAlignment;
    ULONG64 gpuVa,id;
    BOOLEAN mapped,useMdl;

    if(failureStage) *failureStage=1;

    {
        NVX_OPENRM_CLIENT_HANDLES rmClient;
        if (Nvx3dGetOpenRmClientLocked(engine,request->ClientToken,&rmClient)) {
            BOOLEAN ok = Nvx3dAllocateOpenRmSystemBuffer(engine,request,slot);
            if (!ok) LogStr("NVX [3D-ALLOC]: OpenRmSystemBuffer failed\n");
            return ok;
        }
        LogStr("NVX [3D-ALLOC]: no OpenRM client for token\n");
    }

    if(!engine->GspGartReady||!engine->DmaAdapter) {
        LogStr("NVX [GART]: alloc rejected ready=");
        LogHex(engine->GspGartReady);LogStr(" dma=");LogHex((ULONG64)engine->DmaAdapter);
        LogStr("\n");
        Nvx3dUnlockBuffers();
        return FALSE;
    }
    /* Diagnostic safeguard: a CE upload to a 4 KiB-offset GART VA faulted
     * despite a valid logged PTE. Keep BO bases 64 KiB aligned while the
     * page-table placement is being validated on hardware. */
    vaAlignment=request->Alignment;
    if(!vaAlignment) vaAlignment=NVX_GART_PAGE_BYTES;
    if(vaAlignment<NVX_GART_MIN_VA_ALIGNMENT)
        vaAlignment=NVX_GART_MIN_VA_ALIGNMENT;
    if(!NvxGartReserve(&engine->GspGartHeap,request->Bytes,
                       vaAlignment,&firstPage,&pageCount,&gpuVa)) {
        if(failureStage) *failureStage=2;
        LogStr("NVX [GART]: NvxGartReserve failed for bytes=");
        LogHex(request->Bytes);LogStr(" alignment=");LogHex(vaAlignment);
        LogStr(" client=");LogHex(request->ClientToken);
        LogStr(" total_bytes=");LogHex(NVX_GART_TOTAL_BYTES);LogStr("\n");
        /* Called with the heap lock held: distinguish capacity, fragmentation,
           and backing retained by other clients without per-allocation spam. */
        {
            ULONG freePages=0,largest=0,run=0,owned=0,other=0,pending=0;
            for(ULONG page=0;page<NVX_GART_PAGE_COUNT;page++) {
                if(page==NVX_GART_PRIMARY_PAGE_COUNT) run=0;
                if(engine->GspGartHeap.used[page/32U]&(1U<<(page%32U))) run=0;
                else { freePages++;run++;if(run>largest) largest=run; }
            }
            for(ULONG index=0;index<NVX_3D_USER_BUFFER_SLOTS;index++) {
                NVX_3D_USER_BUFFER_ENTRY *bo=&engine->Nvx3dBuffers[index];
                if(!bo->Id||!(bo->Usage&NVX_3D_USAGE_GART_BUFFER)) continue;
                if(bo->ClientToken==request->ClientToken) owned+=bo->GartPageCount;
                else other+=bo->GartPageCount;
                if(bo->Busy||bo->GartUnmapPending) pending+=bo->GartPageCount;
            }
            LogStr("NVX [GART-PRESSURE]: free_bytes=");LogHex((ULONG64)freePages<<12);
            LogStr(" largest_range=");LogHex((ULONG64)largest<<12);
            LogStr(" client_bytes=");LogHex((ULONG64)owned<<12);
            LogStr(" other_client_bytes=");LogHex((ULONG64)other<<12);
            LogStr(" pending_bytes=");LogHex((ULONG64)pending<<12);LogStr("\n");
        }
        Nvx3dUnlockBuffers();
        return FALSE;
    }
    engine->Nvx3dNextBufferId++;
    if(!engine->Nvx3dNextBufferId) engine->Nvx3dNextBufferId++;
    id=engine->Nvx3dNextBufferId;
    VideoPortZeroMemory(entry,sizeof(*entry));
    entry->Id=id;
    entry->GpuVa=gpuVa;
    entry->Bytes=request->Bytes;
    entry->Usage=NVX_3D_USAGE_GART_BUFFER;
    entry->RequestUsage=request->Usage;
    entry->GartFirstPage=firstPage;
    entry->GartPageCount=pageCount;
    entry->Alignment=request->Alignment;
    entry->Busy=TRUE;
    physical.QuadPart=0;
    /* VideoPort common buffers require a contiguous physical run. Keep them
       for small BOs and the RM channel backing, whose setup registers a
       contiguous physical page list. Large ordinary Nouveau BOs use XP's
       page-backed MDL allocation and the GPU GART maps each PFN separately. */
    useMdl=request->Bytes>0x10000U&&
           request->AllocationToken!=NVX_3D_INTERNAL_CHANNEL_ALLOCATION_TOKEN;
    Nvx3dUnlockBuffers();

    if(useMdl) {
        if(!NvxMdlAllocateGartBacking(request->Bytes,&mdl,&virtualAddress,
                                      &pfnArray,&backingFailureStage))
            virtualAddress=NULL;
    } else {
        virtualAddress=VideoPortAllocateCommonBuffer(engine,engine->DmaAdapter,
            request->Bytes,&physical,FALSE,NULL);
    }
    if(!virtualAddress||(!useMdl&&(physical.QuadPart<0||
       ((ULONG64)physical.QuadPart&0xfffULL)||
       (ULONG64)physical.QuadPart>0x100000000ULL-request->Bytes))) {
        if(failureStage) *failureStage=3;
        LogStr(useMdl?"NVX [GART]: page-backed allocation failed bytes=":
                       "NVX [GART]: VideoPortAllocateCommonBuffer failed bytes=");
        LogHex(request->Bytes);LogStr(" virt=");LogHex((ULONG64)virtualAddress);
        if(useMdl) {
            LogStr(" pfn_list=");LogHex((ULONG64)pfnArray);
            LogStr(" backing_stage=");LogHex(backingFailureStage);
        }
        LogStr(" phys=");LogHex((ULONG64)physical.QuadPart);LogStr("\n");
        if(mdl)
            NvxMdlFreeGartBacking(mdl,virtualAddress);
        else if(virtualAddress)
            VideoPortFreeCommonBuffer(engine,request->Bytes,virtualAddress,
                                      physical,FALSE);
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,id);
            if(entry&&entry->Busy&&!entry->SystemVirtual) {
                (void)NvxGartRelease(&engine->GspGartHeap,firstPage,pageCount);
                VideoPortZeroMemory(entry,sizeof(*entry));
            }
            Nvx3dUnlockBuffers();
        }
        Nvx3dLogGartBackingPressure(engine,request->ClientToken);
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }

    VideoPortZeroMemory(virtualAddress,request->Bytes);
    /* Busy and ClientToken==0 keep this backing private until map completion. */
    entry->SystemMdl=mdl;
    entry->SystemVirtual=virtualAddress;
    entry->SystemPhysical=physical;
    mapped=useMdl?
        NvxGspMapGartPfnArray(engine,firstPage,pageCount,pfnArray,request->Bytes):
        NvxGspMapGartRange(engine,firstPage,pageCount,
                           (ULONG64)physical.QuadPart,request->Bytes);
    if(!mapped) {
        if(failureStage) *failureStage=4;
        BOOLEAN unmapped=NvxGspUnmapGartRange(engine,firstPage,pageCount);
        LogStr("NVX [GART]: map failed id=");LogHex(id);
        LogStr(" first_page=");LogHex(firstPage);LogStr(" pages=");
        LogHex(pageCount);LogStr(" cleanup_unmap=");LogHex(unmapped);
        LogStr("\n");
        if(unmapped) {
            if(Nvx3dLockBuffers()) {
                entry=Nvx3dFindBuffer(engine,id);
                if(entry&&entry->Busy&&entry->SystemVirtual==virtualAddress) {
                    if(entry->SystemMdl)
                        NvxMdlFreeGartBacking(entry->SystemMdl,virtualAddress);
                    else
                        VideoPortFreeCommonBuffer(engine,request->Bytes,
                                                  virtualAddress,physical,FALSE);
                    /* Mapping was attempted, so keep these pages quarantined
                     * even after a confirmed clear. */
                    VideoPortZeroMemory(entry,sizeof(*entry));
                }
                Nvx3dUnlockBuffers();
            }
        } else {
            LogStr("NVX [GART]: map invalidate failed; retaining BO backing and VA id=");
            LogHex(id);LogStr(" gpuva=");LogHex(gpuVa);LogStr("\n");
        }
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }

    if(!Nvx3dLockBuffers()) {
        if(failureStage) *failureStage=5;
        /* Leave the mapping and backing retained; exposing or freeing it
         * without committing ownership would be unsafe. */
        LogStr("NVX [GART]: buffer lock timeout after mapping id=");
        LogHex(id);LogStr(" first_page=");LogHex(firstPage);
        LogStr(" pages=");LogHex(pageCount);LogStr("\n");
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    entry=Nvx3dFindBuffer(engine,id);
    if(!entry||!entry->Busy||entry->SystemVirtual!=virtualAddress) {
        if(failureStage) *failureStage=6;
        LogStr("NVX [GART]: pending allocation changed before commit id=");
        LogHex(id);LogStr(" entry=");LogHex((ULONG64)entry);
        LogStr(" busy=");LogHex(entry&&entry->Busy);
        LogStr(" system=");LogHex((ULONG64)(entry?entry->SystemVirtual:NULL));
        LogStr(" expected=");LogHex((ULONG64)virtualAddress);LogStr("\n");
        Nvx3dUnlockBuffers();
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    entry->Busy=FALSE;
    entry->ClientToken=request->ClientToken;
    entry->AllocationToken=request->AllocationToken;
    request->BufferId=id;
    request->GpuVa=gpuVa;
    Nvx3dUnlockBuffers();
    /* Batch submission is ready once any user BO has a committed GPU
       mapping. GART-backed Nouveau vertex/push buffers are sufficient; this
       flag must not depend on a separate FB allocation having happened. */
    engine->GspGraphicsUserAllocReady=TRUE;
    if(failureStage) *failureStage=0;
    if(useMdl&&__sync_bool_compare_and_swap(&NvxMdlGartLogged,0U,1U)) {
        ULONG pages=request->Bytes>>12,runs=pages?1U:0U,index;
        ULONG_PTR *pfns=(ULONG_PTR *)pfnArray;
        for(index=1;index<pages;index++)
            if(pfns[index]!=pfns[index-1]+1U) runs++;
        LogStr("NVX [GART-MDL]: mapped cpu_cache=uncached bytes=");
        LogHex(request->Bytes);
        LogStr(" pages=");LogHex(pages);LogStr(" physical_runs=");
        LogHex(runs);LogStr(" first_pfn=");
        LogHex(pages?(ULONG64)pfns[0]:0);LogStr(" last_pfn=");
        LogHex(pages?(ULONG64)pfns[pages-1]:0);LogStr(" gpu_va=");
        LogHex(gpuVa);LogStr("\n");
    }
#if NVX_TRACE_ALLOCATIONS
    LogStr("NVX [GART]: committed client BO id=");LogHex(id);
    LogStr(" va=");LogHex(gpuVa);LogStr(" bytes=");LogHex(request->Bytes);
    LogStr(" pages=");LogHex(pageCount);LogStr("\n");
#endif
    return TRUE;
}

static BOOLEAN Nvx3dFindRmRangeInIntervalLocked(
    PNVX_DEVICE_EXTENSION engine,NVX_3D_ALLOC_BUFFER *request,ULONG slot,
    ULONG64 start,ULONG64 end,ULONG alignment,ULONG64 *rangeStart)
{
    ULONG64 candidate;
    ULONG i;
    if(start>=end||start>~0ULL-(alignment-1ULL)) return FALSE;
    candidate=(start+(alignment-1ULL))&~((ULONG64)alignment-1ULL);
    for(;;) {
        BOOLEAN moved=FALSE;
        if(engine->NativeDisplayInstance) {
            ULONG64 instance=engine->NativeDisplayInstance;
            if(candidate<instance+0x10000ULL &&
               instance<candidate+request->Bytes) {
                candidate=(instance+0x10000ULL+alignment-1ULL)&
                          ~((ULONG64)alignment-1ULL);
            }
        }
        if(candidate>end||request->Bytes>end-candidate) return FALSE;
        for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++) {
            NVX_3D_USER_BUFFER_ENTRY *other=&engine->Nvx3dBuffers[i];
            ULONG64 otherStart,otherEnd;
            if(!other->Id||i==slot) continue;
            if(other->RmMemoryHandle)
                otherStart=other->RmPhysicalOffset;
            else if(other->GpuVa>=engine->GspVramGpuVa)
                otherStart=other->GpuVa-engine->GspVramGpuVa;
            else continue; /* system-memory/GART BO */
            if(otherStart>~0ULL-other->Bytes) continue;
            otherEnd=otherStart+other->Bytes;
            if(candidate<otherEnd&&otherStart<candidate+request->Bytes) {
                if(otherEnd>~0ULL-(alignment-1ULL)) return FALSE;
                candidate=(otherEnd+(alignment-1ULL))&
                    ~((ULONG64)alignment-1ULL);
                moved=TRUE;
                /* Keep sweeping instead of rescanning from slot 0: restarting
                 * made every allocation O(live buffers * slots) under the
                 * buffer lock, which stalled Nine/WineD3D device setup. The
                 * candidate only ever moves up, so repeated passes reach the
                 * same first-fit address. */
            }
        }
        if(!moved) break;
    }
    if(rangeStart) *rangeStart=candidate;
    return TRUE;
}

/* Search the firmware-approved free framebuffer range around the two fixed
 * scanout windows. The display surfaces live at offsets 0 and 32 MiB, so
 * starting every allocation after both surfaces needlessly strands the gap
 * between them. The caller holds Nvx3dBuffersLock. */
static BOOLEAN Nvx3dFindRmRangeLocked(PNVX_DEVICE_EXTENSION engine,
    NVX_3D_ALLOC_BUFFER *request,ULONG slot,ULONG64 *rangeStart)
{
    PNVX_DEVICE_EXTENSION primary,secondary;
    ULONG64 start,end,primaryBytes,secondaryBytes,secondScanout=0x2000000ULL;
    ULONG alignment=request->Alignment;
    if(alignment<NVX_3D_VRAM_PTE_ALIGNMENT)
        alignment=NVX_3D_VRAM_PTE_ALIGNMENT;
    if(!engine||!request||!rangeStart||!engine->GspFbLayoutValid||
       !engine->GspVramGpuVa||!engine->GspVramMapBytes||
       engine->GspFbFreeLimit==~0ULL) return FALSE;
    primary=engine->IsSecondaryDisplay?
        (PNVX_DEVICE_EXTENSION)engine->PrimaryDeviceExtension:engine;
    secondary=primary?(PNVX_DEVICE_EXTENSION)primary->SecondaryDeviceExtension:NULL;
    primaryBytes=Nvx3dMaxSurfaceBytes(primary);
    secondaryBytes=Nvx3dMaxSurfaceBytes(secondary);
    start=engine->GspFbFreeBase;
    end=engine->GspFbFreeLimit+1ULL;
    if(engine->OpenRmLifecycleState) {
        if(end<0x100000000ULL)
            end=0x100000000ULL;
    } else if(end>engine->GspVramMapBytes) {
        end=engine->GspVramMapBytes;
    }
    if(start>=end) return FALSE;

    if(secondaryBytes) {
        ULONG64 firstStart=start>primaryBytes?start:primaryBytes;
        ULONG64 firstEnd=secondScanout<end?secondScanout:end;
        ULONG64 secondStart;
        if(Nvx3dFindRmRangeInIntervalLocked(engine,request,slot,
            firstStart,firstEnd,alignment,rangeStart)) return TRUE;
        if(secondaryBytes>~0ULL-secondScanout) return FALSE;
        secondStart=secondScanout+secondaryBytes;
        if(secondStart<start) secondStart=start;
        return Nvx3dFindRmRangeInIntervalLocked(engine,request,slot,
            secondStart,end,alignment,rangeStart);
    }
    start=start>primaryBytes?start:primaryBytes;
    return Nvx3dFindRmRangeInIntervalLocked(engine,request,slot,
        start,end,alignment,rangeStart);
}

/* Register each normal Nouveau VRAM BO with OpenRM, while retaining the
   driver's established aperture VA and PTE mapping. Depth keeps its special
   allocator because the page kind is changed by the miniport. */
static BOOLEAN Nvx3dAllocateRmBuffer(PNVX_DEVICE_EXTENSION engine,
    NVX_3D_ALLOC_BUFFER *request,ULONG slot)
{
    NVX_3D_USER_BUFFER_ENTRY *entry=&engine->Nvx3dBuffers[slot];
    ULONG64 id,gpuVa=0,candidate;
    NVX_OPENRM_CLIENT_HANDLES rmClient;
    BOOLEAN haveRmClient=FALSE;
    ULONG memoryHandle,alignment=request->Alignment;
    if(alignment<NVX_3D_VRAM_PTE_ALIGNMENT)
        alignment=NVX_3D_VRAM_PTE_ALIGNMENT;
    engine->Nvx3dNextBufferId++;
    if(!engine->Nvx3dNextBufferId) engine->Nvx3dNextBufferId++;
    id=engine->Nvx3dNextBufferId;
    memoryHandle=0x70000000U|((ULONG)id&0x0fffffffU);
    if(memoryHandle==0x70000000U) memoryHandle++;
    if(!Nvx3dFindRmRangeLocked(engine,request,slot,&candidate)) {
        LogStr("NVX [RM-BO]: framebuffer heap exhausted bytes=");
        LogHex(request->Bytes);
        LogStr(" fbBase=");LogHex(engine->GspFbFreeBase);
        LogStr(" fbLimit=");LogHex(engine->GspFbFreeLimit);
        LogStr(" vramMap=");LogHex(engine->GspVramMapBytes);
        LogStr("\n");
        Nvx3dUnlockBuffers();return FALSE;
    }
    VideoPortZeroMemory(entry,sizeof(*entry));
    entry->Id=id;
    entry->ClientToken=0;
    entry->AllocationToken=0;
    entry->Bytes=request->Bytes;
    entry->Usage=request->Usage;
    entry->RequestUsage=request->Usage;
    entry->Width=request->Width;
    entry->Height=request->Height;
    entry->PitchBytes=request->PitchBytes;
    entry->TileMode=request->TileMode;
    entry->MemoryKind=request->MemoryKind;
    entry->Alignment=request->Alignment;
    entry->RmMemoryHandle=memoryHandle;
    entry->RmPhysicalOffset=candidate;
    entry->Busy=TRUE;
    if (engine->OpenRmLifecycleState) {
        haveRmClient = Nvx3dGetOpenRmClientLocked(engine, request->ClientToken, &rmClient);
    }
    Nvx3dUnlockBuffers();

    if (engine->OpenRmLifecycleState) {
        NV_MEMORY_ALLOCATION_PARAMS physAlloc, virtAlloc;
        NVOS21_PARAMETERS api;
        NVOS46_PARAMETERS mapDma;
        ULONG vaHandle = 0x78000000U | ((ULONG)id & 0x07ffffffU);
        BOOLEAN ok = FALSE;

        NvU32 rmType = NVOS32_TYPE_IMAGE;
        NvU32 rmZAttr = 0;
        if (request->MemoryKind == 1U) {
            rmType = NVOS32_TYPE_DEPTH;
            rmZAttr = DRF_DEF(OS32, _ATTR, _ZS_PACKING, _Z16);
        } else if (request->MemoryKind == 3U) {
            rmType = NVOS32_TYPE_DEPTH;
            rmZAttr = DRF_DEF(OS32, _ATTR, _ZS_PACKING, _S8Z24);
        } else if (request->MemoryKind == 4U) {
            rmType = NVOS32_TYPE_DEPTH;
            rmZAttr = DRF_DEF(OS32, _ATTR, _Z_TYPE, _FLOAT) |
                      DRF_DEF(OS32, _ATTR, _ZS_PACKING, _Z32_X24S8);
        } else if (request->MemoryKind == 5U) {
            rmType = NVOS32_TYPE_DEPTH;
            rmZAttr = DRF_DEF(OS32, _ATTR, _ZS_PACKING, _Z24S8);
        } else if (request->MemoryKind == 2U) {
            rmType = NVOS32_TYPE_DEPTH;
            rmZAttr = DRF_DEF(OS32, _ATTR, _ZS_PACKING, _S8) |
                      DRF_DEF(OS32, _ATTR, _DEPTH, _8);
        }

        VideoPortZeroMemory(&virtAlloc, sizeof(virtAlloc));
        virtAlloc.owner = HEAP_OWNER_RM_KERNEL_CLIENT;
        virtAlloc.type = rmType;
        virtAlloc.size = request->Bytes;
        virtAlloc.alignment = alignment;
        virtAlloc.attr = DRF_DEF(OS32, _ATTR, _PAGE_SIZE, _4KB) |
                         DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
                         DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS) |
                         (request->MemoryKind ? DRF_DEF(OS32, _ATTR, _FORMAT, _BLOCK_LINEAR) : 0U) |
                         rmZAttr;
        virtAlloc.format = request->MemoryKind;
        virtAlloc.flags = NVOS32_ALLOC_FLAGS_VIRTUAL |
                          NVOS32_ALLOC_FLAGS_ALIGNMENT_FORCE;
        ULONG useClient = haveRmClient ? rmClient.Client : engine->GspClientHandle;
        ULONG useDevice = haveRmClient ? rmClient.Device : engine->GspDeviceHandle;
        ULONG useVaSpace = haveRmClient ? rmClient.VaSpace : engine->GspVaSpaceHandle;
        virtAlloc.hVASpace = useVaSpace;
        VideoPortZeroMemory(&api, sizeof(api));
        api.hRoot = useClient;
        api.hObjectParent = useDevice;
        api.hObjectNew = vaHandle;
        api.hClass = NV50_MEMORY_VIRTUAL;
        api.pAllocParms = (NvP64)(ULONG_PTR)&virtAlloc;
        api.paramsSize = sizeof(virtAlloc);
        Nv04AllocKernel(&api);
        if (!api.status && virtAlloc.size) {
            VideoPortZeroMemory(&physAlloc, sizeof(physAlloc));
            physAlloc.owner = HEAP_OWNER_RM_KERNEL_CLIENT;
            physAlloc.type = rmType;
            physAlloc.size = request->Bytes;
            physAlloc.alignment = alignment;
            physAlloc.attr = DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
                             DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS) |
                             DRF_DEF(OS32, _ATTR, _COHERENCY, _UNCACHED) |
                             (request->MemoryKind ? DRF_DEF(OS32, _ATTR, _FORMAT, _BLOCK_LINEAR) : 0U) |
                             rmZAttr;
            physAlloc.format = request->MemoryKind;
            VideoPortZeroMemory(&api, sizeof(api));
            api.hRoot = useClient;
            api.hObjectParent = useDevice;
            api.hObjectNew = memoryHandle;
            api.hClass = NV01_MEMORY_LOCAL_USER;
            api.pAllocParms = (NvP64)(ULONG_PTR)&physAlloc;
            api.paramsSize = sizeof(physAlloc);
            Nv04AllocKernel(&api);
            if (!api.status && physAlloc.size) {
                VideoPortZeroMemory(&mapDma, sizeof(mapDma));
                mapDma.hClient = useClient;
                mapDma.hDevice = useDevice;
                mapDma.hDma = vaHandle;
                mapDma.hMemory = memoryHandle;
                mapDma.length = request->Bytes;
                mapDma.flags = (NVOS46_FLAGS_PAGE_SIZE_4KB << 8) |
                               (NVOS46_FLAGS_DMA_OFFSET_FIXED_TRUE << 15);
                mapDma.dmaOffset = virtAlloc.offset;
                Nv04MapMemoryDmaKernel(&mapDma);
                if (!mapDma.status && mapDma.dmaOffset) {
                    gpuVa = mapDma.dmaOffset;
                    ok = TRUE;
                }
            }
        }
        if (ok) {
            static ULONG s_vramBoLogCount = 0;
            if (s_vramBoLogCount < 16U) {
                s_vramBoLogCount++;
                LogStr("NVX [RM-BO]: VRAM id=");LogHex(id);
                LogStr(" client=");LogHex(useClient);
                LogStr(" vaSpace=");LogHex(useVaSpace);
                LogStr(" gpuVa=");LogHex(gpuVa);
                LogStr(" bytes=");LogHex(request->Bytes);
                LogStr(" kind=");LogHex(request->MemoryKind);
                LogStr("\n");
            }
        }
        if (!ok) {
            LogStr("NVX [RM-BO]: OpenRM VRAM alloc failed st=");
            LogHex(api.status); LogStr("\n");
            if (Nvx3dLockBuffers()) {
                entry = Nvx3dFindBuffer(engine, id);
                if (entry && entry->Busy && entry->RmMemoryHandle == memoryHandle)
                    VideoPortZeroMemory(entry, sizeof(*entry));
                Nvx3dUnlockBuffers();
            }
            request->BufferId = request->GpuVa = 0;
            return FALSE;
        }
    } else
    if(!NvxGspAllocateVramBo(engine,memoryHandle,candidate,request->Bytes,
                             alignment,&gpuVa)) {
        LogStr("NVX [RM-BO]: OpenRM FB page-list allocation failed bytes=");
        LogHex(request->Bytes);LogStr(" offset=");LogHex(candidate);
        LogStr(" alignment=");LogHex(alignment);LogStr(" kind=");
        LogHex(request->MemoryKind);LogStr("\n");
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,id);
            if(entry&&entry->Busy&&entry->RmMemoryHandle==memoryHandle)
                VideoPortZeroMemory(entry,sizeof(*entry));
            Nvx3dUnlockBuffers();
        }
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    if(!Nvx3dLockBuffers()) {
        /* The mapping is live. Leave the entry retained and busy for safe
           cleanup rather than losing the RM handle. */
        LogStr("NVX [RM-BO]: buffer lock timeout after registration id=");
        LogHex(id);LogStr(" handle=");LogHex(memoryHandle);
        LogStr(" va=");LogHex(gpuVa);LogStr("\n");
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    entry=Nvx3dFindBuffer(engine,id);
    if(!entry||!entry->Busy||entry->RmMemoryHandle!=memoryHandle) {
        Nvx3dUnlockBuffers();
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    entry->GpuVa=gpuVa;
    entry->RmGpuVa=gpuVa;
    entry->RmMemoryRegistered=TRUE;
    Nvx3dUnlockBuffers();

    if(request->MemoryKind &&
       !engine->OpenRmLifecycleState &&
       !NvxGspSetVramRangeKind(engine,gpuVa,request->Bytes,
                                request->MemoryKind,TRUE)) {
        LogStr("NVX [RM-BO]: failed to install requested Nouveau PTE kind id=");
        LogHex(id);LogStr(" kind=");LogHex(request->MemoryKind);LogStr("\n");
        if(NvxGspFreeVramBo(engine,memoryHandle,gpuVa)&&Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,id);
            if(entry&&entry->Busy&&entry->RmMemoryHandle==memoryHandle)
                VideoPortZeroMemory(entry,sizeof(*entry));
            Nvx3dUnlockBuffers();
        }
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }

    if (engine->OpenRmLifecycleState) {
        NVOS33_PARAMETERS mapCpu;
        NVOS34_PARAMETERS unmapCpu;
        VideoPortZeroMemory(&mapCpu, sizeof(mapCpu));
        mapCpu.hClient = engine->GspClientHandle;
        mapCpu.hDevice = engine->GspSubdeviceHandle;
        mapCpu.hMemory = memoryHandle;
        mapCpu.length = request->Bytes;
        (void)Nvx3dMapOpenRmMemoryKernel(&mapCpu);
        if (!mapCpu.status && mapCpu.pLinearAddress) {
            VideoPortZeroMemory((PVOID)(ULONG_PTR)mapCpu.pLinearAddress, request->Bytes);
            VideoPortZeroMemory(&unmapCpu, sizeof(unmapCpu));
            unmapCpu.hClient = engine->GspClientHandle;
            unmapCpu.hDevice = engine->GspSubdeviceHandle;
            unmapCpu.hMemory = memoryHandle;
            unmapCpu.pLinearAddress = mapCpu.pLinearAddress;
            Nv04UnmapMemoryKernel(&unmapCpu);
        }
    } else
    if(!Nvx3dFillBuffer(engine,gpuVa,request->Bytes,request->Usage)) {
        LogStr("NVX [RM-BO]: initial RM-backed BO clear failed id=");
        LogHex(id);LogStr(" va=");LogHex(gpuVa);LogStr("\n");
        if(request->MemoryKind)
            (void)NvxGspSetVramRangeKind(engine,gpuVa,request->Bytes,0U,FALSE);
        if(NvxGspFreeVramBo(engine,memoryHandle,gpuVa)&&Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,id);
            if(entry&&entry->Busy&&entry->RmMemoryHandle==memoryHandle)
                VideoPortZeroMemory(entry,sizeof(*entry));
            Nvx3dUnlockBuffers();
        }
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    if(!Nvx3dLockBuffers()) {
        LogStr("NVX [RM-BO]: final buffer lock timeout id=");
        LogHex(id);LogStr("\n");
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    entry=Nvx3dFindBuffer(engine,id);
    if(!entry||!entry->Busy||entry->RmMemoryHandle!=memoryHandle) {
        Nvx3dUnlockBuffers();
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    entry->Busy=FALSE;
    entry->ClientToken=request->ClientToken;
    entry->AllocationToken=request->AllocationToken;
    request->BufferId=id;
    request->GpuVa=gpuVa;
    Nvx3dUnlockBuffers();
    engine->GspGraphicsUserAllocReady=TRUE;
#if NVX_TRACE_HOTPATH
    LogStr("NVX [RM-BO]: committed client BO id=");LogHex(id);
    LogStr(" handle=");LogHex(memoryHandle);LogStr(" va=");LogHex(gpuVa);
    LogStr(" bytes=");LogHex(request->Bytes);LogStr("\n");
#endif
    return TRUE;
}

static BOOLEAN Nvx3dAllocateBuffer(PNVX_DEVICE_EXTENSION engine,
    NVX_3D_ALLOC_BUFFER *request)
{
    ULONG i,slot=NVX_3D_USER_BUFFER_SLOTS;
    ULONG64 start,end,candidate;
    ULONG alignment=request->Alignment;
    if(!engine||!request||!Nvx3dValidateAlloc(request)||
       (engine->OpenRmLifecycleState && !engine->OpenRmGpuStateReady)||
       !request->AllocationToken||!Nvx3dLockBuffers()) {
        LogStr("NVX [3D-ALLOC]: request rejected before heap scan.\n");
        return FALSE;
    }
    if(engine->GspChannelFaulted) {
        Nvx3dUnlockBuffers();
        return FALSE;
    }
    if(!Nvx3dClientAcceptsWorkLocked(engine,request->ClientToken)) {
        LogStr("NVX [3D-ALLOC]: inactive client session token=");
        LogHex(request->ClientToken);LogStr("\n");
        Nvx3dUnlockBuffers();
        return FALSE;
    }
    if(!engine->GspCopyVerified) {
        NVX_OPENRM_CLIENT_HANDLES rmClient;
        if(!(request->Usage&NVX_3D_USAGE_GART_BUFFER) ||
           !Nvx3dGetOpenRmClientLocked(engine,request->ClientToken,&rmClient)) {
            Nvx3dUnlockBuffers();
            return FALSE;
        }
    }
    if(request->ClientToken) {
        for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++) {
            NVX_3D_USER_BUFFER_ENTRY *entry=&engine->Nvx3dBuffers[i];
            if(entry->Id&&entry->ClientToken==request->ClientToken&&
               entry->AllocationToken==request->AllocationToken) {
                if(entry->Bytes!=request->Bytes||
                   entry->RequestUsage!=request->Usage||
                   entry->Width!=request->Width||entry->Height!=request->Height||
                   entry->PitchBytes!=request->PitchBytes||
                   entry->TileMode!=request->TileMode||
                   entry->MemoryKind!=request->MemoryKind||
                   entry->Alignment!=request->Alignment) {
                    Nvx3dUnlockBuffers();return FALSE;
                }
                request->BufferId=entry->Id;request->GpuVa=entry->GpuVa;
#if NVX_TRACE_ALLOCATIONS
                LogStr("NVX [3D-ALLOC]: replay token=");
                LogHex(request->ClientToken);LogStr(" id=");
                LogHex(request->BufferId);LogStr("\n");
#endif
                Nvx3dUnlockBuffers();return TRUE;
            }
        }
    }
    if(request->Usage&NVX_3D_USAGE_DEPTH_TARGET) {
        for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++) {
            NVX_3D_USER_BUFFER_ENTRY *entry=&engine->Nvx3dBuffers[i];
            if(entry->Id&&!entry->Busy&&
               (entry->Usage&NVX_3D_USAGE_DEPTH_TARGET)&&
               entry->Bytes==request->Bytes&&entry->Usage==request->Usage&&
               entry->Width==request->Width&&entry->Height==request->Height&&
               entry->PitchBytes==request->PitchBytes&&
               entry->TileMode==request->TileMode) {
                /* A pooled depth allocation is already initialized and idle.
                   Busy protects an in-progress kernel operation; returning it
                   busy would make the caller's first submit fail validation. */
                entry->ClientToken=request->ClientToken;
                entry->AllocationToken=request->AllocationToken;
                entry->Alignment=request->Alignment;
                request->BufferId=entry->Id;request->GpuVa=entry->GpuVa;
                LogStr("NVX [3D-ALLOC]: reused depth pool id=");
                LogHex(entry->Id);LogStr(" va=");LogHex(entry->GpuVa);
                LogStr("\n");
                Nvx3dUnlockBuffers();return TRUE;
            }
        }
    }
    for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++)
        if(!engine->Nvx3dBuffers[i].Id) {slot=i;break;}
    if(slot==NVX_3D_USER_BUFFER_SLOTS) {
        Nvx3dLogUserBufferTablePressureLocked(engine,request->ClientToken);
        Nvx3dUnlockBuffers();return FALSE;
    }
    if(request->Usage&NVX_3D_USAGE_GART_BUFFER)
        return Nvx3dAllocateGartBuffer(engine,request,slot,NULL);
    if(!(request->Usage&NVX_3D_USAGE_DEPTH_TARGET)) {
        /* Nouveau/WineD3D may request large ordinary linear allocations that
         * exceed the currently firmware-approved contiguous VRAM heap. Route
         * only untyped generic BOs to the existing GART path; render targets,
         * tiled surfaces and depth allocations still require VRAM placement. */
        if(request->Usage==0&&request->MemoryKind==0&&request->TileMode==0&&
           request->Width==0&&request->Height==0&&request->PitchBytes==0&&
           engine->GspGartReady&&engine->DmaAdapter&&
           !Nvx3dFindRmRangeLocked(engine,request,slot,&candidate)) {
            LogStr("NVX [3D-ALLOC]: safe VRAM heap has no fit; using GART for generic linear BO bytes=");
            LogHex(request->Bytes);LogStr(" client=");
            LogHex(request->ClientToken);LogStr("\n");
            ULONG failureStage=0;
            BOOLEAN allocated=Nvx3dAllocateGartBuffer(engine,request,slot,
                                                       &failureStage);
            LogStr("NVX [3D-ALLOC]: GART fallback result=");
            LogHex(allocated);LogStr(" failure_stage=");
            LogHex(failureStage);LogStr(" bytes=");
            LogHex(request->Bytes);LogStr("\n");
            return allocated;
        }
        return Nvx3dAllocateRmBuffer(engine,request,slot);
    }
    if(!Nvx3dHeapBounds(engine,&start,&end)) {
        Nvx3dUnlockBuffers();return FALSE;
    }
    /* The GPU VRAM mapping uses 64 KiB leaf PTEs. A depth target may change
       the PTE kind for its entire leaf, so keep all allocations at least
       leaf-aligned and reserve the depth page without sharing the leaf. */
    /* Preserve the client's alignment, with a 64 KiB minimum for the VRAM
       PTE leaf. Code/TLS requests that need 128 KiB already say so; forcing
       that alignment on small tiled surfaces wastes every other 64 KiB slot. */
    if(alignment<NVX_3D_VRAM_PTE_ALIGNMENT)
        alignment=NVX_3D_VRAM_PTE_ALIGNMENT;
    candidate=(start+(alignment-1ULL))&~((ULONG64)alignment-1ULL);
    for(;;) {
        BOOLEAN moved=FALSE;
        if(candidate>end||request->Bytes>end-candidate) {
            LogStr("NVX [3D-ALLOC]: VRAM heap exhausted bytes=");
            LogHex(request->Bytes);LogStr(" candidate=");LogHex(candidate);
            LogStr(" end=");LogHex(end);LogStr("\n");
            Nvx3dUnlockBuffers();return FALSE;
        }
        for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++) {
            NVX_3D_USER_BUFFER_ENTRY *entry=&engine->Nvx3dBuffers[i];
            ULONG64 entryStart,entryEnd;
            if(!entry->Id) continue;
            entryStart=entry->GpuVa-engine->GspVramGpuVa;
            entryEnd=entryStart+entry->Bytes;
            if(candidate<entryEnd&&entryStart<candidate+request->Bytes) {
                candidate=(entryEnd+(alignment-1ULL))&
                    ~((ULONG64)alignment-1ULL);
                moved=TRUE;
                /* Keep sweeping; restarting at slot 0 was O(live*slots). */
            }
        }
        if(!moved) break;
    }
    if(request->Usage&NVX_3D_USAGE_DEPTH_TARGET)
        candidate=(candidate+(alignment-1ULL))&~((ULONG64)alignment-1ULL);
    if(candidate>end||request->Bytes>end-candidate) {
        LogStr("NVX [3D-ALLOC]: aligned VRAM range exhausted bytes=");
        LogHex(request->Bytes);LogStr(" candidate=");LogHex(candidate);
        LogStr(" end=");LogHex(end);LogStr("\n");
        Nvx3dUnlockBuffers();return FALSE;
    }
    engine->Nvx3dNextBufferId++;
    if(!engine->Nvx3dNextBufferId) engine->Nvx3dNextBufferId++;
    engine->Nvx3dBuffers[slot].Id=engine->Nvx3dNextBufferId;
    engine->Nvx3dBuffers[slot].GpuVa=engine->GspVramGpuVa+candidate;
    engine->Nvx3dBuffers[slot].DepthGpuVa=
        (request->Usage&NVX_3D_USAGE_DEPTH_TARGET)?
        engine->GspVramGpuVa+candidate+NVX_3D_DEPTH_TARGET_OFFSET:0;
    engine->Nvx3dBuffers[slot].ClientToken=request->ClientToken;
    engine->Nvx3dBuffers[slot].AllocationToken=request->AllocationToken;
    engine->Nvx3dBuffers[slot].Bytes=request->Bytes;
    engine->Nvx3dBuffers[slot].Usage=request->Usage;
    engine->Nvx3dBuffers[slot].RequestUsage=request->Usage;
    engine->Nvx3dBuffers[slot].Width=request->Width;
    engine->Nvx3dBuffers[slot].Height=request->Height;
    engine->Nvx3dBuffers[slot].PitchBytes=request->PitchBytes;
    engine->Nvx3dBuffers[slot].TileMode=request->TileMode;
    engine->Nvx3dBuffers[slot].MemoryKind=request->MemoryKind;
    engine->Nvx3dBuffers[slot].Alignment=request->Alignment;
    engine->Nvx3dBuffers[slot].Busy=TRUE;
    request->BufferId=engine->Nvx3dBuffers[slot].Id;
    request->GpuVa=engine->Nvx3dBuffers[slot].GpuVa;
    Nvx3dUnlockBuffers();
    if((request->Usage&NVX_3D_USAGE_DEPTH_TARGET) &&
       (request->Bytes<NVX_3D_DEPTH_TARGET_TOTAL_BYTES ||
        !NvxGspSetVramRangeKind(engine,
            request->GpuVa+NVX_3D_DEPTH_TARGET_OFFSET,
            request->Bytes-NVX_3D_DEPTH_TARGET_OFFSET,
            (request->Usage&NVX_3D_USAGE_DEPTH_ZF32)?6U:
            (request->Usage&NVX_3D_USAGE_DEPTH_S8Z24)?3U:5U,TRUE))) {
        if(engine->Nvx3dBuffers[slot].DepthGpuVa)
            (void)NvxGspSetVramRangeKind(engine,
                request->GpuVa+NVX_3D_DEPTH_TARGET_OFFSET,
                request->Bytes-NVX_3D_DEPTH_TARGET_OFFSET,0U,FALSE);
        if(Nvx3dLockBuffers()) {
            PNVX_3D_USER_BUFFER_ENTRY entry=Nvx3dFindBuffer(engine,request->BufferId);
            if(entry) VideoPortZeroMemory(entry,sizeof(*entry));
            Nvx3dUnlockBuffers();
        }
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    if(!Nvx3dFillBuffer(engine,request->GpuVa,request->Bytes,request->Usage)) {
        LogStr("NVX [3D-ALLOC]: initial clear/fill failed id=");
        LogHex(request->BufferId);LogStr("\n");
        if(request->Usage&NVX_3D_USAGE_DEPTH_TARGET)
            (void)NvxGspSetVramRangeKind(engine,
                request->GpuVa+NVX_3D_DEPTH_TARGET_OFFSET,
                request->Bytes-NVX_3D_DEPTH_TARGET_OFFSET,0U,FALSE);
        if(Nvx3dLockBuffers()) {
            PNVX_3D_USER_BUFFER_ENTRY entry=Nvx3dFindBuffer(engine,request->BufferId);
            if(entry) VideoPortZeroMemory(entry,sizeof(*entry));
            Nvx3dUnlockBuffers();
        }
        request->BufferId=request->GpuVa=0;
        return FALSE;
    }
    if(Nvx3dLockBuffers()) {
        PNVX_3D_USER_BUFFER_ENTRY entry=Nvx3dFindBuffer(engine,request->BufferId);
        if(entry) entry->Busy=FALSE;
        Nvx3dUnlockBuffers();
    }
    engine->GspGraphicsUserAllocReady=TRUE;
    LogStr("NVX [3D-ALLOC]: committed id=");LogHex(request->BufferId);
    LogStr(" slot=");LogHex(slot);LogStr(" engine=");LogHex((ULONG64)engine);
    LogStr(" va=");LogHex(request->GpuVa);LogStr(" usage=");
    LogHex(request->Usage);LogStr("\n");
    return TRUE;
}

static BOOLEAN Nvx3dFreeBuffer(PNVX_DEVICE_EXTENSION engine,ULONG64 id,
                              ULONG64 clientToken)
{
    NVX_3D_USER_BUFFER_ENTRY saved;
    PNVX_3D_USER_BUFFER_ENTRY entry;
    if(!engine||!id||!clientToken||!Nvx3dLockBuffers()) {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
    entry=Nvx3dFindBuffer(engine,id);
    if(!entry) {
        /* ExtEscape can be replayed by the dual-head display path after the
           first identical free already released the monotonically unique ID. */
        Nvx3dUnlockBuffers();return TRUE;
    }
    if(entry->ClientToken!=clientToken||
       !Nvx3dClientSessionActiveLocked(engine,clientToken)) {
        Nvx3dUnlockBuffers();{LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
    }
    if(entry->CopyRefs) {
        ULONG copySlot=entry->CopySlot;
        ULONG64 copyFence=entry->CopyFence;
        if(entry->Busy) {Nvx3dUnlockBuffers();{LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}}
        entry->Busy=TRUE;Nvx3dUnlockBuffers();
        if(!copyFence||!NvxGspWaitCopyFence(engine,copySlot,copyFence,5000U)) {
            if(Nvx3dLockBuffers()) {
                entry=Nvx3dFindBuffer(engine,id);
                if(entry&&entry->ClientToken==clientToken) entry->Busy=FALSE;
                Nvx3dUnlockBuffers();
            }
            {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        }
        Nvx3dReapPendingCopies(engine);
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,id);
            if(entry&&entry->ClientToken==clientToken) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        return Nvx3dFreeBuffer(engine,id,clientToken);
    }
    if(entry->InFlightRefs) {
        ULONG64 lastFence=entry->LastFence;
        if(entry->Busy) {Nvx3dUnlockBuffers();{LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}}
        entry->PendingFree=TRUE;entry->Busy=TRUE;
        Nvx3dUnlockBuffers();
        if(!lastFence||!NvxGspWaitUserFence(engine,lastFence,5000U)) {
            if(Nvx3dLockBuffers()) {
                entry=Nvx3dFindBuffer(engine,id);
                if(entry&&entry->ClientToken==clientToken) entry->Busy=FALSE;
                Nvx3dUnlockBuffers();
            }
            {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        }
        Nvx3dReapPendingBatches(engine);
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,id);
            if(entry&&entry->ClientToken==clientToken) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        return Nvx3dFreeBuffer(engine,id,clientToken);
    }
    if(entry->Usage&NVX_3D_USAGE_DEPTH_TARGET) {
        if(!entry->Busy) {
            /* A pooled depth surface is no longer owned by the session that
               released it; the next allocation assigns a fresh session. */
            entry->ClientToken=0;
            entry->AllocationToken=0;
            entry->PendingFree=FALSE;
            Nvx3dUnlockBuffers();return TRUE;
        }
        saved=*entry;Nvx3dUnlockBuffers();
        if(!Nvx3dLockBuffers()) {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        entry=Nvx3dFindBuffer(engine,id);
        if(entry&&entry->Busy&&entry->GpuVa==saved.GpuVa)
            entry->Busy=FALSE;
        Nvx3dUnlockBuffers();
#if NVX_TRACE_HOTPATH
        LogStr("NVX [3D-FREE]: retained depth pool id=");LogHex(id);
        LogStr(" va=");LogHex(saved.GpuVa);LogStr("\n");
#endif
        return TRUE;
    }
    if(entry->Busy) {
        if((entry->Usage&NVX_3D_USAGE_GART_BUFFER)&&
           entry->GartUnmapPending) {
            /* Retry only the failed invalidate/unmap; the backing remains
               owned and inaccessible to ordinary map/submit operations. */
            saved=*entry;
            Nvx3dUnlockBuffers();
            if(!NvxGspUnmapGartRange(engine,saved.GartFirstPage,
                                     saved.GartPageCount))
                {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
            if(!Nvx3dLockBuffers()) {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
            entry=Nvx3dFindBuffer(engine,id);
            if(entry&&entry->Busy&&entry->GartUnmapPending&&
               entry->SystemVirtual==saved.SystemVirtual) {
                Nvx3dFreeGartBacking(engine,saved.Bytes,saved.SystemMdl,
                    saved.SystemVirtual,saved.UserVirtual,saved.SystemPhysical);
                (void)NvxGartRelease(&engine->GspGartHeap,saved.GartFirstPage,
                                     saved.GartPageCount);
                VideoPortZeroMemory(entry,sizeof(*entry));
            }
            Nvx3dUnlockBuffers();
            return TRUE;
        }
        LogStr("NVX [3D-FREE]: missing or busy id=");LogHex(id);
        LogStr(" engine=");LogHex((ULONG64)engine);
        LogStr(" missing=");LogHex(entry?0U:1U);
        LogStr(" busy=");LogHex(entry?entry->Busy:0U);LogStr("\n");
        Nvx3dUnlockBuffers();{LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
    }
    entry->Busy=TRUE;saved=*entry;Nvx3dUnlockBuffers();
#if NVX_TRACE_HOTPATH
    LogStr("NVX [3D-FREE]: found id=");LogHex(id);
    LogStr(" engine=");LogHex((ULONG64)engine);
    LogStr(" va=");LogHex(saved.GpuVa);LogStr(" usage=");
    LogHex(saved.Usage);LogStr("\n");
#endif
    if(saved.Usage&NVX_3D_USAGE_GART_BUFFER) {
        if(saved.RmApiOwned) {
            NVX_OPENRM_CLIENT_HANDLES rmClient;
            BOOLEAN haveClient=FALSE;
            if(Nvx3dLockBuffers()) {
                haveClient=Nvx3dGetOpenRmClientLocked(engine,clientToken,
                                                       &rmClient);
                Nvx3dUnlockBuffers();
            }
            /* An RM client that is already gone (ICD freed it first, or the
               process exited) released its child objects; treat the free as
               done instead of leaking the table slot forever. */
            BOOLEAN rmGone=!haveClient;
            if(saved.UserMapMdl) {
                /* Remove the ring-3 mapping before RM releases the pages.
                   A dead process's address space is gone (UserVirtual was
                   cleared by the reaper); only the MDL needs freeing. */
                Nvx3dReleaseUserMapMdl(saved.UserMapMdl,saved.UserVirtual);
                if(Nvx3dLockBuffers()) {
                    entry=Nvx3dFindBuffer(engine,id);
                    if(entry&&entry->Busy&&entry->UserMapMdl==saved.UserMapMdl) {
                        entry->UserMapMdl=NULL;
                        entry->UserVirtual=NULL;
                    }
                    Nvx3dUnlockBuffers();
                }
                saved.UserVirtual=NULL;
                saved.UserMapMdl=NULL;
            }
            if(saved.RmImported) {
                /* The client owns the RM object: drop only our kernel CPU
                   view of it (the CE alias is released below). */
                if(!rmGone&&saved.SystemVirtual) {
                    NVOS34_PARAMETERS unmap;
                    VideoPortZeroMemory(&unmap,sizeof(unmap));
                    unmap.hClient=rmClient.Client;unmap.hDevice=rmClient.Device;
                    unmap.hMemory=saved.RmMemoryHandle;
                    unmap.pLinearAddress=(NvP64)(ULONG_PTR)saved.SystemVirtual;
                    Nv04UnmapMemoryKernel(&unmap);
                }
            } else
            if(!rmGone && saved.RmMemoryHandle) {
                g_Nvx3dOpenRmLastStatus=0;
                if(!Nvx3dOpenRmFreeHandle(rmClient.Client,rmClient.Device,
                                          saved.RmMemoryHandle)) {
                    if(g_Nvx3dOpenRmLastStatus==0x23U||g_Nvx3dOpenRmLastStatus==0x33U) rmGone=TRUE;
                    else {
                        if(Nvx3dLockBuffers()) {
                            entry=Nvx3dFindBuffer(engine,id);
                            if(entry&&entry->Busy) entry->Busy=FALSE;
                            Nvx3dUnlockBuffers();
                        }
                        {LogStr("NVX [FREE-FAIL]: RM memory free status=");LogHex(g_Nvx3dOpenRmLastStatus);
                         LogStr(" handle=");LogHex(saved.RmMemoryHandle);
                         LogStr(" client=");LogHex(rmClient.Client);LogStr("\n");return FALSE;}
                    }
                }
            }
            if(saved.RmMemoryHandle) {
                /* Busy was claimed by this free operation; record the RM
                 * destructor's success before taking the table lock again so
                 * a lock timeout cannot cause a duplicate free on retry. */
                entry->RmMemoryHandle=0;
                entry->RmMemoryRegistered=FALSE;
                entry->SystemVirtual=NULL;
                entry->UserVirtual=NULL;
                entry->RmGpuVa=0;
            }
            if(!rmGone && saved.RmVaHandle &&
               (g_Nvx3dOpenRmLastStatus=0,
                !Nvx3dOpenRmFreeHandle(rmClient.Client,rmClient.Device,
                                       saved.RmVaHandle)) &&
               g_Nvx3dOpenRmLastStatus!=0x23U&&g_Nvx3dOpenRmLastStatus!=0x33U) {
                if(Nvx3dLockBuffers()) {
                    entry=Nvx3dFindBuffer(engine,id);
                    if(entry&&entry->Busy) entry->Busy=FALSE;
                    Nvx3dUnlockBuffers();
                }
                {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
            }
            entry->RmVaHandle=0;
            if(saved.RmKernelVaHandle)
                (void)Nvx3dOpenRmFreeHandle(engine->GspClientHandle,
                                            engine->GspDeviceHandle,
                                            saved.RmKernelVaHandle);
            if(saved.RmKernelMemHandle)
                (void)Nvx3dOpenRmFreeHandle(engine->GspClientHandle,
                                            engine->GspDeviceHandle,
                                            saved.RmKernelMemHandle);
            if(!Nvx3dLockBuffers()) {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
            entry=Nvx3dFindBuffer(engine,id);
            if(entry&&entry->Busy&&entry->RmMemoryHandle==0&&
               entry->RmVaHandle==0)
                VideoPortZeroMemory(entry,sizeof(*entry));
            Nvx3dUnlockBuffers();
            return TRUE;
        }
        if(!saved.SystemVirtual||!saved.GartPageCount) {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        VideoPortZeroMemory(saved.SystemVirtual,saved.Bytes);
        __sync_synchronize();
        if(!NvxGspUnmapGartRange(engine,saved.GartFirstPage,
                                 saved.GartPageCount)) {
            if(Nvx3dLockBuffers()) {
                entry=Nvx3dFindBuffer(engine,id);
                if(entry&&entry->Busy&&entry->SystemVirtual==saved.SystemVirtual)
                    entry->GartUnmapPending=TRUE;
                Nvx3dUnlockBuffers();
            }
            LogStr("NVX [GART]: TLB invalidate unconfirmed; retaining BO backing id=");
            LogHex(id);LogStr("\n");
            {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        }
        if(!Nvx3dLockBuffers()) {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        entry=Nvx3dFindBuffer(engine,id);
        if(entry&&entry->Busy&&entry->GpuVa==saved.GpuVa&&
           entry->SystemVirtual==saved.SystemVirtual) {
            Nvx3dFreeGartBacking(engine,saved.Bytes,saved.SystemMdl,
                saved.SystemVirtual,saved.UserVirtual,saved.SystemPhysical);
            (void)NvxGartRelease(&engine->GspGartHeap,saved.GartFirstPage,
                                 saved.GartPageCount);
            VideoPortZeroMemory(entry,sizeof(*entry));
        }
        Nvx3dUnlockBuffers();
        return TRUE;
    }
    if(saved.RmMemoryHandle) {
        if(!engine->OpenRmLifecycleState && saved.MemoryKind &&
           !NvxGspSetVramRangeKind(engine,saved.GpuVa,saved.Bytes,0U,FALSE)) {
            if(Nvx3dLockBuffers()) {
                entry=Nvx3dFindBuffer(engine,id);
                if(entry&&entry->Busy&&entry->RmMemoryHandle==saved.RmMemoryHandle)
                    entry->Busy=FALSE;
                Nvx3dUnlockBuffers();
            }
            LogStr("NVX [RM-BO]: retaining allocation after PTE-kind reset failure id=");
            LogHex(id);LogStr("\n");
            {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        }
        if (engine->OpenRmLifecycleState) {
            NVX_OPENRM_CLIENT_HANDLES rmClient;
            BOOLEAN haveClient = FALSE;
            NVOS00_PARAMETERS freeParams;
            if (Nvx3dLockBuffers()) {
                haveClient = Nvx3dGetOpenRmClientLocked(engine,
                    saved.ClientToken ? saved.ClientToken : clientToken,
                    &rmClient);
                Nvx3dUnlockBuffers();
            }
            VideoPortZeroMemory(&freeParams, sizeof(freeParams));
            freeParams.hRoot = haveClient ? rmClient.Client : engine->GspClientHandle;
            freeParams.hObjectParent = haveClient ? rmClient.Device : engine->GspDeviceHandle;
            freeParams.hObjectOld = saved.RmMemoryHandle;
            Nv01FreeKernel(&freeParams);
            freeParams.hObjectOld = 0x78000000U | ((ULONG)saved.Id & 0x07ffffffU);
            Nv01FreeKernel(&freeParams);
        } else
        if(!saved.RmMemoryRegistered||!saved.RmGpuVa||
           !NvxGspFreeVramBo(engine,saved.RmMemoryHandle,saved.RmGpuVa)) {
            if(Nvx3dLockBuffers()) {
                entry=Nvx3dFindBuffer(engine,id);
                if(entry&&entry->Busy&&
                   entry->RmMemoryHandle==saved.RmMemoryHandle)
                    entry->Busy=FALSE;
                Nvx3dUnlockBuffers();
            }
            {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        }
        if(!Nvx3dLockBuffers()) {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
        entry=Nvx3dFindBuffer(engine,id);
        if(entry&&entry->Busy&&entry->RmMemoryHandle==saved.RmMemoryHandle)
            VideoPortZeroMemory(entry,sizeof(*entry));
        Nvx3dUnlockBuffers();
        return TRUE;
    }
    if(!Nvx3dFillBuffer(engine,saved.GpuVa,saved.Bytes,saved.Usage)) {
        LogStr("NVX [3D-FREE]: fill failed id=");LogHex(id);
        LogStr(" usage=");LogHex(saved.Usage);LogStr(" bytes=");
        LogHex(saved.Bytes);LogStr("\n");
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,id);
            if(entry) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
    }
            if((saved.Usage&NVX_3D_USAGE_DEPTH_TARGET) &&
       !NvxGspSetVramRangeKind(engine,
           saved.GpuVa+NVX_3D_DEPTH_TARGET_OFFSET,
           saved.Bytes-NVX_3D_DEPTH_TARGET_OFFSET,0U,FALSE)) {
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,id);
            if(entry) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
    }
    if(!Nvx3dLockBuffers()) {
        LogStr("NVX [3D-FREE]: final lock failed id=");LogHex(id);LogStr("\n");
        {LogStr("NVX [FREE-FAIL]: line ");LogHex(__LINE__);LogStr("\n");return FALSE;}
    }
    entry=Nvx3dFindBuffer(engine,id);
    if(entry&&entry->Busy&&entry->GpuVa==saved.GpuVa)
        VideoPortZeroMemory(entry,sizeof(*entry));
    else {
        LogStr("NVX [3D-FREE]: ownership changed id=");LogHex(id);
        LogStr(" found=");LogHex(entry?1U:0U);
        LogStr(" busy=");LogHex(entry?entry->Busy:0U);
        LogStr(" va=");LogHex(entry?entry->GpuVa:0U);
        LogStr(" expected=");LogHex(saved.GpuVa);LogStr("\n");
    }
    Nvx3dUnlockBuffers();
    return TRUE;
}

static BOOLEAN Nvx3dDrainPendingBatches(PNVX_DEVICE_EXTENSION engine,
                                        ULONG64 clientToken)
{
    ULONG tries;
    if(!engine||!clientToken) return FALSE;
    for(tries=0;tries<NVX_3D_MAX_INFLIGHT_BATCHES+2U;tries++) {
        ULONG i;
        ULONG64 oldest=~0ULL;
        BOOLEAN retiring=FALSE;
        if(!Nvx3dLockBuffers()) return FALSE;
        for(i=0;i<NVX_3D_MAX_INFLIGHT_BATCHES;i++) {
            NVX_3D_PENDING_BATCH *batch=&engine->Nvx3dPendingBatches[i];
            if(batch->State==2U&&batch->ClientToken==clientToken&&
               batch->FenceValue<oldest)
                oldest=batch->FenceValue;
            else if(batch->State==3U&&batch->ClientToken==clientToken)
                retiring=TRUE;
        }
        Nvx3dUnlockBuffers();
        if(oldest==~0ULL) {
            if(!retiring) return TRUE;
            VideoPortStallExecution(1000U);
            continue;
        }
        if(!NvxGspWaitUserFence(engine,oldest,5000U)) return FALSE;
        Nvx3dReapPendingBatches(engine);
    }
    return FALSE;
}

/* Channel backing is allocated through the existing checked GART allocator.
 * Busy keeps it private until RM has acknowledged stop/evict/free. */
static BOOLEAN Nvx3dCloseGraphicsClientLocked(PNVX_DEVICE_EXTENSION engine,ULONG64 token)
{
    NVX_GR_CLIENT_CHANNEL *c=NvxGspFindClientChannel(engine,token);
    ULONG64 id=c?c->BackingBufferId:0;
    PNVX_3D_USER_BUFFER_ENTRY entry;
    if(!Nvx3dLockBuffers()) return FALSE;
    if(c&&c->Submitting) {Nvx3dUnlockBuffers();LogStr("NVX [CLOSE-FAIL]: submitting\n");return FALSE;}
    if(c) c->Ready=FALSE;
    Nvx3dUnlockBuffers();
    if(!Nvx3dDrainPendingBatches(engine,token)) {
        LogStr("NVX [3D-SESSION]: pending batches did not drain token=");
        LogHex(token);LogStr("\n");
        return FALSE;
    }
    NvxGspLogClientSubmissionStats(engine,token);
    if(!NvxGspCloseClientChannel(engine,token)) {LogStr("NVX [CLOSE-FAIL]: channel close\n");return FALSE;}
    /* STOP/EVICT/FREE acknowledged after this session's queued fences and BO
       references have retired. */
    for(ULONG i=0;i<NVX_3D_FENCE_TRACK_SLOTS;i++) {
        if(engine->Nvx3dFenceOwner[i]==token) {
            engine->Nvx3dFenceOwner[i]=0;
            __sync_synchronize();
            engine->Nvx3dFenceSequence[i]=0;
        }
    }
    if(id) {
        if(!Nvx3dLockBuffers()) return FALSE;
        entry=Nvx3dFindBuffer(engine,id);
        if(entry) entry->Busy=FALSE;
        Nvx3dUnlockBuffers();
        if(!Nvx3dFreeBuffer(engine,id,token)) {LogStr("NVX [CLOSE-FAIL]: backing free\n");return FALSE;}
    }
    if(c) VideoPortZeroMemory(c,sizeof(*c));
    return TRUE;
}

static BOOLEAN Nvx3dOpenGraphicsClientLocked(PNVX_DEVICE_EXTENSION engine,
                                      NVX_3D_CHANNEL_LEASE *lease)
{
    NVX_3D_ALLOC_BUFFER allocation={0};
    PNVX_3D_USER_BUFFER_ENTRY entry;
    NVX_GR_CLIENT_CHANNEL *existing;
    PVOID backing;
    PHYSICAL_ADDRESS physical;
    ULONG rmMemoryHandle=0;
    BOOLEAN ok;
    if(NvxGspGetClientChannel(engine,lease)) return TRUE;
    existing=NvxGspFindClientChannel(engine,lease->ClientToken);
    if(existing) {
        if(!existing->Ready||existing->Faulted) {
            /* Failed retirement retains GPU ownership of the old backing.
               Do not allocate/replay another backing while it is live. */
            if(!Nvx3dCloseGraphicsClientLocked(engine,lease->ClientToken))
                return FALSE;
        } else {
            return FALSE;
        }
    }
    allocation.Size=sizeof(allocation);allocation.Version=NVX_3D_ABI_VERSION;
    allocation.ClientToken=lease->ClientToken;
    allocation.AllocationToken=NVX_3D_INTERNAL_CHANNEL_ALLOCATION_TOKEN;
    allocation.Usage=NVX_3D_USAGE_GART_BUFFER;
    allocation.Alignment=NVX_GART_SLICE_BYTES;
    allocation.Bytes=NVX_GR_CLIENT_BACKING_BYTES;
    if(!Nvx3dAllocateBuffer(engine,&allocation)) return FALSE;
    if(!Nvx3dLockBuffers()) return FALSE;
    entry=Nvx3dFindBuffer(engine,allocation.BufferId);
    if(!entry||entry->Busy) {Nvx3dUnlockBuffers();return FALSE;}
    entry->Busy=TRUE;backing=entry->SystemVirtual;physical=entry->SystemPhysical;
    rmMemoryHandle=entry->RmMemoryHandle;
    Nvx3dUnlockBuffers();
    ok=NvxGspOpenClientChannel(engine,lease,backing,physical,
                              allocation.GpuVa,allocation.BufferId,
                              rmMemoryHandle);
    if(ok) {
        NVX_GR_CLIENT_CHANNEL *opened=
            NvxGspFindClientChannel(engine,lease->ClientToken);
        if(opened) {
            opened->ProcessId=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
            LogStr("NVX [3D-SESSION]: graphics channel opened process_id=");
            LogHex(opened->ProcessId);LogStr(" token=");
            LogHex(lease->ClientToken);
            LogStr(" cpu_va=");LogHex((ULONG64)(ULONG_PTR)backing);LogStr("\n");
        }
    }
    if(!ok) {
        if(NvxGspFindClientChannel(engine,lease->ClientToken))
            (void)Nvx3dCloseGraphicsClientLocked(engine,lease->ClientToken);
        else if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,allocation.BufferId);
            if(entry) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
            (void)Nvx3dFreeBuffer(engine,allocation.BufferId,lease->ClientToken);
        }
    }
    return ok;
}

static volatile ULONG Nvx3dClientLifecycleBusy;
static BOOLEAN Nvx3dOpenGraphicsClient(PNVX_DEVICE_EXTENSION engine,
                                      NVX_3D_CHANNEL_LEASE *lease)
{
    BOOLEAN ok;
    if(__sync_lock_test_and_set(&Nvx3dClientLifecycleBusy,1)) return FALSE;
    ok=Nvx3dOpenGraphicsClientLocked(engine,lease);
    __sync_lock_release(&Nvx3dClientLifecycleBusy);
    return ok;
}
/* A bounded diagnostic submit from a client that never leased a channel:
   OpenRM work must run on the client's own channel, so open it exactly as a
   CHANNEL_LEASE would. Session close retires it with the client. */
static BOOLEAN Nvx3dEnsureClientGraphicsChannel(PNVX_DEVICE_EXTENSION engine,
                                                ULONG64 token)
{
    NVX_3D_CHANNEL_LEASE lease;
    if(!engine||!token) return FALSE;
    if(NvxGspFindClientChannel(engine,token)) return TRUE;
    VideoPortZeroMemory(&lease,sizeof(lease));
    lease.Size=sizeof(lease);lease.Version=NVX_3D_ABI_VERSION;
    lease.Operation=NVX_3D_CHANNEL_OPEN;lease.ClientToken=token;
    if(!Nvx3dOpenGraphicsClient(engine,&lease)) {
        LogStr("NVX [3D-SUBMIT]: on-demand GR channel open failed token=");
        LogHex(token);LogStr("\n");
        return FALSE;
    }
    return NvxGspFindClientChannel(engine,token)!=NULL;
}
static BOOLEAN Nvx3dCloseGraphicsClient(PNVX_DEVICE_EXTENSION engine,ULONG64 token)
{
    BOOLEAN ok;
    if(__sync_lock_test_and_set(&Nvx3dClientLifecycleBusy,1)) return FALSE;
    ok=Nvx3dCloseGraphicsClientLocked(engine,token);
    __sync_lock_release(&Nvx3dClientLifecycleBusy);
    return ok;
}

#if !defined(NVX_OPENRM_OS_WIN98) && !defined(NVX_NT31)
static VOID Nvx3dReleaseBrokerBacking(PVOID kernelVa,PVOID userVa,
                                      PVOID mdl,BOOLEAN processGone)
{
    if(mdl) {
        if(processGone)
            NvxMdlAbandonKernelRangeUser(mdl,userVa);
        else
            NvxMdlReleaseKernelRangeUser(mdl,userVa);
    }
    if(kernelVa) VideoPortFreePool(nvx_rm_port_get_owner(),kernelVa);
}

extern LONG NTAPI PsLookupProcessByProcessId(HANDLE ProcessId,PVOID *Process);
extern LONG NTAPI PsGetProcessExitStatus(PVOID Process);
extern LONG_PTR __fastcall ObfDereferenceObject(PVOID object);

static BOOLEAN Nvx3dProcessIsGone(ULONG pid)
{
    PVOID process=NULL;
    LONG exitStatus;
    if(!pid) return FALSE;
    if(PsLookupProcessByProcessId((HANDLE)(ULONG_PTR)pid,&process)!=0)
        return TRUE;
    exitStatus=PsGetProcessExitStatus(process);
    (void)ObfDereferenceObject(process);
    return exitStatus!=(LONG)0x103; /* STATUS_PENDING: still running */
}

/* User RM roots by owning process. Linux RM frees a process's clients when
 * its device fd closes; XP has no such hook, so a killed or crashed program
 * kept its RM client and every BAR1 mapping under it (later processes then
 * got NV_ERR_NO_MEMORY from 2 MiB VRAM maps). Slots are claimed and released
 * with atomic exchanges; the RMAPI escape runs concurrently per process. */
#define NVX_USER_RM_ROOT_SLOTS 128
static volatile LONG g_NvxUserRmRoot[NVX_USER_RM_ROOT_SLOTS];
static volatile LONG g_NvxUserRmRootPid[NVX_USER_RM_ROOT_SLOTS];

VOID Nvx3dTrackUserRmRoot(ULONG rootHandle, ULONG processId)
{
    ULONG i;
    if(!rootHandle||!processId) return;
    for(i=0;i<NVX_USER_RM_ROOT_SLOTS;i++) {
        if(__sync_val_compare_and_swap(&g_NvxUserRmRootPid[i],0,
                                       (LONG)processId)==0) {
            g_NvxUserRmRoot[i]=(LONG)rootHandle;
            return;
        }
    }
    LogStr("NVX [RM-ROOT]: track table full root=");LogHex(rootHandle);
    LogStr("\n");
}

VOID Nvx3dForgetUserRmRoot(ULONG rootHandle)
{
    ULONG i;
    if(!rootHandle) return;
    for(i=0;i<NVX_USER_RM_ROOT_SLOTS;i++)
        if(g_NvxUserRmRoot[i]==(LONG)rootHandle&&
           __sync_val_compare_and_swap(&g_NvxUserRmRoot[i],(LONG)rootHandle,
                                       0)==(LONG)rootHandle) {
            __sync_lock_test_and_set(&g_NvxUserRmRootPid[i],0);
            return;
        }
}

static void Nvx3dReapDeadRmRoots(void)
{
    ULONG i,checkedPid=0;
    BOOLEAN checkedGone=FALSE;
    ULONG current=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
    for(i=0;i<NVX_USER_RM_ROOT_SLOTS;i++) {
        ULONG pid=(ULONG)g_NvxUserRmRootPid[i];
        ULONG root=(ULONG)g_NvxUserRmRoot[i];
        BOOLEAN freed;
        if(!pid||!root||pid==current) continue;
        if(pid!=checkedPid) {
            checkedPid=pid;
            checkedGone=Nvx3dProcessIsGone(pid);
        }
        if(!checkedGone) continue;
        if(__sync_val_compare_and_swap(&g_NvxUserRmRoot[i],(LONG)root,0)!=
           (LONG)root)
            continue;
        __sync_lock_test_and_set(&g_NvxUserRmRootPid[i],0);
        freed=Nvx3dOpenRmFreeHandle(root,root,root);
        LogStr("NVX [RM-ROOT]: freed root of exited pid=");LogHex(pid);
        LogStr(" root=");LogHex(root);LogStr(" ok=");LogHex(freed);
        LogStr("\n");
    }
}

/* Programs that exit or crash without IOCTL_NVX_3D_CLIENT_CLOSE would pin
 * their kernel buffers forever (XP has no DIOC close hook). Close sessions
 * whose process has terminated. The dead process's address space is gone, so
 * its user mappings must never be unmapped from this context
 * (MmUnmapLockedPages on another process's VA bugchecks): forget them first.
 * RM user mappings are skipped by osUnmapSystemMemory for exited processes. */
static void Nvx3dReapDeadClients(PNVX_DEVICE_EXTENSION engine)
{
    ULONG i,j;
    ULONG current=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
    for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
        ULONG64 token=0;
        ULONG pid=0;
        BOOLEAN busy=FALSE;
        PVOID brokerKernel=NULL,brokerUser=NULL,brokerMdl=NULL;
        if(!Nvx3dLockBuffers()) return;
        if(engine->Nvx3dClientSessions[i].ClientToken&&
           !engine->Nvx3dClientSessions[i].Closing) {
            token=engine->Nvx3dClientSessions[i].ClientToken;
            pid=engine->Nvx3dClientSessions[i].ProcessId;
        }
        Nvx3dUnlockBuffers();
        if(!token||!pid||pid==current||!Nvx3dProcessIsGone(pid)) continue;
        LogStr("NVX [3D-REAP]: closing client of exited pid=");LogHex(pid);
        LogStr(" token=");LogHex(token);LogStr("\n");
        if(!Nvx3dLockBuffers()) return;
        if(engine->Nvx3dClientSessions[i].ClientToken==token) {
            NVX_GR_CLIENT_CHANNEL *c=&engine->Nvx3dClientSessions[i].Graphics;
            engine->Nvx3dClientSessions[i].Closing=TRUE;
            /* The dead process's RM client may already have been freed,
             * releasing the kernel mapping of the channel backing. Never
             * read its fence/USERD pages from here (XP x86 bugcheck 0x8E in
             * NvxGspWaitUserFence while draining a just-exited client). */
            if(c->ClientToken==token) {
                c->Abandoned=TRUE;
                c->Virtual=NULL;
                c->UserdMapping=NULL;
            }
            brokerKernel=engine->Nvx3dClientSessions[i].D3d9BrokerKernel;
            brokerUser=engine->Nvx3dClientSessions[i].D3d9BrokerUser;
            brokerMdl=engine->Nvx3dClientSessions[i].D3d9BrokerMdl;
            engine->Nvx3dClientSessions[i].D3d9BrokerKernel=NULL;
            engine->Nvx3dClientSessions[i].D3d9BrokerUser=NULL;
            engine->Nvx3dClientSessions[i].D3d9BrokerMdl=NULL;
            engine->Nvx3dClientSessions[i].D3d9BrokerBytes=0;
            engine->Nvx3dClientSessions[i].D3d9BrokerWorker=FALSE;
        }
        for(j=0;j<NVX_3D_USER_BUFFER_SLOTS;j++)
            if(engine->Nvx3dBuffers[j].Id&&
               engine->Nvx3dBuffers[j].ClientToken==token)
                engine->Nvx3dBuffers[j].UserVirtual=NULL;
        Nvx3dUnlockBuffers();
        Nvx3dReleaseBrokerBacking(brokerKernel,brokerUser,brokerMdl,TRUE);
        (void)Nvx3dCloseGraphicsClient(engine,token);
        if(!Nvx3dLockBuffers()) return;
        for(j=0;j<NVX_3D_USER_BUFFER_SLOTS;j++)
            if(engine->Nvx3dBuffers[j].Id&&
               engine->Nvx3dBuffers[j].ClientToken==token) {
                ULONG64 bufId=engine->Nvx3dBuffers[j].Id;
                Nvx3dUnlockBuffers();
                (void)Nvx3dFreeBuffer(engine,bufId,token);
                if(!Nvx3dLockBuffers()) return;
            }
        for(j=0;j<NVX_3D_USER_BUFFER_SLOTS;j++)
            if(engine->Nvx3dBuffers[j].Id&&
               engine->Nvx3dBuffers[j].ClientToken==token) busy=TRUE;
        if(!busy&&engine->Nvx3dClientSessions[i].ClientToken==token)
            VideoPortZeroMemory(&engine->Nvx3dClientSessions[i],
                sizeof(engine->Nvx3dClientSessions[i]));
        Nvx3dUnlockBuffers();
    }
    /* After the sessions: their channels/buffers are gone, so the RM roots
     * (and their BAR1/user mappings) can be torn down last. */
    Nvx3dReapDeadRmRoots();
}
#else
static void Nvx3dReapDeadClients(PNVX_DEVICE_EXTENSION engine){(void)engine;}
VOID Nvx3dTrackUserRmRoot(ULONG rootHandle, ULONG processId)
{ (void)rootHandle; (void)processId; }
VOID Nvx3dForgetUserRmRoot(ULONG rootHandle) { (void)rootHandle; }
#endif

#if defined(NVX_NT31)
static BOOLEAN NvxHwVidStartIOImpl(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
);

BOOLEAN NTAPI HwVidStartIO(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
) {
    return NvxHwVidStartIOImpl(HwDeviceExtension, RequestPacket);
}
#elif defined(__i386__)
static BOOLEAN NvxHwVidStartIOImpl(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
);

typedef struct _NVX_I386_IO_STACK_CTX {
    PVOID ext;
    PVIDEO_REQUEST_PACKET packet;
    BOOLEAN result;
} NVX_I386_IO_STACK_CTX;
static VOID NTAPI NvxHwVidStartIOStackThunk(PVOID p) {
    NVX_I386_IO_STACK_CTX *c = (NVX_I386_IO_STACK_CTX *)p;
    c->result = NvxHwVidStartIOImpl(c->ext, c->packet);
}

BOOLEAN NTAPI HwVidStartIO(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
) {
    enum { NVX_IOCTL_STACK_BYTES = 65536U, NVX_IOCTL_STACK_SLOTS = 4U };
#if !defined(NVX_NT31) && !defined(__VXDKERNEL__) && !defined(NVX_OPENRM_OS_WIN98)
    int homeSlot;
#endif
    static PVOID g_NvxIoctlStacks[4];
    UCHAR *stackMem = NULL;
    BOOLEAN fromCache = FALSE;
    ULONG slot;
    ULONG stackTop;
    ULONG *args;
    BOOLEAN result;

    if (RequestPacket->IoControlCode == IOCTL_NVX_3D_SUBMIT ||
        RequestPacket->IoControlCode == IOCTL_NVX_3D_WAIT_FENCE ||
        RequestPacket->IoControlCode == IOCTL_NVX_3D_NVK_WAIT ||
        RequestPacket->IoControlCode == 0x00230810UL) {
        return NvxHwVidStartIOImpl(HwDeviceExtension, RequestPacket);
    }

    {
        NVX_I386_IO_STACK_CTX ctx;
        ctx.ext = HwDeviceExtension;
        ctx.packet = RequestPacket;
        ctx.result = FALSE;
        if (nvx_i386_call_expanded(NvxHwVidStartIOStackThunk, &ctx))
            return ctx.result;
    }

    for (slot = 0; slot < NVX_IOCTL_STACK_SLOTS; ++slot) {
        stackMem = (UCHAR *)InterlockedExchangePointer(&g_NvxIoctlStacks[slot], NULL);
        if (stackMem) {
            fromCache = TRUE;
            break;
        }
    }
    if (!stackMem) {
        stackMem = (UCHAR *)VideoPortAllocatePool(
            HwDeviceExtension, VpNonPagedPool, NVX_IOCTL_STACK_BYTES, 0x53544B33UL);
    }

    if (!stackMem)
        return NvxHwVidStartIOImpl(HwDeviceExtension, RequestPacket);
    stackTop = ((ULONG)(ULONG_PTR)(stackMem + NVX_IOCTL_STACK_BYTES)) & ~15U;
    args = (ULONG *)(ULONG_PTR)(stackTop - 8U);
    args[0] = (ULONG)(ULONG_PTR)HwDeviceExtension;
    args[1] = (ULONG)(ULONG_PTR)RequestPacket;
#if !defined(NVX_NT31) && !defined(__VXDKERNEL__) && !defined(NVX_OPENRM_OS_WIN98)
    {
        ULONG sp;
        __asm__ __volatile__("movl %%esp, %0" : "=r"(sp));
        homeSlot = NvxNoteHomeStack(sp);
    }
#endif
    __asm__ __volatile__(
        "mov %%esp, %%esi\n\t"
        "mov %1, %%esp\n\t"
        "call *%2\n\t"
        "mov %%esi, %%esp\n\t"
        : "=a"(result)
        : "r"(args), "r"(NvxHwVidStartIOImpl)
        : "ecx", "edx", "esi", "memory", "cc");
#if !defined(NVX_NT31) && !defined(__VXDKERNEL__) && !defined(NVX_OPENRM_OS_WIN98)
    NvxForgetHomeStack(homeSlot);
#endif
    if (RequestPacket->IoControlCode == IOCTL_NVX_3D_SUBMIT ||
        RequestPacket->IoControlCode == IOCTL_NVX_3D_WAIT_FENCE ||
        RequestPacket->IoControlCode == IOCTL_NVX_3D_NVK_WAIT ||
        RequestPacket->IoControlCode == 0x00230810UL) {
        return NvxHwVidStartIOImpl(HwDeviceExtension, RequestPacket);
    }

    for (slot = 0; slot < NVX_IOCTL_STACK_SLOTS; ++slot) {
        if (InterlockedCompareExchangePointer(&g_NvxIoctlStacks[slot], stackMem, NULL) == NULL) {
            stackMem = NULL;
            break;
        }
    }
    if (stackMem)
        VideoPortFreePool(HwDeviceExtension, stackMem);
    (void)fromCache;
    return result;
}
#endif


#if defined(NVX_NT31) || defined(__i386__)
static BOOLEAN NvxHwVidStartIOImpl(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
) {
#else
static BOOLEAN NvxHwVidStartIOImpl(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
);

typedef LONG (NTAPI *NVX_PFN_EXPAND_KERNEL_STACK_X64)(
    VOID (NTAPI *)(PVOID), PVOID, SIZE_T);
typedef struct _NVX_X64_IO_STACK_CTX {
    PVOID ext;
    PVIDEO_REQUEST_PACKET packet;
    BOOLEAN result;
} NVX_X64_IO_STACK_CTX;
static VOID NTAPI NvxHwVidStartIOStackThunk(PVOID p) {
    NVX_X64_IO_STACK_CTX *c = (NVX_X64_IO_STACK_CTX *)p;
    c->result = NvxHwVidStartIOImpl(c->ext, c->packet);
}

/* The display mode set runs the whole NVKMS modeset on the caller's win32k
 * thread; with OpenRM's frame sizes that overflows the 24 KB x64 kernel stack
 * (STOP 0x7F, double fault). Run it on an expanded stack. */
BOOLEAN NTAPI HwVidStartIO(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
) {
    if (RequestPacket->IoControlCode == 0x0023040CUL) {
        static WCHAR expandNameBuffer[] = L"KeExpandKernelStackAndCallout";
        NVX_UNICODE_STRING expandName;
        NVX_PFN_EXPAND_KERNEL_STACK_X64 expand;
        expandName.Length = (USHORT)(sizeof(expandNameBuffer) - sizeof(WCHAR));
        expandName.MaximumLength = sizeof(expandNameBuffer);
        expandName.Buffer = expandNameBuffer;
        expand = (NVX_PFN_EXPAND_KERNEL_STACK_X64)
            MmGetSystemRoutineAddress(&expandName);
        if (expand) {
            NVX_X64_IO_STACK_CTX ctx;
            ctx.ext = HwDeviceExtension;
            ctx.packet = RequestPacket;
            ctx.result = FALSE;
            if (expand(NvxHwVidStartIOStackThunk, &ctx, 0x10000) >= 0)
                return ctx.result;
        }
    }
    return NvxHwVidStartIOImpl(HwDeviceExtension, RequestPacket);
}

static BOOLEAN NvxHwVidStartIOImpl(
    PVOID HwDeviceExtension,
    PVIDEO_REQUEST_PACKET RequestPacket
) {
#endif
    PNVX_DEVICE_EXTENSION devExt = (PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PSTATUS_BLOCK statusBlock = RequestPacket->StatusBlock;
    ULONG status = NO_ERROR;

    /* Serial polling per row can dominate desktop rendering. Acceleration
       paths already report sampled progress and all submission failures.
       Suppress high-frequency batch, upload, download, and wait fence IOCTLs
       so the virtual serial log is not backpressured during animation. */
    if((NVX_TRACE_ALLOCATIONS ||
        (RequestPacket->IoControlCode!=IOCTL_NVX_3D_ALLOC_BUFFER &&
         RequestPacket->IoControlCode!=0x00230810UL)) &&
       RequestPacket->IoControlCode!=IOCTL_NVX_ACCEL_UPLOAD &&
       RequestPacket->IoControlCode!=IOCTL_NVX_SCANOUT_UPLOAD &&
       RequestPacket->IoControlCode!=IOCTL_NVX_SCANOUT_UPLOAD_SPANS &&
       RequestPacket->IoControlCode!=IOCTL_NVX_WDDM_FLIP &&
       RequestPacket->IoControlCode!=IOCTL_NVX_WDDM_PRESENT &&
       RequestPacket->IoControlCode!=IOCTL_NVX_ACCEL_COPY &&
       RequestPacket->IoControlCode!=IOCTL_NVX_ACCEL_FILL &&
       RequestPacket->IoControlCode!=IOCTL_NVX_ACCEL_FILL_RECT &&
       RequestPacket->IoControlCode!=IOCTL_NVX_ACCEL_FILL_RECTS &&
       RequestPacket->IoControlCode!=IOCTL_NVX_SCANOUT_GPU_VA &&
       RequestPacket->IoControlCode!=IOCTL_NVX_GET_LOG &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_SUBMIT_BATCH &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_PRESENT_COPY &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_PRESENT_BATCH &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_UPLOAD_SPANS &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_UPLOAD_BUFFER &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_DOWNLOAD_BUFFER &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_WAIT_FENCE &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_NVK_EXEC &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_NVK_WAIT &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_IMPORT_RM &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_SHARED_COPY &&
       RequestPacket->IoControlCode!=IOCTL_NVX_3D_MAP_BUFFER &&
       /* OpenRM RM-API calls (~8 per frame under NVK) and cursor move/shape:
          one serial line each cost ~80% of a Win98 guest's CPU (the 16550
          THRE poll), and 3DMark03 ran at 44 FPS instead of >100. */
       (NVX_TRACE_HOTPATH ||
        (RequestPacket->IoControlCode!=0x0023086CUL &&
         RequestPacket->IoControlCode!=0x00230880UL &&
         RequestPacket->IoControlCode!=0x00230884UL)) &&
       (NVX_TRACE_HOTPATH ||
        RequestPacket->IoControlCode!=IOCTL_NVX_3D_FREE_BUFFER)) {
        LogStr("NVX: HwVidStartIO IoControlCode: ");
        LogHex(RequestPacket->IoControlCode);
        LogStr("\n");
    }

    statusBlock->Information = 0;

    switch (RequestPacket->IoControlCode) {
#if !defined(NVX_NT31)
    case IOCTL_NVX_OPENRM_RMAPI:
        status = nvx_openrm_dispatch_rmapi(
            RequestPacket->InputBuffer, RequestPacket->InputBufferLength,
            RequestPacket->OutputBuffer, RequestPacket->OutputBufferLength);
        if (status != NO_ERROR) {
            LogStr("NVX [RMAPI-DIOC]: rejected operation=");
            if (RequestPacket->InputBuffer &&
                RequestPacket->InputBufferLength >=
                    sizeof(NVX_OPENRM_RMAPI_REQUEST)) {
                NVX_OPENRM_RMAPI_REQUEST *request =
                    (NVX_OPENRM_RMAPI_REQUEST *)RequestPacket->InputBuffer;
                LogHex(request->Operation);
            } else {
                LogStr("invalid-envelope");
            }
            LogStr(" status=");
            LogHex(status);
            LogStr("\n");
        }
        if (status == NO_ERROR)
            statusBlock->Information = sizeof(NVX_OPENRM_RMAPI_REQUEST);
        break;

    case IOCTL_NVX_3D_CLIENT_OPEN: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_CLIENT_SESSION request;
        ULONG i,attempt;
        ULONG64 token=0;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(engine) Nvx3dReapDeadClients(engine);
        if(!Nvx3dValidateClientSession(&request,NVX_3D_CLIENT_OPEN)||
           request.ClientToken||
           !engine||!Nvx3dLockBuffers()) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++)
            if(!engine->Nvx3dClientSessions[i].ClientToken) break;
        if(i==NVX_3D_CLIENT_SESSION_SLOTS) {
            ULONG active=0,closing=0,channels=0;
            for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
                NVX_3D_CLIENT_SESSION_ENTRY *entry=&engine->Nvx3dClientSessions[i];
                if(!entry->ClientToken) continue;
                active++;
                if(entry->Closing) closing++;
                if(entry->Graphics.Ready||entry->Graphics.Submitting) channels++;
            }
            LogStr("NVX [3D-SESSION]: open rejected; slots full active=");
            LogHex(active);LogStr(" closing=");LogHex(closing);
            LogStr(" graphics_channels=");LogHex(channels);
            LogStr(" limit=");LogHex(NVX_3D_CLIENT_SESSION_SLOTS);LogStr("\n");
            Nvx3dUnlockBuffers();status=ERROR_TOO_MANY_OPEN_FILES;break;
        }
        if(!g_Nvx3dSessionSeed)
            g_Nvx3dSessionSeed=0x4e565831U^engine->DeviceId^
                (engine->PciBusNumber<<8)^engine->PciSlot;
        for(attempt=0;attempt<32U;attempt++) {
            ULONG high=RtlRandomEx(&g_Nvx3dSessionSeed);
            ULONG low=++g_Nvx3dSessionSequence;
            ULONG j;
            BOOLEAN duplicate=FALSE;
            if(!low) low=++g_Nvx3dSessionSequence;
            token=((ULONG64)high<<32)|low;
            for(j=0;j<NVX_3D_CLIENT_SESSION_SLOTS;j++)
                if(engine->Nvx3dClientSessions[j].ClientToken==token)
                    duplicate=TRUE;
            if(token&&!duplicate) break;
            token=0;
        }
        if(!token) {
            Nvx3dUnlockBuffers();status=ERROR_DEVICE_NOT_READY;break;
        }
        VideoPortZeroMemory(&engine->Nvx3dClientSessions[i],sizeof(engine->Nvx3dClientSessions[i]));
        engine->Nvx3dClientSessions[i].ClientToken=token;
        engine->Nvx3dClientSessions[i].ProcessId=
            (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
        Nvx3dUnlockBuffers();
        request.ClientToken=token;
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
        statusBlock->Information=sizeof(request);status=NO_ERROR;
        LogStr("NVX [3D-SESSION]: opened token=");LogHex(token);LogStr("\n");
        break;
    }

#if !defined(NVX_OPENRM_OS_WIN98)
    case IOCTL_NVX_XPDM_D3D9_BROKER_OPEN: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_XPDM_D3D9_BROKER_OPEN request;
        PVOID kernelVa=NULL,userVa=NULL,mdl=NULL;
        ULONG bytes=(ULONG)sizeof(NVX_XPDM_D3D9_BROKER_SHARED);
        ULONG poolBytes=(bytes+4095U)&~4095U;
        ULONG i,pid=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
        BOOLEAN eligible=FALSE,installed=FALSE;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!NvxXpdmD3d9BrokerOpenValid(&request)||!engine) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(KeGetCurrentIrql()!=NVX_LOG_PASSIVE_LEVEL) {
            status=ERROR_NOT_SUPPORTED;break;
        }
        Nvx3dReapDeadClients(engine);
        if(!Nvx3dLockBuffers()) {status=ERROR_DEVICE_NOT_READY;break;}
        for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
            NVX_3D_CLIENT_SESSION_ENTRY *entry=&engine->Nvx3dClientSessions[i];
            if(entry->D3d9BrokerKernel) {
                eligible=FALSE;
                break;
            }
            if(entry->ClientToken==request.ClientToken&&
               entry->ProcessId==pid&&!entry->Closing) {
                eligible=TRUE;
                if(entry->D3d9BrokerKernel) eligible=FALSE;
                break;
            }
        }
        Nvx3dUnlockBuffers();
        if(!eligible) {status=ERROR_INVALID_PARAMETER;break;}

        kernelVa=VideoPortAllocatePool(engine,VpNonPagedPool,poolBytes,0x3944584eUL);
        if(!kernelVa) {status=ERROR_NOT_ENOUGH_MEMORY;break;}
        VideoPortZeroMemory(kernelVa,poolBytes);
        {
            NVX_XPDM_D3D9_BROKER_SHARED *shared=
                (NVX_XPDM_D3D9_BROKER_SHARED *)kernelVa;
            shared->Magic=NVX_XPDM_D3D9_BROKER_MAGIC;
            shared->Version=NVX_XPDM_D3D9_BROKER_VERSION;
            shared->HeaderBytes=(ULONG)offsetof(NVX_XPDM_D3D9_BROKER_SHARED,Slots);
            shared->SlotBytes=sizeof(NVX_XPDM_D3D9_BROKER_SLOT);
            shared->SlotCount=NVX_XPDM_D3D9_BROKER_SLOT_COUNT;
            shared->OwnerProcessId=pid;
        }
        userVa=NvxMdlMapKernelRangeUser(kernelVa,poolBytes,&mdl);
        if(!userVa) {
            VideoPortFreePool(engine,kernelVa);status=ERROR_NOT_ENOUGH_MEMORY;break;
        }
        if(!Nvx3dLockBuffers()) {
            NvxMdlReleaseKernelRangeUser(mdl,userVa);
            VideoPortFreePool(engine,kernelVa);status=ERROR_DEVICE_NOT_READY;break;
        }
        for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
            NVX_3D_CLIENT_SESSION_ENTRY *entry=&engine->Nvx3dClientSessions[i];
            if(entry->ClientToken==request.ClientToken&&
               entry->ProcessId==pid&&!entry->Closing&&!entry->D3d9BrokerKernel) {
                entry->D3d9BrokerKernel=kernelVa;
                entry->D3d9BrokerUser=userVa;
                entry->D3d9BrokerMdl=mdl;
                entry->D3d9BrokerBytes=poolBytes;
                entry->D3d9BrokerNextSequence=0;
                entry->D3d9BrokerWorker=FALSE;
                installed=TRUE;
                break;
            }
        }
        Nvx3dUnlockBuffers();
        if(!installed) {
            NvxMdlReleaseKernelRangeUser(mdl,userVa);
            VideoPortFreePool(engine,kernelVa);status=ERROR_BUSY;break;
        }
        request.UserAddress=(ULONG64)(ULONG_PTR)userVa;
        request.SharedBytes=bytes;
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
        statusBlock->Information=sizeof(request);status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_XPDM_D3D9_BROKER_CLOSE: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_XPDM_D3D9_BROKER_CLOSE request;
        PVOID kernelVa=NULL,userVa=NULL,mdl=NULL;
        ULONG i,pid=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
        BOOLEAN found=FALSE;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           RequestPacket->OutputBufferLength) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!NvxXpdmD3d9BrokerCloseValid(&request)||!engine||
           !Nvx3dLockBuffers()) {status=ERROR_INVALID_PARAMETER;break;}
        for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
            NVX_3D_CLIENT_SESSION_ENTRY *entry=&engine->Nvx3dClientSessions[i];
            if(entry->ClientToken==request.ClientToken&&entry->ProcessId==pid&&
               !entry->Closing&&entry->D3d9BrokerKernel) {
                kernelVa=entry->D3d9BrokerKernel;
                userVa=entry->D3d9BrokerUser;
                mdl=entry->D3d9BrokerMdl;
                entry->D3d9BrokerKernel=NULL;
                entry->D3d9BrokerUser=NULL;
                entry->D3d9BrokerMdl=NULL;
                entry->D3d9BrokerBytes=0;
                entry->D3d9BrokerWorker=FALSE;
                found=TRUE;
                break;
            }
        }
        Nvx3dUnlockBuffers();
        if(!found) {status=ERROR_INVALID_PARAMETER;break;}
        Nvx3dReleaseBrokerBacking(kernelVa,userVa,mdl,FALSE);
        status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_XPDM_D3D9_BROKER_REGISTER: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_XPDM_D3D9_BROKER_REGISTER request;
        ULONG i,pid=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
        BOOLEAN found=FALSE,busy=FALSE;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           RequestPacket->OutputBufferLength) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!NvxXpdmD3d9BrokerRegisterValid(&request)||!engine||
           !Nvx3dLockBuffers()) {status=ERROR_INVALID_PARAMETER;break;}
        for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
            NVX_3D_CLIENT_SESSION_ENTRY *entry=&engine->Nvx3dClientSessions[i];
            if(entry->D3d9BrokerWorker&&entry->ClientToken!=request.ClientToken)
                busy=TRUE;
            if(entry->ClientToken==request.ClientToken&&entry->ProcessId==pid&&
               !entry->Closing&&entry->D3d9BrokerKernel)
                found=TRUE;
        }
        if(found&&!busy) {
            for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
                NVX_3D_CLIENT_SESSION_ENTRY *entry=&engine->Nvx3dClientSessions[i];
                if(entry->ClientToken==request.ClientToken&&
                   entry->ProcessId==pid&&!entry->Closing) {
                    entry->D3d9BrokerWorker=TRUE;
                    found=TRUE;
                    break;
                }
            }
        } else {
            found=FALSE;
        }
        Nvx3dUnlockBuffers();
        status=found?NO_ERROR:ERROR_BUSY;
        break;
    }

    case IOCTL_NVX_XPDM_D3D9_BROKER_SUBMIT: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_XPDM_D3D9_BROKER_SUBMIT request;
        NVX_XPDM_D3D9_BROKER_SUBMIT_RESULT result;
        NVX_XPDM_D3D9_BROKER_SHARED *shared=NULL;
        NVX_XPDM_D3D9_BROKER_SLOT *slot;
        ULONG i,pid=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
        ULONG producer,consumer,sequence,inputBytes;
        BOOLEAN found=FALSE,published=FALSE;
        if(!RequestPacket->InputBuffer||!engine||
           RequestPacket->InputBufferLength<sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(result)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        inputBytes=RequestPacket->InputBufferLength;
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!NvxXpdmD3d9BrokerSubmitValid(&request,inputBytes)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(!Nvx3dLockBuffers()) {status=ERROR_DEVICE_NOT_READY;break;}
        for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
            NVX_3D_CLIENT_SESSION_ENTRY *entry=&engine->Nvx3dClientSessions[i];
            if(entry->D3d9BrokerWorker&&!entry->Closing&&
               entry->D3d9BrokerKernel&&entry->D3d9BrokerBytes>=
                   sizeof(NVX_XPDM_D3D9_BROKER_SHARED)) {
                shared=(NVX_XPDM_D3D9_BROKER_SHARED *)entry->D3d9BrokerKernel;
                found=TRUE;
                break;
            }
        }
        if(!found||!NvxXpdmD3d9BrokerSharedValid(shared,
                found?engine->Nvx3dClientSessions[i].D3d9BrokerBytes:0)) {
            Nvx3dUnlockBuffers();status=ERROR_DEVICE_NOT_READY;break;
        }
        producer=(ULONG)InterlockedCompareExchange((volatile LONG *)&shared->Producer,0,0);
        consumer=(ULONG)InterlockedCompareExchange((volatile LONG *)&shared->Consumer,0,0);
        if(!NvxXpdmD3d9BrokerHasSpace(producer,consumer)) {
            Nvx3dUnlockBuffers();status=ERROR_BUSY;break;
        }
        slot=&shared->Slots[NvxXpdmD3d9BrokerSlotIndex(producer)];
        VideoPortZeroMemory(slot,sizeof(*slot));
        sequence=engine->Nvx3dClientSessions[i].D3d9BrokerNextSequence+1U;
        if(!sequence) sequence=1U;
        engine->Nvx3dClientSessions[i].D3d9BrokerNextSequence=sequence;
        slot->ProcessId=pid;
        slot->ContextId=request.ContextId;
        slot->Operation=request.Operation;
        slot->PayloadBytes=request.PayloadBytes;
        slot->TargetToken=request.TargetToken;
        slot->Width=request.Width;
        slot->Height=request.Height;
        slot->PitchBytes=request.PitchBytes;
        slot->Format=request.Format;
        slot->Flags=request.Flags;
        if(request.PayloadBytes)
            VideoPortMoveMemory(slot->Payload,
                (PUCHAR)RequestPacket->InputBuffer+sizeof(request),
                request.PayloadBytes);
        (void)NvxXpdmD3d9BrokerBeginRequest(slot,sequence);
        if(!NvxXpdmD3d9BrokerRequestValid(slot)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        InterlockedExchange((volatile LONG *)&shared->Producer,(LONG)(producer+1U));
        published=TRUE;
        Nvx3dUnlockBuffers();
        if(published) {
            result.Size=sizeof(result);
            result.Version=NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
            result.Sequence=sequence;
            result.Reserved=0;
            VideoPortMoveMemory(RequestPacket->OutputBuffer,&result,sizeof(result));
            statusBlock->Information=sizeof(result);
            status=NO_ERROR;
        } else {
            status=ERROR_DEVICE_NOT_READY;
        }
        break;
    }

    case IOCTL_NVX_XPDM_D3D9_BROKER_ACK: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_XPDM_D3D9_BROKER_ACK request;
        NVX_XPDM_D3D9_BROKER_ACK_RESULT result;
        NVX_XPDM_D3D9_BROKER_SHARED *shared=NULL;
        NVX_XPDM_D3D9_BROKER_SLOT *slot;
        ULONG i,pid=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
        ULONG consumer,producer,completion,requiredBytes;
        BOOLEAN found=FALSE;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||!engine||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(result)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!NvxXpdmD3d9BrokerAckValid(&request)||!Nvx3dLockBuffers()) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
            NVX_3D_CLIENT_SESSION_ENTRY *entry=&engine->Nvx3dClientSessions[i];
            if(entry->D3d9BrokerWorker&&!entry->Closing&&
               entry->D3d9BrokerKernel&&entry->D3d9BrokerBytes>=
                   sizeof(NVX_XPDM_D3D9_BROKER_SHARED)) {
                shared=(NVX_XPDM_D3D9_BROKER_SHARED *)entry->D3d9BrokerKernel;
                found=TRUE;
                break;
            }
        }
        if(!found||!NvxXpdmD3d9BrokerSharedValid(shared,
                found?engine->Nvx3dClientSessions[i].D3d9BrokerBytes:0)) {
            Nvx3dUnlockBuffers();status=ERROR_DEVICE_NOT_READY;break;
        }
        consumer=(ULONG)InterlockedCompareExchange(
            (volatile LONG *)&shared->Consumer,0,0);
        producer=(ULONG)InterlockedCompareExchange(
            (volatile LONG *)&shared->Producer,0,0);
        if(consumer==producer) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        slot=&shared->Slots[NvxXpdmD3d9BrokerSlotIndex(consumer)];
        completion=(ULONG)InterlockedCompareExchange(
            (volatile LONG *)&slot->CompletionSequence,0,0);
        if(slot->ProcessId!=pid||slot->Sequence!=request.Sequence||
           completion!=request.Sequence||
           !NvxXpdmD3d9BrokerCompleted(slot,request.Sequence)) {
            Nvx3dUnlockBuffers();status=ERROR_BUSY;break;
        }
        requiredBytes=(ULONG)sizeof(result)+slot->ResultBytes;
        if(RequestPacket->OutputBufferLength<requiredBytes) {
            Nvx3dUnlockBuffers();status=ERROR_INSUFFICIENT_BUFFER;break;
        }
        result.Size=sizeof(result);
        result.Version=NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
        result.Sequence=request.Sequence;
        result.Status=slot->Status;
        result.ResultBytes=slot->ResultBytes;
        result.ErrorOffset=slot->ErrorOffset;
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&result,sizeof(result));
        if(result.ResultBytes)
            VideoPortMoveMemory((PUCHAR)RequestPacket->OutputBuffer+
                sizeof(result),slot->Payload,result.ResultBytes);
        InterlockedExchange((volatile LONG *)&shared->Consumer,
                            (LONG)(consumer+1U));
        Nvx3dUnlockBuffers();
        statusBlock->Information=requiredBytes;
        status=NO_ERROR;
        break;
    }
#endif

    case IOCTL_NVX_3D_CLIENT_CLOSE: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_CLIENT_SESSION request;
        ULONG i,j;
        BOOLEAN found=FALSE,busy=FALSE,closeFailed=FALSE;
#if !defined(NVX_OPENRM_OS_WIN98)
        PVOID brokerKernel=NULL,brokerUser=NULL,brokerMdl=NULL;
        ULONG pid=(ULONG)(ULONG_PTR)PsGetCurrentProcessId();
#endif
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           RequestPacket->OutputBufferLength) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!Nvx3dValidateClientSession(&request,NVX_3D_CLIENT_CLOSE)||
           !engine||!Nvx3dLockBuffers()) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        for(i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++)
            if(engine->Nvx3dClientSessions[i].ClientToken==request.ClientToken
#if !defined(NVX_OPENRM_OS_WIN98)
               &&engine->Nvx3dClientSessions[i].ProcessId==pid
#endif
              ) {
                found=TRUE;break;
            }
        if(found) {
            engine->Nvx3dClientSessions[i].Closing=TRUE;
#if !defined(NVX_OPENRM_OS_WIN98)
            brokerKernel=engine->Nvx3dClientSessions[i].D3d9BrokerKernel;
            brokerUser=engine->Nvx3dClientSessions[i].D3d9BrokerUser;
            brokerMdl=engine->Nvx3dClientSessions[i].D3d9BrokerMdl;
            engine->Nvx3dClientSessions[i].D3d9BrokerKernel=NULL;
            engine->Nvx3dClientSessions[i].D3d9BrokerUser=NULL;
            engine->Nvx3dClientSessions[i].D3d9BrokerMdl=NULL;
            engine->Nvx3dClientSessions[i].D3d9BrokerBytes=0;
#endif
            Nvx3dUnlockBuffers();
#if !defined(NVX_OPENRM_OS_WIN98)
            Nvx3dReleaseBrokerBacking(brokerKernel,brokerUser,brokerMdl,FALSE);
#endif
            if(!Nvx3dCloseGraphicsClient(engine,request.ClientToken)) {
                /* A stuck channel teardown must not pin every buffer the
                   client owns: the channel backing stays retained, but the
                   ordinary buffers are released so the table cannot fill. */
                LogStr("NVX [CLIENT-LEAK]: channel close failed; freeing client buffers anyway\n");
                closeFailed=TRUE;
            }
            if(!Nvx3dLockBuffers()) {status=ERROR_BUSY;break;}
            { ULONG own=0,tot=0;
              for(j=0;j<NVX_3D_USER_BUFFER_SLOTS;j++)
                if(engine->Nvx3dBuffers[j].Id) {
                    tot++;
                    if(engine->Nvx3dBuffers[j].ClientToken==request.ClientToken) own++;
                }
              LogStr("NVX [CLIENT-LEAK]: close owned-live=");LogHex(own);
              LogStr(" total-live=");LogHex(tot);LogStr("\n"); }
            for(j=0;j<NVX_3D_USER_BUFFER_SLOTS;j++)
                if(engine->Nvx3dBuffers[j].Id&&
                   engine->Nvx3dBuffers[j].ClientToken==request.ClientToken) {
                    ULONG bufId=engine->Nvx3dBuffers[j].Id;
                    Nvx3dUnlockBuffers();
                    Nvx3dFreeBuffer(engine,bufId,request.ClientToken);
                    if(!Nvx3dLockBuffers()) { status=ERROR_DEVICE_NOT_READY; break; }
                }
            if(status==ERROR_DEVICE_NOT_READY) break;
            for(j=0;j<NVX_3D_USER_BUFFER_SLOTS;j++)
                if(engine->Nvx3dBuffers[j].Id&&
                   engine->Nvx3dBuffers[j].ClientToken==request.ClientToken)
                    busy=TRUE;
        }
#if defined(NVX_OPENRM_OS_WIN98)
        /* Win98 has no process-exit RM teardown: a killed program's RM
         * client (and every ring-3 shared-arena mapping under it) would
         * outlive it. Free the bound client with the session; the user
         * side tolerates the client already being gone. */
        ULONG rmRootToFree=0;
        if(found&&!busy)
            rmRootToFree=engine->Nvx3dClientSessions[i].OpenRmClientHandle;
#endif
        if(found&&!busy) {
            VideoPortZeroMemory(&engine->Nvx3dClientSessions[i],
                                sizeof(engine->Nvx3dClientSessions[i]));
        }
        Nvx3dUnlockBuffers();
#if defined(NVX_OPENRM_OS_WIN98)
        if(rmRootToFree) {
            BOOLEAN freed=Nvx3dOpenRmFreeHandle(rmRootToFree,rmRootToFree,
                                                rmRootToFree);
            LogStr("NVX [3D-SESSION]: freed RM client ");LogHex(rmRootToFree);
            LogStr(" ok=");LogHex(freed);LogStr("\n");
        }
#endif
        (void)closeFailed;
        status=found&&!busy?NO_ERROR:ERROR_BUSY;
        if(status==NO_ERROR)
            { LogStr("NVX [3D-SESSION]: closed client token=");
              LogHex(request.ClientToken);LogStr("\n"); }
        break;
    }

    case IOCTL_NVX_3D_CHANNEL_LEASE: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_CHANNEL_LEASE request;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!engine||!Nvx3dValidateChannelLease(&request,request.Operation)||
           !Nvx3dLockBuffers()) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(!Nvx3dClientSessionActiveLocked(engine,request.ClientToken)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        if(request.Operation==NVX_3D_CHANNEL_OPEN&&
           !Nvx3dClientAcceptsWorkLocked(engine,request.ClientToken)) {
            Nvx3dUnlockBuffers();status=ERROR_BUSY;break;
        }
        Nvx3dUnlockBuffers();
        if(request.Operation==NVX_3D_CHANNEL_OPEN) {
            status=Nvx3dOpenGraphicsClient(engine,&request)?NO_ERROR:ERROR_DEVICE_NOT_READY;
        } else {
            NVX_GR_CLIENT_CHANNEL *c=NvxGspFindClientChannel(engine,request.ClientToken);
            if(!c) status=NO_ERROR; /* idempotent display escape replay */
            else if(request.ChannelHandle!=c->Channel||
                    request.GraphicsObjectHandle!=c->Objects[0]||
                    request.ComputeObjectHandle!=c->Objects[1]||
                    request.GraphicsClassEngineId!=c->ClassIds[0]||
                    request.ComputeClassEngineId!=c->ClassIds[1]||
                    request.M2mfClassEngineId!=c->ClassIds[2]||
                    request.TwoDClassEngineId!=c->ClassIds[3]||
                    request.CopyClassEngineId!=c->ClassIds[4]||
                    request.GraphicsClassId!=c->ObjectClasses[0]||
                    request.ComputeClassId!=c->ObjectClasses[1]||
                    request.M2mfClassId!=c->ObjectClasses[2]||
                    request.TwoDClassId!=c->ObjectClasses[3]||
                    request.CopyClassId!=c->ObjectClasses[4]||
                    request.UserdOffset!=c->UserdOffset||
                    request.UserdAperture!=c->UserdAperture||
                    request.UserdAttribute!=c->UserdAttribute||
                    request.GpfifoEntries!=c->GpfifoEntries)
                status=ERROR_INVALID_PARAMETER;
            else status=Nvx3dCloseGraphicsClient(engine,request.ClientToken)?NO_ERROR:ERROR_BUSY;
        }
        if(status!=NO_ERROR) break;
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
        statusBlock->Information=sizeof(request);
        break;
    }
#endif /* !NVX_NT31 */

    case IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES: {
        PVIDEO_NUM_MODES numModes = (PVIDEO_NUM_MODES)RequestPacket->OutputBuffer;
        if (!numModes ||
            RequestPacket->OutputBufferLength < sizeof(VIDEO_NUM_MODES)) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
#if defined(NVX_NT31)
        if (devExt->NumModes == 0 && !NvxVbeInitialize(HwDeviceExtension)) {
            status = ERROR_DEV_NOT_EXIST;
            break;
        }
        (void)NvxNt31AttachOpenRm(devExt);
#endif
#if !defined(NVX_NT31)
        if (devExt->IsSecondaryDisplay && devExt->NumModes == 0) {
            NvxInitSecondaryDisplayModes(devExt);
        }
#endif
        numModes->NumModes = devExt->NumModes;
        numModes->ModeInformationLength = sizeof(VIDEO_MODE_INFORMATION);
        statusBlock->Information = sizeof(VIDEO_NUM_MODES);
        LogStr("NVX: IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES -> ");
        LogHex(devExt->NumModes);
        LogStr(" modes (IsSec=");
        LogHex(devExt->IsSecondaryDisplay);
        LogStr(")\n");
        break;
    }

    case IOCTL_VIDEO_QUERY_AVAIL_MODES: {
        ULONG requiredSize;
        if (!RequestPacket->OutputBuffer) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
#if defined(NVX_NT31)
        if (devExt->NumModes == 0 && !NvxVbeInitialize(HwDeviceExtension)) {
            status = ERROR_DEV_NOT_EXIST;
            break;
        }
        (void)NvxNt31AttachOpenRm(devExt);
#endif
#if !defined(NVX_NT31)
        if (devExt->IsSecondaryDisplay && devExt->NumModes == 0) {
            NvxInitSecondaryDisplayModes(devExt);
        }
#endif
        requiredSize = devExt->NumModes * sizeof(VIDEO_MODE_INFORMATION);
        if (RequestPacket->OutputBufferLength < requiredSize) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        VideoPortMoveMemory(RequestPacket->OutputBuffer, devExt->Modes, requiredSize);
        statusBlock->Information = requiredSize;
        LogStr("NVX: IOCTL_VIDEO_QUERY_AVAIL_MODES returned successfully (IsSec=");
        LogHex(devExt->IsSecondaryDisplay);
        LogStr(")\n");
        break;
    }

    case IOCTL_VIDEO_QUERY_CURRENT_MODE: {
        if (!RequestPacket->OutputBuffer ||
            RequestPacket->OutputBufferLength < sizeof(VIDEO_MODE_INFORMATION)) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
#if defined(NVX_NT31)
        if (devExt->ActiveWidth == 0) {
            status = ERROR_DEV_NOT_EXIST;
            break;
        }
#endif
#if !defined(NVX_NT31)
        if (devExt->IsSecondaryDisplay && devExt->NumModes == 0) {
            NvxInitSecondaryDisplayModes(devExt);
        }
#endif
        if (devExt->NumModes == 0) {
            status = ERROR_DEV_NOT_EXIST;
            statusBlock->Information = 0;
            LogStr("NVX: QUERY_CURRENT_MODE rejected: no discovered modes (IsSec=");
            LogHex(devExt->IsSecondaryDisplay);
            LogStr(")\n");
            break;
        }
        if (devExt->CurrentModeIndex >= devExt->NumModes) {
            devExt->CurrentModeIndex = 0;
        }
        VideoPortMoveMemory(
            RequestPacket->OutputBuffer,
            &devExt->Modes[devExt->CurrentModeIndex],
            sizeof(VIDEO_MODE_INFORMATION)
        );
        statusBlock->Information = sizeof(VIDEO_MODE_INFORMATION);
        LogStr("NVX: IOCTL_VIDEO_QUERY_CURRENT_MODE index=");
        LogHex(devExt->CurrentModeIndex);
        LogStr(" IsSec=");
        LogHex(devExt->IsSecondaryDisplay);
        LogStr("\n");
        break;
    }

    case IOCTL_VIDEO_SET_CURRENT_MODE: {
        PVIDEO_MODE mode = (PVIDEO_MODE)RequestPacket->InputBuffer;
        if (!mode || RequestPacket->InputBufferLength < sizeof(VIDEO_MODE)) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        ULONG requested = mode->RequestedMode & 0x3fffffffUL; /* strip NO_ZERO_MEMORY/MAP_MEM_LINEAR flags */
#if defined(NVX_NT31)
        /* WINVBE encodes a mode as mode_index * 8 + refresh_index.  The
         * VBE path advertises only refresh index zero, but accepts the same
         * NT3X encoding so the paired CSRSS DDI can round-trip ModeIndex. */
        if ((requested & 7U) != 0) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        requested >>= 3;
#endif
        if (requested >= devExt->NumModes) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }

#if !defined(NVX_NT31)
        if (devExt->IsSecondaryDisplay) {
            PNVX_DEVICE_EXTENSION prim =
                (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension;
            ULONG head = 1;
            if (!prim || devExt->ModeTimings[requested].hActive !=
                    devExt->Modes[requested].VisScreenWidth ||
                devExt->ModeTimings[requested].vActive !=
                    devExt->Modes[requested].VisScreenHeight) {
                status = ERROR_DEVICE_NOT_READY;
                break;
            }
            devExt->CurrentModeIndex = requested;
            devExt->ActiveWidth = devExt->Modes[requested].VisScreenWidth;
            devExt->ActiveHeight = devExt->Modes[requested].VisScreenHeight;
            devExt->ActiveBpp = devExt->Modes[requested].BitsPerPlane;
            devExt->ActiveFreq = devExt->Modes[requested].Frequency;
            if (!nvx_nvkms_set_mode(prim, 1, head,
                    &devExt->ModeTimings[requested],
                    devExt->ActiveWidth, devExt->ActiveHeight,
                    devExt->Modes[requested].ScreenStride, 0)) {
                LogStr("NVX [NVKMS]: secondary display mode rejected.\n");
                status = ERROR_DEVICE_NOT_READY;
                break;
            }
            status = NO_ERROR;
            break;
        }
#endif

#if defined(NVX_NT31)
        if (!NvxVbeSetMode(HwDeviceExtension, requested)) {
            status = ERROR_DEVICE_NOT_READY;
            break;
        }
        status = NO_ERROR;
        break;
#elif defined(__VXDKERNEL__)
        devExt->CurrentModeIndex = requested;
        devExt->ActiveWidth = devExt->Modes[requested].VisScreenWidth;
        devExt->ActiveHeight = devExt->Modes[requested].VisScreenHeight;
        devExt->ActiveBpp = devExt->Modes[requested].BitsPerPlane;
        devExt->ActiveFreq = devExt->Modes[requested].Frequency;
        LogStr("NVX [NATIVE]: Native primary mode switched to index: ");
        LogHex(requested);
        LogStr("\n");
        if (devExt->SecondaryDpTrainReady && !devExt->SecondaryDpTrainingAttempted) {
            NvxGspTrainSecondaryDpLink(HwDeviceExtension);
        }
        break;
#else
        NVX_DISPLAY_TIMING *timing = &devExt->ModeTimings[requested];
        ULONG oldIndex = devExt->CurrentModeIndex;
        ULONG oldWidth = devExt->ActiveWidth, oldHeight = devExt->ActiveHeight;
        ULONG oldBpp = devExt->ActiveBpp, oldFreq = devExt->ActiveFreq;
        if (timing->hActive != devExt->Modes[requested].VisScreenWidth ||
            timing->vActive != devExt->Modes[requested].VisScreenHeight) {
            status = ERROR_DEVICE_NOT_READY;
            break;
        }
        devExt->CurrentModeIndex = requested;
        devExt->ActiveWidth = devExt->Modes[requested].VisScreenWidth;
        devExt->ActiveHeight = devExt->Modes[requested].VisScreenHeight;
        devExt->ActiveBpp = devExt->Modes[requested].BitsPerPlane;
        devExt->ActiveFreq = devExt->Modes[requested].Frequency;
        if (!nvx_nvkms_set_mode(devExt, 0, 0,
                &devExt->ModeTimings[requested],
                devExt->ActiveWidth, devExt->ActiveHeight,
                devExt->Modes[requested].ScreenStride, 0)) {
            devExt->CurrentModeIndex = oldIndex;
            devExt->ActiveWidth = oldWidth;
            devExt->ActiveHeight = oldHeight;
            devExt->ActiveBpp = oldBpp;
            devExt->ActiveFreq = oldFreq;
            LogStr("NVX [NVKMS]: primary display mode rejected.\n");
            status = ERROR_DEVICE_NOT_READY;
            break;
        }
        status = NO_ERROR;
        break;
#endif
    }

    case IOCTL_VIDEO_MAP_VIDEO_MEMORY: {
        PVIDEO_MEMORY videoMemory = (PVIDEO_MEMORY)RequestPacket->InputBuffer;
        PVIDEO_MEMORY_INFORMATION memInfo = (PVIDEO_MEMORY_INFORMATION)RequestPacket->OutputBuffer;
        ULONG inIoSpace = 0;
        PVOID mappedVirtual;
        PHYSICAL_ADDRESS mapPhysical;
        ULONG length, requestedLength;
        PNVX_DEVICE_EXTENSION rmOwner = devExt;
        ULONG rmSlot = devExt->IsSecondaryDisplay ? 1U : 0U;

        if (!videoMemory || RequestPacket->InputBufferLength < sizeof(VIDEO_MEMORY) ||
            !memInfo ||
            RequestPacket->OutputBufferLength < sizeof(VIDEO_MEMORY_INFORMATION)) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        if (devExt->CurrentModeIndex >= devExt->NumModes
#if defined(NVX_NT31)
            || devExt->ActiveWidth == 0
#endif
            ) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        length = devExt->Modes[devExt->CurrentModeIndex].ScreenStride *
                 devExt->Modes[devExt->CurrentModeIndex].VisScreenHeight;
        if (!length) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        requestedLength = length;
#if defined(NVX_NT31)
        /* WINVBE rounds the visible framebuffer extent to page boundaries
         * before VideoPortMapMemory; NT 3.1's port expects the same range. */
        if (length > 0xfffff000UL) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        length = (length + 0xfffUL) & ~0xfffUL;
#endif
        mapPhysical = devExt->ModeFramebuffer[devExt->CurrentModeIndex];
        mappedVirtual = videoMemory->RequestedVirtualAddress;

#if !defined(NVX_NT31)
        {
            ULONG64 maxSurfaceBytes = length;
            ULONG64 scanoutOffset = 0;
            ULONG scanoutMemory = 0, scanoutContext = 0;
            ULONG slot = devExt->IsSecondaryDisplay ? 1U : 0U;

            if (devExt->IsSecondaryDisplay) {
                rmOwner = (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension;
                if (!rmOwner) {
                    status = ERROR_DEVICE_NOT_READY;
                    break;
                }
            }
            for (ULONG modeIndex = 0; modeIndex < devExt->NumModes;
                 ++modeIndex) {
                ULONG64 modeBytes =
                    (ULONG64)devExt->Modes[modeIndex].ScreenStride *
                    devExt->Modes[modeIndex].VisScreenHeight;
                if (modeBytes > maxSurfaceBytes)
                    maxSurfaceBytes = modeBytes;
            }
#if NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP
            if (maxSurfaceBytes > 0xffffffffULL -
                    NVX_XP_D3D9_OFFSCREEN_HEAP_BYTES) {
                status = ERROR_INSUFFICIENT_BUFFER;
                break;
            }
            maxSurfaceBytes += NVX_XP_D3D9_OFFSCREEN_HEAP_BYTES;
            if (maxSurfaceBytes > 0xffffffffULL) {
                status = ERROR_INSUFFICIENT_BUFFER;
                break;
            }
            length = (ULONG)maxSurfaceBytes;
            requestedLength = length;
#endif
            /* A slot created earlier (e.g. by the modeset) only has to hold
               the current mode. */
            if (!nvx_openrm_alloc_scanout(rmOwner, slot, maxSurfaceBytes,
                    &scanoutMemory, &scanoutContext, &scanoutOffset) &&
                (maxSurfaceBytes == length ||
                 !nvx_openrm_alloc_scanout(rmOwner, slot, length,
                    &scanoutMemory, &scanoutContext, &scanoutOffset))) {
                LogStr("NVX [OPENRM]: RM local scanout allocation failed for head=");
                LogHex(slot);LogStr(" bytes=");LogHex(maxSurfaceBytes);
                LogStr("\n");
                status = ERROR_DEVICE_NOT_READY;
                break;
            }
            (void)scanoutMemory;
            (void)scanoutContext;
            mapPhysical = rmOwner->PhysicalBar1;
            mapPhysical.QuadPart += scanoutOffset;
            for (ULONG modeIndex = 0; modeIndex < devExt->NumModes;
                 ++modeIndex)
                devExt->ModeFramebuffer[modeIndex] = mapPhysical;
        }
#endif

        status = VideoPortMapMemory(
            HwDeviceExtension,
            mapPhysical,
            &length,
            &inIoSpace,
            &mappedVirtual
        );

        LogStr("NVX: Mapping scanout physical ");
        LogHex(mapPhysical.QuadPart);
        LogStr(" stride ");LogHex(devExt->Modes[devExt->CurrentModeIndex].ScreenStride);
        LogStr(" bpp ");LogHex(devExt->ActiveBpp);
        LogStr(" IsSecondary: ");LogHex(devExt->IsSecondaryDisplay);LogStr("\n");
        LogStr("NVX: VideoPortMapMemory status: ");
        LogHex(status);
        LogStr(" Virtual: ");
        LogHex((unsigned long long)mappedVirtual);
        LogStr("\n");

        if (status == NO_ERROR && (!mappedVirtual || length < requestedLength)) {
            if (mappedVirtual)
                (void)VideoPortUnmapMemory(HwDeviceExtension, mappedVirtual, 0);
            mappedVirtual = NULL;
            status = ERROR_INSUFFICIENT_BUFFER;
        }

        if (status == NO_ERROR) {
            memInfo->VideoRamBase = mappedVirtual;
            memInfo->VideoRamLength = length;
            memInfo->FrameBufferBase = mappedVirtual;
#if NVX_ENABLE_EXPERIMENTAL_XP_D3D9_HEAP
            memInfo->FrameBufferLength = length;
#else
            memInfo->FrameBufferLength = requestedLength;
#endif
            devExt->FramebufferVirtual = mappedVirtual;
            if (!devExt->IsSecondaryDisplay) {
                LogStr("NVX [NVKMS]: primary framebuffer mapped to registered RM surface.\n");
            } else {
                LogStr("NVX [NVKMS]: secondary framebuffer mapped to registered RM surface.\n");
            }
            statusBlock->Information = sizeof(VIDEO_MEMORY_INFORMATION);
        }
        break;
    }

    case IOCTL_VIDEO_UNMAP_VIDEO_MEMORY: {
        PVIDEO_MEMORY videoMemory = (PVIDEO_MEMORY)RequestPacket->InputBuffer;
        if (!videoMemory || RequestPacket->InputBufferLength < sizeof(VIDEO_MEMORY)) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        status = VideoPortUnmapMemory(
            HwDeviceExtension,
            videoMemory->RequestedVirtualAddress,
            0
        );
        devExt->GspScanoutMapped=FALSE;
        break;
    }

    case IOCTL_VIDEO_SWITCH_DUALVIEW: {
        PULONG pSwitch = (PULONG)RequestPacket->InputBuffer;
        ULONG switchVal = (pSwitch && RequestPacket->InputBufferLength >= sizeof(ULONG)) ? *pSwitch : 0;
        LogStr("NVX [DUALVIEW]: IOCTL_VIDEO_SWITCH_DUALVIEW called with val=");
        LogHex(switchVal);
        LogStr(" IsSecondary=");
        LogHex(devExt->IsSecondaryDisplay);
        LogStr("\n");
        devExt->DualViewAttached = (switchVal != 0);
#if !defined(NVX_NT31)
        if (devExt->IsSecondaryDisplay && devExt->NumModes == 0) {
            NvxInitSecondaryDisplayModes(devExt);
        }
#endif
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_GET_CHILD_STATE: {
        PULONG childPtr = (PULONG)RequestPacket->InputBuffer;
        PULONG statePtr = (PULONG)RequestPacket->OutputBuffer;
        ULONG childId;
        ULONG state = VIDEO_CHILD_ACTIVE;
        PNVX_DEVICE_EXTENSION prim = devExt->IsSecondaryDisplay ?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension : devExt;
        ULONG mon0 = (prim && prim->MonitorCount >= 1) ? prim->MonitorIds[0] : 0;
        ULONG mon1 = (prim && prim->MonitorCount >= 2) ? prim->MonitorIds[1] : 0;
        BOOLEAN isPrimary, isSecondary;

        if (RequestPacket->InputBufferLength < sizeof(ULONG) ||
            RequestPacket->OutputBufferLength < sizeof(ULONG) ||
            !childPtr || !statePtr) {
            status = ERROR_INSUFFICIENT_BUFFER;
            break;
        }

        childId = *childPtr;
        LogStr("NVX [DUALVIEW]: IOCTL_VIDEO_GET_CHILD_STATE child=");
        LogHex(childId);
        LogStr(" IsSec=");
        LogHex(devExt->IsSecondaryDisplay);
        LogStr("\n");

        isPrimary = (mon0 != 0 && childId == mon0);
        isSecondary = (mon1 != 0 && childId == mon1);

        if (devExt->IsSecondaryDisplay) {
            /* The secondary adapter is active only for a discovered second
             * monitor assigned to it. */
            if (isSecondary) {
                state = VIDEO_CHILD_ACTIVE;
            } else {
                state = 0;
            }
        } else {
            /* Unknown IDs and absent monitors are never advertised active. */
            if (isPrimary) {
                state = VIDEO_CHILD_ACTIVE;
            } else if (isSecondary) {
                state = VIDEO_CHILD_DETACHED;
            } else {
                state = 0;
            }
        }

        *statePtr = state;
        statusBlock->Information = sizeof(ULONG);
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_VALIDATE_CHILD_STATE_CONFIGURATION: {
        PVIDEO_CHILD_STATE_CONFIGURATION config = (PVIDEO_CHILD_STATE_CONFIGURATION)RequestPacket->InputBuffer;
        if (config && RequestPacket->InputBufferLength >= sizeof(ULONG)) {
            LogStr("NVX [DUALVIEW]: VALIDATE_CHILD_STATE count=");
            LogHex(config->Count);
            LogStr(" IsSec=");
            LogHex(devExt->IsSecondaryDisplay);
            LogStr("\n");
        }
        if (RequestPacket->OutputBuffer && RequestPacket->OutputBufferLength >= sizeof(ULONG)) {
            *(PULONG)RequestPacket->OutputBuffer = 1; /* 1 = proceed with change/extend */
            statusBlock->Information = sizeof(ULONG);
        }
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_SET_CHILD_STATE_CONFIGURATION: {
        PVIDEO_CHILD_STATE_CONFIGURATION config = (PVIDEO_CHILD_STATE_CONFIGURATION)RequestPacket->InputBuffer;
        PNVX_DEVICE_EXTENSION prim = devExt->IsSecondaryDisplay ?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension : devExt;
        ULONG mon1 = (prim && prim->MonitorCount >= 2) ? prim->MonitorIds[1] : 0;

        if (config && RequestPacket->InputBufferLength >= sizeof(ULONG)) {
            ULONG count = config->Count;
            LogStr("NVX [DUALVIEW]: SET_CHILD_STATE count=");
            LogHex(count);
            LogStr(" IsSec=");
            LogHex(devExt->IsSecondaryDisplay);
            LogStr("\n");
            for (ULONG i = 0; i < count; i++) {
                if ((PCHAR)&config->ChildStateArray[i + 1] > (PCHAR)RequestPacket->InputBuffer + RequestPacket->InputBufferLength)
                    break;
                ULONG cid = config->ChildStateArray[i].Id;
                ULONG cstate = config->ChildStateArray[i].State;
                LogStr("NVX [DUALVIEW]: child id=");
                LogHex(cid);
                LogStr(" state=");
                LogHex(cstate);
                LogStr("\n");
                if (mon1 != 0 && cid == mon1) {
                    BOOLEAN attached = ((cstate & VIDEO_CHILD_ACTIVE) != 0);
                    devExt->DualViewAttached = attached;
                    if (devExt->SecondaryDeviceExtension) {
                        ((PNVX_DEVICE_EXTENSION)devExt->SecondaryDeviceExtension)->DualViewAttached = attached;
                    }
                    if (prim && prim->SecondaryDeviceExtension) {
                        ((PNVX_DEVICE_EXTENSION)prim->SecondaryDeviceExtension)->DualViewAttached = attached;
                    }
                }
            }
        }
        statusBlock->Information = 0;
        status = NO_ERROR;
        break;
    }

    case IOCTL_VIDEO_RESET_DEVICE:
#if defined(NVX_NT31)
        status = NvxVbeResetMode(HwDeviceExtension) ?
            NO_ERROR : ERROR_DEVICE_NOT_READY;
#else
        status = NO_ERROR;
#endif
        break;

    case IOCTL_VIDEO_SET_COLOR_REGISTERS:
#if defined(NVX_NT31)
        status = NvxVbeSetColorRegisters(HwDeviceExtension,
            RequestPacket->InputBuffer, RequestPacket->InputBufferLength) ?
            NO_ERROR : ERROR_INVALID_PARAMETER;
#else
        status = NO_ERROR;
#endif
        break;

#if !defined(NVX_NT31)
    case IOCTL_NVX_3D_PRESENT_COPY:
    case IOCTL_NVX_WDDM_PRESENT:
    case IOCTL_NVX_3D_PRESENT_BATCH: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_PRESENT_COPY legacy;
        NVX_WDDM_PRESENT wddmPresent;
        BOOLEAN isWddm=(RequestPacket->IoControlCode==IOCTL_NVX_WDDM_PRESENT);
        ULONG visW,visH;
        const NVX_3D_PRESENT_COPY *copies;
        ULONG count;
        NVX_GPU_COPY_RECT rects[NVX_3D_MAX_COPY_RECTS];
        NVX_3D_USER_BUFFER_ENTRY saved;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        ULONG64 dstBase,surfaceBytes;
        ULONG dstPitch,i,pendingCopySlot=0,copySlot=0;
        ULONG64 copyFence=0;
        BOOLEAN valid=TRUE,copied,copyReserved;
        BOOLEAN samplePixels;
        ULONG sampleBytes=0,sampleHash=2166136261UL,sampleNonzero=0;
        ULONG64 sampleDestination=0;
        static ULONG s_presentCopyCount;
        if(!RequestPacket->InputBuffer||RequestPacket->OutputBufferLength) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(isWddm) {
            if(RequestPacket->InputBufferLength!=sizeof(wddmPresent)) {
                status=ERROR_INVALID_PARAMETER;break;
            }
            VideoPortMoveMemory(&wddmPresent,RequestPacket->InputBuffer,sizeof(wddmPresent));
            legacy=wddmPresent.Copy;
            copies=&legacy;count=1;
        } else if(RequestPacket->IoControlCode==IOCTL_NVX_3D_PRESENT_COPY) {
            if(RequestPacket->InputBufferLength!=sizeof(NVX_3D_PRESENT_COPY)) {
                status=ERROR_INVALID_PARAMETER;break;
            }
            VideoPortMoveMemory(&legacy,RequestPacket->InputBuffer,sizeof(legacy));
            copies=&legacy;count=1;
        } else {
            const NVX_3D_PRESENT_BATCH *batch=RequestPacket->InputBuffer;
            if(RequestPacket->InputBufferLength!=sizeof(*batch)) {
                status=ERROR_INVALID_PARAMETER;break;
            }
            if(batch->Size!=sizeof(*batch)||batch->Version!=NVX_3D_ABI_VERSION||
               !batch->Count||batch->Count>NVX_3D_MAX_COPY_RECTS||batch->Reserved) {
                status=ERROR_INVALID_PARAMETER;break;
            }
            copies=batch->Copies;count=batch->Count;
        }
        /* XP dispatches the HDC escape to both extensions. Present once. */
        if(devExt->IsSecondaryDisplay) {
            status=NO_ERROR;
            statusBlock->Information=RequestPacket->InputBufferLength;break;
        }
        if(engine&&count&&copies&&copies[0].BufferId&&
           !Nvx3dWaitBufferCopy(engine,copies[0].BufferId,
                                copies[0].ClientToken)) {
            status=ERROR_DEVICE_NOT_READY;break;
        }
        /* Retirement takes the BO lock internally. */
        if(engine) Nvx3dReapPendingCopies(engine);
        if(!engine||!engine->GspCopyVerified||engine->GspChannelFaulted||
           (!isWddm&&devExt->CurrentModeIndex>=devExt->NumModes)||
           !Nvx3dLockBuffers()) {
            status=ERROR_NOT_SUPPORTED;break;
        }
        entry=Nvx3dFindBuffer(engine,copies[0].BufferId);
        if(!entry||entry->Busy||
           entry->ClientToken!=copies[0].ClientToken||
           entry->Usage!=NVX_3D_USAGE_GART_BUFFER||entry->TileMode||
           entry->MemoryKind||!entry->SystemVirtual||!entry->GpuVa||
           !Nvx3dClientAcceptsWorkLocked(engine,entry->ClientToken)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        if(isWddm) {
            ULONG64 segBytes=0;
            ULONG64 segVa=nvx_openrm_segment_gpu_va(engine,&segBytes);
            dstPitch=wddmPresent.DstPitch;
            visW=wddmPresent.VisWidth;visH=wddmPresent.VisHeight;
            surfaceBytes=(ULONG64)dstPitch*visH;
            dstBase=segVa+wddmPresent.DstOffset;
            if(!segVa||wddmPresent.DstOffset>segBytes||
               surfaceBytes>segBytes-wddmPresent.DstOffset||
               !visW||!visH||(dstPitch&3U)||dstPitch<(ULONG64)visW*4U||
               wddmPresent.Reserved)
                valid=FALSE;
        } else {
            dstPitch=devExt->Modes[devExt->CurrentModeIndex].ScreenStride;
            visW=devExt->Modes[devExt->CurrentModeIndex].VisScreenWidth;
            visH=devExt->Modes[devExt->CurrentModeIndex].VisScreenHeight;
            surfaceBytes=(ULONG64)dstPitch*visH;
            dstBase=engine->GspVramGpuVa;
            if(dstPitch<(ULONG64)visW*4U)
                valid=FALSE;
        }
        for(i=0;i<count&&valid;i++) {
            const NVX_3D_PRESENT_COPY *r=&copies[i];
            ULONG64 srcOffset,dstOffset,dstSpan;
            if(r->BufferId!=entry->Id||r->ClientToken!=entry->ClientToken||
               !Nvx3dValidatePresentCopy(r,sizeof(*r),entry->Bytes,visW,visH)||
               r->SourcePitch>0x01000000UL) {valid=FALSE;break;}
            srcOffset=(ULONG64)r->SourceY*r->SourcePitch+(ULONG64)r->SourceX*4U;
            dstOffset=(ULONG64)r->DestinationY*dstPitch+(ULONG64)r->DestinationX*4U;
            dstSpan=(ULONG64)(r->Height-1U)*dstPitch+r->Width*4U;
            if(dstSpan>0x01000000ULL||dstOffset>surfaceBytes||
               dstSpan>surfaceBytes-dstOffset||entry->GpuVa>~0ULL-srcOffset||
               dstBase>~0ULL-dstOffset) {valid=FALSE;break;}
            rects[i].SrcVa=entry->GpuVa+srcOffset;
            rects[i].DstVa=dstBase+dstOffset;
            rects[i].SrcPitch=r->SourcePitch;rects[i].DstPitch=dstPitch;
            rects[i].BytesPerLine=r->Width*4U;rects[i].LineCount=r->Height;
        }
        if(!valid) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        entry->Busy=TRUE;saved=*entry;
        Nvx3dUnlockBuffers();
        NvxMdlFlushGartBacking(saved.SystemMdl,FALSE);
        /* Sample the middle of an actual copied rectangle, not a possibly
         * black border. Keep source reads under the entry's Busy lifetime. */
        samplePixels=s_presentCopyCount<5||
            (NVX_TRACE_HOTPATH&&s_presentCopyCount%600==0);
        if(samplePixels) {
            const NVX_3D_PRESENT_COPY *r=&copies[0];
            ULONG x=r->Width/2U,y=r->Height/2U,j;
            ULONG64 offset=(ULONG64)(r->SourceY+y)*r->SourcePitch+
                           (ULONG64)(r->SourceX+x)*4U;
            volatile const UCHAR *pixels=
                (volatile const UCHAR *)saved.SystemVirtual+(SIZE_T)offset;
            sampleBytes=(r->Width-x)*4U;
            if(sampleBytes>256U) sampleBytes=256U;
            sampleDestination=(ULONG64)(r->DestinationY+y)*dstPitch+
                              (ULONG64)(r->DestinationX+x)*4U;
            for(j=0;j<sampleBytes;j++) {
                UCHAR pixel=pixels[j];
                sampleHash=(sampleHash^pixel)*16777619UL;
                /* Ignore X/alpha bytes when counting visible color. */
                if((j&3U)!=3U&&pixel) sampleNonzero++;
            }
        }
        if(engine->OpenRmLifecycleState && saved.RmApiOwned) {
            ULONG64 kernelSrcVa=0;
            if(Nvx3dEnsureKernelGartAlias(engine,&saved,&kernelSrcVa) && kernelSrcVa) {
                for(i=0;i<count;i++)
                    rects[i].SrcVa=(rects[i].SrcVa-saved.GpuVa)+kernelSrcVa;
                saved.RmKernelGpuVa=kernelSrcVa;
            } else if(isWddm) {
                /* No CPU fallback into the segment: the copy must be GPU-side. */
                if(Nvx3dLockBuffers()) {
                    entry=Nvx3dFindBuffer(engine,saved.Id);
                    if(entry&&entry->Busy&&entry->GpuVa==saved.GpuVa)
                        entry->Busy=FALSE;
                    Nvx3dUnlockBuffers();
                }
                status=ERROR_DEVICE_NOT_READY;
                break;
            } else if(saved.SystemVirtual) {
                PVOID scanoutMapped=NULL;
                ULONG ri, row;
                copied=nvx_openrm_get_scanout_cpu_mapping(engine,0,&scanoutMapped)&&scanoutMapped;
                for(ri=0;ri<count&&copied;ri++) {
                    const NVX_3D_PRESENT_COPY *r=&copies[ri];
                    ULONG64 srcBaseOff=(ULONG64)r->SourceY*r->SourcePitch+(ULONG64)r->SourceX*4U;
                    ULONG64 dstBaseOff=(ULONG64)r->DestinationY*dstPitch+(ULONG64)r->DestinationX*4U;
                    ULONG rowBytes=r->Width*4U;
                    const UCHAR *srcPtr=(const UCHAR *)saved.SystemVirtual+srcBaseOff;
                    UCHAR *dstPtr=(UCHAR *)scanoutMapped+dstBaseOff;
                    for(row=0;row<r->Height;row++) {
                        VideoPortMoveMemory(dstPtr+(ULONG64)row*dstPitch,
                                            (PVOID)(srcPtr+(ULONG64)row*r->SourcePitch),
                                            rowBytes);
                    }
                }
                if(copied) __sync_synchronize();
                if(Nvx3dLockBuffers()) {
                    entry=Nvx3dFindBuffer(engine,saved.Id);
                    if(entry&&entry->Busy&&entry->GpuVa==saved.GpuVa)
                        entry->Busy=FALSE;
                    Nvx3dUnlockBuffers();
                }
                if(copied) {
                    status=NO_ERROR;statusBlock->Information=RequestPacket->InputBufferLength;
                    s_presentCopyCount++;
                } else status=ERROR_DEVICE_NOT_READY;
                break;
            }
        }
        copyReserved=Nvx3dReservePendingCopy(engine,saved.Id,saved.ClientToken,
                                               &pendingCopySlot,&copySlot);
        copied=copyReserved&&NvxGspSubmitCopyRectsAsync(engine,rects,count,
                                                        copySlot,&copyFence);
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,saved.Id);
            if(entry&&entry->Busy&&entry->GpuVa==saved.GpuVa) {
                entry->Busy=FALSE;
                if(copied) {
                    NVX_3D_PENDING_COPY *pending=
                        &engine->Nvx3dPendingCopies[pendingCopySlot];
                    entry->CopyRefs++;
                    entry->CopySlot=copySlot;
                    entry->CopyFence=copyFence;
                    pending->FenceValue=copyFence;
                    __sync_synchronize();pending->State=2U;
                }
            }
            Nvx3dUnlockBuffers();
        }
        if(copyReserved&&!copied)
            Nvx3dCancelPendingCopy(engine,pendingCopySlot,copySlot);
        if(copied) {
            status=NO_ERROR;statusBlock->Information=RequestPacket->InputBufferLength;
            s_presentCopyCount++;
            /* WDDM reuses its staging band right away: finish the copy first. */
            if(isWddm&&!Nvx3dWaitBufferCopy(engine,saved.Id,saved.ClientToken))
                status=ERROR_DEVICE_NOT_READY;
            if(!isWddm) {
                /* Zink/nouveau present ring buffers: the GPU renders the next
                   frame into a staging slot while this copy is in flight, and
                   reuses a slot two frames later. The copy engine retires in
                   order, so waiting for the previous present's copy here
                   guarantees a slot is idle before it is overwritten (torn,
                   partly rendered frames otherwise). Usually already done. */
                static ULONG64 s_prevPresentId,s_prevPresentToken;
                if(s_prevPresentId&&s_prevPresentId!=saved.Id)
                    (void)Nvx3dWaitBufferCopy(engine,s_prevPresentId,
                                              s_prevPresentToken);
                s_prevPresentId=saved.Id;
                s_prevPresentToken=saved.ClientToken;
            }
            if(samplePixels) {
                ULONG scanoutHash=0;
                BOOLEAN completed=Nvx3dWaitBufferCopy(engine,saved.Id,saved.ClientToken);
                BOOLEAN mapped=completed&&nvx_openrm_hash_scanout(engine,0,
                    sampleDestination,sampleBytes,&scanoutHash);
                LogStr("NVX [PRESENT-PIXELS]: frame=");LogHex(s_presentCopyCount);
                LogStr(" color-bytes=");LogHex(sampleNonzero);
                LogStr(" source-hash=");LogHex(sampleHash);
                LogStr(" scanout-hash=");LogHex(scanoutHash);
                LogStr(" completed=");LogHex(completed);
                LogStr(" rm-mapped=");LogHex(mapped);
                LogStr(" dst-va=");LogHex(dstBase);
                LogStr(" dst-offset=");LogHex(sampleDestination);
                LogStr(" dst-pitch=");LogHex(dstPitch);
                LogStr(" rect-w=");LogHex(copies[0].Width);
                LogStr(" rect-h=");LogHex(copies[0].Height);LogStr("\n");
            }
            if(s_presentCopyCount<=5||s_presentCopyCount%10000==0) {
                LogStr("NVX [PRESENT]: queued async GART-to-scanout batch #");
                LogHex(s_presentCopyCount);LogStr(" rects=");LogHex(count);
                LogStr(" src=");LogHex(saved.GpuVa);LogStr("\n");
            }
        } else status=ERROR_DEVICE_NOT_READY;
        break;
    }

    case IOCTL_NVX_ACCEL_COPY: {
        PNVX_ACCEL_COPY_PARAMS params = (PNVX_ACCEL_COPY_PARAMS)RequestPacket->InputBuffer;
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        static ULONG s_copyCount = 0;
        ULONG64 base,surfaceBytes,srcOffset,dstOffset,srcSpan,dstSpan;
        ULONG srcX,srcY,dstX,dstY;
        BOOLEAN overlapMove=FALSE,copied=FALSE;
        if (!params || RequestPacket->InputBufferLength < sizeof(NVX_ACCEL_COPY_PARAMS)) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        if (!engine || !engine->GspCopyVerified || engine->GspChannelFaulted ||
            !params->BytesPerLine || params->BytesPerLine>0x01000000UL ||
            !params->LineCount || !params->SrcPitch || !params->DstPitch ||
            params->SrcPitch<params->BytesPerLine || params->DstPitch<params->BytesPerLine ||
            (params->BytesPerLine&3) || (params->SrcPitch&3) || (params->DstPitch&3) ||
            devExt->CurrentModeIndex>=devExt->NumModes) {
            status = ERROR_NOT_SUPPORTED;
            { static LONG n; if (n++ < 6) { LogStr("NVX [ACCEL-COPY]: rejected unsupported eng="); LogHex(engine!=NULL);
              LogStr(" verified="); LogHex(engine?engine->GspCopyVerified:0); LogStr(" faulted="); LogHex(engine?engine->GspChannelFaulted:0);
              LogStr(" bpl="); LogHex(params->BytesPerLine); LogStr(" lines="); LogHex(params->LineCount);
              LogStr(" sp="); LogHex(params->SrcPitch); LogStr(" dp="); LogHex(params->DstPitch); LogStr("\n"); } }
            break;
        }
        base=engine->GspVramGpuVa+(devExt->IsSecondaryDisplay?0x2000000ULL:0ULL);
        if(devExt->IsSecondaryDisplay && !engine->GspSecondaryVaMapped){status=ERROR_NOT_SUPPORTED;break;}
        surfaceBytes=(ULONG64)devExt->Modes[devExt->CurrentModeIndex].ScreenStride*
            devExt->Modes[devExt->CurrentModeIndex].VisScreenHeight;
        srcSpan=(ULONG64)(params->LineCount-1)*params->SrcPitch+params->BytesPerLine;
        dstSpan=(ULONG64)(params->LineCount-1)*params->DstPitch+params->BytesPerLine;
        srcOffset=(params->SrcGpuVa>=base)?params->SrcGpuVa-base:surfaceBytes+1;
        dstOffset=(params->DstGpuVa>=base)?params->DstGpuVa-base:surfaceBytes+1;
        if (params->LineCount>0x10000UL || srcSpan>0x01000000ULL ||
            dstSpan>0x01000000ULL || params->SrcGpuVa<base || params->DstGpuVa<base ||
            srcOffset>surfaceBytes || dstOffset>surfaceBytes ||
            srcSpan>surfaceBytes-srcOffset || dstSpan>surfaceBytes-dstOffset ||
            ((params->SrcGpuVa-base)&3) || ((params->DstGpuVa-base)&3)) {
            status=ERROR_INVALID_PARAMETER;
            { static LONG n; if (n++ < 6) { LogStr("NVX [ACCEL-COPY]: rejected range src="); LogHex((ULONG)params->SrcGpuVa);
              LogStr(" dst="); LogHex((ULONG)params->DstGpuVa); LogStr(" base="); LogHex((ULONG)base);
              LogStr(" srcSpan="); LogHex((ULONG)srcSpan); LogStr(" surf="); LogHex((ULONG)surfaceBytes); LogStr("\n"); } }
            break;
        }
        /* Bounding spans can intersect for disjoint 2D rectangles because
           the rows include pitch padding. Resolve those intersections using
           the actual rectangle coordinates. The scratch memmove path is only
           valid for equal pitches and rectangles wholly inside each row. */
        if (srcOffset<dstOffset+dstSpan && dstOffset<srcOffset+srcSpan) {
            if (params->SrcPitch!=params->DstPitch) {
                status=ERROR_INVALID_PARAMETER;
                break;
            }
            srcX=(ULONG)(srcOffset%params->SrcPitch);
            srcY=(ULONG)(srcOffset/params->SrcPitch);
            dstX=(ULONG)(dstOffset%params->DstPitch);
            dstY=(ULONG)(dstOffset/params->DstPitch);
            if (srcX>params->SrcPitch-params->BytesPerLine ||
                dstX>params->DstPitch-params->BytesPerLine) {
                status=ERROR_INVALID_PARAMETER;
                break;
            }
            if (srcY<dstY+params->LineCount &&
                dstY<srcY+params->LineCount &&
                srcX<dstX+params->BytesPerLine &&
                dstX<srcX+params->BytesPerLine)
                overlapMove=TRUE;
        }
        if (overlapMove)
            copied=NvxGspSubmitMemmove2D(engine,params->DstGpuVa,
                params->SrcGpuVa,params->SrcPitch,params->BytesPerLine,
                params->LineCount,dstY>srcY);
        else
            copied=NvxGspSubmitCopy2D(engine,params->DstGpuVa,params->SrcGpuVa,
                params->SrcPitch,params->DstPitch,params->BytesPerLine,
                params->LineCount);
        if (copied) {
            status = NO_ERROR;
            statusBlock->Information = sizeof(NVX_ACCEL_COPY_PARAMS);
            s_copyCount++;
            if ((s_copyCount <= 5) || (s_copyCount % 10000 == 0)) {
                LogStr(overlapMove?"NVX [ACCEL]: GPU overlap-safe Copy #":"NVX [ACCEL]: GPU Copy #"); LogHex(s_copyCount);
                LogStr(" srcOffset=");LogHex(srcOffset);
                LogStr(" dstOffset=");LogHex(dstOffset);
                LogStr(" bytesPerLine=");LogHex(params->BytesPerLine);
                LogStr(" lines=");LogHex(params->LineCount);LogStr("\n");
            }
        } else {
            status = ERROR_DEVICE_NOT_READY;
            { static LONG n; if (n++ < 6) { LogStr("NVX [ACCEL-COPY]: CE copy failed overlap="); LogHex(overlapMove);
              LogStr(" lines="); LogHex(params->LineCount); LogStr(" bpl="); LogHex(params->BytesPerLine); LogStr("\n"); } }
        }
        break;
    }

    case IOCTL_NVX_ACCEL_FILL: {
        PNVX_ACCEL_FILL_PARAMS params = (PNVX_ACCEL_FILL_PARAMS)RequestPacket->InputBuffer;
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        static ULONG s_fillCount = 0;
        ULONG64 base,surfaceBytes,offset;
        if (!params || RequestPacket->InputBufferLength != sizeof(NVX_ACCEL_FILL_PARAMS)) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        if (!engine || !engine->GspCopyVerified || engine->GspChannelFaulted ||
            devExt->CurrentModeIndex>=devExt->NumModes || !params->Bytes ||
            params->Bytes>0x01000000UL || (params->Bytes&3)) {
            status = ERROR_NOT_SUPPORTED;
            break;
        }
        base=engine->GspVramGpuVa+(devExt->IsSecondaryDisplay?0x2000000ULL:0ULL);
        if(devExt->IsSecondaryDisplay && !engine->GspSecondaryVaMapped){status=ERROR_NOT_SUPPORTED;break;}
        surfaceBytes=(ULONG64)devExt->Modes[devExt->CurrentModeIndex].ScreenStride*
            devExt->Modes[devExt->CurrentModeIndex].VisScreenHeight;
        if(params->DstGpuVa<base || params->DstGpuVa-base>surfaceBytes ||
           params->Bytes>surfaceBytes-(params->DstGpuVa-base) ||
           ((params->DstGpuVa-base)&3)) {
            status=ERROR_INVALID_PARAMETER;
            break;
        }
        offset=params->DstGpuVa-base;
        if (NvxGspSubmitFill(engine, params->DstGpuVa, params->Color, params->Bytes)) {
            status = NO_ERROR;
            statusBlock->Information = sizeof(NVX_ACCEL_FILL_PARAMS);
            s_fillCount++;
            if ((s_fillCount <= 5) || (s_fillCount % 10000 == 0)) {
                LogStr("NVX [2D]: GPU solid fill #"); LogHex(s_fillCount);
                LogStr(" offset=");LogHex(offset);
                LogStr(" color "); LogHex(params->Color);
                LogStr(" bytes "); LogHex(params->Bytes); LogStr("\n");
            }
        } else {
            status = ERROR_DEVICE_NOT_READY;
        }
        break;
    }

    case IOCTL_NVX_ACCEL_FILL_RECT: {
        PNVX_ACCEL_FILL_RECT_PARAMS params =
            (PNVX_ACCEL_FILL_RECT_PARAMS)RequestPacket->InputBuffer;
        PNVX_DEVICE_EXTENSION engine = devExt->IsSecondaryDisplay ?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension : devExt;
        PVIDEO_MODE_INFORMATION mode;
        ULONG64 base, surfaceBytes, offset;
        static ULONG s_fillRectCount;

        if (!params || RequestPacket->InputBufferLength != sizeof(*params)) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        if (!engine || !engine->GspCopyVerified || engine->GspChannelFaulted ||
            devExt->CurrentModeIndex >= devExt->NumModes ||
            !params->BytesPerLine || !params->LineCount ||
            params->BytesPerLine > params->Pitch || params->Pitch == 0 ||
            (params->BytesPerLine & 3U) || (params->DstGpuVa & 3ULL) ||
            params->LineCount > 4096U) {
            status = ERROR_NOT_SUPPORTED;
            break;
        }
        mode = &devExt->Modes[devExt->CurrentModeIndex];
        if (params->Pitch != mode->ScreenStride ||
            mode->BitsPerPlane * mode->NumberOfPlanes != 32U) {
            status = ERROR_NOT_SUPPORTED;
            break;
        }
        base = engine->GspVramGpuVa +
            (devExt->IsSecondaryDisplay ? 0x2000000ULL : 0ULL);
        if(devExt->IsSecondaryDisplay && !engine->GspSecondaryVaMapped){status=ERROR_NOT_SUPPORTED;break;}
        surfaceBytes = (ULONG64)mode->ScreenStride * mode->VisScreenHeight;
        if (params->DstGpuVa < base || params->DstGpuVa - base >= surfaceBytes) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        offset = params->DstGpuVa - base;
        if ((offset % params->Pitch) + params->BytesPerLine > params->Pitch ||
            params->LineCount > (surfaceBytes - offset) / params->Pitch) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        {
            ULONG preHash = 0, postHash = 0, expectHash = 2166136261UL, k;
            BOOLEAN diag = engine->OpenRmLifecycleState && s_fillRectCount < 4;
            BOOLEAN preOk = FALSE, postOk = FALSE, fillOk;
            ULONG slot = devExt->IsSecondaryDisplay ? 1U : 0U;
            if (diag)
                preOk = nvx_openrm_hash_scanout(engine, slot, offset, 4U, &preHash);
            fillOk = NvxGspSubmitFillRect(engine, params->DstGpuVa, params->Color,
                                 params->BytesPerLine, params->Pitch,
                                 params->LineCount);
            if (diag && fillOk) {
                postOk = nvx_openrm_hash_scanout(engine, slot, offset, 4U, &postHash);
                for (k = 0; k < 4; ++k) {
                    expectHash ^= (params->Color >> (8 * k)) & 0xffU;
                    expectHash *= 16777619UL;
                }
                LogStr("NVX [CE-FILL-DIAG]: offset="); LogHex((ULONG)offset);
                LogStr(" pre="); LogHex(preOk ? preHash : 0xdeadU);
                LogStr(" post="); LogHex(postOk ? postHash : 0xdeadU);
                LogStr(" expect="); LogHex(expectHash);
                LogStr(" color="); LogHex(params->Color); LogStr("\n");
            }
            if (!fillOk) {
                LogStr("NVX [CE-FILL]: CE fill failed; reporting failure so the DDI falls back to CPU rows="); LogHex(params->LineCount);
                LogStr(" faulted="); LogHex(engine->GspChannelFaulted);
                LogStr("\n");
                status = ERROR_DEVICE_NOT_READY;
                break;
            }
        }
        {
            status = NO_ERROR;
            statusBlock->Information = sizeof(*params);
            ++s_fillRectCount;
            if (s_fillRectCount == 1 || (s_fillRectCount % 4096U) == 0) {
                LogStr("NVX [2D]: validated fill rect #"); LogHex(s_fillRectCount);
                LogStr(" xbytes="); LogHex((ULONG)(offset % params->Pitch));
                LogStr(" y="); LogHex((ULONG)(offset / params->Pitch));
                LogStr(" widthbytes="); LogHex(params->BytesPerLine);
                LogStr(" rows="); LogHex(params->LineCount);
                LogStr(" color="); LogHex(params->Color); LogStr("\n");
            }
        }
        break;
    }

    case IOCTL_NVX_ACCEL_FILL_RECTS: {
        PNVX_ACCEL_FILL_RECTS_PARAMS params =
            (PNVX_ACCEL_FILL_RECTS_PARAMS)RequestPacket->InputBuffer;
        PNVX_DEVICE_EXTENSION engine = devExt->IsSecondaryDisplay ?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension : devExt;
        PVIDEO_MODE_INFORMATION mode;
        ULONG64 base, surfaceBytes;
        ULONG headerBytes = FIELD_OFFSET(NVX_ACCEL_FILL_RECTS_PARAMS, Rects);
        ULONG i;
        static ULONG s_fillRectsCount;

        if (!params || RequestPacket->InputBufferLength < headerBytes ||
            !params->Count || params->Count > NVX_ACCEL_FILL_RECTS_MAX ||
            RequestPacket->InputBufferLength !=
                headerBytes + params->Count * 4U * sizeof(LONG)) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        if (!engine || !engine->GspCopyVerified || engine->GspChannelFaulted ||
            devExt->CurrentModeIndex >= devExt->NumModes) {
            status = ERROR_NOT_SUPPORTED;
            break;
        }
        mode = &devExt->Modes[devExt->CurrentModeIndex];
        if (params->Pitch != mode->ScreenStride || params->Pitch == 0 ||
            mode->BitsPerPlane * mode->NumberOfPlanes != 32U) {
            status = ERROR_NOT_SUPPORTED;
            break;
        }
        base = engine->GspVramGpuVa +
            (devExt->IsSecondaryDisplay ? 0x2000000ULL : 0ULL);
        if(devExt->IsSecondaryDisplay && !engine->GspSecondaryVaMapped){status=ERROR_NOT_SUPPORTED;break;}
        surfaceBytes = (ULONG64)mode->ScreenStride * mode->VisScreenHeight;
        if (params->BaseGpuVa != base) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        /* Validate every rectangle before submitting any of them. */
        for (i = 0; i < params->Count; i++) {
            LONG l = params->Rects[i][0], t = params->Rects[i][1];
            LONG r = params->Rects[i][2], bt = params->Rects[i][3];
            if (l < 0 || t < 0 || r <= l || bt <= t ||
                (ULONG64)r * 4U > params->Pitch ||
                (ULONG)(bt - t) > 4096U ||
                (ULONG64)bt * params->Pitch > surfaceBytes) {
                status = ERROR_INVALID_PARAMETER;
                break;
            }
        }
        if (status != NO_ERROR)
            break;
        for (i = 0; i < params->Count; i++) {
            LONG l = params->Rects[i][0], t = params->Rects[i][1];
            LONG r = params->Rects[i][2], bt = params->Rects[i][3];
            if (!NvxGspSubmitFillRect(engine,
                    base + (ULONG64)t * params->Pitch + (ULONG64)l * 4U,
                    params->Color, (ULONG)(r - l) * 4U, params->Pitch,
                    (ULONG)(bt - t))) {
                status = ERROR_DEVICE_NOT_READY;
                break;
            }
        }
        if (status == NO_ERROR) {
            statusBlock->Information = RequestPacket->InputBufferLength;
            ++s_fillRectsCount;
            if (s_fillRectsCount == 1 || (s_fillRectsCount % 4096U) == 0) {
                LogStr("NVX [2D]: batched fill rects #"); LogHex(s_fillRectsCount);
                LogStr(" count="); LogHex(params->Count);
                LogStr(" color="); LogHex(params->Color); LogStr("\n");
            }
        }
        break;
    }

    case IOCTL_NVX_SCANOUT_GPU_VA: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        BOOLEAN openRmReady;
        if(!RequestPacket->OutputBuffer || RequestPacket->OutputBufferLength<sizeof(ULONG64)) {
            status=ERROR_INSUFFICIENT_BUFFER;break;
        }
        /* This capability selects the DDI's ACCEL_UPLOAD path as well as
         * CE fills/copies. OpenRM's NvxGspUpload backend is not implemented;
         * advertising a VA strands the GDI shadow on every repaint. Use
         * the existing SCANOUT_UPLOAD -> RM MapToCpu path until the complete
         * upload contract is available. GR and its presentation are separate. */
#if !NVX_GDI_CE_ACCEL
        if (engine && engine->OpenRmLifecycleState) {
            LogStr("NVX [GDI]: using RM scanout uploads; CE upload backend unavailable.\n");
            status=ERROR_NOT_SUPPORTED;
            break;
        }
#endif
        openRmReady = engine && engine->OpenRmLifecycleState &&
            engine->OpenRmGpuStateReady && engine->GspCeChannelHandle &&
            engine->GspCeGpfifoVirtual && engine->GspCeGpfifoGpuVa &&
            engine->GspCeUserdVirtual && engine->GspCeSubmitToken &&
            engine->GspCeCopyClassId;
        if(!engine || (engine->OpenRmLifecycleState ? !openRmReady :
           (!engine->GspCopyVerified || engine->GspChannelFaulted))) {
            LogStr("NVX [SCANOUT-VA]: rejected; engine=");LogHex(engine!=NULL);
            if(engine) {
                LogStr(" openrm=");LogHex(engine->OpenRmLifecycleState != NULL);
                LogStr(" rm_gpu_ready=");LogHex(engine->OpenRmGpuStateReady);
                LogStr(" ce_channel=");LogHex(engine->GspCeChannelHandle);
                LogStr(" initialized=");LogHex(engine->GspInitialized);
                LogStr(" boot_verified=");LogHex(engine->GspBootVerified);
                LogStr(" copy_verified=");LogHex(engine->GspCopyVerified);
                LogStr(" channel_faulted=");LogHex(engine->GspChannelFaulted);
                LogStr(" fwsec_frts=");LogHex(engine->FwsecFrtsReady);
                LogStr(" fb_layout=");LogHex(engine->GspFbLayoutValid);
                LogStr(" scanout_mapped=");LogHex(engine->GspScanoutMapped);
                LogStr(" gpu_va=");LogHex(engine->GspVramGpuVa);
            }
            LogStr(" secondary=");LogHex(devExt->IsSecondaryDisplay);LogStr("\n");
            status=ERROR_DEVICE_NOT_READY;break;
        }
        *(PULONG64)RequestPacket->OutputBuffer=engine->GspVramGpuVa+
            (devExt->IsSecondaryDisplay?0x2000000ULL:0ULL);
        if (openRmReady) {
            static volatile LONG openRmScanoutLogged;
            if (__sync_bool_compare_and_swap(&openRmScanoutLogged, 0, 1)) {
                LogStr("NVX [SCANOUT-VA]: OpenRM CE scanout VA=");
                LogHex(*(PULONG64)RequestPacket->OutputBuffer);
                LogStr(" head=");LogHex(devExt->IsSecondaryDisplay);
                LogStr("\n");
            }
        }
        statusBlock->Information=sizeof(ULONG64);status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_WDDM_SEGMENT: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_WDDM_SEGMENT *seg=(NVX_WDDM_SEGMENT *)RequestPacket->InputBuffer;
        NvU32 client=0,memory=0;NvU64 gpuVa=0,bar=0;PVOID cpu=NULL;
        if(!seg||RequestPacket->InputBufferLength<sizeof(*seg)||
           RequestPacket->OutputBufferLength<sizeof(*seg)) {
            status=ERROR_INSUFFICIENT_BUFFER;break;
        }
#if !defined(NVX_NT31) && !defined(NVX_OPENRM_OS_WIN98)
        if(engine&&nvx_openrm_alloc_segment(engine,seg->Bytes,&client,&memory,&gpuVa,&bar,&cpu)) {
            seg->CpuVa=(ULONG64)(ULONG_PTR)cpu;seg->GpuVa=gpuVa;seg->BarOffset=bar;
            seg->Client=client;seg->Memory=memory;
            statusBlock->Information=sizeof(*seg);status=NO_ERROR;
        } else {
            static volatile LONG segIoLog;
            status=ERROR_DEVICE_NOT_READY;
            if(__sync_fetch_and_add(&segIoLog,1)<6) {
                LogStr("NVX [OPENRM]: WDDM segment ioctl failed engine=");LogHex(engine!=NULL);
                LogStr(" bytes=");LogHex(seg->Bytes);LogStr("\n");
            }
        }
#else
        status=ERROR_NOT_SUPPORTED;
#endif
        break;
    }

    case IOCTL_NVX_WDDM_SEGCOPY: {
        /* WDDM Blt present inside the segment: the copy engine does it (a CPU copy reads video memory through BAR1). */
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        const NVX_WDDM_SEGCOPY *c=(const NVX_WDDM_SEGCOPY *)RequestPacket->InputBuffer;
        ULONG64 bytes=0,va=0,span,srcSpan;
        ULONG srcPitch;
        if(!c||RequestPacket->InputBufferLength<sizeof(*c)) {
            status=ERROR_INSUFFICIENT_BUFFER;break;
        }
#if !defined(NVX_NT31) && !defined(NVX_OPENRM_OS_WIN98)
        if(engine&&engine->GspCopyVerified&&!engine->GspChannelFaulted)
            va=nvx_openrm_segment_gpu_va(engine,&bytes);
        if(!va||!c->Lines||c->Lines>0x10000UL||!c->BytesPerLine||c->Pitch<c->BytesPerLine||
           (c->Reserved&&c->Reserved<c->BytesPerLine)) {
            status=ERROR_NOT_SUPPORTED;break;
        }
        srcPitch=c->Reserved?c->Reserved:c->Pitch; /* source pitch; 0 = same as destination */
        span=(ULONG64)(c->Lines-1)*c->Pitch+c->BytesPerLine;
        srcSpan=(ULONG64)(c->Lines-1)*srcPitch+c->BytesPerLine;
        if(span>bytes||srcSpan>bytes||c->SrcOffset>bytes-srcSpan||c->DstOffset>bytes-span) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        status=NvxGspSubmitCopy2D(engine,va+c->DstOffset,va+c->SrcOffset,srcPitch,c->Pitch,
            c->BytesPerLine,c->Lines) ? NO_ERROR : ERROR_DEVICE_NOT_READY;
#else
        (void)engine;(void)bytes;(void)va;(void)span;(void)srcSpan;(void)srcPitch;
        status=ERROR_NOT_SUPPORTED;
#endif
        break;
    }

    case IOCTL_NVX_WDDM_FLIP: {
        /* WDDM: scan the primary out in place from the memory segment (SetVidPnSourceAddress). */
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        if(!RequestPacket->InputBuffer ||
           RequestPacket->InputBufferLength<sizeof(NVX_WDDM_FLIP)) {
            status=ERROR_INSUFFICIENT_BUFFER;break;
        }
#if !defined(NVX_NT31) && !defined(NVX_OPENRM_OS_WIN98)
        status=(engine && nvx_nvkms_flip_offset(engine,
            (const NVX_WDDM_FLIP *)RequestPacket->InputBuffer)) ?
            NO_ERROR : ERROR_DEVICE_NOT_READY;
#else
        status=ERROR_NOT_SUPPORTED;
#endif
        break;
    }

    case IOCTL_NVX_SCANOUT_READBACK: {
        NVX_SCANOUT_READBACK *check=
            (NVX_SCANOUT_READBACK *)RequestPacket->InputBuffer;
        ULONG64 surfaceBytes;
        ULONG i, hash=2166136261UL, actualHash;
        ULONG rmHash=0;
        BOOLEAN rmHashValid=FALSE;
        volatile const UCHAR *scanout;

        if(!check || RequestPacket->InputBufferLength<sizeof(*check) ||
           !RequestPacket->OutputBuffer ||
           RequestPacket->OutputBufferLength<sizeof(*check)) {
            status=ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        if(!devExt->FramebufferVirtual ||
           devExt->CurrentModeIndex>=devExt->NumModes ||
           !check->Bytes || check->Bytes>4096U || check->Reserved) {
            static volatile LONG rejectedLogged;
            if(__sync_bool_compare_and_swap(&rejectedLogged,0,1)) {
                LogStr("NVX [SCANOUT-READBACK]: rejected framebuffer=");
                LogHex((ULONG)(ULONG_PTR)devExt->FramebufferVirtual);
                LogStr(" mode-index=");LogHex(devExt->CurrentModeIndex);
                LogStr(" modes=");LogHex(devExt->NumModes);
                LogStr(" bar1=");LogHex(devExt->PhysicalBar1.LowPart);
                LogStr(" bytes=");LogHex(check->Bytes);
                LogStr(" reserved=");LogHex(check->Reserved);LogStr("\n");
            }
            status=ERROR_INVALID_PARAMETER;
            break;
        }
        surfaceBytes=(ULONG64)devExt->Modes[devExt->CurrentModeIndex].ScreenStride*
                     devExt->Modes[devExt->CurrentModeIndex].VisScreenHeight;
        if(check->Offset>surfaceBytes ||
           (ULONG64)check->Bytes>surfaceBytes-check->Offset) {
            status=ERROR_INVALID_PARAMETER;
            break;
        }
        scanout=(volatile const UCHAR *)devExt->FramebufferVirtual+
                (SIZE_T)check->Offset;
        for(i=0;i<check->Bytes;i++) {
            hash^=scanout[i];
            hash*=16777619UL;
        }
        rmHashValid=nvx_openrm_hash_scanout(devExt,
            devExt->IsSecondaryDisplay?1U:0U,check->Offset,check->Bytes,
            &rmHash);
        /* Verify the allocation NVKMS actually scans out. BAR1 can be a
         * stale/non-writing alias even while RM's CPU map is authoritative. */
        actualHash=rmHashValid?rmHash:hash;
        *(NVX_SCANOUT_READBACK *)RequestPacket->OutputBuffer=*check;
        ((NVX_SCANOUT_READBACK *)RequestPacket->OutputBuffer)->ActualHash=actualHash;
        statusBlock->Information=sizeof(*check);
        if(actualHash!=check->ExpectedHash) {
            LogStr("NVX [SCANOUT-READBACK]: mismatch offset=");
            LogHex(check->Offset);LogStr(" bytes=");LogHex(check->Bytes);
            LogStr(" ddi=");LogHex(check->ExpectedHash);
            LogStr(" bar1=");LogHex(hash);
            LogStr(" rm-map-ok=");LogHex(rmHashValid);
            if(rmHashValid) {
                LogStr(" rm-map=");LogHex(rmHash);
            }
            LogStr("\n");
        } else {
            LogStr("NVX [SCANOUT-READBACK]: GDI/RM mapping match offset=");
            LogHex(check->Offset);LogStr(" bytes=");LogHex(check->Bytes);
            LogStr(" surface-hash=");LogHex(actualHash);
            LogStr(" bar1=");LogHex(hash);LogStr("\n");
        }
        /* Return the sampled value even on a mismatch. The diagnostic caller
         * compares hashes; treating a mismatch as an IOCTL failure hides the
         * actual scanout bytes and the reason for failure. */
        status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_SCANOUT_UPLOAD_SPANS: {
        NVX_SCANOUT_UPLOAD_SPANS *spans =
            (NVX_SCANOUT_UPLOAD_SPANS *)RequestPacket->InputBuffer;
        ULONG headerBytes = FIELD_OFFSET(NVX_SCANOUT_UPLOAD_SPANS, Data);
        ULONG64 surfaceBytes, total = 0;
        ULONG i, cursor = 0;
        PNVX_DEVICE_EXTENSION rmOwner;

        if (!spans || RequestPacket->InputBufferLength < headerBytes ||
            !devExt->FramebufferVirtual ||
            devExt->CurrentModeIndex >= devExt->NumModes) {
            status = ERROR_DEVICE_NOT_READY;
            break;
        }
        if (!spans->Count || spans->Count > NVX_SCANOUT_UPLOAD_SPANS_MAX ||
            !spans->DataBytes || spans->DataBytes > NVX_SCANOUT_UPLOAD_MAX_BYTES ||
            RequestPacket->InputBufferLength != headerBytes + spans->DataBytes) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        surfaceBytes = (ULONG64)devExt->Modes[devExt->CurrentModeIndex].ScreenStride *
                       devExt->Modes[devExt->CurrentModeIndex].VisScreenHeight;
        /* Validate everything before writing anything. */
        for (i = 0; i < spans->Count; i++) {
            ULONG off = spans->Span[i].Offset, len = spans->Span[i].Bytes;
            if (!len || (ULONG64)off + len > surfaceBytes) {
                status = ERROR_INVALID_PARAMETER;
                break;
            }
            total += len;
        }
        if (status != NO_ERROR)
            break;
        if (total != spans->DataBytes) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        rmOwner = (devExt->IsSecondaryDisplay && devExt->PrimaryDeviceExtension) ?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension : devExt;
        for (i = 0; i < spans->Count; i++) {
            if (!nvx_openrm_copy_scanout(rmOwner, devExt->IsSecondaryDisplay ? 1U : 0U,
                    spans->Span[i].Offset, spans->Data + cursor,
                    spans->Span[i].Bytes)) {
                LogStr("NVX [SCANOUT-UPLOAD-SPANS]: RM CPU map write failed span=");
                LogHex(i);LogStr("\n");
                status = ERROR_DEVICE_NOT_READY;
                break;
            }
            cursor += spans->Span[i].Bytes;
        }
        if (status == NO_ERROR) {
            static ULONG s_spansCount;
            statusBlock->Information = RequestPacket->InputBufferLength;
            if (s_spansCount++ == 0) {
                LogStr("NVX [SCANOUT-UPLOAD-SPANS]: first request spans=");
                LogHex(spans->Count);LogStr(" bytes=");LogHex(spans->DataBytes);
                LogStr("\n");
            }
        }
        break;
    }

    case IOCTL_NVX_SCANOUT_UPLOAD: {
        NVX_SCANOUT_UPLOAD *upload=
            (NVX_SCANOUT_UPLOAD *)RequestPacket->InputBuffer;
        ULONG headerBytes=FIELD_OFFSET(NVX_SCANOUT_UPLOAD,Data);
        ULONG64 surfaceBytes;
        static ULONG s_scanoutUploadCount;
        static ULONG s_scanoutNonzeroUploadLogged;
        ULONG requestHash=2166136261UL, mappedHash=2166136261UL;
        ULONG rmMappedHash=0;
        BOOLEAN rmMappedHashValid=FALSE;
        BOOLEAN rmCopyOk=FALSE;
        BOOLEAN uploadNonzero=FALSE;
        ULONG hashIndex;
        if(!upload || RequestPacket->InputBufferLength<headerBytes ||
           !devExt->FramebufferVirtual ||
           devExt->CurrentModeIndex>=devExt->NumModes) {
            status=ERROR_DEVICE_NOT_READY;
            break;
        }
        if(upload->Reserved || !upload->Bytes ||
           upload->Bytes>NVX_SCANOUT_UPLOAD_MAX_BYTES ||
           RequestPacket->InputBufferLength!=headerBytes+upload->Bytes) {
            status=ERROR_INVALID_PARAMETER;
            break;
        }
        surfaceBytes=(ULONG64)devExt->Modes[devExt->CurrentModeIndex].ScreenStride*
                     devExt->Modes[devExt->CurrentModeIndex].VisScreenHeight;
        if(upload->Offset>surfaceBytes ||
           (ULONG64)upload->Bytes>surfaceBytes-upload->Offset) {
            status=ERROR_INVALID_PARAMETER;
            break;
        }
        {
            PNVX_DEVICE_EXTENSION rmOwner =
                (devExt->IsSecondaryDisplay && devExt->PrimaryDeviceExtension) ?
                (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension : devExt;
            rmCopyOk=nvx_openrm_copy_scanout(rmOwner,
                devExt->IsSecondaryDisplay?1U:0U,upload->Offset,
                upload->Data,upload->Bytes);
        }
        if(!rmCopyOk) {
            LogStr("NVX [SCANOUT-UPLOAD]: OpenRM CPU map write failed offset=");
            LogHex(upload->Offset);LogStr(" bytes=");LogHex(upload->Bytes);
            LogStr("\n");
            status=ERROR_DEVICE_NOT_READY;
            break;
        }
        __sync_synchronize();
        /* Compare the exact METHOD_BUFFERED payload with the BAR1 aperture
         * after the write. This checks the XP mapping contract independently
         * of the DDI's GDI shadow and the hardware's scanout result. */
        if(!s_scanoutUploadCount || !s_scanoutNonzeroUploadLogged) {
            for(hashIndex=0;hashIndex<upload->Bytes;hashIndex++) {
                if(upload->Data[hashIndex]) uploadNonzero=TRUE;
                requestHash^=upload->Data[hashIndex];
                requestHash*=16777619UL;
                mappedHash^=((volatile const UCHAR *)devExt->FramebufferVirtual)
                    [(SIZE_T)upload->Offset+hashIndex];
                mappedHash*=16777619UL;
            }
        }
        statusBlock->Information=upload->Bytes;
        status=NO_ERROR;
        if(__sync_fetch_and_add(&s_scanoutUploadCount,1)==0) {
            ULONG slot=devExt->IsSecondaryDisplay?1U:0U;
            rmMappedHashValid=nvx_openrm_hash_scanout(devExt,slot,
                upload->Offset,upload->Bytes,&rmMappedHash);
            LogStr("NVX [SCANOUT-UPLOAD]: first RM surface copy offset=");
            LogHex(upload->Offset);LogStr(" bytes=");LogHex(upload->Bytes);
            LogStr(" stride=");
            LogHex(devExt->Modes[devExt->CurrentModeIndex].ScreenStride);
            LogStr(" request-hash=");LogHex(requestHash);
            LogStr(" mapped-hash=");LogHex(mappedHash);
            LogStr(" rm-map-ok=");LogHex(rmMappedHashValid);
            if(rmMappedHashValid) {
                LogStr(" rm-map-hash=");LogHex(rmMappedHash);
            }
            LogStr("\n");
        } else if(requestHash!=mappedHash &&
                  __sync_val_compare_and_swap(&s_scanoutUploadCount,1,1)==1) {
            LogStr("NVX [SCANOUT-UPLOAD]: first BAR1 read-after-write mismatch offset=");
            LogHex(upload->Offset);LogStr(" bytes=");LogHex(upload->Bytes);
            LogStr(" request-hash=");LogHex(requestHash);
            LogStr(" mapped-hash=");LogHex(mappedHash);LogStr("\n");
        }
        if(uploadNonzero &&
           __sync_bool_compare_and_swap(&s_scanoutNonzeroUploadLogged,0,1)) {
            ULONG slot=devExt->IsSecondaryDisplay?1U:0U;
            rmMappedHashValid=nvx_openrm_hash_scanout(devExt,slot,
                upload->Offset,upload->Bytes,&rmMappedHash);
            LogStr("NVX [SCANOUT-UPLOAD]: first nonzero payload offset=");
            LogHex(upload->Offset);LogStr(" bytes=");LogHex(upload->Bytes);
            LogStr(" request-hash=");LogHex(requestHash);
            LogStr(" bar1-hash=");LogHex(mappedHash);
            LogStr(" rm-map-ok=");LogHex(rmMappedHashValid);
            if(rmMappedHashValid) {
                LogStr(" rm-map-hash=");LogHex(rmMappedHash);
            }
            LogStr("\n");
        }
        break;
    }

    case IOCTL_NVX_DIAGNOSTIC_TRACE: {
        const ULONG *trace=(const ULONG *)RequestPacket->InputBuffer;
        if(!trace || RequestPacket->InputBufferLength<4*sizeof(ULONG)) {
            status=ERROR_INVALID_PARAMETER;
            break;
        }
        {
            static volatile LONG gdiTraceCount;
            if (__sync_fetch_and_add(&gdiTraceCount, 1) < 4) {
                LogStr("NVX [GDI-TRACE]: stage=");LogHex(trace[0]);
                LogStr(" v0=");LogHex(trace[1]);
                LogStr(" v1=");LogHex(trace[2]);
                LogStr(" v2=");LogHex(trace[3]);LogStr("\n");
            }
        }
        status=NO_ERROR;
        break;
    }
    case 0x00230880UL: {
        typedef struct { ULONG Width; ULONG Height; ULONG Visible; ULONG Reserved; ULONG Pixels[64 * 64]; } NVX_CURSOR_IMAGE_IOCTL;
        const NVX_CURSOR_IMAGE_IOCTL *in = (const NVX_CURSOR_IMAGE_IOCTL *)RequestPacket->InputBuffer;
        if (!in || RequestPacket->InputBufferLength < 16U) {
            LogStr("NVX [CURSOR-DDI]: image rejected reason=header\n");
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        if (((in->Width == 0U) != (in->Height == 0U)) ||
            in->Width > 64U || in->Height > 64U ||
            (in->Width != 0U && in->Width >
                (RequestPacket->InputBufferLength - 16U) / (in->Height * 4U))) {
            LogStr("NVX [CURSOR-DDI]: image rejected reason=dimensions width=");
            LogHex(in->Width);LogStr(" height=");LogHex(in->Height);
            LogStr(" length=");LogHex(RequestPacket->InputBufferLength);
            LogStr(" visible=");LogHex(in->Visible);LogStr("\n");
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        {
            static volatile LONG cursorRouteLogCount;
            PNVX_DEVICE_EXTENSION engine = devExt->IsSecondaryDisplay ?
                (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension : devExt;
            ULONG displayIndex = devExt->IsSecondaryDisplay ? 1U : 0U;
            ULONG head = devExt->IsSecondaryDisplay ? 1U : 0U;
            if (__sync_fetch_and_add(&cursorRouteLogCount, 1) < 32) {
                LogStr("NVX [CURSOR-ROUTE]: image secondary=");
                LogHex(devExt->IsSecondaryDisplay);
                LogStr(" display=");LogHex(displayIndex);
                LogStr(" head=");LogHex(head);
                LogStr(" width=");LogHex(in->Width);
                LogStr(" height=");LogHex(in->Height);
                LogStr(" visible=");LogHex(in->Visible);LogStr("\n");
            }
            if (engine && !engine->NvkmsDeviceAllocated)
                /* Win98 native path: no NVKMS, program the EVO cursor. */
                status = nvx_openrm_evo_cursor_image(engine, head, in->Pixels,
                    in->Width, in->Height, (BOOLEAN)(in->Visible != 0)) ?
                    NO_ERROR : ERROR_GEN_FAILURE;
            else
            status = nvx_nvkms_set_cursor_image(engine, in->Pixels,
                in->Width, in->Height, (BOOLEAN)(in->Visible != 0),
                displayIndex, head) ? NO_ERROR : ERROR_GEN_FAILURE;
        }
        if (status != NO_ERROR)
            LogStr("NVX [CURSOR-DDI]: image rejected reason=nvkms\n");
        break;
    }
    case 0x00230884UL: {
        const LONG *pos = (const LONG *)RequestPacket->InputBuffer;
        if (!pos || RequestPacket->InputBufferLength < 2U * sizeof(LONG)) {
            LogStr("NVX [CURSOR-DDI]: move rejected reason=buffer\n");
            status = ERROR_INVALID_PARAMETER;
            break;
        }
        {
            static volatile LONG cursorRouteLogCount;
            PNVX_DEVICE_EXTENSION engine = devExt->IsSecondaryDisplay ?
                (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension : devExt;
            ULONG displayIndex = devExt->IsSecondaryDisplay ? 1U : 0U;
            ULONG head = devExt->IsSecondaryDisplay ? 1U : 0U;
            if (__sync_fetch_and_add(&cursorRouteLogCount, 1) < 32) {
                LogStr("NVX [CURSOR-ROUTE]: move secondary=");
                LogHex(devExt->IsSecondaryDisplay);
                LogStr(" display=");LogHex(displayIndex);
                LogStr(" head=");LogHex(head);
                LogStr(" x=");LogHex(pos[0]);
                LogStr(" y=");LogHex(pos[1]);LogStr("\n");
            }
            if (engine && !engine->NvkmsDeviceAllocated)
                status = nvx_openrm_evo_cursor_move(engine, head, pos[0],
                    pos[1]) ? NO_ERROR : ERROR_GEN_FAILURE;
            else
            status = nvx_nvkms_move_cursor(engine, pos[0], pos[1],
                displayIndex, head) ? NO_ERROR : ERROR_GEN_FAILURE;
        }
        if (status != NO_ERROR)
            LogStr("NVX [CURSOR-DDI]: move rejected reason=nvkms\n");
        break;
    }

    case IOCTL_NVX_DIAGNOSTIC_STATE: {
        PNVX_DIAGNOSTIC_STATE state=(PNVX_DIAGNOSTIC_STATE)RequestPacket->OutputBuffer;
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        if(!state || RequestPacket->OutputBufferLength<sizeof(*state)) {
            status=ERROR_INSUFFICIENT_BUFFER;
            break;
        }
        VideoPortZeroMemory(state,sizeof(*state));
        if(devExt->IsSecondaryDisplay) state->Flags|=0x00000001UL;
        if(engine) {
            state->Flags|=0x00000002UL;
            if(engine->GspInitialized) state->Flags|=0x00000004UL;
            if(engine->GspBootVerified) state->Flags|=0x00000008UL;
            if(engine->GspCopyVerified) state->Flags|=0x00000010UL;
            if(engine->GspChannelFaulted) state->Flags|=0x00000020UL;
            if(engine->FwsecFrtsReady) state->Flags|=0x00000040UL;
            if(engine->GspFbLayoutValid) state->Flags|=0x00000080UL;
            if(engine->GspScanoutMapped) state->Flags|=0x00000100UL;
            state->MonitorCount=engine->MonitorCount;
            state->GspVramGpuVa=engine->GspVramGpuVa;
        }
        state->NumModes=devExt->NumModes;
        state->CurrentModeIndex=devExt->CurrentModeIndex;
        statusBlock->Information=sizeof(*state);
        status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_3D_QUERY_CAPS: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_QUERY_CAPS *caps=(NVX_3D_QUERY_CAPS *)RequestPacket->OutputBuffer;
        if(!__sync_lock_test_and_set(&g_Nvx3dProcessContextLogged,1)) {
            LogStr("NVX [3D-CLIENT-CONTEXT]: HwStartIO process id=");
            LogHex((ULONG64)(ULONG_PTR)PsGetCurrentProcessId());
            LogStr("\n");
        }
        if(!caps||RequestPacket->OutputBufferLength<sizeof(*caps)) {
            status=ERROR_INSUFFICIENT_BUFFER;break;
        }
        if(engine&&engine->OpenRmLifecycleState) {
            /* OpenRM owns this adapter. Do not leak readiness from the
             * dormant legacy GSP path into the user-mode backend choice. */
            Nvx3dBuildOpenRmCaps(caps);
            if (!engine->OpenRmGpuStateReady) {
                /* Keep backend selection explicit, but do not claim buffer
                 * allocation or submission support after diagnostic/normal
                 * GPU-state unload. */
                caps->Features = NVX_3D_FEATURE_OPENRM_CLIENT;
            }
            /* The user-mode OpenRM winsys still needs the PCI/GPU identity
               reported by the miniport to validate and classify this device.
               Graphics class and memory topology are queried through RMAPI. */
            caps->DeviceId=engine->DeviceId;
            caps->Chipset=engine->Chipset;
            caps->PciLocation=Nvx3dPackPciLocation(engine->PciBusNumber,
                                                   engine->PciSlot);
        } else {
            Nvx3dBuildCaps(caps,engine?engine->GspGraphicsClassId:0,
                engine&&engine->GspGraphicsChannelReady,
                engine&&engine->GspGraphicsCommandVerified,
                engine&&engine->GspGraphicsChannelFaulted,
                engine&&engine->GspMmuFaultQueued,
                engine&&engine->GspGraphicsDataWriteVerified,
                engine&&engine->GspGraphicsPixelClearVerified,
                /* GART-backed first allocations do not depend on an FB heap.
                   USER_ALLOC must be advertised before the winsys can issue its
                   first allocation, so gate it on the initialized GART instead
                   of the previous-allocation/VRAM-heap state. */
                engine&&engine->GspGartReady,
                engine&&engine->GspGraphicsChannelReady&&
                    engine->GspGraphicsCommandVerified&&
                    engine->GspGraphicsPixelClearVerified);
        }
        if(engine&&engine->OpenRmLifecycleState) {
            caps->GraphicsClass=engine->GspGraphicsClassId;
            if(engine->GspGraphicsChannelReady)
                caps->Features|=NVX_3D_FEATURE_GR_CHANNEL;
            if(engine->GspGraphicsUserAllocReady&&engine->GspGartReady)
                caps->Features|=NVX_3D_FEATURE_USER_ALLOC|NVX_3D_FEATURE_UPLOAD|
                                NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT;
#ifdef NVX_OPENRM_OS_WIN98
            /* No ring-3 buffer mappings on Win98: Mesa's shadow path needs
               DOWNLOAD (served by the RM-mapped copy in the IOCTL handler). */
            if(engine->GspGraphicsUserAllocReady&&engine->GspGartReady)
                caps->Features|=NVX_3D_FEATURE_DOWNLOAD;
#endif
        }
        if(engine&&
           engine->GspGraphicsM2mfObjectHandle)
            caps->Features|=NVX_3D_FEATURE_NVC0_M2MF_OBJECT;
        if(engine&&
           engine->GspGraphicsCopyObjectHandle)
            caps->Features|=NVX_3D_FEATURE_NVC0_COPY_OBJECT;
        if(engine&&
           engine->GspGraphics2dObjectHandle)
            caps->Features|=NVX_3D_FEATURE_NVC0_2D_OBJECT;
        if(engine&&engine->GspCopyVerified)
            caps->Features|=NVX_3D_FEATURE_UPLOAD_SPANS|NVX_3D_FEATURE_PRESENT_BATCH;
#if !defined(NVX_WIN98) && !defined(NVX_OPENRM_OS_WIN98)
        /* The Win98 VxD currently has no per-process GART mapping. Never
           advertise direct map until NvxMdlMapUser can provide one. */
        if(engine&&engine->GspCopyVerified)
            caps->Features|=NVX_3D_FEATURE_DIRECT_MAP;
#else
        /* Nvx3dInitCaps defaults DIRECT_MAP on; Win98 cannot map buffers
           into ring 3, so withdraw it and let the ICD use its shadow path. */
        caps->Features&=~NVX_3D_FEATURE_DIRECT_MAP;
#endif
        if(engine&&
           engine->GspGraphicsUserAllocReady&&
           engine->GspGraphicsChannelReady&&
           engine->GspGraphicsCommandVerified&&
           engine->GspGraphicsObjectClassEngineId&&
           engine->GspGraphicsComputeClassEngineId&&
           engine->GspGraphicsM2mfClassEngineId&&
           engine->GspGraphicsCopyClassEngineId&&
           engine->GspGraphics2dClassEngineId&&engine->GspGartReady)
            caps->Features|=NVX_3D_FEATURE_NVC0_BATCH_SUBMIT;
        if(engine) {
            caps->DeviceId=engine->DeviceId;
            caps->Chipset=engine->Chipset;
            caps->PciLocation=Nvx3dPackPciLocation(engine->PciBusNumber,
                                                   engine->PciSlot);
            caps->VramApertureBytes=engine->GspVramMapBytes;
            if(engine->GspFbLayoutValid &&
               engine->GspFbFreeLimit>=engine->GspFbFreeBase) {
                ULONG64 end=engine->GspFbFreeLimit+1;
                if(end>engine->GspVramMapBytes) end=engine->GspVramMapBytes;
                caps->VramApertureBytes=end>engine->GspFbFreeBase?
                    end-engine->GspFbFreeBase:0;
            }
            /* Report the card's real video memory (RM FB info), not the BAR1
             * window: a 256 MB BAR1 maps only part of VRAM, as on Linux. */
            {
                unsigned long long fb[4];
                if(nvx_nvkms_query_fb(fb)) {
                    ULONG64 kib=fb[2]?fb[2]:fb[1];
                    if(kib>=65536ULL&&kib*1024ULL>caps->VramApertureBytes)
                        caps->VramApertureBytes=kib*1024ULL;
                }
            }
            caps->GartBytes=engine->GspGartReady?NVX_GART_TOTAL_BYTES:0;
        }
        if(engine&&!(caps->Features&NVX_3D_FEATURE_GR_CHANNEL)) {
            LogStr("NVX [3D-CAPS]: channel_ready=");
            LogHex(engine->GspGraphicsChannelReady);
            LogStr(" command_verified=");LogHex(engine->GspGraphicsCommandVerified);
            LogStr(" channel_faulted=");LogHex(engine->GspGraphicsChannelFaulted);
            LogStr(" mmu_faulted=");LogHex(engine->GspMmuFaultQueued);
            LogStr(" copy_verified=");LogHex(engine->GspCopyVerified);
            LogStr(" clear_verified=");LogHex(engine->GspGraphicsPixelClearVerified);
            LogStr("\n");
        }
        if(engine&&!engine->OpenRmLifecycleState&&
           engine->GspGraphicsTriangleVerified)
            caps->Features|=NVX_3D_FEATURE_TEST_TRIANGLE;
        if(engine&&!engine->OpenRmLifecycleState&&
           engine->GspGraphicsClientTriangleVerified)
            caps->Features|=NVX_3D_FEATURE_CLIENT_TRIANGLE;
        if(!__sync_lock_test_and_set(&g_Nvx3dCapsLogged,1)) {
            LogStr("NVX [3D-CAPS]: features=");LogHex(caps->Features);
            LogStr(" grReady=");LogHex(engine?engine->GspGraphicsChannelReady:0);
            LogStr(" commandVerified=");LogHex(engine?engine->GspGraphicsCommandVerified:0);
            LogStr(" gartReady=");LogHex(engine?engine->GspGartReady:0);
            LogStr(" userAllocState=");LogHex(engine?engine->GspGraphicsUserAllocReady:0);
            LogStr("\n");
        }
        {
            static LONG capsDump;
            if(capsDump++<2) {
                LogStr("NVX [3D-CAPS]: size=");LogHex(caps->Size);
                LogStr(" version=");LogHex(caps->Version);
                LogStr(" sizeof=");LogHex(sizeof(*caps));
                LogStr(" out=");LogHex(RequestPacket->OutputBufferLength);
                LogStr(" dev=");LogHex(caps->DeviceId);
                LogStr(" chip=");LogHex(caps->Chipset);
                LogStr(" vram=");LogHex(caps->VramApertureBytes);
                LogStr(" gart=");LogHex(caps->GartBytes);
                LogStr("\n");
            }
        }
        RequestPacket->StatusBlock->Information=sizeof(*caps);
        status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_3D_ALLOC_BUFFER: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_ALLOC_BUFFER request;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!Nvx3dValidateAlloc(&request)) {status=ERROR_INVALID_PARAMETER;break;}
        if(!Nvx3dAllocateBuffer(engine,&request)) {
            status=engine&&engine->GspCopyVerified?ERROR_NOT_ENOUGH_MEMORY:
                                                    ERROR_NOT_SUPPORTED;
            LogStr("NVX [3D-ALLOC]: failed usage=");LogHex(request.Usage);
            LogStr(" bytes=");LogHex(request.Bytes);
            LogStr(" alignment=");LogHex(request.Alignment);
            LogStr(" tile_mode=");LogHex(request.TileMode);
            LogStr(" memory_kind=");LogHex(request.MemoryKind);
            LogStr(" width=");LogHex(request.Width);
            LogStr(" height=");LogHex(request.Height);
            LogStr(" pitch=");LogHex(request.PitchBytes);
            LogStr(" client=");LogHex(request.ClientToken);
            LogStr(" copy_verified=");LogHex(engine&&engine->GspCopyVerified);
            LogStr(" channel_faulted=");LogHex(engine&&engine->GspChannelFaulted);
            LogStr("\n");
            NVX_BUFCENSUS_FAIL(engine);
            break;
        }
        NVX_BUFSTAT_ALLOC(request.Usage,request.Bytes);
        NVX_BUFCENSUS(engine,"alloc");
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
        statusBlock->Information=sizeof(request);status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_3D_FREE_BUFFER: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_FREE_BUFFER request;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!Nvx3dValidateFree(&request)) {status=ERROR_INVALID_PARAMETER;break;}
        if(Nvx3dFreeBuffer(engine,request.BufferId,request.ClientToken)) {NVX_BUFSTAT_FREE(1);status=NO_ERROR;}
        else {NVX_BUFSTAT_FREE(0);
            LogStr("NVX [3D-FREE]: failed buffer id=");LogHex(request.BufferId);
            LogStr("\n");status=ERROR_NOT_FOUND;
        }
        break;
    }

    case IOCTL_NVX_3D_MAP_BUFFER: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_MAP_BUFFER request;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        NVX_3D_USER_BUFFER_ENTRY saved;
        PVOID userVa=NULL;
        ULONG inIoSpace=0, length=0;
        NVX_OPENRM_CLIENT_HANDLES rmClient;
        BOOLEAN rmApiMapped=FALSE;
        PVOID userMapMdl=NULL;

        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!Nvx3dValidateMap(&request)||!engine) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(!Nvx3dLockBuffers()) {status=ERROR_DEVICE_NOT_READY;break;}
        entry=Nvx3dFindBuffer(engine,request.BufferId);
        if(!entry||entry->Busy||entry->ClientToken!=request.ClientToken) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        if(entry->UserVirtual) {
            request.UserVirtualAddress=(uint64_t)(ULONG_PTR)entry->UserVirtual;
            Nvx3dUnlockBuffers();
            VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
            statusBlock->Information=sizeof(request);status=NO_ERROR;
            break;
        }
        saved=*entry;
        Nvx3dUnlockBuffers();

        if(saved.RmApiOwned) {
            if(!Nvx3dLockBuffers()) {
                status=ERROR_DEVICE_NOT_READY;break;
            }
            if(!Nvx3dGetOpenRmClientLocked(engine,request.ClientToken,&rmClient)) {
                Nvx3dUnlockBuffers();
                status=ERROR_DEVICE_NOT_READY;break;
            }
            Nvx3dUnlockBuffers();
            rmApiMapped=Nvx3dOpenRmMapUserMemory(rmClient.Client,
                rmClient.Subdevice,saved.RmMemoryHandle,saved.Bytes,&userVa);
#if !defined(NVX_OPENRM_OS_WIN98)
            if(!userVa&&(saved.Usage&NVX_3D_USAGE_GART_BUFFER)&&saved.SystemVirtual) {
                /* A user-privilege RM client cannot request MEM_SPACE_USER.
                   Map the miniport's own kernel CPU mapping of this system
                   memory into the calling process instead. */
                userVa=NvxMdlMapKernelRangeUser(saved.SystemVirtual,saved.Bytes,&userMapMdl);
                {
                    static ULONG mdlMapLogs;
                    if(++mdlMapLogs<=24U) {
                        LogStr("NVX [3D-MDL-MAP]: id=");LogHex(saved.Id);
                        LogStr(" bytes=");LogHex(saved.Bytes);
                        LogStr(" userVa=");LogHex((ULONG64)(ULONG_PTR)userVa);
                        LogStr(" client=");LogHex(saved.ClientToken);LogStr("\n");
                    }
                }
            }
#endif
        } else
        if((saved.Usage&NVX_3D_USAGE_GART_BUFFER)&&saved.SystemVirtual) {
            if(saved.SystemMdl) {
                userVa=NvxMdlMapUser(saved.SystemMdl);
            } else if(saved.SystemPhysical.QuadPart) {
                length=saved.Bytes;
                if(VideoPortMapMemory(devExt,saved.SystemPhysical,&length,&inIoSpace,&userVa)!=NO_ERROR)
                    userVa=NULL;
            }
        }
        if(!userVa) {
#ifndef NVX_OPENRM_OS_WIN98
            {
                static ULONG mapFailLog=0;
                if(mapFailLog++<32U) {
                    LogStr("NVX [3D-MAP-FAIL]: id=");LogHex(request.BufferId);
                    LogStr(" usage=");LogHex(saved.Usage);LogStr(" rmOwned=");
                    LogHex(saved.RmApiOwned?1U:0U);LogStr(" bytes=");LogHex(saved.Bytes);
                    LogStr(" rmHandle=");LogHex(saved.RmMemoryHandle);LogStr("\n");
                }
            }
#endif
#ifdef NVX_OPENRM_OS_WIN98
            LogStr("NVX [3D-MAP-FAIL]: id=");LogHex(request.BufferId);
            LogStr(" usage=");LogHex(saved.Usage);LogStr(" rmOwned=");
            LogHex(saved.RmApiOwned?1U:0U);LogStr(" bytes=");LogHex(saved.Bytes);
            LogStr(" rmHandle=");LogHex(saved.RmMemoryHandle);LogStr("\n");
#endif
            status=ERROR_NOT_ENOUGH_MEMORY;break;
        }
        if(!Nvx3dLockBuffers()) {
            if(userMapMdl)
                Nvx3dReleaseUserMapMdl(userMapMdl,userVa);
            else
            if(saved.RmApiOwned && rmApiMapped)
                (void)Nvx3dOpenRmUnmapUserMemory(rmClient.Client,
                    rmClient.Subdevice,saved.RmMemoryHandle,userVa);
            else
            if(saved.SystemMdl) NvxMdlUnmapUser(saved.SystemMdl,userVa);
            else VideoPortUnmapMemory(devExt,userVa,0);
            status=ERROR_DEVICE_NOT_READY;break;
        }
        entry=Nvx3dFindBuffer(engine,request.BufferId);
        if(!entry||entry->Busy||entry->ClientToken!=request.ClientToken||
           entry->SystemVirtual!=saved.SystemVirtual) {
            Nvx3dUnlockBuffers();
            if(userMapMdl)
                Nvx3dReleaseUserMapMdl(userMapMdl,userVa);
            else
            if(saved.RmApiOwned && rmApiMapped)
                (void)Nvx3dOpenRmUnmapUserMemory(rmClient.Client,
                    rmClient.Subdevice,saved.RmMemoryHandle,userVa);
            else
            if(saved.SystemMdl) NvxMdlUnmapUser(saved.SystemMdl,userVa);
            else VideoPortUnmapMemory(devExt,userVa,0);
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(entry->UserVirtual) {
            /* Already mapped concurrently */
            if(userMapMdl)
                Nvx3dReleaseUserMapMdl(userMapMdl,userVa);
            else
            if(saved.RmApiOwned && rmApiMapped)
                (void)Nvx3dOpenRmUnmapUserMemory(rmClient.Client,
                    rmClient.Subdevice,saved.RmMemoryHandle,userVa);
            else
            if(saved.SystemMdl) NvxMdlUnmapUser(saved.SystemMdl,userVa);
            else VideoPortUnmapMemory(devExt,userVa,0);
            userVa=entry->UserVirtual;
        } else {
            entry->UserVirtual=userVa;
            entry->UserMapMdl=userMapMdl;
        }
        request.UserVirtualAddress=(uint64_t)(ULONG_PTR)userVa;
        Nvx3dUnlockBuffers();
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
        statusBlock->Information=sizeof(request);status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_3D_UPLOAD_SPANS: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        const NVX_3D_UPLOAD_SPANS *r=RequestPacket->InputBuffer;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        NVX_3D_USER_BUFFER_ENTRY saved;
        ULONG i,cursor=0;
        if(!engine||RequestPacket->OutputBufferLength||
           !Nvx3dValidateUploadSpans(r,RequestPacket->InputBufferLength,
                                     NVX_3D_MAX_BUFFER_BYTES)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        NVX_COPYSTAT(0,RequestPacket->InputBufferLength);
        if(!Nvx3dWaitBufferCopy(engine,r->BufferId,r->ClientToken)) {
            status=ERROR_DEVICE_NOT_READY;break;
        }
        if(!Nvx3dLockBuffers()) {status=ERROR_DEVICE_NOT_READY;break;}
        entry=Nvx3dFindBuffer(engine,r->BufferId);
        if(!entry||entry->Busy||entry->ClientToken!=r->ClientToken||
           !Nvx3dClientAcceptsWorkLocked(engine,r->ClientToken)||
           !Nvx3dValidateUploadSpans(r,RequestPacket->InputBufferLength,entry->Bytes)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        entry->Busy=TRUE;saved=*entry;
        Nvx3dUnlockBuffers();
        status=ERROR_DEVICE_NOT_READY;
        if((saved.Usage&NVX_3D_USAGE_GART_BUFFER)&&saved.SystemVirtual) {
            for(i=0;i<r->Count;i++) {
                VideoPortMoveMemory((PUCHAR)saved.SystemVirtual+r->Spans[i].Offset,
                                     (PUCHAR)(r+1)+cursor,r->Spans[i].Bytes);
                cursor+=r->Spans[i].Bytes;
            }
            NvxMdlFlushGartBacking(saved.SystemMdl,FALSE);
            __sync_synchronize();status=NO_ERROR;
        } else if(engine->OpenRmLifecycleState && saved.RmMemoryHandle) {
            NVOS33_PARAMETERS mapCpu;
            NVOS34_PARAMETERS unmapCpu;
            VideoPortZeroMemory(&mapCpu, sizeof(mapCpu));
            {ULONG rmCli,rmSub;Nvx3dBufferRmHandles(engine,saved.ClientToken,&rmCli,&rmSub);
            mapCpu.hClient = rmCli; mapCpu.hDevice = rmSub;}
                        mapCpu.hMemory = saved.RmMemoryHandle;
            mapCpu.offset = 0;
            mapCpu.length = saved.Bytes;
            (void)Nvx3dMapOpenRmMemoryKernel(&mapCpu);
            if (!mapCpu.status && mapCpu.pLinearAddress) {
                for (i = 0; i < r->Count; i++) {
                    VideoPortMoveMemory((PUCHAR)(ULONG_PTR)mapCpu.pLinearAddress + r->Spans[i].Offset,
                                        (PUCHAR)(r + 1) + cursor, r->Spans[i].Bytes);
                    cursor += r->Spans[i].Bytes;
                }
                __sync_synchronize();
                VideoPortZeroMemory(&unmapCpu, sizeof(unmapCpu));
                {ULONG rmCli,rmSub;Nvx3dBufferRmHandles(engine,saved.ClientToken,&rmCli,&rmSub);
            unmapCpu.hClient = rmCli; unmapCpu.hDevice = rmSub;}
                unmapCpu.hMemory = saved.RmMemoryHandle;
                unmapCpu.pLinearAddress = mapCpu.pLinearAddress;
                Nv04UnmapMemoryKernel(&unmapCpu);
                status = NO_ERROR;
            } else {
                status = ERROR_DEVICE_NOT_READY;
            }
        } else if(NvxGspUploadSpans(engine,saved.GpuVa,r)) status=NO_ERROR;
        if(status==NO_ERROR) statusBlock->Information=RequestPacket->InputBufferLength;
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,saved.Id);
            if(entry&&entry->GpuVa==saved.GpuVa) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        break;
    }

    case IOCTL_NVX_3D_UPLOAD_BUFFER: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_UPLOAD_BUFFER upload;
        NVX_3D_USER_BUFFER_ENTRY saved;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        ULONG headerBytes=sizeof(upload);
        ULONG inputBytes=RequestPacket->InputBufferLength;
        if(!RequestPacket->InputBuffer||inputBytes<headerBytes||!engine) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&upload,RequestPacket->InputBuffer,headerBytes);
        if(upload.Size!=headerBytes||upload.Version!=NVX_3D_ABI_VERSION||
           !upload.BufferId||!upload.Bytes||
           upload.Bytes>NVX_3D_MAX_UPLOAD_BYTES||
           inputBytes!=headerBytes+upload.Bytes) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        NVX_COPYSTAT(1,upload.Bytes);
        if(!Nvx3dWaitBufferCopy(engine,upload.BufferId,upload.ClientToken)) {
            status=ERROR_DEVICE_NOT_READY;break;
        }
        if(!Nvx3dLockBuffers()) {
            status=ERROR_DEVICE_NOT_READY;break;
        }
        entry=Nvx3dFindBuffer(engine,upload.BufferId);
        if(!entry||entry->Busy||
           entry->ClientToken!=upload.ClientToken||
           !Nvx3dClientAcceptsWorkLocked(engine,upload.ClientToken)||
           !Nvx3dValidateUpload(&upload,inputBytes,entry->Bytes)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        entry->Busy=TRUE;saved=*entry;
        Nvx3dUnlockBuffers();
        if((saved.Usage&NVX_3D_USAGE_GART_BUFFER)&&saved.SystemVirtual) {
            VideoPortMoveMemory((PUCHAR)saved.SystemVirtual+upload.Offset,
                                (PUCHAR)RequestPacket->InputBuffer+headerBytes,
                                upload.Bytes);
            NvxMdlFlushGartBacking(saved.SystemMdl,FALSE);
            /* Publish CPU writes before acknowledging an upload that may be
               consumed by the GPU. For common buffers this is a no-op; MDL
               backing follows the WDM DMA cache-flush contract. */
            __sync_synchronize();
            status=NO_ERROR;
            statusBlock->Information=inputBytes;
        } else if(engine->OpenRmLifecycleState && saved.RmMemoryHandle) {
            NVOS33_PARAMETERS mapCpu;
            NVOS34_PARAMETERS unmapCpu;
            VideoPortZeroMemory(&mapCpu, sizeof(mapCpu));
            {ULONG rmCli,rmSub;Nvx3dBufferRmHandles(engine,saved.ClientToken,&rmCli,&rmSub);
            mapCpu.hClient = rmCli; mapCpu.hDevice = rmSub;}
                        mapCpu.hMemory = saved.RmMemoryHandle;
            mapCpu.offset = upload.Offset;
            mapCpu.length = upload.Bytes;
            (void)Nvx3dMapOpenRmMemoryKernel(&mapCpu);
            if (!mapCpu.status && mapCpu.pLinearAddress) {
                VideoPortMoveMemory((PVOID)(ULONG_PTR)mapCpu.pLinearAddress,
                    (PUCHAR)RequestPacket->InputBuffer + headerBytes, upload.Bytes);
                __sync_synchronize();
                VideoPortZeroMemory(&unmapCpu, sizeof(unmapCpu));
                {ULONG rmCli,rmSub;Nvx3dBufferRmHandles(engine,saved.ClientToken,&rmCli,&rmSub);
            unmapCpu.hClient = rmCli; unmapCpu.hDevice = rmSub;}
                unmapCpu.hMemory = saved.RmMemoryHandle;
                unmapCpu.pLinearAddress = mapCpu.pLinearAddress;
                Nv04UnmapMemoryKernel(&unmapCpu);
                status = NO_ERROR;
                statusBlock->Information = inputBytes;
            } else {
                status = ERROR_DEVICE_NOT_READY;
            }
        } else if(NvxGspUpload(engine,saved.GpuVa+upload.Offset,
                (PUCHAR)RequestPacket->InputBuffer+headerBytes,upload.Bytes)) {
            status=NO_ERROR;
            statusBlock->Information=inputBytes;
        } else {
            status=ERROR_DEVICE_NOT_READY;
        }
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,saved.Id);
            if(entry) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        break;
    }

    case IOCTL_NVX_3D_DOWNLOAD_BUFFER: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_DOWNLOAD_BUFFER download;
        NVX_3D_USER_BUFFER_ENTRY saved;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        ULONG headerBytes=sizeof(download);
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=headerBytes||
           !RequestPacket->OutputBuffer||!engine) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&download,RequestPacket->InputBuffer,headerBytes);
        NVX_COPYSTAT(2,download.Bytes);
        if(!Nvx3dLockBuffers()) {
            status=ERROR_DEVICE_NOT_READY;break;
        }
        entry=Nvx3dFindBuffer(engine,download.BufferId);
        if(!entry||entry->Busy||
           entry->ClientToken!=download.ClientToken||
           !Nvx3dClientAcceptsWorkLocked(engine,download.ClientToken)||
           !Nvx3dValidateDownload(&download,headerBytes,
                RequestPacket->OutputBufferLength,entry->Bytes)) {
            LogStr("NVX [3D-DOWNLOAD]: rejected id="); LogHex(download.BufferId);
            LogStr(" busy="); LogHex(entry?entry->Busy:0);
            LogStr(" off="); LogHex(download.Offset);
            LogStr(" bytes="); LogHex(download.Bytes);
            LogStr(" eBytes="); LogHex(entry?entry->Bytes:0);
            LogStr(" outLen="); LogHex(RequestPacket->OutputBufferLength); LogStr("\n");
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        entry->Busy=TRUE;saved=*entry;
        Nvx3dUnlockBuffers();
        if((saved.Usage&NVX_3D_USAGE_GART_BUFFER)&&saved.SystemVirtual) {
            NvxMdlFlushGartBacking(saved.SystemMdl,TRUE);
            VideoPortMoveMemory(RequestPacket->OutputBuffer,
                                (PUCHAR)saved.SystemVirtual+download.Offset,
                                download.Bytes);
            status=NO_ERROR;
            statusBlock->Information=download.Bytes;
        } else if(engine->OpenRmLifecycleState && saved.RmMemoryHandle) {
            NVOS33_PARAMETERS mapCpu;
            NVOS34_PARAMETERS unmapCpu;
            VideoPortZeroMemory(&mapCpu, sizeof(mapCpu));
            {ULONG rmCli,rmSub;Nvx3dBufferRmHandles(engine,saved.ClientToken,&rmCli,&rmSub);
            mapCpu.hClient = rmCli; mapCpu.hDevice = rmSub;}
                        mapCpu.hMemory = saved.RmMemoryHandle;
            mapCpu.offset = download.Offset;
            mapCpu.length = download.Bytes;
            (void)Nvx3dMapOpenRmMemoryKernel(&mapCpu);
            if (!mapCpu.status && mapCpu.pLinearAddress) {
                VideoPortMoveMemory(RequestPacket->OutputBuffer,
                    (PVOID)(ULONG_PTR)mapCpu.pLinearAddress, download.Bytes);
                VideoPortZeroMemory(&unmapCpu, sizeof(unmapCpu));
                {ULONG rmCli,rmSub;Nvx3dBufferRmHandles(engine,saved.ClientToken,&rmCli,&rmSub);
            unmapCpu.hClient = rmCli; unmapCpu.hDevice = rmSub;}
                unmapCpu.hMemory = saved.RmMemoryHandle;
                unmapCpu.pLinearAddress = mapCpu.pLinearAddress;
                Nv04UnmapMemoryKernel(&unmapCpu);
                status = NO_ERROR;
                statusBlock->Information = download.Bytes;
            } else {
                static ULONG dlFailLog=0;
                if(dlFailLog++<24U) {
                    LogStr("NVX [3D-DOWNLOAD-FAIL]: id=");LogHex(saved.Id);
                    LogStr(" rmSt=");LogHex(mapCpu.status);
                    LogStr(" cli=");LogHex(mapCpu.hClient);
                    LogStr(" dev=");LogHex(mapCpu.hDevice);
                    LogStr(" mem=");LogHex(mapCpu.hMemory);
                    LogStr(" off=");LogHex(download.Offset);
                    LogStr(" bytes=");LogHex(download.Bytes);
                    LogStr(" bufBytes=");LogHex(saved.Bytes);
                    LogStr(" usage=");LogHex(saved.Usage);LogStr("\n");
                }
                status = ERROR_DEVICE_NOT_READY;
            }
        } else if(NvxGspReadUserBuffer(engine,saved.GpuVa+download.Offset,
                RequestPacket->OutputBuffer,download.Bytes)) {
            status=NO_ERROR;
            statusBlock->Information=download.Bytes;
        } else {
            status=ERROR_DEVICE_NOT_READY;
        }
#ifdef NVX_OPENRM_OS_WIN98
        {
            static ULONG dlLog=0;
            if(status!=NO_ERROR||dlLog<6U) {
                if(dlLog<40U) {
                    dlLog++;
                    LogStr("NVX [3D-DOWNLOAD]: id=");LogHex(saved.Id);
                    LogStr(" off=");LogHex(download.Offset);
                    LogStr(" bytes=");LogHex(download.Bytes);
                    LogStr(" usage=");LogHex(saved.Usage);
                    LogStr(" sysVa=");LogHex((ULONG64)(ULONG_PTR)saved.SystemVirtual);
                    LogStr(" rmOwned=");LogHex(saved.RmApiOwned?1U:0U);
                    LogStr(" rmH=");LogHex(saved.RmMemoryHandle);
                    LogStr(" status=");LogHex(status);LogStr("\n");
                }
            }
        }
#endif
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,saved.Id);
            if(entry) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        break;
    }

    case IOCTL_NVX_3D_READBACK_BUFFER: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_READBACK request;
        NVX_3D_USER_BUFFER_ENTRY saved;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        ULONG64 readbackOwner=0;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<NVX_3D_READBACK_BYTES||
           !engine) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!Nvx3dLockBuffers()) {
            status=ERROR_DEVICE_NOT_READY;break;
        }
        entry=Nvx3dFindBuffer(engine,request.BufferId);
        if(entry) readbackOwner=entry->ClientToken;
        Nvx3dUnlockBuffers();
        if(!readbackOwner||!Nvx3dLockBuffers()) {
            LogStr("NVX [3D-READBACK]: no owner id=");LogHex(request.BufferId);
            LogStr("\n");
            status=ERROR_DEVICE_NOT_READY;break;
        }
        entry=Nvx3dFindBuffer(engine,request.BufferId);
        if(!entry||entry->Busy||
           !Nvx3dValidateReadback(&request,
               RequestPacket->OutputBufferLength,entry->Bytes)) {
            LogStr("NVX [3D-READBACK]: rejected id=");LogHex(request.BufferId);
            LogStr(" found=");LogHex(entry!=NULL);
            LogStr(" busy=");LogHex(entry?entry->Busy:0);
            LogStr(" bytes=");LogHex(entry?entry->Bytes:0);
            LogStr(" out=");LogHex(RequestPacket->OutputBufferLength);
            LogStr(" req=");LogHex(request.Width);LogStr("x");LogHex(request.Height);
            LogStr("\n");
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        if(entry->Usage&NVX_3D_USAGE_COLOR_TARGET) {
            if(request.Reserved[0]>=entry->Width||
               request.Reserved[1]>=entry->Height) {
                LogStr("NVX [3D-READBACK]: tile origin out of range x=");
                LogHex(request.Reserved[0]);LogStr(" y=");LogHex(request.Reserved[1]);
                LogStr("\n");
                Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
            }
        } else if(request.Reserved[0]||request.Reserved[1]) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        entry->Busy=TRUE;saved=*entry;
        Nvx3dUnlockBuffers();
        if (engine->OpenRmLifecycleState && saved.RmMemoryHandle) {
            NVOS33_PARAMETERS mapCpu;
            NVOS34_PARAMETERS unmapCpu;
            VideoPortZeroMemory(&mapCpu, sizeof(mapCpu));
            {ULONG rmCli,rmSub;Nvx3dBufferRmHandles(engine,saved.ClientToken,&rmCli,&rmSub);
            mapCpu.hClient = rmCli; mapCpu.hDevice = rmSub;}
                        mapCpu.hMemory = saved.RmMemoryHandle;
            mapCpu.length = saved.Bytes;
            (void)Nvx3dMapOpenRmMemoryKernel(&mapCpu);
            if (mapCpu.status == NV_ERR_OBJECT_NOT_FOUND) {
                /* Session-client allocation (not visible to the boot client):
                   map it through the owning session client instead. */
                NVX_OPENRM_CLIENT_HANDLES h;
                BOOLEAN haveSession = FALSE;
                if (Nvx3dLockBuffers()) {
                    haveSession = Nvx3dGetOpenRmClientLocked(engine,
                        saved.ClientToken, &h);
                    Nvx3dUnlockBuffers();
                }
                if (haveSession && h.Client) {
                    mapCpu.hClient = h.Client; mapCpu.hDevice = h.Subdevice;
                    mapCpu.status = 0; mapCpu.pLinearAddress = 0;
                    (void)Nvx3dMapOpenRmMemoryKernel(&mapCpu);
                }
            }
            if (!mapCpu.status && mapCpu.pLinearAddress) {
                VideoPortMoveMemory(RequestPacket->OutputBuffer,
                    (PVOID)(ULONG_PTR)mapCpu.pLinearAddress, NVX_3D_READBACK_BYTES);
                VideoPortZeroMemory(&unmapCpu, sizeof(unmapCpu));
                unmapCpu.hClient = mapCpu.hClient; unmapCpu.hDevice = mapCpu.hDevice;
                unmapCpu.hMemory = saved.RmMemoryHandle;
                unmapCpu.pLinearAddress = mapCpu.pLinearAddress;
                Nv04UnmapMemoryKernel(&unmapCpu);
                status = NO_ERROR;
                statusBlock->Information = NVX_3D_READBACK_BYTES;
            } else {
                LogStr("NVX [3D-READBACK]: RM CPU map failed st=");
                LogHex(mapCpu.status);LogStr(" id=");LogHex(saved.Id);
                LogStr(" mem=");LogHex(saved.RmMemoryHandle);
                LogStr(" bytes=");LogHex(saved.Bytes);LogStr("\n");
                status = ERROR_DEVICE_NOT_READY;
            }
        } else
        if(((saved.Usage&NVX_3D_USAGE_COLOR_TARGET)?
            NvxGspReadUserColorTargetTile(engine,saved.GpuVa,saved.Width,
                saved.Height,saved.TileMode,request.Reserved[0],
                request.Reserved[1],(PULONG)RequestPacket->OutputBuffer,
                NVX_3D_READBACK_PIXELS):
            NvxGspReadUserSurface(engine,saved.GpuVa,
                (PULONG)RequestPacket->OutputBuffer,NVX_3D_READBACK_PIXELS))) {
            status=NO_ERROR;
            statusBlock->Information=NVX_3D_READBACK_BYTES;
        } else {
            status=ERROR_DEVICE_NOT_READY;
        }
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,saved.Id);
            if(entry) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        break;
    }

    case IOCTL_NVX_3D_NVC0_CLEAR:
    case IOCTL_NVX_3D_NVC0_NATIVE_CLEAR: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_NVC0_CLEAR request;
        NVX_3D_USER_BUFFER_ENTRY saved;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        ULONG64 fenceValue;
        ULONG color;
        BOOLEAN nativeClear=(RequestPacket->IoControlCode==
                             IOCTL_NVX_3D_NVC0_NATIVE_CLEAR);
        uint32_t parsedColor;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!engine||!Nvx3dLockBuffers()) {
            status=ERROR_DEVICE_NOT_READY;break;
        }
        entry=Nvx3dFindBuffer(engine,request.BufferId);
        if(!entry||entry->Busy||
           entry->ClientToken!=request.ClientToken||
           !Nvx3dClientAcceptsWorkLocked(engine,request.ClientToken)||
           !(entry->Usage&NVX_3D_USAGE_COLOR_TARGET)||
           (entry->Usage&NVX_3D_USAGE_DEPTH_TARGET)||
           !Nvx3dValidateNvc0Clear(&request,sizeof(request),
                entry->ClientToken,entry->GpuVa,entry->Bytes,entry->Width,entry->Height,
                entry->PitchBytes,entry->TileMode,&parsedColor)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        color=(ULONG)parsedColor;
        entry->Busy=TRUE;saved=*entry;
        fenceValue=engine->Nvx3dLastFence+1U;
        if(!fenceValue||fenceValue>0xffffffffULL) {
            entry->Busy=FALSE;Nvx3dUnlockBuffers();
            status=ERROR_DEVICE_NOT_READY;break;
        }
        engine->Nvx3dLastFence=fenceValue;
        Nvx3dUnlockBuffers();

        /* OpenRM client allocations must be cleared on their owning graphics
           channel so the returned fence has channel ownership and represents
           actual GPU work. Do not substitute a CPU MapToCpu fill here. */
        if(engine->OpenRmLifecycleState) nativeClear=TRUE;
        if((nativeClear&&NvxGspSubmitNvc0NativeClear(engine,request.ClientToken,
                                                     request.Dwords,fenceValue))||
           (!nativeClear&&NvxGspSubmitNvc0ColorTargetClear(engine,saved.GpuVa,
                saved.Width,saved.Height,saved.TileMode,color,fenceValue))) {
            request.FenceValue=fenceValue;
            VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,
                                sizeof(request));
            statusBlock->Information=sizeof(request);status=NO_ERROR;
            engine->GspGraphicsUserSubmitReady=TRUE;
        } else {
            status=ERROR_DEVICE_NOT_READY;
        }
        if(Nvx3dLockBuffers()) {
            entry=Nvx3dFindBuffer(engine,saved.Id);
            if(entry) entry->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
        break;
    }

    case IOCTL_NVX_3D_VALIDATE_BATCH: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_BATCH_HEADER header;
        PVOID copiedInput=NULL;
        NVX_3D_ALLOC_BUFFER *ownedAllocations=NULL;
        ULONG ownedCount=0;
        uint32_t requiredBytes;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength<sizeof(header)||
           RequestPacket->InputBufferLength>NVX_3D_MAX_BATCH_BYTES||
           RequestPacket->OutputBufferLength) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&header,RequestPacket->InputBuffer,sizeof(header));
        if(!Nvx3dBatchRequiredBytes(&header,&requiredBytes)||
           requiredBytes!=RequestPacket->InputBufferLength||
           !header.ClientToken) {
            status=ERROR_INVALID_PARAMETER;break;
        }

        /* Parse only a stable kernel-owned copy of the METHOD_BUFFERED input. */
        copiedInput=VideoPortAllocatePool(devExt,VpNonPagedPool,
                         requiredBytes,0x4258564eUL);
        ownedAllocations=(NVX_3D_ALLOC_BUFFER *)VideoPortAllocatePool(
                         devExt,VpNonPagedPool,
                         NVX_3D_MAX_BATCH_BUFFERS*sizeof(*ownedAllocations),
                         0x4158564eUL);
        if(!copiedInput||!ownedAllocations) {
            status=ERROR_NOT_ENOUGH_MEMORY;goto validate_batch_done;
        }
        VideoPortMoveMemory(copiedInput,RequestPacket->InputBuffer,
                            requiredBytes);

        if(!engine||!Nvx3dLockBuffers()) {
            status=ERROR_DEVICE_NOT_READY;goto validate_batch_done;
        }
        if(!Nvx3dClientAcceptsWorkLocked(engine,header.ClientToken)) {
            Nvx3dUnlockBuffers();
            status=ERROR_INVALID_PARAMETER;goto validate_batch_done;
        }
        if(!Nvx3dCollectBatchAllocations(engine,copiedInput,&header,
                header.ClientToken,ownedAllocations,&ownedCount,NULL,NULL)) {
            LogStr("NVX [NVC0-VALIDATE]: reject buffer ownership dwords=");
            LogHex(header.DwordCount);LogStr(" refs=");
            LogHex(header.BufferReferenceCount);LogStr("\n");
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;
            goto validate_batch_done;
        }
        Nvx3dUnlockBuffers();

        if(!Nvx3dValidateNvc0Batch(copiedInput,requiredBytes,
                ownedAllocations,ownedCount,header.ClientToken)) {
            LogStr("NVX [NVC0-VALIDATE]: reject packet/address dwords=");
            LogHex(header.DwordCount);LogStr(" refs=");
            LogHex(header.BufferReferenceCount);LogStr(" relocs=");
            LogHex(header.RelocationCount);LogStr("\n");
            status=ERROR_INVALID_PARAMETER;
            goto validate_batch_done;
        }
        /* Validation-only: no method allowlist or GPU submission is implied. */
        status=NO_ERROR;

validate_batch_done:
        if(status!=NO_ERROR) {
            LogStr("NVX [NVC0-VALIDATE]: rejected status=");
            LogHex(status);LogStr(" bytes=");
            LogHex(RequestPacket->InputBufferLength);
            if(RequestPacket->InputBuffer&&
               RequestPacket->InputBufferLength>=sizeof(header)) {
                LogStr(" dwords=");LogHex(header.DwordCount);
                LogStr(" refs=");LogHex(header.BufferReferenceCount);
                LogStr(" relocs=");LogHex(header.RelocationCount);
            }
            LogStr("\n");
        }
        if(ownedAllocations) VideoPortFreePool(devExt,ownedAllocations);
        if(copiedInput) VideoPortFreePool(devExt,copiedInput);
        break;
    }

    case IOCTL_NVX_3D_SUBMIT_BATCH: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_BATCH_HEADER header;
        NVX_3D_BATCH_RESULT result;
        PVOID copiedInput=NULL;
        NVX_3D_ALLOC_BUFFER *ownedAllocations=NULL;
        PNVX_3D_USER_BUFFER_ENTRY pinned[NVX_3D_MAX_BATCH_BUFFERS];
        PNVX_3D_USER_BUFFER_ENTRY referencedEntries[NVX_3D_MAX_BATCH_BUFFERS];
        PNVX_3D_USER_BUFFER_ENTRY pushEntry=NULL;
        uint32_t classIds[5],requiredBytes,*dwords;
        uint32_t addressFailMethod=0xffffffffU;
        uint64_t addressFailVa=0;
        ULONG ownedCount=0,pinnedCount=0,i,ownedOffset,ownedBytes;
        ULONG pendingSlot=0;
        ULONG64 scratchBytes;
        ULONG64 lookupSlotScans=0,lookupStartTsc;
        ULONG64 submitIoctlStartTsc,stageStartTsc;
        ULONG64 batchCopyCycles=0,pendingWaitCycles=0,validationCycles=0;
        ULONG64 packetValidationCycles=0,bindingValidationCycles=0;
        ULONG64 submitIoctlCycles;
        ULONG64 fenceValue;
        BOOLEAN submitted=FALSE,clientReserved=FALSE,batchSlotReserved=FALSE;
        BOOLEAN reportPerfSample=FALSE;
        NVX_GR_CLIENT_CHANNEL *channel=NULL;
        BOOLEAN dynamicScratchAllocated=FALSE;
        status=ERROR_DEVICE_NOT_READY;
        submitIoctlStartTsc=Nvx3dReadTsc();
        if (engine && engine->OpenRmLifecycleState &&
            !engine->OpenRmGpuStateReady) {
            LogStr("NVX [NVC0-BATCH]: OpenRM GPU state is not loaded.\n");
            status=ERROR_DEVICE_NOT_READY;
            break;
        }
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength<sizeof(header)||
           RequestPacket->InputBufferLength>NVX_3D_MAX_BATCH_BYTES||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(result)) {
            LogStr("NVX [NVC0-BATCH]: reject bad ioctl buffers\n");
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&header,RequestPacket->InputBuffer,sizeof(header));
        if(!Nvx3dBatchRequiredBytes(&header,&requiredBytes)||
           requiredBytes!=RequestPacket->InputBufferLength||
           !header.ClientToken) {
            LogStr("NVX [NVC0-BATCH]: reject bad header/size\n");
            status=ERROR_INVALID_PARAMETER;break;
        }
        ownedOffset=(requiredBytes+(sizeof(ULONG64)-1U))&
                    ~(sizeof(ULONG64)-1U);
        ownedBytes=(header.BufferReferenceCount?header.BufferReferenceCount:1U)*
                   sizeof(*ownedAllocations);
        scratchBytes=(ULONG64)ownedOffset+ownedBytes;
        if(scratchBytes>0xffffffffULL) {
            status=ERROR_INVALID_PARAMETER;goto submit_batch_done;
        }
        /* Use preallocated BatchScratchBuffer to eliminate per-batch pool alloc overhead. */
        if(engine&&engine->BatchScratchBuffer&&scratchBytes<=engine->BatchScratchBytes) {
            copiedInput=engine->BatchScratchBuffer;
        } else {
            copiedInput=VideoPortAllocatePool(devExt,VpNonPagedPool,
                                (ULONG)scratchBytes,0x4258564eUL);
            if(copiedInput) dynamicScratchAllocated=TRUE;
        }
        if(!copiedInput) {
            LogStr("NVX [NVC0-BATCH]: reject allocation dwords=");
            LogHex(header.DwordCount);LogStr(" refs=");
            LogHex(header.BufferReferenceCount);LogStr("\n");
            status=ERROR_NOT_ENOUGH_MEMORY;goto submit_batch_done;
        }
        ownedAllocations=(NVX_3D_ALLOC_BUFFER *)((PUCHAR)copiedInput+
                                                   ownedOffset);
        stageStartTsc=Nvx3dReadTsc();
        VideoPortMoveMemory(copiedInput,RequestPacket->InputBuffer,
                            requiredBytes);
        batchCopyCycles=Nvx3dReadTsc()-stageStartTsc;
        stageStartTsc=Nvx3dReadTsc();
        if(!engine||!Nvx3dWaitBatchCopies(engine,copiedInput,&header)) {
            LogStr("NVX [NVC0-BATCH]: WaitBatchCopies timeout\n");
            pendingWaitCycles=Nvx3dReadTsc()-stageStartTsc;
            status=ERROR_DEVICE_NOT_READY;goto submit_batch_done;
        }
        if(!engine||!Nvx3dReservePendingBatch(engine,&pendingSlot)) {
            LogStr("NVX [NVC0-BATCH]: ReservePendingBatch timeout\n");
            pendingWaitCycles=Nvx3dReadTsc()-stageStartTsc;
            status=ERROR_DEVICE_NOT_READY;goto submit_batch_done;
        }
        pendingWaitCycles=Nvx3dReadTsc()-stageStartTsc;
        batchSlotReserved=TRUE;
        if(!engine||!Nvx3dLockBuffers()) {
            status=ERROR_DEVICE_NOT_READY;goto submit_batch_done;
        }
        channel=NvxGspFindClientChannel(engine,header.ClientToken);
        if(!Nvx3dClientAcceptsWorkLocked(engine,header.ClientToken)||
           !channel||!channel->Ready||channel->Faulted||channel->Submitting||
           (!channel->OpenRmObjects&&
            (!engine->GspGraphicsUserAllocReady||
             engine->GspGraphicsDeviceFaulted||engine->GspMmuFaultQueued))) {
            BOOLEAN logReject=TRUE;
            if(channel&&channel->Faulted) {
                logReject=!channel->FaultRejectLogged;
                channel->FaultRejectLogged=TRUE;
            }
            if(logReject) {
                LogStr("NVX [NVC0-BATCH]: reject channel/session owner=");
                LogHex(channel?channel->Channel:0);
                LogStr(" token=");LogHex(header.ClientToken);
                LogStr(" userAlloc=");LogHex(engine?engine->GspGraphicsUserAllocReady:0);
                LogStr(" ready=");LogHex(channel?channel->Ready:0);
                LogStr(" clientFault=");LogHex(channel?channel->Faulted:0);
                LogStr(" deviceFault=");LogHex(engine->GspGraphicsDeviceFaulted);
                LogStr(" mmu=");LogHex(engine?engine->GspMmuFaultQueued:0);
                LogStr("\n");
            }
            Nvx3dUnlockBuffers();status=ERROR_DEVICE_NOT_READY;
            goto submit_batch_done;
        }
        channel->Submitting=TRUE;clientReserved=TRUE;
        lookupStartTsc=Nvx3dReadTsc();
        if(!Nvx3dCollectBatchAllocations(engine,copiedInput,&header,
                header.ClientToken,ownedAllocations,&ownedCount,
                referencedEntries,&lookupSlotScans)) {
            channel->PerfBufferLookupCycles+=Nvx3dReadTsc()-lookupStartTsc;
            LogStr("NVX [NVC0-BATCH]: reject buffer ownership dwords=");
            LogHex(header.DwordCount);LogStr(" refs=");
            LogHex(header.BufferReferenceCount);LogStr("\n");
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;
            goto submit_batch_done;
        }
        channel->PerfBufferLookupCycles+=Nvx3dReadTsc()-lookupStartTsc;
        channel->PerfSubmitLookupSlots+=lookupSlotScans;
        /* Pin the entries resolved above before dropping the lock. Retaining
         * these pointers avoids a second 2048-slot ID scan per reference and
         * closes the gap in which another request could free/reuse a BO while
         * the packet validators inspect the copied batch. */
        for(i=0;i<header.BufferReferenceCount;i++) {
            PNVX_3D_USER_BUFFER_ENTRY entry=referencedEntries[i];
            ULONG j;
            for(j=0;j<pinnedCount;j++)
                if(pinned[j]==entry) break;
            if(j!=pinnedCount||!entry||entry->Busy||entry->CopyRefs||
               entry->ClientToken!=header.ClientToken) {
                LogStr("NVX [NVC0-BATCH]: reject ref entry\n");
                status=ERROR_INVALID_PARAMETER;
                break;
            }
            entry->Busy=TRUE;
            pinned[pinnedCount++]=entry;
            if((entry->Usage&NVX_3D_USAGE_GART_BUFFER)&&
               entry->SystemVirtual&&(entry->GartPageCount||entry->GpuVa)&&
               entry->Bytes>=header.DwordCount*sizeof(ULONG)+
                              7U*sizeof(ULONG))
                pushEntry=entry;
        }
        if(status==ERROR_DEVICE_NOT_READY&&
           (pinnedCount!=header.BufferReferenceCount||!pushEntry)) {
            LogStr("NVX [NVC0-BATCH]: reject missing pushEntry pinned=");
            LogHex(pinnedCount);LogStr(" refs=");LogHex(header.BufferReferenceCount);
            for(i=0;i<pinnedCount;i++) {
                LogStr(" [");LogHex(pinned[i]->Id);
                LogStr(" u=");LogHex(pinned[i]->Usage);
                LogStr(" b=");LogHex(pinned[i]->Bytes);
                LogStr(" g=");LogHex(pinned[i]->GartPageCount);
                LogStr(" sv=");LogHex(pinned[i]->SystemVirtual?1U:0U);
                LogStr("]");
            }
            LogStr("\n");
            status=ERROR_INVALID_PARAMETER;
        } else if(status==ERROR_DEVICE_NOT_READY) {
            status=NO_ERROR;
        }
        if(status!=NO_ERROR) {
            for(i=0;i<pinnedCount;i++) pinned[i]->Busy=FALSE;
            pinnedCount=0;
        }
        Nvx3dUnlockBuffers();
        if(status!=NO_ERROR) goto submit_batch_done;
        dwords=(uint32_t *)((PUCHAR)copiedInput+sizeof(header)+
            (ULONG64)header.BufferReferenceCount*
            sizeof(NVX_3D_BUFFER_REFERENCE));
        classIds[0]=channel->ClassIds[0];
        classIds[1]=channel->ClassIds[1];
        classIds[2]=channel->ClassIds[2];
        classIds[3]=channel->ClassIds[3];
        classIds[4]=channel->ClassIds[4];
        stageStartTsc=Nvx3dReadTsc();
        /* Client ownership does not make GPU addresses safe. Validate every
         * submitted stream before the GPU sees it, including the trusted
         * Mesa/Nine client path. */
        {
            uint32_t bindingFailSubchannel=0xffffffffU,bindingFailValue=0;
            BOOLEAN valid=Nvx3dValidateNvc0BatchEx(copiedInput,requiredBytes,
                    ownedAllocations,ownedCount,header.ClientToken,classIds,
                    &bindingFailSubchannel,&bindingFailValue,
                    &addressFailMethod,&addressFailVa);
            if(!valid) {
            packetValidationCycles=Nvx3dReadTsc()-stageStartTsc;
            validationCycles+=packetValidationCycles;
            if(bindingFailSubchannel!=0xffffffffU) {
                LogStr("NVX [NVC0-BATCH]: reject class bindings boundToken=");
                LogHex(channel->Channel);LogStr(" client=");
                LogHex(header.ClientToken);LogStr(" ids=");
                for(i=0;i<5;i++){LogHex(classIds[i]);LogStr(" ");}
                LogStr(" subchannel=");LogHex(bindingFailSubchannel);
                LogStr(" value=");LogHex(bindingFailValue);
                LogStr("\n");
            } else {
                LogStr("NVX [NVC0-BATCH]: reject packet/address validation dwords=");
                LogHex(header.DwordCount);LogStr(" refs=");
                LogHex(header.BufferReferenceCount);LogStr(" owned=");
                LogHex(ownedCount);
                if(addressFailMethod!=0xffffffffU) {
                LogStr(" addressMethod=");LogHex(addressFailMethod);
                LogStr(" address=");LogHex(addressFailVa);
                }
                LogStr("\n");
            }
            status=ERROR_INVALID_PARAMETER;goto release_batch_buffers;
            }
        }
        packetValidationCycles=Nvx3dReadTsc()-stageStartTsc;
        validationCycles+=packetValidationCycles;
        bindingValidationCycles=0;
        {
            fenceValue=engine->Nvx3dLastFence+1U;
            if(!fenceValue||fenceValue>0xffffffffULL) {
                status=ERROR_DEVICE_NOT_READY;goto release_batch_buffers;
            }
            for(i=0;i<pinnedCount;i++)
                NvxMdlFlushGartBacking(pinned[i]->SystemMdl,FALSE);
            submitted=NvxGspSubmitNvc0Batch(engine,header.ClientToken,dwords,header.DwordCount,
                ownedAllocations,ownedCount,
                pushEntry->SystemVirtual,pushEntry->GpuVa,pushEntry->Bytes,
                &fenceValue);
            if(!submitted) {
                LogStr("NVX [NVC0-BATCH]: GPU kick/fence failed pushId=");
                LogHex(pushEntry->Id);LogStr(" va=");LogHex(pushEntry->GpuVa);
                LogStr(" bytes=");LogHex(pushEntry->Bytes);LogStr("\n");
                status=ERROR_DEVICE_NOT_READY;
                goto release_batch_buffers;
            }
            if(!Nvx3dLockBuffers()) {
                status=ERROR_DEVICE_NOT_READY;goto submit_batch_done;
            }
            {
                NVX_3D_PENDING_BATCH *batch=
                    &engine->Nvx3dPendingBatches[pendingSlot];
                if(batch->State!=1U||pinnedCount>NVX_3D_MAX_BATCH_BUFFERS) {
                    Nvx3dUnlockBuffers();
                    status=ERROR_DEVICE_NOT_READY;goto submit_batch_done;
                }
                batch->ClientToken=header.ClientToken;
                batch->FenceValue=fenceValue;
                batch->BufferCount=pinnedCount;
                for(i=0;i<pinnedCount;i++) {
                    pinned[i]->Busy=FALSE;
                    pinned[i]->InFlightRefs++;
                    pinned[i]->LastFence=fenceValue;
                    batch->BufferSlots[i]=(ULONG)(pinned[i]-
                                                  engine->Nvx3dBuffers);
                    batch->BufferIds[i]=pinned[i]->Id;
                }
                __sync_synchronize();
                batch->State=2U;
            }
            Nvx3dUnlockBuffers();
            pinnedCount=0;
            batchSlotReserved=FALSE;
            result.Size=sizeof(result);result.Version=NVX_3D_ABI_VERSION;
            result.FenceValue=fenceValue;
            /* Userspace caches this watermark for this session. Publishing
             * a different channel's completion lets it reuse live BOs. */
            result.CompletedFence=channel->CompletedFence;
            VideoPortMoveMemory(RequestPacket->OutputBuffer,&result,sizeof(result));
            statusBlock->Information=sizeof(result);status=NO_ERROR;
        }
release_batch_buffers:
        if(Nvx3dLockBuffers()) {
            for(i=0;i<pinnedCount;i++) pinned[i]->Busy=FALSE;
            Nvx3dUnlockBuffers();
        }
submit_batch_done:
        if(batchSlotReserved&&engine&&Nvx3dLockBuffers()) {
            NVX_3D_PENDING_BATCH *batch=
                &engine->Nvx3dPendingBatches[pendingSlot];
            if(batch->State==1U) VideoPortZeroMemory(batch,sizeof(*batch));
            Nvx3dUnlockBuffers();
        }
        if(clientReserved&&Nvx3dLockBuffers()) {
            submitIoctlCycles=Nvx3dReadTsc()-submitIoctlStartTsc;
            channel->PerfSubmitIoctlCount++;
            channel->PerfSubmitIoctlCycles+=submitIoctlCycles;
            if(channel->PerfSubmitIoctlMaxCycles<submitIoctlCycles)
                channel->PerfSubmitIoctlMaxCycles=submitIoctlCycles;
            channel->PerfBatchCopyCycles+=batchCopyCycles;
            channel->PerfBatchPendingCycles+=pendingWaitCycles;
            channel->PerfBatchValidationCycles+=validationCycles;
            channel->PerfNvc0PacketValidationCycles+=packetValidationCycles;
            channel->PerfNvc0BindingValidationCycles+=bindingValidationCycles;
            channel->PerfBufferReferenceCount+=header.BufferReferenceCount;
            channel->PerfRelocationCount+=header.RelocationCount;
            if(status!=NO_ERROR) channel->PerfSubmitFailures++;
            if(channel->PerfSubmitCount-channel->PerfLastPerfReport>=
               NVX_NVC0_PERF_SAMPLE_INTERVAL) {
                channel->PerfLastPerfReport=channel->PerfSubmitCount;
                reportPerfSample=TRUE;
            }
            channel->Submitting=FALSE;
            Nvx3dUnlockBuffers();
        }
        if(reportPerfSample)
            NvxGspLogClientPerfSample(engine,header.ClientToken);
        if(status!=NO_ERROR) {
            LogStr("NVX [NVC0-BATCH]: IOCTL failed status=");
            LogHex(status);LogStr(" bytes=");
            LogHex(RequestPacket->InputBufferLength);
            if(RequestPacket->InputBuffer&&
               RequestPacket->InputBufferLength>=sizeof(header)) {
                LogStr(" dwords=");LogHex(header.DwordCount);
                LogStr(" refs=");LogHex(header.BufferReferenceCount);
                LogStr(" relocs=");LogHex(header.RelocationCount);
            }
            LogStr("\n");
        }
        if(copiedInput&&dynamicScratchAllocated) VideoPortFreePool(devExt,copiedInput);
        break;
    }

    case IOCTL_NVX_3D_SUBMIT: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_SUBMIT request;
        NVX_3D_USER_BUFFER_ENTRY saved={0},vertexSaved={0},depthSaved={0};
        PNVX_3D_USER_BUFFER_ENTRY entry,vertexEntry=NULL,depthEntry=NULL;
        ULONG64 fenceValue,vertexBufferId,depthBufferId;
        if(engine&&engine->OpenRmLifecycleState&&
           !engine->OpenRmGpuStateReady) {
            status=ERROR_DEVICE_NOT_READY;
            break;
        }
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!Nvx3dValidateSubmit(&request,sizeof(request),NVX_3D_MAX_BUFFER_BYTES)||
           !engine||!Nvx3dLockBuffers()) {
            if(Nvx3dIsDynamicDepthDraw(request.Operation)) {
                LogStr("NVX [3D-DYNAMIC]: request/lock rejected op=");
                LogHex(request.Operation);LogStr(" width=");LogHex(request.Width);
                LogStr(" height=");LogHex(request.Height);
                LogStr(" colorId=");LogHex(request.BufferId);
                LogStr(" vertexCount=");LogHex(request.Reserved[0]);
                LogStr(" vertexId=");LogHex(Nvx3dSubmitVertexBufferId(&request));
                LogStr(" tileMode=");LogHex(request.Reserved[3]);
                LogStr(" depthId=");
                LogHex(((ULONG64)request.Reserved[5]<<32)|request.Reserved[4]);
                LogStr(" inputBytes=");LogHex(RequestPacket->InputBufferLength);
                LogStr(" validate=");LogHex(Nvx3dValidateSubmit(&request,
                    sizeof(request),NVX_3D_MAX_BUFFER_BYTES));LogStr("\n");
            }
            if(request.Operation==NVX_3D_SUBMIT_CLEAR_DEPTH||
               request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH) {
                LogStr("NVX [3D-DEPTH]: submit structure/lock rejected.");
                LogStr(" op=");LogHex(request.Operation);
                LogStr(" size=");LogHex(request.Size);
                LogStr(" version=");LogHex(request.Version);
                LogStr(" target=");LogHex(request.BufferId);
                LogStr(" dimensions=");LogHex(request.Width);LogStr("x");
                LogHex(request.Height);LogStr(" bytes=");
                LogHex(RequestPacket->InputBufferLength);LogStr("\n");
            }
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(!Nvx3dClientAcceptsWorkLocked(engine,request.ClientToken)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        if(request.ClientToken&&request.RequestToken==
              engine->Nvx3dLastSubmitToken&&
           request.ClientToken==engine->Nvx3dLastSubmitClientToken) {
            NVX_3D_SUBMIT replay;
            VideoPortMoveMemory(&replay,engine->Nvx3dLastSubmitReply,
                                sizeof(replay));
            Nvx3dUnlockBuffers();
            VideoPortMoveMemory(RequestPacket->OutputBuffer,&replay,
                                sizeof(replay));
            statusBlock->Information=sizeof(replay);status=NO_ERROR;
            LogStr("NVX [3D-SUBMIT]: replay token=");
            LogHex(request.ClientToken);LogStr(" fence=");
            LogHex(replay.FenceValue);LogStr("\n");
            break;
        }
        vertexBufferId=Nvx3dSubmitVertexBufferId(&request);
        depthBufferId=Nvx3dIsDynamicDepthDraw(request.Operation)?
            (((ULONG64)request.Reserved[5]<<32)|request.Reserved[4]):0;
        entry=Nvx3dFindBuffer(engine,request.BufferId);
        if(!entry||entry->Busy||entry->Bytes<
           Nvx3dRequiredSubmitBytes(request.Operation)) {
            if(Nvx3dIsDynamicDepthDraw(request.Operation)) {
                LogStr("NVX [3D-DYNAMIC]: color buffer rejected id=");
                LogHex(request.BufferId);LogStr(" found=");LogHex(entry!=NULL);
                LogStr(" busy=");LogHex(entry?entry->Busy:0);
                LogStr(" bytes=");LogHex(entry?entry->Bytes:0);
                LogStr(" usage=");LogHex(entry?entry->Usage:0);LogStr("\n");
            }
            if(request.Operation==NVX_3D_SUBMIT_CLEAR_DEPTH||
               request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH) {
                LogStr("NVX [3D-DEPTH]: target buffer rejected.");
                LogStr(" op=");LogHex(request.Operation);
                LogStr(" id=");LogHex(request.BufferId);
                LogStr(" found=");LogHex(entry!=NULL);
                LogStr(" busy=");LogHex(entry?entry->Busy:0);
                LogStr(" bytes=");LogHex(entry?entry->Bytes:0);
                LogStr(" required=");
                LogHex(Nvx3dRequiredSubmitBytes(request.Operation));LogStr("\n");
            }
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        if(request.Operation==NVX_3D_SUBMIT_CLEAR_COLOR_TARGET &&
           (!(entry->Usage&NVX_3D_USAGE_COLOR_TARGET) ||
            request.Width!=entry->Width || request.Height!=entry->Height ||
            entry->TileMode>0x70U || !entry->PitchBytes)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        if(request.Operation==NVX_3D_SUBMIT_CLEAR_COLOR_TARGET_DEPTH &&
           (!(entry->Usage&NVX_3D_USAGE_DEPTH_TARGET) ||
            !(entry->Usage&NVX_3D_USAGE_DEPTH_ZF32) ||
            request.Width!=entry->Width || request.Height!=entry->Height ||
            entry->Bytes<=NVX_3D_DEPTH_TARGET_OFFSET)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        if((request.Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET ||
            request.Operation==NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW ||
            Nvx3dIsDynamicDepthDraw(request.Operation)) &&
           (!(entry->Usage&NVX_3D_USAGE_COLOR_TARGET) ||
            request.Width!=entry->Width || request.Height!=entry->Height ||
            request.Reserved[3]!=entry->TileMode || !entry->PitchBytes)) {
            if(Nvx3dIsDynamicDepthDraw(request.Operation)) {
                LogStr("NVX [3D-DYNAMIC]: color metadata rejected id=");
                LogHex(entry->Id);LogStr(" req=");LogHex(request.Width);
                LogStr("x");LogHex(request.Height);LogStr(" tile=");
                LogHex(request.Reserved[3]);LogStr(" entry=");
                LogHex(entry->Width);LogStr("x");LogHex(entry->Height);
                LogStr(" tile=");LogHex(entry->TileMode);
                LogStr(" pitch=");LogHex(entry->PitchBytes);
                LogStr(" usage=");LogHex(entry->Usage);LogStr("\n");
            }
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        entry->Busy=TRUE;saved=*entry;
        if(request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE||
           request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE||
           request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH||
           request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLES||
           request.Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET||
           request.Operation==NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW||
           Nvx3dIsDynamicDepthDraw(request.Operation)) {
            vertexEntry=Nvx3dFindBuffer(engine,vertexBufferId);
            if(!vertexEntry||vertexEntry->Busy||vertexEntry->Bytes<
               (request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH?
                    96U:request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLES?
                    request.Height*24U:
                    Nvx3dIsDynamicDepthDraw(request.Operation)?
                    request.Reserved[0]*32U:
                    (request.Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET||
                     request.Operation==NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW)?
                    request.Reserved[0]*24U:72U)) {
                if(request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH) {
                    LogStr("NVX [3D-DEPTH]: vertex buffer rejected.");
                    LogStr(" id=");LogHex(vertexBufferId);
                    LogStr(" found=");LogHex(vertexEntry!=NULL);
                    LogStr(" busy=");LogHex(vertexEntry?vertexEntry->Busy:0);
                    LogStr(" bytes=");LogHex(vertexEntry?vertexEntry->Bytes:0);
                    LogStr(" needed=0x60\n");
                }
                if(Nvx3dIsDynamicDepthDraw(request.Operation)) {
                    LogStr("NVX [3D-DYNAMIC]: vertex buffer rejected id=");
                    LogHex(vertexBufferId);LogStr(" found=");
                    LogHex(vertexEntry!=NULL);LogStr(" busy=");
                    LogHex(vertexEntry?vertexEntry->Busy:0);LogStr(" bytes=");
                    LogHex(vertexEntry?vertexEntry->Bytes:0);
                    LogStr(" needed=");LogHex(request.Reserved[0]*32U);
                    LogStr("\n");
                }
                entry->Busy=FALSE;Nvx3dUnlockBuffers();
                status=ERROR_INVALID_PARAMETER;break;
            }
            vertexEntry->Busy=TRUE;vertexSaved=*vertexEntry;
        }
        if(Nvx3dIsDynamicDepthDraw(request.Operation)) {
            depthEntry=Nvx3dFindBuffer(engine,depthBufferId);
            if(!depthEntry||depthEntry->Busy||
               !(depthEntry->Usage&NVX_3D_USAGE_DEPTH_TARGET)||
               !(depthEntry->Usage&NVX_3D_USAGE_DEPTH_ZF32)||
               depthEntry->Width!=request.Width||
               depthEntry->Height!=request.Height||
               depthEntry->Bytes<=NVX_3D_DEPTH_TARGET_OFFSET) {
                LogStr("NVX [3D-DYNAMIC]: depth buffer rejected id=");
                LogHex(depthBufferId);LogStr(" found=");
                LogHex(depthEntry!=NULL);LogStr(" busy=");
                LogHex(depthEntry?depthEntry->Busy:0);LogStr(" usage=");
                LogHex(depthEntry?depthEntry->Usage:0);LogStr(" dimensions=");
                LogHex(depthEntry?depthEntry->Width:0);LogStr("x");
                LogHex(depthEntry?depthEntry->Height:0);LogStr(" bytes=");
                LogHex(depthEntry?depthEntry->Bytes:0);LogStr(" pitch=");
                LogHex(depthEntry?depthEntry->PitchBytes:0);LogStr("\n");
                entry->Busy=FALSE;
                if(vertexEntry) vertexEntry->Busy=FALSE;
                Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
            }
            depthEntry->Busy=TRUE;depthSaved=*depthEntry;
        }
        fenceValue=engine->Nvx3dLastFence+1;
        if(!fenceValue||fenceValue>0xffffffffULL) {
            entry->Busy=FALSE;
            if(vertexEntry) vertexEntry->Busy=FALSE;
            if(depthEntry) depthEntry->Busy=FALSE;
            Nvx3dUnlockBuffers();
            status=ERROR_DEVICE_NOT_READY;break;
        }
        engine->Nvx3dLastFence=fenceValue;
        Nvx3dUnlockBuffers();
        if(request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE||
           request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_PRESERVE||
           request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH||
           request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLES) {
            ULONG drawPixels=0,whitePixels=0;
            if(!NvxGspSubmitUserTriangleBuffer(engine,saved.GpuVa,
                    saved.DepthGpuVa,vertexSaved.GpuVa,request.Color,
                    request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLES?
                        request.Height:3U,
                    request.Operation!=NVX_3D_SUBMIT_DRAW_TRIANGLE,
                    request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH,
                    (saved.Usage&NVX_3D_USAGE_DEPTH_METHOD_S8Z24)?
                        NVX_3D_ZT_FORMAT_S8Z24:
                    (saved.Usage&NVX_3D_USAGE_DEPTH_ZF32)?
                        NVX_3D_ZT_FORMAT_ZF32:
                    (saved.Usage&NVX_3D_USAGE_DEPTH_S8Z24)?
                        NVX_3D_ZT_FORMAT_X8Z24:NVX_3D_ZT_FORMAT_Z24S8,
                    fenceValue,
                    &drawPixels,&whitePixels)) {
                if(request.Operation==NVX_3D_SUBMIT_DRAW_TRIANGLE_DEPTH) {
                    LogStr("NVX [3D-DEPTH]: miniport draw submit failed.");
                    LogStr(" status=");LogHex(status);
                    LogStr(" dst=");LogHex(saved.GpuVa);
                    LogStr(" depth=");LogHex(saved.DepthGpuVa);
                    LogStr(" vertex=");LogHex(vertexSaved.GpuVa);
                    LogStr(" fence=");LogHex(fenceValue);LogStr("\n");
                }
                status=ERROR_DEVICE_NOT_READY;
            } else {
                request.Reserved[0]=drawPixels;
                request.Reserved[1]=whitePixels;
                request.FenceValue=fenceValue;
                VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
                statusBlock->Information=sizeof(request);status=NO_ERROR;
                engine->GspGraphicsUserSubmitReady=TRUE;
                engine->GspGraphicsClientTriangleVerified=TRUE;
            }
        } else if(request.Operation==NVX_3D_SUBMIT_CLEAR_COLOR_TARGET_DEPTH) {
            if(!NvxGspSubmitUserColorTargetDepthClear(engine,
                    saved.DepthGpuVa,saved.Bytes-
                    NVX_3D_DEPTH_TARGET_OFFSET,fenceValue)) {
                status=ERROR_DEVICE_NOT_READY;
            } else {
                request.FenceValue=fenceValue;
                VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
                statusBlock->Information=sizeof(request);status=NO_ERROR;
                engine->GspGraphicsUserSubmitReady=TRUE;
            }
        } else if(Nvx3dIsDynamicDepthDraw(request.Operation)) {
            ULONG vertexCount=request.Reserved[0];
            if(!NvxGspSubmitUserColorTargetDepthTriangles(engine,
                    saved.GpuVa,saved.Width,saved.Height,saved.TileMode,
                    depthSaved.DepthGpuVa,depthSaved.PitchBytes,
                    vertexSaved.GpuVa,vertexCount,request.Color,
                    Nvx3dDepthModeForOperation(request.Operation),fenceValue)) {
                LogStr("NVX [3D-DYNAMIC]: C797 submit failed color=");
                LogHex(saved.GpuVa);LogStr(" depth=");LogHex(depthSaved.GpuVa);
                LogStr(" depthPitch=");LogHex(depthSaved.PitchBytes);
                LogStr(" vertex=");LogHex(vertexSaved.GpuVa);
                LogStr(" count=");LogHex(vertexCount);LogStr(" mode=");
                LogHex(Nvx3dDepthModeForOperation(request.Operation));
                LogStr(" fence=");LogHex(fenceValue);LogStr("\n");
                status=ERROR_DEVICE_NOT_READY;
            } else {
                request.Reserved[0]=request.Reserved[1]=request.Reserved[2]=
                    request.Reserved[3]=request.Reserved[4]=request.Reserved[5]=0;
                request.FenceValue=fenceValue;
                VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
                statusBlock->Information=sizeof(request);status=NO_ERROR;
                engine->GspGraphicsUserSubmitReady=TRUE;
                engine->GspGraphicsClientTriangleVerified=TRUE;
            }
        } else if(request.Operation==NVX_3D_SUBMIT_DRAW_COLOR_TARGET ||
                  request.Operation==NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW) {
            ULONG vertexCount=request.Reserved[0];
            if(!NvxGspSubmitUserColorTargetTriangles(engine,saved.GpuVa,
                    saved.Width,saved.Height,saved.TileMode,vertexSaved.GpuVa,
                    vertexCount,request.Color,fenceValue,
                    request.Operation==NVX_3D_SUBMIT_VERIFY_COLOR_TARGET_DRAW)) {
                status=ERROR_DEVICE_NOT_READY;
            } else {
                request.Reserved[0]=request.Reserved[1]=
                    request.Reserved[2]=request.Reserved[3]=0;
                request.FenceValue=fenceValue;
                VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
                statusBlock->Information=sizeof(request);status=NO_ERROR;
                engine->GspGraphicsUserSubmitReady=TRUE;
                engine->GspGraphicsClientTriangleVerified=TRUE;
            }
        } else if(request.Operation==NVX_3D_SUBMIT_CLEAR_DEPTH) {
            if(!NvxGspSubmitUserDepthClear(engine,saved.DepthGpuVa,
                    (saved.Usage&NVX_3D_USAGE_DEPTH_ZF32)!=0,fenceValue)) {
                LogStr("NVX [3D-DEPTH]: miniport clear submit failed.");
                LogStr(" depth=");LogHex(saved.DepthGpuVa);
                LogStr(" bytes=");LogHex(saved.Bytes);
                LogStr(" usage=");LogHex(saved.Usage);
                LogStr(" fence=");LogHex(fenceValue);LogStr("\n");
                status=ERROR_DEVICE_NOT_READY;
            } else {
                request.FenceValue=fenceValue;
                VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
                statusBlock->Information=sizeof(request);status=NO_ERROR;
                engine->GspGraphicsUserSubmitReady=TRUE;
            }
        } else if(request.Operation==NVX_3D_SUBMIT_TEST_TRIANGLE) {
            ULONG greenPixels=0,whitePixels=0;
            if(!NvxGspSubmitUserTriangle(engine,saved.GpuVa,fenceValue,
                                          &greenPixels,&whitePixels)) {
                status=ERROR_DEVICE_NOT_READY;
            } else {
                request.Reserved[0]=greenPixels;
                request.Reserved[1]=whitePixels;
                request.FenceValue=fenceValue;
                VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
                statusBlock->Information=sizeof(request);status=NO_ERROR;
                engine->GspGraphicsUserSubmitReady=TRUE;
            }
        } else if(request.Operation==NVX_3D_SUBMIT_CLEAR_COLOR_TARGET&&
                  engine->OpenRmLifecycleState&&saved.RmMemoryHandle&&
                  request.ClientToken&&
                  Nvx3dEnsureClientGraphicsChannel(engine,request.ClientToken)&&
                  NvxGspSubmitClientColorTargetClear(engine,request.ClientToken,
                      saved.GpuVa,saved.Bytes,saved.Width,saved.Height,
                      saved.TileMode,request.Color,fenceValue)) {
            /* OpenRM: clear on the client's own channel so the fence is
               owned by that channel and the target is in its VA space. */
            request.Reserved[0]=0;
            request.FenceValue=fenceValue;
            VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
            statusBlock->Information=sizeof(request);status=NO_ERROR;
            engine->GspGraphicsUserSubmitReady=TRUE;
        } else if(request.Operation==NVX_3D_SUBMIT_CLEAR_COLOR_TARGET) {
            ULONG matchingSamples=0;
            if(!NvxGspSubmitUserColorTargetClear(engine,saved.GpuVa,
                    saved.Width,saved.Height,saved.TileMode,request.Color,
                    fenceValue,&matchingSamples)) {
                status=ERROR_DEVICE_NOT_READY;
            } else {
                request.Reserved[0]=matchingSamples;
                request.FenceValue=fenceValue;
                VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
                statusBlock->Information=sizeof(request);status=NO_ERROR;
                engine->GspGraphicsUserSubmitReady=TRUE;
            }
        } else if(engine->OpenRmLifecycleState&&saved.RmMemoryHandle&&
                  request.ClientToken&&
                  Nvx3dEnsureClientGraphicsChannel(engine,request.ClientToken)&&
                  NvxGspSubmitClientUserClear(engine,request.ClientToken,
                      saved.GpuVa,saved.Bytes,request.Color,fenceValue)) {
            /* Executed on the client's own channel (its VA space); verify
               through a CPU map of the RM allocation. */
            NVOS33_PARAMETERS mapCpu;
            ULONG matchingPixels=0;
            if(Nvx3dMapBufferForRead(engine,&saved,0,saved.Bytes<0x1000U?
                                     saved.Bytes:0x1000U,&mapCpu)) {
                matchingPixels=NvxGspCountUserClearPixels(
                    (const volatile UCHAR *)(ULONG_PTR)mapCpu.pLinearAddress,
                    request.Color);
                Nvx3dUnmapBufferForRead(&saved,&mapCpu);
            } else {
                LogStr("NVX [3D-SUBMIT]: clear verify map failed st=");
                LogHex(mapCpu.status);LogStr("\n");
            }
            if(matchingPixels!=1024U) {
                LogStr("NVX [3D-SUBMIT]: client-channel clear matched=");
                LogHex(matchingPixels);LogStr("\n");
            }
            request.Reserved[0]=matchingPixels;
            request.FenceValue=fenceValue;
            VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
            statusBlock->Information=sizeof(request);status=NO_ERROR;
            engine->GspGraphicsUserSubmitReady=TRUE;
        } else {
            ULONG matchingPixels=0;
            ULONG64 clearVa=saved.GpuVa;
            /* The OpenRM clear runs on the kernel boot channel, whose VA space
               is not the client's: address the buffer through its kernel
               alias (as PRESENT_COPY does), or the clear lands elsewhere. */
            if(engine->OpenRmLifecycleState&&saved.RmApiOwned&&
               !Nvx3dEnsureKernelGartAlias(engine,&saved,&clearVa)) {
                LogStr("NVX [3D-SUBMIT]: no kernel alias for clear id=");
                LogHex(saved.Id);LogStr("\n");
                clearVa=0;
            }
            if(!clearVa||!NvxGspSubmitUserClear(engine,clearVa,request.Color,
                                      fenceValue,&matchingPixels)) {
                status=ERROR_DEVICE_NOT_READY;
            } else {
                request.Reserved[0]=matchingPixels;
                request.FenceValue=fenceValue;
                VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
                statusBlock->Information=sizeof(request);status=NO_ERROR;
                engine->GspGraphicsUserSubmitReady=TRUE;
            }
        }
        if(Nvx3dLockBuffers()) {
            if(status==NO_ERROR&&request.ClientToken) {
                engine->Nvx3dLastSubmitToken=request.RequestToken;
                engine->Nvx3dLastSubmitClientToken=request.ClientToken;
                VideoPortMoveMemory(engine->Nvx3dLastSubmitReply,&request,
                                    sizeof(request));
            }
            entry=Nvx3dFindBuffer(engine,saved.Id);
            if(entry) entry->Busy=FALSE;
            if(vertexBufferId) {
                vertexEntry=Nvx3dFindBuffer(engine,vertexBufferId);
                if(vertexEntry) vertexEntry->Busy=FALSE;
            }
            if(depthBufferId) {
                depthEntry=Nvx3dFindBuffer(engine,depthBufferId);
                if(depthEntry) depthEntry->Busy=FALSE;
            }
            Nvx3dUnlockBuffers();
        }
        break;
    }

    case IOCTL_NVX_3D_WAIT_FENCE: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_WAIT_FENCE request;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!Nvx3dValidateWait(&request)) {status=ERROR_INVALID_PARAMETER;break;}
        if(!NvxGspWaitUserFence(engine,request.FenceValue,request.TimeoutMs)) {
#ifdef NVX_OPENRM_OS_WIN98
            {
                static ULONG wfLog=0;
                if(request.TimeoutMs&&wfLog++<40U&&engine) {
                    ULONG sl=(ULONG)(request.FenceValue%NVX_3D_FENCE_TRACK_SLOTS);
                    LogStr("NVX [WAITFENCE-FAIL]: fence=");LogHex(request.FenceValue);
                    LogStr(" timeout=");LogHex(request.TimeoutMs);
                    LogStr(" last=");LogHex(engine->Nvx3dLastFence);
                    LogStr(" slotSeq=");LogHex(engine->Nvx3dFenceSequence[sl]);
                    LogStr(" slotOwner=");LogHex(engine->Nvx3dFenceOwner[sl]);
                    LogStr("\n");
                }
            }
#endif
            status=ERROR_DEVICE_NOT_READY;break;
        }
        Nvx3dReapPendingBatches(engine);
        request.Status=0;
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
        statusBlock->Information=sizeof(request);status=NO_ERROR;
        break;
    }

    /* NVK-style raw submit. Pushbuffers are already in the client's GPU VA
     * space, so this only validates framing/ranges and appends GPFIFO entries;
     * the validated NVC0 batch path above is unchanged. */
    case IOCTL_NVX_3D_SHARED_COPY: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_SHARED_COPY request;
        NVX_3D_USER_BUFFER_ENTRY src,dst;
        PNVX_3D_USER_BUFFER_ENTRY se,de;
        NVX_GPU_COPY_RECT rect;
        ULONG64 srcVa=0,dstVa=0,fence=0,bytes;
        ULONG pendingSlot=0,copySlot=0;
        BOOLEAN reserved,copied=FALSE;
        if(!RequestPacket->InputBuffer||RequestPacket->OutputBufferLength||
           RequestPacket->InputBufferLength!=sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!Nvx3dValidateSharedCopy(&request)) {status=ERROR_INVALID_PARAMETER;break;}
        bytes=(ULONG64)request.BytesPerLine*request.Lines;
        if(engine) Nvx3dReapPendingCopies(engine);
        if(!engine||!engine->GspCopyVerified||engine->GspChannelFaulted||
           !engine->OpenRmLifecycleState||!Nvx3dLockBuffers()) {
            status=ERROR_NOT_SUPPORTED;break;
        }
        se=Nvx3dFindBuffer(engine,request.SrcBufferId);
        de=Nvx3dFindBuffer(engine,request.DstBufferId);
        if(!se||!de||se->Busy||de->Busy||
           se->ClientToken!=request.SrcToken||de->ClientToken!=request.DstToken||
           se->Usage!=NVX_3D_USAGE_GART_BUFFER||de->Usage!=NVX_3D_USAGE_GART_BUFFER||
           !se->RmApiOwned||!de->RmApiOwned||bytes>se->Bytes||bytes>de->Bytes) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        se->Busy=TRUE;de->Busy=TRUE;src=*se;dst=*de;
        Nvx3dUnlockBuffers();
        reserved=Nvx3dEnsureKernelGartAlias(engine,&src,&srcVa)&&srcVa&&
                 Nvx3dEnsureKernelGartAlias(engine,&dst,&dstVa)&&dstVa&&
                 Nvx3dReservePendingCopy(engine,src.Id,src.ClientToken,&pendingSlot,&copySlot);
        if(reserved) {
            rect.SrcVa=srcVa;rect.DstVa=dstVa;
            rect.SrcPitch=request.BytesPerLine;rect.DstPitch=request.BytesPerLine;
            rect.BytesPerLine=request.BytesPerLine;rect.LineCount=request.Lines;
            copied=NvxGspSubmitCopyRectsAsync(engine,&rect,1,copySlot,&fence);
        }
        if(Nvx3dLockBuffers()) {
            de=Nvx3dFindBuffer(engine,dst.Id);
            if(de&&de->Busy&&de->GpuVa==dst.GpuVa) de->Busy=FALSE;
            se=Nvx3dFindBuffer(engine,src.Id);
            if(se&&se->Busy&&se->GpuVa==src.GpuVa) {
                se->Busy=FALSE;
                if(copied) {
                    NVX_3D_PENDING_COPY *pending=&engine->Nvx3dPendingCopies[pendingSlot];
                    se->CopyRefs++;se->CopySlot=copySlot;se->CopyFence=fence;
                    pending->FenceValue=fence;
                    __sync_synchronize();pending->State=2U;
                }
            }
            Nvx3dUnlockBuffers();
        }
        if(reserved&&!copied) Nvx3dCancelPendingCopy(engine,pendingSlot,copySlot);
        /* The caller reuses the source (and samples the destination) as soon as this returns. */
        if(copied&&Nvx3dWaitBufferCopy(engine,src.Id,src.ClientToken)) status=NO_ERROR;
        else status=ERROR_DEVICE_NOT_READY;
        statusBlock->Information=status==NO_ERROR?RequestPacket->InputBufferLength:0;
        break;
    }
    case IOCTL_NVX_3D_IMPORT_RM: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_IMPORT_RM request;
        NVX_OPENRM_CLIENT_HANDLES rmClient;
        NVOS33_PARAMETERS mapCpu;
        PNVX_3D_USER_BUFFER_ENTRY entry;
        ULONG i,slot=NVX_3D_USER_BUFFER_SLOTS;
        ULONG64 id;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!engine||!engine->OpenRmLifecycleState||
           !Nvx3dValidateImportRm(&request)||!Nvx3dLockBuffers()) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(!Nvx3dClientAcceptsWorkLocked(engine,request.ClientToken)||
           !Nvx3dGetOpenRmClientLocked(engine,request.ClientToken,&rmClient)) {
            Nvx3dUnlockBuffers();status=ERROR_INVALID_PARAMETER;break;
        }
        for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++)
            if(!engine->Nvx3dBuffers[i].Id) {slot=i;break;}
        if(slot==NVX_3D_USER_BUFFER_SLOTS) {
            Nvx3dUnlockBuffers();status=ERROR_NOT_ENOUGH_MEMORY;break;
        }
        id=++engine->Nvx3dNextBufferId;
        if(!id) id=++engine->Nvx3dNextBufferId;
        entry=&engine->Nvx3dBuffers[slot];
        VideoPortZeroMemory(entry,sizeof(*entry));
        entry->Id=id;entry->Busy=TRUE; /* reserve the slot */
        Nvx3dUnlockBuffers();

        /* Kernel CPU view through the owning session client: the present
           path samples pixels from SystemVirtual. The RM object stays the
           client's; the CE alias is made lazily by PRESENT_BATCH. */
        VideoPortZeroMemory(&mapCpu,sizeof(mapCpu));
        mapCpu.hClient=rmClient.Client;mapCpu.hDevice=rmClient.Device;
        mapCpu.hMemory=request.RmMemory;mapCpu.length=request.Bytes;
        if(!Nvx3dMapOpenRmMemoryKernel(&mapCpu)) {
            LogStr("NVX [3D-IMPORT]: CPU map failed st=");LogHex(mapCpu.status);
            LogStr(" mem=");LogHex(request.RmMemory);LogStr("\n");
            if(Nvx3dLockBuffers()) {
                entry=Nvx3dFindBuffer(engine,id);
                if(entry) VideoPortZeroMemory(entry,sizeof(*entry));
                Nvx3dUnlockBuffers();
            }
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(!Nvx3dLockBuffers()) {status=ERROR_DEVICE_NOT_READY;break;}
        entry=Nvx3dFindBuffer(engine,id);
        if(!entry) {Nvx3dUnlockBuffers();status=ERROR_DEVICE_NOT_READY;break;}
        entry->Bytes=request.Bytes;
        entry->Usage=NVX_3D_USAGE_GART_BUFFER;
        entry->RequestUsage=NVX_3D_USAGE_GART_BUFFER;
        entry->Alignment=0x10000U;
        entry->RmMemoryHandle=request.RmMemory;
        entry->RmApiOwned=TRUE;
        entry->RmImported=TRUE;
        entry->RmMemoryRegistered=TRUE;
        entry->GpuVa=request.GpuVa?request.GpuVa:0x1000ULL; /* client VA, informational */
        entry->RmGpuVa=request.GpuVa;
        entry->SystemVirtual=(PVOID)(ULONG_PTR)mapCpu.pLinearAddress;
        entry->ClientToken=request.ClientToken;
        entry->Busy=FALSE;
        Nvx3dUnlockBuffers();
        {
            static ULONG s_importLog;
            if(s_importLog++<8U) {
                LogStr("NVX [3D-IMPORT]: id=");LogHex(id);
                LogStr(" mem=");LogHex(request.RmMemory);
                LogStr(" bytes=");LogHex(request.Bytes);LogStr("\n");
            }
        }
        request.BufferId=id;
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
        statusBlock->Information=sizeof(request);status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_3D_NVK_EXEC: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_NVK_EXEC header;
        NVX_3D_NVK_EXEC_RESULT result;
        NVX_3D_NVK_EXEC_ENTRY entries[NVX_3D_NVK_MAX_ENTRIES];
        NVX_GR_CLIENT_CHANNEL *channel=NULL;
        uint32_t requiredBytes;
        ULONG64 fenceValue=0;
        ULONG retry;
        BOOLEAN reserved=FALSE,submitted;
        status=ERROR_DEVICE_NOT_READY;
        if(engine&&engine->OpenRmLifecycleState&&!engine->OpenRmGpuStateReady) {
            LogStr("NVX [NVK-EXEC]: OpenRM GPU state is not loaded.\n");
            break;
        }
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength<sizeof(header)||
           RequestPacket->InputBufferLength>sizeof(header)+
               NVX_3D_NVK_MAX_ENTRIES*sizeof(NVX_3D_NVK_EXEC_ENTRY)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(result)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&header,RequestPacket->InputBuffer,sizeof(header));
        if(!Nvx3dNvkExecRequiredBytes(&header,&requiredBytes)||
           requiredBytes!=RequestPacket->InputBufferLength) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(entries,
            (PUCHAR)RequestPacket->InputBuffer+sizeof(header),
            header.Count*sizeof(NVX_3D_NVK_EXEC_ENTRY));
        if(!Nvx3dValidateNvkExecEntries(entries,header.Count)||!engine) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        /* Same client-reservation protocol as SUBMIT_BATCH; concurrent NVK
         * queues share one channel, so wait (bounded) instead of failing. */
        for(retry=0;retry<2000U;retry++) {
            if(!Nvx3dLockBuffers()) {status=ERROR_INVALID_PARAMETER;break;}
            channel=NvxGspFindClientChannel(engine,header.ClientToken);
            if(!Nvx3dClientAcceptsWorkLocked(engine,header.ClientToken)||
               !channel||!channel->Ready||channel->Faulted||
               !channel->OpenRmObjects) {
                LogStr("NVX [NVK-EXEC]: client rejected accepts=");
                LogHex(Nvx3dClientAcceptsWorkLocked(engine,header.ClientToken));
                LogStr(" ch=");LogHex(channel?1U:0U);
                LogStr(" ready=");LogHex(channel?channel->Ready:0U);
                LogStr(" faulted=");LogHex(channel?channel->Faulted:0U);
                LogStr(" openrm=");LogHex(channel?channel->OpenRmObjects:0U);
                LogStr("\n");
                Nvx3dUnlockBuffers();status=ERROR_DEVICE_NOT_READY;channel=NULL;
                break;
            }
            if(!channel->Submitting) {
                channel->Submitting=TRUE;reserved=TRUE;
                Nvx3dUnlockBuffers();
                break;
            }
            Nvx3dUnlockBuffers();
            status=ERROR_BUSY;
            VideoPortStallExecution(50U);
        }
        if(!reserved) {LogStr("NVX [NVK-EXEC]: not reserved status=");LogHex(status);LogStr("\n");break;}
        submitted=NvxGspSubmitNvkExec(engine,header.ClientToken,entries,
                                      header.Count,&fenceValue);
        if(Nvx3dLockBuffers()) {
            channel->Submitting=FALSE;
            Nvx3dUnlockBuffers();
        }
        if(!submitted) {status=ERROR_DEVICE_NOT_READY;break;}
        result.Size=sizeof(result);
        result.Version=NVX_3D_ABI_VERSION;
        result.FenceValue=fenceValue;
        result.CompletedFence=channel->CompletedFence;
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&result,sizeof(result));
        statusBlock->Information=sizeof(result);status=NO_ERROR;
        break;
    }

    case IOCTL_NVX_3D_NVK_WAIT: {
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        NVX_3D_NVK_WAIT request;
        NVX_GR_CLIENT_CHANNEL *channel;
        ULONG fenceSlot;
        BOOLEAN retired=FALSE,tracked=FALSE;
        if(!RequestPacket->InputBuffer||
           RequestPacket->InputBufferLength!=sizeof(request)||
           !RequestPacket->OutputBuffer||
           RequestPacket->OutputBufferLength<sizeof(request)) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        VideoPortMoveMemory(&request,RequestPacket->InputBuffer,sizeof(request));
        if(!engine||!Nvx3dValidateNvkWait(&request)||!Nvx3dLockBuffers()) {
            status=ERROR_INVALID_PARAMETER;break;
        }
        fenceSlot=(ULONG)(request.FenceValue%NVX_3D_FENCE_TRACK_SLOTS);
        channel=NvxGspFindClientChannel(engine,request.ClientToken);
        if(Nvx3dClientSessionActiveLocked(engine,request.ClientToken)&&channel) {
            /* A fence the channel already retired may have lost its tracking
             * slot to a newer fence; per-channel completion is monotonic. */
            retired=channel->CompletedFence>=request.FenceValue;
            tracked=engine->Nvx3dFenceSequence[fenceSlot]==request.FenceValue&&
                    engine->Nvx3dFenceOwner[fenceSlot]==request.ClientToken;
            /* Another client may have taken the slot record. This channel's
             * own semaphore page still shows whether the fence completed. */
            if(!retired&&!tracked&&channel->Virtual&&
               request.FenceValue<=channel->LastFence&&
               ((volatile ULONG *)((PUCHAR)channel->Virtual+0x5000))[fenceSlot]==
                   (ULONG)request.FenceValue) {
                channel->CompletedFence=request.FenceValue;
                retired=TRUE;
            }
        }
        Nvx3dUnlockBuffers();
        if(!retired&&!tracked) {
            static ULONG s_nvkWaitRejectLogs;
            if(s_nvkWaitRejectLogs<16U) {
                s_nvkWaitRejectLogs++;
                LogStr("NVX [NVK-WAIT]: rejected fence=");LogHex(request.FenceValue);
                LogStr(" completed=");LogHex(channel?channel->CompletedFence:0);
                LogStr(" last=");LogHex(channel?channel->LastFence:0);
                LogStr(" slotSeq=");LogHex(engine->Nvx3dFenceSequence[fenceSlot]);
                LogStr(" slotOwner=");LogHex(engine->Nvx3dFenceOwner[fenceSlot]);
                LogStr(" token=");LogHex(request.ClientToken);LogStr("\n");
            }
            status=ERROR_INVALID_PARAMETER;break;
        }
        if(!retired&&
           !NvxGspWaitUserFence(engine,request.FenceValue,request.TimeoutMs)) {
            static ULONG s_nvkWaitFailLogs;
            /* A stall is one client still waiting on the same fence seconds
             * later, mostly through polls (TimeoutMs=0). Tracked per client:
             * another client's progress (the compositor) must not reset it. */
            static struct { ULONG64 token,fence,since,seen; BOOLEAN hit; } s_stall[32];
            LARGE_INTEGER nowTicks,hz;
            ULONG k,pick=0;
            BOOLEAN stalled=FALSE;
            /* Not declared by the video miniport headers. */
            extern LARGE_INTEGER NTAPI KeQueryPerformanceCounter(LARGE_INTEGER *);
            nowTicks=KeQueryPerformanceCounter(&hz);
            /* One entry per client and fence; the least recently polled
             * entry is replaced. */
            for(k=0;k<32U;k++) {
                if(s_stall[k].token==request.ClientToken&&
                   s_stall[k].fence==request.FenceValue) {pick=k;break;}
                if(s_stall[k].seen<s_stall[pick].seen) pick=k;
            }
            s_stall[pick].seen=(ULONG64)nowTicks.QuadPart;
            if(s_stall[pick].token!=request.ClientToken||
               s_stall[pick].fence!=request.FenceValue) {
                s_stall[pick].token=request.ClientToken;
                s_stall[pick].fence=request.FenceValue;
                s_stall[pick].since=(ULONG64)nowTicks.QuadPart;
                s_stall[pick].hit=FALSE;
            } else if(!s_stall[pick].hit&&hz.QuadPart&&
                      (ULONG64)nowTicks.QuadPart-s_stall[pick].since>
                          3ULL*(ULONG64)hz.QuadPart) {
                s_stall[pick].hit=stalled=TRUE;
            }
            if(stalled&&s_nvkWaitFailLogs<8U&&channel&&
               channel->Virtual&&channel->UserdOffset) {
                volatile ULONG *userd=(volatile ULONG *)
                    (channel->UserdMapping?channel->UserdMapping:
                     ((PUCHAR)channel->Virtual+channel->UserdOffset));
                s_nvkWaitFailLogs++;
                LogStr("NVX [NVK-WAIT]: timeout fence=");LogHex(request.FenceValue);
                LogStr(" ms=");LogHex(request.TimeoutMs);
                LogStr(" observed=");LogHex(((volatile ULONG *)((PUCHAR)
                    channel->Virtual+0x5000+fenceSlot*sizeof(ULONG)))[0]);
                LogStr(" completed=");LogHex(channel->CompletedFence);
                LogStr(" last=");LogHex(channel->LastFence);
                LogStr(" put=");LogHex(channel->Put);
                LogStr(" gpGet=");LogHex(userd[NVX_RM_USERD_GP_GET_OFFSET/4]);
                LogStr(" gpPut=");LogHex(userd[NVX_RM_USERD_GP_PUT_OFFSET/4]);
                LogStr(" faulted=");LogHex(channel->Faulted);LogStr("\n");
                {
                    volatile ULONG *page=(volatile ULONG *)
                        ((PUCHAR)channel->Virtual+0x5000);
                    ULONG k;
                    LogStr("NVX [NVK-WAIT]: sempage slot=");LogHex(fenceSlot);
                    for(k=0;k<6U;k++){LogStr(" ");LogHex(page[(fenceSlot+
                        NVX_3D_FENCE_TRACK_SLOTS-4U+k)%NVX_3D_FENCE_TRACK_SLOTS]);}
                    LogStr("\n");
                }
                {
                    ULONG i,g=userd[NVX_RM_USERD_GP_GET_OFFSET/4];
                    volatile ULONG *fifo=(volatile ULONG *)((PUCHAR)channel->Virtual+0x9000);
                    if(engine->Bar0MmioVirtual&&engine->Bar0Length>=0x401000UL) {
                        static const ULONG regs[]={0x400700UL,0x400100UL,0x400108UL,
                            0x002100UL,0x100E2CUL,0x100E30UL,0x100E34UL,0x100E60UL,
                            0x100A2CUL,0x100A30UL,0x120000UL,0x002200UL,
                            /* PGRAPH trapped method/data and FE HWW ESR */
                            0x400704UL,0x400708UL,0x40070CUL,0x400110UL,0x404000UL,0x404600UL};
                        LogStr("NVX [NVK-WAIT]: regs");
                        for(i=0;i<sizeof(regs)/sizeof(regs[0]);i++){
                            LogStr(" ");LogHex(regs[i]);LogStr("=");
                            LogHex(VideoPortReadRegisterUlong((PULONG)((PUCHAR)engine->Bar0MmioVirtual+regs[i])));
                        }
                        LogStr("\n");
                    }
                    {
                        volatile ULONG *nt=(volatile ULONG *)((PUCHAR)channel->Virtual+0xE000);
                        LogStr("NVX [NVK-WAIT]: errnotif");
                        for(i=0;i<16U;i++){LogStr(" ");LogHex(nt[i]);}
                        LogStr("\n");
                    }
                    {
                        extern void nvx_openrm_drain_gsp_events(void);
                        static BOOLEAN drained;
                        if(!drained){drained=TRUE;nvx_openrm_drain_gsp_events();}
                    }
                    LogStr("NVX [NVK-WAIT]: userd:");
                    for(i=0;i<0x20U;i++){LogStr(" ");LogHex(userd[i]);}
                    LogStr("\n");
                    for(i=0;i<4U;i++){
                        ULONG idx=(g+i)&0x1FFU;
                        LogStr("NVX [NVK-WAIT]: gpfifo[");LogHex(idx);LogStr("]=");
                        LogHex(fifo[idx*2+1]);LogStr(":");LogHex(fifo[idx*2]);LogStr("\n");
                    }
                }
            }
            status=ERROR_DEVICE_NOT_READY;break;
        }
        request.Status=0;
        VideoPortMoveMemory(RequestPacket->OutputBuffer,&request,sizeof(request));
        statusBlock->Information=sizeof(request);status=NO_ERROR;
        break;
    }


    case IOCTL_NVX_GET_LOG: {
#ifndef __VXDKERNEL__
        ULONG maxBytes = RequestPacket->OutputBufferLength;
        PUCHAR outBuf = (PUCHAR)RequestPacket->OutputBuffer;
        ULONG count = 0;
        ULONG64 end;
        if (!outBuf || !maxBytes) {
            status = ERROR_INVALID_PARAMETER;
            break;
        }
#if NVX_TRACE_FUNCTIONS
        /* Include the most recent runtime RM/NVKMS/miniport call path in a
         * requested diagnostic log snapshot. */
        NvxDumpFunctionTrace();
#endif
        end = __sync_fetch_and_add(&g_LogWriteSequence, 0);
        if (end - g_LogReadSequence > NVX_LOG_RING_BYTES) {
            g_LogReadSequence = end - NVX_LOG_RING_BYTES;
        }
        count = (ULONG)(end - g_LogReadSequence);
        if (count > maxBytes) count = maxBytes;
        for (ULONG i = 0; i < count; i++) {
            outBuf[i] = g_LogRing[(g_LogReadSequence + i) % NVX_LOG_RING_BYTES];
        }
        g_LogReadSequence += count;
        statusBlock->Information = count;
        status = NO_ERROR;
#else
        status = ERROR_INVALID_FUNCTION;
#endif
        break;
    }

    case IOCTL_NVX_ACCEL_UPLOAD: {
        PNVX_ACCEL_UPLOAD_PARAMS params=(PNVX_ACCEL_UPLOAD_PARAMS)RequestPacket->InputBuffer;
        PNVX_DEVICE_EXTENSION engine=devExt->IsSecondaryDisplay?
            (PNVX_DEVICE_EXTENSION)devExt->PrimaryDeviceExtension:devExt;
        static ULONG s_uploadKinds[4]={0,0,0,0};
        ULONG headerBytes=FIELD_OFFSET(NVX_ACCEL_UPLOAD_PARAMS,Data);
        ULONG required;
        ULONG nonzeroPixels=0, pixelTransitions=0, payloadHash=2166136261UL;
        if(!params||RequestPacket->InputBufferLength<headerBytes) {
            status=ERROR_INVALID_PARAMETER;
            break;
        }
        if(params->Reserved>NVX_UPLOAD_KIND_TEXTOUT||
           params->Bytes==0||params->Bytes>GSP_UPLOAD_MAX_BYTES||
           params->Bytes>((ULONG)~0U)-headerBytes) {
            status=ERROR_INVALID_PARAMETER;
            break;
        }
        required=headerBytes+params->Bytes;
        if(RequestPacket->InputBufferLength!=required||!engine||
           (!engine->GspCopyVerified&&!engine->OpenRmLifecycleState)||
           devExt->CurrentModeIndex>=devExt->NumModes) {
            status=ERROR_NOT_SUPPORTED;
            break;
        }
        {
            ULONG64 base=engine->GspVramGpuVa+(devExt->IsSecondaryDisplay?0x2000000ULL:0ULL);
            ULONG64 surfaceBytes=(ULONG64)devExt->Modes[devExt->CurrentModeIndex].ScreenStride*
                devExt->Modes[devExt->CurrentModeIndex].VisScreenHeight;
            if(params->DstGpuVa<base || params->DstGpuVa-base>surfaceBytes ||
               params->Bytes>surfaceBytes-(params->DstGpuVa-base)) {
                status=ERROR_INVALID_PARAMETER;break;
            }
        }
        if(params->Reserved==NVX_UPLOAD_KIND_TEXTOUT) {
            ULONG i, previous=0;
            for(i=0;i<params->Bytes;i++) {
                payloadHash^=params->Data[i];
                payloadHash*=16777619UL;
            }
            for(i=0;i+sizeof(ULONG)<=params->Bytes;i+=sizeof(ULONG)) {
                ULONG pixel=((PULONG)params->Data)[i/sizeof(ULONG)];
                if(pixel!=0) nonzeroPixels++;
                if(i&&pixel!=previous) pixelTransitions++;
                previous=pixel;
            }
        }
        if(engine->OpenRmLifecycleState ?
           /* OpenRM: the upload is a CPU copy through the RM scanout mapping
            * (same backend as SCANOUT_UPLOAD); CE handles fills and copies. */
           nvx_openrm_copy_scanout(engine,devExt->IsSecondaryDisplay?1U:0U,
               (ULONG)(params->DstGpuVa-(engine->GspVramGpuVa+
                   (devExt->IsSecondaryDisplay?0x2000000ULL:0ULL))),
               params->Data,params->Bytes) :
           NvxGspUpload(engine,params->DstGpuVa,params->Data,params->Bytes)) {
            status=NO_ERROR;
            statusBlock->Information=required;
            s_uploadKinds[params->Reserved]++;
            if ((s_uploadKinds[params->Reserved] <= 5) || (s_uploadKinds[params->Reserved] % 10000 == 0)) {
                LogStr("NVX [ACCEL]: secondary=");LogHex(devExt->IsSecondaryDisplay);
                LogStr(" GPU Upload kind=");LogHex(params->Reserved);
                LogStr(" #");LogHex(s_uploadKinds[params->Reserved]);
                LogStr(" dst=");LogHex(params->DstGpuVa);
                LogStr(" bytes=");LogHex(params->Bytes);
                if(params->Reserved==NVX_UPLOAD_KIND_TEXTOUT) {
                    LogStr(" nonzeroPixels=");LogHex(nonzeroPixels);
                    LogStr(" transitions=");LogHex(pixelTransitions);
                    LogStr(" hash=");LogHex(payloadHash);
                }
                LogStr("\n");
            }
        } else {
            status=ERROR_DEVICE_NOT_READY;
        }
        break;
    }
#endif /* !NVX_NT31 */

    default:
        status = ERROR_INVALID_FUNCTION;
        break;
    }

#if NVX_TRACE_FUNCTIONS
    if (status != NO_ERROR) {
        NvxDumpFunctionTrace();
        NvxLogFlush();
    }
#endif
#ifdef NVX_OPENRM_OS_WIN98
    if (status != NO_ERROR && RequestPacket->IoControlCode != IOCTL_NVX_3D_WAIT_FENCE &&
        RequestPacket->IoControlCode != IOCTL_NVX_3D_NVK_WAIT) {
        static ULONG ioFailLog=0;
        if (ioFailLog++ < 80U) {
            LogStr("NVX [IOCTL-FAIL]: code=");LogHex(RequestPacket->IoControlCode);
            LogStr(" status=");LogHex(status);
            LogStr(" in=");LogHex(RequestPacket->InputBufferLength);
            LogStr(" out=");LogHex(RequestPacket->OutputBufferLength);LogStr("\n");
        }
    }
#endif
    statusBlock->Status = status;
    return TRUE;
}

typedef LONG NTSTATUS;
#ifdef _WIN64
typedef NTSTATUS (*PDRIVER_ADD_DEVICE)(PVOID DriverObject, PVOID PhysicalDeviceObject);
typedef NTSTATUS (*PDRIVER_DISPATCH)(PVOID DeviceObject, PVOID Irp);
#else
typedef NTSTATUS (__stdcall *PDRIVER_ADD_DEVICE)(PVOID DriverObject, PVOID PhysicalDeviceObject);
typedef NTSTATUS (__stdcall *PDRIVER_DISPATCH)(PVOID DeviceObject, PVOID Irp);
#endif

static PDRIVER_ADD_DEVICE RealAddDevice = NULL;
static PDRIVER_DISPATCH RealPnpDispatch = NULL;
static PDRIVER_DISPATCH RealPowerDispatch = NULL;

#ifdef _WIN64
static NTSTATUS HookedAddDevice(PVOID DriverObject, PVOID PhysicalDeviceObject) {
#else
static NTSTATUS __stdcall HookedAddDevice(PVOID DriverObject, PVOID PhysicalDeviceObject) {
#endif
    LogStr("NVX: HookedAddDevice called! DrvObj=");
    LogHex((unsigned long long)DriverObject);
    LogStr(" PDO=");
    LogHex((unsigned long long)PhysicalDeviceObject);
    LogStr("\n");

    NTSTATUS status = RealAddDevice(DriverObject, PhysicalDeviceObject);

    LogStr("NVX: RealAddDevice returned: ");
    LogHex((unsigned long long)status);
    LogStr("\n");
    return status;
}

#ifdef _WIN64
static NTSTATUS HookedPnpDispatch(PVOID DeviceObject, PVOID Irp) {
    unsigned char *irpBytes = (unsigned char *)Irp;
    unsigned char **stackLocationPtr = (unsigned char **)(irpBytes + 0xb8);
#else
static NTSTATUS __stdcall HookedPnpDispatch(PVOID DeviceObject, PVOID Irp) {
    unsigned char *irpBytes = (unsigned char *)Irp;
    unsigned char **stackLocationPtr = (unsigned char **)(irpBytes + 0x60);
#endif
    unsigned char *stack = *stackLocationPtr;
    unsigned char major = stack ? stack[0] : 0xFF;
    unsigned char minor = stack ? stack[1] : 0xFF;

    LogStr("NVX: HookedPnpDispatch! Major=");
    LogHex(major);
    LogStr(" Minor=");
    LogHex(minor);
    LogStr(" DevObj=");
    LogHex((unsigned long long)DeviceObject);
    LogStr("\n");

    NTSTATUS status = RealPnpDispatch(DeviceObject, Irp);

    LogStr("NVX: RealPnpDispatch Major=");
    LogHex(major);
    LogStr(" Minor=");
    LogHex(minor);
    LogStr(" returned: ");
    LogHex((unsigned long long)status);
    LogStr("\n");
    NvxLogFlush();
    return status;
}

#ifdef _WIN64
static NTSTATUS HookedPowerDispatch(PVOID DeviceObject, PVOID Irp) {
#else
static NTSTATUS __stdcall HookedPowerDispatch(PVOID DeviceObject, PVOID Irp) {
#endif
    LogStr("NVX: HookedPowerDispatch!\n");
    {
        /* ACPI power-off / restart reach us as a system SET_POWER(Shutdown)
         * IRP, not through HwResetHw. Quiesce the GPU first (PASSIVE_LEVEL). */
#ifdef _WIN64
        unsigned char *stk = *(unsigned char **)((unsigned char *)Irp + 0xb8);
        const ULONG tOff = 0x10, sOff = 0x18; /* x64: State is 8-aligned */
#else
        unsigned char *stk = *(unsigned char **)((unsigned char *)Irp + 0x60);
        const ULONG tOff = 0x08, sOff = 0x0C;
#endif
        /* IRP_MJ_POWER=0x16, IRP_MN_SET_POWER=2, Type==SystemPowerState(0),
         * State==PowerSystemShutdown(6). Sleep states are left alone. */
        if (stk) {
            LogStr("NVX [POWER]: major=");LogHex(stk[0]);LogStr(" minor=");LogHex(stk[1]);
            LogStr(" type=");LogHex(*(ULONG *)(stk + tOff));
            LogStr(" state=");LogHex(*(ULONG *)(stk + sOff));
            LogStr("\n");
        }
        if (stk && stk[0] == 0x16 && stk[1] == 2 &&
            *(ULONG *)(stk + tOff) == 0 && *(ULONG *)(stk + sOff) == 6) {
            NvxQuiesceGpuForShutdown(nvx_rm_port_get_owner());
            NvxLogFlush();
        }
    }
    NTSTATUS status = RealPowerDispatch(DeviceObject, Irp);
    NvxLogFlush();
    return status;
}

#ifdef _WIN64
ULONG DriverEntry(PVOID Context1, PVOID Context2) {
#else
ULONG NTAPI DriverEntry(PVOID Context1, PVOID Context2) {
#endif
    VIDEO_HW_INITIALIZATION_DATA hwInitData;
    ULONG status;
#if defined(NVX_NT31)
    static ULONG nt31VideoPortLevel = 31;
    NvxLogSerialInitialize();
#endif

    LogStr("\n========================================\n");
    LogStr(" NVX Video Miniport Driver " NVX_VERSION_STRING
           " (OpenRM 620 unified v2; diagnostic trace profile H; full function trace, FWSEC DMA, channel-fence, and display-topology fixes)\n");
    LogStr("========================================\n");
    {
        extern UCHAR __ImageBase;
        LogStr("NVX: ImageBase=");
        LogHex((unsigned long long)(ULONG_PTR)&__ImageBase);
        LogStr("\n");
    }

#if !defined(NVX_OPENRM_OS_WIN98)
    /* NT4 only (no-op on XP): unmap leftover user mappings at process exit. */
    NvxMdlInstallExitTracking();
#endif

    VideoPortZeroMemory(&hwInitData, sizeof(VIDEO_HW_INITIALIZATION_DATA));

#if defined(NVX_NT31)
    /* NT 3.1's VIDEO_HW_INITIALIZATION_DATA ends after StartingDeviceNumber. */
    hwInitData.HwInitDataSize = 0x20;
    /* The NT3X WINVBE miniport uses the ISA legacy resource contract and
     * discovers VBE itself; PCI config is read through mechanism #1. */
    hwInitData.AdapterInterfaceType = Isa;
#else
    hwInitData.HwInitDataSize = sizeof(VIDEO_HW_INITIALIZATION_DATA);
    hwInitData.AdapterInterfaceType = PCIBus;
#endif
    hwInitData.HwFindAdapter = HwVidFindAdapter;
    hwInitData.HwInitialize = HwVidInitialize;
#if defined(NVX_NT31)
    hwInitData.HwInterrupt = NULL;
#else
    hwInitData.HwInterrupt = HwVidInterrupt;
#endif
    hwInitData.HwStartIO = HwVidStartIO;
#if !defined(NVX_NT31)
    hwInitData.HwResetHw = HwVidResetHw;
#endif
    hwInitData.HwDeviceExtensionSize = sizeof(NVX_DEVICE_EXTENSION);
    hwInitData.StartingDeviceNumber = 0;

#if !defined(NVX_NT31)
    hwInitData.HwSetPowerState = HwVidSetPowerState;
    hwInitData.HwGetPowerState = HwVidGetPowerState;
    hwInitData.HwGetVideoChildDescriptor = HwVidGetVideoChildDescriptor;
#endif

#if defined(NVX_NT31)
    status = VideoPortInitialize(Context1, Context2, &hwInitData,
                                 &nt31VideoPortLevel);
#else
    status = VideoPortInitialize(Context1, Context2, &hwInitData, NULL);
#endif
#if !defined(NVX_NT31)
    if (status == 0xC0000059UL /* STATUS_REVISION_MISMATCH */) {
        static const ULONG nt4Sizes[] = { 44, 40, 36, 32 };
        for (ULONG si = 0; si < sizeof(nt4Sizes) / sizeof(nt4Sizes[0]); ++si) {
            hwInitData.HwInitDataSize = nt4Sizes[si];
            status = VideoPortInitialize(Context1, Context2, &hwInitData, NULL);
            if (status != 0xC0000059UL)
                break;
        }
    }
#endif
    LogStr("NVX: VideoPortInitialize returned: ");
    LogHex(status);
    LogStr("\n");

#if defined(NVX_NT31)
    /* NT 3.1 has no WDM dispatch extension to patch after VideoPort init. */
    NvxLogFlush();
    return status;
#else
#if defined(__VXDKERNEL__) || defined(NVX_WDDM_HOSTED)
    /* WDDM-hosted: the KMD drives HwFindAdapter/HwInitialize itself. */
    NvxLogFlush();
    return status;
#else
    if (status == 0) {
        ULONG ntMajor = 0, ntMinor = 0;
#if defined(NVX_NT31)
        ntMajor = 3;
        ntMinor = 1;
#else
        extern BOOLEAN NTAPI PsGetVersion(PULONG, PULONG, PULONG, PVOID);
        (void)PsGetVersion(&ntMajor, &ntMinor, NULL, NULL);
#endif
        if (ntMajor > 0 && ntMajor < 5) {
            LogStr("NVX: NT4 detected; skipping XP PnP/Power dispatch hooks\n");
        } else {
        unsigned char *drvObj = (unsigned char *)Context1;
#ifdef _WIN64
        unsigned char *drvExt = *(unsigned char **)(drvObj + 0x30);
        ULONG addDeviceOffset = 0x08;
        ULONG pnpDispatchOffset = 0x148;
        ULONG powerDispatchOffset = 0x120;
#else
        unsigned char *drvExt = *(unsigned char **)(drvObj + 0x18);
        ULONG addDeviceOffset = 0x04;
        ULONG pnpDispatchOffset = 0xa4;
        ULONG powerDispatchOffset = 0x90;
#endif
        if (drvExt) {
            RealAddDevice = *(PDRIVER_ADD_DEVICE *)(drvExt + addDeviceOffset);
            LogStr("NVX: Original AddDevice: ");
            LogHex((unsigned long long)RealAddDevice);
            LogStr("\n");
            *(PDRIVER_ADD_DEVICE *)(drvExt + addDeviceOffset) = HookedAddDevice;

            /*
             * videoprt.sys VpIsMultiFunctionSupported (at offset 0x25ad0 on x64, 0xd368 on x86) checks
             * if the GPU is a multi-function PCI device (bit 7 of PCI HeaderType 0x0E).
             * For a multifunction display adapter (for example, display + audio), it queries
             * MultiFunctionSupported from the registry,
             * and if absent or 0, returns FALSE (0), causing IRP_MN_START_DEVICE to fail with
             * STATUS_UNSUCCESSFUL (0xC0000001 / Code 10) before calling HwVidFindAdapter!
             * Patch VpIsMultiFunctionSupported to unconditionally return TRUE (1).
             */
#ifdef _WIN64
            if (RealAddDevice) {
                unsigned char *vpBase = (unsigned char *)RealAddDevice - 0x280e0;
                unsigned char *multiFunc = vpBase + 0x25ad0;
                if (multiFunc[0] == 0x4c && multiFunc[1] == 0x8b && multiFunc[2] == 0xdc) {
                    unsigned long long cr0;
                    __asm__ __volatile__("mov %%cr0, %0" : "=r"(cr0));
                    __asm__ __volatile__("mov %0, %%cr0" : : "r"(cr0 & ~(1ULL << 16)));

                    /* mov $1, %eax; ret */
                    multiFunc[0] = 0xb8;
                    multiFunc[1] = 0x01;
                    multiFunc[2] = 0x00;
                    multiFunc[3] = 0x00;
                    multiFunc[4] = 0x00;
                    multiFunc[5] = 0xc3;

                    __asm__ __volatile__("mov %0, %%cr0" : : "r"(cr0));
                    LogStr("NVX: Patched VpIsMultiFunctionSupported at ");
                    LogHex((unsigned long long)multiFunc);
                    LogStr("\n");
                }
            }
#else
            if (RealAddDevice) {
                /*
                 * On 32-bit Windows XP videoprt.sys:
                 * RealAddDevice is at offset 0xea26 from videoprt base.
                 * VpIsMultiFunctionSupported is at offset 0xed8c from videoprt base.
                 * Exactly RealAddDevice + 0x366 bytes!
                 * Prologue: 8B FF 55 8B EC 81 EC 0C 01 00 00
                 */
                unsigned char *multiFunc = (unsigned char *)RealAddDevice + 0x366;
                BOOLEAN found = FALSE;

                if (multiFunc[0] == 0x8b && multiFunc[1] == 0xff && multiFunc[2] == 0x55 &&
                    multiFunc[3] == 0x8b && multiFunc[4] == 0xec && multiFunc[5] == 0x81 &&
                    multiFunc[6] == 0xec && multiFunc[7] == 0x0c && multiFunc[8] == 0x01) {
                    found = TRUE;
                } else {
                    /* Scan range [-0x1000, +0x1000] around RealAddDevice if layout shifts */
                    for (int off = -0x1000; off < 0x2000; off++) {
                        unsigned char *p = (unsigned char *)RealAddDevice + off;
                        if (p[0] == 0x8b && p[1] == 0xff && p[2] == 0x55 &&
                            p[3] == 0x8b && p[4] == 0xec && p[5] == 0x81 &&
                            p[6] == 0xec && p[7] == 0x0c && p[8] == 0x01) {
                            multiFunc = p;
                            found = TRUE;
                            break;
                        }
                    }
                }

                if (found) {
                    unsigned long cr0;
                    __asm__ __volatile__("mov %%cr0, %0" : "=r"(cr0));
                    __asm__ __volatile__("mov %0, %%cr0" : : "r"(cr0 & ~(1UL << 16)));

                    /* mov $1, %eax; ret $4 -> b8 01 00 00 00 c2 04 00 */
                    multiFunc[0] = 0xb8;
                    multiFunc[1] = 0x01;
                    multiFunc[2] = 0x00;
                    multiFunc[3] = 0x00;
                    multiFunc[4] = 0x00;
                    multiFunc[5] = 0xc2;
                    multiFunc[6] = 0x04;
                    multiFunc[7] = 0x00;

                    __asm__ __volatile__("mov %0, %%cr0" : : "r"(cr0));
                    LogStr("NVX: Successfully Patched 32-bit VpIsMultiFunctionSupported at ");
                    LogHex((unsigned long long)multiFunc);
                    LogStr("\n");
                } else {
                    LogStr("NVX: Warning: 32-bit VpIsMultiFunctionSupported signature not matched at ");
                    LogHex((unsigned long long)multiFunc);
                    LogStr("\n");
                }
            }
#endif
        }

        RealPnpDispatch = *(PDRIVER_DISPATCH *)(drvObj + pnpDispatchOffset);
        LogStr("NVX: Original PnpDispatch: ");
        LogHex((unsigned long long)RealPnpDispatch);
        LogStr("\n");
        *(PDRIVER_DISPATCH *)(drvObj + pnpDispatchOffset) = HookedPnpDispatch;

        RealPowerDispatch = *(PDRIVER_DISPATCH *)(drvObj + powerDispatchOffset);
        *(PDRIVER_DISPATCH *)(drvObj + powerDispatchOffset) = HookedPowerDispatch;
        }
    }
#endif
#endif /* !NVX_NT31 */

    NvxLogFlush();
    return status;
}
