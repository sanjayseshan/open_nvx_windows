/*
 * GDI updates beside an OpenGL window.
 *
 * A solid-green double-buffered GL window sits at the top-left of the screen.
 * A narrow GDI-only window at its right edge redraws a moving bar on the same
 * scanlines every frame. If the display driver uploads whole scanlines from
 * its GDI shadow, the GL window shows horizontal lines (shadow pixels, which
 * never contain GL output) where GDI changed a row. A correct driver leaves
 * the GL window solid green.
 *
 * Usage: test_gdi_over_gl.exe [seconds]   (default 40)
 */
#include <windows.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>

#define GLW 640
#define GLH 400
#define GDIW 160

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcA(h, m, w, l);
}

int main(int argc, char **argv)
{
    int seconds = argc > 1 ? atoi(argv[1]) : 40;
    WNDCLASSA wc = {0};
    HWND glw, gdiw;
    HDC glDc, gdiDc;
    HGLRC rc;
    PIXELFORMATDESCRIPTOR pfd = {0};
    DWORD start, frame = 0;
    MSG msg;
    FILE *log = fopen("C:\\test_accel\\gdi_over_gl.log", "w");

    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = "nvxgdigl";
    wc.style = CS_OWNDC;
    RegisterClassA(&wc);

    glw = CreateWindowExA(WS_EX_TOPMOST, "nvxgdigl", "gl", WS_POPUP | WS_VISIBLE,
                        0, 0, GLW, GLH, NULL, NULL, wc.hInstance, NULL);
    gdiw = CreateWindowExA(WS_EX_TOPMOST, "nvxgdigl", "gdi", WS_POPUP | WS_VISIBLE,
                         GLW, 0, GDIW, GLH, NULL, NULL, wc.hInstance, NULL);
    glDc = GetDC(glw);
    gdiDc = GetDC(gdiw);

    pfd.nSize = sizeof(pfd);
    pfd.nVersion = 1;
    pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    pfd.iPixelType = PFD_TYPE_RGBA;
    pfd.cColorBits = 32;
    pfd.cDepthBits = 16;
    if (!SetPixelFormat(glDc, ChoosePixelFormat(glDc, &pfd), &pfd) ||
        !(rc = wglCreateContext(glDc)) || !wglMakeCurrent(glDc, rc)) {
        if (log) { fprintf(log, "GL init failed (%lu)\n", GetLastError()); fclose(log); }
        return 2;
    }
    if (log) {
        fprintf(log, "GL_RENDERER=%s GL_VERSION=%s\n",
                (const char *)glGetString(GL_RENDERER),
                (const char *)glGetString(GL_VERSION));
        fflush(log);
    }

    start = GetTickCount();
    while (GetTickCount() - start < (DWORD)seconds * 1000) {
        int y, bar;
        RECT r;
        HBRUSH b;
        char text[32];
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        glViewport(0, 0, GLW, GLH);
        glClearColor(0.0f, 0.7f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        SwapBuffers(glDc);

        /* GDI: a bar sweeping down the narrow window, redrawn every frame. */
        bar = (int)((frame * 7) % (GLH - 40));
        SetRect(&r, 0, 0, GDIW, GLH);
        b = CreateSolidBrush(RGB(20, 20, 120));
        FillRect(gdiDc, &r, b);
        DeleteObject(b);
        SetRect(&r, 0, bar, GDIW, bar + 40);
        b = CreateSolidBrush(RGB(240, 240, 240));
        FillRect(gdiDc, &r, b);
        DeleteObject(b);
        for (y = 0; y < GLH; y += 40) {
            MoveToEx(gdiDc, 0, y, NULL);
            LineTo(gdiDc, GDIW, y);
        }
        wsprintfA(text, "frame %lu", frame);
        SetBkMode(gdiDc, TRANSPARENT);
        SetTextColor(gdiDc, RGB(255, 255, 0));
        TextOutA(gdiDc, 8, 8, text, lstrlenA(text));
        frame++;
        Sleep(16);
    }
    if (log) { fprintf(log, "done frames=%lu\n", frame); fclose(log); }
    wglMakeCurrent(NULL, NULL);
    wglDeleteContext(rc);
    /* Windows close here; give the desktop some later, unrelated GDI activity
       (as a clock or cursor would) so stale-GL cleanup can be observed. */
    DestroyWindow(glw);
    DestroyWindow(gdiw);
    {
        int i;
        Sleep(600);
        for (i = 0; i < 40; i++) {
            HDC sdc = GetDC(NULL);
            RECT rr = { 1200 + (i & 1) * 8, 800, 1216 + (i & 1) * 8, 816 };
            HBRUSH hb = CreateSolidBrush(RGB(255, 0, i * 6));
            FillRect(sdc, &rr, hb);
            DeleteObject(hb);
            ReleaseDC(NULL, sdc);
            Sleep(250);
        }
    }
    return 0;
}
