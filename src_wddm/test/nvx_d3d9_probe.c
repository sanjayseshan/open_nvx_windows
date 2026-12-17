/*
 * D3D9 / D3D9Ex probe for the WDDM UMD bring-up. Logs every step to C:\nvx\d3d9probe.log
 * (and COM1 when available) so a hang or crash shows the last step reached.
 */
#include <windows.h>
#include <d3d9.h>
#include <stdio.h>

#include "../include/nvx_escape.h"

/* Kernel log channel: D3DKMTEscape(NVX_ESC_LOG) -> KMD prints to the serial log. (COM1 from user mode
 * blocks: the QEMU file backend never raises the handshake lines.) */
typedef struct { HDC hDc; UINT hAdapter; LUID AdapterLuid; UINT VidPnSourceId; } NVX_KMT_OPENADAPTERFROMHDC;
typedef struct { UINT hAdapter, hDevice, Type, Flags; void *pPrivateDriverData; UINT PrivateDriverDataSize; UINT hContext; } NVX_KMT_ESCAPE;
typedef LONG (APIENTRY *PFN_OPENFROMHDC)(NVX_KMT_OPENADAPTERFROMHDC *);
typedef LONG (APIENTRY *PFN_KMTESCAPE)(const NVX_KMT_ESCAPE *);
static UINT g_kmtAdapter;
static PFN_KMTESCAPE g_kmtEscape;

static void klog(const char *text, int n)
{
    struct { NVX_ESCAPE h; char t[NVX_ESC_LOG_MAX]; } m;
    NVX_KMT_ESCAPE e;
    if (!g_kmtEscape) {
        HMODULE g = GetModuleHandleA("gdi32.dll");
        PFN_OPENFROMHDC open = g ? (PFN_OPENFROMHDC)GetProcAddress(g, "D3DKMTOpenAdapterFromHdc") : NULL;
        NVX_KMT_OPENADAPTERFROMHDC oa;
        if (!open) return;
        ZeroMemory(&oa, sizeof(oa));
        oa.hDc = GetDC(NULL);
        if (open(&oa) != 0) return;
        g_kmtAdapter = oa.hAdapter;
        g_kmtEscape = (PFN_KMTESCAPE)GetProcAddress(g, "D3DKMTEscape");
        if (!g_kmtEscape) return;
    }
    if (n > NVX_ESC_LOG_MAX) n = NVX_ESC_LOG_MAX;
    ZeroMemory(&m, sizeof(m.h));
    m.h.magic = NVX_ESC_MAGIC; m.h.op = NVX_ESC_LOG; m.h.arg2 = (unsigned)n;
    CopyMemory(m.t, text, n);
    ZeroMemory(&e, sizeof(e));
    e.hAdapter = g_kmtAdapter;
    e.pPrivateDriverData = &m;
    e.PrivateDriverDataSize = (UINT)(sizeof(m.h) + n);
    g_kmtEscape(&e);
}

static void plog(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    DWORD w;
    HANDLE h;
    int n;
    va_start(ap, fmt);
    n = _vsnprintf(buf, sizeof(buf) - 3, fmt, ap);
    va_end(ap);
    if (n < 0) n = (int)strlen(buf);
    buf[n++] = '\r'; buf[n++] = '\n'; buf[n] = 0;
    h = CreateFileA("C:\\nvx\\d3d9probe.log", FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, 0, NULL);
    if (h != INVALID_HANDLE_VALUE) { WriteFile(h, buf, (DWORD)n, &w, NULL); CloseHandle(h); }
    {
        char t[NVX_ESC_LOG_MAX];
        int k = _snprintf(t, sizeof(t), "D3D9PROBE %s", buf);
        klog(t, k < 0 ? (int)sizeof(t) : k);
    }
}

static LONG WINAPI crash_filter(EXCEPTION_POINTERS *e)
{
    plog("CRASH code=0x%08lx addr=%p", e->ExceptionRecord->ExceptionCode, e->ExceptionRecord->ExceptionAddress);
    return EXCEPTION_EXECUTE_HANDLER;
}

typedef HRESULT (WINAPI *PFN_CREATE9EX)(UINT, IDirect3D9Ex **);

static void try_device(IDirect3D9 *d3d, UINT adapter, HWND wnd, DWORD vp, const char *tag)
{
    D3DPRESENT_PARAMETERS pp;
    IDirect3DDevice9 *dev = NULL;
    HRESULT hr;
    ZeroMemory(&pp, sizeof(pp));
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferWidth = 256;
    pp.BackBufferHeight = 256;
    pp.hDeviceWindow = wnd;
    plog("%s: CreateDevice adapter=%u vp=0x%lx ...", tag, adapter, vp);
    hr = IDirect3D9_CreateDevice(d3d, adapter, D3DDEVTYPE_HAL, wnd, vp, &pp, &dev);
    plog("%s: CreateDevice hr=0x%08lx dev=%p", tag, hr, dev);
    if (SUCCEEDED(hr) && dev) {
        hr = IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 128, 255), 1.0f, 0);
        plog("%s: Clear hr=0x%08lx", tag, hr);
        hr = IDirect3DDevice9_BeginScene(dev);
        plog("%s: BeginScene hr=0x%08lx", tag, hr);
        hr = IDirect3DDevice9_EndScene(dev);
        plog("%s: EndScene hr=0x%08lx", tag, hr);
        hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
        plog("%s: Present hr=0x%08lx", tag, hr);
        IDirect3DDevice9_Release(dev);
        plog("%s: released", tag);
    }
}

static volatile LONG g_step;
#define STEP(n) InterlockedExchange(&g_step, (n))

static DWORD WINAPI probe_main(void *arg);

int main(void)
{
    HANDLE t;
    DWORD i;
    SetUnhandledExceptionFilter(crash_filter);
    plog("probe launched pid=%lu, waiting 45 s", GetCurrentProcessId());
    Sleep(45000);
    t = CreateThread(NULL, 0, probe_main, NULL, 0, NULL);
    for (i = 0; i < 120; i++) {
        if (WaitForSingleObject(t, 5000) == WAIT_OBJECT_0) { plog("probe thread finished"); return 0; }
        plog("heartbeat %lus step=%ld", (i + 1) * 5, g_step);
    }
    plog("probe thread stuck at step=%ld, giving up", g_step);
    return 1;
}

static DWORD WINAPI probe_main(void *arg)
{
    HMODULE m;
    IDirect3D9 *d3d;
    PFN_CREATE9EX create9ex;
    D3DCAPS9 caps;
    HRESULT hr;
    UINT n, i;
    HWND wnd;

    (void)arg;
    STEP(1); plog("loading d3d9.dll");
    m = LoadLibraryA("d3d9.dll");
    STEP(2);
    plog("LoadLibrary d3d9 = %p err=%lu", m, m ? 0 : GetLastError());
    if (!m) return 1;

    STEP(3);
    wnd = CreateWindowA("STATIC", "nvx d3d9 probe", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 300, NULL, NULL, NULL, NULL);
    plog("window %p", wnd);

    STEP(4); plog("calling Direct3DCreate9");
    d3d = ((IDirect3D9 *(WINAPI *)(UINT))GetProcAddress(m, "Direct3DCreate9"))(D3D_SDK_VERSION);
    STEP(5);
    plog("Direct3DCreate9 = %p", d3d);
    if (!d3d) return 1;
    n = IDirect3D9_GetAdapterCount(d3d);
    plog("adapters = %u", n);
    for (i = 0; i < n; i++) {
        D3DADAPTER_IDENTIFIER9 id;
        ZeroMemory(&id, sizeof(id));
        hr = IDirect3D9_GetAdapterIdentifier(d3d, i, 0, &id);
        plog("adapter %u ident hr=0x%08lx driver=%s desc=%s", i, hr, id.Driver, id.Description);
        ZeroMemory(&caps, sizeof(caps));
        hr = IDirect3D9_GetDeviceCaps(d3d, i, D3DDEVTYPE_HAL, &caps);
        plog("adapter %u HAL caps hr=0x%08lx vs=0x%lx ps=0x%lx caps2=0x%lx devcaps=0x%lx", i, hr,
             caps.VertexShaderVersion, caps.PixelShaderVersion, caps.Caps2, caps.DevCaps);
        hr = IDirect3D9_CheckDeviceType(d3d, i, D3DDEVTYPE_HAL, D3DFMT_X8R8G8B8, D3DFMT_X8R8G8B8, TRUE);
        plog("adapter %u CheckDeviceType(X8R8G8B8 windowed) hr=0x%08lx", i, hr);
    }
    STEP(6);
    try_device(d3d, 0, wnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, "d3d9-swvp");
    STEP(7);
    try_device(d3d, 0, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, "d3d9-hwvp");
    IDirect3D9_Release(d3d);

    create9ex = (PFN_CREATE9EX)GetProcAddress(m, "Direct3DCreate9Ex");
    plog("Direct3DCreate9Ex proc = %p", create9ex);
    if (create9ex) {
        IDirect3D9Ex *ex = NULL;
        hr = create9ex(D3D_SDK_VERSION, &ex);
        plog("Direct3DCreate9Ex hr=0x%08lx obj=%p", hr, ex);
        if (SUCCEEDED(hr) && ex) {
            try_device((IDirect3D9 *)ex, 0, wnd, D3DCREATE_HARDWARE_VERTEXPROCESSING, "d3d9ex-hwvp");
            IDirect3D9Ex_Release(ex);
        }
    }
    STEP(9);
    plog("probe done");
    return 0;
}
