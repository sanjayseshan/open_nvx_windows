/*
 * GDI micro-benchmark for the display driver: window drag, text, fills, lines,
 * memory->screen and overlapping screen->screen blits. Each operation is
 * synchronous with respect to the driver, so wall time per operation includes
 * the driver's upload cost. Results go to C:\test_accel\gdi_bench.log.
 */
#include <windows.h>
#include <stdio.h>

static FILE *g_log;

static double now_ms(void)
{
    LARGE_INTEGER c, f;
    QueryPerformanceCounter(&c);
    QueryPerformanceFrequency(&f);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* Set when a draw did not reach the DC (clipped away); such timings are
   meaningless and are flagged in the log. */
static void report(const char *name, double t0, int ops, int drew)
{
    double ms = now_ms() - t0;
    fprintf(g_log, "%-28s %9.1f ms total  %8.3f ms/op  (%d ops)%s\n",
            name, ms, ms / ops, ops, drew ? "" : "  ** NOT DRAWN (clipped) **");
    fflush(g_log);
}

static void paint_content(HDC dc, int w, int h)
{
    int y;
    RECT r = {0, 0, w, h};
    HBRUSH b = CreateSolidBrush(RGB(230, 230, 250));
    FillRect(dc, &r, b);
    DeleteObject(b);
    SetBkMode(dc, TRANSPARENT);
    for (y = 0; y < h; y += 16) {
        char line[80];
        wsprintfA(line, "Line %d: the quick brown fox jumps over the lazy dog", y / 16);
        TextOutA(dc, 6, y, line, lstrlenA(line));
    }
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        RECT cr;
        HDC dc = BeginPaint(h, &ps);
        GetClientRect(h, &cr);
        paint_content(dc, cr.right, cr.bottom);
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    return DefWindowProcA(h, m, w, l);
}

static void pump(void)
{
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

int main(void)
{
    WNDCLASSA wc = {0};
    HWND hw;
    HDC dc, mem;
    HBITMAP bmp;
    HBRUSH br;
    double t;
    int i, x, y, sw, sh;
    const char *msg = "The quick brown fox jumps over the lazy dog 0123456789";

    g_log = fopen("C:\\test_accel\\gdi_bench.log", "w");
    if (!g_log) return 2;
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = "nvxgdibench";
    RegisterClassA(&wc);
    sw = GetSystemMetrics(SM_CXSCREEN);
    sh = GetSystemMetrics(SM_CYSCREEN);
    fprintf(g_log, "screen %dx%d bpp=%d\n", sw, sh,
            GetDeviceCaps(GetDC(NULL), BITSPIXEL));

    {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        fprintf(g_log, "qpc_freq=%I64d\n", (__int64)f.QuadPart);
    }
    hw = CreateWindowExA(WS_EX_TOPMOST, "nvxgdibench", "bench",
                         WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                         100, 100, 640, 480, NULL, NULL, wc.hInstance, NULL);
    SetForegroundWindow(hw);
    pump();
    Sleep(500);
    pump();
    dc = GetDC(hw);
    {
        RECT cb;
        int kind = GetClipBox(dc, &cb);
        fprintf(g_log, "clipbox kind=%d %ld,%ld-%ld,%ld\n", kind,
                cb.left, cb.top, cb.right, cb.bottom);
    }

    /* Window drag: move in 10 px steps; each step scrolls the old pixels and
       repaints the exposed strip. */
    t = now_ms();
    for (i = 0; i < 150; i++) {
        SetWindowPos(hw, NULL, 100 + i * 10, 100 + i * 2, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        UpdateWindow(hw);
        pump();
    }
    report("window drag (move+repaint)", t, 150, 1);
    SetWindowPos(hw, NULL, 100, 100, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    pump();
    Sleep(200);
    pump();

    SetBkMode(dc, TRANSPARENT);
    t = now_ms();
    for (i = 0; i < 1500; i++)
        TextOutA(dc, 6, (i * 16) % 440, msg, lstrlenA(msg));
    report("TextOut (54 chars)", t, 1500, 1);

    t = now_ms();
    for (i = 0; i < 300; i++) {
        RECT r = {10, 10, 410, 310};
        br = CreateSolidBrush(RGB(i & 255, 100, 200 - (i & 127)));
        FillRect(dc, &r, br);
        DeleteObject(br);
    }
    report("FillRect 400x300", t, 300, GetPixel(dc, 200, 150) == RGB(299 & 255, 100, 200 - (299 & 127)));

    t = now_ms();
    for (i = 0; i < 3000; i++) {
        RECT r;
        x = (i * 37) % 560; y = (i * 53) % 400;
        SetRect(&r, x, y, x + 16, y + 16);
        br = CreateSolidBrush(RGB(i & 255, (i >> 2) & 255, 90));
        FillRect(dc, &r, br);
        DeleteObject(br);
    }
    report("FillRect 16x16", t, 3000, 1);

    t = now_ms();
    for (i = 0; i < 3000; i++) {
        MoveToEx(dc, (i * 31) % 600, (i * 17) % 440, NULL);
        LineTo(dc, (i * 47) % 600, (i * 29) % 440);
    }
    report("LineTo", t, 3000, 1);

    mem = CreateCompatibleDC(dc);
    bmp = CreateCompatibleBitmap(dc, 256, 256);
    SelectObject(mem, bmp);
    paint_content(mem, 256, 256);
    t = now_ms();
    for (i = 0; i < 400; i++)
        BitBlt(dc, (i * 13) % 360, (i * 7) % 200, 256, 256, mem, 0, 0, SRCCOPY);
    report("BitBlt mem->screen 256x256", t, 400, 1);

    t = now_ms();
    for (i = 0; i < 300; i++)
        BitBlt(dc, 0, 10, 600, 300, dc, 0, 0, SRCCOPY);
    report("BitBlt scr->scr overlap", t, 300, 1);

    t = now_ms();
    for (i = 0; i < 200; i++)
        StretchBlt(dc, 0, 0, 384, 384, mem, 0, 0, 256, 256, SRCCOPY);
    report("StretchBlt 256->384", t, 200, GetPixel(dc, 5, 5) != CLR_INVALID);

    fprintf(g_log, "bench complete\n");
    fclose(g_log);
    DeleteObject(bmp);
    DeleteDC(mem);
    return 0;
}
