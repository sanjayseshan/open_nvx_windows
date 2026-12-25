/* D3D9 draw/present benchmark for the Gallium Nine path (nvc0 or Zink/NVK).
 * Draws a rotating vertex-coloured triangle for N seconds (argv[1], default
 * 10), prints "[D3D9SPIN] N frames in 5.0 seconds = X FPS" every 5 s, then
 * reads back the render target with GetRenderTargetData and checks that the
 * centre pixel is neither the clear colour nor black.
 * Exit code 0 = PASS. Build:
 *   i686-w64-mingw32-gcc -O2 -static-libgcc test/test_d3d9_spin.c -ld3d9 -lgdi32 -luser32 -o test_d3d9_spin.exe */
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

struct vtx { float x, y, z, rhw; DWORD c; };
#define FVF (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)
#define W 640
#define H 480
#define CLEAR_COLOR 0xff203040u

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}

static void out(const char *s)
{
    fputs(s, stdout);
    fflush(stdout);
    OutputDebugStringA(s);
}

int main(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 10;
    char buf[256];
    WNDCLASSA wc = {0};
    HWND hwnd;
    IDirect3D9 *d3d;
    IDirect3DDevice9 *dev = NULL;
    D3DPRESENT_PARAMETERS pp = {0};
    HRESULT hr;
    LARGE_INTEGER freq, start, last, now;
    unsigned frames = 0, window_frames = 0;
    int pass = 0;

    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "nvxd3d9spin";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    hwnd = CreateWindowA(wc.lpszClassName, "d3d9spin", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         40, 300, W + 16, H + 39, NULL, NULL, wc.hInstance, NULL);
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) { out("[D3D9SPIN] Direct3DCreate9 failed\n[D3D9SPIN] RESULT FAIL\n"); return 2; }
    {
        D3DADAPTER_IDENTIFIER9 id;
        if (SUCCEEDED(IDirect3D9_GetAdapterIdentifier(d3d, 0, 0, &id))) {
            snprintf(buf, sizeof(buf), "[D3D9SPIN] adapter: %s / %s\n", id.Description, id.Driver);
            out(buf);
        }
    }
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_X8R8G8B8;
    pp.BackBufferWidth = W;
    pp.BackBufferHeight = H;
    pp.hDeviceWindow = hwnd;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                 D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &dev);
    if (FAILED(hr))
        hr = IDirect3D9_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, hwnd,
                                     D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    snprintf(buf, sizeof(buf), "[D3D9SPIN] CreateDevice hr=0x%08lx\n", (unsigned long)hr);
    out(buf);
    if (FAILED(hr)) { out("[D3D9SPIN] RESULT FAIL\n"); return 3; }

    IDirect3DDevice9_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice9_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice9_SetFVF(dev, FVF);
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    last = start;
    for (;;) {
        MSG msg;
        struct vtx v[3];
        double t;
        int i;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto done;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        QueryPerformanceCounter(&now);
        t = (double)(now.QuadPart - start.QuadPart) / freq.QuadPart;
        if (t >= seconds) break;
        for (i = 0; i < 3; i++) {
            double a = t * 2.0 + i * 2.0943951;
            v[i].x = (float)(W / 2 + cos(a) * 180.0);
            v[i].y = (float)(H / 2 + sin(a) * 180.0);
            v[i].z = 0.5f; v[i].rhw = 1.0f;
            v[i].c = i == 0 ? 0xffff0000u : i == 1 ? 0xff00ff00u : 0xff0000ffu;
        }
        IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, CLEAR_COLOR, 1.0f, 0);
        IDirect3DDevice9_BeginScene(dev);
        IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, v, sizeof(v[0]));
        IDirect3DDevice9_EndScene(dev);
        hr = IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
        if (FAILED(hr)) {
            snprintf(buf, sizeof(buf), "[D3D9SPIN] Present hr=0x%08lx\n", (unsigned long)hr);
            out(buf);
            break;
        }
        frames++; window_frames++;
        if ((double)(now.QuadPart - last.QuadPart) / freq.QuadPart >= 5.0) {
            double dt = (double)(now.QuadPart - last.QuadPart) / freq.QuadPart;
            snprintf(buf, sizeof(buf), "[D3D9SPIN] %u frames in %.1f seconds = %.1f FPS\n",
                     window_frames, dt, window_frames / dt);
            out(buf);
            window_frames = 0;
            last = now;
        }
    }
done:
    {
        /* Static frame: triangle centred, so the middle pixel is inside it. */
        struct vtx v[3] = {
            { W / 2 - 150.0f, H / 2 + 120.0f, 0.5f, 1.0f, 0xff00ff00u },
            { W / 2 + 150.0f, H / 2 + 120.0f, 0.5f, 1.0f, 0xff00ff00u },
            { W / 2.0f, H / 2 - 160.0f, 0.5f, 1.0f, 0xff00ff00u },
        };
        IDirect3DSurface9 *rt = NULL, *sys = NULL;
        D3DLOCKED_RECT lr;
        IDirect3DDevice9_Clear(dev, 0, NULL, D3DCLEAR_TARGET, CLEAR_COLOR, 1.0f, 0);
        IDirect3DDevice9_BeginScene(dev);
        IDirect3DDevice9_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, 1, v, sizeof(v[0]));
        IDirect3DDevice9_EndScene(dev);
        if (SUCCEEDED(IDirect3DDevice9_GetRenderTarget(dev, 0, &rt)) &&
            SUCCEEDED(IDirect3DDevice9_CreateOffscreenPlainSurface(dev, W, H, D3DFMT_X8R8G8B8,
                                                                   D3DPOOL_SYSTEMMEM, &sys, NULL)) &&
            SUCCEEDED(IDirect3DDevice9_GetRenderTargetData(dev, rt, sys)) &&
            SUCCEEDED(IDirect3DSurface9_LockRect(sys, &lr, NULL, D3DLOCK_READONLY))) {
            DWORD px = ((DWORD *)((BYTE *)lr.pBits + lr.Pitch * (H / 2)))[W / 2] & 0xffffffu;
            DWORD corner = ((DWORD *)lr.pBits)[2] & 0xffffffu;
            pass = px == 0x00ff00u && corner == (CLEAR_COLOR & 0xffffffu);
            snprintf(buf, sizeof(buf), "[D3D9SPIN] readback centre=0x%06lx corner=0x%06lx\n",
                     (unsigned long)px, (unsigned long)corner);
            out(buf);
            IDirect3DSurface9_UnlockRect(sys);
        } else {
            out("[D3D9SPIN] readback failed\n");
        }
        IDirect3DDevice9_Present(dev, NULL, NULL, NULL, NULL);
        if (sys) IDirect3DSurface9_Release(sys);
        if (rt) IDirect3DSurface9_Release(rt);
    }
    snprintf(buf, sizeof(buf), "[D3D9SPIN] total frames=%u RESULT %s\n", frames, pass ? "PASS" : "FAIL");
    out(buf);
    IDirect3DDevice9_Release(dev);
    IDirect3D9_Release(d3d);
    DestroyWindow(hwnd);
    return pass ? 0 : 1;
}
