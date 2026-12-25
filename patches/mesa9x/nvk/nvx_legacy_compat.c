/*
 * Win9x / NT 4.0 import compatibility for the NVK ICD (x86-9x flavour of
 * build/build_nvk_win.sh). rust9x's std and Mesa's XP-era C code import a few
 * kernel32/user32 APIs that Windows 95/98/Me and NT 4.0 do not export. Each
 * function below first looks the real export up at run time (so XP and later
 * keep using the native API) and falls back to a minimal substitute otherwise.
 * Same import-pointer technique as src_nt4/nvx_nt4_user_compat.c.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define NVX_STD(name, bytes, impl) \
    void *nvx_legacy_imp_##name __asm__("__imp__" #name "@" #bytes) = (void *)(impl); \
    __asm__(".text\n.globl _" #name "@" #bytes "\n_" #name "@" #bytes ":\n\tjmp *__imp__" #name "@" #bytes "\n")

static FARPROC nvx_real(const char *dll, const char *fn)
{
    HMODULE m = GetModuleHandleA(dll);
    return m ? GetProcAddress(m, fn) : NULL;
}

/* No vectored exception handling before XP: hand back a dummy handle. The ICD
 * does not rely on VEH for correctness (it only installs crash diagnostics). */
static PVOID WINAPI legacy_AddVEH(ULONG first, PVOID handler)
{
    PVOID (WINAPI *real)(ULONG, PVOID) = (void *)nvx_real("kernel32.dll", "AddVectoredExceptionHandler");
    return real ? real(first, handler) : (PVOID)(ULONG_PTR)1;
}
static ULONG WINAPI legacy_RemoveVEH(PVOID h)
{
    ULONG (WINAPI *real)(PVOID) = (void *)nvx_real("kernel32.dll", "RemoveVectoredExceptionHandler");
    return real ? real(h) : 1;
}
static HWND WINAPI legacy_GetConsoleWindow(void)
{
    HWND (WINAPI *real)(void) = (void *)nvx_real("kernel32.dll", "GetConsoleWindow");
    return real ? real() : NULL;
}
static BOOL WINAPI legacy_IsDebuggerPresent(void)
{
    BOOL (WINAPI *real)(void) = (void *)nvx_real("kernel32.dll", "IsDebuggerPresent");
    return real ? real() : FALSE;
}
static BOOL WINAPI legacy_SwitchToThread(void)
{
    BOOL (WINAPI *real)(void) = (void *)nvx_real("kernel32.dll", "SwitchToThread");
    if (real)
        return real();
    Sleep(0);
    return TRUE;
}
static BOOL WINAPI legacy_GetProcessAffinityMask(HANDLE p, PDWORD_PTR proc, PDWORD_PTR sys)
{
    BOOL (WINAPI *real)(HANDLE, PDWORD_PTR, PDWORD_PTR) = (void *)nvx_real("kernel32.dll", "GetProcessAffinityMask");
    if (real)
        return real(p, proc, sys);
    if (proc) *proc = 1;   /* Win9x is single-processor */
    if (sys) *sys = 1;
    return TRUE;
}

typedef struct {
    DWORD dwLength, dwMemoryLoad;
    DWORDLONG ullTotalPhys, ullAvailPhys, ullTotalPageFile, ullAvailPageFile, ullTotalVirtual, ullAvailVirtual, ullAvailExtendedVirtual;
} LEGACY_MEMSTATUSEX;
static BOOL WINAPI legacy_GlobalMemoryStatusEx(LEGACY_MEMSTATUSEX *s)
{
    BOOL (WINAPI *real)(LEGACY_MEMSTATUSEX *) = (void *)nvx_real("kernel32.dll", "GlobalMemoryStatusEx");
    MEMORYSTATUS m;
    if (real)
        return real(s);
    m.dwLength = sizeof(m);
    GlobalMemoryStatus(&m);
    s->dwMemoryLoad = m.dwMemoryLoad;
    s->ullTotalPhys = m.dwTotalPhys;   s->ullAvailPhys = m.dwAvailPhys;
    s->ullTotalPageFile = m.dwTotalPageFile; s->ullAvailPageFile = m.dwAvailPageFile;
    s->ullTotalVirtual = m.dwTotalVirtual;   s->ullAvailVirtual = m.dwAvailVirtual;
    s->ullAvailExtendedVirtual = 0;
    return TRUE;
}

/* user32 multi-monitor: NT 4.0 lacks it; one primary monitor is all NVX supports there. */
typedef struct { DWORD cbSize; RECT rcMonitor, rcWork; DWORD dwFlags; } LEGACY_MONINFO;
static HMONITOR WINAPI legacy_MonitorFromWindow(HWND w, DWORD fl)
{
    HMONITOR (WINAPI *real)(HWND, DWORD) = (void *)nvx_real("user32.dll", "MonitorFromWindow");
    return real ? real(w, fl) : (HMONITOR)(ULONG_PTR)1;
}
static BOOL WINAPI legacy_GetMonitorInfoA(HMONITOR m, LEGACY_MONINFO *mi)
{
    BOOL (WINAPI *real)(HMONITOR, LEGACY_MONINFO *) = (void *)nvx_real("user32.dll", "GetMonitorInfoA");
    if (real)
        return real(m, mi);
    mi->rcMonitor.left = mi->rcMonitor.top = 0;
    mi->rcMonitor.right = GetSystemMetrics(SM_CXSCREEN);
    mi->rcMonitor.bottom = GetSystemMetrics(SM_CYSCREEN);
    mi->rcWork = mi->rcMonitor;
    mi->dwFlags = 1; /* MONITORINFOF_PRIMARY */
    return TRUE;
}

NVX_STD(AddVectoredExceptionHandler, 8, legacy_AddVEH);
NVX_STD(RemoveVectoredExceptionHandler, 4, legacy_RemoveVEH);
NVX_STD(GetConsoleWindow, 0, legacy_GetConsoleWindow);
NVX_STD(IsDebuggerPresent, 0, legacy_IsDebuggerPresent);
NVX_STD(SwitchToThread, 0, legacy_SwitchToThread);
NVX_STD(GetProcessAffinityMask, 12, legacy_GetProcessAffinityMask);
NVX_STD(GlobalMemoryStatusEx, 4, legacy_GlobalMemoryStatusEx);
NVX_STD(MonitorFromWindow, 8, legacy_MonitorFromWindow);
NVX_STD(GetMonitorInfoA, 8, legacy_GetMonitorInfoA);
