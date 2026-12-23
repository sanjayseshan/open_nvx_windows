/* Drag the first desktop icon around repeatedly with synthetic mouse input and
 * report progress in C:\drag.txt. Exercises the hardware cursor path (cursor
 * shape swaps during drag-and-drop) like the XP x64 Recycle Bin drag report. */
#define WINVER 0x0502
#define _WIN32_WINNT 0x0502
#include <windows.h>
#include <stdio.h>

static void abs_move(int x, int y)
{
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    mouse_event(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE,
                (DWORD)((x * 65535L) / (w - 1)), (DWORD)((y * 65535L) / (h - 1)), 0, 0);
}

int main(int argc, char **argv)
{
    int sx = argc > 2 ? atoi(argv[1]) : 45, sy = argc > 2 ? atoi(argv[2]) : 40;
    int n, k, cycles = argc > 3 ? atoi(argv[3]) : 25;
    FILE *f = fopen("C:\\drag.txt", "a");
    int W = GetSystemMetrics(SM_CXSCREEN), H = GetSystemMetrics(SM_CYSCREEN);
    if (!f) return 2;
    fprintf(f, "start screen=%dx%d icon=(%d,%d) cycles=%d\n", W, H, sx, sy, cycles);
    fflush(f);
    for (n = 0; n < cycles; n++) {
        int tx = 300 + (n * 137) % (W - 600), ty = 200 + (n * 89) % (H - 400);
        abs_move(sx, sy); Sleep(150);
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0); Sleep(100);
        for (k = 1; k <= 30; k++) {
            abs_move(sx + (tx - sx) * k / 30, sy + (ty - sy) * k / 30);
            Sleep(20);
        }
        Sleep(150);
        mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0); Sleep(200);
        /* drag it back so the icon is at its start again */
        abs_move(tx, ty); Sleep(150);
        mouse_event(MOUSEEVENTF_LEFTDOWN, 0, 0, 0, 0); Sleep(100);
        for (k = 1; k <= 30; k++) {
            abs_move(tx + (sx - tx) * k / 30, ty + (sy - ty) * k / 30);
            Sleep(20);
        }
        mouse_event(MOUSEEVENTF_LEFTUP, 0, 0, 0, 0); Sleep(200);
        fprintf(f, "cycle %d ok\n", n); fflush(f);
    }
    fprintf(f, "DONE\n");
    fclose(f);
    return 0;
}
