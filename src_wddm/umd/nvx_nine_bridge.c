/*
 * Gallium Nine back end for the WDDM D3D9 UMD (x64).
 *
 * Creates a Mesa nouveau (nvc0) pipe_screen on the GPU, a d3dadapter9 context
 * and a NineAdapter9, then a NineDevice9 whose implicit swap chain goes to a
 * no-op ID3DPresent. nouveau runs over the same nvx winsys / fake libdrm the
 * XP ICD uses (submodules/mesa: src/nvx/nvx_winsys.c, nvx_xf86drm.c); its
 * escapes reach the KMD as D3DKMTEscape(NVX_ESC_XDDM), which forwards them to
 * the miniport's 3D / OpenRM RMAPI IOCTLs (src_wddm/kmd/nvx_wddm_3d.c). There
 * is no software renderer fallback. The UMD drives that device through
 * the ordinary IDirect3DDevice9 COM interface and copies finished frames into
 * its own kernel allocations itself, so nothing here touches a window.
 *
 * This file is compiled with the Mesa include paths; the UMD side only sees
 * nvx_nine_bridge.h (opaque pointers).
 */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <io.h>

#include "pipe/p_screen.h"
#include "pipe/p_state.h"
#include "util/format/u_format.h"
#include "util/u_math.h"
#include "nvx_winsys.h"
#include "xf86drm.h"
#include "../include/nvx_escape.h"

#include "adapter9.h"
#include "device9.h"
#include "surface9.h"
#include "nine_state.h"
#include "d3dadapter/present.h"

#include "nvx_nine_bridge.h"

/* ------------------------------------------------ D3DKMTEscape transport */

static char g_NvxNineErr[160];

struct pipe_screen *nouveau_drm_screen_create(int fd);
void NvxNouveauBoPoolEnable(int enable);

typedef struct { HDC hDc; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; } NVX_BR_OPENADAPTER;
typedef struct { UINT hAdapter, hDevice, Type, Flags; void *pPrivateDriverData; UINT PrivateDriverDataSize; UINT hContext; } NVX_BR_ESCAPE;
typedef LONG (APIENTRY *PFN_BR_OPEN)(NVX_BR_OPENADAPTER *);
typedef LONG (APIENTRY *PFN_BR_ESCAPE)(const NVX_BR_ESCAPE *);

struct nvx_kmt {
    UINT adapter;
    PFN_BR_ESCAPE escape;
};

static struct nvx_kmt g_NvxKmt;
static NVX_WINSYS_DEVICE g_NvxWinsys;
static int g_NvxDrmFd;

/* GetDC(NULL) is the virtual-screen DC: with two attached displays D3DKMTOpenAdapterFromHdc then yields a handle the driver escape cannot use.
 * Use the DC of the primary display device instead. */
static HDC nvx_open_primary_dc(void)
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

static int nvx_kmt_open(struct nvx_kmt *k)
{
    HMODULE g = GetModuleHandleA("gdi32.dll");
    PFN_BR_OPEN open = g ? (PFN_BR_OPEN)GetProcAddress(g, "D3DKMTOpenAdapterFromHdc") : NULL;
    NVX_BR_OPENADAPTER oa;
    HDC dc;
    LONG st;
    if (!open)
        return 0;
    k->escape = (PFN_BR_ESCAPE)GetProcAddress(g, "D3DKMTEscape");
    if (!k->escape)
        return 0;
    memset(&oa, 0, sizeof(oa));
    dc = nvx_open_primary_dc();
    oa.hDc = dc;
    if (!dc) {
        dc = GetDC(NULL);
        oa.hDc = dc;
        st = dc ? open(&oa) : -1;
        if (dc)
            ReleaseDC(NULL, dc);
    } else {
        st = open(&oa);
        DeleteDC(dc);
    }
    if (st != 0)
        return 0;
    k->adapter = oa.hAdapter;
    return 1;
}

/* NVX_WINSYS_ESCAPE: same contract as ExtEscape on XP (0 = failure, else the
 * byte count the miniport returned, or 1). */
static int nvx_kmt_escape(void *opaque, uint32_t code, uint32_t in_bytes, const void *in, uint32_t out_bytes,
                          void *out)
{
    struct nvx_kmt *k = (struct nvx_kmt *)opaque;
    uint32_t span = in_bytes > out_bytes ? in_bytes : out_bytes;
    uint8_t stackbuf[sizeof(NVX_ESCAPE) + 1024];
    uint8_t *buf = stackbuf;
    NVX_ESCAPE *h;
    NVX_BR_ESCAPE e;
    LONG st;
    int ret = 0;

    if (sizeof(NVX_ESCAPE) + (size_t)span > sizeof(stackbuf)) {
        buf = malloc(sizeof(NVX_ESCAPE) + (size_t)span);
        if (!buf)
            return 0;
    }
    h = (NVX_ESCAPE *)buf;
    memset(h, 0, sizeof(*h));
    h->magic = NVX_ESC_MAGIC;
    h->op = NVX_ESC_XDDM;
    h->arg0 = code;
    h->arg1 = in_bytes;
    h->arg2 = out_bytes;
    if (in_bytes)
        memcpy(h + 1, in, in_bytes);
    if (out_bytes > in_bytes)
        memset((uint8_t *)(h + 1) + in_bytes, 0, out_bytes - in_bytes);
    memset(&e, 0, sizeof(e));
    e.hAdapter = k->adapter;
    e.Type = 0; /* D3DKMT_ESCAPE_DRIVERPRIVATE */
    e.pPrivateDriverData = buf;
    e.PrivateDriverDataSize = (UINT)(sizeof(NVX_ESCAPE) + span);
    st = k->escape(&e);
    if (st == 0 && h->status == 0) {
        ret = (int)h->arg0;
        if (out_bytes && out)
            memcpy(out, h + 1, out_bytes);
    }
    if (buf != stackbuf)
        free(buf);
    return ret;
}

/* Mesa / nouveau / winsys diagnostics go to stderr; DWM has no console, so
 * stderr is a pipe drained line by line into the KMD serial log (NVX_ESC_LOG). */
static DWORD WINAPI nvx_stderr_pump(void *arg)
{
    HANDLE rd = (HANDLE)arg;
    char line[NVX_ESC_LOG_MAX];
    unsigned n = 0;
    char c;
    DWORD got;
    while (ReadFile(rd, &c, 1, &got, NULL) && got == 1) {
        if (c != '\n' && n < sizeof(line) - 8) {
            line[n++] = c;
            continue;
        }
        if (n) {
            struct { NVX_ESCAPE h; char t[NVX_ESC_LOG_MAX]; } m;
            NVX_BR_ESCAPE e;
            memset(&m.h, 0, sizeof(m.h));
            memcpy(m.t, "MESA: ", 6);
            memcpy(m.t + 6, line, n);
            m.h.magic = NVX_ESC_MAGIC;
            m.h.op = NVX_ESC_LOG;
            m.h.arg2 = n + 6;
            memset(&e, 0, sizeof(e));
            e.hAdapter = g_NvxKmt.adapter;
            e.pPrivateDriverData = &m;
            e.PrivateDriverDataSize = (UINT)(sizeof(m.h) + n + 6);
            g_NvxKmt.escape(&e);
        }
        n = 0;
        if (c != '\n')
            line[n++] = c;
    }
    return 0;
}

/* Without a console Mesa's os_log_message only calls OutputDebugStringA.
 * Point this module's import of it at stderr (the serial pump). */
static void WINAPI nvx_ods_to_stderr(LPCSTR s)
{
    if (s)
        fputs(s, stderr);
}

static void nvx_hook_ods(void)
{
    HMODULE self = NULL;
    IMAGE_DOS_HEADER *dos;
    IMAGE_NT_HEADERS *nt;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    void *target = (void *)GetProcAddress(GetModuleHandleA("kernel32.dll"), "OutputDebugStringA");
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCSTR)nvx_hook_ods, &self) || !target)
        return;
    dos = (IMAGE_DOS_HEADER *)self;
    nt = (IMAGE_NT_HEADERS *)((BYTE *)self + dos->e_lfanew);
    if (!nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress)
        return;
    imp = (IMAGE_IMPORT_DESCRIPTOR *)((BYTE *)self +
                                      nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
    for (; imp->Name; imp++) {
        IMAGE_THUNK_DATA *th = (IMAGE_THUNK_DATA *)((BYTE *)self + imp->FirstThunk);
        for (; th->u1.Function; th++) {
            if ((void *)(ULONG_PTR)th->u1.Function == target) {
                DWORD old;
                if (VirtualProtect(&th->u1.Function, sizeof(th->u1.Function), PAGE_READWRITE, &old)) {
                    th->u1.Function = (ULONG_PTR)nvx_ods_to_stderr;
                    VirtualProtect(&th->u1.Function, sizeof(th->u1.Function), old, &old);
                }
            }
        }
    }
}

static void nvx_stderr_to_serial(void)
{
    static int done;
    HANDLE rd, wr;
    int fd;
    if (done)
        return;
    done = 1;
    if (!CreatePipe(&rd, &wr, NULL, 1 << 16))
        return;
    fd = _open_osfhandle((intptr_t)wr, 0);
    if (fd < 0 || _dup2(fd, 2) != 0)
        return;
    setvbuf(stderr, NULL, _IONBF, 0);
    CloseHandle(CreateThread(NULL, 0, nvx_stderr_pump, rd, 0, NULL));
    nvx_hook_ods();
}

/* Renderer selection: NVX_RENDERER=nvc0 (default) | zink | auto (zink, then nvc0).
 * Zink runs Gallium over the NVK ICD (nvx_nvk.dll, loaded by Zink itself) and is
 * present only in builds compiled with NVX_ENABLE_ZINK; nvc0 stays the fallback. */
int g_NvxIsZink;
static void nvx_zlog(const char *fmt, const char *a, long b)
{
    FILE *f = fopen("C:\\nvx_zink.log", "a");
    if (!f) return;
    fprintf(f, fmt, a, b);
    fputc('\n', f);
    fclose(f);
}
#ifdef NVX_ENABLE_ZINK
#include "zink/zink_public.h"
static struct pipe_screen *nvx_try_zink_screen(void)
{
    const char *r = getenv("NVX_RENDERER");
    char fbuf[16];
    struct pipe_screen *s;
    HMODULE nvk;
    if (!r) {
        /* DWM and other system processes have no per-process environment: C:\nvx_renderer.txt holds the same value. */
        FILE *f = fopen("C:\\nvx_renderer.txt", "r");
        if (f) {
            if (fgets(fbuf, sizeof(fbuf), f)) {
                { char *e = fbuf; while ((*e >= 'a' && *e <= 'z') || (*e >= '0' && *e <= '9')) e++; *e = 0; }
                r = fbuf;
            }
            fclose(f);
        }
    }
    void (*set_transport)(NVX_WINSYS_ESCAPE, void *);
    nvx_zlog("renderer request '%s' (%ld)", r ? r : "(none)", 0);
    if (!r || (strcmp(r, "zink") && strcmp(r, "auto")))
        return NULL;
    nvk = LoadLibraryA("nvx_nvk.dll");
    set_transport = nvk ? (void (*)(NVX_WINSYS_ESCAPE, void *))GetProcAddress(nvk, "nvx_nvk_set_transport") : NULL;
    if (!set_transport) {
        nvx_zlog("nvx_nvk.dll unavailable, err=%s%ld", "", (long)GetLastError());
        fprintf(stderr, "[NVX_NINE] nvx_nvk.dll unavailable (err %lu), using nvc0\n", GetLastError());
        return NULL;
    }
    /* NVK reaches the KMD through the same D3DKMTEscape transport as nvc0. */
    set_transport(nvx_kmt_escape, &g_NvxKmt);
    nvx_zlog("nvx_nvk.dll loaded, creating zink screen%s", "", 0);
    _putenv("MESA_LOG_FILE=C:\\nvx_mesa.log");   /* Mesa/Zink/NVK log lines (shared msvcrt env): the serial pump does not reach DWM */
    _putenv("ZINK_DEBUG=");
    _putenv("NVK_DEBUG=");
    s = zink_create_screen(NULL, NULL);
    nvx_zlog("zink_create_screen -> %s", s ? "OK" : "NULL (nvc0 fallback)", 0);
    fprintf(stderr, "[NVX_NINE] zink_create_screen -> %p%s\n", (void *)s, s ? "" : " (falling back to nvc0)");
    g_NvxIsZink = s != NULL;
    return s;
}
#else
#define nvx_try_zink_screen() ((struct pipe_screen *)0)
#endif

static struct pipe_screen *nvx_nouveau_screen_create(void)
{
    struct pipe_screen *screen;
    if (!g_NvxKmt.escape && !nvx_kmt_open(&g_NvxKmt)) {
        strcpy(g_NvxNineErr, "D3DKMT adapter open failed");
        return NULL;
    }
    nvx_stderr_to_serial();
    if ((screen = nvx_try_zink_screen()) != NULL)
        return screen;
    if (!g_NvxDrmFd) {
        if (!NvxWinsysInit(&g_NvxWinsys, nvx_kmt_escape, &g_NvxKmt)) {
            _snprintf(g_NvxNineErr, sizeof(g_NvxNineErr), "NvxWinsysInit failed stage=%lu esc=%ld",
                      (unsigned long)g_NvxWinsys.InitFailure, (long)g_NvxWinsys.InitFailureEscapeResult);
            return NULL;
        }
        g_NvxDrmFd = NvxXf86DrmRegisterDevice(&g_NvxWinsys);
        if (g_NvxDrmFd <= 0) {
            g_NvxDrmFd = 0;
            strcpy(g_NvxNineErr, "NvxXf86DrmRegisterDevice failed");
            return NULL;
        }
    }
    NvxNouveauBoPoolEnable(1);
    screen = nouveau_drm_screen_create(g_NvxDrmFd);
    if (!screen)
        strcpy(g_NvxNineErr, "nouveau_drm_screen_create failed");
    return screen;
}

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
        g_NvxScreen = nvx_nouveau_screen_create();
    if (!g_NvxScreen)
        return 0;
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
    strcpy(g_NvxCtx->identifier.Description, "NVIDIA GeForce RTX 3070 (NVX nvc0)");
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
    /* On success NineDevice9 owns our reference to the group (its ctor AddRefs then Releases, its dtor
     * Releases once more); releasing it here too is a double release and the dtor then calls a freed object. */
    if (FAILED(hr)) {
        ID3DPresentGroup_Release(&g->base);
        _snprintf(g_NvxNineErr, sizeof(g_NvxNineErr), "NineAdapter9_CreateDevice hr=0x%08lx", (unsigned long)hr);
        return NULL;
    }
    return dev;
}

/* ------------------------------------------- GPU present into video memory */

/* Copy a Nine render-target surface on the GPU into a linear shared staging buffer, wait for it, then ask the KMD
 * (NVX_ESC_PRESENT_GPU) to have the copy engine write it into the VRAM-segment allocation at dstUserVa (a locked
 * mapping of that allocation). Same sequence as the XP WGL present (nvx_wgl_present_gpu). 1 on success. */
struct nvx_pg_req {
    NVX_3D_PRESENT_COPY Copy;
    unsigned long long DstUserVa;
    unsigned DstPitch, VisW, VisH, Pad;
};
static struct pipe_resource *g_PgStage;
static unsigned g_PgW, g_PgH;

#define NVX_PG_BAND_ROWS 256u   /* the staging buffer must be physically contiguous host memory: keep it small */

static int nvx_pg_send(struct nvx_pg_req *rq)
{
    struct { NVX_ESCAPE h; struct nvx_pg_req r; } m;
    NVX_BR_ESCAPE e;
    memset(&m, 0, sizeof(m));
    m.h.magic = NVX_ESC_MAGIC;
    m.h.op = NVX_ESC_PRESENT_GPU;
    m.r = *rq;
    memset(&e, 0, sizeof(e));
    e.hAdapter = g_NvxKmt.adapter;
    e.pPrivateDriverData = &m;
    e.PrivateDriverDataSize = (UINT)sizeof(m);
    return g_NvxKmt.escape(&e) == 0 && m.h.status == 0;
}

/* Zink has no nouveau BOs for the copy-engine present, so its render targets are read back through a
 * gallium transfer into dst (a locked kernel allocation) and the regular KMD present blits that. */
int nvx_nine_is_zink(void) { return g_NvxIsZink; }
int nvx_nine_readback(void *dev9, void *surf9, unsigned w, unsigned h, void *dst, unsigned dstPitch)
{
    struct NineDevice9 *dev = (struct NineDevice9 *)dev9;
    struct NineSurface9 *surf = (struct NineSurface9 *)surf9;
    struct pipe_resource *res = surf ? NineSurface9_GetResource(surf) : NULL;
    struct pipe_context *pipe;
    struct pipe_transfer *xfer = NULL;
    struct pipe_box box;
    uint8_t *src;
    unsigned y, bytes;
    if (!dev || !res || !dst || !w || !h)
        return 0;
    if (res->format != PIPE_FORMAT_B8G8R8A8_UNORM && res->format != PIPE_FORMAT_B8G8R8X8_UNORM)
        return 0;
    memset(&box, 0, sizeof(box));
    box.width = w; box.height = h; box.depth = 1;
    pipe = nine_context_get_pipe_acquire(dev);
    src = pipe->texture_map(pipe, res, 0, PIPE_MAP_READ, &box, &xfer);
    if (src) {
        bytes = w * 4;
        for (y = 0; y < h; y++)
            memcpy((uint8_t *)dst + (size_t)y * dstPitch, src + (size_t)y * xfer->stride, bytes);
        pipe->texture_unmap(pipe, xfer);
    }
    nine_context_get_pipe_release(dev);
    return src != NULL;
}

int g_NvxPgWhy;
int nvx_nine_present_gpu(void *dev9, void *surf9, unsigned w, unsigned h, void *dstUserVa, unsigned dstPitch, unsigned head)
{
    struct NineDevice9 *dev = (struct NineDevice9 *)dev9;
    struct NineSurface9 *surf = (struct NineSurface9 *)surf9;
    struct pipe_resource *res = surf ? NineSurface9_GetResource(surf) : NULL;
    struct pipe_context *pipe;
    unsigned y0;
    static int errs;

    if (!dev || !res || !g_NvxScreen || !g_NvxDrmFd || !w || !h) {
        g_NvxPgWhy = 1; return 0; }
    if (res->format != PIPE_FORMAT_B8G8R8A8_UNORM && res->format != PIPE_FORMAT_B8G8R8X8_UNORM) {
        g_NvxPgWhy = 2; return 0; }
    if (g_PgStage && g_PgW != w) {
        g_NvxScreen->resource_destroy(g_NvxScreen, g_PgStage);
        g_PgStage = NULL;
    }
    if (!g_PgStage) {
        struct pipe_resource t;
        memset(&t, 0, sizeof(t));
        t.target = PIPE_TEXTURE_2D;
        t.format = PIPE_FORMAT_B8G8R8A8_UNORM;
        t.width0 = w; t.height0 = NVX_PG_BAND_ROWS; t.depth0 = 1; t.array_size = 1;
        t.nr_samples = 1; t.nr_storage_samples = 1;
        t.usage = PIPE_USAGE_STAGING;
        t.bind = PIPE_BIND_SHARED | PIPE_BIND_LINEAR;
        g_PgStage = g_NvxScreen->resource_create(g_NvxScreen, &t);
        if (!g_PgStage) {
            if (errs++ < 3) fprintf(stderr, "present: staging band alloc failed %ux%u\n", w, NVX_PG_BAND_ROWS);
            g_NvxPgWhy = 3; return 0;
        }
        g_PgW = w; g_PgH = NVX_PG_BAND_ROWS;
    }
    for (y0 = 0; y0 < h; y0 += NVX_PG_BAND_ROWS) {
        unsigned bh = h - y0 < NVX_PG_BAND_ROWS ? h - y0 : NVX_PG_BAND_ROWS;
        struct pipe_box box;
        struct winsys_handle wh;
        NVX_3D_ALLOC_BUFFER alloc;
        struct nvx_pg_req rq;
        uint32_t handle;
        int ok = 0;

        g_NvxPgWhy = 0;
        memset(&box, 0, sizeof(box));
        box.y = y0; box.width = w; box.height = bh; box.depth = 1;
        pipe = nine_context_get_pipe_acquire(dev);
        pipe->resource_copy_region(pipe, g_PgStage, 0, 0, 0, 0, res, 0, &box);
        pipe->flush(pipe, NULL, 0);
        memset(&wh, 0, sizeof(wh));
        wh.type = WINSYS_HANDLE_TYPE_SHARED;
        if (g_NvxScreen->resource_get_handle(g_NvxScreen, pipe, g_PgStage, &wh, 0) && wh.handle && wh.stride)
            ok = 1;
        nine_context_get_pipe_release(dev);
        if (!ok) {
            g_NvxPgWhy = 4; return 0; }
        handle = (uint32_t)(uintptr_t)wh.handle;
        if (!NvxXf86DrmWaitBufferFence(g_NvxDrmFd, handle) ||
            !NvxXf86DrmGetBufferAllocation(g_NvxDrmFd, handle, &alloc) ||
            alloc.Usage != NVX_3D_USAGE_GART_BUFFER || alloc.TileMode || alloc.MemoryKind ||
            alloc.Bytes < (unsigned long long)wh.stride * bh) {
            g_NvxPgWhy = 100 + (int)alloc.Usage * 10 + (alloc.TileMode ? 1 : 0) + (alloc.MemoryKind ? 2 : 0);
            if (errs++ < 3) fprintf(stderr, "present: staging band export/wait failed\n");
            if (g_NvxPgWhy < 100) g_NvxPgWhy = 5;
            return 0;
        }
        memset(&rq, 0, sizeof(rq));
        rq.Copy.Size = sizeof(rq.Copy);
        rq.Copy.Version = NVX_3D_ABI_VERSION;
        rq.Copy.BufferId = alloc.BufferId;
        rq.Copy.ClientToken = alloc.ClientToken;
        rq.Copy.SourcePitch = wh.stride;
        rq.Copy.DestinationY = y0;
        rq.Copy.Width = w;
        rq.Copy.Height = bh;
        rq.DstUserVa = (unsigned long long)(uintptr_t)dstUserVa;
        rq.DstPitch = dstPitch;
        rq.VisW = w;
        rq.VisH = h;
        rq.Pad = head;   /* head (VidPn source) whose primary the KMD resolves when DstUserVa is 0 */
        if (!nvx_pg_send(&rq)) {
            if (errs++ < 3) fprintf(stderr, "present: escape failed band y=%u\n", y0);
            g_NvxPgWhy = 6; return 0;
        }
    }
    return 1;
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
