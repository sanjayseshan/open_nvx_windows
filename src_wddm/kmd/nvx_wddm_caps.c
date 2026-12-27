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
    c->PointerCaps.Value = 7; /* Monochrome | Color | MaskedColor: hardware cursor through the NVKMS cursor IOCTLs */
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
/* Segment 1 is real video memory when g_SegVram: an RM VIDMEM allocation with the NVKMS scanout contract, CPU-visible through BAR1
 * (VirtualBox-style VRAM segment: primaries are scanned out in place from their segment offset, no copy to a separate scanout). */
static int g_SegVram;
static unsigned g_SegRmClient, g_SegRmMem;
extern int NvxVpSegmentAlloc(unsigned long long bytes, void **cpu, unsigned *client, unsigned *memory);
extern void nvx_wddm_serial_puts(const char *s);
extern void nvx_wddm_serial_hex(unsigned long long v);

/* BAR1 is write-combined: CPU writes are fast but plain loads are uncached (~25 MB/s measured). Reads of the VRAM segment use
 * SSE4.1 streaming loads (MOVNTDQA), which fetch whole write-combining lines. x64 kernel code may use XMM registers directly. */
#if defined(__x86_64__)
#include <immintrin.h>
static int g_HaveSse41 = -1;
static int NvxSse41(void)
{
    if (g_HaveSse41 < 0) {
        unsigned a, b, c, d;
        __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        g_HaveSse41 = (c >> 19) & 1;
    }
    return g_HaveSse41;
}
__attribute__((target("sse4.1"))) static void NvxStreamCopy(void *dst, const void *src, SIZE_T n)
{
    UCHAR *d = (UCHAR *)dst;
    const UCHAR *s = (const UCHAR *)src;
    if (!g_SegVram || !NvxSse41() || (((ULONG_PTR)s ^ (ULONG_PTR)d) & 15)) {
        RtlCopyMemory(d, s, n);
        return;
    }
    while (n && ((ULONG_PTR)s & 15)) { *d++ = *s++; n--; }
    while (n >= 64) {
        __m128i x0 = _mm_stream_load_si128((__m128i *)(s + 0));
        __m128i x1 = _mm_stream_load_si128((__m128i *)(s + 16));
        __m128i x2 = _mm_stream_load_si128((__m128i *)(s + 32));
        __m128i x3 = _mm_stream_load_si128((__m128i *)(s + 48));
        _mm_store_si128((__m128i *)(d + 0), x0);
        _mm_store_si128((__m128i *)(d + 16), x1);
        _mm_store_si128((__m128i *)(d + 32), x2);
        _mm_store_si128((__m128i *)(d + 48), x3);
        s += 64; d += 64; n -= 64;
    }
    while (n >= 16) {
        _mm_store_si128((__m128i *)d, _mm_stream_load_si128((__m128i *)s));
        s += 16; d += 16; n -= 16;
    }
    while (n--) *d++ = *s++;
}
#else
static void NvxStreamCopy(void *dst, const void *src, SIZE_T n) { RtlCopyMemory(dst, src, n); }
#endif

/* The UMD GPU-copied a frame into the allocation at segment offset 'off'; the next Blt present to that destination
 * must not overwrite it with the (stale) CPU-side source. */
static volatile LONG g_GpuPresentPending[2];   /* per head: GPU frames written to that head's primary, not yet matched by a Blt present */
static ULONGLONG g_PrimOff[2];
void NvxNoteGpuPresent(unsigned long long off)
{
    unsigned head;
    for (head = 0; head < 2; head++)
        if (off == g_PrimOff[head]) {
            InterlockedExchange(&g_GpuPresentPending[head], 1);  /* a flag, not a count: flips never consume it */
            return;
        }
}

/* Offset inside the VRAM segment of the page that user-mode VA 'va' (current process) maps, or ~0. */
ULONGLONG NvxSegOffsetFromUserVa(void *va, ULONGLONG bytes)
{
    ULONGLONG pa;
    if (!g_SegVram || !va) return ~0ULL;
    pa = (ULONGLONG)MmGetPhysicalAddress(va).QuadPart;
    if (pa < g_SegPa || pa >= g_SegPa + g_SegSize || bytes > g_SegSize - (pa - g_SegPa)) return ~0ULL;
    return pa - g_SegPa;
}

static int NvxSegTryVram(void)
{
    /* The whole segment stays mapped in BAR1 (256 MB without resizable BAR), next to the scanout
     * buffers. NVK maps its host-visible VRAM from the same window, so leave room for it. */
    static const ULONG mb[] = { 96, 80, 64 };
    UINT t;
    for (t = 0; t < sizeof(mb) / sizeof(mb[0]); t++) {
        SIZE_T sz = (SIZE_T)mb[t] << 20, off;
        void *rmVa = NULL;
        unsigned client = 0;
        unsigned h = 0;
        if (!NvxVpSegmentAlloc(sz, &rmVa, &client, &h))
            h = 0;
        ULONGLONG pa;
        PHYSICAL_ADDRESS ppa;
        if (!h || !rmVa)
            continue;
        /* dxgkrnl maps segment pages for Lock from CpuTranslatedAddress + offset: the BAR1 range must be physically contiguous. */
        pa = (ULONGLONG)MmGetPhysicalAddress(rmVa).QuadPart;
        for (off = 0; off < sz; off += 4096)
            if ((ULONGLONG)MmGetPhysicalAddress((UCHAR *)rmVa + off).QuadPart != pa + off)
                break;
        nvx_wddm_serial_puts("NVX-WDDM: VRAM segment MB="); nvx_wddm_serial_hex(mb[t]);
        nvx_wddm_serial_puts(" rmMem="); nvx_wddm_serial_hex(h);
        nvx_wddm_serial_puts(" pa="); nvx_wddm_serial_hex(pa);
        nvx_wddm_serial_puts(off == sz ? " contiguous\n" : " NOT contiguous\n");
        if (off != sz)
            return 0; /* leave it allocated; fall back to host RAM */
        ppa.QuadPart = (LONGLONG)pa;
        g_SegVa = MmMapIoSpace(ppa, sz, MmWriteCombined);
        if (!g_SegVa)
            g_SegVa = rmVa;
        g_SegPa = pa;
        g_SegSize = sz;
        g_SegRmClient = client;
        g_SegRmMem = h;
        g_SegVram = 1;
        return 1;
    }
    nvx_wddm_serial_puts("NVX-WDDM: VRAM segment allocation failed; host RAM fallback\n");
    return 0;
}

/* Segment 2 (VRAM mode only): host-RAM memory segment for everything the CPU renders into or reads back (GDI shadow/staging, D3D
 * textures and render targets of the CPU renderer). BAR1 reads are uncached, so only scanout surfaces live in video memory. */
static void *g_HostVa;
static ULONGLONG g_HostPa;
static SIZE_T g_HostSize;
#define NVX_HOST_BIT (1ULL << 40)   /* "virtual offset" tag: offset in segment 2 instead of segment 1 */

static ULONGLONG NvxVOff(UINT seg, ULONGLONG off)
{
    return (seg == 2 && g_HostVa) ? (off | NVX_HOST_BIT) : off;
}

/* CPU pointer for `bytes` at a virtual offset, NULL when out of range. */
static UCHAR *NvxVPtr(ULONGLONG voff, ULONGLONG bytes)
{
    if (voff & NVX_HOST_BIT) {
        ULONGLONG off = voff & ~NVX_HOST_BIT;
        if (!g_HostVa || off > g_HostSize || bytes > g_HostSize - off)
            return NULL;
        return (UCHAR *)g_HostVa + off;
    }
    if (!g_SegVa || voff > g_SegSize || bytes > g_SegSize - voff)
        return NULL;
    return (UCHAR *)g_SegVa + voff;
}

static void NvxHostSegEnsure(void)
{
    SIZE_T sz;
    for (sz = 256UL << 20; sz >= (32UL << 20) && !g_HostVa; sz >>= 1) {
        PHYSICAL_ADDRESS hi;
        hi.QuadPart = 0xFFFFFFFFLL;
        g_HostVa = MmAllocateContiguousMemory(sz, hi);
        if (g_HostVa) { g_HostSize = sz; g_HostPa = (ULONGLONG)MmGetPhysicalAddress(g_HostVa).QuadPart; }
    }
    if (g_HostVa) {
        zero(g_HostVa, (unsigned)g_HostSize);
        nvx_wddm_serial_puts("NVX-WDDM: host segment MB="); nvx_wddm_serial_hex(g_HostSize >> 20); nvx_wddm_serial_puts("\n");
    }
}

static void NvxSegEnsure(void)
{
    SIZE_T sz;
    if (g_SegVa) return;
    { extern void NvxVpWaitReady(void); NvxVpWaitReady(); } /* RM/NVKMS must be up to allocate video memory */
    {   /* the miniport can still be finishing RM bring-up (GSP VA space): retry before falling back to host RAM */
        int tries;
        for (tries = 0; tries < 20 && !g_SegVa; tries++) {
            if (NvxSegTryVram()) break;
            if (g_SegVa) break;
            { LARGE_INTEGER d; d.QuadPart = -5000000LL; KeDelayExecutionThread(KernelMode, FALSE, &d); }
        }
    }
    if (g_SegVa && g_SegVram) {
        zero(g_SegVa, (unsigned)g_SegSize);
        NvxHostSegEnsure();
        return;
    }
    for (sz = 256UL << 20; sz >= (16UL << 20) && !g_SegVa; sz >>= 1) {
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
    UINT n, ap;
    if (outSize < sizeof(*s))
        return (long)0xC000000DL;
    NvxSegEnsure();
    n = (g_SegVram && g_HostVa) ? 3 : 2;   /* VRAM [+ host RAM] + aperture */
    ap = n - 1;                            /* descriptor index of the aperture */
    s->NbSegment = n;
    s->PagingBufferSegmentId = n;
    s->PagingBufferSize = 65536;
    s->PagingBufferPrivateDataSize = 0;
    if (s->pSegmentDescriptor) {
        DXGK_SEGMENTDESCRIPTOR *d = s->pSegmentDescriptor;
        zero(d, n * sizeof(*d));
        d[0].BaseAddress.QuadPart = 0;
        d[0].CpuTranslatedAddress.QuadPart = (LONGLONG)g_SegPa;
        d[0].Size = g_SegSize ? g_SegSize : (64ULL << 20);
        d[0].Flags.CpuVisible = 1;
        d[0].Flags.CacheCoherent = g_SegVram ? 0 : 1; /* BAR1 video memory is not snooped */
        if (n == 3) {
            d[1].BaseAddress.QuadPart = 0;
            d[1].CpuTranslatedAddress.QuadPart = (LONGLONG)g_HostPa;
            d[1].Size = g_HostSize;
            d[1].Flags.CpuVisible = 1;
            d[1].Flags.CacheCoherent = 1;
        }
        d[ap].Size = 1024ULL << 20;       /* DWM budgets against dedicated+shared video memory */
        d[ap].CommitLimit = 1024ULL << 20;
        d[ap].Flags.Aperture = 1;
        d[ap].Flags.CpuVisible = 1;
        d[ap].Flags.CacheCoherent = 1;
    }
    return 0;
}

extern void nvx_wddm_serial_puts(const char *s);
extern void nvx_wddm_serial_hex(unsigned long long v);

static void NvxDbg(const char *a, ULONGLONG v);
static void *NvxPagingPtr(UINT segId, LARGE_INTEGER segAddr, MDL *mdl, UINT mdlOff, UINT xferOff, SIZE_T size)
{
    if (segId == 1 || (segId == 2 && g_HostVa))
        return NvxVPtr(NvxVOff(segId, (ULONGLONG)segAddr.QuadPart + xferOff), size);
    if (segId == 0 && mdl) {
        UCHAR *m;
        ULONGLONG start = (ULONGLONG)mdlOff * 4096;
        ULONGLONG have = MmGetMdlByteCount(mdl);
        /* bounds: a transfer larger than the MDL would run off the system mapping and fault in nonpaged memory (bugcheck 0x50) */
        if (start > have || (ULONGLONG)size > have - start) {
            static LONG bad;
            if (InterlockedIncrement(&bad) <= 8) {
                nvx_wddm_serial_puts("NVX-WDDM: paging MDL too small have="); nvx_wddm_serial_hex(have);
                nvx_wddm_serial_puts(" start="); nvx_wddm_serial_hex(start);
                nvx_wddm_serial_puts(" size="); nvx_wddm_serial_hex(size); nvx_wddm_serial_puts("\n");
            }
            return NULL;
        }
        m = (UCHAR *)MmGetSystemAddressForMdlSafe(mdl, NormalPagePriority);
        return m ? m + start : NULL;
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
        if (src && dst) {
            if (a->Transfer.Source.SegmentId == 1 && a->Transfer.Destination.SegmentId != 1)
                NvxStreamCopy(dst, src, a->Transfer.TransferSize);   /* video memory -> system memory */
            else
                RtlMoveMemory(dst, src, a->Transfer.TransferSize);
        }
    } else if (a->Operation == DXGK_OPERATION_FILL) {
        UINT fs = a->Fill.Destination.SegmentId;
        if (fs == 1 || (fs == 2 && g_HostVa)) {
            UINT *p = (UINT *)NvxVPtr(NvxVOff(fs, (ULONGLONG)a->Fill.Destination.SegmentAddress.QuadPart), a->Fill.FillSize);
            if (p) {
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
    { extern void NvxVpWaitReady(void); NvxVpWaitReady(); }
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
static NVX_ALLOCINFO *g_PrimInfo[2];
static UINT g_PrimPitch[2], g_PrimW[2], g_PrimH[2];   /* by value: g_PrimInfo[] dangles once dxgkrnl frees the allocation */

/* Primary of head 0 (segment offset, pitch, size) for GPU presents whose destination the runtime leaves to the KMD. */
int NvxGetPrimary(unsigned head, unsigned long long *off, unsigned *pitch, unsigned *w, unsigned *h)
{
    if (head > 1 || !g_PrimPitch[head] || !g_SegVram) return 0;
    *off = g_PrimOff[head]; *pitch = g_PrimPitch[head]; *w = g_PrimW[head]; *h = g_PrimH[head];
    return 1;
}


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
void NvxLogCreateAlloc(void *arg)
{
    extern void nvx_wddm_serial_puts(const char *), nvx_wddm_serial_hex(unsigned long long);
    DXGKARG_CREATEALLOCATION *c = (DXGKARG_CREATEALLOCATION *)arg;
    nvx_wddm_serial_puts("NVX-WDDM:   create flags="); nvx_wddm_serial_hex(c->Flags.Value);
    nvx_wddm_serial_puts(" n="); nvx_wddm_serial_hex(c->NumAllocations);
    nvx_wddm_serial_puts(" resPriv="); nvx_wddm_serial_hex(c->PrivateDriverDataSize);
    nvx_wddm_serial_puts(" hRes="); nvx_wddm_serial_hex((ULONGLONG)(ULONG_PTR)c->hResource);
    nvx_wddm_serial_puts("\n");
}

void NvxLogOpenAlloc(void *arg)
{
    extern void nvx_wddm_serial_puts(const char *), nvx_wddm_serial_hex(unsigned long long);
    DXGKARG_OPENALLOCATION *o = (DXGKARG_OPENALLOCATION *)arg;
    UINT i;
    nvx_wddm_serial_puts("NVX-WDDM:   open flags="); nvx_wddm_serial_hex(o->Flags.Value);
    nvx_wddm_serial_puts(" n="); nvx_wddm_serial_hex(o->NumAllocations);
    nvx_wddm_serial_puts(" priv="); nvx_wddm_serial_hex(o->PrivateDriverSize);
    for (i = 0; i < o->NumAllocations && i < 2; i++) {
        nvx_wddm_serial_puts(" hAlloc="); nvx_wddm_serial_hex(o->pOpenAllocation[i].hAllocation);
        nvx_wddm_serial_puts(" hDev="); nvx_wddm_serial_hex((ULONGLONG)(ULONG_PTR)o->pOpenAllocation[i].hDeviceSpecificAllocation);
        nvx_wddm_serial_puts(" pd="); nvx_wddm_serial_hex(o->pOpenAllocation[i].PrivateDriverDataSize);
    }
    nvx_wddm_serial_puts("\n");
}

/* Per-open handle: a private copy of the allocation description (hDeviceSpecificAllocation). */
long NvxOpenAllocationFill(void *arg)
{
    DXGKARG_OPENALLOCATION *o = (DXGKARG_OPENALLOCATION *)arg;
    UINT i;
    for (i = 0; i < o->NumAllocations; i++) {
        DXGK_OPENALLOCATIONINFO *oi = &o->pOpenAllocation[i];
        NVX_ALLOCINFO *h;
        if (!oi->pPrivateDriverData || oi->PrivateDriverDataSize < sizeof(NVX_ALLOCINFO))
            return (long)0xC000000DL;
        h = (NVX_ALLOCINFO *)ExAllocatePoolWithTag(NonPagedPool, sizeof(*h), NVX_TAG);
        if (!h)
            return (long)0xC000009AL;
        *h = *(NVX_ALLOCINFO *)oi->pPrivateDriverData;
        oi->hDeviceSpecificAllocation = h;
    }
    return 0;
}

long NvxCloseAllocationFree(void *arg)
{
    DXGKARG_CLOSEALLOCATION *c = (DXGKARG_CLOSEALLOCATION *)arg;
    UINT i;
    for (i = 0; i < c->NumAllocations; i++)
        if (c->pOpenHandleList[i])
            ExFreePoolWithTag(c->pOpenHandleList[i], NVX_TAG);
    return 0;
}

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
        if (g_SegVram && g_HostVa && obj->Type != 1 && obj->SourceId == (UINT)-1) {
            /* not a scanout surface: host-RAM segment (fast CPU access), video memory only as a fallback */
            ai->PreferredSegment.SegmentId0 = 2;
            ai->PreferredSegment.SegmentId1 = 1;
            ai->SupportedReadSegmentSet = 3;
            ai->SupportedWriteSegmentSet = 3;
        }
        ai->EvictionSegmentSet = 0;
        ai->MaximumRenamingListLength = 0;
        ai->Flags.Value = 0;
        ai->Flags.CpuVisible = 1;
        if (obj->Type == 5)            /* shared resource: dxgkrnl rejects a shared allocation that is CpuVisible (h143 sweep) */
            ai->Flags.CpuVisible = 0;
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
#define NVX_PRESENT_RECTS 32
typedef struct NVX_PRIV {
    UINT magic, flags;
    void *src, *dst;
    ULONGLONG srcOff, dstOff;
    INT sl, st, sr, sb, dl, dt;
    UINT srcPitch, srcW, srcH;      /* source allocation layout (a window's back buffer is smaller than the primary) */
    UINT dstPitch, dstW, dstH;      /* destination layout: the primary, or a redirected window surface */
    UINT nRects;                    /* visible parts of the destination; 0 = the whole of DstRect */
    RECT rects[NVX_PRESENT_RECTS];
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
    if (p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].SegmentId == 1 || p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].SegmentId == 2) {
        priv->srcOff = NvxVOff(p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].SegmentId,
                               (ULONGLONG)p->pAllocationList[DXGK_PRESENT_SOURCE_INDEX].PhysicalAddress.QuadPart);
        priv->flags |= 0x40000000u;
    }
    if (p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].SegmentId == 1 || p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].SegmentId == 2) {
        priv->dstOff = NvxVOff(p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].SegmentId,
                               (ULONGLONG)p->pAllocationList[DXGK_PRESENT_DESTINATION_INDEX].PhysicalAddress.QuadPart);
        priv->flags |= 0x20000000u;
    }
    priv->sl = p->SrcRect.left; priv->st = p->SrcRect.top; priv->sr = p->SrcRect.right; priv->sb = p->SrcRect.bottom;
    priv->dl = p->DstRect.left; priv->dt = p->DstRect.top;
    if (priv->src) {
        const NVX_ALLOCINFO *si = (const NVX_ALLOCINFO *)priv->src;
        priv->srcPitch = si->Pitch; priv->srcW = si->Width; priv->srcH = si->Height;
    }
    if (priv->dst) {
        const NVX_ALLOCINFO *di = (const NVX_ALLOCINFO *)priv->dst;
        priv->dstPitch = di->Pitch; priv->dstW = di->Width; priv->dstH = di->Height;
    }
    if (p->SubRectCnt && p->SubRectCnt <= NVX_PRESENT_RECTS && p->pDstSubRects) {
        UINT r;
        priv->nRects = p->SubRectCnt;
        for (r = 0; r < p->SubRectCnt; r++)
            priv->rects[r] = p->pDstSubRects[r];
    }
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

/* DxgkDdiRender: the UMD renders through the escape channel, so a render submission carries no work. It exists because
 * the D3D9 runtime attaches its present history token to it, which is how DWM learns that a window surface changed.
 * Emit an empty DMA buffer; SubmitCommand completes its fence at once. */
long NvxRenderFill(void *arg)
{
    DXGKARG_RENDER *p = (DXGKARG_RENDER *)arg;
    if (p->DmaSize < NVX_DMA_BYTES || p->DmaBufferPrivateDataSize < sizeof(NVX_PRIV))
        return (long)0xC01E0001L; /* STATUS_GRAPHICS_INSUFFICIENT_DMA_BUFFER */
    zero(p->pDmaBufferPrivateData, sizeof(NVX_PRIV));
    /* A present record with no flags: it goes through the present worker like any blit, so its fence is reported after
     * those of the presents queued before it (dxgkrnl requires fences to complete in order). */
    ((NVX_PRIV *)p->pDmaBufferPrivateData)->magic = NVX_PRIV_MAGIC;
    zero(p->pDmaBuffer, NVX_DMA_BYTES);
    p->pDmaBuffer = (UCHAR *)p->pDmaBuffer + NVX_DMA_BYTES;
    p->pDmaBufferPrivateData = (UCHAR *)p->pDmaBufferPrivateData + sizeof(NVX_PRIV);
    p->MultipassOffset = 0;
    return 0;
}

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
        ULONGLONG off = NvxVOff(pa->pAllocationList[e->AllocationIndex].SegmentId,
                                (ULONGLONG)pa->pAllocationList[e->AllocationIndex].PhysicalAddress.QuadPart + e->AllocationOffset);
        void *h = pa->pAllocationList[e->AllocationIndex].hDeviceSpecificAllocation;
        (void)h;
        if (e->AllocationIndex == DXGK_PRESENT_SOURCE_INDEX) { priv->srcOff = off; priv->flags |= 0x80000000u; g_LastSrcOff = off; }
        else if (e->AllocationIndex == DXGK_PRESENT_DESTINATION_INDEX) { priv->dstOff = off; priv->flags |= 0x80000000u; g_LastDstOff = off; }
    }
    return 0;
}

typedef BOOLEAN (APIENTRY *DXGKCB_QUEUE_DPC)(HANDLE);
typedef LONG (APIENTRY *DXGKCB_SYNCHRONIZE_EXECUTION)(HANDLE, BOOLEAN (APIENTRY *)(PVOID), PVOID, ULONG, PBOOLEAN);
#define NVX_CB(iface, idx) (((void **)((UCHAR *)(iface) + 8 + sizeof(void *)))[(idx)]) /* Size,Version,DeviceHandle, then the callbacks */

typedef struct { void *iface; UINT fence; } NVX_FENCE_CTX;

/* Last fence reported to dxgkrnl as completed (DxgkDdiQueryCurrentFence). */
volatile UINT g_NvxDoneFence;

static BOOLEAN APIENTRY NvxSyncSignal(PVOID ctx)
{
    NVX_FENCE_CTX *c = (NVX_FENCE_CTX *)ctx;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA n;
    zero(&n, sizeof(n));
    g_NvxDoneFence = c->fence;
    n.InterruptType = DXGK_INTERRUPT_DMA_COMPLETED;
    n.DmaCompleted.SubmissionFenceId = c->fence;
    n.DmaCompleted.NodeOrdinal = 0;
    n.DmaCompleted.EngineOrdinal = 0;
    ((DXGKCB_NOTIFY_INTERRUPT)NVX_CB(c->iface, 14))(*(HANDLE *)((UCHAR *)c->iface + 8), &n);
    ((DXGKCB_QUEUE_DPC)NVX_CB(c->iface, 4))(*(HANDLE *)((UCHAR *)c->iface + 8));
    return TRUE;
}

extern int NvxVpQueueJob(void (*fn)(void *), void *ctx);
extern int NvxVpSegmentCopy(unsigned long long dstOff, unsigned long long srcOff, unsigned pitch, unsigned bytesPerLine, unsigned lines);
extern int NvxVpSegmentCopy2(unsigned long long dstOff, unsigned long long srcOff, unsigned pitch, unsigned srcPitch, unsigned bytesPerLine, unsigned lines);
extern unsigned NvxVpScanoutUpload(unsigned head, unsigned w, unsigned h, const unsigned char *base, unsigned pitch, unsigned top, unsigned bottom);

typedef struct { void *iface; UINT fence; NVX_PRIV p;  } NVX_JOBCTX;

static void NvxSignalFenceNow(void *iface, UINT fence)
{
    NVX_FENCE_CTX c;
    BOOLEAN ret = FALSE;
    c.iface = iface;
    c.fence = fence;
    {
        LONG st = -1;
        if (iface)
            st = ((DXGKCB_SYNCHRONIZE_EXECUTION)NVX_CB(iface, 7))(*(HANDLE *)((UCHAR *)iface + 8), NvxSyncSignal, &c, 0, &ret);
    }
}

static int NvxSegOk(ULONGLONG voff, ULONGLONG bytes)
{
    return NvxVPtr(voff, bytes) != NULL;
}


extern unsigned NvxVpFlip(unsigned head, unsigned client, unsigned mem, unsigned long long memBytes, unsigned long long off,
                          unsigned pitch, unsigned w, unsigned h);
static volatile LONG g_FlipReady;        /* modesets done: flips may be issued */
static volatile LONG g_FlipQueued[2];
#ifdef __i386__
/* ntoskrnl on x86 exports no InterlockedExchange64; use a cmpxchg8b loop. */
static __inline__ LONGLONG NvxInterlockedExchange64(volatile LONGLONG *p, LONGLONG v)
{
    LONGLONG o;
    do { o = *p; } while (!__sync_bool_compare_and_swap(p, o, v));
    return o;
}
#define InterlockedExchange64 NvxInterlockedExchange64
#endif
static volatile LONGLONG g_ScanOff[2];   /* segment address each head is scanning out (reported with CRTC_VSYNC) */

/* Worker: scan head `head` out from its current primary's offset in the VRAM segment. */
static void NvxFlipJob(void *ctx)
{
    UINT head = (UINT)(ULONG_PTR)ctx;
    NVX_ALLOCINFO *pi;
    ULONGLONG off;
    static LONG nf;
    InterlockedExchange(&g_FlipQueued[head], 0);
    pi = g_PrimInfo[head];
    off = g_PrimOff[head];
    if (!pi || !g_SegVram || !NvxSegOk(off, (ULONGLONG)pi->Pitch * pi->Height))
        return;
    if (NvxVpFlip(head, g_SegRmClient, g_SegRmMem, g_SegSize, off, pi->Pitch, pi->Width, pi->Height)) {
        InterlockedExchange64(&g_ScanOff[head], (LONGLONG)off);
        if (InterlockedIncrement(&nf) <= 8) {
            NvxDbg("NVX-WDDM: flipped head=", head);
            NvxDbg("NVX-WDDM:   off=", off);
        }
    }
}

static void NvxQueueFlip(UINT head)
{
    if (!g_SegVram || !g_FlipReady || head > 1)
        return;
    if (InterlockedCompareExchange(&g_FlipQueued[head], 1, 0) == 0)
        if (!NvxVpQueueJob(NvxFlipJob, (void *)(ULONG_PTR)head))
            InterlockedExchange(&g_FlipQueued[head], 0);
}

void NvxNoteSourceAddress(void *arg)
{
    DXGKARG_SETVIDPNSOURCEADDRESS *a = (DXGKARG_SETVIDPNSOURCEADDRESS *)arg;
    UINT id = a->VidPnSourceId;
    if (id > 1)
        return;
    g_PrimOff[id] = (ULONGLONG)a->PrimaryAddress.QuadPart;
    g_PrimInfo[id] = (NVX_ALLOCINFO *)a->hAllocation;
    if (g_PrimInfo[id] && g_PrimInfo[id]->Pitch && g_PrimInfo[id]->Width) {
        g_PrimPitch[id] = g_PrimInfo[id]->Pitch; g_PrimW[id] = g_PrimInfo[id]->Width; g_PrimH[id] = g_PrimInfo[id]->Height;
    }
    NvxDbg("NVX-WDDM: primary source=", id);
    NvxDbg("NVX-WDDM: primary off=", g_PrimOff[id]);
    if (g_PrimInfo[id]) NvxDbg("NVX-WDDM: primary wh=", ((ULONGLONG)g_PrimInfo[id]->Width << 32) | g_PrimInfo[id]->Height);
    if (g_SegVram)
        NvxQueueFlip(id);
    else
        InterlockedExchange64(&g_ScanOff[id], (LONGLONG)g_PrimOff[id]); /* host-RAM fallback: the primary is uploaded, not flipped */
}

static LONG g_NeedFull[2];

/* Uploads the complete primary of each active head (used once the modesets are done, and after a dropped upload). */
static void NvxRefreshAllHead(UINT head)
{
    NVX_ALLOCINFO *pi = g_PrimInfo[head];
    if (g_SegVram)
        return; /* scanned out in place */
    if (!pi || !g_SegVa || !NvxSegOk(g_PrimOff[head], (ULONGLONG)pi->Pitch * pi->Height))
        return;
    if (NvxVpScanoutUpload(head, pi->Width, pi->Height, NvxVPtr(g_PrimOff[head], 0), pi->Pitch, 0, pi->Height))
        InterlockedExchange(&g_NeedFull[head], 0);
    else
        InterlockedExchange(&g_NeedFull[head], 1);
}

void NvxRefreshAll(void)
{
    UINT head;
    InterlockedExchange(&g_FlipReady, 1); /* modesets are done (the segment may be created later, at QUERYSEGMENT) */
    if (g_SegVram) {
        for (head = 0; head < 2; head++)
            if (g_PrimInfo[head]) {
                InterlockedExchange(&g_FlipQueued[head], 1);
                NvxFlipJob((void *)(ULONG_PTR)head); /* called on the worker already */
            }
        return;
    }
    for (head = 0; head < 2; head++) {
        NVX_ALLOCINFO *pi = g_PrimInfo[head];
        if (!pi || !g_SegVa || !NvxSegOk(g_PrimOff[head], (ULONGLONG)pi->Pitch * pi->Height))
            continue;
        if (NvxVpScanoutUpload(head, pi->Width, pi->Height, NvxVPtr(g_PrimOff[head], 0), pi->Pitch, 0, pi->Height))
            InterlockedExchange(&g_NeedFull[head], 0);
        else
            InterlockedExchange(&g_NeedFull[head], 1);
        NvxDbg("NVX-WDDM: refresh head=", head);
    }
}

/* A Present blit between two 32bpp surfaces of the segment: DstRect, clipped to the visible parts dxgkrnl listed, by the
 * copy engine (CPU if that is unavailable). *top and *bottom give the destination rows written. */
static void NvxBltRects(const NVX_PRIV *p, ULONGLONG srcOff, ULONGLONG dstOff, UINT pitch, UINT W, UINT H, INT *top, INT *bottom)
{
    INT w = p->sr - p->sl, h = p->sb - p->st, y;
    UINT sp = p->srcPitch ? p->srcPitch : pitch;
    UINT sw = p->srcPitch ? p->srcW : W, sh = p->srcPitch ? p->srcH : H;
    UINT nr = p->nRects ? p->nRects : 1, r;
    *top = (INT)H; *bottom = 0;
    if (w <= 0 || h <= 0 || !NvxSegOk(srcOff, (ULONGLONG)sp * sh) || !NvxSegOk(dstOff, (ULONGLONG)pitch * H))
        return;
    for (r = 0; r < nr; r++) {
        INT x0 = p->dl, y0 = p->dt, x1 = p->dl + w, y1 = p->dt + h, sx, sy, cw, ch;
        if (p->nRects) {
            if (p->rects[r].left > x0) x0 = p->rects[r].left;
            if (p->rects[r].top > y0) y0 = p->rects[r].top;
            if (p->rects[r].right < x1) x1 = p->rects[r].right;
            if (p->rects[r].bottom < y1) y1 = p->rects[r].bottom;
        }
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > (INT)W) x1 = (INT)W;
        if (y1 > (INT)H) y1 = (INT)H;
        sx = p->sl + (x0 - p->dl); sy = p->st + (y0 - p->dt); cw = x1 - x0; ch = y1 - y0;
        if (cw <= 0 || ch <= 0 || sx < 0 || sy < 0 || (UINT)(sx + cw) > sw || (UINT)(sy + ch) > sh)
            continue;
        if (!g_SegVram || !NvxVpSegmentCopy2(dstOff + (ULONGLONG)y0 * pitch + (ULONGLONG)x0 * 4,
                                             srcOff + (ULONGLONG)sy * sp + (ULONGLONG)sx * 4,
                                             pitch, sp, (UINT)cw * 4, (UINT)ch))
            for (y = 0; y < ch; y++)
                NvxStreamCopy(NvxVPtr(dstOff, 0) + (ULONGLONG)(y0 + y) * pitch + (ULONGLONG)x0 * 4,
                              NvxVPtr(srcOff, 0) + (ULONGLONG)(sy + y) * sp + (ULONGLONG)sx * 4,
                              (SIZE_T)cw * 4);
        if (y0 < *top) *top = y0;
        if (y1 > *bottom) *bottom = y1;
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
        INT w = p->sr - p->sl, h = p->sb - p->st;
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
                BOOLEAN gpuDone = FALSE;
                /* Only a full-screen source can be the frame the GPU already put there; a window's blit must run. */
                if ((!p->srcPitch || (p->srcW == W && p->srcH == H)) &&
                    InterlockedExchange(&g_GpuPresentPending[head], 0))
                    gpuDone = TRUE;
                if (!gpuDone) {
                    INT top, bottom;
                    NvxBltRects(p, srcOff, dstOff, pitch, W, H, &top, &bottom);
                    if (g_SegVram || bottom <= top)
                        ;   /* the destination primary is the scanout */
                    else if (InterlockedCompareExchange(&g_NeedFull[head], 0, 1) == 1 ||
                        !NvxVpScanoutUpload(head, W, H, NvxVPtr(dstOff, 0), pitch, (UINT)top, (UINT)bottom))
                        NvxRefreshAllHead(head);
                }
                break;
            }
            if (fl.Flip && srcOff == g_PrimOff[head]) {
                if (g_SegVram)
                    NvxQueueFlip(head);   /* normally already queued by SetVidPnSourceAddress */
                else if (NvxSegOk(srcOff, (ULONGLONG)pitch * H))
                    if (!NvxVpScanoutUpload(head, W, H, NvxVPtr(srcOff, 0), pitch, 0, H))
                        InterlockedExchange(&g_NeedFull[head], 1);
                break;
            }
        }
    }
    if (g_SegVa && fl.Blt && p->dstPitch && (p->flags & (0x80000000u | 0x20000000u)) &&
        !(g_PrimInfo[0] && dstOff == g_PrimOff[0]) && !(g_PrimInfo[1] && dstOff == g_PrimOff[1])) {
        INT top, bottom;
        NvxBltRects(p, srcOff, dstOff, p->dstPitch, p->dstW, p->dstH, &top, &bottom);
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
        base = NvxVPtr(g_PrimOff[head], 0);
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
    if (!g_SegVa || g_SegVram || (!g_PrimInfo[0] && !g_PrimInfo[1]))
        return;   /* in the VRAM segment GDI draws straight into the scanned-out primary */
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

/* DxgkDdiPreemptCommand. Nothing runs on a hardware queue here: every submission is finished by the present worker in
 * order. So a preemption request is answered from that same queue, after all earlier submissions have completed, with
 * DXGK_INTERRUPT_DMA_PREEMPTED. dxgkrnl waits for that notification; without it the scheduler stops for good. */
typedef struct { void *iface; UINT preemptId; } NVX_PREEMPT_CTX;

static BOOLEAN APIENTRY NvxSyncPreempted(PVOID ctx)
{
    NVX_PREEMPT_CTX *c = (NVX_PREEMPT_CTX *)ctx;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA n;
    zero(&n, sizeof(n));
    n.InterruptType = DXGK_INTERRUPT_DMA_PREEMPTED;
    n.DmaPreempted.PreemptionFenceId = c->preemptId;
    n.DmaPreempted.LastCompletedFenceId = g_NvxDoneFence;
    ((DXGKCB_NOTIFY_INTERRUPT)NVX_CB(c->iface, 14))(*(HANDLE *)((UCHAR *)c->iface + 8), &n);
    ((DXGKCB_QUEUE_DPC)NVX_CB(c->iface, 4))(*(HANDLE *)((UCHAR *)c->iface + 8));
    return TRUE;
}

static void NvxPreemptJob(void *ctx)
{
    NVX_PREEMPT_CTX *c = (NVX_PREEMPT_CTX *)ctx;
    BOOLEAN ret = FALSE;
    ((DXGKCB_SYNCHRONIZE_EXECUTION)NVX_CB(c->iface, 7))(*(HANDLE *)((UCHAR *)c->iface + 8), NvxSyncPreempted, c, 0, &ret);
    ExFreePoolWithTag(c, NVX_TAG);
}

long NvxPreemptCommandQueue(void *iface, void *arg)
{
    const DXGKARG_PREEMPTCOMMAND *p = (const DXGKARG_PREEMPTCOMMAND *)arg;
    NVX_PREEMPT_CTX *c;
    if (!iface || !p)
        return (long)0xC000000DL;
    c = (NVX_PREEMPT_CTX *)ExAllocatePoolWithTag(NonPagedPool, sizeof(*c), NVX_TAG);
    if (!c)
        return (long)0xC0000017L;
    c->iface = iface; c->preemptId = p->PreemptionFenceId;
    if (!NvxVpQueueJob(NvxPreemptJob, c)) {
        ExFreePoolWithTag(c, NVX_TAG);
        return (long)0xC0000001L;
    }
    return 0;
}

/* Vertical blank. dxgkrnl's D3DKMTWaitForVerticalBlankEvent (IDXGIOutput::WaitForVBlank, timed by DWM against a 75 ms limit) needs
 * DXGK_INTERRUPT_CRTC_VSYNC from the driver. It is posted only from NVKMS' real per-head vblank callback (see NvxRealVblank). */
extern unsigned g_NvxHeadCount;
static volatile LONG g_VsyncOn;
static void *g_VsyncIface;
typedef struct { void *iface; UINT id; } NVX_VSYNC_CTX;

static BOOLEAN APIENTRY NvxSyncVsync(PVOID ctx)
{
    NVX_VSYNC_CTX *c = (NVX_VSYNC_CTX *)ctx;
    DXGKARGCB_NOTIFY_INTERRUPT_DATA n;
    zero(&n, sizeof(n));
    n.InterruptType = DXGK_INTERRUPT_CRTC_VSYNC;
    n.CrtcVsync.VidPnTargetId = c->id;
    n.CrtcVsync.PhysicalAddress.QuadPart = c->id < 2 ? g_ScanOff[c->id] : 0; /* flip completion: the address now scanned out */
    ((DXGKCB_NOTIFY_INTERRUPT)NVX_CB(c->iface, 14))(*(HANDLE *)((UCHAR *)c->iface + 8), &n);
    ((DXGKCB_QUEUE_DPC)NVX_CB(c->iface, 4))(*(HANDLE *)((UCHAR *)c->iface + 8));
    return TRUE;
}

/* Real vblank: NVKMS' per-head vblank callback (nvx_nvkms_vblank.c) lands here and is forwarded as DXGK_INTERRUPT_CRTC_VSYNC. */
extern void (*nvx_wddm_vblank_hook)(unsigned head);
static volatile LONG g_RealVsync[2];

extern void nvx_wddm_serial_hex(unsigned long long v);
static void NvxRealVblank(unsigned head)
{
    NVX_VSYNC_CTX c; BOOLEAN ret = FALSE;
    static unsigned long long last; static unsigned n, nOn;
    unsigned long long now = KeQueryInterruptTime(); /* 100 ns */
    n++;
    if (head < 2) {
        static unsigned cnt[2]; static unsigned long long t0[2];
        cnt[head]++;
        if (cnt[head] == 1 || (now - t0[head]) > 50000000ULL) { /* first callback, then every 5 s */
            t0[head] = now;
            nvx_wddm_serial_puts("NVX-WDDM: real vblank head="); nvx_wddm_serial_hex(head);
            nvx_wddm_serial_puts(" count="); nvx_wddm_serial_hex(cnt[head]);
            nvx_wddm_serial_puts(" vsyncOn="); nvx_wddm_serial_hex(g_VsyncOn); nvx_wddm_serial_puts("\n");
        }
    }
    if (last && (now - last) > 400000ULL) { /* >40 ms gap between real vblank callbacks */
        static unsigned gaps;
        if (++gaps <= 40) { nvx_wddm_serial_puts("NVX-WDDM: vblank gap ms="); nvx_wddm_serial_hex((now - last) / 10000); nvx_wddm_serial_puts(" n="); nvx_wddm_serial_hex(n); nvx_wddm_serial_puts("\n"); }
    }
    last = now;
    if (g_VsyncOn && ++nOn <= 6) { nvx_wddm_serial_puts("NVX-WDDM: vblank posted, t_ms="); nvx_wddm_serial_hex(now / 10000); nvx_wddm_serial_puts("\n"); }
    if (!g_VsyncOn || !g_VsyncIface) return;
    c.iface = g_VsyncIface; c.id = head;
    ((DXGKCB_SYNCHRONIZE_EXECUTION)NVX_CB(g_VsyncIface, 7))(*(HANDLE *)((UCHAR *)g_VsyncIface + 8), NvxSyncVsync, &c, 0, &ret);
}

void NvxVsyncRealRegistered(unsigned head)
{
    if (head >= 2) return;
    nvx_wddm_vblank_hook = NvxRealVblank;
    g_RealVsync[head] = 1;
    nvx_wddm_serial_puts("NVX-WDDM: real vblank callback registered\n");
}

void NvxVsyncControl(void *iface, unsigned type, unsigned char enable)
{
    if (type != DXGK_INTERRUPT_CRTC_VSYNC || !iface) return;
    g_VsyncIface = iface;
    g_VsyncOn = enable ? 1 : 0;
    nvx_wddm_serial_puts(enable ? "NVX-WDDM: vsync enable t_ms=" : "NVX-WDDM: vsync disable t_ms=");
    nvx_wddm_serial_hex(KeQueryInterruptTime() / 10000); nvx_wddm_serial_puts("\n");
}

long NvxFillScanLine(void *out)
{
    DXGKARG_GETSCANLINE *g = (DXGKARG_GETSCANLINE *)out;
    unsigned long long t = KeQueryInterruptTime() % 166667ULL; /* 100 ns units within a 60 Hz frame */
    unsigned line = (unsigned)(t * 1500ULL / 166667ULL);       /* 1440 active + 60 blank */
    g->ScanLine = line < 1440 ? line : 0;
    g->InVerticalBlank = line >= 1440;
    return 0;
}

void NvxNotifyDpc(void *iface)
{
    if (iface)
        ((DXGKCB_NOTIFY_DPC)NVX_CB(iface, 15))(*(HANDLE *)((UCHAR *)iface + 8));
}
