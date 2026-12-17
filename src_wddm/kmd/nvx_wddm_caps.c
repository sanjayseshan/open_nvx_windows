/* DXGK_DRIVERCAPS / segment query filled against the real WDK layouts. */
#include <ntddk.h>
#include <windef.h>
#include <d3dkmddi.h>

static void zero(void *p, unsigned n) { unsigned char *b = p; while (n--) *b++ = 0; }

unsigned NvxCapsStructSize(void) { return (unsigned)sizeof(DXGK_DRIVERCAPS); }

long NvxFillDriverCaps(void *out, unsigned outSize)
{
    DXGK_DRIVERCAPS *c = (DXGK_DRIVERCAPS *)out;
    if (outSize < sizeof(*c))
        return (long)0xC000000DL;
    zero(out, outSize);
    c->HighestAcceptableAddress.QuadPart = 0x7FFFFFFFFFFFLL;
    c->MaxAllocationListSlotId = 16;
    c->ApertureSegmentCommitLimit = 0;
    c->MaxPointerWidth = 64;
    c->MaxPointerHeight = 64;
    c->PointerCaps.Value = 0; /* software cursor: the Win7 path composes it into the shadow (hardware pointer DDIs are not implemented) */
    c->PresentationCaps.NoScreenToScreenBlt = 1;
    c->PresentationCaps.NoOverlapScreenBlt = 1;
    c->PresentationCaps.AlignmentShift = 2;
    c->PresentationCaps.MaxTextureWidthShift = 2;
    c->PresentationCaps.MaxTextureHeightShift = 2;
    c->SchedulingCaps.MultiEngineAware = 1;
    c->GpuEngineTopology.NbAsymetricProcessingNodes = 1;
#if (DXGKDDI_INTERFACE_VERSION >= DXGKDDI_INTERFACE_VERSION_WIN7)
    c->WDDMVersion = DXGKDDI_WDDMv1;
#endif
    return 0;
}

static void *g_SegVa;
static ULONGLONG g_SegPa;
static SIZE_T g_SegSize;

static void NvxSegEnsure(void)
{
    SIZE_T sz;
    if (g_SegVa) return;
    for (sz = 64UL << 20; sz >= (16UL << 20) && !g_SegVa; sz >>= 1) {
        PHYSICAL_ADDRESS hi;
        hi.QuadPart = 0xFFFFFFFFLL;
        g_SegVa = MmAllocateContiguousMemory(sz, hi);
        if (g_SegVa) { g_SegSize = sz; g_SegPa = (ULONGLONG)MmGetPhysicalAddress(g_SegVa).QuadPart; }
    }
    if (g_SegVa) zero(g_SegVa, (unsigned)g_SegSize);
}

long NvxFillQuerySegment(void *out, unsigned outSize)
{
    DXGK_QUERYSEGMENTOUT *s = (DXGK_QUERYSEGMENTOUT *)out;
    if (outSize < sizeof(*s))
        return (long)0xC000000DL;
    s->NbSegment = 2;
    s->PagingBufferSegmentId = 2;
    s->PagingBufferSize = 65536;
    s->PagingBufferPrivateDataSize = 0;
    if (s->pSegmentDescriptor) {
        DXGK_SEGMENTDESCRIPTOR *d = s->pSegmentDescriptor;
        zero(d, 2 * sizeof(*d));
        NvxSegEnsure();
        d[0].BaseAddress.QuadPart = 0;
        d[0].CpuTranslatedAddress.QuadPart = (LONGLONG)g_SegPa;
        d[0].Size = g_SegSize ? g_SegSize : (64ULL << 20);
        d[0].Flags.CpuVisible = 1;
        d[0].Flags.CacheCoherent = 1;
        d[1].Size = 64ULL << 20;
        d[1].CommitLimit = 64ULL << 20;
        d[1].Flags.Aperture = 1;
        d[1].Flags.CpuVisible = 1;
        d[1].Flags.CacheCoherent = 1;
    }
    return 0;
}

extern void nvx_wddm_serial_puts(const char *s);
extern void nvx_wddm_serial_hex(unsigned long long v);

static void NvxDbg(const char *a, ULONGLONG v);
static void *NvxPagingPtr(UINT segId, LARGE_INTEGER segAddr, MDL *mdl, UINT mdlOff, UINT xferOff, SIZE_T size)
{
    if (segId == 1) {
        ULONGLONG off = (ULONGLONG)segAddr.QuadPart + xferOff;
        if (!g_SegVa || off > g_SegSize || size > g_SegSize - off)
            return NULL;
        return (UCHAR *)g_SegVa + off;
    }
    if (segId == 0 && mdl) {
        UCHAR *m = (UCHAR *)MmGetSystemAddressForMdlSafe(mdl, NormalPagePriority);
        return m ? m + (ULONGLONG)mdlOff * 4096 : NULL;
    }
    return NULL;
}

/* CPU-executed paging: system-memory/segment copies and fills complete synchronously; no DMA data is emitted. */
long NvxDoPaging(void *arg)
{
    DXGKARG_BUILDPAGINGBUFFER *a = (DXGKARG_BUILDPAGINGBUFFER *)arg;
    static LONG n;
    LONG k = InterlockedIncrement(&n);
    if (a->Operation == DXGK_OPERATION_TRANSFER) {
        void *src = NvxPagingPtr(a->Transfer.Source.SegmentId, a->Transfer.Source.SegmentAddress,
                                 a->Transfer.Source.pMdl, a->Transfer.MdlOffset, a->Transfer.TransferOffset, a->Transfer.TransferSize);
        void *dst = NvxPagingPtr(a->Transfer.Destination.SegmentId, a->Transfer.Destination.SegmentAddress,
                                 a->Transfer.Destination.pMdl, a->Transfer.MdlOffset, a->Transfer.TransferOffset, a->Transfer.TransferSize);
        if (k <= 12) {
            NvxDbg("NVX-WDDM: xfer srcSeg=", a->Transfer.Source.SegmentId);
            NvxDbg("NVX-WDDM:   dstSeg=", a->Transfer.Destination.SegmentId);
            NvxDbg("NVX-WDDM:   size=", a->Transfer.TransferSize);
            NvxDbg("NVX-WDDM:   off=", a->Transfer.TransferOffset);
            NvxDbg("NVX-WDDM:   srcAddr=", (ULONGLONG)a->Transfer.Source.SegmentAddress.QuadPart);
            NvxDbg("NVX-WDDM:   dstAddr=", (ULONGLONG)a->Transfer.Destination.SegmentAddress.QuadPart);
            NvxDbg("NVX-WDDM:   ok=", (src && dst) ? 1 : 0);
        }
        if (src && dst)
            RtlMoveMemory(dst, src, a->Transfer.TransferSize);
    } else if (a->Operation == DXGK_OPERATION_FILL) {
        if (a->Fill.Destination.SegmentId == 1) {
            ULONGLONG off = (ULONGLONG)a->Fill.Destination.SegmentAddress.QuadPart;
            if (g_SegVa && off <= g_SegSize && a->Fill.FillSize <= g_SegSize - off) {
                UINT *p = (UINT *)((UCHAR *)g_SegVa + off);
                SIZE_T i, cnt = a->Fill.FillSize / 4;
                for (i = 0; i < cnt; i++) p[i] = a->Fill.FillPattern;
            }
        }
    }
    return 0;
}

void NvxLogPagingBuffer(void *arg)
{
    DXGKARG_BUILDPAGINGBUFFER *a = (DXGKARG_BUILDPAGINGBUFFER *)arg;
    static LONG logged;
    if (InterlockedIncrement(&logged) > 24)
        return;
    nvx_wddm_serial_puts("NVX-WDDM:   paging op=");
    nvx_wddm_serial_hex((unsigned)a->Operation);
    nvx_wddm_serial_puts(" dmaSize=");
    nvx_wddm_serial_hex(a->DmaSize);
    nvx_wddm_serial_puts("\n");
}

/* Device/context handles and context limits follow the WDDM contract (reference: VBox WDDM). */
#define NVX_TAG 'xvNW'

long NvxCreateDeviceFill(void *arg)
{
    DXGKARG_CREATEDEVICE *a = (DXGKARG_CREATEDEVICE *)arg;
    void *dev = ExAllocatePoolWithTag(NonPagedPool, 64, NVX_TAG);
    if (!dev)
        return (long)0xC0000017L; /* STATUS_NO_MEMORY */
    zero(dev, 64);
    a->hDevice = dev;
    a->pInfo = NULL; /* obsolete output; shares storage with Flags, read Flags first if needed */
    return 0;
}

long NvxDestroyDeviceFree(void *h)
{
    if (h)
        ExFreePoolWithTag(h, NVX_TAG);
    return 0;
}

long NvxCreateContextFill(void *hDevice, void *arg)
{
    DXGKARG_CREATECONTEXT *a = (DXGKARG_CREATECONTEXT *)arg;
    void *ctx;
    (void)hDevice;
    if (a->NodeOrdinal != 0)
        return (long)0xC000000DL;
    ctx = ExAllocatePoolWithTag(NonPagedPool, 64, NVX_TAG);
    if (!ctx)
        return (long)0xC0000017L;
    zero(ctx, 64);
    a->hContext = ctx;
    a->ContextInfo.DmaBufferSize = 0x4000;
    a->ContextInfo.DmaBufferSegmentSet = 0;
    a->ContextInfo.DmaBufferPrivateDataSize = 0x1000;
    a->ContextInfo.AllocationListSize = 0xC00;
    a->ContextInfo.PatchLocationListSize = 0xC00;
    return 0;
}

long NvxDestroyContextFree(void *h)
{
    if (h)
        ExFreePoolWithTag(h, NVX_TAG);
    return 0;
}

/* Allocation private data we attach to standard allocations. */
typedef struct NVX_ALLOCINFO {
    UINT Type;       /* 1 primary, 2 shadow, 3 staging */
    UINT Width, Height, Format, Bpp, Pitch, SizeBytes;
    UINT RefreshNum, RefreshDen, SourceId;
} NVX_ALLOCINFO;

static UINT NvxBpp(UINT fmt)
{
    switch (fmt) {
    case D3DDDIFMT_R5G6B5: case D3DDDIFMT_X1R5G5B5: case D3DDDIFMT_A1R5G5B5: return 16;
    case D3DDDIFMT_R8G8B8: return 24;
    default: return 32; /* X8R8G8B8, A8R8G8B8, A2R10G10B10, ... */
    }
}

static void NvxFillAlloc(NVX_ALLOCINFO *a, UINT type, UINT w, UINT h, UINT fmt)
{
    zero(a, sizeof(*a));
    a->Type = type;
    a->Width = w;
    a->Height = h;
    a->Format = fmt;
    a->Bpp = NvxBpp(fmt);
    a->Pitch = ((w * a->Bpp / 8) + 63) & ~63U;
    a->SizeBytes = a->Pitch * h;
    a->RefreshDen = 1000;
    a->SourceId = (UINT)-1;
}

long NvxGetStandardAllocation(void *arg)
{
    DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *g = (DXGKARG_GETSTANDARDALLOCATIONDRIVERDATA *)arg;
    NVX_ALLOCINFO *a = (NVX_ALLOCINFO *)g->pAllocationPrivateDriverData;
    switch (g->StandardAllocationType) {
    case D3DKMDT_STANDARDALLOCATION_SHAREDPRIMARYSURFACE:
        if (a) {
            D3DKMDT_SHAREDPRIMARYSURFACEDATA *d = g->pCreateSharedPrimarySurfaceData;
            NvxFillAlloc(a, 1, d->Width, d->Height, d->Format);
            a->RefreshNum = d->RefreshRate.Numerator;
            a->RefreshDen = d->RefreshRate.Denominator;
            a->SourceId = d->VidPnSourceId;
        }
        break;
    case D3DKMDT_STANDARDALLOCATION_SHADOWSURFACE:
        if (a) {
            D3DKMDT_SHADOWSURFACEDATA *d = g->pCreateShadowSurfaceData;
            NvxFillAlloc(a, 2, d->Width, d->Height, d->Format);
            d->Pitch = a->Pitch;
        }
        break;
    case D3DKMDT_STANDARDALLOCATION_STAGINGSURFACE:
        if (a) {
            D3DKMDT_STAGINGSURFACEDATA *d = g->pCreateStagingSurfaceData;
            NvxFillAlloc(a, 3, d->Width, d->Height, D3DDDIFMT_X8R8G8B8);
            d->Pitch = a->Pitch;
        }
        break;
    default:
        return (long)0xC000000DL;
    }
    g->AllocationPrivateDriverDataSize = sizeof(NVX_ALLOCINFO);
    g->ResourcePrivateDriverDataSize = 0;
    return 0;
}

/* CreateAllocation: one pool object per allocation holds the NVX_ALLOCINFO the UMD/dxgkrnl gave us. */
long NvxCreateAllocationFill(void *arg)
{
    DXGKARG_CREATEALLOCATION *c = (DXGKARG_CREATEALLOCATION *)arg;
    UINT i;
    for (i = 0; i < c->NumAllocations; i++) {
        DXGK_ALLOCATIONINFO *ai = &c->pAllocationInfo[i];
        NVX_ALLOCINFO *obj;
        if (!ai->pPrivateDriverData || ai->PrivateDriverDataSize < sizeof(NVX_ALLOCINFO))
            return (long)0xC000000DL;
        obj = (NVX_ALLOCINFO *)ExAllocatePoolWithTag(NonPagedPool, sizeof(*obj), NVX_TAG);
        if (!obj)
            return (long)0xC000009AL;
        *obj = *(NVX_ALLOCINFO *)ai->pPrivateDriverData;
        ai->hAllocation = obj;
        ai->Alignment = 4096;
        ai->Size = (obj->SizeBytes + 4095) & ~4095U;
        ai->PitchAlignedSize = 0;
        ai->HintedBank.Value = 0;
        ai->PreferredSegment.Value = 0;
        ai->PreferredSegment.SegmentId0 = 1;
        ai->SupportedReadSegmentSet = 1;   /* segment id 1 -> bit 0 */
        ai->SupportedWriteSegmentSet = 1;
        ai->EvictionSegmentSet = 0;
        ai->MaximumRenamingListLength = 0;
        ai->Flags.Value = 0;
        ai->Flags.CpuVisible = 1;
        ai->pAllocationUsageHint = NULL;
        ai->AllocationPriority = 3;       /* D3DDDI_ALLOCATIONPRIORITY_NORMAL */
    }
    return 0;
}

long NvxDescribeAllocationFill(void *arg)
{
    DXGKARG_DESCRIBEALLOCATION *d = (DXGKARG_DESCRIBEALLOCATION *)arg;
    NVX_ALLOCINFO *a = (NVX_ALLOCINFO *)d->hAllocation;
    if (!a)
        return (long)0xC000000DL;
    d->Width = a->Width;
    d->Height = a->Height;
    d->Format = (D3DDDIFORMAT)a->Format;
    d->MultisampleMethod.NumSamples = 0; d->MultisampleMethod.NumQualityLevels = 0;
    d->RefreshRate.Numerator = a->RefreshNum;
    d->RefreshRate.Denominator = a->RefreshDen ? a->RefreshDen : 1000;
    d->PrivateDriverFormatAttribute = 0;
    return 0;
}

long NvxDestroyAllocationFree(void *arg)
{
    DXGKARG_DESTROYALLOCATION *d = (DXGKARG_DESTROYALLOCATION *)arg;
    UINT i;
    for (i = 0; i < d->NumAllocations; i++)
        if (d->pAllocationList[i])
            ExFreePoolWithTag(d->pAllocationList[i], NVX_TAG);
    return 0;
}

/* ---- Present / Patch / SubmitCommand / fence completion ---- */
static void NvxDbg(const char *a, ULONGLONG v)
{
    extern void nvx_wddm_serial_puts(const char *), nvx_wddm_serial_hex(unsigned long long);
    nvx_wddm_serial_puts(a); nvx_wddm_serial_hex(v); nvx_wddm_serial_puts("\n");
}

#define NVX_PRIV_MAGIC 0x5850564Eu /* 'NVPX' */
typedef struct NVX_PRIV {
    UINT magic, flags;
    void *src, *dst;
    ULONGLONG srcOff, dstOff;
    INT sl, st, sr, sb, dl, dt;
} NVX_PRIV;
#define NVX_DMA_BYTES 16

long NvxPresentFill(void *arg)
{
    DXGKARG_PRESENT *p = (DXGKARG_PRESENT *)arg;
    UINT *d = (UINT *)p->pDmaBuffer;
    NVX_PRIV *priv = (NVX_PRIV *)p->pDmaBufferPrivateData;
    if (p->DmaSize < NVX_DMA_BYTES || p->DmaBufferPrivateDataSize < sizeof(NVX_PRIV))
        return (long)0xC00000BBL;
    {
        static LONG pn;
        if (InterlockedIncrement(&pn) <= 5) {
            UINT k;
            NvxDbg("NVX-WDDM: Present flags=", p->Flags.Value);
            NvxDbg("NVX-WDDM:   listptr=", (ULONGLONG)(ULONG_PTR)p->pAllocationList);
            for (k = 0; k < 4; k++) {
                NvxDbg("NVX-WDDM:   list.h=", (ULONGLONG)(ULONG_PTR)p->pAllocationList[k].hDeviceSpecificAllocation);
                NvxDbg("NVX-WDDM:   list.pa=", (ULONGLONG)p->pAllocationList[k].PhysicalAddress.QuadPart);
            }
            NvxDbg("NVX-WDDM:   dst.rect=", ((ULONGLONG)(UINT)p->DstRect.right << 32) | (UINT)p->DstRect.bottom);
            NvxDbg("NVX-WDDM:   color=", p->Color);
            NvxDbg("NVX-WDDM:   segid=", p->DmaBufferSegmentId);
        }
    }
    {
        static LONG po;
        LONG k = InterlockedIncrement(&po);
        if (k <= 24 || p->PatchLocationListOutSize < 2) {
            static LONG small;
            if (p->PatchLocationListOutSize >= 2 || InterlockedIncrement(&small) <= 24) {
                NvxDbg("NVX-WDDM: presentfill n=", k);
                NvxDbg("NVX-WDDM:   patchOutSize=", p->PatchLocationListOutSize);
            }
        }
    }
    {
        static LONG pl;
        LONG k = InterlockedIncrement(&pl);
        if (k >= 100 && k < 112) {
            UINT q;
            NvxDbg("NVX-WDDM: presentlist n=", k);
            for (q = 0; q < 2; q++) {
                NvxDbg("NVX-WDDM:   l.h=", (ULONGLONG)(ULONG_PTR)p->pAllocationList[q].hDeviceSpecificAllocation);
                NvxDbg("NVX-WDDM:   l.pa,seg=", ((ULONGLONG)p->pAllocationList[q].PhysicalAddress.QuadPart << 8) | p->pAllocationList[q].SegmentId);
            }
            NvxDbg("NVX-WDDM:   dmasize,priv=", ((ULONGLONG)p->DmaSize << 32) | p->DmaBufferPrivateDataSize);
            NvxDbg("NVX-WDDM:   dma ptr=", (ULONGLONG)(ULONG_PTR)p->pDmaBuffer);
            NvxDbg("NVX-WDDM:   dma word2,3=", ((ULONGLONG)d[2] << 32) | d[3]);
        }
    }
    zero(priv, sizeof(*priv));
    priv->magic = NVX_PRIV_MAGIC;
    priv->flags = p->Flags.Value;
    priv->src = p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].hDeviceSpecificAllocation;
    priv->dst = p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].hDeviceSpecificAllocation;
    /* Present-time allocation list: when dxgkrnl has the allocation resident in our segment (id 1) its
     * offset is already known here, even if no Patch call follows (recycled, already-patched DMA buffer). */
    if (p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].SegmentId == 1) {
        priv->srcOff = (ULONGLONG)p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].PhysicalAddress.QuadPart;
        priv->flags |= 0x40000000u;
    }
    if (p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].SegmentId == 1) {
        priv->dstOff = (ULONGLONG)p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].PhysicalAddress.QuadPart;
        priv->flags |= 0x20000000u;
    }
    priv->sl = p->SrcRect.left; priv->st = p->SrcRect.top; priv->sr = p->SrcRect.right; priv->sb = p->SrcRect.bottom;
    priv->dl = p->DstRect.left; priv->dt = p->DstRect.top;
    d[0] = 0x4E565850u; d[1] = p->Flags.Value; d[2] = d[3] = 0;
    if (p->PatchLocationListOutSize >= 2) {
        D3DDDI_PATCHLOCATIONLIST *o = p->pPatchLocationListOut;
        zero(o, 2 * sizeof(*o));
        o[0].AllocationIndex = DXGK_PRESENT_SOURCE_INDEX;      o[0].PatchOffset = 8;
        o[1].AllocationIndex = DXGK_PRESENT_DESTINATION_INDEX; o[1].PatchOffset = 12;
        p->pPatchLocationListOut += 2;
    }
    p->pDmaBuffer = (UCHAR *)p->pDmaBuffer + NVX_DMA_BYTES;
    p->pDmaBufferPrivateData = (UCHAR *)p->pDmaBufferPrivateData + sizeof(NVX_PRIV);
    return 0;
}

static ULONGLONG g_PrimOff[2];
static NVX_ALLOCINFO *g_PrimInfo[2];
static ULONGLONG g_LastSrcOff, g_LastDstOff;

/* Resolve segment offsets of the source/destination allocations (physical = offset in segment 1). */
long NvxPatchFill(void *arg)
{
    DXGKARG_PATCH *pa = (DXGKARG_PATCH *)arg;
    NVX_PRIV *priv = (NVX_PRIV *)((UCHAR *)pa->pDmaBufferPrivateData + pa->DmaBufferPrivateDataSubmissionStartOffset);
    UINT i;
    {
        static LONG pcall;
        LONG k = InterlockedIncrement(&pcall);
        if (k <= 30) {
            NvxDbg("NVX-WDDM: patchcall n=", k);
            NvxDbg("NVX-WDDM:   magic=", priv->magic);
            NvxDbg("NVX-WDDM:   privstart,len=", ((ULONGLONG)pa->DmaBufferPrivateDataSubmissionStartOffset << 32) | pa->PatchLocationListSubmissionLength);
        }
    }
    if (priv->magic != NVX_PRIV_MAGIC)
        return 0;
    {
        static LONG pc;
        if (InterlockedIncrement(&pc) <= 6) {
            NvxDbg("NVX-WDDM: patch len=", pa->PatchLocationListSubmissionLength);
            if (pa->PatchLocationListSubmissionLength) {
                const D3DDDI_PATCHLOCATIONLIST *e0 = &pa->pPatchLocationList[pa->PatchLocationListSubmissionStart];
                NvxDbg("NVX-WDDM:   patch0.idx=", e0->AllocationIndex);
                NvxDbg("NVX-WDDM:   patch0.h=", (ULONGLONG)(ULONG_PTR)pa->pAllocationList[e0->AllocationIndex].hDeviceSpecificAllocation);
                NvxDbg("NVX-WDDM:   patch0.pa=", (ULONGLONG)pa->pAllocationList[e0->AllocationIndex].PhysicalAddress.QuadPart);
            }
        }
    }
    for (i = 0; i < pa->PatchLocationListSubmissionLength; i++) {
        const D3DDDI_PATCHLOCATIONLIST *e = &pa->pPatchLocationList[pa->PatchLocationListSubmissionStart + i];
        ULONGLONG off = (ULONGLONG)pa->pAllocationList[e->AllocationIndex].PhysicalAddress.QuadPart + e->AllocationOffset;
        void *h = pa->pAllocationList[e->AllocationIndex].hDeviceSpecificAllocation;
        (void)h;
        if (e->AllocationIndex == DXGK_PRESENT_SOURCE_INDEX) { priv->srcOff = off; priv->flags |= 0x80000000u; g_LastSrcOff = off; }
        else if (e->AllocationIndex == DXGK_PRESENT_DESTINATION_INDEX) { priv->dstOff = off; priv->flags |= 0x80000000u; g_LastDstOff = off; }
    }
    return 0;
}

typedef BOOLEAN (APIENTRY *DXGKCB_QUEUE_DPC)(HANDLE);
typedef LONG (APIENTRY *DXGKCB_SYNCHRONIZE_EXECUTION)(HANDLE, BOOLEAN (*)(PVOID), PVOID, ULONG, PBOOLEAN);
#define NVX_CB(iface, idx) (((void **)((UCHAR *)(iface) + 0x10))[(idx)])

typedef struct { void *iface; UINT fence; } NVX_FENCE_CTX;

static BOOLEAN NvxSyncSignal(PVOID ctx)
{
    NVX_FENCE_CTX *c = (NVX_FENCE_CTX *)ctx;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA n;
    zero(&n, sizeof(n));
    n.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
    n.DmaCompleted.SubmissionFenceId = c->fence;
    n.DmaCompleted.NodeOrdinal = 0;
    n.DmaCompleted.EngineOrdinal = 0;
    ((DXGKCB_NOTIFY_INTERRUPT)NVX_CB(c->iface, 14))(*(HANDLE *)((UCHAR *)c->iface + 8), &n);
    ((DXGKCB_QUEUE_DPC)NVX_CB(c->iface, 4))(*(HANDLE *)((UCHAR *)c->iface + 8));
    return TRUE;
}

extern int NvxVpQueueJob(void (*fn)(void *), void *ctx);
extern unsigned NvxVpScanoutUpload(unsigned head, unsigned w, unsigned h, const unsigned char *base, unsigned pitch, unsigned top, unsigned bottom);

typedef struct { void *iface; UINT fence; NVX_PRIV p; } NVX_JOBCTX;

static void NvxSignalFenceNow(void *iface, UINT fence)
{
    NVX_FENCE_CTX c;
    BOOLEAN ret = FALSE;
    c.iface = iface;
    c.fence = fence;
    if (iface)
        ((DXGKCB_SYNCHRONIZE_EXECUTION)NVX_CB(iface, 7))(*(HANDLE *)((UCHAR *)iface + 8), NvxSyncSignal, &c, 0, &ret);
}

static int NvxSegOk(ULONGLONG off, ULONGLONG bytes)
{
    return g_SegVa && off <= g_SegSize && bytes <= g_SegSize - off;
}


void NvxNoteSourceAddress(void *arg)
{
    DXGKARG_SETVIDPNSOURCEADDRESS *a = (DXGKARG_SETVIDPNSOURCEADDRESS *)arg;
    UINT id = a->VidPnSourceId;
    if (id > 1)
        return;
    g_PrimOff[id] = (ULONGLONG)a->PrimaryAddress.QuadPart;
    g_PrimInfo[id] = (NVX_ALLOCINFO *)a->hAllocation;
    NvxDbg("NVX-WDDM: primary source=", id);
    NvxDbg("NVX-WDDM: primary off=", g_PrimOff[id]);
    if (g_PrimInfo[id]) NvxDbg("NVX-WDDM: primary wh=", ((ULONGLONG)g_PrimInfo[id]->Width << 32) | g_PrimInfo[id]->Height);
}

static LONG g_NeedFull[2];

/* Uploads the complete primary of each active head (used once the modesets are done, and after a dropped upload). */
static void NvxRefreshAllHead(UINT head)
{
    NVX_ALLOCINFO *pi = g_PrimInfo[head];
    if (!pi || !g_SegVa || !NvxSegOk(g_PrimOff[head], (ULONGLONG)pi->Pitch * pi->Height))
        return;
    if (NvxVpScanoutUpload(head, pi->Width, pi->Height, (UCHAR *)g_SegVa + g_PrimOff[head], pi->Pitch, 0, pi->Height))
        InterlockedExchange(&g_NeedFull[head], 0);
    else
        InterlockedExchange(&g_NeedFull[head], 1);
}

void NvxRefreshAll(void)
{
    UINT head;
    for (head = 0; head < 2; head++) {
        NVX_ALLOCINFO *pi = g_PrimInfo[head];
        if (!pi || !g_SegVa || !NvxSegOk(g_PrimOff[head], (ULONGLONG)pi->Pitch * pi->Height))
            continue;
        if (NvxVpScanoutUpload(head, pi->Width, pi->Height, (UCHAR *)g_SegVa + g_PrimOff[head], pi->Pitch, 0, pi->Height))
            InterlockedExchange(&g_NeedFull[head], 0);
        else
            InterlockedExchange(&g_NeedFull[head], 1);
        NvxDbg("NVX-WDDM: refresh head=", head);
    }
}

static void NvxPresentJob(void *ctx)
{
    NVX_JOBCTX *j = (NVX_JOBCTX *)ctx;
    NVX_PRIV *p = &j->p;
    DXGK_PRESENTFLAGS fl;
    static LONG jn;
    ULONGLONG srcOff = (p->flags & (0x80000000u | 0x40000000u)) ? p->srcOff : g_LastSrcOff;
    ULONGLONG dstOff = (p->flags & (0x80000000u | 0x20000000u)) ? p->dstOff : g_LastDstOff;
    fl.Value = p->flags & 0x1FFFFFFFu;
    if (g_SegVa) {
        UINT head;
        INT w = p->sr - p->sl, h = p->sb - p->st, y;
        if (InterlockedIncrement(&jn) <= 8) {
            NvxDbg("NVX-WDDM: job flags=", p->flags);
            NvxDbg("NVX-WDDM:   srcOff=", srcOff);
            NvxDbg("NVX-WDDM:   dstOff=", dstOff);
            NvxDbg("NVX-WDDM:   w=", (UINT)w); NvxDbg("NVX-WDDM:   h=", (UINT)h);
        }
        {
            static LONG nMatch[2], nMiss;
            static LONG tick;
            LONG t = InterlockedIncrement(&tick);
            if (t % 512 == 0) {
                NvxDbg("NVX-WDDM: present stats head0=", nMatch[0]);
                NvxDbg("NVX-WDDM:   head1=", nMatch[1]);
                NvxDbg("NVX-WDDM:   miss=", nMiss);
                NvxDbg("NVX-WDDM:   prim0=", g_PrimOff[0]);
                NvxDbg("NVX-WDDM:   prim1=", g_PrimOff[1]);
            }
            for (head = 0; head < 2; head++)
                if (g_PrimInfo[head] && ((fl.Blt && dstOff == g_PrimOff[head]) || (fl.Flip && srcOff == g_PrimOff[head])))
                    break;
            if (head < 2) {
                nMatch[head]++;
                if (nMatch[head] <= 12 && head == 1) {
                    NvxDbg("NVX-WDDM: head1 present flags=", p->flags);
                    NvxDbg("NVX-WDDM:   src,dst off=", (srcOff << 32) | (dstOff & 0xffffffffULL));
                    NvxDbg("NVX-WDDM:   rect l,t=", ((ULONGLONG)(UINT)p->dl << 32) | (UINT)p->dt);
                    NvxDbg("NVX-WDDM:   w,h=", ((ULONGLONG)(UINT)w << 32) | (UINT)h);
                }
            }
            else {
                nMiss++;
                if (nMiss <= 16) {
                    NvxDbg("NVX-WDDM: present miss flags=", p->flags);
                    NvxDbg("NVX-WDDM:   srcOff=", srcOff);
                    NvxDbg("NVX-WDDM:   dstOff=", dstOff);
                    NvxDbg("NVX-WDDM:   dst l,t=", ((ULONGLONG)(UINT)p->dl << 32) | (UINT)p->dt);
                }
            }
        }
        for (head = 0; head < 2; head++) {
            NVX_ALLOCINFO *pi = g_PrimInfo[head];
            UINT pitch, W, H;
            if (!pi)
                continue;
            pitch = pi->Pitch; W = pi->Width; H = pi->Height;
            if (fl.Blt && dstOff == g_PrimOff[head]) {
                if (w > 0 && h > 0 && p->sl >= 0 && p->st >= 0 && p->dl >= 0 && p->dt >= 0 &&
                    (UINT)(p->sl + w) <= W && (UINT)(p->st + h) <= H && (UINT)(p->dl + w) <= W && (UINT)(p->dt + h) <= H &&
                    NvxSegOk(srcOff, (ULONGLONG)pitch * H) && NvxSegOk(dstOff, (ULONGLONG)pitch * H)) {
                    for (y = 0; y < h; y++)
                        RtlCopyMemory((UCHAR *)g_SegVa + dstOff + (ULONGLONG)(p->dt + y) * pitch + (ULONGLONG)p->dl * 4,
                                      (UCHAR *)g_SegVa + srcOff + (ULONGLONG)(p->st + y) * pitch + (ULONGLONG)p->sl * 4,
                                      (SIZE_T)w * 4);
                    if (InterlockedCompareExchange(&g_NeedFull[head], 0, 1) == 1 ||
                        !NvxVpScanoutUpload(head, W, H, (UCHAR *)g_SegVa + dstOff, pitch, (UINT)p->dt, (UINT)(p->dt + h)))
                        NvxRefreshAllHead(head);
                }
                break;
            }
            if (fl.Flip && srcOff == g_PrimOff[head]) {
                if (NvxSegOk(srcOff, (ULONGLONG)pitch * H))
                    if (!NvxVpScanoutUpload(head, W, H, (UCHAR *)g_SegVa + srcOff, pitch, 0, H))
                        InterlockedExchange(&g_NeedFull[head], 1);
                break;
            }
        }
    }
    NvxSignalFenceNow(j->iface, j->fence);
    ExFreePoolWithTag(j, NVX_TAG);
}

/* ---- Direct-draw sync -------------------------------------------------------------------------
 * The primary is CpuVisible: GDI may draw into it directly, and dxgkrnl then sends no Present for
 * that source (head 1 only ever got a handful). Our scanout is a copy, so a poll compares each head's
 * primary with the last uploaded copy and uploads the changed row range. Runs on the present worker. */
static UCHAR *g_PollCache[2];
static LONG g_PollBusy;

static void NvxPollJob(void *ctx)
{
    UINT head;
    (void)ctx;
    for (head = 0; head < 2; head++) {
        NVX_ALLOCINFO *pi = g_PrimInfo[head];
        UINT pitch, W, H, y, top, bottom;
        const UCHAR *base;
        if (!pi || !g_SegVa)
            continue;
        pitch = pi->Pitch; W = pi->Width; H = pi->Height;
        if (!pitch || !W || !H || !NvxSegOk(g_PrimOff[head], (ULONGLONG)pitch * H))
            continue;
        if (!g_PollCache[head]) {
            g_PollCache[head] = (UCHAR *)ExAllocatePoolWithTag(PagedPool, (SIZE_T)pitch * H, NVX_TAG);
            if (!g_PollCache[head])
                continue;
            RtlZeroMemory(g_PollCache[head], (SIZE_T)pitch * H);
        }
        base = (const UCHAR *)g_SegVa + g_PrimOff[head];
        top = H; bottom = 0;
        for (y = 0; y < H; y++) {
            if (RtlCompareMemory(base + (ULONGLONG)y * pitch, g_PollCache[head] + (ULONGLONG)y * pitch, (SIZE_T)W * 4) != (SIZE_T)W * 4) {
                if (y < top) top = y;
                bottom = y + 1;
            }
        }
        if (top < bottom) {
            static LONG pu[2], pf[2];
            UINT okp = NvxVpScanoutUpload(head, W, H, base, pitch, top, bottom);
            LONG n = okp ? ++pu[head] : ++pf[head];
            if (n <= 6 || (n % 256) == 0) {
                NvxDbg(okp ? "NVX-WDDM: poll upload ok head=" : "NVX-WDDM: poll upload FAIL head=", head);
                NvxDbg("NVX-WDDM:   top,bottom=", ((ULONGLONG)top << 32) | bottom);
                NvxDbg("NVX-WDDM:   count=", n);
            }
            if (okp)
                RtlCopyMemory(g_PollCache[head] + (ULONGLONG)top * pitch, base + (ULONGLONG)top * pitch, (SIZE_T)(bottom - top) * pitch);
        }
    }
    InterlockedExchange(&g_PollBusy, 0);
}

/* Called from the shim's poll thread; queues at most one sync job at a time. */
void NvxPollTick(void)
{
    if (!g_SegVa || (!g_PrimInfo[0] && !g_PrimInfo[1]))
        return;
    if (InterlockedCompareExchange(&g_PollBusy, 1, 0) == 0)
        if (!NvxVpQueueJob(NvxPollJob, NULL))
            InterlockedExchange(&g_PollBusy, 0);
}

/* Queues the present work (CPU blit + scanout upload) and signals the fence when it finishes. */
static LONG g_SubmitCount;

UINT NvxSubmitCommandComplete(void *iface, void *arg)
{
    DXGKARG_SUBMITCOMMAND *s = (DXGKARG_SUBMITCOMMAND *)arg;
    NVX_PRIV *priv = s->pDmaBufferPrivateData ?
        (NVX_PRIV *)((UCHAR *)s->pDmaBufferPrivateData + s->DmaBufferPrivateDataSubmissionStartOffset) : NULL;
    UINT fence = s->SubmissionFenceId;
    LONG n = InterlockedIncrement(&g_SubmitCount);
    if (n <= 12) {
        NvxDbg("NVX-WDDM: submit n=", n);
        NvxDbg("NVX-WDDM:   magic=", priv ? priv->magic : 0);
        NvxDbg("NVX-WDDM:   flags=", priv ? priv->flags : 0);
        NvxDbg("NVX-WDDM:   privbytes=", s->DmaBufferPrivateDataSubmissionEndOffset - s->DmaBufferPrivateDataSubmissionStartOffset);
        NvxDbg("NVX-WDDM:   srcOff=", priv ? priv->srcOff : 0);
        NvxDbg("NVX-WDDM:   dstOff=", priv ? priv->dstOff : 0);
    }
    if (priv && s->DmaBufferPrivateDataSubmissionEndOffset - s->DmaBufferPrivateDataSubmissionStartOffset >= sizeof(NVX_PRIV)
        && priv->magic == NVX_PRIV_MAGIC) {
        NVX_JOBCTX *j = (NVX_JOBCTX *)ExAllocatePoolWithTag(NonPagedPool, sizeof(*j), NVX_TAG);
        if (j) {
            j->iface = iface; j->fence = fence; j->p = *priv;
            if (NvxVpQueueJob(NvxPresentJob, j))
                return fence;
            ExFreePoolWithTag(j, NVX_TAG);
        }
    }
    NvxSignalFenceNow(iface, fence);
    return fence;
}

void NvxNotifyDpc(void *iface)
{
    if (iface)
        ((DXGKCB_NOTIFY_DPC)NVX_CB(iface, 15))(*(HANDLE *)((UCHAR *)iface + 8));
}
