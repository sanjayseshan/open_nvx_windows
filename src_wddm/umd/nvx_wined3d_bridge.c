/*
 * WineD3D back end for the WDDM D3D9 UMD (x64 and x86).
 *
 * Replaces the Gallium Nine back end (nvx_nine_bridge.c). The UMD's DDI layer
 * keeps driving an ordinary IDirect3DDevice9; that device now comes from
 * Wine's d3d9 (shipped privately as nvx_d3d9w.dll so it never shadows the
 * system d3d9.dll that loaded this UMD), which renders through wined3d ->
 * opengl32 -> the NVX OpenGL ICD (Zink+NVK, nvc0 fallback). The ICD is found
 * through the OpenGLDriverName values that nvx_wddm.inf writes.
 *
 * Presents: the UMD gives us a finished render target. We StretchRect it into
 * the back buffer of an additional swap chain whose (hidden, never shown)
 * window the ICD knows as a WDDM present target, then Present that swap chain.
 * The ICD's SwapBuffers copies the frame with the copy engine into the target
 * (a locked kernel allocation, or the head's primary chosen by the KMD) via the
 * NVX_ESC_PRESENT_GPU escape, the same transfer the Nine back end used.
 * Additional swap chains are used instead of IDirect3DDevice9::Reset because
 * Reset would invalidate the UMD's D3DPOOL_DEFAULT resources.
 *
 * Without the ICD export (old ICD) presents fall back to a CPU readback
 * (nvx_nine_is_zink() returns 1 and the UMD calls nvx_nine_readback()).
 *
 * This file only sees public D3D9 headers; the UMD sees nvx_nine_bridge.h.
 */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>
#include <string.h>

#include "nvx_nine_bridge.h"

#if defined(_WIN64)
#define NVX_ICD_DLL "nvxogl64.dll"
#else
#define NVX_ICD_DLL "nvxogl32.dll"
#endif
#define NVX_WINE_D3D9_DLL "nvx_d3d9w.dll"
#define NVX_PRESENT_CLASS "NvxUmdPresentWindow"
#define NVX_MAX_HEADS 4

/* Exported by the NVX OpenGL ICD (nvx_wgl_bridge.c). Registers hwnd as a WDDM present target: the next
 * SwapBuffers on that window copies its back buffer (w x h) into dst (pitch bytes per row), or into the
 * primary of VidPn source `head` when dst is NULL, and returns without drawing to the window. */
typedef int (WINAPI *PFN_NVX_SET_PRESENT_TARGET)(HWND hwnd, void *dst, unsigned pitch, unsigned w, unsigned h,
                                                  unsigned head);
/* Result of the last SwapBuffers on a present-target window: 1 copied, 0 failed. */
typedef int (WINAPI *PFN_NVX_LAST_PRESENT_RESULT)(HWND hwnd);

typedef IDirect3D9 *(WINAPI *PFN_DIRECT3DCREATE9)(UINT);

struct nvx_chain {
    IDirect3DDevice9 *dev;
    IDirect3DSwapChain9 *sc;
    HWND hwnd;
    unsigned w, h;
};

static char g_Err[160];
static CRITICAL_SECTION g_Lock;
static volatile LONG g_LockInit;
static HMODULE g_WineD3D9;
static IDirect3D9 *g_D3D;
static PFN_NVX_SET_PRESENT_TARGET g_SetTarget;
static PFN_NVX_LAST_PRESENT_RESULT g_LastResult;
static int g_IcdChecked;
static struct nvx_chain g_Chains[NVX_MAX_HEADS];
static IDirect3DSurface9 *g_Readback;
static unsigned g_ReadbackW, g_ReadbackH;
int g_NvxPgWhy;
typedef void (CDECL *PFN_NVX_GL_CB)(unsigned texture, unsigned level, void *arg);
typedef void (CDECL *PFN_NVX_SURFACE_GL)(IDirect3DSurface9 *, BOOL write, PFN_NVX_GL_CB, void *);
typedef void *(WINAPI *PFN_NVX_SHARE_CREATE)(unsigned, unsigned, unsigned long long *, unsigned long long *);
typedef void (WINAPI *PFN_NVX_SHARE_DESTROY)(void *);
typedef int (WINAPI *PFN_NVX_SHARE_COPY)(void *, unsigned texture, unsigned level, int to_share);
static PFN_NVX_SHARE_CREATE g_ShareCreate;
static PFN_NVX_SHARE_DESTROY g_ShareDestroy;
static PFN_NVX_SHARE_COPY g_ShareCopy;

static void nvx_lock(void)
{
    if (InterlockedCompareExchange(&g_LockInit, 1, 0) == 0) {
        InitializeCriticalSection(&g_Lock);
        InterlockedExchange(&g_LockInit, 2);
    }
    while (g_LockInit != 2)
        Sleep(0);
    EnterCriticalSection(&g_Lock);
}

static void nvx_unlock(void) { LeaveCriticalSection(&g_Lock); }

const char *nvx_nine_last_error(void) { return g_Err; }

static HWND nvx_present_window(unsigned w, unsigned h)
{
    static ATOM cls;
    if (!cls) {
        WNDCLASSA wc;
        memset(&wc, 0, sizeof(wc));
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = GetModuleHandleA(NULL);
        wc.lpszClassName = NVX_PRESENT_CLASS;
        wc.style = CS_OWNDC;
        cls = RegisterClassA(&wc);
        if (!cls && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
            return NULL;
        cls = cls ? cls : 1;
    }
    /* WS_POPUP, never shown: wined3d needs a window for its GL drawable; nothing is ever drawn to it. */
    return CreateWindowExA(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, NVX_PRESENT_CLASS, "", WS_POPUP, 0, 0,
                           (int)(w ? w : 64), (int)(h ? h : 64), NULL, NULL, GetModuleHandleA(NULL), NULL);
}

static int nvx_init_locked(void)
{
    PFN_DIRECT3DCREATE9 create;
    if (g_D3D)
        return 1;
    if (!g_WineD3D9)
        g_WineD3D9 = LoadLibraryA(NVX_WINE_D3D9_DLL);
    if (!g_WineD3D9) {
        _snprintf(g_Err, sizeof(g_Err), "LoadLibrary(%s) failed err=%lu", NVX_WINE_D3D9_DLL,
                  (unsigned long)GetLastError());
        return 0;
    }
    create = (PFN_DIRECT3DCREATE9)GetProcAddress(g_WineD3D9, "Direct3DCreate9");
    if (!create) {
        strcpy(g_Err, "Direct3DCreate9 export missing");
        return 0;
    }
    g_D3D = create(D3D_SDK_VERSION);
    if (!g_D3D) {
        strcpy(g_Err, "WineD3D Direct3DCreate9 returned NULL (no GL adapter?)");
        return 0;
    }
    return 1;
}

int nvx_nine_init(void)
{
    int ok;
    nvx_lock();
    ok = nvx_init_locked();
    nvx_unlock();
    return ok;
}

/* The ICD is loaded by wined3d when the first device creates its GL context. */
static void nvx_find_icd_locked(void)
{
    HMODULE icd;
    if (g_IcdChecked)
        return;
    icd = GetModuleHandleA(NVX_ICD_DLL);
    if (!icd)
        return;   /* retry on the next present */
    g_IcdChecked = 1;
    g_SetTarget = (PFN_NVX_SET_PRESENT_TARGET)GetProcAddress(icd, "NvxWglSetPresentTarget");
    g_LastResult = (PFN_NVX_LAST_PRESENT_RESULT)GetProcAddress(icd, "NvxWglLastPresentResult");
    g_ShareCreate = (PFN_NVX_SHARE_CREATE)GetProcAddress(icd, "NvxWglShareCreate");
    g_ShareDestroy = (PFN_NVX_SHARE_DESTROY)GetProcAddress(icd, "NvxWglShareDestroy");
    g_ShareCopy = (PFN_NVX_SHARE_COPY)GetProcAddress(icd, "NvxWglShareCopy");
#if !defined(_WIN64)
    /* The 32-bit ICD exports its stdcall functions with @n decoration. */
    if (!g_SetTarget)
        g_SetTarget = (PFN_NVX_SET_PRESENT_TARGET)GetProcAddress(icd, "NvxWglSetPresentTarget@24");
    if (!g_LastResult)
        g_LastResult = (PFN_NVX_LAST_PRESENT_RESULT)GetProcAddress(icd, "NvxWglLastPresentResult@4");
#endif
    if (!g_SetTarget || !g_LastResult)
        g_SetTarget = NULL, g_LastResult = NULL;
}

void *nvx_nine_create_device(unsigned width, unsigned height, unsigned flags)
{
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice9 *dev = NULL;
    HWND hwnd;
    HRESULT hr;

    nvx_lock();
    if (!nvx_init_locked()) {
        nvx_unlock();
        return NULL;
    }
    hwnd = nvx_present_window(width, height);
    if (!hwnd) {
        _snprintf(g_Err, sizeof(g_Err), "present window creation failed err=%lu", (unsigned long)GetLastError());
        nvx_unlock();
        return NULL;
    }
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = width ? width : 64;
    pp.BackBufferHeight = height ? height : 64;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = hwnd;
    pp.Windowed = TRUE;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    hr = IDirect3D9_CreateDevice(g_D3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, hwnd,
                                 flags ? flags : (D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED |
                                                  D3DCREATE_FPU_PRESERVE),
                                 &pp, &dev);
    if (FAILED(hr)) {
        _snprintf(g_Err, sizeof(g_Err), "WineD3D CreateDevice hr=0x%08lx", (unsigned long)hr);
        DestroyWindow(hwnd);
        nvx_unlock();
        return NULL;
    }
    nvx_find_icd_locked();
    nvx_unlock();
    return dev;
}

int nvx_nine_get_caps(void *caps9)
{
    HRESULT hr;
    if (!nvx_nine_init())
        return 0;
    hr = IDirect3D9_GetDeviceCaps(g_D3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, (D3DCAPS9 *)caps9);
    return SUCCEEDED(hr);
}

int nvx_nine_check_format(unsigned adapter_fmt, unsigned usage, unsigned rtype, unsigned fmt)
{
    if (!nvx_nine_init())
        return 0;
    return SUCCEEDED(IDirect3D9_CheckDeviceFormat(g_D3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
                                                  (D3DFORMAT)adapter_fmt, usage, (D3DRESOURCETYPE)rtype,
                                                  (D3DFORMAT)fmt));
}

/* 1 = the UMD must use nvx_nine_readback() (no GPU present target support in the loaded ICD). */
int nvx_nine_is_zink(void)
{
    int cpu;
    nvx_lock();
    nvx_find_icd_locked();
    cpu = g_SetTarget == NULL;
    nvx_unlock();
    return cpu;
}

int nvx_nine_readback(void *dev9, void *surf9, unsigned w, unsigned h, void *dst, unsigned dstPitch)
{
    IDirect3DDevice9 *dev = (IDirect3DDevice9 *)dev9;
    IDirect3DSurface9 *surf = (IDirect3DSurface9 *)surf9;
    D3DLOCKED_RECT lr;
    unsigned y;
    int ok = 0;

    if (!dev || !surf || !dst || !w || !h)
        return 0;
    nvx_lock();
    if (g_Readback && (g_ReadbackW != w || g_ReadbackH != h)) {
        IDirect3DSurface9_Release(g_Readback);
        g_Readback = NULL;
    }
    if (!g_Readback &&
        SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, w, h, D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM,
                                                               &g_Readback, NULL))) {
        g_ReadbackW = w;
        g_ReadbackH = h;
    }
    if (g_Readback && SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dev, surf, g_Readback)) &&
        SUCCEEDED(IDirect3DSurface9_LockRect(g_Readback, &lr, NULL, D3DLOCK_READONLY))) {
        for (y = 0; y < h; y++)
            memcpy((BYTE *)dst + (size_t)y * dstPitch, (const BYTE *)lr.pBits + (size_t)y * lr.Pitch, (size_t)w * 4);
        IDirect3DSurface9_UnlockRect(g_Readback);
        ok = 1;
    }
    nvx_unlock();
    return ok;
}

static struct nvx_chain *nvx_chain_for(IDirect3DDevice9 *dev, unsigned head, unsigned w, unsigned h)
{
    struct nvx_chain *c = &g_Chains[head < NVX_MAX_HEADS ? head : 0];
    D3DPRESENT_PARAMETERS pp;

    if (c->sc && c->dev == dev && c->w == w && c->h == h)
        return c;
    if (c->sc) {
        IDirect3DSwapChain9_Release(c->sc);
        c->sc = NULL;
    }
    if (!c->hwnd || c->w != w || c->h != h) {
        if (c->hwnd)
            DestroyWindow(c->hwnd);
        c->hwnd = nvx_present_window(w, h);
        if (!c->hwnd)
            return NULL;
    }
    memset(&pp, 0, sizeof(pp));
    pp.BackBufferWidth = w;
    pp.BackBufferHeight = h;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferCount = 1;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = c->hwnd;
    pp.Windowed = TRUE;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    if (FAILED(IDirect3DDevice9_CreateAdditionalSwapChain(dev, &pp, &c->sc))) {
        c->sc = NULL;
        return NULL;
    }
    c->dev = dev;
    c->w = w;
    c->h = h;
    return c;
}

void *nvx_share_create(unsigned w, unsigned h, unsigned long long *id, unsigned long long *token)
{
    void *s = NULL;
    nvx_lock();
    nvx_find_icd_locked();
    if (g_ShareCreate && g_ShareDestroy && g_ShareCopy)
        s = g_ShareCreate(w, h, id, token);
    nvx_unlock();
    return s;
}

void nvx_share_destroy(void *share)
{
    if (share && g_ShareDestroy)
        g_ShareDestroy(share);
}

struct nvx_share_op { void *share; int to_share, ok; };

static void CDECL nvx_share_cb(unsigned texture, unsigned level, void *arg)
{
    struct nvx_share_op *op = arg;
    op->ok = g_ShareCopy(op->share, texture, level, op->to_share);
}

int nvx_share_copy(void *surf9, void *share, int to_share)
{
    static PFN_NVX_SURFACE_GL surface_gl;
    struct nvx_share_op op;
    if (!surf9 || !share || !g_ShareCopy)
        return 0;
    if (!surface_gl)
        surface_gl = (PFN_NVX_SURFACE_GL)GetProcAddress(g_WineD3D9, "NvxD3D9SurfaceGL");
    if (!surface_gl)
        return 0;
    op.share = share;
    op.to_share = to_share;
    op.ok = 0;
    surface_gl((IDirect3DSurface9 *)surf9, !to_share, nvx_share_cb, &op);
    return op.ok;
}

int nvx_nine_present_gpu(void *dev9, void *surf9, unsigned w, unsigned h, void *dstUserVa, unsigned dstPitch,
                         unsigned head)
{
    IDirect3DDevice9 *dev = (IDirect3DDevice9 *)dev9;
    IDirect3DSurface9 *surf = (IDirect3DSurface9 *)surf9;
    IDirect3DSurface9 *bb = NULL;
    struct nvx_chain *c;
    RECT r;
    int ok = 0;

    if (!dev || !surf || !w || !h) {
        g_NvxPgWhy = 1;
        return 0;
    }
    nvx_lock();
    nvx_find_icd_locked();
    if (!g_SetTarget) {
        g_NvxPgWhy = 2;
        goto out;
    }
    c = nvx_chain_for(dev, head, w, h);
    if (!c) {
        g_NvxPgWhy = 3;
        goto out;
    }
    if (FAILED(IDirect3DSwapChain9_GetBackBuffer(c->sc, 0, D3DBACKBUFFER_TYPE_MONO, &bb))) {
        g_NvxPgWhy = 4;
        goto out;
    }
    r.left = 0;
    r.top = 0;
    r.right = (LONG)w;
    r.bottom = (LONG)h;
    if (FAILED(IDirect3DDevice9_StretchRect(dev, surf, &r, bb, &r, D3DTEXF_NONE))) {
        g_NvxPgWhy = 5;
        goto out;
    }
    if (!g_SetTarget(c->hwnd, dstUserVa, dstPitch, w, h, head)) {
        g_NvxPgWhy = 6;
        goto out;
    }
    if (FAILED(IDirect3DSwapChain9_Present(c->sc, NULL, NULL, NULL, NULL, 0))) {
        g_NvxPgWhy = 7;
        goto out;
    }
    ok = g_LastResult(c->hwnd);
    g_NvxPgWhy = ok ? 0 : 8;
out:
    if (bb)
        IDirect3DSurface9_Release(bb);
    nvx_unlock();
    return ok;
}
