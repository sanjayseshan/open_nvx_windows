/* NT4 diagnostic: after a delay, save the GDI view of the screen to a BMP and
 * list top-level windows. Usage: nt4_shot <seconds> <out.bmp> <windows.txt> */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>

static FILE *g_list;
static BOOL CALLBACK enum_cb(HWND h, LPARAM l)
{
    char cls[64] = "", title[96] = "";
    RECT r;
    GetClassNameA(h, cls, sizeof cls);
    GetWindowTextA(h, title, sizeof title);
    GetWindowRect(h, &r);
    fprintf(g_list, "%08lx vis=%d %-24s [%ld,%ld %ld,%ld] \"%s\"\n", (unsigned long)h,
            IsWindowVisible(h) ? 1 : 0, cls, r.left, r.top, r.right, r.bottom, title);
    return TRUE;
}

static void dump_metrics(FILE *out)
{
    FILE *save = g_list;
    g_list = out;
    {
        HDC dc0 = GetDC(NULL);
        fprintf(out, "screen %dx%d bpp=%d\n", GetSystemMetrics(SM_CXSCREEN),
                GetSystemMetrics(SM_CYSCREEN), GetDeviceCaps(dc0, BITSPIXEL));
    }
        {
            HDC dc = GetDC(NULL);
            TEXTMETRICA tm;
            RECT wa;
            GetTextMetricsA(dc, &tm);
            SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0);
            fprintf(out, "logpixels=%d,%d size=%dx%dmm tmHeight=%ld tmAveCharWidth=%ld "
                    "cyCaption=%d cyMenu=%d workarea=%ld,%ld,%ld,%ld\n",
                    GetDeviceCaps(dc, LOGPIXELSX), GetDeviceCaps(dc, LOGPIXELSY),
                    GetDeviceCaps(dc, HORZSIZE), GetDeviceCaps(dc, VERTSIZE),
                    tm.tmHeight, tm.tmAveCharWidth, GetSystemMetrics(SM_CYCAPTION),
                    GetSystemMetrics(SM_CYMENU), wa.left, wa.top, wa.right, wa.bottom);
        }
        {
            int i;
            HDC dc = GetDC(NULL);
            NONCLIENTMETRICSA ncm;
            LOGFONTA lf;
            HFONT hf;
            fprintf(out, "SM:");
            for (i = 0; i < 76; i++) fprintf(out, " %d=%d", i, GetSystemMetrics(i));
            fprintf(out, "\n");
            ZeroMemory(&ncm, sizeof ncm);
            ncm.cbSize = sizeof ncm;
            if (SystemParametersInfoA(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0))
                fprintf(out, "ncm border=%d capW=%d capH=%d scW=%d scH=%d menuW=%d menuH=%d capfont h=%ld w=%ld face=%s menufont h=%ld msgfont h=%ld\n",
                        ncm.iBorderWidth, ncm.iCaptionWidth, ncm.iCaptionHeight, ncm.iScrollWidth,
                        ncm.iScrollHeight, ncm.iMenuWidth, ncm.iMenuHeight, ncm.lfCaptionFont.lfHeight,
                        ncm.lfCaptionFont.lfWidth, ncm.lfCaptionFont.lfFaceName,
                        ncm.lfMenuFont.lfHeight, ncm.lfMessageFont.lfHeight);
            else fprintf(out, "ncm query failed %lu\n", GetLastError());
            hf = GetStockObject(DEFAULT_GUI_FONT);
            if (GetObjectA(hf, sizeof lf, &lf))
                fprintf(out, "guifont h=%ld w=%ld face=%s\n", lf.lfHeight, lf.lfWidth, lf.lfFaceName);
            {
                SIZE ext = {0, 0}, ext2 = {0, 0};
                HDC mem = CreateCompatibleDC(dc);
                INT cw = 0;
                static const char abc[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
                GetTextExtentPoint32A(dc, abc, 52, &ext);
                GetTextExtentPoint32A(mem, abc, 52, &ext2);
                GetCharWidthA(dc, 'x', 'x', &cw);
                fprintf(out, "textext screen=%ld,%ld memdc=%ld,%ld charw(x)=%d rastercaps=0x%x textcaps=0x%x clipcaps=0x%x mapmode=%d\n",
                        ext.cx, ext.cy, ext2.cx, ext2.cy, cw, GetDeviceCaps(dc, RASTERCAPS),
                        GetDeviceCaps(dc, TEXTCAPS), GetDeviceCaps(dc, CLIPCAPS), GetMapMode(dc));
                DeleteDC(mem);
            }
            fprintf(out, "caps: tech=%d horzres=%d vertres=%d bitspixel=%d planes=%d numcolors=%d aspectx=%d aspecty=%d aspectxy=%d sizepalette=%d numreserved=%d\n",
                    GetDeviceCaps(dc, TECHNOLOGY), GetDeviceCaps(dc, HORZRES), GetDeviceCaps(dc, VERTRES),
                    GetDeviceCaps(dc, BITSPIXEL), GetDeviceCaps(dc, PLANES), GetDeviceCaps(dc, NUMCOLORS),
                    GetDeviceCaps(dc, ASPECTX), GetDeviceCaps(dc, ASPECTY), GetDeviceCaps(dc, ASPECTXY),
                    GetDeviceCaps(dc, SIZEPALETTE), GetDeviceCaps(dc, NUMRESERVED));
        }
    g_list = save;
}

int main(int argc, char **argv)
{
    int secs = argc > 1 ? atoi(argv[1]) : 30;
    const char *bmp = argc > 2 ? argv[2] : "C:\\shot.bmp";
    const char *lst = argc > 3 ? argv[3] : "C:\\windows.txt";
    HDC sdc, mdc;
    HBITMAP hb;
    BITMAPINFO bi;
    int w, h;
    void *bits = NULL;
    FILE *f;
    BITMAPFILEHEADER fh;

    Sleep((DWORD)secs * 1000);
    g_list = fopen(lst, "w");
    if (g_list) {
        dump_metrics(g_list);
        EnumWindows(enum_cb, 0);
        fclose(g_list);
    }
    sdc = GetDC(NULL);
    w = GetSystemMetrics(SM_CXSCREEN);
    h = GetSystemMetrics(SM_CYSCREEN);
    mdc = CreateCompatibleDC(sdc);
    ZeroMemory(&bi, sizeof bi);
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    hb = CreateDIBSection(sdc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!hb || !bits) return 2;
    SelectObject(mdc, hb);
    BitBlt(mdc, 0, 0, w, h, sdc, 0, 0, SRCCOPY);
    f = fopen(bmp, "wb");
    if (!f) return 3;
    ZeroMemory(&fh, sizeof fh);
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof fh + sizeof bi.bmiHeader;
    fh.bfSize = fh.bfOffBits + (DWORD)w * h * 4;
    fwrite(&fh, sizeof fh, 1, f);
    fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f);
    fwrite(bits, 4, (size_t)w * h, f);
    fclose(f);
    {
        static const int modes[][2] = {{1024, 768}, {800, 600}};
        int m;
        for (m = 0; m < 2; m++) {
            DEVMODEA dm;
            LONG r;
            FILE *o;
            ZeroMemory(&dm, sizeof dm);
            dm.dmSize = sizeof dm;
            dm.dmPelsWidth = modes[m][0];
            dm.dmPelsHeight = modes[m][1];
            dm.dmBitsPerPel = 32;
            dm.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_BITSPERPEL;
            r = ChangeDisplaySettingsA(&dm, 0);
            Sleep(8000);
            o = fopen(lst, "a");
            if (o) {
                fprintf(o, "=== after ChangeDisplaySettings %dx%d result=%ld ===\n", modes[m][0], modes[m][1], (long)r);
                dump_metrics(o);
                fclose(o);
            }
        }
    }
    return 0;
}
