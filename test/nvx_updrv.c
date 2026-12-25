/* nvx_updrv.exe <inf> <hwid> : bind a driver to a PnP device non-interactively
 * (UpdateDriverForPlugAndPlayDevices from newdev.dll). Used by VM test harnesses
 * to avoid the Found New Hardware wizard. Exit 0 on success, prints the result. */
#include <windows.h>
#include <stdio.h>
typedef BOOL (WINAPI *PFN_UPD)(HWND, LPCSTR, LPCSTR, DWORD, PBOOL);
int main(int argc, char **argv)
{
    HMODULE m = LoadLibraryA("newdev.dll");
    PFN_UPD fn;
    BOOL reboot = FALSE, ok;
    if (argc < 3) { printf("usage: nvx_updrv <inf> <hwid>\n"); return 2; }
    if (!m) { printf("no newdev.dll\n"); return 3; }
    fn = (PFN_UPD)GetProcAddress(m, "UpdateDriverForPlugAndPlayDevicesA");
    if (!fn) { printf("no UpdateDriverForPlugAndPlayDevicesA\n"); return 4; }
    ok = fn(NULL, argv[2], argv[1], 1 /* INSTALLFLAG_FORCE */, &reboot);
    printf("UpdateDriver ok=%d err=%lu reboot=%d\n", ok, ok ? 0 : GetLastError(), reboot);
    return ok ? 0 : 1;
}
