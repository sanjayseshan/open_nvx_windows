/* DirectDraw 16bpp fullscreen test: sets 1024x768x16, locks the primary
 * surface, draws colour bars and holds for ~20 s. Log: C:\dd16.txt */
#include <windows.h>
#include <ddraw.h>
#include <stdio.h>
static FILE *lg;
int main(void)
{
    HMODULE m = LoadLibraryA("ddraw.dll");
    HRESULT (WINAPI *create)(GUID*, LPDIRECTDRAW*, IUnknown*);
    LPDIRECTDRAW dd = NULL; LPDIRECTDRAWSURFACE ps = NULL;
    DDSURFACEDESC sd; HRESULT hr; int x, y;
    HWND w = CreateWindowA("STATIC", "dd16", WS_POPUP | WS_VISIBLE, 0, 0, 1024, 768, 0, 0, 0, 0);
    lg = fopen("C:\\dd16.txt", "a");
    if (!lg) lg = stdout;
    if (!m) { fprintf(lg, "no ddraw\n"); return 2; }
    create = (void *)GetProcAddress(m, "DirectDrawCreate");
    hr = create(NULL, &dd, NULL); fprintf(lg, "create %08lx\n", hr); fflush(lg);
    if (hr) return 3;
    hr = IDirectDraw_SetCooperativeLevel(dd, w, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    fprintf(lg, "coop %08lx\n", hr);
    hr = IDirectDraw_SetDisplayMode(dd, 1024, 768, 16); fprintf(lg, "setmode %08lx\n", hr);
    if (hr) { fflush(lg); return 4; }
    memset(&sd, 0, sizeof sd); sd.dwSize = sizeof sd;
    sd.dwFlags = DDSD_CAPS; sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    hr = IDirectDraw_CreateSurface(dd, &sd, &ps, NULL); fprintf(lg, "prim %08lx\n", hr);
    if (hr) { fflush(lg); return 5; }
    memset(&sd, 0, sizeof sd); sd.dwSize = sizeof sd;
    hr = IDirectDrawSurface_Lock(ps, NULL, &sd, DDLOCK_WAIT, NULL);
    fprintf(lg, "lock %08lx bpp=%lu pitch=%ld\n", hr, sd.ddpfPixelFormat.dwRGBBitCount, sd.lPitch);
    if (!hr) {
        static const unsigned short c[8] = {0xF800,0x07E0,0x001F,0xFFE0,0xF81F,0x07FF,0xFFFF,0x8410};
        for (y = 0; y < 768; y++) {
            unsigned short *row = (unsigned short *)((char *)sd.lpSurface + y * sd.lPitch);
            for (x = 0; x < 1024; x++) row[x] = c[x / 128];
        }
        IDirectDrawSurface_Unlock(ps, NULL);
    }
    fflush(lg);
    Sleep(20000);
    IDirectDraw_RestoreDisplayMode(dd);
    IDirectDraw_Release(dd);
    fprintf(lg, "done\n"); fclose(lg);
    return 0;
}
