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

extern uint32_t __attribute__((stdcall)) _PageReserve(
    uint32_t page, uint32_t nPages, uint32_t flags);
extern uint32_t __attribute__((stdcall)) _PageCommit(
    uint32_t page, uint32_t nPages, uint32_t hpd, uint32_t pagerData, uint32_t flags);
extern uint32_t __attribute__((stdcall)) _PageCommitPhys(
    uint32_t page, uint32_t nPages, uint32_t physPage, uint32_t flags);
extern uint32_t __attribute__((stdcall)) _PageDecommit(
    uint32_t page, uint32_t nPages, uint32_t flags);

typedef struct NVX_WIN98_GART_BACKING {
    uint32_t signature;
    uint32_t bytes;
    uint32_t pages;
    void *virtualAddress;
    ULONG_PTR *pfnArray;
    uint32_t sharedArena; /* reserved+committed in the shared arena */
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

extern void NvxShimLogPublic(const char *str);
extern void NvxShimLogHexPublic(uint32_t val);
/* Watermark trace: one line per 32 MB step up or down, so live GART can be
 * lined up against test/device boundaries in the serial log. */
static void NvxGartLiveTrace(void)
{
    static uint32_t lastStep;
    uint32_t step = g_NvxGartLiveBytes >> 25;
    if (step == lastStep)
        return;
    lastStep = step;
    NvxShimLogPublic("NVX [GART-LIVE]: bytes=0x");
    NvxShimLogHexPublic(g_NvxGartLiveBytes);
    NvxShimLogPublic(" count=0x");
    NvxShimLogHexPublic(g_NvxGartLiveCount);
    NvxShimLogPublic("\n");
}

static void NvxGartFreeBlock(void *va, uint32_t pages, uint32_t sharedArena)
{
    if (sharedArena)
        (void)_PageDecommit((uint32_t)(uintptr_t)va >> 12, pages, 0);
    _PageFree(va, 0);
}

/* Free-list cache of GART backings. Win98's system arena fragments quickly
 * under Zink's 2 MB upload/staging BOs (alloc/free of same-sized blocks), after
 * which a fresh _PageAllocate of 2 MB fails while 1 MB still succeeds. Keeping
 * freed backings for reuse avoids both the fragmentation and the VMM cost, and
 * the whole cache is flushed back to the VMM when an allocation fails. */
#define NVX_WIN98_GART_POOL_SLOTS 48U
#define NVX_WIN98_GART_POOL_MAX_BYTES (48U * 1024U * 1024U)
static NVX_WIN98_GART_BACKING *g_NvxGartPool[NVX_WIN98_GART_POOL_SLOTS];
static uint32_t g_NvxGartPoolBytes;
static volatile uint32_t g_NvxGartPoolLock;

static void NvxGartPoolEnter(void) { while (__sync_lock_test_and_set(&g_NvxGartPoolLock, 1)) ; }
static void NvxGartPoolLeave(void) { __sync_lock_release(&g_NvxGartPoolLock); }

static NVX_WIN98_GART_BACKING *NvxGartPoolTake(uint32_t bytes)
{
    NVX_WIN98_GART_BACKING *b = NULL;
    uint32_t i;
    NvxGartPoolEnter();
    for (i = 0; i < NVX_WIN98_GART_POOL_SLOTS; ++i) {
        if (g_NvxGartPool[i] && g_NvxGartPool[i]->bytes == bytes) {
            b = g_NvxGartPool[i];
            g_NvxGartPool[i] = NULL;
            g_NvxGartPoolBytes -= bytes;
            break;
        }
    }
    NvxGartPoolLeave();
    return b;
}

static int NvxGartPoolPut(NVX_WIN98_GART_BACKING *b)
{
    uint32_t i;
    int kept = 0;
    NvxGartPoolEnter();
    if (g_NvxGartPoolBytes + b->bytes <= NVX_WIN98_GART_POOL_MAX_BYTES) {
        for (i = 0; i < NVX_WIN98_GART_POOL_SLOTS; ++i) {
            if (!g_NvxGartPool[i]) {
                g_NvxGartPool[i] = b;
                g_NvxGartPoolBytes += b->bytes;
                kept = 1;
                break;
            }
        }
    }
    NvxGartPoolLeave();
    return kept;
}

static void NvxGartPoolFlush(void)
{
    uint32_t i;
    for (i = 0; i < NVX_WIN98_GART_POOL_SLOTS; ++i) {
        NVX_WIN98_GART_BACKING *b;
        NvxGartPoolEnter();
        b = g_NvxGartPool[i];
        g_NvxGartPool[i] = NULL;
        if (b) g_NvxGartPoolBytes -= b->bytes;
        NvxGartPoolLeave();
        if (b) {
            NvxGartFreeBlock(b->virtualAddress, b->pages, b->sharedArena);
            b->signature = 0;
            VideoPortFreePool(g_pPrimaryDevExt, b);
        }
    }
}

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

    {
        NVX_WIN98_GART_BACKING *hit = NULL; /* reuse disabled: froze 3DMark03 at start */
        (void)NvxGartPoolTake;
        if (hit) {
            __sync_fetch_and_add(&g_NvxGartLiveBytes, (uint32_t)bytes);
            __sync_fetch_and_add(&g_NvxGartLiveCount, 1);
            *mdlOut = hit;
            *systemVirtualOut = hit->virtualAddress;
            *pfnArrayOut = hit->pfnArray;
            if (failureStage) *failureStage = 0;
            return 1;
        }
    }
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
    backing->sharedArena = 0;

    virtualAddress = NULL;
    {
        /* PG_SYS blocks live in the system arena (0xC0000000+), whose linear
         * space Win98 exhausts long before physical memory: under 3DMark03 GT4
         * a 2 MB _PageReserve(PR_SYSTEM) fails while 64 MB still reserve in
         * the shared arena. Prefer fixed, zeroed pages committed in the shared
         * arena; it is mapped in every context, ring 0 included, and ring 3
         * uses the same address (no second user mapping). PG_SYS is the
         * fallback. */
        uint32_t lin = _PageReserve(0x80060000U /* PR_SHARED */, pageCount, 0);
        if (lin && lin != 0xffffffffU) {
            if (_PageCommit(lin >> 12, pageCount, 3U /* PD_FIXEDZERO */, 0,
                            0x00000008U /* PC_FIXED */ | 0x00020000U /* PC_WRITEABLE */ |
                            0x00040000U /* PC_USER: ring 3 uses this address directly */)) {
                virtualAddress = (void *)(uintptr_t)lin;
                backing->sharedArena = 1;
            } else {
                _PageFree((void *)(uintptr_t)lin, 0);
            }
        }
    }
    /* PAGEFIXED pins the pages. PAGECONTIG is intentionally clear: the
     * nouveau GART maps each PFN independently, just like the XP MDL path. */
    if (!virtualAddress)
        virtualAddress = _PageAllocate(pageCount, NVX_WIN98_VMM_PG_SYS, 0,
            0, 0, 0x000fffffU, &physHint, NVX_WIN98_PAGE_FLAGS);
    if (!virtualAddress) {
        if (failureStage) *failureStage = 5; /* VMM page allocation */
        /* Older VMMs may reject PAGEUSEALIGN with an unconstrained range.
         * PAGEFIXED|PAGEZEROINIT is still sufficient for a locked block. */
        virtualAddress = _PageAllocate(pageCount, NVX_WIN98_VMM_PG_SYS, 0,
            0, 0, 0x000fffffU, &physHint, 0x00000009U);
    }
    if (!virtualAddress && g_NvxGartPoolBytes) {
        /* Return cached backings to the VMM and retry before giving up. */
        NvxGartPoolFlush();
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
            NvxGartFreeBlock(virtualAddress, pageCount, backing->sharedArena);
            VideoPortFreePool(g_pPrimaryDevExt, backing);
            return 0;
        }
        pfns[i] = (ULONG_PTR)((ptes[i] & NVX_WIN98_PAGE_MASK) >> 12);
    }

    __sync_fetch_and_add(&g_NvxGartLiveBytes, (uint32_t)bytes);
    __sync_fetch_and_add(&g_NvxGartLiveCount, 1);
    NvxGartLiveTrace();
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
        NvxGartLiveTrace();
        (void)NvxGartPoolPut;
        NvxGartFreeBlock(backing->virtualAddress, backing->pages, backing->sharedArena);
    }
    backing->signature = 0;
    VideoPortFreePool(g_pPrimaryDevExt, backing);
}

/* Ring-3 mappings. Win9x has no per-process kernel->user page mapping, but
 * the shared arena (0x80000000-0xBFFFFFFF) is visible to every Win32 process.
 * Reserve a shared-arena range and point its PTEs (user, writeable) at the
 * backing's physical pages with _PageCommitPhys. The VxD's own system-arena
 * mapping stays as it is; both alias the same pages with the same caching.
 * Every mapping is recorded so the unmap knows its size. */
#define NVX_WIN98_PR_SHARED     0x80060000U
#define NVX_WIN98_PC_INCR       0x40000000U
#define NVX_WIN98_PC_USER       0x00040000U
#define NVX_WIN98_PC_WRITEABLE  0x00020000U
#define NVX_WIN98_USER_MAPS     1024U
static struct { uint32_t base, pages; } g_NvxUserMaps[NVX_WIN98_USER_MAPS];
static volatile LONG g_NvxUserMapLock;
static volatile uint32_t g_NvxUserMapLogs;

static int NvxWin98UserMapRecord(uint32_t base, uint32_t pages)
{
    uint32_t i;
    int ok = 0;
    while (__sync_lock_test_and_set(&g_NvxUserMapLock, 1)) ;
    for (i = 0; i < NVX_WIN98_USER_MAPS; ++i)
        if (!g_NvxUserMaps[i].base) {
            g_NvxUserMaps[i].base = base;
            g_NvxUserMaps[i].pages = pages;
            ok = 1;
            break;
        }
    __sync_lock_release(&g_NvxUserMapLock);
    return ok;
}

static uint32_t NvxWin98UserMapTake(uint32_t base)
{
    uint32_t i, pages = 0;
    while (__sync_lock_test_and_set(&g_NvxUserMapLock, 1)) ;
    for (i = 0; i < NVX_WIN98_USER_MAPS; ++i)
        if (g_NvxUserMaps[i].base == base) {
            pages = g_NvxUserMaps[i].pages;
            g_NvxUserMaps[i].base = 0;
            g_NvxUserMaps[i].pages = 0;
            break;
        }
    __sync_lock_release(&g_NvxUserMapLock);
    return pages;
}

extern void NvxShimLogPublic(const char *str);
extern void NvxShimLogHexPublic(uint32_t val);
#define NvxShimLog NvxShimLogPublic
#define NvxShimLogHex NvxShimLogHexPublic
static volatile uint32_t g_NvxUserMapLive, g_NvxUserMapLivePages;
static volatile uint32_t g_NvxUserMapFailLogs;

/* Successes log the first 8 and then every 256th (with the live totals);
 * failures always log (bounded to 64) so a fallback is never silent. */
static void NvxWin98UserMapLog(const char *what, uint32_t a, uint32_t b)
{
    int failure = what[0] != 'm' && what[0] != 'u';
    if (failure) {
        if (g_NvxUserMapFailLogs++ >= 64U)
            return;
    } else {
        uint32_t n = g_NvxUserMapLogs++;
        if (n >= 8U && (n & 255U))
            return;
    }
    NvxShimLog("NVX [MAP-USER]: ");
    NvxShimLog(what);
    NvxShimLog(" 0x");
    NvxShimLogHex(a);
    NvxShimLog(" 0x");
    NvxShimLogHex(b);
    NvxShimLog(" live=0x");
    NvxShimLogHex(g_NvxUserMapLive);
    NvxShimLog(" livePages=0x");
    NvxShimLogHex(g_NvxUserMapLivePages);
    NvxShimLog("\n");
}

/* pfns == NULL maps `pages` physically contiguous pages from firstPfn. */
void *NvxWin98MapPagesUser(const ULONG_PTR *pfns, uint32_t firstPfn,
                           uint32_t pages)
{
    uint32_t linear, guardBase, page, i = 0;
    if (!pages || pages > 0x40000U)
        return NULL;
    /* Guard pages: user mappings live in the Win9x shared arena next to
     * kernel32 handle/object tables. Reserve one uncommitted page on each
     * side so an overrun faults at the culprit instead of corrupting them. */
    guardBase = _PageReserve(NVX_WIN98_PR_SHARED, pages + 2U, 0);
    if (guardBase == 0xffffffffU || !guardBase) {
        NvxWin98UserMapLog("reserve failed pages", pages, guardBase);
        return NULL;
    }
    linear = guardBase + 0x1000U;
    page = linear >> 12;
    while (i < pages) {
        uint32_t base = pfns ? (uint32_t)pfns[i] : firstPfn + i;
        uint32_t run = 1;
        while (i + run < pages &&
               (pfns ? (uint32_t)pfns[i + run] : firstPfn + i + run) ==
                   base + run)
            run++;
        if (!_PageCommitPhys(page + i, run, base,
                NVX_WIN98_PC_INCR | NVX_WIN98_PC_USER |
                NVX_WIN98_PC_WRITEABLE)) {
            NvxWin98UserMapLog("commit failed pfn/run", base, run);
            if (i)
                (void)_PageDecommit(page, i, 0);
            _PageFree((void *)(uintptr_t)guardBase, 0);
            return NULL;
        }
        i += run;
    }
    if (!NvxWin98UserMapRecord(linear, pages)) {
        /* Untracked mappings could never be released: refuse instead. */
        NvxWin98UserMapLog("table full va/pages", linear, pages);
        (void)_PageDecommit(page, pages, 0);
        _PageFree((void *)(uintptr_t)guardBase, 0);
        return NULL;
    }
    __sync_fetch_and_add(&g_NvxUserMapLive, 1);
    __sync_fetch_and_add(&g_NvxUserMapLivePages, pages);
    NvxWin98UserMapLog("mapped va/pages", linear, pages);
    return (void *)(uintptr_t)linear;
}

/* Returns 1 when address was a mapping made by NvxWin98MapPagesUser. */
int NvxWin98UnmapPagesUser(void *address)
{
    uint32_t base = (uint32_t)(uintptr_t)address & NVX_WIN98_PAGE_MASK;
    uint32_t pages = base ? NvxWin98UserMapTake(base) : 0;
    if (!pages)
        return 0;
    (void)_PageDecommit(base >> 12, pages, 0);
    {
        /* Quarantine the reservation: a stale pointer in ring 3 now faults at
         * the culprit instead of scribbling over whatever Win9x places in the
         * recycled shared-arena range (kernel32 tables, VxD handle table). */
        static uint32_t quarantine[64];
        static uint32_t qHead;
        uint32_t old = quarantine[qHead];
        quarantine[qHead] = base - 0x1000U;
        qHead = (qHead + 1U) & 63U;
        if (old)
            _PageFree((void *)(uintptr_t)old, 0);
    }
    __sync_fetch_and_sub(&g_NvxUserMapLive, 1);
    __sync_fetch_and_sub(&g_NvxUserMapLivePages, pages);
    return 1;
}

void *NvxMdlMapUser(void *mdlHandle)
{
    NVX_WIN98_GART_BACKING *backing = (NVX_WIN98_GART_BACKING *)mdlHandle;
    if (!backing || backing->signature != NVX_WIN98_GART_SIGNATURE)
        return NULL;
    /* Shared-arena backings are already mapped user-writable in every
     * process: hand out that address instead of a second arena mapping.
     * NvxWin98UnmapPagesUser ignores addresses it did not map. */
    if (backing->sharedArena)
        return backing->virtualAddress;
    return NvxWin98MapPagesUser(backing->pfnArray, 0, backing->pages);
}

void NvxMdlUnmapUser(void *mdlHandle, void *userVirtual)
{
    (void)mdlHandle;
    if (userVirtual)
        (void)NvxWin98UnmapPagesUser(userVirtual);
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
    if (!mdlHandle)
        return NULL;
    if (userMode) {
        if (((NVX_WIN98_GART_BACKING *)mdlHandle)->signature ==
            NVX_WIN98_GART_SIGNATURE)
            return NvxMdlMapUser(mdlHandle);
        if (((NVX_WIN98_RM_BACKING *)mdlHandle)->signature ==
            NVX_WIN98_RM_SIGNATURE)
            return NvxWin98MapPagesUser(
                ((NVX_WIN98_RM_BACKING *)mdlHandle)->pfnArray, 0,
                ((NVX_WIN98_RM_BACKING *)mdlHandle)->pages);
        return NULL;
    }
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
    (void)contiguous;
    if (userMode && address)
        (void)NvxWin98UnmapPagesUser(address);
}
