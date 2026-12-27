extern int g_NvxPgWhy;
/*
 * WDDM 1.0 / Win7 D3D9 user-mode driver (UMD) for Aero.
 * Compiled against the real WDK d3dumddi.h. Resources, state, shaders and draws are forwarded
 * to Gallium Nine over the NVX Nouveau winsys (NVC0 by default, optional Zink/NVK); unimplemented DDIs are logging stubs.
 * Reference structure only (no code taken from other WDDM drivers).
 */
#define D3D_UMD_INTERFACE_VERSION_OVERRIDE 1
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <d3dumddi.h>
#include <stdio.h>
#include <stddef.h>
#include "../include/nvx_escape.h"
#include "../../src_driver/nvx_3d_abi.h"

void NvxLogWs(const char *tag);

static HANDLE g_Log = INVALID_HANDLE_VALUE;
static LONG g_LogN;

/* Live log channel: D3DKMTEscape(NVX_ESC_LOG) to the KMD, which prints to the serial log. */
typedef struct { HDC hDc; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; } NVX_KMT_OPENADAPTERFROMHDC;
typedef struct { UINT hAdapter, hDevice, Type, Flags; void *pPrivateDriverData; UINT PrivateDriverDataSize; UINT hContext; } NVX_KMT_ESCAPE;
typedef LONG (APIENTRY *PFN_OPENFROMHDC)(NVX_KMT_OPENADAPTERFROMHDC *);
typedef LONG (APIENTRY *PFN_KMTESCAPE)(const NVX_KMT_ESCAPE *);
static UINT g_KmtAdapter;
static PFN_KMTESCAPE g_KmtEscape;
static LONG g_KmtState; /* 0 untried, 1 ok, 2 failed */

/* GetDC(NULL) is the virtual-screen DC: with two attached displays D3DKMTOpenAdapterFromHdc then yields a handle the driver escape cannot use.
 * Use the DC of the primary display device instead. */
static HDC NvxOpenPrimaryDisplayDc(void)
{
    DISPLAY_DEVICEA dd;
    DWORD i;
    char name[sizeof(dd.DeviceName)] = "";
    for (i = 0; ; i++) {
        ZeroMemory(&dd, sizeof(dd));
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesA(NULL, i, &dd, 0))
            break;
        if ((dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && !(dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER)) {
            if (!name[0] || (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE))
                lstrcpyA(name, dd.DeviceName);
            if (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)
                break;
        }
    }
    return name[0] ? CreateDCA("DISPLAY", name, NULL, NULL) : NULL;
}

static void NvxUmdKlog(const char *text, int n)
{
    struct { NVX_ESCAPE h; char t[NVX_ESC_LOG_MAX]; } m;
    NVX_KMT_ESCAPE e;
    if (g_KmtState == 2)
        return;
    if (g_KmtState == 0) {
        HMODULE g = GetModuleHandleA("gdi32.dll");
        PFN_OPENFROMHDC open = g ? (PFN_OPENFROMHDC)GetProcAddress(g, "D3DKMTOpenAdapterFromHdc") : NULL;
        NVX_KMT_OPENADAPTERFROMHDC oa;
        HDC dc;
        g_KmtState = 2;
        if (!open) return;
        ZeroMemory(&oa, sizeof(oa));
        dc = NvxOpenPrimaryDisplayDc();
        if (!dc) dc = GetDC(NULL);
        oa.hDc = dc;
        if (!dc || open(&oa) != 0) return;
        g_KmtAdapter = oa.hAdapter;
        g_KmtEscape = (PFN_KMTESCAPE)GetProcAddress(g, "D3DKMTEscape");
        if (!g_KmtEscape) return;
        g_KmtState = 1;
    }
    if (n > NVX_ESC_LOG_MAX) n = NVX_ESC_LOG_MAX;
    ZeroMemory(&m.h, sizeof(m.h));
    m.h.magic = NVX_ESC_MAGIC; m.h.op = NVX_ESC_LOG; m.h.arg2 = (unsigned)n;
    CopyMemory(m.t, text, n);
    ZeroMemory(&e, sizeof(e));
    e.hAdapter = g_KmtAdapter;
    e.pPrivateDriverData = &m;
    e.PrivateDriverDataSize = (UINT)(sizeof(m.h) + n);
    g_KmtEscape(&e);
}

static void NvxUmdLog(const char *fmt_name, unsigned long long a, unsigned long long b)
{
    char line[160];
    DWORD w;
    int n = 0;
    const char *p;
    LONG k = InterlockedIncrement(&g_LogN);
    if (k > 4000)
        return;
    if (g_Log == INVALID_HANDLE_VALUE) {
        HANDLE h = CreateFileA("C:\\nvx_umd.log", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
        if (h == INVALID_HANDLE_VALUE) /* dwm.exe cannot write to C:\ on Vista once another user created the file */
            h = CreateFileA("C:\\Users\\Public\\nvx_umd.log", FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS, FILE_FLAG_WRITE_THROUGH, NULL);
        if (InterlockedCompareExchangePointer(&g_Log, h, INVALID_HANDLE_VALUE) != INVALID_HANDLE_VALUE && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    if (g_Log == INVALID_HANDLE_VALUE)
        return;
    for (p = fmt_name; *p && n < 100; ++p)
        line[n++] = *p;
    line[n++] = ' ';
    {
        int i;
        for (i = 60; i >= 0; i -= 4) { int d = (int)((a >> i) & 15); line[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
        line[n++] = ' ';
        for (i = 60; i >= 0; i -= 4) { int d = (int)((b >> i) & 15); line[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
    }
    {
        char k[180];
        DWORD pid = GetCurrentProcessId();
        int i;
        CopyMemory(k, "UMD[0000] ", 10);
        for (i = 0; i < 4; i++) k[4 + i] = "0123456789abcdef"[(pid >> (12 - 4 * i)) & 15];
        CopyMemory(k + 10, line, n);
        NvxUmdKlog(k, n + 10);
    }
    line[n++] = '\r'; line[n++] = '\n';
    WriteFile(g_Log, line, (DWORD)n, &w, NULL);
}


/* Generic logging stub: x64 passes the first four arguments in registers, so one signature covers every DDI. */
/* x86 is stdcall (the callee pops its arguments), so the stub must take exactly what the runtime pushes: every device DDI stubbed here is
 * (HANDLE hDevice, const ARGS *pData). */
#ifdef _X86_
#define NVX_STUB(name) \
    static __attribute__((unused)) HRESULT APIENTRY NvxUmd_##name(void *a, void *b) \
    { NvxUmdLog(#name, (unsigned long long)(ULONG_PTR)a, (unsigned long long)(ULONG_PTR)b); return S_OK; }
#else
#define NVX_STUB(name) \
    static __attribute__((unused)) HRESULT APIENTRY NvxUmd_##name(void *a, void *b, void *c, void *d) \
    { (void)c; (void)d; NvxUmdLog(#name, (unsigned long long)(ULONG_PTR)a, (unsigned long long)(ULONG_PTR)b); return S_OK; }
#endif


/* DXVA / video-processor / overlay / authenticated-channel / crypto DDIs are not implemented: fail honestly (none is advertised in
 * the caps) instead of the logging stub that reported success. */
#ifdef _X86_
static HRESULT APIENTRY NvxUmd_Unsupported(void *a, void *b)
{
    (void)a; (void)b;
    return E_NOTIMPL;
}
#else
static HRESULT APIENTRY NvxUmd_Unsupported(void *a, void *b, void *c, void *d)
{
    (void)a; (void)b; (void)c; (void)d;
    return E_NOTIMPL;
}
#endif

NVX_STUB(pfnSetRenderState)
NVX_STUB(pfnUpdateWInfo)
NVX_STUB(pfnValidateDevice)
NVX_STUB(pfnSetTextureStageState)
NVX_STUB(pfnSetTexture)
NVX_STUB(pfnSetPixelShader)
NVX_STUB(pfnSetPixelShaderConst)
NVX_STUB(pfnSetStreamSourceUm)
NVX_STUB(pfnSetIndices)
NVX_STUB(pfnSetIndicesUm)
NVX_STUB(pfnDrawPrimitive)
NVX_STUB(pfnDrawIndexedPrimitive)
NVX_STUB(pfnDrawRectPatch)
NVX_STUB(pfnDrawTriPatch)
NVX_STUB(pfnDrawPrimitive2)
NVX_STUB(pfnDrawIndexedPrimitive2)
NVX_STUB(pfnVolBlt)
NVX_STUB(pfnBufBlt)
NVX_STUB(pfnTexBlt)
NVX_STUB(pfnStateSet)
NVX_STUB(pfnSetPriority)
NVX_STUB(pfnClear)
NVX_STUB(pfnUpdatePalette)
NVX_STUB(pfnSetPalette)
NVX_STUB(pfnSetVertexShaderConst)
NVX_STUB(pfnMultiplyTransform)
NVX_STUB(pfnSetTransform)
NVX_STUB(pfnSetViewport)
NVX_STUB(pfnSetZRange)
NVX_STUB(pfnSetMaterial)
NVX_STUB(pfnSetLight)
NVX_STUB(pfnCreateLight)
NVX_STUB(pfnDestroyLight)
NVX_STUB(pfnSetClipPlane)
NVX_STUB(pfnGetInfo)
NVX_STUB(pfnLock)
NVX_STUB(pfnUnlock)
NVX_STUB(pfnCreateResource)
NVX_STUB(pfnDestroyResource)
NVX_STUB(pfnSetDisplayMode)
NVX_STUB(pfnPresent)
NVX_STUB(pfnFlush)
NVX_STUB(pfnCreateVertexShaderFunc)
NVX_STUB(pfnDeleteVertexShaderFunc)
NVX_STUB(pfnSetVertexShaderFunc)
NVX_STUB(pfnCreateVertexShaderDecl)
NVX_STUB(pfnDeleteVertexShaderDecl)
NVX_STUB(pfnSetVertexShaderDecl)
NVX_STUB(pfnSetVertexShaderConstI)
NVX_STUB(pfnSetVertexShaderConstB)
NVX_STUB(pfnSetScissorRect)
NVX_STUB(pfnSetStreamSource)
NVX_STUB(pfnSetStreamSourceFreq)
NVX_STUB(pfnSetConvolutionKernelMono)
NVX_STUB(pfnComposeRects)
NVX_STUB(pfnBlt)
NVX_STUB(pfnColorFill)
NVX_STUB(pfnDepthFill)
NVX_STUB(pfnCreateQuery)
NVX_STUB(pfnDestroyQuery)
NVX_STUB(pfnIssueQuery)
NVX_STUB(pfnGetQueryData)
NVX_STUB(pfnSetRenderTarget)
NVX_STUB(pfnSetDepthStencil)
NVX_STUB(pfnGenerateMipSubLevels)
NVX_STUB(pfnSetPixelShaderConstI)
NVX_STUB(pfnSetPixelShaderConstB)
NVX_STUB(pfnCreatePixelShader)
NVX_STUB(pfnDeletePixelShader)
NVX_STUB(pfnCreateDecodeDevice)
NVX_STUB(pfnDestroyDecodeDevice)
NVX_STUB(pfnSetDecodeRenderTarget)
NVX_STUB(pfnDecodeBeginFrame)
NVX_STUB(pfnDecodeEndFrame)
NVX_STUB(pfnDecodeExecute)
NVX_STUB(pfnDecodeExtensionExecute)
NVX_STUB(pfnCreateVideoProcessDevice)
NVX_STUB(pfnDestroyVideoProcessDevice)
NVX_STUB(pfnVideoProcessBeginFrame)
NVX_STUB(pfnVideoProcessEndFrame)
NVX_STUB(pfnSetVideoProcessRenderTarget)
NVX_STUB(pfnVideoProcessBlt)
NVX_STUB(pfnCreateExtensionDevice)
NVX_STUB(pfnDestroyExtensionDevice)
NVX_STUB(pfnExtensionExecute)
NVX_STUB(pfnCreateOverlay)
NVX_STUB(pfnUpdateOverlay)
NVX_STUB(pfnFlipOverlay)
NVX_STUB(pfnGetOverlayColorControls)
NVX_STUB(pfnSetOverlayColorControls)
NVX_STUB(pfnDestroyOverlay)
NVX_STUB(pfnDestroyDevice)
NVX_STUB(pfnQueryResourceResidency)
NVX_STUB(pfnOpenResource)
NVX_STUB(pfnGetCaptureAllocationHandle)
NVX_STUB(pfnCaptureToSysMem)
NVX_STUB(pfnLockAsync)
NVX_STUB(pfnUnlockAsync)
NVX_STUB(pfnRename)
NVX_STUB(pfnCreateVideoProcessor)
NVX_STUB(pfnSetVideoProcessBltState)
NVX_STUB(pfnGetVideoProcessBltStatePrivate)
NVX_STUB(pfnSetVideoProcessStreamState)
NVX_STUB(pfnGetVideoProcessStreamStatePrivate)
NVX_STUB(pfnVideoProcessBltHD)
NVX_STUB(pfnDestroyVideoProcessor)
NVX_STUB(pfnCreateAuthenticatedChannel)
NVX_STUB(pfnAuthenticatedChannelKeyExchange)
NVX_STUB(pfnQueryAuthenticatedChannel)
NVX_STUB(pfnConfigureAuthenticatedChannel)
NVX_STUB(pfnDestroyAuthenticatedChannel)
NVX_STUB(pfnCreateCryptoSession)
NVX_STUB(pfnCryptoSessionKeyExchange)
NVX_STUB(pfnDestroyCryptoSession)
NVX_STUB(pfnEncryptionBlt)
NVX_STUB(pfnGetPitch)
NVX_STUB(pfnStartSessionKeyRefresh)
NVX_STUB(pfnFinishSessionKeyRefresh)
NVX_STUB(pfnGetEncryptionBltKey)
NVX_STUB(pfnDecryptionBlt)
NVX_STUB(pfnResolveSharedResource)


/* ---- Nine back end ---------------------------------------------------------------------------
 * Every D3D9 DDI device owns one Gallium Nine IDirect3DDevice9 on the selected NVX renderer. DDI resources map to
 * Nine objects; draws and state go straight to the Nine device. Kernel allocations exist only
 * where the kernel or another process must see the pixels: primaries, shared resources and
 * render-target surfaces (possible Present sources). Their contents are copied between the Nine
 * object and the allocation on the CPU (Present / Flush write back; first use per frame reads).
 */
#include "nvx_nine_bridge.h"
#include "../../src_shared/nvx_nine_com.h"

typedef struct NVX_UMD_ADAPTER {
    HANDLE hRtAdapter;
    const D3DDDI_ADAPTERCALLBACKS *cb;
    UINT interfaceVersion, version;
} NVX_UMD_ADAPTER;

#define NVX_MAX_SUBRES 96
#define NVX_MAX_STREAMS 16

typedef struct NVX_UMD_ALLOCINFO {
    UINT Type, Width, Height, Format, Bpp, Pitch, SizeBytes, RefreshNum, RefreshDen, SourceId;
    unsigned long long ShareId, ShareToken;     /* shared surfaces: the creator's GPU buffer (0: none) */
} NVX_UMD_ALLOCINFO;

enum { NVX_RK_SURF, NVX_RK_TEX, NVX_RK_CUBE, NVX_RK_VOL, NVX_RK_VB, NVX_RK_IB, NVX_RK_SYSMEM };

typedef struct NVX_UMD_RES {
    HANDLE hRt;                         /* runtime handle */
    D3DKMT_HANDLE hKm;                  /* kernel resource handle (0 when none) */
    UINT count;                         /* sub-resources */
    UINT nAlloc;                        /* kernel allocations (0 or count) */
    D3DKMT_HANDLE hAlloc[NVX_MAX_SUBRES];
    void *share;                        /* this process's GPU buffer of a shared surface */
    unsigned long long shareId, shareToken;
    NVX_UMD_ALLOCINFO info[NVX_MAX_SUBRES];
    D3DDDI_RESOURCEFLAGS flags;
    D3DDDIFORMAT format;
    D3DDDI_VIDEO_PRESENT_SOURCE_ID source;
    UINT kind, levels, pool;
    IUnknown *obj;                                  /* texture / surface 0 / buffer */
    IDirect3DSurface9 *surf[NVX_MAX_SUBRES];        /* per sub-resource surface (2D kinds) */
    IDirect3DVolume9 *vol[NVX_MAX_SUBRES];
    const void *sysMem[NVX_MAX_SUBRES];             /* runtime-owned memory (SYSTEMMEM pool) */
    UINT sysPitch[NVX_MAX_SUBRES];
    IDirect3DSurface9 *sysWrap[NVX_MAX_SUBRES];     /* Nine SYSTEMMEM surface over sysMem (GPU upload source) */
    UINT w[NVX_MAX_SUBRES], h[NVX_MAX_SUBRES], d[NVX_MAX_SUBRES];
    UINT bufSize;
    BOOL kmNewer;                       /* allocation content newer than the Nine copy */
    BOOL nineNewer;                     /* Nine copy newer than the allocation */
    UINT readFrame;
    UINT lockMode[NVX_MAX_SUBRES];      /* 1 Nine lock, 2 KM lock, 3 sysmem */
    BOOL opened;                        /* from OpenResource: the runtime owns the allocations */
} NVX_UMD_RES;

typedef struct NVX_UMD_DEVICE {
    NVX_UMD_ADAPTER *adapter;
    HANDLE hRtDevice;
    const D3DDDI_DEVICECALLBACKS *cb;
    D3DDDI_DEVICECALLBACKS cbCopy; /* the runtime table may not outlive CreateDevice */
    HANDLE hContext;            /* kernel context created with pfnCreateContextCb */
    void *cmdBuf;               /* its current command buffer */
    BOOL redirected;            /* the window surface DWM shares with us was written since the last render */
    IDirect3DDevice9 *nine;
    CRITICAL_SECTION lock;
    D3DVIEWPORT9 vp;
    RECT scissor;                  /* last DDI scissor rectangle; empty until set */
    UINT frame;
    UINT sharedFrame;                   /* frame + 1 whose shared surfaces are refreshed */
    NVX_UMD_RES *rt[4];
    NVX_UMD_RES *ds;
    /* user-memory streams / indices */
    const BYTE *umStream[NVX_MAX_STREAMS];
    UINT umStride[NVX_MAX_STREAMS];
    IDirect3DVertexBuffer9 *umVb[NVX_MAX_STREAMS];
    UINT umVbSize[NVX_MAX_STREAMS];
    UINT umVbPos[NVX_MAX_STREAMS];
    NVX_UMD_RES *stream[NVX_MAX_STREAMS];
    UINT streamOff[NVX_MAX_STREAMS], streamStride[NVX_MAX_STREAMS];
    const BYTE *umIndices;
    UINT umIndexSize;
    IDirect3DIndexBuffer9 *umIb;
    UINT umIbSize, umIbPos;
    D3DFORMAT umIbFmt;
    NVX_UMD_RES *indices;
    UINT indexStride;
    NVX_UMD_RES *tex[32];
    NVX_UMD_RES *kmList[256];   /* resources with allocations (write-back candidates) */
    UINT kmCount;
    LONG draws;
} NVX_UMD_DEVICE;

static UINT NvxUmdBpp(UINT fmt)
{
    switch (fmt) {
    case D3DDDIFMT_R5G6B5: case D3DDDIFMT_X1R5G5B5: case D3DDDIFMT_A1R5G5B5: case D3DDDIFMT_A4R4G4B4:
    case D3DDDIFMT_L16: case D3DDDIFMT_A8L8: case D3DDDIFMT_V8U8: case D3DDDIFMT_D16: case D3DDDIFMT_R16F:
    case D3DDDIFMT_D16_LOCKABLE: case D3DDDIFMT_INDEX16: return 16;
    case D3DDDIFMT_A8: case D3DDDIFMT_L8: case D3DDDIFMT_P8: case D3DDDIFMT_A4L4: return 8;
    case D3DDDIFMT_A16B16G16R16F: case D3DDDIFMT_A16B16G16R16: case D3DDDIFMT_G32R32F: case D3DDDIFMT_Q16W16V16U16: return 64;
    case D3DDDIFMT_A32B32G32R32F: return 128;
    case D3DDDIFMT_R8G8B8: return 24;
    case D3DDDIFMT_DXT1: return 4;
    case D3DDDIFMT_DXT2: case D3DDDIFMT_DXT3: case D3DDDIFMT_DXT4: case D3DDDIFMT_DXT5: return 8;
    default: return 32;
    }
}

static BOOL NvxUmdIsDxt(UINT fmt)
{
    return fmt == D3DDDIFMT_DXT1 || fmt == D3DDDIFMT_DXT2 || fmt == D3DDDIFMT_DXT3 || fmt == D3DDDIFMT_DXT4 || fmt == D3DDDIFMT_DXT5;
}

/* Bytes in one row of blocks and number of block rows for a w x h surface. */
static void NvxUmdRowInfo(UINT fmt, UINT w, UINT h, UINT *rowBytes, UINT *rows)
{
    if (NvxUmdIsDxt(fmt)) {
        *rowBytes = ((w + 3) / 4) * (fmt == D3DDDIFMT_DXT1 ? 8 : 16);
        *rows = (h + 3) / 4;
    } else {
        *rowBytes = w * NvxUmdBpp(fmt) / 8;
        *rows = h;
    }
}

/* Working-set probe: logs the call that grew dwm.exe's working set by more than 8 MB (dwmcore disables composition above 30%
 * of physical memory). */
typedef struct { DWORD cb, PageFaultCount; SIZE_T PeakWorkingSetSize, WorkingSetSize, a, b, c, d, PagefileUsage, PeakPagefileUsage, PrivateUsage; } NVX_PMC2;
static void NvxWsDelta(const char *tag, unsigned long long info)
{
    static BOOL (WINAPI *pGet)(HANDLE, NVX_PMC2 *, DWORD);
    static volatile LONG init;
    static SIZE_T last;
    NVX_PMC2 m;
    if (!InterlockedExchange(&init, 1))
        pGet = (BOOL (WINAPI *)(HANDLE, NVX_PMC2 *, DWORD))GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo");
    if (!pGet) return;
    ZeroMemory(&m, sizeof(m)); m.cb = sizeof(m);
    if (!pGet(GetCurrentProcess(), &m, sizeof(m))) return;
    if (m.WorkingSetSize > last + (8u << 20) || !last) {
        char t[96];
        _snprintf(t, sizeof(t), "WS+ %s wsMB/info", tag);
        NvxUmdLog(t, m.WorkingSetSize >> 20, info);
    }
    last = m.WorkingSetSize;
}

static D3DPOOL NvxUmdPool(const D3DDDIARG_CREATERESOURCE *a, DWORD *usage)
{
    *usage = 0;
    if (a->Flags.RenderTarget || a->Flags.Primary) *usage |= D3DUSAGE_RENDERTARGET;
    if (a->Flags.ZBuffer) *usage |= D3DUSAGE_DEPTHSTENCIL;
    if (a->Flags.Dynamic) *usage |= D3DUSAGE_DYNAMIC;
    if (a->Flags.AutogenMipmap) *usage |= D3DUSAGE_AUTOGENMIPMAP;
    if (a->Flags.WriteOnly) *usage |= D3DUSAGE_WRITEONLY;
    if (a->Flags.Points) *usage |= D3DUSAGE_POINTS;
    if (*usage & (D3DUSAGE_RENDERTARGET | D3DUSAGE_DEPTHSTENCIL | D3DUSAGE_DYNAMIC))
        return D3DPOOL_DEFAULT;
    return D3DPOOL_MANAGED;
}

static void NvxUmdTrackKm(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r, BOOL add)
{
    UINT i;
    for (i = 0; i < dev->kmCount; i++)
        if (dev->kmList[i] == r) {
            if (!add)
                dev->kmList[i] = dev->kmList[--dev->kmCount];
            return;
        }
    if (add && dev->kmCount < 256)
        dev->kmList[dev->kmCount++] = r;
}

/* ---- CPU access to a sub-resource, whatever backs it ---- */
typedef struct NVX_MAP {
    BYTE *p;
    UINT pitch, slice;
    UINT mode;                  /* 1 Nine LockRect, 2 KM lock, 3 sysmem, 4 Nine staging (RT), 5 volume */
    IDirect3DSurface9 *stage;
    IDirect3DSurface9 *surf;
    BOOL write;
    BOOL rectLocked;            /* locked only the destination rectangle (pBits is its origin) */
} NVX_MAP;

static HRESULT NvxKmLock(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r, UINT sub, BOOL readOnly, void **p)
{
    D3DDDICB_LOCK lk;
    HRESULT hr;
    ZeroMemory(&lk, sizeof(lk));
    lk.hAllocation = r->hAlloc[sub];
    lk.Flags.ReadOnly = readOnly ? 1 : 0;
    hr = dev->cb->pfnLockCb(dev->hRtDevice, &lk);
    if (SUCCEEDED(hr))
        *p = lk.pData;
    return hr;
}

static void NvxKmUnlock(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r, UINT sub)
{
    D3DDDICB_UNLOCK ul;
    HRESULT hr;
    ul.NumAllocations = 1;
    ul.phAllocations = &r->hAlloc[sub];
    hr = dev->cb->pfnUnlockCb(dev->hRtDevice, &ul);
    if (FAILED(hr))
        NvxUmdLog("UnlockCb failed", (unsigned long long)(unsigned)hr,
            (unsigned long long)r->hAlloc[sub]);
}

/* Map the Nine side of a 2D sub-resource. */
static HRESULT NvxNineMap(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r, UINT sub, BOOL write, NVX_MAP *m)
{
    D3DLOCKED_RECT lr;
    HRESULT hr;
    ZeroMemory(m, sizeof(*m));
    m->write = write;
    if (r->kind == NVX_RK_SYSMEM || (r->sysMem[sub] && !r->surf[sub])) {
        m->p = (BYTE *)r->sysMem[sub];
        m->pitch = r->sysPitch[sub];
        m->mode = 3;
        return m->p ? S_OK : E_FAIL;
    }
    if (r->kind == NVX_RK_VOL) {
        D3DLOCKED_BOX lb;
        if (!r->vol[sub])
            return E_FAIL;
        hr = IDirect3DVolume9_LockBox(r->vol[sub], &lb, NULL, write ? 0 : D3DLOCK_READONLY);
        if (FAILED(hr))
            return hr;
        m->p = lb.pBits; m->pitch = lb.RowPitch; m->slice = lb.SlicePitch; m->mode = 5;
        m->surf = (IDirect3DSurface9 *)r->vol[sub];
        return S_OK;
    }
    if (!r->surf[sub])
        return E_FAIL;
    m->surf = r->surf[sub];
    hr = IDirect3DSurface9_LockRect(r->surf[sub], &lr, NULL, write ? 0 : D3DLOCK_READONLY);
    if (SUCCEEDED(hr)) {
        m->p = lr.pBits; m->pitch = lr.Pitch; m->mode = 1;
        return S_OK;
    }
    /* Not lockable (render-target texture level): go through a system-memory copy. */
    hr = IDirect3DDevice9_CreateOffscreenPlainSurface(dev->nine, r->w[sub], r->h[sub], (D3DFORMAT)r->format,
                                                      D3DPOOL_SYSTEMMEM, &m->stage, NULL);
    if (FAILED(hr))
        return hr;
    if (!write || 1)
        IDirect3DDevice9_GetRenderTargetData(dev->nine, r->surf[sub], m->stage);
    hr = IDirect3DSurface9_LockRect(m->stage, &lr, NULL, 0);
    if (FAILED(hr)) {
        IDirect3DSurface9_Release(m->stage);
        return hr;
    }
    m->p = lr.pBits; m->pitch = lr.Pitch; m->mode = 4;
    return S_OK;
}

static void NvxNineUnmap(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r, UINT sub, NVX_MAP *m)
{
    (void)r; (void)sub;
    switch (m->mode) {
    case 1: IDirect3DSurface9_UnlockRect(m->surf); break;
    case 5: IDirect3DVolume9_UnlockBox((IDirect3DVolume9 *)m->surf); break;
    case 4:
        IDirect3DSurface9_UnlockRect(m->stage);
        if (m->write)
            IDirect3DDevice9_UpdateSurface(dev->nine, m->stage, NULL, m->surf, NULL);
        IDirect3DSurface9_Release(m->stage);
        break;
    default: break;
    }
}

static void NvxCopyRows(BYTE *dst, UINT dpitch, const BYTE *src, UINT spitch, UINT rowBytes, UINT rows)
{
    UINT y;
    if (dpitch == spitch && dpitch == rowBytes) {
        CopyMemory(dst, src, (SIZE_T)rowBytes * rows);
        return;
    }
    for (y = 0; y < rows; y++)
        CopyMemory(dst + (SIZE_T)y * dpitch, src + (SIZE_T)y * spitch, rowBytes);
}

/* Allocations live in the BAR1 video-memory segment, mapped write-combined: plain loads are uncached and very slow. Read them with
 * SSE4.1 streaming loads (MOVNTDQA), which fetch whole write-combining lines; on cached memory they act as ordinary loads. */
#include <immintrin.h>
static int NvxHaveSse41(void)
{
    static int have = -1;
    if (have < 0) {
        unsigned a, b, c, d;
        __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
        have = (c >> 19) & 1;
    }
    return have;
}
__attribute__((target("sse4.1"))) static void NvxStreamRead(BYTE *d, const BYTE *s, SIZE_T n)
{
    if (!NvxHaveSse41() || (((ULONG_PTR)s ^ (ULONG_PTR)d) & 15)) {
        if (NvxHaveSse41()) {   /* misaligned pair: stream into an aligned bounce buffer */
            __attribute__((aligned(16))) BYTE tmp[4096];
            while (n && ((ULONG_PTR)s & 15)) { *d++ = *s++; n--; }
            while (n >= 16) {
                SIZE_T k = n > sizeof(tmp) ? sizeof(tmp) : (n & ~(SIZE_T)15), i;
                for (i = 0; i < k; i += 16)
                    _mm_store_si128((__m128i *)(tmp + i), _mm_stream_load_si128((__m128i *)(s + i)));
                CopyMemory(d, tmp, k);
                s += k; d += k; n -= k;
            }
            while (n--) *d++ = *s++;
            return;
        }
        CopyMemory(d, s, n);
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

static void NvxCopyRowsFromKm(BYTE *dst, UINT dpitch, const BYTE *src, UINT spitch, UINT rowBytes, UINT rows)
{
    UINT y;
    if (dpitch == spitch && dpitch == rowBytes) {
        NvxStreamRead(dst, src, (SIZE_T)rowBytes * rows);
        return;
    }
    for (y = 0; y < rows; y++)
        NvxStreamRead(dst + (SIZE_T)y * dpitch, src + (SIZE_T)y * spitch, rowBytes);
}

/* Miniport copy-engine transfer between two processes' buffers of the same shared surface. */
static BOOL NvxSharedKmCopy(unsigned long long src, unsigned long long srcToken, unsigned long long dst,
                            unsigned long long dstToken, UINT bytesPerLine, UINT lines)
{
    struct { NVX_ESCAPE h; NVX_3D_SHARED_COPY c; } m;
    NVX_KMT_ESCAPE e;
    if (g_KmtState != 1 || !g_KmtEscape)
        return FALSE;
    ZeroMemory(&m, sizeof(m));
    m.h.magic = NVX_ESC_MAGIC;
    m.h.op = NVX_ESC_XDDM;
    m.h.arg0 = NVX_ESCAPE_3D_SHARED_COPY;
    m.h.arg1 = sizeof(m.c);
    m.c.Size = sizeof(m.c);
    m.c.Version = NVX_3D_ABI_VERSION;
    m.c.SrcBufferId = src;
    m.c.SrcToken = srcToken;
    m.c.DstBufferId = dst;
    m.c.DstToken = dstToken;
    m.c.BytesPerLine = bytesPerLine;
    m.c.Lines = lines;
    ZeroMemory(&e, sizeof(e));
    e.hAdapter = g_KmtAdapter;
    e.pPrivateDriverData = &m;
    e.PrivateDriverDataSize = sizeof(m);
    return g_KmtEscape(&e) == 0 && m.h.status == 0;
}

/* A shared surface has no CPU-visible allocation (dxgkrnl rejects that): its content lives in the creator's GPU buffer.
 * The creator copies between that buffer and its texture; an opener goes through its own buffer and the copy engine. */
static void NvxSyncShared(NVX_UMD_RES *r, BOOL toNine)
{
    const NVX_UMD_ALLOCINFO *n = &r->info[0];
    BOOL ok;
    static LONG fails;
    if (!r->opened)
        ok = nvx_share_copy(r->surf[0], r->share, !toNine);
    else if (toNine)
        ok = NvxSharedKmCopy(n->ShareId, n->ShareToken, r->shareId, r->shareToken, r->w[0] * 4, r->h[0]) &&
             nvx_share_copy(r->surf[0], r->share, 0);
    else
        ok = nvx_share_copy(r->surf[0], r->share, 1) &&
             NvxSharedKmCopy(r->shareId, r->shareToken, n->ShareId, n->ShareToken, r->w[0] * 4, r->h[0]);
    if (!ok && InterlockedIncrement(&fails) <= 8)
        NvxUmdLog("shared surface copy failed opened/toNine", r->opened, toNine);
}

/* Allocation -> Nine (toNine) or Nine -> allocation, every sub-resource. */
static void NvxSyncKm(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r, BOOL toNine)
{
    UINT i;
    if (!r->nAlloc)
        return;
    if (r->share) {
        NvxSyncShared(r, toNine);
        return;
    }
    for (i = 0; i < r->nAlloc; i++) {
        void *kp;
        NVX_MAP m;
        UINT rowBytes, rows;
        if (r->kind == NVX_RK_VB || r->kind == NVX_RK_IB || r->kind == NVX_RK_VOL)
            continue;
        if (FAILED(NvxKmLock(dev, r, i, !toNine, &kp)))
            continue;
        if (SUCCEEDED(NvxNineMap(dev, r, i, toNine, &m))) {
            NvxUmdRowInfo(r->format, r->w[i], r->h[i], &rowBytes, &rows);
            if (toNine)
                NvxCopyRowsFromKm(m.p, m.pitch, (BYTE *)kp, r->info[i].Pitch, rowBytes, rows);
            else
                NvxCopyRows((BYTE *)kp, r->info[i].Pitch, m.p, m.pitch, rowBytes, rows);
            NvxNineUnmap(dev, r, i, &m);
        }
        NvxKmUnlock(dev, r, i);
    }
}

static void NvxWriteBackAll(NVX_UMD_DEVICE *dev)
{
    UINT i;
    for (i = 0; i < dev->kmCount; i++) {
        NVX_UMD_RES *r = dev->kmList[i];
        /* Only resources another process can open need their kernel allocation kept current. Everything else
         * (DWM's own render targets, the present source) stays on the GPU: presents copy it with the copy engine,
         * and a Lock/Unlock or share still syncs it on demand (nineNewer stays set). */
        if (r->nineNewer && r->flags.SharedResource) {
            NvxSyncKm(dev, r, FALSE);
            r->nineNewer = FALSE;
        }
    }
}

/* Shared resources may be written by other processes / the kernel: refresh once per frame. */
static void NvxRefreshShared(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r)
{
    if (!r || !r->nAlloc || !(r->flags.SharedResource || r->kmNewer))
        return;
    if (r->nineNewer)
        return;
    if (r->readFrame == dev->frame + 1 && !r->kmNewer)
        return;
    NvxSyncKm(dev, r, TRUE);
    r->readFrame = dev->frame + 1;
    r->kmNewer = FALSE;
}

static void NvxMarkRtDirty(NVX_UMD_DEVICE *dev)
{
    UINT i;
    for (i = 0; i < 4; i++)
        if (dev->rt[i] && dev->rt[i]->nAlloc)
            dev->rt[i]->nineNewer = TRUE;
    if (dev->ds && dev->ds->nAlloc)
        dev->ds->nineNewer = TRUE;
}

/* ---- resources ---- */
static HRESULT NvxUmdCreateKm(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r, D3DDDIARG_CREATERESOURCE *a)
{
    D3DDDICB_ALLOCATE al;
    D3DDDI_ALLOCATIONINFO *ai;
    UINT i;
    HRESULT hr;
    ai = (D3DDDI_ALLOCATIONINFO *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ai) * a->SurfCount);
    if (!ai)
        return E_OUTOFMEMORY;
    for (i = 0; i < a->SurfCount; i++) {
        NVX_UMD_ALLOCINFO *n = &r->info[i];
        const D3DDDI_SURFACEINFO *si = &a->pSurfList[i];
        UINT rowBytes, rows;
        n->Type = a->Flags.SharedResource ? 5 : 4;
        n->Width = si->Width;
        n->Height = si->Height ? si->Height : 1;
        n->Format = a->Format;
        n->Bpp = NvxUmdBpp(a->Format);
        if (a->Flags.VertexBuffer || a->Flags.IndexBuffer) {
            n->Pitch = si->Width;
            n->SizeBytes = si->Width;
        } else {
            NvxUmdRowInfo(a->Format, n->Width, n->Height, &rowBytes, &rows);
            n->Pitch = (rowBytes + 63) & ~63U;
            n->SizeBytes = n->Pitch * rows * (si->Depth ? si->Depth : 1);
        }
        n->RefreshNum = a->RefreshRate.Numerator;
        n->RefreshDen = a->RefreshRate.Denominator ? a->RefreshRate.Denominator : 1000;
        n->SourceId = a->Flags.Primary ? a->VidPnSourceId : (UINT)-1;
        n->ShareId = r->share ? r->shareId : 0;
        n->ShareToken = r->share ? r->shareToken : 0;
        ai[i].pPrivateDriverData = n;
        ai[i].PrivateDriverDataSize = sizeof(*n);
        ai[i].VidPnSourceId = a->VidPnSourceId;
        ai[i].Flags.Primary = a->Flags.Primary ? 1 : 0;
    }
    ZeroMemory(&al, sizeof(al));
    al.hResource = a->hResource;
    al.NumAllocations = a->SurfCount;
    al.pAllocationInfo = ai;
    if (!dev->cb || !dev->cb->pfnAllocateCb) {
        NvxUmdLog("CreateResource: pfnAllocateCb is NULL", 0, 0);
        return E_FAIL;
    }
    {
        static UINT resPriv[4] = { 0x58505645u, 1, 0, 0 };   /* resource-level private data (needed for shared resources) */
        al.pPrivateDriverData = resPriv;
        al.PrivateDriverDataSize = sizeof(resPriv);
    }
    hr = dev->cb->pfnAllocateCb(dev->hRtDevice, &al);
    if (FAILED(hr))
        NvxUmdLog("AllocateCb failed hr/flags", (unsigned long long)(unsigned)hr, a->Flags.Value);
    if (SUCCEEDED(hr)) {
        r->hKm = al.hKMResource;
        for (i = 0; i < a->SurfCount; i++)
            r->hAlloc[i] = ai[i].hAllocation;
        r->nAlloc = a->SurfCount;
    }
    HeapFree(GetProcessHeap(), 0, ai);
    return hr;
}

static HRESULT NvxUmdCreateNine(NVX_UMD_DEVICE *dev, NVX_UMD_RES *r, D3DDDIARG_CREATERESOURCE *a)
{
    IDirect3DDevice9 *nd = dev->nine;
    const D3DDDI_SURFACEINFO *s0 = &a->pSurfList[0];
    D3DFORMAT fmt = (D3DFORMAT)a->Format;
    DWORD usage;
    D3DPOOL pool = NvxUmdPool(a, &usage);
    UINT i;
    HRESULT hr = S_OK;

    /* One CPU copy per texture: Nine's MANAGED pool keeps a RAM backup next to the GPU resource, which doubles dwm.exe's
     * working set (dwmcore turns composition off above 30% of physical memory, event 9024). DEFAULT+DYNAMIC locks map the
     * Nine resource directly. Autogen-mipmap textures stay MANAGED (Nine regenerates levels from the backup). */
    if (pool == D3DPOOL_MANAGED && (a->Flags.Texture || a->Flags.CubeMap || a->Flags.Volume) &&
        !(usage & D3DUSAGE_AUTOGENMIPMAP)) {
        pool = D3DPOOL_DEFAULT;
        usage |= D3DUSAGE_DYNAMIC;
    }

    for (i = 0; i < a->SurfCount; i++) {
        r->w[i] = a->pSurfList[i].Width;
        r->h[i] = a->pSurfList[i].Height ? a->pSurfList[i].Height : 1;
        r->d[i] = a->pSurfList[i].Depth ? a->pSurfList[i].Depth : 1;
    }
    if (a->Pool == D3DDDIPOOL_SYSTEMMEM && !a->Flags.Primary) {
        /* Runtime-owned memory: keep pointers only; the data is copied when used. */
        r->kind = NVX_RK_SYSMEM;
        for (i = 0; i < a->SurfCount; i++) {
            r->sysMem[i] = a->pSurfList[i].pSysMem;
            r->sysPitch[i] = a->pSurfList[i].SysMemPitch;
        }
        if (a->Flags.VertexBuffer || a->Flags.IndexBuffer)
            r->bufSize = s0->Width;
        return S_OK;
    }
    r->pool = pool;
    if (a->Flags.VertexBuffer) {
        IDirect3DVertexBuffer9 *vb;
        r->kind = NVX_RK_VB;
        r->bufSize = s0->Width;
        hr = IDirect3DDevice9_CreateVertexBuffer(nd, s0->Width, usage & (D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY | D3DUSAGE_POINTS),
                                                 0, pool, &vb, NULL);
        r->obj = (IUnknown *)vb;
    } else if (a->Flags.IndexBuffer) {
        IDirect3DIndexBuffer9 *ib;
        r->kind = NVX_RK_IB;
        r->bufSize = s0->Width;
        hr = IDirect3DDevice9_CreateIndexBuffer(nd, s0->Width, usage & (D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY),
                                                a->Format == D3DDDIFMT_INDEX32 ? D3DFMT_INDEX32 : D3DFMT_INDEX16, pool, &ib, NULL);
        r->obj = (IUnknown *)ib;
    } else if (a->Flags.Volume) {
        IDirect3DVolumeTexture9 *vt;
        r->kind = NVX_RK_VOL;
        r->levels = a->SurfCount;
        hr = IDirect3DDevice9_CreateVolumeTexture(nd, s0->Width, s0->Height, s0->Depth, r->levels, usage & ~D3DUSAGE_WRITEONLY,
                                                  fmt, pool, &vt, NULL);
        if (SUCCEEDED(hr)) {
            r->obj = (IUnknown *)vt;
            for (i = 0; i < r->levels; i++)
                IDirect3DVolumeTexture9_GetVolumeLevel(vt, i, &r->vol[i]);
        }
    } else if (a->Flags.CubeMap) {
        IDirect3DCubeTexture9 *ct;
        UINT f, l;
        r->kind = NVX_RK_CUBE;
        r->levels = a->SurfCount / 6;
        if (!r->levels) r->levels = 1;
        hr = IDirect3DDevice9_CreateCubeTexture(nd, s0->Width, r->levels, usage & ~(D3DUSAGE_WRITEONLY | D3DUSAGE_POINTS),
                                                fmt, pool, &ct, NULL);
        if (SUCCEEDED(hr)) {
            r->obj = (IUnknown *)ct;
            for (f = 0; f < 6; f++)
                for (l = 0; l < r->levels && f * r->levels + l < NVX_MAX_SUBRES; l++)
                    IDirect3DCubeTexture9_GetCubeMapSurface(ct, (D3DCUBEMAP_FACES)f, l, &r->surf[f * r->levels + l]);
        }
    } else if (a->Flags.Texture) {
        IDirect3DTexture9 *t;
        r->kind = NVX_RK_TEX;
        r->levels = a->SurfCount;
        if (usage & D3DUSAGE_AUTOGENMIPMAP)
            r->levels = 0;
        hr = IDirect3DDevice9_CreateTexture(nd, s0->Width, r->h[0], r->levels, usage & ~(D3DUSAGE_WRITEONLY | D3DUSAGE_POINTS),
                                            fmt, pool, &t, NULL);
        if (SUCCEEDED(hr)) {
            r->obj = (IUnknown *)t;
            r->levels = IDirect3DTexture9_GetLevelCount(t);
            for (i = 0; i < a->SurfCount && i < r->levels; i++)
                IDirect3DTexture9_GetSurfaceLevel(t, i, &r->surf[i]);
        }
    } else {
        r->kind = NVX_RK_SURF;
        for (i = 0; i < a->SurfCount && SUCCEEDED(hr); i++) {
            if (a->Flags.ZBuffer)
                hr = IDirect3DDevice9_CreateDepthStencilSurface(nd, r->w[i], r->h[i], fmt, D3DMULTISAMPLE_NONE, 0, FALSE,
                                                                &r->surf[i], NULL);
            else if (a->Flags.RenderTarget || a->Flags.Primary)
                hr = IDirect3DDevice9_CreateRenderTarget(nd, r->w[i], r->h[i], fmt, D3DMULTISAMPLE_NONE, 0, TRUE,
                                                         &r->surf[i], NULL);
            else
                hr = IDirect3DDevice9_CreateOffscreenPlainSurface(nd, r->w[i], r->h[i], fmt,
                                                                  D3DPOOL_SYSTEMMEM, &r->surf[i], NULL);
        }
        if (SUCCEEDED(hr) && r->surf[0]) {
            r->obj = (IUnknown *)r->surf[0];
            IUnknown_AddRef(r->obj);
        }
    }
    if (FAILED(hr))
        return hr;
    /* Initial data. */
    for (i = 0; i < a->SurfCount; i++) {
        const D3DDDI_SURFACEINFO *si = &a->pSurfList[i];
        if (!si->pSysMem)
            continue;
        if (r->kind == NVX_RK_VB || r->kind == NVX_RK_IB) {
            void *p;
            HRESULT lh = r->kind == NVX_RK_VB ? IDirect3DVertexBuffer9_Lock((IDirect3DVertexBuffer9 *)r->obj, 0, 0, &p, 0)
                                              : IDirect3DIndexBuffer9_Lock((IDirect3DIndexBuffer9 *)r->obj, 0, 0, &p, 0);
            if (SUCCEEDED(lh)) {
                CopyMemory(p, si->pSysMem, r->bufSize);
                if (r->kind == NVX_RK_VB) IDirect3DVertexBuffer9_Unlock((IDirect3DVertexBuffer9 *)r->obj);
                else IDirect3DIndexBuffer9_Unlock((IDirect3DIndexBuffer9 *)r->obj);
            }
        } else {
            NVX_MAP m;
            if (SUCCEEDED(NvxNineMap(dev, r, i, TRUE, &m))) {
                UINT rowBytes, rows, z;
                NvxUmdRowInfo(a->Format, r->w[i], r->h[i], &rowBytes, &rows);
                for (z = 0; z < (r->kind == NVX_RK_VOL ? r->d[i] : 1); z++)
                    NvxCopyRows(m.p + (SIZE_T)z * m.slice, m.pitch, (const BYTE *)si->pSysMem + (SIZE_T)z * si->SysMemSlicePitch,
                                si->SysMemPitch ? si->SysMemPitch : rowBytes, rowBytes, rows);
                NvxNineUnmap(dev, r, i, &m);
            }
        }
    }
    return S_OK;
}

static void NvxUmdFreeNine(NVX_UMD_RES *r)
{
    UINT i;
    if (r->share) {
        nvx_share_destroy(r->share);
        r->share = NULL;
    }
    for (i = 0; i < NVX_MAX_SUBRES; i++) {
        if (r->surf[i]) { IDirect3DSurface9_Release(r->surf[i]); r->surf[i] = NULL; }
        if (r->vol[i]) { IDirect3DVolume9_Release(r->vol[i]); r->vol[i] = NULL; }
        if (r->sysWrap[i]) { IDirect3DSurface9_Release(r->sysWrap[i]); r->sysWrap[i] = NULL; }
    }
    if (r->obj) { IUnknown_Release(r->obj); r->obj = NULL; }
}

static HRESULT APIENTRY NvxUmdCreateResource(HANDLE hDevice, D3DDDIARG_CREATERESOURCE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r;
    HRESULT hr;
    if (!dev || !a || !a->pSurfList || !a->SurfCount || a->SurfCount > NVX_MAX_SUBRES)
        return E_INVALIDARG;
    r = (NVX_UMD_RES *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    r->hRt = a->hResource;
    r->count = a->SurfCount;
    r->flags = a->Flags;
    r->format = a->Format;
    r->source = a->VidPnSourceId;
    EnterCriticalSection(&dev->lock);
    hr = dev->nine ? NvxUmdCreateNine(dev, r, a) : E_FAIL;
    if (SUCCEEDED(hr) && (a->Flags.Primary || a->Flags.SharedResource ||
                          (a->Flags.RenderTarget && !a->Flags.Texture && r->kind == NVX_RK_SURF))) {
        if (a->Flags.SharedResource && a->SurfCount == 1 && r->surf[0] && NvxUmdBpp(a->Format) == 32) {
            r->share = nvx_share_create(r->w[0], r->h[0], &r->shareId, &r->shareToken);
            if (!r->share)
                NvxUmdLog("shared surface: no GPU buffer", r->w[0], r->h[0]);
        }
        hr = NvxUmdCreateKm(dev, r, a);
        if (SUCCEEDED(hr))
            NvxUmdTrackKm(dev, r, TRUE);
    }
    LeaveCriticalSection(&dev->lock);
    NvxUmdLog("CreateResource fmt/hr", a->Format, (unsigned long long)(unsigned)hr);
    NvxWsDelta("CreateResource", ((unsigned long long)a->Flags.Value << 40) | ((unsigned long long)a->pSurfList[0].Width << 20) | a->pSurfList[0].Height);
    NvxUmdLog("CreateResource flags/size", a->Flags.Value, ((unsigned long long)a->pSurfList[0].Width << 32) | a->pSurfList[0].Height);
    {
        static LONG nc;
        if ((InterlockedIncrement(&nc) & 15) == 0) {
            extern void NvxLogWsCreate(void);
            NvxLogWsCreate();
        }
    }
    if (FAILED(hr)) {
        NvxUmdFreeNine(r);
        HeapFree(GetProcessHeap(), 0, r);
        return hr;
    }
    a->hResource = (HANDLE)r;
    return S_OK;
}

static HRESULT APIENTRY NvxUmdOpenResource(HANDLE hDevice, D3DDDIARG_OPENRESOURCE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r;
    const NVX_UMD_ALLOCINFO *n;
    IDirect3DTexture9 *t = NULL;
    HRESULT hr;
    UINT i;
    if (!dev || !a || !a->NumAllocations || a->NumAllocations > NVX_MAX_SUBRES)
        return E_INVALIDARG;
    n = (const NVX_UMD_ALLOCINFO *)a->pOpenAllocationInfo[0].pPrivateDriverData;
    if (!n || a->pOpenAllocationInfo[0].PrivateDriverDataSize < sizeof(*n)) {
        NvxUmdLog("OpenResource bad private data size", a->pOpenAllocationInfo[0].PrivateDriverDataSize, 0);
        return E_INVALIDARG;
    }
    r = (NVX_UMD_RES *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
    if (!r)
        return E_OUTOFMEMORY;
    r->hRt = a->hResource;
    r->count = a->NumAllocations;
    r->nAlloc = a->NumAllocations;
    r->hKm = a->hKMResource;
    r->format = (D3DDDIFORMAT)n->Format;
    r->opened = TRUE;
    r->flags.SharedResource = 1;
    r->flags.Texture = 1;
    r->kind = NVX_RK_TEX;
    for (i = 0; i < a->NumAllocations; i++) {
        const NVX_UMD_ALLOCINFO *ni = (const NVX_UMD_ALLOCINFO *)a->pOpenAllocationInfo[i].pPrivateDriverData;
        r->hAlloc[i] = a->pOpenAllocationInfo[i].hAllocation;
        if (ni && a->pOpenAllocationInfo[i].PrivateDriverDataSize >= sizeof(*ni))
            r->info[i] = *ni;
        else
            r->info[i] = *n;
        r->w[i] = r->info[i].Width;
        r->h[i] = r->info[i].Height;
        r->d[i] = 1;
    }
    EnterCriticalSection(&dev->lock);
    /* A render-target texture so the opener can both sample and render to it. */
    hr = IDirect3DDevice9_CreateTexture(dev->nine, r->w[0], r->h[0], 1, D3DUSAGE_RENDERTARGET, (D3DFORMAT)r->format,
                                        D3DPOOL_DEFAULT, &t, NULL);
    if (FAILED(hr))
        hr = IDirect3DDevice9_CreateTexture(dev->nine, r->w[0], r->h[0], 1, 0, (D3DFORMAT)r->format, D3DPOOL_MANAGED, &t, NULL);
    if (SUCCEEDED(hr)) {
        r->obj = (IUnknown *)t;
        r->levels = 1;
        IDirect3DTexture9_GetSurfaceLevel(t, 0, &r->surf[0]);
        r->kmNewer = TRUE;
        if (r->info[0].ShareId && a->NumAllocations == 1 && NvxUmdBpp(r->format) == 32) {
            r->share = nvx_share_create(r->w[0], r->h[0], &r->shareId, &r->shareToken);
            if (!r->share)
                NvxUmdLog("opened surface: no GPU buffer", r->w[0], r->h[0]);
        }
        NvxUmdTrackKm(dev, r, TRUE);
    }
    LeaveCriticalSection(&dev->lock);
    NvxUmdLog("OpenResource fmt/hr", r->format, (unsigned long long)(unsigned)hr);
    NvxUmdLog("OpenResource size", r->w[0], r->h[0]);
    NvxWsDelta("OpenResource", ((unsigned long long)r->w[0] << 20) | r->h[0]);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, r);
        return hr;
    }
    a->hResource = (HANDLE)r;
    return S_OK;
}

static HRESULT APIENTRY NvxUmdDestroyResource(HANDLE hDevice, HANDLE hResource)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r = (NVX_UMD_RES *)hResource;
    UINT i;
    if (!dev || !r)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    NvxUmdTrackKm(dev, r, FALSE);
    for (i = 0; i < 4; i++) if (dev->rt[i] == r) dev->rt[i] = NULL;
    if (dev->ds == r) dev->ds = NULL;
    for (i = 0; i < NVX_MAX_STREAMS; i++) if (dev->stream[i] == r) dev->stream[i] = NULL;
    if (dev->indices == r) dev->indices = NULL;
    for (i = 0; i < 32; i++) if (dev->tex[i] == r) dev->tex[i] = NULL;
    NvxUmdFreeNine(r);
    LeaveCriticalSection(&dev->lock);
    if (r->nAlloc && !r->opened) {
        D3DDDICB_DEALLOCATE d;
        HRESULT hr;
        ZeroMemory(&d, sizeof(d));
        d.NumAllocations = r->nAlloc;
        d.HandleList = r->hAlloc;
        d.hResource = r->hRt;
        hr = dev->cb->pfnDeallocateCb(dev->hRtDevice, &d);
        if (FAILED(hr))
            NvxUmdLog("DeallocateCb failed", (unsigned long long)(unsigned)hr,
                (unsigned long long)r->nAlloc);
    }
    HeapFree(GetProcessHeap(), 0, r);
    return S_OK;
}


/* Slow-operation tracing: log (rate limited) when one DDI call takes more than 3 ms. */
static LONGLONG NvxQpcUs(void)
{
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return c.QuadPart * 1000000 / f.QuadPart;
}
static void NvxSlow(const char *what, LONGLONG t0, unsigned long long info)
{
    static LONG n;
    LONGLONG us = NvxQpcUs() - t0;
    if (us > 3000 && n < 200) { n++; NvxUmdLog(what, (unsigned long long)us, info); }
}
static HRESULT APIENTRY NvxUmdLock(HANDLE hDevice, D3DDDIARG_LOCK *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    /* per-call serial log removed: each is a D3DKMTEscape + serial write */
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hResource : NULL;
    UINT sub;
    HRESULT hr = S_OK;
    LONGLONG t0 = NvxQpcUs();
    if (!dev || !r || a->SubResourceIndex >= r->count)
        return E_INVALIDARG;
    sub = a->SubResourceIndex;
    if (a->Flags.NotifyOnly)
        return S_OK;
    EnterCriticalSection(&dev->lock);
    if (r->kind == NVX_RK_VB || r->kind == NVX_RK_IB) {
        DWORD fl = 0;
        UINT off = a->Flags.RangeValid ? a->Range.Offset : 0;
        UINT size = a->Flags.RangeValid ? a->Range.Size : 0;
        void *p;
        if (a->Flags.Discard) fl |= D3DLOCK_DISCARD;
        if (a->Flags.NoOverwrite) fl |= D3DLOCK_NOOVERWRITE;
        if (a->Flags.ReadOnly) fl |= D3DLOCK_READONLY;
        if (r->pool != D3DPOOL_DEFAULT) fl &= ~(D3DLOCK_DISCARD | D3DLOCK_NOOVERWRITE);
        hr = r->kind == NVX_RK_VB ? IDirect3DVertexBuffer9_Lock((IDirect3DVertexBuffer9 *)r->obj, off, size, &p, fl)
                                  : IDirect3DIndexBuffer9_Lock((IDirect3DIndexBuffer9 *)r->obj, off, size, &p, fl);
        if (SUCCEEDED(hr)) {
            a->pSurfData = p;
            a->Pitch = r->bufSize;
            a->SlicePitch = r->bufSize;
            r->lockMode[sub] = 1;
        }
    } else if (r->kind == NVX_RK_SYSMEM) {
        a->pSurfData = (void *)r->sysMem[sub];
        a->Pitch = r->sysPitch[sub];
        r->lockMode[sub] = 3;
    } else if (r->kind == NVX_RK_VOL) {
        D3DLOCKED_BOX lb;
        D3DBOX box;
        if (a->Flags.BoxValid) {
            box.Left = a->Box.Left; box.Top = a->Box.Top; box.Front = a->Box.Front;
            box.Right = a->Box.Right; box.Bottom = a->Box.Bottom; box.Back = a->Box.Back;
        }
        hr = IDirect3DVolume9_LockBox(r->vol[sub], &lb, a->Flags.BoxValid ? &box : NULL,
                                      (a->Flags.ReadOnly ? D3DLOCK_READONLY : 0) | (a->Flags.Discard ? D3DLOCK_DISCARD : 0));
        if (SUCCEEDED(hr)) {
            a->pSurfData = lb.pBits; a->Pitch = lb.RowPitch; a->SlicePitch = lb.SlicePitch;
            r->lockMode[sub] = 5;
        }
    } else {
        D3DLOCKED_RECT lr;
        if (r->kmNewer || (r->nAlloc && r->flags.SharedResource))
            NvxRefreshShared(dev, r);
        hr = r->surf[sub] ? IDirect3DSurface9_LockRect(r->surf[sub], &lr, a->Flags.AreaValid ? &a->Area : NULL,
                                                       (a->Flags.ReadOnly ? D3DLOCK_READONLY : 0) |
                                                       (a->Flags.Discard && r->pool == D3DPOOL_DEFAULT ? D3DLOCK_DISCARD : 0))
                          : E_FAIL;
        if (SUCCEEDED(hr)) {
            a->pSurfData = lr.pBits; a->Pitch = lr.Pitch; a->SlicePitch = 0;
            r->lockMode[sub] = 1;
        } else if (r->nAlloc) {
            /* Fall back to the kernel allocation. */
            void *p;
            if (r->nineNewer) { NvxSyncKm(dev, r, FALSE); r->nineNewer = FALSE; }
            hr = NvxKmLock(dev, r, sub, a->Flags.ReadOnly, &p);
            if (SUCCEEDED(hr)) {
                UINT off = 0;
                if (a->Flags.AreaValid)
                    off = (UINT)a->Area.top * r->info[sub].Pitch + (UINT)a->Area.left * (r->info[sub].Bpp / 8);
                a->pSurfData = (BYTE *)p + off;
                a->Pitch = r->info[sub].Pitch;
                a->SlicePitch = r->info[sub].SizeBytes;
                r->lockMode[sub] = 2;
            }
        }
    }
    LeaveCriticalSection(&dev->lock);
    if (FAILED(hr))
        NvxUmdLog("Lock FAIL hr/kind", (unsigned long long)(unsigned)hr, r->kind);
    NvxWsDelta("Lock", ((unsigned long long)r->kind << 32) | r->lockMode[sub]);
    NvxSlow("SLOW Lock us/kind-mode-w", t0, ((unsigned long long)r->kind << 40) | ((unsigned long long)r->lockMode[sub] << 32) | (r->w[0] & 0xffff));
    return hr;
}

static HRESULT APIENTRY NvxUmdUnlock(HANDLE hDevice, CONST D3DDDIARG_UNLOCK *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    /* per-call serial log removed: each is a D3DKMTEscape + serial write */
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hResource : NULL;
    UINT sub;
    if (!dev || !r || a->SubResourceIndex >= r->count)
        return E_INVALIDARG;
    if (a->Flags.NotifyOnly)
        return S_OK;
    sub = a->SubResourceIndex;
    EnterCriticalSection(&dev->lock);
    switch (r->lockMode[sub]) {
    case 1:
        if (r->kind == NVX_RK_VB) IDirect3DVertexBuffer9_Unlock((IDirect3DVertexBuffer9 *)r->obj);
        else if (r->kind == NVX_RK_IB) IDirect3DIndexBuffer9_Unlock((IDirect3DIndexBuffer9 *)r->obj);
        else {
            IDirect3DSurface9_UnlockRect(r->surf[sub]);
            if (r->nAlloc) r->nineNewer = TRUE;
        }
        break;
    case 5: IDirect3DVolume9_UnlockBox(r->vol[sub]); break;
    case 2: NvxKmUnlock(dev, r, sub); r->kmNewer = TRUE; break;
    default: break;
    }
    r->lockMode[sub] = 0;
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

/* ---- copies ---- */
static HRESULT NvxCpuCopyRect(NVX_UMD_DEVICE *dev, NVX_UMD_RES *s, UINT ss, const RECT *sr, NVX_UMD_RES *d, UINT ds, POINT dp)
{
    NVX_MAP ms, md;
    HRESULT hr;
    UINT bpp, rowBytes, rows, y0, x0b, dy0, dx0b;
    if (s->format != d->format && NvxUmdBpp(s->format) != NvxUmdBpp(d->format))
        return E_NOTIMPL;
    hr = NvxNineMap(dev, s, ss, FALSE, &ms);
    if (FAILED(hr))
        return hr;
    /* Write-only rectangle lock for ordinary surfaces: mapping the whole destination read/write makes
     * nouveau download the entire (tiled VRAM) surface first, ~ms per tiny blit. */
    ZeroMemory(&md, sizeof(md));
    if (d->kind != NVX_RK_SYSMEM && d->kind != NVX_RK_VOL && d->surf[ds] && !(d->sysMem[ds] && !d->surf[ds]) &&
        !NvxUmdIsDxt(s->format)) {
        D3DLOCKED_RECT lr;
        RECT dr;
        dr.left = dp.x; dr.top = dp.y;
        dr.right = dp.x + (sr->right - sr->left); dr.bottom = dp.y + (sr->bottom - sr->top);
        if (SUCCEEDED(IDirect3DSurface9_LockRect(d->surf[ds], &lr, &dr, D3DLOCK_DISCARD))) {
            md.p = (BYTE *)lr.pBits; md.pitch = lr.Pitch; md.mode = 1; md.surf = d->surf[ds]; md.write = TRUE;
            md.rectLocked = TRUE;
        }
    }
    if (!md.p) {
        hr = NvxNineMap(dev, d, ds, TRUE, &md);
        if (FAILED(hr)) {
            NvxNineUnmap(dev, s, ss, &ms);
            return hr;
        }
    }
    bpp = NvxUmdBpp(s->format);
    if (NvxUmdIsDxt(s->format)) {
        UINT bb = s->format == D3DDDIFMT_DXT1 ? 8 : 16;
        rowBytes = ((UINT)(sr->right - sr->left + 3) / 4) * bb;
        rows = (UINT)(sr->bottom - sr->top + 3) / 4;
        x0b = (UINT)sr->left / 4 * bb; y0 = (UINT)sr->top / 4;
        dx0b = (UINT)dp.x / 4 * bb; dy0 = (UINT)dp.y / 4;
    } else {
        rowBytes = (UINT)(sr->right - sr->left) * bpp / 8;
        rows = (UINT)(sr->bottom - sr->top);
        x0b = (UINT)sr->left * bpp / 8; y0 = (UINT)sr->top;
        dx0b = (UINT)dp.x * bpp / 8; dy0 = (UINT)dp.y;
    }
    if (md.rectLocked) { dy0 = 0; dx0b = 0; }
    NvxCopyRows(md.p + (SIZE_T)dy0 * md.pitch + dx0b, md.pitch, ms.p + (SIZE_T)y0 * ms.pitch + x0b, ms.pitch, rowBytes, rows);
    NvxNineUnmap(dev, d, ds, &md);
    NvxNineUnmap(dev, s, ss, &ms);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdBlt(HANDLE hDevice, CONST D3DDDIARG_BLT *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    /* per-call serial log removed: each is a D3DKMTEscape + serial write */
    NVX_UMD_RES *s = a ? (NVX_UMD_RES *)a->hSrcResource : NULL;
    NVX_UMD_RES *d = a ? (NVX_UMD_RES *)a->hDstResource : NULL;
    HRESULT hr = E_FAIL;
    LONGLONG t0 = NvxQpcUs(), tStretch = 0;
    unsigned path = 0;
    if (!dev || !s || !d || a->SrcSubResourceIndex >= s->count || a->DstSubResourceIndex >= d->count)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    NvxRefreshShared(dev, s);
    if (d->opened && d->share && !GetModuleHandleA("dwm.exe"))
        dev->redirected = TRUE;
    if (s->surf[a->SrcSubResourceIndex] && d->surf[a->DstSubResourceIndex] && d->pool == D3DPOOL_DEFAULT &&
        (s->pool == D3DPOOL_DEFAULT)) {
        hr = IDirect3DDevice9_StretchRect(dev->nine, s->surf[a->SrcSubResourceIndex], &a->SrcRect,
                                          d->surf[a->DstSubResourceIndex], &a->DstRect,
                                          a->Flags.Linear ? D3DTEXF_LINEAR : D3DTEXF_POINT);
        path = 1;
        tStretch = NvxQpcUs() - t0;
    }
    /* sysmem -> GPU via UpdateSurface (wrapper surface over the runtime memory) was tried here and produced missing
     * composited elements (wallpaper, taskbar, captions); keep the CPU copy below until it is understood. */
    if (FAILED(hr) && a->SrcRect.right - a->SrcRect.left == a->DstRect.right - a->DstRect.left &&
        a->SrcRect.bottom - a->SrcRect.top == a->DstRect.bottom - a->DstRect.top) {
        POINT p = { a->DstRect.left, a->DstRect.top };
        hr = NvxCpuCopyRect(dev, s, a->SrcSubResourceIndex, &a->SrcRect, d, a->DstSubResourceIndex, p);
        path |= 2;
    }
    if (SUCCEEDED(hr) && d->nAlloc)
        d->nineNewer = TRUE;
    LeaveCriticalSection(&dev->lock);
    if (FAILED(hr))
        NvxUmdLog("Blt FAIL hr/fmts", (unsigned long long)(unsigned)hr, ((unsigned long long)s->format << 32) | d->format);
    NvxWsDelta("Blt", ((unsigned long long)s->kind << 32) | d->kind);
    NvxSlow("SLOW Blt us/path-pools-stretchus", t0, ((unsigned long long)path << 56) | ((unsigned long long)s->pool << 48) | ((unsigned long long)d->pool << 40) | ((unsigned long long)s->kind << 32) | ((unsigned long long)d->kind << 24) | (unsigned long long)(tStretch & 0xffffff));
    return S_OK;
}

static HRESULT APIENTRY NvxUmdTexBlt(HANDLE hDevice, CONST D3DDDIARG_TEXBLT *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    /* per-call serial log removed: each is a D3DKMTEscape + serial write */
    NVX_UMD_RES *s = a ? (NVX_UMD_RES *)a->hSrcResource : NULL;
    NVX_UMD_RES *d = a ? (NVX_UMD_RES *)a->hDstResource : NULL;
    UINT l, levels, sbase = 0, dbase = 0;
    if (!dev || !s || !d)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    levels = d->kind == NVX_RK_CUBE ? d->levels : d->count;
    if (s->kind == NVX_RK_CUBE || d->kind == NVX_RK_CUBE) {
        sbase = a->CubeMapFace * (s->kind == NVX_RK_CUBE ? s->levels : s->count / 6);
        dbase = a->CubeMapFace * d->levels;
    }
    /* Mip chains line up from the top unless the source has more levels. */
    for (l = 0; l < levels; l++) {
        UINT si = sbase + l, di = dbase + l;
        RECT sr;
        POINT dp;
        if (si >= s->count || di >= d->count)
            break;
        sr.left = a->SrcRect.left >> l; sr.top = a->SrcRect.top >> l;
        sr.right = a->SrcRect.right >> l; sr.bottom = a->SrcRect.bottom >> l;
        if (sr.right <= sr.left) sr.right = sr.left + 1;
        if (sr.bottom <= sr.top) sr.bottom = sr.top + 1;
        if ((UINT)sr.right > s->w[si]) sr.right = s->w[si];
        if ((UINT)sr.bottom > s->h[si]) sr.bottom = s->h[si];
        dp.x = a->DstPoint.x >> l; dp.y = a->DstPoint.y >> l;
        NvxCpuCopyRect(dev, s, si, &sr, d, di, dp);
    }
    if (d->nAlloc)
        d->nineNewer = TRUE;
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdBufBlt(HANDLE hDevice, CONST D3DDDIARG_BUFFERBLT *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    /* per-call serial log removed: each is a D3DKMTEscape + serial write */
    NVX_UMD_RES *s = a ? (NVX_UMD_RES *)a->hSrcResource : NULL;
    NVX_UMD_RES *d = a ? (NVX_UMD_RES *)a->hDstResource : NULL;
    const BYTE *sp = NULL;
    void *dpv = NULL;
    HRESULT hr;
    if (!dev || !s || !d)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    if (s->kind == NVX_RK_SYSMEM)
        sp = (const BYTE *)s->sysMem[0];
    else if (s->kind == NVX_RK_VB)
        IDirect3DVertexBuffer9_Lock((IDirect3DVertexBuffer9 *)s->obj, 0, 0, (void **)&sp, D3DLOCK_READONLY);
    else if (s->kind == NVX_RK_IB)
        IDirect3DIndexBuffer9_Lock((IDirect3DIndexBuffer9 *)s->obj, 0, 0, (void **)&sp, D3DLOCK_READONLY);
    hr = d->kind == NVX_RK_VB ? IDirect3DVertexBuffer9_Lock((IDirect3DVertexBuffer9 *)d->obj, 0, 0, &dpv, 0)
       : d->kind == NVX_RK_IB ? IDirect3DIndexBuffer9_Lock((IDirect3DIndexBuffer9 *)d->obj, 0, 0, &dpv, 0) : E_FAIL;
    if (SUCCEEDED(hr) && sp)
        CopyMemory((BYTE *)dpv + a->Offset, sp + a->SrcRange.Offset, a->SrcRange.Size);
    if (SUCCEEDED(hr)) {
        if (d->kind == NVX_RK_VB) IDirect3DVertexBuffer9_Unlock((IDirect3DVertexBuffer9 *)d->obj);
        else IDirect3DIndexBuffer9_Unlock((IDirect3DIndexBuffer9 *)d->obj);
    }
    if (s->kind == NVX_RK_VB) IDirect3DVertexBuffer9_Unlock((IDirect3DVertexBuffer9 *)s->obj);
    else if (s->kind == NVX_RK_IB) IDirect3DIndexBuffer9_Unlock((IDirect3DIndexBuffer9 *)s->obj);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdColorFill(HANDLE hDevice, CONST D3DDDIARG_COLORFILL *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    /* per-call serial log removed: each is a D3DKMTEscape + serial write */
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hResource : NULL;
    HRESULT hr = E_FAIL;
    if (!dev || !r || a->SubResourceIndex >= r->count)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    if (r->surf[a->SubResourceIndex] && r->pool == D3DPOOL_DEFAULT)
        hr = IDirect3DDevice9_ColorFill(dev->nine, r->surf[a->SubResourceIndex], &a->DstRect, a->Color);
    if (FAILED(hr) && NvxUmdBpp(r->format) == 32) {
        NVX_MAP m;
        if (SUCCEEDED(NvxNineMap(dev, r, a->SubResourceIndex, TRUE, &m))) {
            LONG x, y;
            for (y = a->DstRect.top; y < a->DstRect.bottom; y++)
                for (x = a->DstRect.left; x < a->DstRect.right; x++)
                    ((UINT *)(m.p + (SIZE_T)y * m.pitch))[x] = a->Color;
            NvxNineUnmap(dev, r, a->SubResourceIndex, &m);
            hr = S_OK;
        }
    }
    if (r->nAlloc)
        r->nineNewer = TRUE;
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdGenerateMipSubLevels(HANDLE hDevice, CONST D3DDDIARG_GENERATEMIPSUBLEVELS *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hResource : NULL;
    if (!dev || !r || !r->obj || (r->kind != NVX_RK_TEX && r->kind != NVX_RK_CUBE))
        return S_OK;
    EnterCriticalSection(&dev->lock);
    IDirect3DBaseTexture9_GenerateMipSubLevels((IDirect3DBaseTexture9 *)r->obj);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

/* ---- state ---- */
static HRESULT APIENTRY NvxUmdSetRenderState(HANDLE hDevice, CONST D3DDDIARG_RENDERSTATE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    if (a->State == D3DDDIRS_SCENECAPTURE || a->State == D3DDDIRS_ZVISIBLE || a->State == D3DDDIRS_DELETERTPATCH)
        return S_OK;
    EnterCriticalSection(&dev->lock);
    hr = NvxNineComSetRenderState(dev->nine, (D3DRENDERSTATETYPE)a->State,
                                  a->Value);
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetTextureStageState(HANDLE hDevice, CONST D3DDDIARG_TEXTURESTAGESTATE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    DWORD samp = 0;
    HRESULT hr = S_OK;
    if (!dev || !a)
        return E_INVALIDARG;
    switch (a->State) {
    case D3DDDITSS_ADDRESSU: samp = D3DSAMP_ADDRESSU; break;
    case D3DDDITSS_ADDRESSV: samp = D3DSAMP_ADDRESSV; break;
    case D3DDDITSS_ADDRESSW: samp = D3DSAMP_ADDRESSW; break;
    case D3DDDITSS_BORDERCOLOR: samp = D3DSAMP_BORDERCOLOR; break;
    case D3DDDITSS_MAGFILTER: samp = D3DSAMP_MAGFILTER; break;
    case D3DDDITSS_MINFILTER: samp = D3DSAMP_MINFILTER; break;
    case D3DDDITSS_MIPFILTER: samp = D3DSAMP_MIPFILTER; break;
    case D3DDDITSS_MIPMAPLODBIAS: samp = D3DSAMP_MIPMAPLODBIAS; break;
    case D3DDDITSS_MAXMIPLEVEL: samp = D3DSAMP_MAXMIPLEVEL; break;
    case D3DDDITSS_MAXANISOTROPY: samp = D3DSAMP_MAXANISOTROPY; break;
    case D3DDDITSS_SRGBTEXTURE: samp = D3DSAMP_SRGBTEXTURE; break;
    case D3DDDITSS_ELEMENTINDEX: samp = D3DSAMP_ELEMENTINDEX; break;
    case D3DDDITSS_DMAPOFFSET: samp = D3DSAMP_DMAPOFFSET; break;
    default: break;
    }
    EnterCriticalSection(&dev->lock);
    if (samp)
        hr = NvxNineComSetSamplerState(dev->nine, a->Stage,
                                       (D3DSAMPLERSTATETYPE)samp, a->Value);
    else if (a->Stage < 8 && a->State < 33 && a->State != D3DDDITSS_TEXTUREMAP)
        hr = NvxNineComSetTextureStageState(dev->nine, a->Stage,
            (D3DTEXTURESTAGESTATETYPE)a->State, a->Value);
    /* Only the 8 fixed-function stages have stage states; the runtime still sends some for higher sampler slots, and
     * failing one makes it drop the rest of the command batch (every following draw). */
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetTexture(HANDLE hDevice, UINT stage, HANDLE hTex)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r = (NVX_UMD_RES *)hTex;
    HRESULT hr;
    UINT slot;
    if (!dev)
        return E_INVALIDARG;
    /* 0-15 pixel samplers, 256 displacement map, 257-260 vertex texture samplers (same numbers as the API). The
     * runtime unbinds the high ones before the first draw; an error here makes it drop the whole command batch. */
    slot = stage < 16 ? stage : stage - D3DDMAPSAMPLER + 16;
    if (slot >= 32)
        return S_OK;
    EnterCriticalSection(&dev->lock);
    if (r)
        NvxRefreshShared(dev, r);
    hr = IDirect3DDevice9_SetTexture(dev->nine, stage,
        (r && r->kind != NVX_RK_SURF) ?
            (IDirect3DBaseTexture9 *)r->obj : NULL);
    if (SUCCEEDED(hr))
        dev->tex[slot] = r;
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetViewport(HANDLE hDevice, CONST D3DDDIARG_VIEWPORTINFO *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    D3DVIEWPORT9 old;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    old = dev->vp;
    dev->vp.X = a->X; dev->vp.Y = a->Y; dev->vp.Width = a->Width; dev->vp.Height = a->Height;
    hr = NvxNineComSetViewport(dev->nine, &dev->vp);
    if (FAILED(hr))
        dev->vp = old;
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetZRange(HANDLE hDevice, CONST D3DDDIARG_ZRANGE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    D3DVIEWPORT9 old;
    HRESULT hr = S_OK;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    old = dev->vp;
    dev->vp.MinZ = a->MinZ; dev->vp.MaxZ = a->MaxZ;
    if (dev->vp.Width && dev->vp.Height)
        hr = NvxNineComSetViewport(dev->nine, &dev->vp);
    if (FAILED(hr))
        dev->vp = old;
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetScissorRect(HANDLE hDevice, CONST RECT *rc)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev || !rc)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_SetScissorRect(dev->nine, rc);
    if (SUCCEEDED(hr))
        dev->scissor = *rc;
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetRenderTarget(HANDLE hDevice, CONST D3DDDIARG_SETRENDERTARGET *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hRenderTarget : NULL;
    HRESULT hr;
    if (!dev || !a || a->RenderTargetIndex >= 4)
        return E_INVALIDARG;
    if (r && a->SubResourceIndex >= r->count)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    if (r)
        NvxRefreshShared(dev, r);
    hr = NvxNineComSetRenderTarget(dev->nine, a->RenderTargetIndex,
                                   r ? r->surf[a->SubResourceIndex] : NULL);
    if (SUCCEEDED(hr))
        dev->rt[a->RenderTargetIndex] = r;
    /* Nine (the D3D9 API) resets viewport and scissor when target 0 changes, but at the DDI they persist and the runtime need not
     * send them again: without this, DWM's draws were stretched over the whole target on Vista. */
    if (SUCCEEDED(hr) && a->RenderTargetIndex == 0) {
        if (dev->vp.Width && dev->vp.Height)
            NvxNineComSetViewport(dev->nine, &dev->vp);
        if (dev->scissor.right > dev->scissor.left && dev->scissor.bottom > dev->scissor.top)
            IDirect3DDevice9_SetScissorRect(dev->nine, &dev->scissor);
    }
    LeaveCriticalSection(&dev->lock);
    if (FAILED(hr))
        NvxUmdLog("SetRenderTarget FAIL", (unsigned long long)(unsigned)hr, a->RenderTargetIndex);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetDepthStencil(HANDLE hDevice, CONST D3DDDIARG_SETDEPTHSTENCIL *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hZBuffer : NULL;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    if (r && !r->count)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_SetDepthStencilSurface(dev->nine,
                                                 r ? r->surf[0] : NULL);
    if (SUCCEEDED(hr))
        dev->ds = r;
    LeaveCriticalSection(&dev->lock);
    return hr;
}

/* ---- shaders ---- */
static HRESULT APIENTRY NvxUmdCreatePixelShader(HANDLE hDevice, D3DDDIARG_CREATEPIXELSHADER *a, CONST UINT *code)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    IDirect3DPixelShader9 *ps = NULL;
    HRESULT hr;
    if (!dev || !a || !code)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_CreatePixelShader(dev->nine, (const DWORD *)code, &ps);
    LeaveCriticalSection(&dev->lock);
    if (FAILED(hr)) {
        NvxUmdLog("CreatePixelShader FAIL", (unsigned long long)(unsigned)hr, code[0]);
        return hr;
    }
    a->ShaderHandle = (HANDLE)ps;
    return S_OK;
}

static HRESULT APIENTRY NvxUmdDeletePixelShader(HANDLE hDevice, HANDLE h)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (!dev || !h)
        return S_OK;
    EnterCriticalSection(&dev->lock);
    IDirect3DPixelShader9_Release((IDirect3DPixelShader9 *)h);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdSetPixelShader(HANDLE hDevice, HANDLE h)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_SetPixelShader(dev->nine,
                                         (IDirect3DPixelShader9 *)h);
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdCreateVertexShaderFunc(HANDLE hDevice, D3DDDIARG_CREATEVERTEXSHADERFUNC *a, CONST UINT *code)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    IDirect3DVertexShader9 *vs = NULL;
    HRESULT hr;
    if (!dev || !a || !code)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_CreateVertexShader(dev->nine, (const DWORD *)code, &vs);
    LeaveCriticalSection(&dev->lock);
    if (FAILED(hr)) {
        NvxUmdLog("CreateVertexShader FAIL", (unsigned long long)(unsigned)hr, code[0]);
        return hr;
    }
    a->ShaderHandle = (HANDLE)vs;
    return S_OK;
}

static HRESULT APIENTRY NvxUmdDeleteVertexShaderFunc(HANDLE hDevice, HANDLE h)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (!dev || !h)
        return S_OK;
    EnterCriticalSection(&dev->lock);
    IDirect3DVertexShader9_Release((IDirect3DVertexShader9 *)h);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdSetVertexShaderFunc(HANDLE hDevice, HANDLE h)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_SetVertexShader(dev->nine,
                                          (IDirect3DVertexShader9 *)h);
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdCreateVertexShaderDecl(HANDLE hDevice, D3DDDIARG_CREATEVERTEXSHADERDECL *a,
                                                     CONST D3DDDIVERTEXELEMENT *el)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH + 1];
    IDirect3DVertexDeclaration9 *decl = NULL;
    UINT i, n;
    HRESULT hr;
    static const D3DVERTEXELEMENT9 end = D3DDECL_END();
    if (!dev || !a)
        return E_INVALIDARG;
    n = a->NumVertexElements;
    if (n > MAXD3DDECLLENGTH)
        n = MAXD3DDECLLENGTH;
    for (i = 0; i < n; i++) {
        e[i].Stream = el[i].Stream; e[i].Offset = el[i].Offset; e[i].Type = el[i].Type;
        e[i].Method = el[i].Method; e[i].Usage = el[i].Usage; e[i].UsageIndex = el[i].UsageIndex;
    }
    e[n] = end;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_CreateVertexDeclaration(dev->nine, e, &decl);
    LeaveCriticalSection(&dev->lock);
    if (FAILED(hr)) {
        NvxUmdLog("CreateVertexDecl FAIL", (unsigned long long)(unsigned)hr, n);
        return hr;
    }
    a->ShaderHandle = (HANDLE)decl;
    return S_OK;
}

static HRESULT APIENTRY NvxUmdDeleteVertexShaderDecl(HANDLE hDevice, HANDLE h)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (!dev || !h)
        return S_OK;
    EnterCriticalSection(&dev->lock);
    IDirect3DVertexDeclaration9_Release((IDirect3DVertexDeclaration9 *)h);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdSetVertexShaderDecl(HANDLE hDevice, HANDLE h)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_SetVertexDeclaration(dev->nine,
        (IDirect3DVertexDeclaration9 *)h);
    LeaveCriticalSection(&dev->lock);
    return hr;
}

#define NVX_CONST_FN(Name, Arg, T, Call)                                                         \
    static HRESULT APIENTRY Name(HANDLE hDevice, CONST Arg *a, CONST T *data)                    \
    {                                                                                            \
        NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;                                         \
        if (!dev || !a)                                                                          \
            return E_INVALIDARG;                                                                 \
        EnterCriticalSection(&dev->lock);                                                        \
        Call(dev->nine, a->Register, (const void *)data, a->Count);                              \
        LeaveCriticalSection(&dev->lock);                                                        \
        return S_OK;                                                                             \
    }

NVX_CONST_FN(NvxUmdSetVsConstF, D3DDDIARG_SETVERTEXSHADERCONST, VOID, IDirect3DDevice9_SetVertexShaderConstantF)
NVX_CONST_FN(NvxUmdSetVsConstI, D3DDDIARG_SETVERTEXSHADERCONSTI, INT, IDirect3DDevice9_SetVertexShaderConstantI)
NVX_CONST_FN(NvxUmdSetVsConstB, D3DDDIARG_SETVERTEXSHADERCONSTB, BOOL, IDirect3DDevice9_SetVertexShaderConstantB)
NVX_CONST_FN(NvxUmdSetPsConstF, D3DDDIARG_SETPIXELSHADERCONST, FLOAT, IDirect3DDevice9_SetPixelShaderConstantF)
NVX_CONST_FN(NvxUmdSetPsConstI, D3DDDIARG_SETPIXELSHADERCONSTI, INT, IDirect3DDevice9_SetPixelShaderConstantI)
NVX_CONST_FN(NvxUmdSetPsConstB, D3DDDIARG_SETPIXELSHADERCONSTB, BOOL, IDirect3DDevice9_SetPixelShaderConstantB)

/* ---- streams / indices ---- */
static HRESULT APIENTRY NvxUmdSetStreamSource(HANDLE hDevice, CONST D3DDDIARG_SETSTREAMSOURCE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hVertexBuffer : NULL;
    if (!dev || !a || a->Stream >= NVX_MAX_STREAMS)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    dev->stream[a->Stream] = r;
    dev->streamOff[a->Stream] = a->Offset;
    dev->streamStride[a->Stream] = a->Stride;
    dev->umStream[a->Stream] = NULL;
    if (r && r->kind == NVX_RK_SYSMEM) {
        dev->umStream[a->Stream] = (const BYTE *)r->sysMem[0] + a->Offset;
        dev->umStride[a->Stream] = a->Stride;
    } else {
        IDirect3DDevice9_SetStreamSource(dev->nine, a->Stream, r ? (IDirect3DVertexBuffer9 *)r->obj : NULL, a->Offset, a->Stride);
    }
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdSetStreamSourceUm(HANDLE hDevice, CONST D3DDDIARG_SETSTREAMSOURCEUM *a, CONST VOID *p)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (!dev || !a || a->Stream >= NVX_MAX_STREAMS)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    dev->stream[a->Stream] = NULL;
    dev->umStream[a->Stream] = (const BYTE *)p;
    dev->umStride[a->Stream] = a->Stride;
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdSetStreamSourceFreq(HANDLE hDevice, CONST D3DDDIARG_SETSTREAMSOURCEFREQ *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    IDirect3DDevice9_SetStreamSourceFreq(dev->nine, a->Stream, a->Divider);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdSetIndices(HANDLE hDevice, CONST D3DDDIARG_SETINDICES *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hIndexBuffer : NULL;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    dev->indices = r;
    dev->indexStride = a->Stride;
    dev->umIndices = NULL;
    if (r && r->kind == NVX_RK_SYSMEM) {
        dev->umIndices = (const BYTE *)r->sysMem[0];
        dev->umIndexSize = a->Stride;
    } else {
        IDirect3DDevice9_SetIndices(dev->nine, r ? (IDirect3DIndexBuffer9 *)r->obj : NULL);
    }
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdSetIndicesUm(HANDLE hDevice, UINT indexSize, CONST VOID *p)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (!dev)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    dev->indices = NULL;
    dev->umIndices = (const BYTE *)p;
    dev->umIndexSize = indexSize;
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static UINT NvxVertexCount(D3DPRIMITIVETYPE t, UINT prims)
{
    switch (t) {
    case D3DPT_POINTLIST: return prims;
    case D3DPT_LINELIST: return prims * 2;
    case D3DPT_LINESTRIP: return prims + 1;
    case D3DPT_TRIANGLELIST: return prims * 3;
    case D3DPT_TRIANGLESTRIP: case D3DPT_TRIANGLEFAN: return prims + 2;
    default: return prims * 3;
    }
}

/* Copy up to `bytes` from application-supplied user memory without faulting: the runtime's vertex counts can overshoot the real buffer for
 * indexed user-memory draws. Copies only the committed/readable prefix and zero-fills the rest. */
static void NvxSafeCopyUm(void *dst, const void *src, SIZE_T bytes)
{
    const BYTE *s = (const BYTE *)src;
    BYTE *d = (BYTE *)dst;
    SIZE_T done = 0;
    while (done < bytes) {
        MEMORY_BASIC_INFORMATION mbi;
        SIZE_T avail, n;
        if (!VirtualQuery(s + done, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || !(mbi.Protect & 0xFE /* any readable protection */))
            break;
        avail = (SIZE_T)((const BYTE *)mbi.BaseAddress + mbi.RegionSize - (s + done));
        n = bytes - done < avail ? bytes - done : avail;
        CopyMemory(d + done, s + done, n);
        done += n;
    }
    if (done < bytes) {
        static LONG warned;
        if (InterlockedIncrement(&warned) <= 8)
            NvxUmdLog("UM copy clamped want/got", (unsigned long long)bytes, (unsigned long long)done);
        ZeroMemory(d + done, bytes - done);
    }
}

/* Upload user-memory streams covering vertices [0, endVertex). */
/* User-pointer geometry is streamed through a ring: append with NOOVERWRITE and discard only on wrap. A discard per draw
 * makes wined3d/Zink allocate a new buffer each time until the batch is submitted. */
#define NVX_UM_RING (1024u * 1024u)
static void NvxBindUmStreams(NVX_UMD_DEVICE *dev, UINT endVertex)
{
    UINT s;
    for (s = 0; s < NVX_MAX_STREAMS; s++) {
        UINT bytes, off;
        DWORD flags = D3DLOCK_NOOVERWRITE;
        void *p;
        if (!dev->umStream[s])
            continue;
        bytes = endVertex * dev->umStride[s];
        if (!bytes)
            bytes = dev->umStride[s];
        if (dev->umVbSize[s] < bytes) {
            UINT sz = bytes < NVX_UM_RING / 2 ? NVX_UM_RING : bytes * 2;
            if (dev->umVb[s])
                IDirect3DVertexBuffer9_Release(dev->umVb[s]);
            dev->umVb[s] = NULL;
            dev->umVbSize[s] = 0;
            if (FAILED(IDirect3DDevice9_CreateVertexBuffer(dev->nine, sz, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0,
                                                           D3DPOOL_DEFAULT, &dev->umVb[s], NULL)))
                continue;
            dev->umVbSize[s] = sz;
            dev->umVbPos[s] = 0;
            flags = D3DLOCK_DISCARD;
        }
        off = (dev->umVbPos[s] + 15u) & ~15u;
        if (off + bytes > dev->umVbSize[s] || off + bytes < off) {
            off = 0;
            flags = D3DLOCK_DISCARD;
        }
        if (SUCCEEDED(IDirect3DVertexBuffer9_Lock(dev->umVb[s], off, bytes, &p, flags))) {
            NvxSafeCopyUm(p, dev->umStream[s], bytes);
            IDirect3DVertexBuffer9_Unlock(dev->umVb[s]);
            dev->umVbPos[s] = off + bytes;
        }
        IDirect3DDevice9_SetStreamSource(dev->nine, s, dev->umVb[s], off, dev->umStride[s]);
    }
}

static BOOL NvxBindUmIndices(NVX_UMD_DEVICE *dev, const BYTE *src, UINT indexSize, UINT count, UINT *first)
{
    UINT bytes = count * indexSize;
    D3DFORMAT f = indexSize == 4 ? D3DFMT_INDEX32 : D3DFMT_INDEX16;
    void *p;
    UINT off;
    DWORD flags = D3DLOCK_NOOVERWRITE;
    if (!src || !bytes)
        return FALSE;
    if (dev->umIbSize < bytes || dev->umIbFmt != f) {
        UINT sz = bytes < NVX_UM_RING / 2 ? NVX_UM_RING : bytes * 2;
        if (dev->umIb)
            IDirect3DIndexBuffer9_Release(dev->umIb);
        dev->umIb = NULL;
        dev->umIbSize = 0;
        if (FAILED(IDirect3DDevice9_CreateIndexBuffer(dev->nine, sz, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, f, D3DPOOL_DEFAULT,
                                                      &dev->umIb, NULL)))
            return FALSE;
        dev->umIbSize = sz;
        dev->umIbFmt = f;
        dev->umIbPos = 0;
    }
    off = (dev->umIbPos + 3u) & ~3u;
    if (!off || off + bytes > dev->umIbSize || off + bytes < off) {
        off = 0;
        flags = D3DLOCK_DISCARD;
    }
    if (FAILED(IDirect3DIndexBuffer9_Lock(dev->umIb, off, bytes, &p, flags)))
        return FALSE;
    dev->umIbPos = off + bytes;
    *first = off / indexSize;
    NvxSafeCopyUm(p, src, bytes);
    IDirect3DIndexBuffer9_Unlock(dev->umIb);
    IDirect3DDevice9_SetIndices(dev->nine, dev->umIb);
    return TRUE;
}

static void NvxPreDraw(NVX_UMD_DEVICE *dev)
{
    UINT i;
    /* Surfaces this process shares out may be written by another process at any time, and can be sampled without a
     * SetTexture DDI (state blocks): bring all of them up to date at the first draw of each frame. */
    if (dev->sharedFrame != dev->frame + 1) {
        dev->sharedFrame = dev->frame + 1;
        for (i = 0; i < dev->kmCount; i++)
            if (dev->kmList[i]->share && !dev->kmList[i]->opened)
                NvxRefreshShared(dev, dev->kmList[i]);
    }
    for (i = 0; i < 32; i++)
        if (dev->tex[i] && dev->tex[i]->nAlloc)
            NvxRefreshShared(dev, dev->tex[i]);
}

static void NvxPostDraw(NVX_UMD_DEVICE *dev, HRESULT hr)
{
    LONG n = InterlockedIncrement(&dev->draws);
    NvxMarkRtDirty(dev);
    NvxWsDelta("Draw", (unsigned long long)n);
    if (FAILED(hr) || n <= 4 || (n & 1023) == 0)
        NvxUmdLog("Draw hr/count", (unsigned long long)(unsigned)hr, (unsigned long long)n);
}

static HRESULT APIENTRY NvxUmdDrawPrimitive(HANDLE hDevice, CONST D3DDDIARG_DRAWPRIMITIVE *a, CONST UINT *flags)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    (void)flags;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    NvxPreDraw(dev);
    NvxBindUmStreams(dev, a->VStart + NvxVertexCount(a->PrimitiveType, a->PrimitiveCount));
    hr = NvxNineComDrawPrimitive(dev->nine, a->PrimitiveType, a->VStart, a->PrimitiveCount);
    NvxPostDraw(dev, hr);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdDrawPrimitive2(HANDLE hDevice, CONST D3DDDIARG_DRAWPRIMITIVE2 *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    UINT stride, start;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    stride = dev->umStream[0] ? dev->umStride[0] : dev->streamStride[0];
    start = stride ? a->FirstVertexOffset / stride : 0;
    NvxPreDraw(dev);
    NvxBindUmStreams(dev, start + NvxVertexCount(a->PrimitiveType, a->PrimitiveCount));
    hr = NvxNineComDrawPrimitive(dev->nine, a->PrimitiveType, start, a->PrimitiveCount);
    NvxPostDraw(dev, hr);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdDrawIndexedPrimitive(HANDLE hDevice, CONST D3DDDIARG_DRAWINDEXEDPRIMITIVE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    UINT start = a ? a->StartIndex : 0;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    NvxPreDraw(dev);
    NvxBindUmStreams(dev, (UINT)((INT)a->MinIndex + a->BaseVertexIndex) + a->NumVertices);
    if (dev->umIndices) {
        UINT cnt = NvxVertexCount(a->PrimitiveType, a->PrimitiveCount);
        start = 0;
        NvxBindUmIndices(dev, dev->umIndices + (SIZE_T)a->StartIndex * dev->umIndexSize, dev->umIndexSize, cnt, &start);
    }
    hr = IDirect3DDevice9_DrawIndexedPrimitive(dev->nine, a->PrimitiveType, a->BaseVertexIndex, a->MinIndex, a->NumVertices,
                                               start, a->PrimitiveCount);
    NvxPostDraw(dev, hr);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdDrawIndexedPrimitive2(HANDLE hDevice, CONST D3DDDIARG_DRAWINDEXEDPRIMITIVE2 *a, UINT indexSize,
                                                    CONST VOID *indices, CONST UINT *flags)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    UINT stride, cnt;
    INT base;
    UINT first = 0;
    HRESULT hr = E_FAIL;
    (void)flags;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    stride = dev->umStream[0] ? dev->umStride[0] : dev->streamStride[0];
    base = stride ? a->BaseVertexOffset / (INT)stride : 0;
    cnt = NvxVertexCount(a->PrimitiveType, a->PrimitiveCount);
    NvxPreDraw(dev);
    NvxBindUmStreams(dev, (UINT)((INT)a->MinIndex + base) + a->NumVertices);
    if (NvxBindUmIndices(dev, (const BYTE *)indices + a->StartIndexOffset, indexSize, cnt, &first))
        hr = IDirect3DDevice9_DrawIndexedPrimitive(dev->nine, a->PrimitiveType, base, a->MinIndex, a->NumVertices, first,
                                                   a->PrimitiveCount);
    NvxPostDraw(dev, hr);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdClear(HANDLE hDevice, CONST D3DDDIARG_CLEAR *a, UINT n, CONST RECT *rects)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    /* per-call serial log removed: each is a D3DKMTEscape + serial write */
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = NvxNineComClear(dev->nine, n, (const D3DRECT *)rects, a->Flags & 7, a->FillColor, a->FillDepth, a->FillStencil);
    NvxMarkRtDirty(dev);
    LeaveCriticalSection(&dev->lock);
    if (FAILED(hr))
        NvxUmdLog("Clear FAIL", (unsigned long long)(unsigned)hr, a->Flags);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdSetClipPlane(HANDLE hDevice, CONST D3DDDIARG_SETCLIPPLANE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_SetClipPlane(dev->nine, a->Index, a->Plane);
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetTransform(HANDLE hDevice, CONST D3DDDIARG_SETTRANSFORM *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_SetTransform(dev->nine, a->TransformType,
                                       &a->Matrix);
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetMaterial(HANDLE hDevice, CONST D3DDDIARG_SETMATERIAL *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    /* D3DDDIARG_SETMATERIAL has the D3DMATERIAL9 layout (Diffuse, Ambient, Specular, Emissive, Power). */
    hr = NvxNineComSetMaterial(dev->nine, (CONST D3DMATERIAL9 *)a);
    LeaveCriticalSection(&dev->lock);
    return hr;
}

static HRESULT APIENTRY NvxUmdSetLight(HANDLE hDevice, CONST D3DDDIARG_SETLIGHT *a, CONST D3DDDI_LIGHT *light)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr = S_OK;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    switch (a->DataType) {
    case D3DDDI_SETLIGHT_ENABLE:
        hr = NvxNineComSetLight(dev->nine, a->Index, 0U, NULL);
        break;
    case D3DDDI_SETLIGHT_DISABLE:
        hr = NvxNineComSetLight(dev->nine, a->Index, 1U, NULL);
        break;
    case D3DDDI_SETLIGHT_DATA:
        /* D3DDDI_LIGHT has the D3DLIGHT9 layout. */
        hr = NvxNineComSetLight(dev->nine, a->Index, 2U,
            light ? (CONST D3DLIGHT9 *)light : NULL);
        break;
    default:
        hr = E_INVALIDARG;
        break;
    }
    LeaveCriticalSection(&dev->lock);
    return hr;
}

/* Nine keeps lights in a sparse table indexed by SetLight, so there is no per-index object to create or free. */
static HRESULT APIENTRY NvxUmdCreateLight(HANDLE hDevice, CONST D3DDDIARG_CREATELIGHT *a)
{
    return (hDevice && a) ? S_OK : E_INVALIDARG;
}

static HRESULT APIENTRY NvxUmdDestroyLight(HANDLE hDevice, CONST D3DDDIARG_DESTROYLIGHT *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    NvxNineComSetLight(dev->nine, a->Index, 1U, NULL);
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdMultiplyTransform(HANDLE hDevice, CONST D3DDDIARG_MULTIPLYTRANSFORM *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    HRESULT hr;
    if (!dev || !a)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    hr = IDirect3DDevice9_MultiplyTransform(dev->nine, a->TransformType,
                                            &a->Matrix);
    LeaveCriticalSection(&dev->lock);
    return hr;
}

/* Every allocation lives in the VRAM/GART segments the KMD manages; the D3D runtime only needs S_OK ("all resident"). */
static HRESULT APIENTRY NvxUmdQueryResourceResidency(HANDLE hDevice, CONST D3DDDIARG_QUERYRESOURCERESIDENCY *a)
{
    return (hDevice && a) ? S_OK : E_INVALIDARG;
}

/* Exact-arity entries (x86 stdcall: the callee pops what the runtime pushed). Patches are not advertised in the caps. */
static HRESULT APIENTRY NvxUmdDrawRectPatch(HANDLE hDevice, CONST D3DDDIARG_DRAWRECTPATCH *a, CONST D3DDDIRECTPATCH_INFO *i, CONST FLOAT *s)
{
    (void)hDevice; (void)a; (void)i; (void)s;
    return E_NOTIMPL;
}

static HRESULT APIENTRY NvxUmdDrawTriPatch(HANDLE hDevice, CONST D3DDDIARG_DRAWTRIPATCH *a, CONST D3DDDITRIPATCH_INFO *i, CONST FLOAT *s)
{
    (void)hDevice; (void)a; (void)i; (void)s;
    return E_NOTIMPL;
}

/* Palettized surfaces are not advertised (no P8 format in the format table), so there is no palette state to update. */
static HRESULT APIENTRY NvxUmdUpdatePalette(HANDLE hDevice, CONST D3DDDIARG_UPDATEPALETTE *a, CONST PALETTEENTRY *e)
{
    (void)e;
    return (hDevice && a) ? S_OK : E_INVALIDARG;
}

static HRESULT APIENTRY NvxUmdValidateDevice(HANDLE hDevice, D3DDDIARG_VALIDATETEXTURESTAGESTATE *a)
{
    (void)hDevice;
    if (a)
        a->NumPasses = 1;
    return S_OK;
}

static HRESULT APIENTRY NvxUmdGetInfo(HANDLE hDevice, UINT id, VOID *p, UINT size)
{
    (void)hDevice; (void)id;
    if (p && size)
        ZeroMemory(p, size);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdFlush(HANDLE hDevice)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (!dev)
        return E_INVALIDARG;
    EnterCriticalSection(&dev->lock);
    NvxWriteBackAll(dev);
    dev->frame++;
    if (dev->redirected && dev->cmdBuf && dev->cb && dev->cb->pfnRenderCb) {
        /* The pixels are already in the surface (GPU copy, waited for). The runtime adds its present history token
         * to this submission, which tells DWM the window changed. */
        D3DDDICB_RENDER r;
        HRESULT hr;
        ZeroMemory(&r, sizeof(r));
        *(UINT *)dev->cmdBuf = 0;
        r.CommandLength = sizeof(UINT);
        r.hContext = dev->hContext;
        hr = dev->cb->pfnRenderCb(dev->hRtDevice, &r);
        if (SUCCEEDED(hr) && r.pNewCommandBuffer)
            dev->cmdBuf = r.pNewCommandBuffer;
        dev->redirected = FALSE;
    }
    LeaveCriticalSection(&dev->lock);
    return S_OK;
}

/* Queries: only EVENT is advertised. The runtime uses it to keep the application from running frames ahead of the
 * GPU, so it must complete only when the GPU really has: reporting it done at once let queued batches (and their
 * system memory) grow until a 2 GB guest ran out. */
typedef struct NVX_UMD_QUERY { D3DDDIQUERYTYPE type; IDirect3DQuery9 *q9; } NVX_UMD_QUERY;

static HRESULT APIENTRY NvxUmdCreateQuery(HANDLE hDevice, D3DDDIARG_CREATEQUERY *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_QUERY *q;
    if (!a)
        return E_INVALIDARG;
    NvxUmdLog("CreateQuery type", a->QueryType, 0);
    if (a->QueryType != D3DDDIQUERYTYPE_EVENT)
        return D3DERR_NOTAVAILABLE;
    q = (NVX_UMD_QUERY *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*q));
    if (!q)
        return E_OUTOFMEMORY;
    q->type = a->QueryType;
    if (dev && dev->nine) {
        EnterCriticalSection(&dev->lock);
        if (FAILED(IDirect3DDevice9_CreateQuery(dev->nine, D3DQUERYTYPE_EVENT, &q->q9)))
            q->q9 = NULL;
        LeaveCriticalSection(&dev->lock);
    }
    a->hQuery = (HANDLE)q;
    return S_OK;
}

static HRESULT APIENTRY NvxUmdDestroyQuery(HANDLE hDevice, HANDLE hQuery)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_QUERY *q = (NVX_UMD_QUERY *)hQuery;
    if (!q)
        return S_OK;
    if (q->q9 && dev) {
        EnterCriticalSection(&dev->lock);
        IDirect3DQuery9_Release(q->q9);
        LeaveCriticalSection(&dev->lock);
    }
    HeapFree(GetProcessHeap(), 0, q);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdIssueQuery(HANDLE hDevice, CONST D3DDDIARG_ISSUEQUERY *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_QUERY *q = a ? (NVX_UMD_QUERY *)a->hQuery : NULL;
    if (dev && q && q->q9 && a->Flags.End) {
        EnterCriticalSection(&dev->lock);
        IDirect3DQuery9_Issue(q->q9, D3DISSUE_END);
        LeaveCriticalSection(&dev->lock);
    }
    return S_OK;
}

static HRESULT APIENTRY NvxUmdGetQueryData(HANDLE hDevice, CONST D3DDDIARG_GETQUERYDATA *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_QUERY *q = a ? (NVX_UMD_QUERY *)a->hQuery : NULL;
    HRESULT hr = S_OK;
    if (!a)
        return E_INVALIDARG;
    if (dev && q && q->q9) {
        EnterCriticalSection(&dev->lock);
        hr = IDirect3DQuery9_GetData(q->q9, NULL, 0, D3DGETDATA_FLUSH);
        LeaveCriticalSection(&dev->lock);
        if (hr == S_FALSE)
            return S_FALSE;
    }
    if (a->pData)
        *(BOOL *)a->pData = TRUE;
    return S_OK;
}

static BOOL NvxGpuPresentDone;
static HRESULT APIENTRY NvxUmdPresent(HANDLE hDevice, CONST D3DDDIARG_PRESENT *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *s = a ? (NVX_UMD_RES *)a->hSrcResource : NULL;
    NVX_UMD_RES *d = a ? (NVX_UMD_RES *)a->hDstResource : NULL;
    D3DDDICB_PRESENT pr;
    HRESULT hr;
    static LONG n;
    LONG k;
    LONGLONG gpT0e = NvxQpcUs();
    if (!dev || !s)
        return E_INVALIDARG;
    /* GPU present (as on XP): copy the Nine render target straight into the destination allocation in
     * video memory with the copy engine; the KMD is then asked to blit an empty rectangle. */
    {
        static LONG gpuOk, gpuFail;
        UINT ssub = a->SrcSubResourceIndex < s->count ? a->SrcSubResourceIndex : 0;
        UINT dsub = d && a->DstSubResourceIndex < d->count ? a->DstSubResourceIndex : 0;
        /* Head (VidPn source) this swap chain scans out on: DWM creates one back buffer chain per monitor, each resource
         * carries its VidPnSourceId. The KMD resolves that head's primary. */
        UINT head = s->source < 2 ? s->source : 0;
        NvxGpuPresentDone = FALSE;
        LONGLONG gpT0 = NvxQpcUs();
        {
            static LONG dn;
            if (dn++ < 6 || (head && dn < 40))
                NvxUmdLog("Present diag dst/nAlloc srcKind/surf", ((unsigned long long)(d != NULL) << 32) | (d ? d->nAlloc : 0),
                          ((unsigned long long)s->kind << 32) | (s->surf[ssub] != NULL) | ((unsigned long long)s->w[ssub] << 8));
            if (dn < 12)
                NvxUmdLog("Present head/flags", head, s->flags.Value);
        }
        if (s->surf[ssub] && (s->w[ssub] >= 32) && nvx_nine_is_zink()) {
            /* Zink/NVK render target: read it back into the source allocation; the KMD present below blits it. */
            void *p = NULL;
            EnterCriticalSection(&dev->lock);
            if (s->nAlloc && SUCCEEDED(NvxKmLock(dev, s, ssub, FALSE, &p)) && p) {
                if (nvx_nine_readback(dev->nine, s->surf[ssub], s->w[ssub], s->h[ssub], p, s->info[ssub].Pitch))
                    s->nineNewer = FALSE;
                NvxKmUnlock(dev, s, ssub);
            }
            LeaveCriticalSection(&dev->lock);
        } else
        if (s->surf[ssub] && (s->w[ssub] >= 32)) {
            UINT w = s->w[ssub], h = s->h[ssub];
            void *p = NULL;
            EnterCriticalSection(&dev->lock);
            if (d && d->nAlloc) {
                if (d->w[dsub] < w) w = d->w[dsub];
                if (d->h[dsub] < h) h = d->h[dsub];
                if (SUCCEEDED(NvxKmLock(dev, d, dsub, FALSE, &p)) && p) {
                    if (nvx_nine_present_gpu(dev->nine, s->surf[ssub], w, h, p, d->info[dsub].Pitch, head)) {
                        NvxGpuPresentDone = TRUE;
                        s->nineNewer = FALSE;
                        d->nineNewer = FALSE;
                    }
                    NvxKmUnlock(dev, d, dsub);
                }
            } else if (GetModuleHandleA("dwm.exe")) {
                /* The compositor's full-screen chain: no destination in the call, the KMD uses the head's primary. */
                if (nvx_nine_present_gpu(dev->nine, s->surf[ssub], w, h, NULL, 0, head)) {
                    NvxGpuPresentDone = TRUE;
                    s->nineNewer = FALSE;
                }
            } else if (s->nAlloc && SUCCEEDED(NvxKmLock(dev, s, ssub, FALSE, &p)) && p) {
                /* An application window: fill its own back buffer and let DxgkDdiPresent place it (DstRect and the
                 * window's clip list are only known there). */
                if (nvx_nine_present_gpu(dev->nine, s->surf[ssub], w, h, p, s->info[ssub].Pitch, head)) {
                    NvxGpuPresentDone = TRUE;
                    s->nineNewer = FALSE;
                }
                NvxKmUnlock(dev, s, ssub);
            }
            LeaveCriticalSection(&dev->lock);
            {
                static LONGLONG gAcc, gMax, gT0; static LONG gN;
                LONGLONG now = NvxQpcUs(), us = now - gpT0;
                if (!gT0) gT0 = now;
                gAcc += us; if (us > gMax) gMax = us;
                if (++gN == 60) {
                    NvxUmdLog("GPU present avg/max us, fps*10", ((unsigned long long)(gAcc / 60) << 32) | (unsigned)gMax,
                              (unsigned long long)(600000000LL / (now - gT0 ? now - gT0 : 1)));
                    gN = 0; gAcc = 0; gMax = 0; gT0 = now;
                }
            }
            if (NvxGpuPresentDone) { if (gpuOk++ < 3) NvxUmdLog("GPU present ok w/h", w, h); }
            else if (gpuFail++ < 6) NvxUmdLog("GPU present failed why/h", (unsigned)g_NvxPgWhy, h);
        }
    }
    {
        static LARGE_INTEGER qf; static LONG pn; static LONGLONG acc, mx;
        LARGE_INTEGER t0, t1; LONGLONG us;
        if (!qf.QuadPart) QueryPerformanceFrequency(&qf);
        QueryPerformanceCounter(&t0);
        EnterCriticalSection(&dev->lock);
        NvxWriteBackAll(dev);
        dev->frame++;
        LeaveCriticalSection(&dev->lock);
        QueryPerformanceCounter(&t1);
        us = (t1.QuadPart - t0.QuadPart) * 1000000 / qf.QuadPart;
        acc += us; if (us > mx) mx = us;
        if (++pn % 30 == 0) {
            NvxUmdLog("Present writeback avg/max us", (unsigned long long)(acc / 30), (unsigned long long)mx);
            acc = 0; mx = 0;
        }
    }
    if (!s->nAlloc) {
        NvxUmdLog("Present src without allocation", s->kind, s->flags.Value);
        return S_OK;
    }
    ZeroMemory(&pr, sizeof(pr));
    pr.hSrcAllocation = s->hAlloc[a->SrcSubResourceIndex < s->nAlloc ? a->SrcSubResourceIndex : 0];
    pr.hDstAllocation = (d && d->nAlloc) ? d->hAlloc[a->DstSubResourceIndex < d->nAlloc ? a->DstSubResourceIndex : 0] : 0;
    pr.hContext = dev->hContext;
    {
        static LONGLONG cbAcc, inAcc, gapAcc, lastEnd; static LONG cn;
        LONGLONG c0 = NvxQpcUs(), c1;
        hr = dev->cb->pfnPresentCb(dev->hRtDevice, &pr);
        c1 = NvxQpcUs();
        cbAcc += c1 - c0; inAcc += c1 - gpT0e; if (lastEnd) gapAcc += gpT0e - lastEnd; lastEnd = c1;
        if (++cn == 30) {
            NvxUmdLog("Present cb/inside us, gap us", ((unsigned long long)(cbAcc / 30) << 32) | (unsigned)(inAcc / 30),
                      (unsigned long long)(gapAcc / 30));
            cn = 0; cbAcc = inAcc = gapAcc = 0;
        }
    }
    k = InterlockedIncrement(&n);
    if (FAILED(hr) || k <= 8 || (k & 255) == 0)
        NvxUmdLog("Present hr/n", (unsigned long long)(unsigned)hr, (unsigned long long)k);
    NvxWsDelta("Present", (unsigned long long)k);
    if (k <= 16 || (k & 31) == 0)
        NvxLogWs("Present wsMB/privMB");
    return hr;
}

/* dwmcore disables composition when dwm.exe's working set exceeds 30% of physical memory (event 9024): track ours. */
typedef struct { DWORD cb, PageFaultCount; SIZE_T PeakWorkingSetSize, WorkingSetSize, a, b, c, d, PagefileUsage, PeakPagefileUsage, PrivateUsage; } NVX_PMC;
void NvxLogWs(const char *tag)
{
    static BOOL (WINAPI *pGet)(HANDLE, NVX_PMC *, DWORD);
    static LONG init;
    NVX_PMC m;
    if (!InterlockedExchange(&init, 1))
        pGet = (BOOL (WINAPI *)(HANDLE, NVX_PMC *, DWORD))GetProcAddress(GetModuleHandleA("kernel32.dll"), "K32GetProcessMemoryInfo");
    if (!pGet) return;
    ZeroMemory(&m, sizeof(m)); m.cb = sizeof(m);
    if (pGet(GetCurrentProcess(), &m, sizeof(m)))
        NvxUmdLog(tag, m.WorkingSetSize >> 20, m.PrivateUsage >> 20);
}

void NvxLogWsCreate(void) { NvxLogWs("CreateResource wsMB/privMB"); }
/* ---- per-DDI time buckets (us): where a DWM frame goes ---- */
enum { NB_LOCK, NB_UNLOCK, NB_TEXBLT, NB_BUFBLT, NB_FILL, NB_DRAW, NB_CLEAR, NB_FLUSH, NB_QUERY, NB_COUNT };
static volatile LONGLONG g_NvxBk[NB_COUNT];
static volatile LONG g_NvxBn[NB_COUNT];
static LONGLONG g_NvxBkLast;
static void NvxBkAdd(int b, LONGLONG t0)
{
    LONGLONG now = NvxQpcUs();
    g_NvxBk[b] += now - t0; g_NvxBn[b]++;
    if (!g_NvxBkLast) g_NvxBkLast = now;
    if (now - g_NvxBkLast > 2000000 && b == NB_FLUSH) {
        NvxUmdLog("DDI us lock/unlock/texblt/bufblt", ((unsigned long long)g_NvxBk[0] << 32) | (unsigned)g_NvxBk[1],
                  ((unsigned long long)g_NvxBk[2] << 32) | (unsigned)g_NvxBk[3]);
        NvxUmdLog("DDI us fill/draw/clear/flush", ((unsigned long long)g_NvxBk[4] << 32) | (unsigned)g_NvxBk[5],
                  ((unsigned long long)g_NvxBk[6] << 32) | (unsigned)g_NvxBk[7]);
        NvxUmdLog("DDI us query, calls draw/flush", (unsigned long long)g_NvxBk[8],
                  ((unsigned long long)g_NvxBn[NB_DRAW] << 32) | (unsigned)g_NvxBn[NB_FLUSH]);
        ZeroMemory((void *)g_NvxBk, sizeof(g_NvxBk)); ZeroMemory((void *)g_NvxBn, sizeof(g_NvxBn));
        g_NvxBkLast = now;
    }
}
#define NVX_TW1(NAME, B, T) static HRESULT APIENTRY NAME##_T(HANDLE h, T a) { LONGLONG t0 = NvxQpcUs(); HRESULT r = NAME(h, a); NvxBkAdd(B, t0); return r; }
NVX_TW1(NvxUmdLock, NB_LOCK, D3DDDIARG_LOCK *)
NVX_TW1(NvxUmdUnlock, NB_UNLOCK, CONST D3DDDIARG_UNLOCK *)
NVX_TW1(NvxUmdTexBlt, NB_TEXBLT, CONST D3DDDIARG_TEXBLT *)
NVX_TW1(NvxUmdBufBlt, NB_BUFBLT, CONST D3DDDIARG_BUFFERBLT *)
NVX_TW1(NvxUmdColorFill, NB_FILL, CONST D3DDDIARG_COLORFILL *)
NVX_TW1(NvxUmdDrawPrimitive2, NB_DRAW, CONST D3DDDIARG_DRAWPRIMITIVE2 *)
NVX_TW1(NvxUmdDrawIndexedPrimitive, NB_DRAW, CONST D3DDDIARG_DRAWINDEXEDPRIMITIVE *)
NVX_TW1(NvxUmdGetQueryData, NB_QUERY, CONST D3DDDIARG_GETQUERYDATA *)
static HRESULT APIENTRY NvxUmdDrawPrimitive_T(HANDLE h, CONST D3DDDIARG_DRAWPRIMITIVE *a, CONST UINT *f)
{ LONGLONG t0 = NvxQpcUs(); HRESULT r = NvxUmdDrawPrimitive(h, a, f); NvxBkAdd(NB_DRAW, t0); return r; }
static HRESULT APIENTRY NvxUmdDrawIndexedPrimitive2_T(HANDLE h, CONST D3DDDIARG_DRAWINDEXEDPRIMITIVE2 *a, UINT is, CONST VOID *i, CONST UINT *f)
{ LONGLONG t0 = NvxQpcUs(); HRESULT r = NvxUmdDrawIndexedPrimitive2(h, a, is, i, f); NvxBkAdd(NB_DRAW, t0); return r; }
static HRESULT APIENTRY NvxUmdClear_T(HANDLE h, CONST D3DDDIARG_CLEAR *a, UINT n, CONST RECT *r2)
{ LONGLONG t0 = NvxQpcUs(); HRESULT r = NvxUmdClear(h, a, n, r2); NvxBkAdd(NB_CLEAR, t0); return r; }
static HRESULT APIENTRY NvxUmdFlush_T(HANDLE h)
{ LONGLONG t0 = NvxQpcUs(); HRESULT r = NvxUmdFlush(h); NvxBkAdd(NB_FLUSH, t0); return r; }

/* Tell the runtime/kernel which allocation is the primary (scanned-out) surface: D3DKMTSetDisplayMode -> DxgkDdiSetVidPnSourceAddress. */
static HRESULT APIENTRY NvxUmdSetDisplayMode(HANDLE hDevice, CONST D3DDDIARG_SETDISPLAYMODE *a)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    NVX_UMD_RES *r = a ? (NVX_UMD_RES *)a->hResource : NULL;
    D3DDDICB_SETDISPLAYMODE sd;
    HRESULT hr;
    if (!dev || !r)
        return E_INVALIDARG;
    if (!r->nAlloc || !dev->cb || !dev->cb->pfnSetDisplayModeCb) {
        NvxUmdLog("SetDisplayMode without allocation", r->kind, r->flags.Value);
        return S_OK;
    }
    ZeroMemory(&sd, sizeof(sd));
    sd.hPrimaryAllocation = r->hAlloc[a->SubResourceIndex < r->nAlloc ? a->SubResourceIndex : 0];
    hr = dev->cb->pfnSetDisplayModeCb(dev->hRtDevice, &sd);
    NvxUmdLog("SetDisplayMode hr/alloc", (unsigned long long)(unsigned)hr, (unsigned long long)sd.hPrimaryAllocation);
    return hr;
}

static HRESULT APIENTRY NvxUmdDestroyDevice(HANDLE hDevice)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    UINT i;
    NvxUmdLog("DestroyDevice", (unsigned long long)(ULONG_PTR)hDevice, 0);
    if (!dev)
        return S_OK;
    for (i = 0; i < NVX_MAX_STREAMS; i++)
        if (dev->umVb[i])
            IDirect3DVertexBuffer9_Release(dev->umVb[i]);
    if (dev->umIb)
        IDirect3DIndexBuffer9_Release(dev->umIb);
    if (dev->nine)
        IDirect3DDevice9_Release(dev->nine);
    DeleteCriticalSection(&dev->lock);
    HeapFree(GetProcessHeap(), 0, dev);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdStateSet(HANDLE hDevice, D3DDDIARG_STATESET *a)
{
    (void)hDevice;
    if (a)
        NvxUmdLog("StateSet op/type", a->Operation, a->StateBlockType);
    return S_OK;
}

static HRESULT APIENTRY NvxUmdCreateDevice(HANDLE hAdapter, D3DDDIARG_CREATEDEVICE *a)
{
    D3DDDI_DEVICEFUNCS funcs;
    D3DDDI_DEVICEFUNCS *f;
    NVX_UMD_DEVICE *dev;
    NvxUmdLog("CreateDevice", (unsigned long long)(ULONG_PTR)hAdapter, a ? a->Interface : 0);
    if (!a || !a->pDeviceFuncs)
        return E_INVALIDARG;
    dev = (NVX_UMD_DEVICE *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*dev));
    if (!dev)
        return E_OUTOFMEMORY;
    InitializeCriticalSection(&dev->lock);
    dev->adapter = (NVX_UMD_ADAPTER *)hAdapter;
    dev->hRtDevice = a->hDevice;
    if (a->pCallbacks) {
        dev->cbCopy = *a->pCallbacks;
        dev->cb = &dev->cbCopy;
    } else
        dev->cb = NULL;
    {
        const ULONG_PTR *t = (const ULONG_PTR *)dev->cb;
        int k;
        NvxUmdLog("CreateDevice cb table", (unsigned long long)(ULONG_PTR)t, a->Interface);
        for (k = 0; k < 12 && t; k++)
            NvxUmdLog("  cb[]", (unsigned long long)k, (unsigned long long)t[k]);
    }
    dev->vp.MaxZ = 1.0f;
    NvxWsDelta("CreateDevice pre-nine", 0);
    dev->nine = (IDirect3DDevice9 *)nvx_nine_create_device(64, 64, 0);
    NvxWsDelta("CreateDevice post-nine", 0);
    NvxUmdLog("CreateDevice nine", (unsigned long long)(ULONG_PTR)dev->nine, 0);
    if (!dev->nine) {
        const char *e = nvx_nine_last_error();
        NvxUmdLog(e && *e ? e : "nine device creation failed", 0, 0);
        DeleteCriticalSection(&dev->lock);
        HeapFree(GetProcessHeap(), 0, dev);
        return E_FAIL;
    }
    /* The header's table is the Windows 7 one; Vista's ends before the DXVA-HD
     * entries. Fill a full-size copy and hand back only what the runtime has
     * room for (writing the rest corrupts it and device creation fails). */
    f = &funcs;
    ZeroMemory(f, sizeof(*f));
    if (dev->cb && dev->cb->pfnCreateContextCb) {
        D3DDDICB_CREATECONTEXT cc;
        HRESULT hr;
        ZeroMemory(&cc, sizeof(cc));
        hr = dev->cb->pfnCreateContextCb(dev->hRtDevice, &cc);
        NvxUmdLog("CreateContext hr", (unsigned long long)(unsigned)hr, (unsigned long long)(ULONG_PTR)cc.hContext);
        if (SUCCEEDED(hr)) {
            dev->hContext = cc.hContext;
            dev->cmdBuf = cc.pCommandBuffer;
            a->pCommandBuffer = cc.pCommandBuffer;
            a->CommandBufferSize = cc.CommandBufferSize;
            a->pAllocationList = cc.pAllocationList;
            a->AllocationListSize = cc.AllocationListSize;
            a->pPatchLocationList = cc.pPatchLocationList;
            a->PatchLocationListSize = cc.PatchLocationListSize;
        }
    }

    f->pfnSetRenderState = NvxUmdSetRenderState;
    f->pfnUpdateWInfo = (void *)NvxUmd_pfnUpdateWInfo;
    f->pfnValidateDevice = NvxUmdValidateDevice;
    f->pfnSetTextureStageState = NvxUmdSetTextureStageState;
    f->pfnSetTexture = NvxUmdSetTexture;
    f->pfnSetPixelShader = NvxUmdSetPixelShader;
    f->pfnSetPixelShaderConst = NvxUmdSetPsConstF;
    f->pfnSetStreamSourceUm = NvxUmdSetStreamSourceUm;
    f->pfnSetIndices = NvxUmdSetIndices;
    f->pfnSetIndicesUm = NvxUmdSetIndicesUm;
    f->pfnDrawPrimitive = NvxUmdDrawPrimitive_T;
    f->pfnDrawIndexedPrimitive = NvxUmdDrawIndexedPrimitive_T;
    f->pfnDrawRectPatch = NvxUmdDrawRectPatch;
    f->pfnDrawTriPatch = NvxUmdDrawTriPatch;
    f->pfnDrawPrimitive2 = NvxUmdDrawPrimitive2_T;
    f->pfnDrawIndexedPrimitive2 = NvxUmdDrawIndexedPrimitive2_T;
    f->pfnVolBlt = (void *)NvxUmd_pfnVolBlt;
    f->pfnBufBlt = NvxUmdBufBlt_T;
    f->pfnTexBlt = NvxUmdTexBlt_T;
    f->pfnStateSet = NvxUmdStateSet;
    f->pfnSetPriority = (void *)NvxUmd_pfnSetPriority;
    f->pfnClear = NvxUmdClear_T;
    f->pfnUpdatePalette = NvxUmdUpdatePalette;
    f->pfnSetPalette = (void *)NvxUmd_pfnSetPalette;
    f->pfnSetVertexShaderConst = NvxUmdSetVsConstF;
    f->pfnMultiplyTransform = NvxUmdMultiplyTransform;
    f->pfnSetTransform = NvxUmdSetTransform;
    f->pfnSetViewport = NvxUmdSetViewport;
    f->pfnSetZRange = NvxUmdSetZRange;
    f->pfnSetMaterial = NvxUmdSetMaterial;
    f->pfnSetLight = NvxUmdSetLight;
    f->pfnCreateLight = NvxUmdCreateLight;
    f->pfnDestroyLight = NvxUmdDestroyLight;
    f->pfnSetClipPlane = NvxUmdSetClipPlane;
    f->pfnGetInfo = NvxUmdGetInfo;
    f->pfnLock = NvxUmdLock_T;
    f->pfnUnlock = NvxUmdUnlock_T;
    f->pfnCreateResource = NvxUmdCreateResource;
    f->pfnDestroyResource = NvxUmdDestroyResource;
    f->pfnSetDisplayMode = (void *)NvxUmd_pfnSetDisplayMode;
    f->pfnPresent = NvxUmdPresent;
    f->pfnSetDisplayMode = NvxUmdSetDisplayMode;
    f->pfnFlush = NvxUmdFlush_T;
    f->pfnCreateVertexShaderFunc = NvxUmdCreateVertexShaderFunc;
    f->pfnDeleteVertexShaderFunc = NvxUmdDeleteVertexShaderFunc;
    f->pfnSetVertexShaderFunc = NvxUmdSetVertexShaderFunc;
    f->pfnCreateVertexShaderDecl = NvxUmdCreateVertexShaderDecl;
    f->pfnDeleteVertexShaderDecl = NvxUmdDeleteVertexShaderDecl;
    f->pfnSetVertexShaderDecl = NvxUmdSetVertexShaderDecl;
    f->pfnSetVertexShaderConstI = NvxUmdSetVsConstI;
    f->pfnSetVertexShaderConstB = NvxUmdSetVsConstB;
    f->pfnSetScissorRect = NvxUmdSetScissorRect;
    f->pfnSetStreamSource = NvxUmdSetStreamSource;
    f->pfnSetStreamSourceFreq = NvxUmdSetStreamSourceFreq;
    f->pfnSetConvolutionKernelMono = (void *)NvxUmd_pfnSetConvolutionKernelMono;
    f->pfnComposeRects = (void *)NvxUmd_pfnComposeRects;
    f->pfnBlt = NvxUmdBlt;
    f->pfnColorFill = NvxUmdColorFill_T;
    f->pfnDepthFill = (void *)NvxUmd_pfnDepthFill;
    f->pfnCreateQuery = NvxUmdCreateQuery;
    f->pfnDestroyQuery = NvxUmdDestroyQuery;
    f->pfnIssueQuery = NvxUmdIssueQuery;
    f->pfnGetQueryData = NvxUmdGetQueryData_T;
    f->pfnSetRenderTarget = NvxUmdSetRenderTarget;
    f->pfnSetDepthStencil = NvxUmdSetDepthStencil;
    f->pfnGenerateMipSubLevels = NvxUmdGenerateMipSubLevels;
    f->pfnSetPixelShaderConstI = NvxUmdSetPsConstI;
    f->pfnSetPixelShaderConstB = NvxUmdSetPsConstB;
    f->pfnCreatePixelShader = NvxUmdCreatePixelShader;
    f->pfnDeletePixelShader = NvxUmdDeletePixelShader;
    f->pfnCreateDecodeDevice = (void *)NvxUmd_Unsupported;
    f->pfnDestroyDecodeDevice = (void *)NvxUmd_Unsupported;
    f->pfnSetDecodeRenderTarget = (void *)NvxUmd_Unsupported;
    f->pfnDecodeBeginFrame = (void *)NvxUmd_Unsupported;
    f->pfnDecodeEndFrame = (void *)NvxUmd_Unsupported;
    f->pfnDecodeExecute = (void *)NvxUmd_Unsupported;
    f->pfnDecodeExtensionExecute = (void *)NvxUmd_Unsupported;
    f->pfnCreateVideoProcessDevice = (void *)NvxUmd_Unsupported;
    f->pfnDestroyVideoProcessDevice = (void *)NvxUmd_Unsupported;
    f->pfnVideoProcessBeginFrame = (void *)NvxUmd_Unsupported;
    f->pfnVideoProcessEndFrame = (void *)NvxUmd_Unsupported;
    f->pfnSetVideoProcessRenderTarget = (void *)NvxUmd_Unsupported;
    f->pfnVideoProcessBlt = (void *)NvxUmd_Unsupported;
    f->pfnCreateExtensionDevice = (void *)NvxUmd_Unsupported;
    f->pfnDestroyExtensionDevice = (void *)NvxUmd_Unsupported;
    f->pfnExtensionExecute = (void *)NvxUmd_Unsupported;
    f->pfnCreateOverlay = (void *)NvxUmd_Unsupported;
    f->pfnUpdateOverlay = (void *)NvxUmd_Unsupported;
    f->pfnFlipOverlay = (void *)NvxUmd_Unsupported;
    f->pfnGetOverlayColorControls = (void *)NvxUmd_Unsupported;
    f->pfnSetOverlayColorControls = (void *)NvxUmd_Unsupported;
    f->pfnDestroyOverlay = (void *)NvxUmd_Unsupported;
    f->pfnQueryResourceResidency = NvxUmdQueryResourceResidency;
    f->pfnOpenResource = NvxUmdOpenResource;
    f->pfnGetCaptureAllocationHandle = (void *)NvxUmd_pfnGetCaptureAllocationHandle;
    f->pfnCaptureToSysMem = (void *)NvxUmd_pfnCaptureToSysMem;
    f->pfnLockAsync = (void *)NvxUmd_pfnLockAsync;
    f->pfnUnlockAsync = (void *)NvxUmd_pfnUnlockAsync;
    f->pfnRename = (void *)NvxUmd_pfnRename;
    f->pfnCreateVideoProcessor = (void *)NvxUmd_Unsupported;
    f->pfnSetVideoProcessBltState = (void *)NvxUmd_Unsupported;
    f->pfnGetVideoProcessBltStatePrivate = (void *)NvxUmd_Unsupported;
    f->pfnSetVideoProcessStreamState = (void *)NvxUmd_Unsupported;
    f->pfnGetVideoProcessStreamStatePrivate = (void *)NvxUmd_Unsupported;
    f->pfnVideoProcessBltHD = (void *)NvxUmd_Unsupported;
    f->pfnDestroyVideoProcessor = (void *)NvxUmd_Unsupported;
    f->pfnCreateAuthenticatedChannel = (void *)NvxUmd_Unsupported;
    f->pfnAuthenticatedChannelKeyExchange = (void *)NvxUmd_Unsupported;
    f->pfnQueryAuthenticatedChannel = (void *)NvxUmd_Unsupported;
    f->pfnConfigureAuthenticatedChannel = (void *)NvxUmd_Unsupported;
    f->pfnDestroyAuthenticatedChannel = (void *)NvxUmd_Unsupported;
    f->pfnCreateCryptoSession = (void *)NvxUmd_Unsupported;
    f->pfnCryptoSessionKeyExchange = (void *)NvxUmd_Unsupported;
    f->pfnDestroyCryptoSession = (void *)NvxUmd_Unsupported;
    f->pfnEncryptionBlt = (void *)NvxUmd_Unsupported;
    f->pfnGetPitch = (void *)NvxUmd_pfnGetPitch;
    f->pfnStartSessionKeyRefresh = (void *)NvxUmd_Unsupported;
    f->pfnFinishSessionKeyRefresh = (void *)NvxUmd_Unsupported;
    f->pfnGetEncryptionBltKey = (void *)NvxUmd_Unsupported;
    f->pfnDecryptionBlt = (void *)NvxUmd_Unsupported;
    f->pfnResolveSharedResource = (void *)NvxUmd_pfnResolveSharedResource;
    f->pfnDestroyDevice = NvxUmdDestroyDevice;
    a->hDevice = (HANDLE)dev;
    memcpy(a->pDeviceFuncs, &funcs,
            dev->adapter->version >= D3D_UMD_INTERFACE_VERSION_WIN7
                ? sizeof(funcs)
                : offsetof(D3DDDI_DEVICEFUNCS, pfnCreateVideoProcessor));
     return S_OK;
}

static HRESULT APIENTRY NvxUmdCloseAdapter(HANDLE hAdapter)
{
    NvxUmdLog("CloseAdapter", (unsigned long long)(ULONG_PTR)hAdapter, 0);
    if (hAdapter)
        HeapFree(GetProcessHeap(), 0, hAdapter);
    return S_OK;
}

/* ---- caps ---------------------------------------------------------------------------------
 * Values describe a Shader Model 3.0 / D3D9-class device (what Gallium Nine / wined3d expose).
 * The set is conservative: it is what the Win7 DWM (Aero) path checks, nothing more. */
typedef struct { D3DDDIFORMAT f; UINT ops; } NVX_FMT;
/* Runtime rules (Win7 d3d9.dll, CEnum format validation): FORMATOP_3DACCELERATION only on
 * DISPLAYMODE formats and never on a format with alpha; otherwise the whole HAL is disabled. */
#define FO_TEX     (FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_VERTEXTEXTURE | FORMATOP_SRGBREAD | FORMATOP_AUTOGENMIPMAP)
#define FO_RT      (FORMATOP_OFFSCREEN_RENDERTARGET | FORMATOP_SAME_FORMAT_RENDERTARGET | FORMATOP_SRGBWRITE)
#define FO_DISPLAY (FORMATOP_DISPLAYMODE | FORMATOP_3DACCELERATION)
static const NVX_FMT g_Fmts[] = {
    { D3DDDIFMT_X8R8G8B8,    FO_TEX | FO_RT | FO_DISPLAY | FORMATOP_OFFSCREENPLAIN | FORMATOP_CONVERT_TO_ARGB },
    { D3DDDIFMT_A8R8G8B8,    FO_TEX | FO_RT | FORMATOP_SAME_FORMAT_UP_TO_ALPHA_RENDERTARGET | FORMATOP_OFFSCREENPLAIN | FORMATOP_CONVERT_TO_ARGB },
    { D3DDDIFMT_A8B8G8R8,    FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_X8B8G8R8,    FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A2R10G10B10, FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A2B10G10R10, FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_R5G6B5,      FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_X1R5G5B5,    FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A1R5G5B5,    FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A4R4G4B4,    FO_TEX | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A8,          FO_TEX | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_L8,          FO_TEX | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A8L8,        FO_TEX | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_L16,         FO_TEX | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_V8U8,        FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_BUMPMAP | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_Q8W8V8U8,    FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_BUMPMAP | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_V16U16,      FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_BUMPMAP | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_G16R16,      FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A16B16G16R16, FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A16B16G16R16F, FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_A32B32G32R32F, FORMATOP_TEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_OFFSCREEN_RENDERTARGET | FORMATOP_SAME_FORMAT_RENDERTARGET | FORMATOP_AUTOGENMIPMAP | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_R16F,        FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_R32F,        FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_G16R16F,     FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_G32R32F,     FO_TEX | FO_RT | FORMATOP_OFFSCREENPLAIN },
    { D3DDDIFMT_DXT1,        FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_SRGBREAD },
    { D3DDDIFMT_DXT2,        FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_SRGBREAD },
    { D3DDDIFMT_DXT3,        FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_SRGBREAD },
    { D3DDDIFMT_DXT4,        FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_SRGBREAD },
    { D3DDDIFMT_DXT5,        FORMATOP_TEXTURE | FORMATOP_VOLUMETEXTURE | FORMATOP_CUBETEXTURE | FORMATOP_SRGBREAD },
    { D3DDDIFMT_D16,         FORMATOP_TEXTURE | FORMATOP_ZSTENCIL | FORMATOP_ZSTENCIL_WITH_ARBITRARY_COLOR_DEPTH },
    { D3DDDIFMT_D24X8,       FORMATOP_TEXTURE | FORMATOP_ZSTENCIL | FORMATOP_ZSTENCIL_WITH_ARBITRARY_COLOR_DEPTH },
    { D3DDDIFMT_D24S8,       FORMATOP_TEXTURE | FORMATOP_ZSTENCIL | FORMATOP_ZSTENCIL_WITH_ARBITRARY_COLOR_DEPTH },
    { D3DDDIFMT_D32,         FORMATOP_TEXTURE | FORMATOP_ZSTENCIL | FORMATOP_ZSTENCIL_WITH_ARBITRARY_COLOR_DEPTH },
    { D3DDDIFMT_D16_LOCKABLE, FORMATOP_ZSTENCIL | FORMATOP_ZSTENCIL_WITH_ARBITRARY_COLOR_DEPTH },
    { D3DDDIFMT_D32F_LOCKABLE, FORMATOP_TEXTURE | FORMATOP_ZSTENCIL | FORMATOP_ZSTENCIL_WITH_ARBITRARY_COLOR_DEPTH },
};
#define NVX_NFMT ((UINT)(sizeof(g_Fmts) / sizeof(g_Fmts[0])))

static void NvxFillD3D9Caps(D3DCAPS9 *c)
{
    ZeroMemory(c, sizeof(*c));
    c->DeviceType = D3DDEVTYPE_HAL;
    c->AdapterOrdinal = 0;
    /* DDI-only bit 0x40 (DirectDraw's "can blit"): d3d9 passes the driver's Caps through, and without it Vista's d3d9 treats the
     * adapter as having no hardware blits, never creates the fullscreen primary and dereferences NULL in SetDisplayMode. */
    c->Caps = D3DCAPS_READ_SCANLINE | 0x00000040;
    c->Caps2 = D3DCAPS2_CANAUTOGENMIPMAP | D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_FULLSCREENGAMMA | D3DCAPS2_CANMANAGERESOURCE |
               0x80000000L /* D3DCAPS2_CANSHARERESOURCE: D3D9Ex shared surfaces, needed by DWM */;
    c->Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD | D3DCAPS3_COPY_TO_VIDMEM | D3DCAPS3_COPY_TO_SYSTEMMEM | D3DCAPS3_LINEAR_TO_SRGB_PRESENTATION;
    c->PresentationIntervals = D3DPRESENT_INTERVAL_ONE | D3DPRESENT_INTERVAL_TWO | D3DPRESENT_INTERVAL_THREE | D3DPRESENT_INTERVAL_FOUR | D3DPRESENT_INTERVAL_IMMEDIATE;
    c->CursorCaps = D3DCURSORCAPS_COLOR;
    c->DevCaps = D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY | D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                 D3DDEVCAPS_TLVERTEXVIDEOMEMORY | D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY |
                 D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_CANRENDERAFTERFLIP | D3DDEVCAPS_DRAWPRIMITIVES2 |
                 D3DDEVCAPS_DRAWPRIMITIVES2EX | D3DDEVCAPS_HWTRANSFORMANDLIGHT | D3DDEVCAPS_PUREDEVICE |
                 D3DDEVCAPS_HWRASTERIZATION;
    c->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW |
                 D3DPMISCCAPS_COLORWRITEENABLE | D3DPMISCCAPS_CLIPPLANESCALEDPOINTS | D3DPMISCCAPS_CLIPTLVERTS |
                 D3DPMISCCAPS_TSSARGTEMP | D3DPMISCCAPS_BLENDOP | D3DPMISCCAPS_INDEPENDENTWRITEMASKS |
                 D3DPMISCCAPS_PERSTAGECONSTANT | D3DPMISCCAPS_FOGANDSPECULARALPHA | D3DPMISCCAPS_SEPARATEALPHABLEND |
                 D3DPMISCCAPS_MRTINDEPENDENTBITDEPTHS | D3DPMISCCAPS_MRTPOSTPIXELSHADERBLENDING | D3DPMISCCAPS_FOGVERTEXCLAMPED;
    c->RasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX | D3DPRASTERCAPS_FOGTABLE |
                 D3DPRASTERCAPS_MIPMAPLODBIAS | D3DPRASTERCAPS_ZBUFFERLESSHSR | D3DPRASTERCAPS_FOGRANGE |
                 D3DPRASTERCAPS_ANISOTROPY | D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG | D3DPRASTERCAPS_COLORPERSPECTIVE |
                 D3DPRASTERCAPS_SCISSORTEST | D3DPRASTERCAPS_SLOPESCALEDEPTHBIAS | D3DPRASTERCAPS_DEPTHBIAS |
                 D3DPRASTERCAPS_MULTISAMPLE_TOGGLE;
    c->ZCmpCaps = c->AlphaCmpCaps = D3DPCMPCAPS_NEVER | D3DPCMPCAPS_LESS | D3DPCMPCAPS_EQUAL | D3DPCMPCAPS_LESSEQUAL |
                 D3DPCMPCAPS_GREATER | D3DPCMPCAPS_NOTEQUAL | D3DPCMPCAPS_GREATEREQUAL | D3DPCMPCAPS_ALWAYS;
    c->SrcBlendCaps = c->DestBlendCaps = D3DPBLENDCAPS_ZERO | D3DPBLENDCAPS_ONE | D3DPBLENDCAPS_SRCCOLOR | D3DPBLENDCAPS_INVSRCCOLOR |
                 D3DPBLENDCAPS_SRCALPHA | D3DPBLENDCAPS_INVSRCALPHA | D3DPBLENDCAPS_DESTALPHA | D3DPBLENDCAPS_INVDESTALPHA |
                 D3DPBLENDCAPS_DESTCOLOR | D3DPBLENDCAPS_INVDESTCOLOR | D3DPBLENDCAPS_SRCALPHASAT |
                 D3DPBLENDCAPS_BOTHSRCALPHA | D3DPBLENDCAPS_BOTHINVSRCALPHA | D3DPBLENDCAPS_BLENDFACTOR;
    c->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
    c->TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA | D3DPTEXTURECAPS_PROJECTED | D3DPTEXTURECAPS_CUBEMAP |
                 D3DPTEXTURECAPS_VOLUMEMAP | D3DPTEXTURECAPS_MIPMAP | D3DPTEXTURECAPS_MIPVOLUMEMAP | D3DPTEXTURECAPS_MIPCUBEMAP |
                 D3DPTEXTURECAPS_TEXREPEATNOTSCALEDBYSIZE; /* no POW2 => full non-power-of-2 support */
    c->TextureFilterCaps = c->CubeTextureFilterCaps = c->VolumeTextureFilterCaps =
                 D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC |
                 D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
                 D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
    c->VertexTextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFLINEAR;
    c->TextureAddressCaps = c->VolumeTextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR | D3DPTADDRESSCAPS_CLAMP |
                 D3DPTADDRESSCAPS_BORDER | D3DPTADDRESSCAPS_INDEPENDENTUV | D3DPTADDRESSCAPS_MIRRORONCE;
    c->LineCaps = D3DLINECAPS_TEXTURE | D3DLINECAPS_ZTEST | D3DLINECAPS_BLEND | D3DLINECAPS_ALPHACMP | D3DLINECAPS_FOG;
    c->MaxTextureWidth = c->MaxTextureHeight = 16384;
    c->MaxVolumeExtent = 2048;
    c->MaxTextureRepeat = 8192;
    c->MaxTextureAspectRatio = 16384;
    c->MaxAnisotropy = 16;
    c->MaxVertexW = 1e10f;
    c->GuardBandLeft = c->GuardBandTop = -1e8f;
    c->GuardBandRight = c->GuardBandBottom = 1e8f;
    c->ExtentsAdjust = 0.0f;
    c->StencilCaps = D3DSTENCILCAPS_KEEP | D3DSTENCILCAPS_ZERO | D3DSTENCILCAPS_REPLACE | D3DSTENCILCAPS_INCRSAT |
                 D3DSTENCILCAPS_DECRSAT | D3DSTENCILCAPS_INVERT | D3DSTENCILCAPS_INCR | D3DSTENCILCAPS_DECR | D3DSTENCILCAPS_TWOSIDED;
    c->FVFCaps = D3DFVFCAPS_PSIZE | 8;
    c->TextureOpCaps = 0x03ffffff & ~0; /* every D3DTEXOPCAPS_* bit */
    c->MaxTextureBlendStages = 8;
    c->MaxSimultaneousTextures = 8;
    c->VertexProcessingCaps = D3DVTXPCAPS_TEXGEN | D3DVTXPCAPS_MATERIALSOURCE7 | D3DVTXPCAPS_DIRECTIONALLIGHTS |
                 D3DVTXPCAPS_POSITIONALLIGHTS | D3DVTXPCAPS_LOCALVIEWER | D3DVTXPCAPS_TWEENING | D3DVTXPCAPS_TEXGEN_SPHEREMAP;
    c->MaxActiveLights = 8;
    c->MaxUserClipPlanes = 8;
    c->MaxVertexBlendMatrices = 4;
    c->MaxVertexBlendMatrixIndex = 255;
    c->MaxPointSize = 256.0f;
    c->MaxPrimitiveCount = 0x555555;
    c->MaxVertexIndex = 0xFFFFFF;
    c->MaxStreams = 16;
    c->MaxStreamStride = 508;
    c->VertexShaderVersion = D3DVS_VERSION(3, 0);
    c->MaxVertexShaderConst = 256;
    c->PixelShaderVersion = D3DPS_VERSION(3, 0);
    c->PixelShader1xMaxValue = 65504.0f;
    /* Bits the Win7 runtime / DWM require for FL9.3 + windowed rendering (as in other WDDM D3D9 drivers). */
    c->Caps2 |= 0x00080000L /* D3DCAPS2_CANRENDERWINDOWED */;
    /* Bits Gallium Nine itself reports for this device that the table above left out (see check-umd diff). */
    c->DevCaps |= 0x00001000L /* TEXTURENONLOCALVIDMEM */ | 0x00020000L /* CANBLTSYSTONONLOCAL */;
    c->SrcBlendCaps |= 0x4000L | 0x8000L; /* SRCCOLOR2 / INVSRCCOLOR2 (dual-source) */
    c->DestBlendCaps |= 0x4000L | 0x8000L;
    c->LineCaps |= 0x20L /* ANTIALIAS */;
    c->MaxTextureRepeat = 0x8000;
    c->GuardBandLeft = c->GuardBandTop = -1.0e9f;
    c->GuardBandRight = c->GuardBandBottom = 1.0e9f;
    c->MaxVertexBlendMatrixIndex = 8;
    c->MaxStreamStride = 0x800;
    c->VertexTextureFilterCaps = 0x07020700;
    c->MaxVShaderInstructionsExecuted = c->MaxPShaderInstructionsExecuted = 0x00100000;
    c->DevCaps |= 0x00000010L /* D3DDEVCAPS_FLOATTLVERTEX: obsolete but must be set */;
    c->PrimitiveMiscCaps |= 0x00002000L /* FOGINFVF */ | D3DPMISCCAPS_INDEPENDENTWRITEMASKS;
    c->RasterCaps |= 0x00000020L /* SUBPIXEL */ | 0x00000200L /* STIPPLE */ | 0x00004000L /* ZBIAS */;
    c->TextureCaps |= 0x00000008L /* TRANSPARENCY */ | 0x00000080L /* TEXREPEATNOTSCALEDBYSIZE */;
    c->TextureAddressCaps |= 0x00000020L /* MIRRORONCE */;
    c->VolumeTextureAddressCaps |= 0x00000020L /* MIRRORONCE */;
    c->VertexTextureFilterCaps |= D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MAGFPOINT;
    c->PS20Caps.Caps |= 0x00000010L /* D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT */;
    c->DevCaps2 = D3DDEVCAPS2_STREAMOFFSET | D3DDEVCAPS2_VERTEXELEMENTSCANSHARESTREAMOFFSET |
                 D3DDEVCAPS2_CAN_STRETCHRECT_FROM_TEXTURES;
    c->MasterAdapterOrdinal = 0;
    c->AdapterOrdinalInGroup = 0;
    c->NumberOfAdaptersInGroup = 1;
    c->DeclTypes = D3DDTCAPS_UBYTE4 | D3DDTCAPS_UBYTE4N | D3DDTCAPS_SHORT2N | D3DDTCAPS_SHORT4N | D3DDTCAPS_USHORT2N |
                 D3DDTCAPS_USHORT4N | D3DDTCAPS_UDEC3 | D3DDTCAPS_DEC3N | D3DDTCAPS_FLOAT16_2 | D3DDTCAPS_FLOAT16_4;
    c->NumSimultaneousRTs = 4;
    c->StretchRectFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFLINEAR;
    c->VS20Caps.Caps = D3DVS20CAPS_PREDICATION;
    c->VS20Caps.DynamicFlowControlDepth = 24;
    c->VS20Caps.NumTemps = 32;
    c->VS20Caps.StaticFlowControlDepth = 4;
    c->PS20Caps.Caps = D3DPS20CAPS_ARBITRARYSWIZZLE | D3DPS20CAPS_GRADIENTINSTRUCTIONS | D3DPS20CAPS_PREDICATION |
                 D3DPS20CAPS_NODEPENDENTREADLIMIT | D3DPS20CAPS_NOTEXINSTRUCTIONLIMIT;
    c->PS20Caps.DynamicFlowControlDepth = 24;
    c->PS20Caps.NumTemps = 32;
    c->PS20Caps.StaticFlowControlDepth = 4;
    c->PS20Caps.NumInstructionSlots = 512;
    c->VertexTextureFilterCaps |= 0;
    c->MaxVShaderInstructionsExecuted = 0x00100000;
    c->MaxPShaderInstructionsExecuted = 0x00100000;
    c->MaxVertexShader30InstructionSlots = 32768;
    c->MaxPixelShader30InstructionSlots = 32768;
}


/* Bring-up experiment hook: NVXFMT=<n> reshapes the format table (probe-only, default 0). */
static UINT NvxBuildFmts(FORMATOP *o, UINT max)
{
    char ev[16];
    int var = 0;
    UINT n = 0, i;
    DWORD evn = GetEnvironmentVariableA("NVXFMT", ev, sizeof(ev));
    if (evn && evn < sizeof(ev)) var = atoi(ev);
    for (i = 0; i < NVX_NFMT && n < max; i++) {
        FORMATOP f;
        ZeroMemory(&f, sizeof(f));
        f.Format = g_Fmts[i].f;
        f.Operations = g_Fmts[i].ops;
        if (var == 12 && g_Fmts[i].f != D3DDDIFMT_X8R8G8B8) continue;
        if (var == 16 && g_Fmts[i].f == D3DDDIFMT_X8R8G8B8) f.Operations = FO_DISPLAY;
        if (var == 15 && g_Fmts[i].f == D3DDDIFMT_R5G6B5) f.Operations |= FO_DISPLAY;
        if (var == 1 && g_Fmts[i].f == D3DDDIFMT_X8R8G8B8) f.Operations |= 0x20;
        if (var == 6 && g_Fmts[i].f == D3DDDIFMT_A2R10G10B10) f.Operations |= FO_DISPLAY;
        if (var == 17) f.Operations &= ~(FORMATOP_AUTOGENMIPMAP | FORMATOP_SRGBREAD | FORMATOP_SRGBWRITE | FORMATOP_CONVERT_TO_ARGB);
        o[n++] = f;
    }
    if (var == 14) { FORMATOP t = o[0]; for (i = 1; i < n; i++) o[i - 1] = o[i]; o[n - 1] = t; }
    return n;
}

/* Debug/test hook: Gallium Nine's own D3DCAPS9 for the same device, to diff against our hand-written caps. */
__declspec(dllexport) int NvxDebugNineCaps(void *caps9) { return nvx_nine_get_caps(caps9); }

static HRESULT APIENTRY NvxUmdGetCaps(HANDLE hAdapter, CONST D3DDDIARG_GETCAPS *g)
{
    (void)hAdapter;
    if (!g)
        return E_INVALIDARG;
    NvxUmdLog("GetCaps", (unsigned long long)g->Type, g->DataSize);
    if (g->pData && g->DataSize)
        ZeroMemory(g->pData, g->DataSize);
    switch (g->Type) {
    case D3DDDICAPS_GETD3D9CAPS:
        if (g->DataSize < sizeof(D3DCAPS9))
            return E_INVALIDARG;
        NvxFillD3D9Caps((D3DCAPS9 *)g->pData);
        return S_OK;
    case D3DDDICAPS_GETFORMATCOUNT:
        if (g->DataSize < sizeof(UINT))
            return E_INVALIDARG;
        { FORMATOP tmp[NVX_NFMT]; *(UINT *)g->pData = NvxBuildFmts(tmp, NVX_NFMT); }
        return S_OK;
    case D3DDDICAPS_GETFORMATDATA: {
        FORMATOP tmp[NVX_NFMT];
        UINT want = g->DataSize / (UINT)sizeof(FORMATOP), have = NvxBuildFmts(tmp, NVX_NFMT);
        if (want > have)
            want = have;
        CopyMemory(g->pData, tmp, want * sizeof(FORMATOP));
        return S_OK;
    }
    case D3DDDICAPS_GETMULTISAMPLEQUALITYLEVELS: {
        DDIMULTISAMPLEQUALITYLEVELSDATA *m = (DDIMULTISAMPLEQUALITYLEVELSDATA *)g->pData;
        if (g->DataSize < sizeof(*m))
            return E_INVALIDARG;
        m->QualityLevels = (m->MsType == D3DDDIMULTISAMPLE_NONE) ? 1 : 0;
        return S_OK;
    }
    case D3DDDICAPS_GETD3DQUERYCOUNT:
        if (g->DataSize >= sizeof(UINT))
            *(UINT *)g->pData = 1;
        return S_OK;
    case D3DDDICAPS_GETD3DQUERYDATA:
        if (g->DataSize >= sizeof(D3DDDIQUERYTYPE))
            *(D3DDDIQUERYTYPE *)g->pData = D3DDDIQUERYTYPE_EVENT;
        return S_OK;
    case D3DDDICAPS_GETD3D3CAPS:
    case D3DDDICAPS_GETD3D5CAPS:
    case D3DDDICAPS_GETD3D6CAPS:
    case D3DDDICAPS_GETD3D7CAPS:
    case D3DDDICAPS_GETD3D8CAPS:
        /* Legacy DirectDraw/D3D3-8 capability blocks (D3DHAL_GLOBALDRIVERDATA, D3DHAL_D3DEXTENDEDCAPS, ...) all start with dwSize.
         * A zeroed block with dwSize 0 sent 32-bit ddraw.dll (dxdiag) into a NULL write; fill it as an empty, correctly sized block
         * (no fixed-function D3D<=7 hardware caps are advertised; D3D9 goes through GETD3D9CAPS). */
        if (g->pData && g->DataSize >= sizeof(UINT))
            *(UINT *)g->pData = g->DataSize;
        return S_OK;
    default:
        return S_OK; /* zero-filled */
    }
}

__declspec(dllexport) HRESULT APIENTRY OpenAdapter(D3DDDIARG_OPENADAPTER *o)
{
    NVX_UMD_ADAPTER *ad;
    static D3DDDI_ADAPTERFUNCS funcs;
    if (!o)
        return E_INVALIDARG;
    NvxUmdLog("OpenAdapter", o->Interface, o->Version);
    NvxWsDelta("OpenAdapter", 0);
    {
        char path[MAX_PATH];
        DWORD len = GetModuleFileNameA(NULL, path, sizeof(path));
        if (len && len < sizeof(path)) {
            const char *b = path + len;
            while (b > path && b[-1] != '\\') b--;
            NvxUmdLog(b, GetCurrentProcessId(), 0);
        }
    }
    ad = (NVX_UMD_ADAPTER *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*ad));
    if (!ad)
        return E_OUTOFMEMORY;
    ad->hRtAdapter = o->hAdapter;
    ad->cb = o->pAdapterCallbacks;
    ad->interfaceVersion = o->Interface;
    ad->version = o->Version;
    funcs.pfnGetCaps = NvxUmdGetCaps;
    funcs.pfnCreateDevice = NvxUmdCreateDevice;
    funcs.pfnCloseAdapter = NvxUmdCloseAdapter;
    *o->pAdapterFuncs = funcs;
    o->hAdapter = (HANDLE)ad;
    /* The KMD is WDDM 1.0 (DXGK_INTERFACE_VERSION_VISTA): claim the matching UMD interface (as VBox does for a non-Win7 miniport). */
    o->DriverVersion = D3D_UMD_INTERFACE_VERSION_VISTA;
    return S_OK;
}
