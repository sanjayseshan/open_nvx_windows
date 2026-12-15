#include <ddk/wdm.h>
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
    if (!mdl)
        return 0;
    if (failureStage) *failureStage = 3;
    if (MmGetMdlByteCount(mdl) != bytes) {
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

void *NvxMdlMapRmBacking(void *mdlHandle, int userMode,
                         unsigned long cacheType)
{
    if (!mdlHandle)
        return NULL;
    if (NvxMdlIsLargeMapped(mdlHandle)) {
        NVX_LARGE_MAPPED_BACKING *large = (void *)((ULONG_PTR)mdlHandle & ~(ULONG_PTR)1U);
        return userMode ? NULL : large->Virtual;
    }
    return MmMapLockedPagesSpecifyCache(
        (PMDL)mdlHandle, userMode ? UserMode : KernelMode,
        (MEMORY_CACHING_TYPE)cacheType, NULL, FALSE, NormalPagePriority);
}

void NvxMdlUnmapRmBacking(void *mdlHandle, void *address, int userMode,
                          int contiguous)
{
    if (mdlHandle && !NvxMdlIsLargeMapped(mdlHandle) &&
        address && (userMode || !contiguous))
        MmUnmapLockedPages(address, (PMDL)mdlHandle);
}

void *NvxMdlMapUser(void *mdlHandle)
{
    PMDL mdl = (PMDL)mdlHandle;
    if (!mdl)
        return NULL;
    return MmMapLockedPagesSpecifyCache(mdl, UserMode, MmWriteCombined,
                                        NULL, FALSE, NormalPagePriority);
}

void NvxMdlUnmapUser(void *mdlHandle, void *userVirtual)
{
    PMDL mdl = (PMDL)mdlHandle;
    if (mdl && userVirtual)
        MmUnmapLockedPages(userVirtual, mdl);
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
    user = MmMapLockedPagesSpecifyCache(mdl, UserMode, MmWriteCombined,
                                        NULL, FALSE, NormalPagePriority);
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
        MmUnmapLockedPages(userVirtual, mdl);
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
    KeEnterCriticalRegion();
    acquired = exclusive ? ExAcquireResourceExclusiveLite(lock, (BOOLEAN)wait) :
                           ExAcquireResourceSharedLite(lock, (BOOLEAN)wait);
    if (!acquired)
        KeLeaveCriticalRegion();
    return acquired != FALSE;
}

void NvxNtRwLockRelease(void *lock)
{
    ExReleaseResourceLite((PERESOURCE)lock);
    KeLeaveCriticalRegion();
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
