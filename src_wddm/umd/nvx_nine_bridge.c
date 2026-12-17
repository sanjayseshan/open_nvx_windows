/*
 * Gallium Nine back end for the WDDM D3D9 UMD (x64).
 *
 * Creates a softpipe pipe_screen over a small malloc-backed sw_winsys, a
 * d3dadapter9 context and a NineAdapter9, then a NineDevice9 whose implicit
 * swap chain goes to a no-op ID3DPresent. The UMD drives that device through
 * the ordinary IDirect3DDevice9 COM interface and copies finished frames into
 * its own kernel allocations itself, so nothing here touches a window.
 *
 * This file is compiled with the Mesa include paths; the UMD side only sees
 * nvx_nine_bridge.h (opaque pointers).
 */
#include <windows.h>
#include <stdlib.h>
#include <string.h>

#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "frontend/sw_winsys.h"
#include "frontend/winsys_handle.h"
#include "util/format/u_format.h"
#include "util/u_math.h"
#include "softpipe/sp_public.h"

#include "adapter9.h"
#include "d3dadapter/present.h"

#include "nvx_nine_bridge.h"

/* ---------------------------------------------------------------- winsys */

struct nvx_dt {
    void *data;
    unsigned stride;
    unsigned size;
    int mapped;
};

static bool nvx_ws_fmt_ok(struct sw_winsys *ws, unsigned usage, enum pipe_format f)
{
    (void)ws; (void)usage; (void)f;
    return true;
}

static struct sw_displaytarget *nvx_ws_dt_create(struct sw_winsys *ws, unsigned usage, enum pipe_format format,
                                                 unsigned width, unsigned height, unsigned alignment,
                                                 const void *front_private, unsigned *stride)
{
    struct nvx_dt *dt = calloc(1, sizeof(*dt));
    (void)ws; (void)usage; (void)front_private;
    if (!dt)
        return NULL;
    if (alignment < 16)
        alignment = 16;
    dt->stride = align(util_format_get_stride(format, width), alignment);
    dt->size = dt->stride * util_format_get_nblocksy(format, height);
    dt->data = _aligned_malloc(dt->size ? dt->size : 64, 64);
    if (!dt->data) {
        free(dt);
        return NULL;
    }
    memset(dt->data, 0, dt->size);
    *stride = dt->stride;
    return (struct sw_displaytarget *)dt;
}

static struct sw_displaytarget *nvx_ws_dt_from_handle(struct sw_winsys *ws, const struct pipe_resource *t,
                                                      struct winsys_handle *wh, unsigned *stride)
{
    (void)ws; (void)t; (void)wh; (void)stride;
    return NULL;
}

static bool nvx_ws_dt_get_handle(struct sw_winsys *ws, struct sw_displaytarget *dt, struct winsys_handle *wh)
{
    struct nvx_dt *d = (struct nvx_dt *)dt;
    (void)ws;
    wh->handle = (HANDLE)dt;
    wh->stride = d->stride;
    return true;
}

static void *nvx_ws_dt_map(struct sw_winsys *ws, struct sw_displaytarget *dt, unsigned flags)
{
    struct nvx_dt *d = (struct nvx_dt *)dt;
    (void)ws; (void)flags;
    d->mapped++;
    return d->data;
}

static void nvx_ws_dt_unmap(struct sw_winsys *ws, struct sw_displaytarget *dt)
{
    struct nvx_dt *d = (struct nvx_dt *)dt;
    (void)ws;
    if (d->mapped)
        d->mapped--;
}

static void nvx_ws_dt_display(struct sw_winsys *ws, struct sw_displaytarget *dt, void *ctx, unsigned n,
                              struct pipe_box *box)
{
    (void)ws; (void)dt; (void)ctx; (void)n; (void)box;
}

static void nvx_ws_dt_destroy(struct sw_winsys *ws, struct sw_displaytarget *dt)
{
    struct nvx_dt *d = (struct nvx_dt *)dt;
    (void)ws;
    _aligned_free(d->data);
    free(d);
}

static void nvx_ws_destroy(struct sw_winsys *ws)
{
    (void)ws;
}

static struct sw_winsys g_NvxWs = {
    .destroy = nvx_ws_destroy,
    .is_displaytarget_format_supported = nvx_ws_fmt_ok,
    .displaytarget_create = nvx_ws_dt_create,
    .displaytarget_from_handle = nvx_ws_dt_from_handle,
    .displaytarget_get_handle = nvx_ws_dt_get_handle,
    .displaytarget_map = nvx_ws_dt_map,
    .displaytarget_unmap = nvx_ws_dt_unmap,
    .displaytarget_display = nvx_ws_dt_display,
    .displaytarget_destroy = nvx_ws_dt_destroy,
};

/* --------------------------------------------------------- no-op present */

struct nvx_present {
    ID3DPresent base;
    LONG ref;
    UINT w, h;
};

struct nvx_wbuf { int dummy; };

#define NVX_PRESENT(p) ((struct nvx_present *)(p))

static HRESULT WINAPI np_QueryInterface(ID3DPresent *This, REFIID riid, void **ppv)
{
    (void)riid;
    *ppv = This;
    InterlockedIncrement(&NVX_PRESENT(This)->ref);
    return S_OK;
}
static ULONG WINAPI np_AddRef(ID3DPresent *This) { return InterlockedIncrement(&NVX_PRESENT(This)->ref); }
static ULONG WINAPI np_Release(ID3DPresent *This)
{
    LONG r = InterlockedDecrement(&NVX_PRESENT(This)->ref);
    if (!r)
        free(This);
    return r;
}
static HRESULT WINAPI np_SetPresentParameters(ID3DPresent *This, D3DPRESENT_PARAMETERS *pp, D3DDISPLAYMODEEX *mode)
{
    (void)mode;
    if (pp) {
        if (!pp->BackBufferWidth) pp->BackBufferWidth = NVX_PRESENT(This)->w;
        if (!pp->BackBufferHeight) pp->BackBufferHeight = NVX_PRESENT(This)->h;
        if (pp->BackBufferFormat == D3DFMT_UNKNOWN) pp->BackBufferFormat = D3DFMT_X8R8G8B8;
    }
    return D3D_OK;
}
static HRESULT WINAPI np_NewBuf(ID3DPresent *This, int fd, int w, int h, int stride, int depth, int bpp,
                                D3DWindowBuffer **out)
{
    (void)This; (void)fd; (void)w; (void)h; (void)stride; (void)depth; (void)bpp;
    *out = (D3DWindowBuffer *)calloc(1, sizeof(struct nvx_wbuf));
    return *out ? D3D_OK : E_OUTOFMEMORY;
}
static HRESULT WINAPI np_DestroyBuf(ID3DPresent *This, D3DWindowBuffer *b) { (void)This; free(b); return D3D_OK; }
static HRESULT WINAPI np_WaitBufferReleased(ID3DPresent *This, D3DWindowBuffer *b) { (void)This; (void)b; return D3D_OK; }
static HRESULT WINAPI np_FrontBufferCopy(ID3DPresent *This, D3DWindowBuffer *b) { (void)This; (void)b; return D3DERR_DRIVERINTERNALERROR; }
static HRESULT WINAPI np_PresentBuffer(ID3DPresent *This, D3DWindowBuffer *b, HWND w, const RECT *s, const RECT *d,
                                       const RGNDATA *r, DWORD f)
{
    (void)This; (void)b; (void)w; (void)s; (void)d; (void)r; (void)f;
    return D3D_OK;
}
static HRESULT WINAPI np_GetRasterStatus(ID3DPresent *This, D3DRASTER_STATUS *rs)
{
    (void)This;
    rs->InVBlank = FALSE;
    rs->ScanLine = 0;
    return D3D_OK;
}
static HRESULT WINAPI np_GetDisplayMode(ID3DPresent *This, D3DDISPLAYMODEEX *m, D3DDISPLAYROTATION *rot)
{
    if (m) {
        m->Width = NVX_PRESENT(This)->w;
        m->Height = NVX_PRESENT(This)->h;
        m->RefreshRate = 60;
        m->Format = D3DFMT_X8R8G8B8;
        m->ScanLineOrdering = D3DSCANLINEORDERING_PROGRESSIVE;
    }
    if (rot)
        *rot = D3DDISPLAYROTATION_IDENTITY;
    return D3D_OK;
}
static HRESULT WINAPI np_GetPresentStats(ID3DPresent *This, D3DPRESENTSTATS *s) { (void)This; memset(s, 0, sizeof(*s)); return D3D_OK; }
static HRESULT WINAPI np_GetCursorPos(ID3DPresent *This, POINT *p) { (void)This; p->x = p->y = 0; return D3D_OK; }
static HRESULT WINAPI np_SetCursorPos(ID3DPresent *This, POINT *p) { (void)This; (void)p; return D3D_OK; }
static HRESULT WINAPI np_SetCursor(ID3DPresent *This, void *bm, POINT *hs, BOOL show)
{
    (void)This; (void)bm; (void)hs; (void)show;
    return D3DERR_DRIVERINTERNALERROR; /* software cursor */
}
static HRESULT WINAPI np_SetGammaRamp(ID3DPresent *This, const D3DGAMMARAMP *r, HWND w) { (void)This; (void)r; (void)w; return D3D_OK; }
static HRESULT WINAPI np_GetWindowInfo(ID3DPresent *This, HWND hWnd, int *w, int *h, int *depth)
{
    (void)hWnd;
    *w = (int)NVX_PRESENT(This)->w;
    *h = (int)NVX_PRESENT(This)->h;
    *depth = 24;
    return D3D_OK;
}
static BOOL WINAPI np_GetWindowOccluded(ID3DPresent *This) { (void)This; return FALSE; }
static BOOL WINAPI np_ResolutionMismatch(ID3DPresent *This) { (void)This; return FALSE; }
static HANDLE WINAPI np_CreateThread(ID3DPresent *This, void *fn, void *param)
{
    (void)This;
    return CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)fn, param, 0, NULL);
}
static BOOL WINAPI np_WaitForThread(ID3DPresent *This, HANDLE t)
{
    (void)This;
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
    return TRUE;
}
static HRESULT WINAPI np_SetPresentParameters2(ID3DPresent *This, D3DPRESENT_PARAMETERS2 *p) { (void)This; (void)p; return D3D_OK; }
static BOOL WINAPI np_IsBufferReleased(ID3DPresent *This, D3DWindowBuffer *b) { (void)This; (void)b; return TRUE; }
static HRESULT WINAPI np_WaitBufferReleaseEvent(ID3DPresent *This) { (void)This; return D3D_OK; }

static ID3DPresentVtbl g_NvxPresentVtbl = {
    np_QueryInterface, np_AddRef, np_Release,
    np_SetPresentParameters, np_NewBuf, np_DestroyBuf, np_WaitBufferReleased, np_FrontBufferCopy,
    np_PresentBuffer, np_GetRasterStatus, np_GetDisplayMode, np_GetPresentStats, np_GetCursorPos,
    np_SetCursorPos, np_SetCursor, np_SetGammaRamp, np_GetWindowInfo, np_GetWindowOccluded,
    np_ResolutionMismatch, np_CreateThread, np_WaitForThread, np_SetPresentParameters2,
    np_IsBufferReleased, np_WaitBufferReleaseEvent,
};

static ID3DPresent *nvx_present_new(UINT w, UINT h)
{
    struct nvx_present *p = calloc(1, sizeof(*p));
    if (!p)
        return NULL;
    p->base.lpVtbl = &g_NvxPresentVtbl;
    p->ref = 1;
    p->w = w ? w : 64;
    p->h = h ? h : 64;
    return &p->base;
}

struct nvx_group {
    ID3DPresentGroup base;
    LONG ref;
    ID3DPresent *present;
};

#define NVX_GROUP(p) ((struct nvx_group *)(p))

static HRESULT WINAPI ng_QueryInterface(ID3DPresentGroup *This, REFIID riid, void **ppv)
{
    (void)riid;
    *ppv = This;
    InterlockedIncrement(&NVX_GROUP(This)->ref);
    return S_OK;
}
static ULONG WINAPI ng_AddRef(ID3DPresentGroup *This) { return InterlockedIncrement(&NVX_GROUP(This)->ref); }
static ULONG WINAPI ng_Release(ID3DPresentGroup *This)
{
    LONG r = InterlockedDecrement(&NVX_GROUP(This)->ref);
    if (!r) {
        ID3DPresent_Release(NVX_GROUP(This)->present);
        free(This);
    }
    return r;
}
static UINT WINAPI ng_GetMultiheadCount(ID3DPresentGroup *This) { (void)This; return 1; }
static HRESULT WINAPI ng_GetPresent(ID3DPresentGroup *This, UINT i, ID3DPresent **pp)
{
    if (i)
        return D3DERR_INVALIDCALL;
    ID3DPresent_AddRef(NVX_GROUP(This)->present);
    *pp = NVX_GROUP(This)->present;
    return D3D_OK;
}
static HRESULT WINAPI ng_CreateAdditionalPresent(ID3DPresentGroup *This, D3DPRESENT_PARAMETERS *pp, ID3DPresent **out)
{
    (void)This;
    *out = nvx_present_new(pp ? pp->BackBufferWidth : 0, pp ? pp->BackBufferHeight : 0);
    return *out ? D3D_OK : E_OUTOFMEMORY;
}
static void WINAPI ng_GetVersion(ID3DPresentGroup *This, int *major, int *minor)
{
    (void)This;
    *major = 1;
    *minor = 4;
}

static ID3DPresentGroupVtbl g_NvxGroupVtbl = {
    ng_QueryInterface, ng_AddRef, ng_Release, ng_GetMultiheadCount, ng_GetPresent,
    ng_CreateAdditionalPresent, ng_GetVersion,
};

/* ----------------------------------------------- placeholder IDirect3D9 */

/* NineDevice9 only AddRefs/Releases the IDirect3D9 it is given and hands it
 * back from GetDirect3D. Every other slot fails. */
struct nvx_d3d9 {
    void **lpVtbl;
    LONG ref;
};

static HRESULT WINAPI nd_QueryInterface(struct nvx_d3d9 *This, REFIID riid, void **ppv)
{
    (void)riid;
    *ppv = This;
    InterlockedIncrement(&This->ref);
    return S_OK;
}
static ULONG WINAPI nd_AddRef(struct nvx_d3d9 *This) { return InterlockedIncrement(&This->ref); }
static ULONG WINAPI nd_Release(struct nvx_d3d9 *This) { return InterlockedDecrement(&This->ref); }
static HRESULT WINAPI nd_Fail(void) { return D3DERR_NOTAVAILABLE; }

static void *g_NvxD3D9Vtbl[32];
static struct nvx_d3d9 g_NvxD3D9 = { g_NvxD3D9Vtbl, 1 };

/* ------------------------------------------------------------- adapter */

static CRITICAL_SECTION g_NvxNineLock;
static LONG g_NvxNineLockInit;
static struct pipe_screen *g_NvxScreen;
static struct d3dadapter9_context *g_NvxCtx;
static struct NineAdapter9 *g_NvxAdapter;
static char g_NvxNineErr[128];

const char *nvx_nine_last_error(void)
{
    return g_NvxNineErr;
}

static void nvx_ctx_destroy(struct d3dadapter9_context *ctx)
{
    free(ctx);
}

static int nvx_nine_init_locked(void)
{
    unsigned i;
    HRESULT hr;

    if (g_NvxAdapter)
        return 1;
    for (i = 0; i < sizeof(g_NvxD3D9Vtbl) / sizeof(g_NvxD3D9Vtbl[0]); i++)
        g_NvxD3D9Vtbl[i] = (void *)nd_Fail;
    g_NvxD3D9Vtbl[0] = (void *)nd_QueryInterface;
    g_NvxD3D9Vtbl[1] = (void *)nd_AddRef;
    g_NvxD3D9Vtbl[2] = (void *)nd_Release;

    if (!g_NvxScreen)
        g_NvxScreen = softpipe_create_screen(&g_NvxWs);
    if (!g_NvxScreen) {
        strcpy(g_NvxNineErr, "softpipe_create_screen failed");
        return 0;
    }
    g_NvxCtx = calloc(1, sizeof(*g_NvxCtx));
    if (!g_NvxCtx) {
        strcpy(g_NvxNineErr, "out of memory");
        return 0;
    }
    g_NvxCtx->hal = g_NvxScreen;
    g_NvxCtx->ref = g_NvxScreen;
    g_NvxCtx->linear_framebuffer = TRUE;
    g_NvxCtx->throttling = FALSE;
    g_NvxCtx->vblank_mode = 0;
    g_NvxCtx->thread_submit = FALSE;
    g_NvxCtx->csmt_force = 0;
    g_NvxCtx->memfd_virtualsizelimit = -1;
    g_NvxCtx->override_vram_size = 512;
    g_NvxCtx->destroy = nvx_ctx_destroy;
    strcpy(g_NvxCtx->identifier.Driver, "nvx_umd64.dll");
    strcpy(g_NvxCtx->identifier.Description, "NVX Gallium Nine (softpipe)");
    strcpy(g_NvxCtx->identifier.DeviceName, "\\\\.\\DISPLAY1");
    g_NvxCtx->identifier.VendorId = 0x10de;
    g_NvxCtx->identifier.DeviceId = 0x2484;

    hr = NineAdapter9_new(g_NvxCtx, &g_NvxAdapter);
    if (FAILED(hr)) {
        _snprintf(g_NvxNineErr, sizeof(g_NvxNineErr), "NineAdapter9_new hr=0x%08lx", (unsigned long)hr);
        g_NvxAdapter = NULL;
        return 0;
    }
    return 1;
}

static void nvx_nine_lock(void)
{
    if (InterlockedCompareExchange(&g_NvxNineLockInit, 1, 0) == 0) {
        InitializeCriticalSection(&g_NvxNineLock);
        InterlockedExchange(&g_NvxNineLockInit, 2);
    }
    while (g_NvxNineLockInit != 2)
        Sleep(0);
    EnterCriticalSection(&g_NvxNineLock);
}

int nvx_nine_init(void)
{
    int ok;
    nvx_nine_lock();
    ok = nvx_nine_init_locked();
    LeaveCriticalSection(&g_NvxNineLock);
    return ok;
}

void *nvx_nine_create_device(unsigned width, unsigned height, unsigned flags)
{
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice9 *dev = NULL;
    struct nvx_group *g;
    HRESULT hr;

    if (!nvx_nine_init())
        return NULL;
    g = calloc(1, sizeof(*g));
    if (!g)
        return NULL;
    g->base.lpVtbl = &g_NvxGroupVtbl;
    g->ref = 1;
    g->present = nvx_present_new(width, height);

    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = width ? width : 64;
    pp.BackBufferHeight = height ? height : 64;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.Windowed = TRUE;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;

    nvx_nine_lock();
    hr = NineAdapter9_CreateDevice(g_NvxAdapter, 0, D3DDEVTYPE_HAL, GetDesktopWindow(),
                                   flags ? flags : (D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED |
                                                    D3DCREATE_FPU_PRESERVE),
                                   &pp, (IDirect3D9 *)&g_NvxD3D9, &g->base, &dev);
    LeaveCriticalSection(&g_NvxNineLock);
    ID3DPresentGroup_Release(&g->base);
    if (FAILED(hr)) {
        _snprintf(g_NvxNineErr, sizeof(g_NvxNineErr), "NineAdapter9_CreateDevice hr=0x%08lx", (unsigned long)hr);
        return NULL;
    }
    return dev;
}

int nvx_nine_get_caps(void *caps9)
{
    HRESULT hr;
    if (!nvx_nine_init())
        return 0;
    hr = NineAdapter9_GetDeviceCaps(g_NvxAdapter, D3DDEVTYPE_HAL, (D3DCAPS9 *)caps9);
    return SUCCEEDED(hr);
}

int nvx_nine_check_format(unsigned adapter_fmt, unsigned usage, unsigned rtype, unsigned fmt)
{
    if (!nvx_nine_init())
        return 0;
    return SUCCEEDED(NineAdapter9_CheckDeviceFormat(g_NvxAdapter, D3DDEVTYPE_HAL, (D3DFORMAT)adapter_fmt, usage,
                                                    (D3DRESOURCETYPE)rtype, (D3DFORMAT)fmt));
}
