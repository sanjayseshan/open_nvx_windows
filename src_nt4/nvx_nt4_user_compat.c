/*
 * NT 4.0 user-mode import compatibility for the NVX Mesa ICD and Nine DLLs.
 *
 * NT4's kernel32/user32/msvcrt lack a handful of APIs the XP-era Mesa build
 * imports. Linking this object into the DLL resolves those imports locally:
 * each function first looks the real export up at run time (so the same
 * binary still uses the native API on XP/2000) and only falls back to a
 * minimal substitute when it is absent. Build: i686-w64-mingw32-gcc -c.
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0400
#include <windows.h>
#include <tlhelp32.h>
#include <stdlib.h>
#include <string.h>

/* Bind a function to both its import-pointer and direct-call symbol names
 * so dllimport and plain references resolve to the local definition. */
#define NVX_STD(name, bytes, impl) \
    void *nvx_imp_##name __asm__("__imp__" #name "@" #bytes) = (void *)(impl); \
    __asm__(".text\n.globl _" #name "@" #bytes "\n_" #name "@" #bytes ":\n\tjmp *__imp__" #name "@" #bytes "\n")
#define NVX_CDECL(name, impl) \
    void *nvx_imp_##name __asm__("__imp__" #name) = (void *)(impl); \
    __asm__(".text\n.globl _" #name "\n_" #name ":\n\tjmp *__imp__" #name "\n")

static FARPROC nvx_real(const char *dll, const char *fn)
{
    HMODULE m = GetModuleHandleA(dll);
    return m ? GetProcAddress(m, fn) : NULL;
}

/* ---- kernel32 ---- */
static PVOID WINAPI nt4_AddVEH(ULONG first, PVOID handler)
{
    typedef PVOID (WINAPI *fn_t)(ULONG, PVOID);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "AddVectoredExceptionHandler");
    /* No vectored handlers on NT4: return a non-NULL cookie, handler unused. */
    return f ? f(first, handler) : (PVOID)(ULONG_PTR)1;
}
static ULONG WINAPI nt4_RemoveVEH(PVOID h)
{
    typedef ULONG (WINAPI *fn_t)(PVOID);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "RemoveVectoredExceptionHandler");
    return f ? f(h) : 1;
}
static HANDLE WINAPI nt4_Toolhelp(DWORD flags, DWORD pid)
{
    typedef HANDLE (WINAPI *fn_t)(DWORD, DWORD);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "CreateToolhelp32Snapshot");
    if (f) return f(flags, pid);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return INVALID_HANDLE_VALUE;
}
static BOOL WINAPI nt4_Thread32First(HANDLE h, LPTHREADENTRY32 te)
{
    typedef BOOL (WINAPI *fn_t)(HANDLE, LPTHREADENTRY32);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "Thread32First");
    return f ? f(h, te) : FALSE;
}
static BOOL WINAPI nt4_Thread32Next(HANDLE h, LPTHREADENTRY32 te)
{
    typedef BOOL (WINAPI *fn_t)(HANDLE, LPTHREADENTRY32);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "Thread32Next");
    return f ? f(h, te) : FALSE;
}
static HWND WINAPI nt4_GetConsoleWindow(void)
{
    typedef HWND (WINAPI *fn_t)(void);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "GetConsoleWindow");
    return f ? f() : NULL;
}
static BOOL WINAPI nt4_GetModuleHandleExW(DWORD flags, LPCWSTR name, HMODULE *out)
{
    typedef BOOL (WINAPI *fn_t)(DWORD, LPCWSTR, HMODULE *);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "GetModuleHandleExW");
    if (f) return f(flags, name, out);
    if (!out) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    if (flags & 0x4) { /* FROM_ADDRESS */
        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(name, &mbi, sizeof mbi)) return FALSE;
        *out = (HMODULE)mbi.AllocationBase;
        return *out != NULL;
    }
    *out = GetModuleHandleW(name);
    return *out != NULL;
}
typedef struct { DWORD dwLength, dwMemoryLoad; DWORDLONG ullTotalPhys, ullAvailPhys,
    ullTotalPageFile, ullAvailPageFile, ullTotalVirtual, ullAvailVirtual,
    ullAvailExtendedVirtual; } NT4_MEMSTATUSEX;
static BOOL WINAPI nt4_GlobalMemoryStatusEx(NT4_MEMSTATUSEX *s)
{
    typedef BOOL (WINAPI *fn_t)(NT4_MEMSTATUSEX *);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "GlobalMemoryStatusEx");
    if (f) return f(s);
    MEMORYSTATUS m; m.dwLength = sizeof m;
    GlobalMemoryStatus(&m);
    s->dwMemoryLoad = m.dwMemoryLoad;
    s->ullTotalPhys = m.dwTotalPhys;       s->ullAvailPhys = m.dwAvailPhys;
    s->ullTotalPageFile = m.dwTotalPageFile; s->ullAvailPageFile = m.dwAvailPageFile;
    s->ullTotalVirtual = m.dwTotalVirtual;  s->ullAvailVirtual = m.dwAvailVirtual;
    s->ullAvailExtendedVirtual = 0;
    return TRUE;
}
static BOOL WINAPI nt4_Module32First(HANDLE h, LPMODULEENTRY32 me)
{
    typedef BOOL (WINAPI *fn_t)(HANDLE, LPMODULEENTRY32);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "Module32First");
    return f ? f(h, me) : FALSE;
}
static BOOL WINAPI nt4_Module32Next(HANDLE h, LPMODULEENTRY32 me)
{
    typedef BOOL (WINAPI *fn_t)(HANDLE, LPMODULEENTRY32);
    fn_t f = (fn_t)nvx_real("kernel32.dll", "Module32Next");
    return f ? f(h, me) : FALSE;
}
NVX_STD(AddVectoredExceptionHandler, 8, nt4_AddVEH);
NVX_STD(Module32First, 8, nt4_Module32First);
NVX_STD(Module32Next, 8, nt4_Module32Next);
NVX_STD(RemoveVectoredExceptionHandler, 4, nt4_RemoveVEH);
NVX_STD(CreateToolhelp32Snapshot, 8, nt4_Toolhelp);
NVX_STD(Thread32First, 8, nt4_Thread32First);
NVX_STD(Thread32Next, 8, nt4_Thread32Next);
NVX_STD(GetConsoleWindow, 0, nt4_GetConsoleWindow);
NVX_STD(GetModuleHandleExW, 12, nt4_GetModuleHandleExW);
NVX_STD(GlobalMemoryStatusEx, 4, nt4_GlobalMemoryStatusEx);

/* ---- user32: single-monitor fallbacks ---- */
typedef struct { DWORD cbSize; RECT rcMonitor, rcWork; DWORD dwFlags; } NT4_MONINFO;
#define NT4_PRIMARY ((HMONITOR)(ULONG_PTR)1)
static HMONITOR WINAPI nt4_MonitorFromWindow(HWND w, DWORD fl)
{
    typedef HMONITOR (WINAPI *fn_t)(HWND, DWORD);
    fn_t f = (fn_t)nvx_real("user32.dll", "MonitorFromWindow");
    return f ? f(w, fl) : NT4_PRIMARY;
}
static HMONITOR WINAPI nt4_MonitorFromPoint(LONG x, LONG y, DWORD fl)
{
    typedef HMONITOR (WINAPI *fn_t)(POINT, DWORD);
    fn_t f = (fn_t)nvx_real("user32.dll", "MonitorFromPoint");
    POINT p; p.x = x; p.y = y;
    return f ? f(p, fl) : NT4_PRIMARY;
}
static BOOL WINAPI nt4_GetMonitorInfoA(HMONITOR m, NT4_MONINFO *mi)
{
    typedef BOOL (WINAPI *fn_t)(HMONITOR, NT4_MONINFO *);
    fn_t f = (fn_t)nvx_real("user32.dll", "GetMonitorInfoA");
    RECT work;
    if (f && m != NT4_PRIMARY) return f(m, mi);
    if (!mi || mi->cbSize < sizeof(DWORD) + 2 * sizeof(RECT) + sizeof(DWORD)) return FALSE;
    mi->rcMonitor.left = 0; mi->rcMonitor.top = 0;
    mi->rcMonitor.right = GetSystemMetrics(SM_CXSCREEN);
    mi->rcMonitor.bottom = GetSystemMetrics(SM_CYSCREEN);
    mi->rcWork = mi->rcMonitor;
    if (SystemParametersInfoA(SPI_GETWORKAREA, 0, &work, 0)) mi->rcWork = work;
    mi->dwFlags = 1; /* MONITORINFOF_PRIMARY */
    return TRUE;
}
static BOOL WINAPI nt4_EnumDisplaySettingsExA(LPCSTR dev, DWORD mode, DEVMODEA *dm, DWORD fl)
{
    typedef BOOL (WINAPI *fn_t)(LPCSTR, DWORD, DEVMODEA *, DWORD);
    fn_t f = (fn_t)nvx_real("user32.dll", "EnumDisplaySettingsExA");
    return f ? f(dev, mode, dm, fl) : EnumDisplaySettingsA(dev, mode, dm);
}
typedef BOOL (CALLBACK *NT4_MONENUMPROC)(HMONITOR, HDC, LPRECT, LPARAM);
static BOOL WINAPI nt4_EnumDisplayMonitors(HDC dc, LPCRECT clip, NT4_MONENUMPROC cb, LPARAM data)
{
    typedef BOOL (WINAPI *fn_t)(HDC, LPCRECT, NT4_MONENUMPROC, LPARAM);
    fn_t f = (fn_t)nvx_real("user32.dll", "EnumDisplayMonitors");
    RECT r;
    if (f) return f(dc, clip, cb, data);
    if (!cb) return FALSE;
    r.left = 0; r.top = 0;
    r.right = GetSystemMetrics(SM_CXSCREEN);
    r.bottom = GetSystemMetrics(SM_CYSCREEN);
    cb(NT4_PRIMARY, dc, &r, data);
    return TRUE;
}
NVX_STD(EnumDisplayMonitors, 16, nt4_EnumDisplayMonitors);
NVX_STD(MonitorFromWindow, 8, nt4_MonitorFromWindow);
NVX_STD(MonitorFromPoint, 12, nt4_MonitorFromPoint);
NVX_STD(GetMonitorInfoA, 8, nt4_GetMonitorInfoA);
NVX_STD(EnumDisplaySettingsExA, 16, nt4_EnumDisplaySettingsExA);

/* ---- msvcrt: NT4's CRT has no _aligned_* ---- */
typedef struct { void *base; size_t size; } nt4_ahdr;
static void *nt4_aligned_malloc(size_t size, size_t align)
{
    char *raw, *p;
    if (align < sizeof(void *)) align = sizeof(void *);
    if (align & (align - 1)) return NULL;
    raw = (char *)malloc(size + align + sizeof(nt4_ahdr));
    if (!raw) return NULL;
    p = (char *)(((ULONG_PTR)raw + sizeof(nt4_ahdr) + align - 1) & ~(ULONG_PTR)(align - 1));
    ((nt4_ahdr *)p)[-1].base = raw;
    ((nt4_ahdr *)p)[-1].size = size;
    return p;
}
static void nt4_aligned_free(void *p)
{
    if (p) free(((nt4_ahdr *)p)[-1].base);
}
static void *nt4_aligned_realloc(void *p, size_t size, size_t align)
{
    void *n;
    size_t old;
    if (!p) return nt4_aligned_malloc(size, align);
    if (!size) { nt4_aligned_free(p); return NULL; }
    old = ((nt4_ahdr *)p)[-1].size;
    n = nt4_aligned_malloc(size, align);
    if (!n) return NULL;
    memcpy(n, p, old < size ? old : size);
    nt4_aligned_free(p);
    return n;
}
NVX_CDECL(_aligned_malloc, nt4_aligned_malloc);
NVX_CDECL(_aligned_free, nt4_aligned_free);
NVX_CDECL(_aligned_realloc, nt4_aligned_realloc);

/* ---- NT4 opengl32 swap routing (ICD only) ----
 * XP opengl32 presents a driver pixel format by calling the ICD's
 * DrvSwapBuffers, which is where Mesa presents. NT4 opengl32 has no such
 * call: it swaps driver formats through GDI32!GdiSwapBuffers, i.e. the
 * display driver, which never sees Mesa's back buffer. When the ICD is
 * loaded on NT4, point opengl32's GdiSwapBuffers import at the ICD's own
 * DrvSwapBuffers. Nine links this file too; it exports no DrvSwapBuffers
 * and is left alone. */
static HMODULE nvx_self_module(void)
{
    MEMORY_BASIC_INFORMATION mbi;
    if (!VirtualQuery((void *)nvx_self_module, &mbi, sizeof(mbi)))
        return NULL;
    return (HMODULE)mbi.AllocationBase;
}

static int nvx_patch_import(HMODULE module, const char *dll, const char *fn,
                            void *replacement)
{
    BYTE *base = (BYTE *)module;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    IMAGE_NT_HEADERS *nt;
    IMAGE_DATA_DIRECTORY *dir;
    IMAGE_IMPORT_DESCRIPTOR *imp;
    if (!module || dos->e_magic != IMAGE_DOS_SIGNATURE)
        return 0;
    nt = (IMAGE_NT_HEADERS *)(base + dos->e_lfanew);
    dir = &nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir->VirtualAddress)
        return 0;
    for (imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir->VirtualAddress);
         imp->Name; imp++) {
        IMAGE_THUNK_DATA *names, *iat;
        if (lstrcmpiA((const char *)(base + imp->Name), dll))
            continue;
        if (!imp->OriginalFirstThunk)
            return 0; /* bound without a name table: cannot match by name */
        names = (IMAGE_THUNK_DATA *)(base + imp->OriginalFirstThunk);
        iat = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; names++, iat++) {
            IMAGE_IMPORT_BY_NAME *byName;
            DWORD old;
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal))
                continue;
            byName = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (strcmp((const char *)byName->Name, fn))
                continue;
            if (!VirtualProtect(&iat->u1.Function, sizeof(iat->u1.Function),
                                PAGE_READWRITE, &old))
                return 0;
            iat->u1.Function = (ULONG_PTR)replacement;
            VirtualProtect(&iat->u1.Function, sizeof(iat->u1.Function), old,
                           &old);
            return 1;
        }
    }
    return 0;
}

__attribute__((constructor)) static void nvx_nt4_route_swap(void)
{
    OSVERSIONINFOA v;
    FARPROC swap;
    memset(&v, 0, sizeof(v));
    v.dwOSVersionInfoSize = sizeof(v);
    if (!GetVersionExA(&v) || v.dwPlatformId != VER_PLATFORM_WIN32_NT ||
        v.dwMajorVersion != 4)
        return;
    swap = GetProcAddress(nvx_self_module(), "DrvSwapBuffers");
    if (!swap)
        return;
    if (!nvx_patch_import(GetModuleHandleA("opengl32.dll"), "gdi32.dll",
                          "GdiSwapBuffers", (void *)swap))
        OutputDebugStringA("NVX: NT4 GdiSwapBuffers routing not installed\n");
}
