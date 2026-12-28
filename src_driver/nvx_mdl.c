#include <ddk/wdm.h>
#if defined(NVX_NT31)
/* The NT 3.1 HAL exports the original stdcall spellings. The x86 WDM header
 * rewrites these calls to the later Kf fastcall helpers, so use the legacy
 * exports directly in this target. */
#undef KeRaiseIrql
#undef KeLowerIrql
#undef KeAcquireSpinLock
#undef KeReleaseSpinLock
extern VOID NTAPI KeRaiseIrql(KIRQL NewIrql, PKIRQL OldIrql);
extern VOID NTAPI KeLowerIrql(KIRQL NewIrql);
extern VOID NTAPI KeAcquireSpinLock(PKSPIN_LOCK SpinLock, PKIRQL OldIrql);
extern VOID NTAPI KeReleaseSpinLock(PKSPIN_LOCK SpinLock, KIRQL NewIrql);
#endif
#if defined(NVX_NT31)
#undef KeGetCurrentIrql
#define KeGetCurrentIrql NvxNt31GetCurrentIrql
extern UCHAR NTAPI NvxNt31GetCurrentIrql(VOID);
#undef ExAllocatePoolWithTag
#define ExAllocatePoolWithTag NvxNt31AllocatePoolWithTag
extern PVOID NTAPI NvxNt31AllocatePoolWithTag(ULONG, SIZE_T, ULONG);
#endif
#include "nvx_mdl.h"

extern void LogStr(const char *text);
extern void LogHex(unsigned long long value);
extern PHYSICAL_ADDRESS NTAPI MmGetPhysicalAddress(PVOID address);

extern PVOID NTAPI VideoPortAllocateCommonBuffer(PVOID, PVOID, ULONG,
                                                  PPHYSICAL_ADDRESS,
                                                  BOOLEAN, PVOID);
extern VOID NTAPI VideoPortFreeCommonBuffer(PVOID, ULONG, PVOID,
                                             PHYSICAL_ADDRESS, BOOLEAN);

/* XP x64 cannot describe a firmware-sized buffer with one MDL. Large
 * already-mapped allocations only need a PFN vector for RM bookkeeping;
 * retain their existing kernel mapping instead of allocating an oversized
 * MDL. Bit zero distinguishes this private handle from aligned MDL pointers.
 * Such buffers are kernel-only; user mappings still require a real MDL. */
typedef struct {
    PVOID Virtual;
    ULONG_PTR Pfns[1];
} NVX_LARGE_MAPPED_BACKING;

#define NVX_XP_SINGLE_MDL_LIMIT \
    ((((0xffffUL - sizeof(MDL)) / sizeof(ULONG_PTR)) - 1UL) * PAGE_SIZE)

static int NvxMdlIsLargeMapped(void *handle)
{
    return ((ULONG_PTR)handle & 1U) != 0;
}

static void *NvxMdlDescribeMapped(PVOID address, ULONG bytes, void **pfns)
{
    PMDL mdl;
    NVX_LARGE_MAPPED_BACKING *large;
    ULONG pages, i;
    if (bytes <= NVX_XP_SINGLE_MDL_LIMIT) {
        mdl = IoAllocateMdl(address, bytes, FALSE, FALSE, NULL);
        if (!mdl)
            return NULL;
        MmBuildMdlForNonPagedPool(mdl);
        *pfns = MmGetMdlPfnArray(mdl);
        return mdl;
    }
    pages = ADDRESS_AND_SIZE_TO_SPAN_PAGES(address, bytes);
    large = ExAllocatePoolWithTag(NonPagedPool,
        FIELD_OFFSET(NVX_LARGE_MAPPED_BACKING, Pfns) +
            (SIZE_T)pages * sizeof(ULONG_PTR), 0x4e786d4cUL);
    if (!large)
        return NULL;
    large->Virtual = address;
    for (i = 0; i < pages; ++i)
        large->Pfns[i] = (ULONG_PTR)(MmGetPhysicalAddress(
            (PUCHAR)PAGE_ALIGN(address) + (SIZE_T)i * PAGE_SIZE).QuadPart >> PAGE_SHIFT);
    LogStr("NVX [OPENRM-DMA]: large mapped backing described without oversized MDL.\n");
    *pfns = large->Pfns;
    return (void *)((ULONG_PTR)large | 1U);
}

static void NvxMdlFreeMappedDescription(void *handle)
{
    if (NvxMdlIsLargeMapped(handle))
        ExFreePool((void *)((ULONG_PTR)handle & ~(ULONG_PTR)1U));
    else if (handle)
        IoFreeMdl((PMDL)handle);
}

/* Shared non-contiguous page backing for the established GART path and
 * OpenRM's system-memory allocator. Both need the same PFN list and exact MDL
 * length; mapping lifetime and address-width policy stay with each caller. */
static int NvxMdlAllocatePageBacking(unsigned long bytes,
                                     unsigned long long maxAddress,
                                     unsigned long cacheType,
                                     void **mdlOut,
                                     void **systemVirtualOut,
                                     void **pfnArrayOut,
                                     int mapSystemVirtual,
                                     unsigned long *failureStage)
{
    PHYSICAL_ADDRESS lowAddress, highAddress, skipBytes;
    PMDL mdl;
    PVOID systemVirtual;

    if (mdlOut) *mdlOut = NULL;
    if (systemVirtualOut) *systemVirtualOut = NULL;
    if (pfnArrayOut) *pfnArrayOut = NULL;
    if (failureStage) *failureStage = 1;
    if (!bytes || (bytes & (PAGE_SIZE - 1U)) || !mdlOut ||
        !systemVirtualOut || !pfnArrayOut ||
        maxAddress > 0x7fffffffffffffffULL)
        return 0;

    lowAddress.QuadPart = 0;
    highAddress.QuadPart = (LONGLONG)maxAddress;
    skipBytes.QuadPart = 0;
    mdl = MmAllocatePagesForMdl(lowAddress, highAddress, skipBytes,
                                (SIZE_T)bytes);
    if (failureStage) *failureStage = 2;
    if (!mdl) {
        LogStr("NVX [OPENRM-DMA]: MmAllocatePagesForMdl returned nothing.\n");
        return 0;
    }
    if (failureStage) *failureStage = 3;
    if (MmGetMdlByteCount(mdl) != bytes) {
        LogStr("NVX [OPENRM-DMA]: MmAllocatePagesForMdl short, got bytes=");
        LogHex(MmGetMdlByteCount(mdl)); LogStr("\n");
        MmFreePagesFromMdl(mdl);
        ExFreePool(mdl);
        return 0;
    }

    systemVirtual = NULL;
    if (mapSystemVirtual) {
        /* Keep kernel and user aliases on the same cache type. */
        systemVirtual = MmMapLockedPagesSpecifyCache(
            mdl, KernelMode, (MEMORY_CACHING_TYPE)cacheType, NULL, FALSE,
            NormalPagePriority);
        if (failureStage) *failureStage = 4;
        if (!systemVirtual) {
            MmFreePagesFromMdl(mdl);
            ExFreePool(mdl);
            return 0;
        }
    }

    *mdlOut = mdl;
    *systemVirtualOut = systemVirtual;
    *pfnArrayOut = MmGetMdlPfnArray(mdl);
    if (failureStage) *failureStage = 0;
    return 1;
}

int NvxMdlAllocateGartBacking(unsigned long bytes, void **mdlOut,
                              void **systemVirtualOut, void **pfnArrayOut,
                              unsigned long *failureStage)
{
    /* Preserve the custom GART contract: pages are DMA-addressable below
     * 4 GiB, with write-combined aliases for user and kernel access. */
    return NvxMdlAllocatePageBacking(bytes, 0xffffffffULL, MmWriteCombined,
                                     mdlOut, systemVirtualOut, pfnArrayOut, 1,
                                     failureStage);
}

void NvxMdlFreeGartBacking(void *mdlHandle, void *systemVirtual)
{
    PMDL mdl = (PMDL)mdlHandle;
    if (!mdl)
        return;
    NvxMdlFreeRmBacking(mdl, systemVirtual, MmGetMdlByteCount(mdl), FALSE,
                        MmWriteCombined);
}

int NvxMdlAllocateRmBacking(unsigned long bytes, unsigned long long maxAddress,
                            int contiguous, unsigned long cacheType,
                            void **mdlOut, void **contiguousVirtualOut,
                            void **pfnArrayOut)
{
    PHYSICAL_ADDRESS lowAddress, highAddress, boundary;
    PMDL mdl = NULL;
    PVOID contiguousVirtual = NULL;

    if (mdlOut) *mdlOut = NULL;
    if (contiguousVirtualOut) *contiguousVirtualOut = NULL;
    if (pfnArrayOut) *pfnArrayOut = NULL;
    if (!bytes || (bytes & (PAGE_SIZE - 1U)) || !mdlOut ||
        !contiguousVirtualOut || !pfnArrayOut ||
        maxAddress > 0x7fffffffffffffffULL)
        return 0;

    lowAddress.QuadPart = 0;
    highAddress.QuadPart = (LONGLONG)maxAddress;
    boundary.QuadPart = 0;

    if (contiguous) {
        contiguousVirtual = MmAllocateContiguousMemorySpecifyCache(
            (SIZE_T)bytes, lowAddress, highAddress, boundary,
            (MEMORY_CACHING_TYPE)cacheType);
        if (!contiguousVirtual) {
            LogStr("NVX [OPENRM-DMA]: contiguous backing allocation failed.\n");
            return 0;
        }
        mdl = (PMDL)NvxMdlDescribeMapped(contiguousVirtual, bytes, pfnArrayOut);
        if (!mdl) {
            LogStr("NVX [OPENRM-DMA]: contiguous backing description failed.\n");
            MmFreeContiguousMemorySpecifyCache(
                contiguousVirtual, (SIZE_T)bytes,
                (MEMORY_CACHING_TYPE)cacheType);
            return 0;
        }
    } else {
        void *systemVirtual = NULL;
        if (!NvxMdlAllocatePageBacking(bytes, maxAddress, cacheType,
                                       (void **)&mdl, &systemVirtual,
                                       pfnArrayOut, 0, NULL))
            return 0;
        /* OpenRM maps non-contiguous backing on demand through its map API. */
        *mdlOut = mdl;
        *contiguousVirtualOut = NULL;
        return 1;
    }

    *mdlOut = mdl;
    *contiguousVirtualOut = contiguousVirtual;
    return 1;
}

/* Use the same DMA-adapter contract as the proven miniport path for
 * physically-contiguous OpenRM system allocations. A PFN is a CPU physical
 * address; the common-buffer logical address is the address the device may
 * actually DMA to when the platform applies bus translation. */
int NvxMdlAllocateRmDmaBacking(void *owner, void *dmaAdapter,
                              unsigned long bytes, unsigned long cacheType,
                              void **mdlOut, void **commonVirtualOut,
                              unsigned long long *logicalAddressOut,
                              void **pfnArrayOut)
{
    PHYSICAL_ADDRESS logicalAddress;
    PVOID commonVirtual;
    PMDL mdl;

    if (mdlOut) *mdlOut = NULL;
    if (commonVirtualOut) *commonVirtualOut = NULL;
    if (logicalAddressOut) *logicalAddressOut = 0;
    if (pfnArrayOut) *pfnArrayOut = NULL;
    if (!owner || !dmaAdapter || !bytes || !mdlOut || !commonVirtualOut ||
        !logicalAddressOut || !pfnArrayOut || cacheType > MmWriteCombined)
        return 0;

    logicalAddress.QuadPart = 0;
    commonVirtual = VideoPortAllocateCommonBuffer(
        owner, dmaAdapter, bytes, &logicalAddress,
        cacheType == MmCached, NULL);
    if (!commonVirtual) {
        LogStr("NVX [OPENRM-DMA]: common-buffer backing allocation failed.\n");
        return 0;
    }

    mdl = (PMDL)NvxMdlDescribeMapped(commonVirtual, bytes, pfnArrayOut);
    if (!mdl) {
        LogStr("NVX [OPENRM-DMA]: common-buffer backing description failed.\n");
        VideoPortFreeCommonBuffer(owner, bytes, commonVirtual,
                                  logicalAddress,
                                  cacheType == MmCached);
        return 0;
    }
    *mdlOut = mdl;
    *commonVirtualOut = commonVirtual;
    *logicalAddressOut = (unsigned long long)logicalAddress.QuadPart;
    {
        ULONG_PTR *pfn = (ULONG_PTR *)*pfnArrayOut;
        unsigned long long firstCpuPa = ((unsigned long long)pfn[0]) << PAGE_SHIFT;
        if (bytes >= 0x80000UL ||
            (unsigned long long)logicalAddress.QuadPart != firstCpuPa) {
            ULONG pageCount = ADDRESS_AND_SIZE_TO_SPAN_PAGES(commonVirtual, bytes);
            LogStr("NVX [OPENRM-DMA-MAP]: common buffer VA=");
        LogHex((unsigned long long)(ULONG_PTR)commonVirtual);
        LogStr(" logicalDMA=");
        LogHex((unsigned long long)logicalAddress.QuadPart);
        LogStr(" bytes=");
        LogHex(bytes);
        LogStr(" owner=");
        LogHex((unsigned long long)(ULONG_PTR)owner);
        LogStr(" adapter=");
        LogHex((unsigned long long)(ULONG_PTR)dmaAdapter);
        LogStr(" cpuPA.first=");
        LogHex(((unsigned long long)pfn[0]) << PAGE_SHIFT);
        LogStr(" cpuPA.second=");
        LogHex(((unsigned long long)pfn[pageCount > 1 ? 1 : 0]) << PAGE_SHIFT);
        LogStr(" cpuPA.last=");
        LogHex(((unsigned long long)pfn[pageCount - 1]) << PAGE_SHIFT);
        LogStr(" pages=");
        LogHex(pageCount);
        LogStr("\n");
        }
    }
    return 1;
}

void NvxMdlFreeRmDmaBacking(void *owner, void *dmaAdapter, void *mdlHandle,
                            void *commonVirtual, unsigned long bytes,
                            unsigned long long logicalAddressValue,
                            unsigned long cacheType)
{
    PHYSICAL_ADDRESS logicalAddress;
    (void)dmaAdapter;
    if (mdlHandle)
        NvxMdlFreeMappedDescription(mdlHandle);
    if (owner && commonVirtual && bytes) {
        logicalAddress.QuadPart = (LONGLONG)logicalAddressValue;
        VideoPortFreeCommonBuffer(owner, bytes, commonVirtual, logicalAddress,
                                  cacheType == MmCached);
    }
}

void NvxMdlFreeRmBacking(void *mdlHandle, void *contiguousVirtual,
                         unsigned long bytes, int contiguous,
                         unsigned long cacheType)
{
    PMDL mdl = (PMDL)mdlHandle;
    if (!mdl)
        return;
    if (contiguous) {
        NvxMdlFreeMappedDescription(mdl);
        if (contiguousVirtual && bytes)
            MmFreeContiguousMemorySpecifyCache(
                contiguousVirtual, (SIZE_T)bytes,
                (MEMORY_CACHING_TYPE)cacheType);
    } else {
        if (contiguousVirtual &&
            (mdl->MdlFlags & MDL_MAPPED_TO_SYSTEM_VA))
            MmUnmapLockedPages(contiguousVirtual, mdl);
        MmFreePagesFromMdl(mdl);
        ExFreePool(mdl);
    }
}

/* NT4 cannot delete MmMapLockedPages user mappings when a process exits: its
 * address-space teardown looks the pages up in the process working set,
 * walks off the end of the list and bugchecks (0xA in MiLocateWsle at
 * IRQL 2). XP removes such mappings itself. On NT4 every user mapping is
 * recorded here and a process's leftover mappings are removed from the
 * process-exit notification, which runs in that process before its address
 * space is deleted. A later unmap of a removed entry is then skipped. */
#define NVX_USER_MAP_SLOTS 4096U
#define NVX_DEAD_PROCESS_SLOTS 64U
typedef struct {
    PVOID User;
    PMDL Mdl;
    PVOID Process;
} NVX_USER_MAP;
static NVX_USER_MAP g_NvxUserMaps[NVX_USER_MAP_SLOTS];
static PVOID g_NvxDeadProcesses[NVX_DEAD_PROCESS_SLOTS];
static ULONG g_NvxDeadNext;
static KSPIN_LOCK g_NvxUserMapLock;
static BOOLEAN g_NvxTrackUserMaps;

#if !defined(NVX_NT31)
extern NTSTATUS NTAPI PsLookupProcessByProcessId(HANDLE ProcessId,
                                                 PVOID *Process);
extern NTSTATUS NTAPI PsSetCreateProcessNotifyRoutine(
    VOID (NTAPI *routine)(HANDLE, HANDLE, BOOLEAN), BOOLEAN remove);
extern BOOLEAN NTAPI PsGetVersion(PULONG major, PULONG minor, PULONG build,
                                  PVOID csdVersion);
extern VOID NTAPI KeAttachProcess(PVOID process);
extern VOID NTAPI KeDetachProcess(VOID);
extern HANDLE NTAPI PsGetCurrentProcessId(VOID);
#endif

/* MmMapLockedPagesSpecifyCache(UserMode) raises instead of returning NULL when
 * the process has no room for the view (bugcheck 0x8E, C0000017 on XP x86).
 * MinGW has no __try on x86, so install the frame by hand. ExRaiseStatus is
 * non-continuable: the handler must not return for it, so it unwinds to the
 * guard's own frame itself and returns NULL from there.
 * Exception dispatch also ignores frames outside the thread's kernel stack,
 * and HwVidStartIO runs most requests on a pool stack. The frame and the map
 * call therefore go on the thread's own stack, below where StartIO left it. */
static PVOID __cdecl nvx_map_user_raw(PMDL mdl, ULONG cacheType)
{
    return MmMapLockedPagesSpecifyCache(mdl, UserMode,
                                        (MEMORY_CACHING_TYPE)cacheType, NULL,
                                        FALSE, NormalPagePriority);
}

#if defined(__i386__) && !defined(NVX_OPENRM_OS_WIN98)
#define NVX_HOME_STACK_SLOTS 8U
static struct {
    volatile LONG Thread;
    ULONG Esp;
} g_NvxHomeStacks[NVX_HOME_STACK_SLOTS];

static ULONG nvx_current_thread(void)
{
    ULONG thread;
    __asm__ __volatile__("movl %%fs:0x124, %0" : "=r"(thread));
    return thread;
}

/* Called by StartIO around its hand-made stack switch. Returns a slot to give
 * back to NvxForgetHomeStack, or -1 if the table is full. */
int NvxNoteHomeStack(unsigned long esp)
{
    LONG thread = (LONG)nvx_current_thread();
    int i;
    for (i = 0; i < (int)NVX_HOME_STACK_SLOTS; i++) {
        if (InterlockedCompareExchange((LONG *)&g_NvxHomeStacks[i].Thread,
                                       thread, 0) == 0) {
            /* Leave room for anything the caller still pushes. */
            g_NvxHomeStacks[i].Esp = (ULONG)(esp - 256U) & ~15U;
            return i;
        }
    }
    return -1;
}

void NvxForgetHomeStack(int slot)
{
    if (slot >= 0)
        InterlockedExchange((LONG *)&g_NvxHomeStacks[slot].Thread, 0);
}

/* FALSE: no usable stack for a handler. TRUE: *top is 0 to stay here, or the
 * address to move to. */
static BOOLEAN nvx_handler_stack(ULONG *top)
{
    ULONG sp, base, limit, thread, i;
    __asm__ __volatile__("movl %%esp, %0" : "=r"(sp));
    __asm__ __volatile__("movl %%fs:4, %0" : "=r"(base));
    __asm__ __volatile__("movl %%fs:8, %0" : "=r"(limit));
    *top = 0;
    if (sp >= limit && sp < base)
        return TRUE;
    thread = nvx_current_thread();
    for (i = 0; i < NVX_HOME_STACK_SLOTS; i++) {
        if ((ULONG)g_NvxHomeStacks[i].Thread == thread) {
            *top = g_NvxHomeStacks[i].Esp;
            return TRUE;
        }
    }
    return FALSE;
}

extern PVOID __cdecl nvx_seh_map_user(PVOID (__cdecl *map)(PMDL, ULONG),
                                      PMDL mdl, ULONG cacheType, ULONG top);
__asm__(
    ".text\n"
    ".globl _nvx_seh_map_user\n"
    "_nvx_seh_map_user:\n"
    "  pushl %ebp\n"
    "  movl %esp, %ebp\n"
    "  pushl %ebx\n"
    "  pushl %esi\n"
    "  pushl %edi\n"
    "  movl 20(%ebp), %eax\n"     /* top */
    "  testl %eax, %eax\n"
    "  jz 2f\n"
    "  movl %eax, %esp\n"
    "2: pushl %ebp\n"             /* way back to the caller's stack */
    "  pushl $nvx_seh_map_handler\n"
    "  pushl %fs:0\n"
    "  movl %esp, %fs:0\n"
    "  pushl 16(%ebp)\n"          /* cacheType */
    "  pushl 12(%ebp)\n"          /* mdl */
    "  call *8(%ebp)\n"           /* map */
    "  addl $8, %esp\n"
    "nvx_seh_map_done:\n"
    "  popl %fs:0\n"
    "  addl $4, %esp\n"
    "  popl %ebp\n"
    "  leal -12(%ebp), %esp\n"
    "  popl %edi\n"
    "  popl %esi\n"
    "  popl %ebx\n"
    "  popl %ebp\n"
    "  ret\n"
    "nvx_seh_map_handler:\n"      /* (record, frame, context, dispatcher) */
    "  movl 4(%esp), %eax\n"
    "  testl $6, 4(%eax)\n"       /* unwinding past us: not ours */
    "  jnz 1f\n"
    "  movl 8(%esp), %esp\n"
    "  xorl %eax, %eax\n"
    "  jmp nvx_seh_map_done\n"
    "1: movl $1, %eax\n"          /* ExceptionContinueSearch */
    "  ret\n");
#else
#define nvx_seh_map_user(map, mdl, cacheType, top) (map)((mdl), (cacheType))
#define nvx_handler_stack(top) (*(top) = 0, TRUE)
#endif

static PVOID nvx_map_user_pages(PMDL mdl, MEMORY_CACHING_TYPE cacheType)
{
    ULONG top;
    PVOID user;
    /* Without a handler stack a raise would bugcheck: refuse the mapping. */
    user = nvx_handler_stack(&top)
        ? nvx_seh_map_user(nvx_map_user_raw, mdl, (ULONG)cacheType, top)
        : NULL;
    if (!user)
        LogStr("NVX [USER-MAP]: user mapping failed\n");
    return user;
}

static PVOID NvxMdlMapUserTracked(PMDL mdl, MEMORY_CACHING_TYPE cacheType)
{
    PVOID user;
    PVOID process;
    KIRQL irql;
    ULONG i;
    if (!g_NvxTrackUserMaps)
        return nvx_map_user_pages(mdl, cacheType);
    process = IoGetCurrentProcess();
    KeAcquireSpinLock(&g_NvxUserMapLock, &irql);
    for (i = 0; i < NVX_USER_MAP_SLOTS; i++) {
        if (!g_NvxUserMaps[i].Mdl) {
            g_NvxUserMaps[i].Mdl = mdl;
            g_NvxUserMaps[i].User = NULL;
            g_NvxUserMaps[i].Process = process;
            break;
        }
    }
    KeReleaseSpinLock(&g_NvxUserMapLock, irql);
    if (i == NVX_USER_MAP_SLOTS) {
        LogStr("NVX [USER-MAP]: tracking table full; mapping refused\n");
        return NULL;
    }
    user = nvx_map_user_pages(mdl, cacheType);
    KeAcquireSpinLock(&g_NvxUserMapLock, &irql);
    if (user)
        g_NvxUserMaps[i].User = user;
    else
        g_NvxUserMaps[i].Mdl = NULL;
    KeReleaseSpinLock(&g_NvxUserMapLock, irql);
    return user;
}

static void NvxMdlUnmapUserTracked(PVOID user, PMDL mdl)
{
    PVOID process;
    KIRQL irql;
    ULONG i;
    BOOLEAN found = FALSE;
    if (!g_NvxTrackUserMaps) {
        MmUnmapLockedPages(user, mdl);
        return;
    }
    process = IoGetCurrentProcess();
    KeAcquireSpinLock(&g_NvxUserMapLock, &irql);
    for (i = 0; i < NVX_USER_MAP_SLOTS; i++) {
        if (g_NvxUserMaps[i].Mdl == mdl && g_NvxUserMaps[i].User == user &&
            g_NvxUserMaps[i].Process == process) {
            g_NvxUserMaps[i].Mdl = NULL;
            g_NvxUserMaps[i].User = NULL;
            g_NvxUserMaps[i].Process = NULL;
            found = TRUE;
            break;
        }
    }
    KeReleaseSpinLock(&g_NvxUserMapLock, irql);
    /* Not found: already removed when its process exited. */
    if (found)
        MmUnmapLockedPages(user, mdl);
}

#if !defined(NVX_NT31)
static VOID NTAPI NvxMdlProcessNotify(HANDLE parentId, HANDLE processId,
                                      BOOLEAN create)
{
    PVOID process = NULL;
    BOOLEAN attached = FALSE, referenced = FALSE;
    KIRQL irql;
    ULONG i, removed = 0;
    (void)parentId;
    /* NT4 notifies an exiting process from its own last thread; use it
     * directly rather than looking up a process that is already exiting. */
    if (PsGetCurrentProcessId() == processId) {
        process = IoGetCurrentProcess();
    } else {
        if (PsLookupProcessByProcessId(processId, &process) != STATUS_SUCCESS) {
            if (!create) {
                LogStr("NVX [USER-MAP]: exit notify lookup failed pid=");
                LogHex((ULONG_PTR)processId);LogStr("\n");
            }
            return;
        }
        referenced = TRUE;
    }
    KeAcquireSpinLock(&g_NvxUserMapLock, &irql);
    for (i = 0; i < NVX_DEAD_PROCESS_SLOTS; i++)
        if (g_NvxDeadProcesses[i] == process)
            g_NvxDeadProcesses[i] = NULL; /* EPROCESS address reused */
    if (!create) {
        g_NvxDeadProcesses[g_NvxDeadNext] = process;
        g_NvxDeadNext = (g_NvxDeadNext + 1U) % NVX_DEAD_PROCESS_SLOTS;
    }
    KeReleaseSpinLock(&g_NvxUserMapLock, irql);
    if (!create) {
        if (process != IoGetCurrentProcess()) {
            KeAttachProcess(process);
            attached = TRUE;
        }
        for (;;) {
            PVOID user = NULL;
            PMDL mdl = NULL;
            KeAcquireSpinLock(&g_NvxUserMapLock, &irql);
            for (i = 0; i < NVX_USER_MAP_SLOTS; i++) {
                if (g_NvxUserMaps[i].Mdl && g_NvxUserMaps[i].User &&
                    g_NvxUserMaps[i].Process == process) {
                    user = g_NvxUserMaps[i].User;
                    mdl = g_NvxUserMaps[i].Mdl;
                    g_NvxUserMaps[i].Mdl = NULL;
                    g_NvxUserMaps[i].User = NULL;
                    g_NvxUserMaps[i].Process = NULL;
                    break;
                }
            }
            KeReleaseSpinLock(&g_NvxUserMapLock, irql);
            if (!mdl)
                break;
            MmUnmapLockedPages(user, mdl);
            removed++;
        }
        if (attached)
            KeDetachProcess();
        LogStr("NVX [USER-MAP]: exiting pid=");LogHex((ULONG_PTR)processId);
        LogStr(" removed user mappings=");LogHex(removed);LogStr("\n");
    }
    if (referenced)
        ObDereferenceObject(process);
}

/* Called once from DriverEntry. Only NT4 needs the exit-time cleanup. */
void NvxMdlInstallExitTracking(void)
{
    ULONG major = 0, minor = 0;
    (void)PsGetVersion(&major, &minor, NULL, NULL);
    if (major >= 5 || g_NvxTrackUserMaps)
        return;
    KeInitializeSpinLock(&g_NvxUserMapLock);
    if (PsSetCreateProcessNotifyRoutine(NvxMdlProcessNotify, FALSE) !=
        STATUS_SUCCESS) {
        LogStr("NVX [USER-MAP]: process notify registration failed\n");
        return;
    }
    g_NvxTrackUserMaps = TRUE;
    LogStr("NVX [USER-MAP]: NT4 exit-time user mapping cleanup enabled\n");
}
#else
void NvxMdlInstallExitTracking(void)
{
    /* NT 3.1 has no process-notify callback. User mappings are still tracked
     * per current process for explicit unmap operations. */
}
#endif

/* For the NT4 PsGetProcessExitStatus shim: TRUE once the process-exit
 * notification has run for this process. */
int NvxMdlProcessHasExited(void *process)
{
#if defined(NVX_NT31)
    (void)process;
    return 0;
#else
    KIRQL irql;
    ULONG i;
    int exited = 0;
    if (!g_NvxTrackUserMaps || !process)
        return 0;
    KeAcquireSpinLock(&g_NvxUserMapLock, &irql);
    for (i = 0; i < NVX_DEAD_PROCESS_SLOTS; i++)
        if (g_NvxDeadProcesses[i] == process)
            exited = 1;
    KeReleaseSpinLock(&g_NvxUserMapLock, irql);
    return exited;
#endif
}

void *NvxMdlMapRmBacking(void *mdlHandle, int userMode,
                         unsigned long cacheType)
{
    if (!mdlHandle)
        return NULL;
    if (NvxMdlIsLargeMapped(mdlHandle)) {
        NVX_LARGE_MAPPED_BACKING *large = (void *)((ULONG_PTR)mdlHandle & ~(ULONG_PTR)1U);
        return userMode ? NULL : large->Virtual;
    }
    /* The NT4 shim backs MmAllocatePagesForMdl with non-paged pool. That
       memory already has a permanent kernel address; NT4 has too few system
       PTEs to alias a 14 MB channel backing again. XP MDLs never set this. */
    if (!userMode && (((PMDL)mdlHandle)->MdlFlags & MDL_SOURCE_IS_NONPAGED_POOL))
        return (PUCHAR)((PMDL)mdlHandle)->StartVa +
               ((PMDL)mdlHandle)->ByteOffset;
    if (userMode)
        return NvxMdlMapUserTracked((PMDL)mdlHandle,
                                    (MEMORY_CACHING_TYPE)cacheType);
    return MmMapLockedPagesSpecifyCache(
        (PMDL)mdlHandle, KernelMode,
        (MEMORY_CACHING_TYPE)cacheType, NULL, FALSE, NormalPagePriority);
}

void NvxMdlUnmapRmBacking(void *mdlHandle, void *address, int userMode,
                          int contiguous)
{
    if (mdlHandle && !NvxMdlIsLargeMapped(mdlHandle) && !userMode &&
        (((PMDL)mdlHandle)->MdlFlags & MDL_SOURCE_IS_NONPAGED_POOL))
        return;
    if (mdlHandle && !NvxMdlIsLargeMapped(mdlHandle) && address) {
        if (userMode)
            NvxMdlUnmapUserTracked(address, (PMDL)mdlHandle);
        else if (!contiguous)
            MmUnmapLockedPages(address, (PMDL)mdlHandle);
    }
}

void *NvxMdlMapUser(void *mdlHandle)
{
    PMDL mdl = (PMDL)mdlHandle;
    if (!mdl)
        return NULL;
    return NvxMdlMapUserTracked(mdl, MmWriteCombined);
}

void NvxMdlUnmapUser(void *mdlHandle, void *userVirtual)
{
    PMDL mdl = (PMDL)mdlHandle;
    if (mdl && userVirtual)
        NvxMdlUnmapUserTracked(userVirtual, mdl);
}

/* Map an existing non-paged kernel range (for example an OpenRM system-memory
 * CPU mapping) into the calling process. The returned MDL describes the
 * range's pages and must be released with NvxMdlReleaseKernelRangeUser
 * before the underlying memory is freed. */
void *NvxMdlMapKernelRangeUser(void *kernelVa, unsigned long bytes,
                               void **mdlOut)
{
    PMDL mdl;
    PVOID user;
    if (mdlOut)
        *mdlOut = NULL;
    if (!kernelVa || !bytes || !mdlOut)
        return NULL;
    mdl = IoAllocateMdl(kernelVa, bytes, FALSE, FALSE, NULL);
    if (!mdl)
        return NULL;
    MmBuildMdlForNonPagedPool(mdl);
    user = NvxMdlMapUserTracked(mdl, MmWriteCombined);
    if (!user) {
        IoFreeMdl(mdl);
        return NULL;
    }
    *mdlOut = mdl;
    return user;
}

void NvxMdlReleaseKernelRangeUser(void *mdlHandle, void *userVirtual)
{
    PMDL mdl = (PMDL)mdlHandle;
    if (!mdl)
        return;
    if (userVirtual)
        NvxMdlUnmapUserTracked(userVirtual, mdl);
    IoFreeMdl(mdl);
}

/* Release only the MDL descriptor after a mapped process has exited. XP tears
 * down that process's user VA automatically; attempting MmUnmapLockedPages
 * from the miniport's later reaper would use the wrong address space. NT4's
 * exit notifier has already removed its tracking record before this path. */
void NvxMdlAbandonKernelRangeUser(void *mdlHandle, void *userVirtual)
{
    PMDL mdl = (PMDL)mdlHandle;
    if (!mdl)
        return;
#if !defined(NVX_NT31)
    if (g_NvxTrackUserMaps && userVirtual) {
        KIRQL irql;
        ULONG i;
        KeAcquireSpinLock(&g_NvxUserMapLock, &irql);
        for (i = 0; i < NVX_USER_MAP_SLOTS; ++i) {
            if (g_NvxUserMaps[i].Mdl == mdl &&
                g_NvxUserMaps[i].User == userVirtual) {
                g_NvxUserMaps[i].Mdl = NULL;
                g_NvxUserMaps[i].User = NULL;
                g_NvxUserMaps[i].Process = NULL;
                break;
            }
        }
        KeReleaseSpinLock(&g_NvxUserMapLock, irql);
    }
#else
    (void)userVirtual;
#endif
    IoFreeMdl(mdl);
}

#if defined(_M_ARM) || defined(_M_ARM64) || defined(_ARM_) || defined(_ARM64_)
void NvxMdlFlushGartBacking(void *mdlHandle, int deviceWrites)
{
    if (mdlHandle) {
        KeFlushIoBuffers((PMDL)mdlHandle,
                         deviceWrites ? TRUE : FALSE, TRUE);
    }
}
#endif

/* Keep native structure sizes and calling conventions in the DDK unit. */
void *NvxNtRwLockCreate(void)
{
    PERESOURCE lock = ExAllocatePoolWithTag(NonPagedPool, sizeof(*lock), 0x4c52584eUL);
    if (!lock)
        return NULL;
    if (!NT_SUCCESS(ExInitializeResourceLite(lock))) {
        ExFreePool(lock);
        return NULL;
    }
    return lock;
}

void NvxNtRwLockDestroy(void *lock)
{
    if (lock) {
        ExDeleteResourceLite((PERESOURCE)lock);
        ExFreePool(lock);
    }
}

int NvxNtRwLockAcquire(void *lock, int exclusive, int wait)
{
    BOOLEAN acquired;
    if (!lock || KeGetCurrentIrql() > APC_LEVEL)
        return 0;
#if !defined(NVX_NT31)
    KeEnterCriticalRegion();
#endif
    acquired = exclusive ? ExAcquireResourceExclusiveLite(lock, (BOOLEAN)wait) :
                           ExAcquireResourceSharedLite(lock, (BOOLEAN)wait);
    if (!acquired) {
#if !defined(NVX_NT31)
        KeLeaveCriticalRegion();
#endif
    }
    return acquired != FALSE;
}

void NvxNtRwLockRelease(void *lock)
{
    ExReleaseResourceLite((PERESOURCE)lock);
#if !defined(NVX_NT31)
    KeLeaveCriticalRegion();
#endif
}

unsigned char NvxNtDisablePreemption(void)
{
    KIRQL oldIrql = KeGetCurrentIrql();
    if (oldIrql < DISPATCH_LEVEL)
        KeRaiseIrql(DISPATCH_LEVEL, &oldIrql);
    return oldIrql;
}

void NvxNtRestorePreemption(unsigned char irql)
{
    if (irql < DISPATCH_LEVEL)
        KeLowerIrql(irql);
}
