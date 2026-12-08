#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static BOOL SaveScreenPpm(HDC screen, LONG width, LONG height)
{
    BITMAPINFO bmi;
    HDC memory = NULL;
    HBITMAP bitmap = NULL, previous = NULL;
    BYTE *dib = NULL, *rgb = NULL;
    DWORD rowBytes, dibBytes, rgbBytes, written;
    HANDLE file = INVALID_HANDLE_VALUE;
    char header[64];
    int headerBytes, x, y;
    BOOL ok = FALSE;

    rowBytes = ((DWORD)width * 3U + 3U) & ~3U;
    dibBytes = rowBytes * (DWORD)height;
    rgbBytes = (DWORD)width * (DWORD)height * 3U;
    dib = (BYTE *)malloc(dibBytes);
    rgb = (BYTE *)malloc(rgbBytes);
    memory = CreateCompatibleDC(screen);
    bitmap = CreateCompatibleBitmap(screen, width, height);
    if (!dib || !rgb || !memory || !bitmap)
        goto done;

    previous = (HBITMAP)SelectObject(memory, bitmap);
    if (!previous || previous == (HBITMAP)HGDI_ERROR ||
        !BitBlt(memory, 0, 0, width, height, screen, 0, 0, SRCCOPY))
        goto done;
    SelectObject(memory, previous);
    previous = NULL;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 24;
    bmi.bmiHeader.biCompression = BI_RGB;
    if (!GetDIBits(screen, bitmap, 0, height, dib, &bmi, DIB_RGB_COLORS))
        goto done;

    for (y = 0; y < height; ++y) {
        const BYTE *src = dib + (DWORD)y * rowBytes;
        BYTE *dst = rgb + (DWORD)y * (DWORD)width * 3U;
        for (x = 0; x < width; ++x) {
            dst[x * 3 + 0] = src[x * 3 + 2];
            dst[x * 3 + 1] = src[x * 3 + 1];
            dst[x * 3 + 2] = src[x * 3 + 0];
        }
    }

    headerBytes = _snprintf(header, sizeof(header), "P6\n%ld %ld\n255\n",
                            width, height);
    if (headerBytes <= 0 || headerBytes >= (int)sizeof(header))
        goto done;
    file = CreateFileA("C:\\nvx_gdi_fill.ppm", GENERIC_WRITE, 0, NULL,
                       CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        goto done;
    if (!WriteFile(file, header, (DWORD)headerBytes, &written, NULL) ||
        written != (DWORD)headerBytes ||
        !WriteFile(file, rgb, rgbBytes, &written, NULL) ||
        written != rgbBytes)
        goto done;
    ok = TRUE;

done:
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
    if (previous)
        SelectObject(memory, previous);
    if (bitmap)
        DeleteObject(bitmap);
    if (memory)
        DeleteDC(memory);
    free(dib);
    free(rgb);
    return ok;
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR commandLine,
                   int showCommand)
{
    LONG width = GetSystemMetrics(SM_CXSCREEN);
    LONG height = GetSystemMetrics(SM_CYSCREEN);
    HDC screen;
    HBRUSH brush, oldBrush;
    RECT bounds;
    RECT clip;
    BOOL filled;
    int clipType, reportBytes;
    char report[256];
    HANDLE reportFile;
    DWORD reported;
    (void)instance;
    (void)previous;
    (void)commandLine;
    (void)showCommand;

    if (width <= 0 || height <= 0)
        return 1;
    screen = GetDC(NULL);
    if (!screen)
        return 2;
    brush = CreateSolidBrush(RGB(32, 96, 192));
    if (!brush) {
        ReleaseDC(NULL, screen);
        return 3;
    }
    oldBrush = (HBRUSH)SelectObject(screen, brush);
    SetRect(&bounds, 0, 0, width, height);
    clipType = GetClipBox(screen, &clip);
    filled = oldBrush && oldBrush != (HBRUSH)HGDI_ERROR &&
             PatBlt(screen, 0, 0, width, height, PATCOPY);
    GdiFlush();
    reportBytes = _snprintf(report, sizeof(report),
        "metrics=%ld,%ld caps=%d,%d,%d clipType=%d clip=%ld,%ld,%ld,%ld patblt=%d\r\n",
        width, height, GetDeviceCaps(screen, HORZRES),
        GetDeviceCaps(screen, VERTRES), GetDeviceCaps(screen, BITSPIXEL),
        clipType, clip.left, clip.top, clip.right, clip.bottom, filled);
    if (reportBytes > 0 && reportBytes < (int)sizeof(report)) {
        reportFile = CreateFileA("C:\\nvx_gdi_fill.txt", GENERIC_WRITE, 0,
            NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (reportFile != INVALID_HANDLE_VALUE) {
            WriteFile(reportFile, report, (DWORD)reportBytes, &reported, NULL);
            CloseHandle(reportFile);
        }
    }
    if (filled)
        Sleep(2000);
    if (filled)
        filled = SaveScreenPpm(screen, width, height);
    if (oldBrush && oldBrush != (HBRUSH)HGDI_ERROR)
        SelectObject(screen, oldBrush);
    DeleteObject(brush);
    ReleaseDC(NULL, screen);
    return filled ? 0 : 4;
}
