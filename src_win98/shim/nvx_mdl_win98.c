/* Win98 equivalent of the XP WDM MDL-backed GART allocator.
 *
 * XP's MmAllocatePagesForMdl returns locked, potentially discontiguous
 * physical pages plus a PFN array and a system mapping.  VMM _PageAllocate
 * provides the corresponding fixed system-page allocation on Win9x;
 * _CopyPageTable supplies the actual PFNs.  Do not route this through
 * VideoPortAllocateCommonBuffer: a common buffer requires a contiguous DMA
 * address, which is needlessly restrictive for the GART path. */
#include <stdint.h>
#include "videoprt_shim.h"
#include "nvx_mdl.h"
#include "nvx_gsp.h"

extern NVX_DEVICE_EXTENSION *g_pPrimaryDevExt;
extern void NvxWin98VmmProbe(uint32_t failedPages);
extern void * __attribute__((stdcall)) _PageAllocate(
    uint32_t nPages, uint32_t pType, uint32_t VM, uint32_t AlignMask,
    uint32_t minPhys, uint32_t maxPhys, uint32_t *PhysAddr,
    uint32_t flags);
extern int __attribute__((stdcall)) _PageFree(void *hMem, uint32_t flags);
/* Live GART backing (VMM pages) for out-of-memory diagnostics. */
volatile uint32_t g_NvxGartLiveBytes, g_NvxGartLiveCount;
extern uint32_t __attribute__((stdcall)) _CopyPageTable(
    uint32_t LinPgNum, uint32_t nPages, void *Buffer, uint32_t Flags);

typedef struct NVX_WIN98_GART_BACKING {
    uint32_t signature;
    uint32_t bytes;
    uint32_t pages;
    void *virtualAddress;
    ULONG_PTR *pfnArray;
} NVX_WIN98_GART_BACKING;

typedef struct NVX_WIN98_RM_BACKING {
    uint32_t signature;
    uint32_t bytes;
    uint32_t pages;
    uint32_t cacheEnabled;
    void *virtualAddress;
    uint64_t logicalAddress;
    ULONG_PTR pfnArray[1];
} NVX_WIN98_RM_BACKING;

#define NVX_WIN98_GART_SIGNATURE 0x394d564eU /* "NVM9" */
#define NVX_WIN98_RM_SIGNATURE   0x524d394eU /* "N9MR" */
#define NVX_WIN98_PAGE_SIZE      4096U
#define NVX_WIN98_PAGE_MASK      0xfffff000U
#define NVX_WIN98_PTE_PRESENT    0x00000001U
#define NVX_WIN98_VMM_PG_SYS     1U
#define NVX_WIN98_PAGE_FLAGS     0x0000000bU /* ZERO_INIT | USE_ALIGN | FIXED */

int NvxMdlAllocateGartBacking(unsigned long bytes, void **mdlOut,
                              void **systemVirtualOut, void **pfnArrayOut,
                              unsigned long *failureStage)
{
    NVX_WIN98_GART_BACKING *backing;
    ULONG_PTR *pfns;
    uint32_t *ptes;
    uint32_t pageCount, i, physHint = 0;
    void *virtualAddress;
    uint64_t pfnBytes, metadataBytes;

    if (mdlOut) *mdlOut = NULL;
    if (systemVirtualOut) *systemVirtualOut = NULL;
    if (pfnArrayOut) *pfnArrayOut = NULL;
    if (failureStage) *failureStage = 1; /* invalid request */
    if (!bytes || (bytes & (NVX_WIN98_PAGE_SIZE - 1U)) || !mdlOut ||
        !systemVirtualOut || !pfnArrayOut || bytes > 0xffffffffUL)
        return 0;

    pageCount = (uint32_t)(bytes / NVX_WIN98_PAGE_SIZE);
    pfnBytes = (uint64_t)pageCount * sizeof(*pfns);
    metadataBytes = sizeof(*backing) + pfnBytes;
    if (!pageCount || pfnBytes > 0xffffffffU ||
        metadataBytes > 0xffffffffU)
        return 0;

    /* VideoPortAllocatePool is page-backed on Win98. Keep the descriptor and
     * PFN list in one allocation so a small BO consumes one metadata page,
     * rather than one page for each tiny object. The PFN array also serves as
     * temporary PTE storage below, avoiding a second page-rounded allocation. */
    backing = (NVX_WIN98_GART_BACKING *)VideoPortAllocatePool(
        g_pPrimaryDevExt, VpNonPagedPool, (SIZE_T)metadataBytes,
        NVX_WIN98_GART_SIGNATURE);
    if (!backing) {
        if (failureStage) *failureStage = 2; /* backing descriptor pool */
        return 0;
    }
    pfns = (ULONG_PTR *)(backing + 1);
    ptes = (uint32_t *)pfns;

    /* PAGEFIXED pins the pages. PAGECONTIG is intentionally clear: the
     * nouveau GART maps each PFN independently, just like the XP MDL path. */
    virtualAddress = _PageAllocate(pageCount, NVX_WIN98_VMM_PG_SYS, 0,
        0, 0, 0x000fffffU, &physHint, NVX_WIN98_PAGE_FLAGS);
    if (!virtualAddress) {
        if (failureStage) *failureStage = 5; /* VMM page allocation */
        /* Older VMMs may reject PAGEUSEALIGN with an unconstrained range.
         * PAGEFIXED|PAGEZEROINIT is still sufficient for a locked block. */
        virtualAddress = _PageAllocate(pageCount, NVX_WIN98_VMM_PG_SYS, 0,
            0, 0, 0x000fffffU, &physHint, 0x00000009U);
    }
    if (!virtualAddress) {
        /* Stage 7 means both _PageAllocate flag variants failed. */
        if (failureStage) *failureStage = 7;
        NvxWin98VmmProbe(pageCount);
        VideoPortFreePool(g_pPrimaryDevExt, backing);
        return 0;
    }

    /* _CopyPageTable returns VMM status information; validate every PTE
     * itself rather than assuming a particular success count.  That also
     * prevents installing a partial or fabricated PFN list into the GPU. */
    for (i = 0; i < pageCount; ++i)
        ptes[i] = 0;
    (void)_CopyPageTable((uint32_t)(uintptr_t)virtualAddress >> 12,
                         pageCount, ptes, 0);
    for (i = 0; i < pageCount; ++i) {
        if (!(ptes[i] & NVX_WIN98_PTE_PRESENT)) {
            if (failureStage) *failureStage = 6; /* missing PTE */
            _PageFree(virtualAddress, 0);
            VideoPortFreePool(g_pPrimaryDevExt, backing);
            return 0;
        }
        pfns[i] = (ULONG_PTR)((ptes[i] & NVX_WIN98_PAGE_MASK) >> 12);
    }

    __sync_fetch_and_add(&g_NvxGartLiveBytes, (uint32_t)bytes);
    __sync_fetch_and_add(&g_NvxGartLiveCount, 1);
    backing->signature = NVX_WIN98_GART_SIGNATURE;
    backing->bytes = (uint32_t)bytes;
    backing->pages = pageCount;
    backing->virtualAddress = virtualAddress;
    backing->pfnArray = pfns;
    *mdlOut = backing;
    *systemVirtualOut = virtualAddress;
    *pfnArrayOut = pfns;
    if (failureStage) *failureStage = 0;
    return 1;
}

void NvxMdlFreeGartBacking(void *mdlHandle, void *systemVirtual)
{
    NVX_WIN98_GART_BACKING *backing = (NVX_WIN98_GART_BACKING *)mdlHandle;
    if (!backing || backing->signature != NVX_WIN98_GART_SIGNATURE)
        return;
    if (systemVirtual == backing->virtualAddress) {
        __sync_fetch_and_sub(&g_NvxGartLiveBytes, backing->bytes);
        __sync_fetch_and_sub(&g_NvxGartLiveCount, 1);
        _PageFree(backing->virtualAddress, 0);
    }
    backing->signature = 0;
    VideoPortFreePool(g_pPrimaryDevExt, backing);
}

/* Win98 per-process page mapping has not been implemented.  The miniport
 * stages user data through its IOCTL path, so never expose a VxD mapping to
 * ring 3 as if it were an MDL user mapping. */
void *NvxMdlMapUser(void *mdlHandle)
{
    NVX_WIN98_GART_BACKING *backing = (NVX_WIN98_GART_BACKING *)mdlHandle;
    if (!backing || backing->signature != NVX_WIN98_GART_SIGNATURE)
        return NULL;
    return NULL;
}

void NvxMdlUnmapUser(void *mdlHandle, void *userVirtual)
{
    (void)mdlHandle;
    (void)userVirtual;
}

/* OpenRM's system-memory hooks use an opaque MDL plus PFN vector. Map that
 * contract onto Win98's already-existing VMM page allocator. Contiguous RM
 * allocations use the driver's common-buffer bridge so their DMA address is
 * the address submitted to the GPU; non-contiguous allocations reuse the
 * existing GART page allocator. */
static NVX_WIN98_RM_BACKING *NvxWin98DescribeCommonBuffer(
    void *virtualAddress, unsigned long bytes, uint64_t logicalAddress,
    int cacheEnabled)
{
    NVX_WIN98_RM_BACKING *backing;
    uint32_t *ptes, pages, i;
    uint64_t metadataBytes;

    if (!virtualAddress || !bytes ||
        (bytes & (NVX_WIN98_PAGE_SIZE - 1U)))
        return NULL;
    pages = bytes / NVX_WIN98_PAGE_SIZE;
    metadataBytes = sizeof(*backing) +
        (uint64_t)(pages - 1U) * sizeof(backing->pfnArray[0]);
    if (!pages || metadataBytes > 0xffffffffU)
        return NULL;
    backing = (NVX_WIN98_RM_BACKING *)VideoPortAllocatePool(
        g_pPrimaryDevExt, VpNonPagedPool, (SIZE_T)metadataBytes,
        NVX_WIN98_RM_SIGNATURE);
    if (!backing)
        return NULL;
    ptes = (uint32_t *)backing->pfnArray;
    for (i = 0; i < pages; ++i)
        ptes[i] = 0;
    (void)_CopyPageTable((uint32_t)(uintptr_t)virtualAddress >> 12,
                         pages, ptes, 0);
    for (i = 0; i < pages; ++i) {
        if (!(ptes[i] & NVX_WIN98_PTE_PRESENT)) {
            VideoPortFreePool(g_pPrimaryDevExt, backing);
            return NULL;
        }
        backing->pfnArray[i] =
            (ULONG_PTR)((ptes[i] & NVX_WIN98_PAGE_MASK) >> 12);
    }
    backing->signature = NVX_WIN98_RM_SIGNATURE;
    backing->bytes = bytes;
    backing->pages = pages;
    backing->cacheEnabled = cacheEnabled ? 1U : 0U;
    backing->virtualAddress = virtualAddress;
    backing->logicalAddress = logicalAddress;
    return backing;
}

int NvxMdlAllocateRmDmaBacking(void *owner, void *dmaAdapter,
                              unsigned long bytes, unsigned long cacheType,
                              void **mdlOut, void **commonVirtualOut,
                              unsigned long long *logicalAddressOut,
                              void **pfnArrayOut)
{
    PHYSICAL_ADDRESS logical = {0};
    void *virtualAddress;
    NVX_WIN98_RM_BACKING *backing;
    int cacheEnabled = cacheType == 1UL; /* WDM MmCached */

    if (mdlOut) *mdlOut = NULL;
    if (commonVirtualOut) *commonVirtualOut = NULL;
    if (logicalAddressOut) *logicalAddressOut = 0;
    if (pfnArrayOut) *pfnArrayOut = NULL;
    if (!owner || !dmaAdapter || !bytes || !mdlOut || !commonVirtualOut ||
        !logicalAddressOut || !pfnArrayOut ||
        (bytes & (NVX_WIN98_PAGE_SIZE - 1U)))
        return 0;

    virtualAddress = VideoPortAllocateCommonBuffer(owner, dmaAdapter, bytes,
        &logical, (BOOLEAN)cacheEnabled, NULL);
    if (!virtualAddress)
        return 0;
    backing = NvxWin98DescribeCommonBuffer(virtualAddress, bytes,
        (uint64_t)logical.QuadPart, cacheEnabled);
    if (!backing) {
        VideoPortFreeCommonBuffer(owner, bytes, virtualAddress, logical,
                                  (BOOLEAN)cacheEnabled);
        return 0;
    }
    *mdlOut = backing;
    *commonVirtualOut = virtualAddress;
    *logicalAddressOut = (unsigned long long)logical.QuadPart;
    *pfnArrayOut = backing->pfnArray;
    return 1;
}

int NvxMdlAllocateRmBacking(unsigned long bytes,
                            unsigned long long maxAddress, int contiguous,
                            unsigned long cacheType, void **mdlOut,
                            void **contiguousVirtualOut, void **pfnArrayOut)
{
    NVX_DEVICE_EXTENSION *owner = g_pPrimaryDevExt;
    if (mdlOut) *mdlOut = NULL;
    if (contiguousVirtualOut) *contiguousVirtualOut = NULL;
    if (pfnArrayOut) *pfnArrayOut = NULL;
    if (!owner || !mdlOut || !contiguousVirtualOut || !pfnArrayOut || !bytes)
        return 0;

    if (contiguous) {
        unsigned long long logical = 0;
        NVX_WIN98_RM_BACKING *backing;
        if (!owner->DmaAdapter || !NvxMdlAllocateRmDmaBacking(owner,
                owner->DmaAdapter, bytes, cacheType, mdlOut,
                contiguousVirtualOut, &logical, pfnArrayOut))
            return 0;
        backing = (NVX_WIN98_RM_BACKING *)*mdlOut;
        if (logical > maxAddress || bytes - 1ULL > maxAddress - logical) {
            NvxMdlFreeRmDmaBacking(owner, owner->DmaAdapter, backing,
                *contiguousVirtualOut, bytes, logical, cacheType);
            *mdlOut = NULL;
            *contiguousVirtualOut = NULL;
            *pfnArrayOut = NULL;
            return 0;
        }
        return 1;
    }

    if (!NvxMdlAllocateGartBacking(bytes, mdlOut, contiguousVirtualOut,
                                   pfnArrayOut, NULL))
        return 0;
    {
        ULONG_PTR *pfns = (ULONG_PTR *)*pfnArrayOut;
        uint32_t pages = bytes / NVX_WIN98_PAGE_SIZE, i;
        for (i = 0; i < pages; ++i) {
            uint64_t address = (uint64_t)pfns[i] << 12;
            if (address > maxAddress || maxAddress - address < 4095U) {
                NvxMdlFreeGartBacking(*mdlOut, *contiguousVirtualOut);
                *mdlOut = NULL;
                *contiguousVirtualOut = NULL;
                *pfnArrayOut = NULL;
                return 0;
            }
        }
    }
    return 1;
}

void NvxMdlFreeRmDmaBacking(void *owner, void *dmaAdapter, void *mdlHandle,
                            void *commonVirtual, unsigned long bytes,
                            unsigned long long logicalAddress,
                            unsigned long cacheType)
{
    NVX_WIN98_RM_BACKING *backing = (NVX_WIN98_RM_BACKING *)mdlHandle;
    PHYSICAL_ADDRESS logical = {0};
    (void)dmaAdapter;
    if (!backing || backing->signature != NVX_WIN98_RM_SIGNATURE)
        return;
    logical.QuadPart = (LONGLONG)logicalAddress;
    if (owner && commonVirtual && bytes)
        VideoPortFreeCommonBuffer(owner, bytes, commonVirtual, logical,
                                  (BOOLEAN)(cacheType == 1UL));
    backing->signature = 0;
    VideoPortFreePool(owner ? owner : g_pPrimaryDevExt, backing);
}

void NvxMdlFreeRmBacking(void *mdlHandle, void *contiguousVirtual,
                         unsigned long bytes, int contiguous,
                         unsigned long cacheType)
{
    NVX_WIN98_RM_BACKING *backing = (NVX_WIN98_RM_BACKING *)mdlHandle;
    (void)cacheType;
    if (!mdlHandle)
        return;
    if (backing->signature == NVX_WIN98_RM_SIGNATURE) {
        if (contiguous)
            NvxMdlFreeRmDmaBacking(g_pPrimaryDevExt,
                g_pPrimaryDevExt ? g_pPrimaryDevExt->DmaAdapter : NULL,
                backing, contiguousVirtual, bytes, backing->logicalAddress,
                backing->cacheEnabled ? 1UL : 0UL);
        return;
    }
    NvxMdlFreeGartBacking(mdlHandle, contiguousVirtual);
}

void *NvxMdlMapRmBacking(void *mdlHandle, int userMode,
                         unsigned long cacheType)
{
    (void)cacheType;
    if (userMode)
        return NULL;
    if (!mdlHandle)
        return NULL;
    if (((NVX_WIN98_GART_BACKING *)mdlHandle)->signature ==
        NVX_WIN98_GART_SIGNATURE)
        return ((NVX_WIN98_GART_BACKING *)mdlHandle)->virtualAddress;
    if (((NVX_WIN98_RM_BACKING *)mdlHandle)->signature ==
        NVX_WIN98_RM_SIGNATURE)
        return ((NVX_WIN98_RM_BACKING *)mdlHandle)->virtualAddress;
    return NULL;
}

void NvxMdlUnmapRmBacking(void *mdlHandle, void *address, int userMode,
                          int contiguous)
{
    (void)mdlHandle;
    (void)address;
    (void)userMode;
    (void)contiguous;
}
