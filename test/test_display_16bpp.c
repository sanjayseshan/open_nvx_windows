/* Switch to a 16 bpp mode, draw GDI colour bars, hold, then restore.
 * Log goes to C:\bpp16.txt. Usage: test_display_16bpp [width height] */
#define WINVER 0x0502
#define _WIN32_WINNT 0x0502
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv)
{
    DEVMODEA original = {0}, m = {0}, want = {0}, cur = {0};
    DWORD i, w = argc > 2 ? atoi(argv[1]) : 1024, h = argc > 2 ? atoi(argv[2]) : 768;
    const char *child = argc > 3 ? argv[3] : NULL; /* optional: program to run at 16 bpp */
    int n16 = 0, n32 = 0, found = 0;
    LONG st;
    FILE *f = fopen("C:\\bpp16.txt", "a");
    if (!f) return 2;
    original.dmSize = sizeof(original);
    EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &original);
    fprintf(f, "current %lux%lux%lu@%lu\n", original.dmPelsWidth, original.dmPelsHeight,
            original.dmBitsPerPel, original.dmDisplayFrequency);
    for (i = 0;; i++) {
        m.dmSize = sizeof(m);
        if (!EnumDisplaySettingsA(NULL, i, &m)) break;
        fprintf(f, "mode %lux%lux%lu@%lu\n", m.dmPelsWidth, m.dmPelsHeight,
                m.dmBitsPerPel, m.dmDisplayFrequency);
        if (m.dmBitsPerPel == 16) n16++;
        if (m.dmBitsPerPel == 32) n32++;
        if (m.dmBitsPerPel == 16 && m.dmPelsWidth == w && m.dmPelsHeight == h && !found) {
            want = m; found = 1;
        }
    }
    fprintf(f, "modes16=%d modes32=%d found=%d\n", n16, n32, found);
    fflush(f);
    if (!found) { fprintf(f, "FAIL no 16bpp %lux%lu\n", w, h); fclose(f); return 1; }
    want.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL | DM_DISPLAYFREQUENCY;
    st = ChangeDisplaySettingsExA(NULL, &want, NULL, CDS_FULLSCREEN, NULL);
    cur.dmSize = sizeof(cur);
    EnumDisplaySettingsA(NULL, ENUM_CURRENT_SETTINGS, &cur);
    fprintf(f, "change status=%ld now %lux%lux%lu\n", st, cur.dmPelsWidth, cur.dmPelsHeight, cur.dmBitsPerPel);
    fflush(f);
    if (st == DISP_CHANGE_SUCCESSFUL && child) {
        STARTUPINFOA si = {0}; PROCESS_INFORMATION pi = {0}; DWORD wait;
        char cmd[512]; si.cb = sizeof(si);
        lstrcpynA(cmd, child, sizeof(cmd));
        Sleep(2000);
        if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
            wait = WaitForSingleObject(pi.hProcess, 25000);
            if (wait == WAIT_TIMEOUT) fprintf(f, "child still running after 25s (killed)\n");
            else { DWORD ec = 0; GetExitCodeProcess(pi.hProcess, &ec); fprintf(f, "child exit=%lu\n", ec); }
            TerminateProcess(pi.hProcess, 0); CloseHandle(pi.hProcess); CloseHandle(pi.hThread);
        } else fprintf(f, "CreateProcess failed %lu\n", GetLastError());
        fflush(f);
    } else if (st == DISP_CHANGE_SUCCESSFUL) {
        HDC dc = GetDC(NULL);
        static const COLORREF c[8] = {RGB(255,255,255),RGB(255,255,0),RGB(0,255,255),RGB(0,255,0),
                                      RGB(255,0,255),RGB(255,0,0),RGB(0,0,255),RGB(0,0,0)};
        int k, W = cur.dmPelsWidth, H = cur.dmPelsHeight;
        int rep;
        fprintf(f, "devcaps bpp=%d planes=%d\n", GetDeviceCaps(dc, BITSPIXEL), GetDeviceCaps(dc, PLANES));
        Sleep(2000); /* let the desktop finish repainting after the mode change */
        for (rep = 0; rep < 20; rep++) {
        for (k = 0; k < 8; k++) {
            RECT r = { k * W / 8, 0, (k + 1) * W / 8, H * 3 / 4 };
            HBRUSH b = CreateSolidBrush(c[k]);
            FillRect(dc, &r, b); DeleteObject(b);
        }
        for (k = 0; k < 256; k++) { /* grey ramp exposes 5/6/5 banding */
            RECT r = { k * W / 256, H * 3 / 4, (k + 1) * W / 256, H };
            HBRUSH b = CreateSolidBrush(RGB(k, k, k));
            FillRect(dc, &r, b); DeleteObject(b);
        }
        TextOutA(dc, 20, 20, "NVX 16bpp test", 14);
        Sleep(600);
        }
        ReleaseDC(NULL, dc);
        fflush(f);
    }
    st = ChangeDisplaySettingsExA(NULL, &original, NULL, 0, NULL);
    fprintf(f, "restore status=%ld\nDONE\n", st);
    fclose(f);
    return 0;
}
