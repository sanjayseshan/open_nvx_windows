#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0400
#endif
#include <windows.h>
#include <d3d9.h>
#if defined(NVX_XDDM_D3D9_HAL_PROBE) || defined(NVX_XP_D3D9_HAL_PROBE)
#include <ddraw.h>
#endif
#if defined(NVX_WIN98_D3D9_HAL_PROBE)
#include <ddraw.h>
#endif
#include <stdlib.h>
#include <string.h>

#define NINE_TEST_FRAMES 60
#if defined(NVX_XDDM_D3D9_HAL_PROBE) || defined(NVX_XP_D3D9_HAL_PROBE)
#define D3D9_PROBE_PREFIX "XDDM-D3D9"
#define D3D9_PROBE_TITLE "Microsoft D3D9 XDDM probe"
#elif defined(NVX_D3D9_HAL_PROBE)
#define D3D9_PROBE_PREFIX "WIN98-HAL"
#define D3D9_PROBE_TITLE "Win98 Microsoft D3D9 HAL probe"
#else
#define D3D9_PROBE_PREFIX "WIN98-NINE"
#define D3D9_PROBE_TITLE "Win98 Gallium Nine smoke"
#endif

static HANDLE serial_handle = INVALID_HANDLE_VALUE;
#if defined(NVX_XDDM_D3D9_HAL_PROBE) || defined(NVX_XP_D3D9_HAL_PROBE)
static HANDLE probe_log_handle = INVALID_HANDLE_VALUE;
#endif

static void report_text(const char *line)
{
    DWORD written;
#if defined(NVX_XDDM_D3D9_HAL_PROBE) || defined(NVX_XP_D3D9_HAL_PROBE)
    if (probe_log_handle == INVALID_HANDLE_VALUE)
        probe_log_handle = CreateFileA(
            "C:\\test_accel\\nvx_xp_d3d9_halprobe.log", GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, CREATE_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, NULL);
    if (probe_log_handle != INVALID_HANDLE_VALUE)
        WriteFile(probe_log_handle, line, lstrlenA(line), &written, NULL);
#endif
    if (serial_handle == INVALID_HANDLE_VALUE)
        serial_handle = CreateFileA("\\\\.\\COM1", GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (serial_handle != INVALID_HANDLE_VALUE)
        WriteFile(serial_handle, line, lstrlenA(line), &written, NULL);
}

static void report_hr(const char *step, HRESULT hr)
{
    char line[128];
    wsprintfA(line, "[%s] %s hr=0x%08lX\r\n", D3D9_PROBE_PREFIX, step,
        (DWORD)hr);
    report_text(line);
}

static HRESULT set_render_state(IDirect3DDevice9 *device,
    D3DRENDERSTATETYPE state, DWORD value, const char *name)
{
    HRESULT hr = IDirect3DDevice9_SetRenderState(device, state, value);
    report_hr(name, hr);
    return hr;
}

static void report_dword(const char *name, DWORD value)
{
    char line[128];
    wsprintfA(line, "[%s-CAPS] %s=0x%08lX (%lu)\r\n",
        D3D9_PROBE_PREFIX, name, (unsigned long)value, (unsigned long)value);
    report_text(line);
}

#if defined(NVX_WIN98_D3D9_HAL_PROBE) || \
    defined(NVX_XDDM_D3D9_HAL_PROBE) || defined(NVX_XP_D3D9_HAL_PROBE)
static void report_directdraw_caps(void)
{
    LPDIRECTDRAW directDraw = NULL;
    DDCAPS hardwareCaps;
    DDCAPS helCaps;
    HRESULT hr;

    hr = DirectDrawCreate(NULL, &directDraw, NULL);
    report_hr("DirectDrawCreate", hr);
    if (FAILED(hr) || !directDraw)
        return;

    ZeroMemory(&hardwareCaps, sizeof(hardwareCaps));
    ZeroMemory(&helCaps, sizeof(helCaps));
    hardwareCaps.dwSize = sizeof(hardwareCaps);
    helCaps.dwSize = sizeof(helCaps);
    hr = directDraw->lpVtbl->GetCaps(directDraw, &hardwareCaps, &helCaps);
    report_hr("DirectDrawGetCaps", hr);
    if (SUCCEEDED(hr)) {
        report_dword("dd_hal_caps", hardwareCaps.dwCaps);
        report_dword("dd_hal_caps2", hardwareCaps.dwCaps2);
        report_dword("dd_hal_surface_caps", hardwareCaps.ddsCaps.dwCaps);
        report_dword("dd_hel_caps", helCaps.dwCaps);
    }
    directDraw->lpVtbl->Release(directDraw);
}
#endif

#if defined(NVX_WIN98_D3D9_HAL_PROBE)
typedef struct _NVX_WIN98_DD_COMMAND {
    DWORD Command;
    DWORD Param1;
    DWORD Param2;
    DWORD Version;
    DWORD Reserved;
} NVX_WIN98_DD_COMMAND;

typedef struct _NVX_WIN98_DD_DRIVER_NAME {
    char Name[260];
    char EntryPoint[64];
    DWORD Context;
} NVX_WIN98_DD_DRIVER_NAME;

typedef DWORD (WINAPI *NVX_WIN98_DRIVER_INIT)(DWORD context);

static void report_dd_hal_escape(void)
{
    HDC dc = GetDC(NULL);
    NVX_WIN98_DD_COMMAND command;
    NVX_WIN98_DD_DRIVER_NAME driver;
    HMODULE module;
    FARPROC entry;
    char line[512];
    DWORD initResult;
    int result;
    if (!dc) {
        report_hr("DDGET32BITDRIVERNAME-GetDC", E_FAIL);
        return;
    }
    ZeroMemory(&command, sizeof(command));
    ZeroMemory(&driver, sizeof(driver));
    command.Command = 11; /* DDGET32BITDRIVERNAME */
    command.Version = 0x0200; /* DD_VERSION */
    result = ExtEscape(dc, 3075, sizeof(command), (LPCSTR)&command,
        sizeof(driver), (LPSTR)&driver);
    ReleaseDC(NULL, dc);
    wsprintfA(line,
        "[%s] DDGET32BITDRIVERNAME ExtEscape result=%d dll=%s entry=%s context=0x%08lX\r\n",
        D3D9_PROBE_PREFIX, result, driver.Name, driver.EntryPoint,
        (unsigned long)driver.Context);
    report_text(line);
    if (result <= 0 || !driver.Name[0] || !driver.EntryPoint[0])
        return;
    module = LoadLibraryA(driver.Name);
    report_hr("DDHAL-LoadLibrary",
        module ? S_OK : HRESULT_FROM_WIN32(GetLastError()));
    if (!module)
        return;
    entry = GetProcAddress(module, driver.EntryPoint);
    if (!entry) {
        report_hr("DDHAL-GetDriverInit", HRESULT_FROM_WIN32(GetLastError()));
        FreeLibrary(module);
        return;
    }
    initResult = ((NVX_WIN98_DRIVER_INIT)entry)(driver.Context);
    report_dword("DDHAL-DriverInit-result", initResult);
}
#endif

static void report_d3d_object_module(IDirect3D9 *d3d)
{
    MEMORY_BASIC_INFORMATION memory;
    char path[MAX_PATH];
    char line[MAX_PATH + 160];
    SIZE_T queried;
    DWORD path_length;
    ULONG_PTR method;
    method = (ULONG_PTR)d3d->lpVtbl->GetAdapterCount;
    queried = VirtualQuery((LPCVOID)method, &memory, sizeof(memory));
    if (!queried || !memory.AllocationBase) {
        report_hr("IDirect3D9-module-query-failed", E_FAIL);
        return;
    }
    path_length = GetModuleFileNameA((HMODULE)memory.AllocationBase,
        path, sizeof(path));
    if (!path_length || path_length >= sizeof(path)) {
        report_hr("IDirect3D9-module-path-failed", E_FAIL);
        return;
    }
    wsprintfA(line, "[%s] IDirect3D9_GetAdapterCount module=%s\r\n",
        D3D9_PROBE_PREFIX, path);
    report_text(line);
}

static void report_caps(IDirect3D9 *d3d)
{
    UINT adapter_count = IDirect3D9_GetAdapterCount(d3d);
    UINT adapter;

    report_dword("adapter_count", adapter_count);
    for (adapter = 0; adapter < adapter_count; ++adapter) {
        D3DADAPTER_IDENTIFIER9 identifier;
        D3DDISPLAYMODE mode;
        D3DCAPS9 caps;
        UINT modes;
        HRESULT hr;
        char step[80];
        char field[80];
        char line[768];

        ZeroMemory(&identifier, sizeof(identifier));
        hr = IDirect3D9_GetAdapterIdentifier(d3d, adapter, 0,
            &identifier);
        if (SUCCEEDED(hr)) {
            wsprintfA(line,
                "[%s] adapter[%u] description=%s driver=%s device=%s\r\n",
                D3D9_PROBE_PREFIX, adapter, identifier.Description,
                identifier.Driver, identifier.DeviceName);
            report_text(line);
        } else {
            char name[64];
            wsprintfA(name, "GetAdapterIdentifier[%u]", adapter);
            report_hr(name, hr);
        }
        modes = IDirect3D9_GetAdapterModeCount(d3d, adapter,
            D3DFMT_X8R8G8B8);
        wsprintfA(field, "adapter%u_x8r8g8b8_mode_count", adapter);
        report_dword(field, modes);

        ZeroMemory(&mode, sizeof(mode));
        hr = IDirect3D9_GetAdapterDisplayMode(d3d, adapter, &mode);
        wsprintfA(step, "GetAdapterDisplayMode[%u]", adapter);
        report_hr(step, hr);
        if (SUCCEEDED(hr)) {
            wsprintfA(field, "adapter%u_display_width", adapter);
            report_dword(field, mode.Width);
            wsprintfA(field, "adapter%u_display_height", adapter);
            report_dword(field, mode.Height);
            wsprintfA(field, "adapter%u_display_format", adapter);
            report_dword(field, mode.Format);
            wsprintfA(field, "adapter%u_display_refresh_rate", adapter);
            report_dword(field, mode.RefreshRate);
            hr = IDirect3D9_CheckDeviceType(d3d, adapter, D3DDEVTYPE_HAL,
                mode.Format, mode.Format, TRUE);
            wsprintfA(step, "CheckDeviceType-HAL-adapter%u", adapter);
            report_hr(step, hr);
        }

        ZeroMemory(&caps, sizeof(caps));
        hr = IDirect3D9_GetDeviceCaps(d3d, adapter, D3DDEVTYPE_HAL, &caps);
        wsprintfA(step, "GetDeviceCaps-HAL-adapter%u", adapter);
        report_hr(step, hr);
        if (FAILED(hr))
            continue;
        wsprintfA(field, "adapter%u_max_texture_width", adapter);
        report_dword(field, caps.MaxTextureWidth);
        wsprintfA(field, "adapter%u_max_texture_height", adapter);
        report_dword(field, caps.MaxTextureHeight);
        wsprintfA(field, "adapter%u_simultaneous_textures", adapter);
        report_dword(field, caps.MaxSimultaneousTextures);
        wsprintfA(field, "adapter%u_vertex_shader_version", adapter);
        report_dword(field, caps.VertexShaderVersion);
        wsprintfA(field, "adapter%u_pixel_shader_version", adapter);
        report_dword(field, caps.PixelShaderVersion);
        wsprintfA(field, "adapter%u_texture_caps", adapter);
        report_dword(field, caps.TextureCaps);
        wsprintfA(field, "adapter%u_texture_filter_caps", adapter);
        report_dword(field, caps.TextureFilterCaps);
        wsprintfA(field, "adapter%u_stencil_caps", adapter);
        report_dword(field, caps.StencilCaps);
    }
}

#if defined(NVX_XDDM_D3D9_HAL_PROBE) || defined(NVX_XP_D3D9_HAL_PROBE)
/* D3D9's D3DHAL mode count follows the adapter's active DirectDraw display
 * format. Query it before trying to change resolution so this diagnostic can
 * distinguish a bad/missing current mode from a missing D3DHAL callback. */
static void report_xddm_display_format(void)
{
    LPDIRECTDRAW directDraw = NULL;
    DDSURFACEDESC mode;
    HRESULT hr = DirectDrawCreate(NULL, &directDraw, NULL);
    report_hr("DirectDrawCreate-XDDM", hr);
    if (FAILED(hr) || !directDraw)
        return;
    ZeroMemory(&mode, sizeof(mode));
    mode.dwSize = sizeof(mode);
    hr = directDraw->lpVtbl->GetDisplayMode(directDraw, &mode);
    report_hr("DirectDrawGetDisplayMode-XDDM", hr);
    if (SUCCEEDED(hr)) {
        report_dword("dd_display_width", mode.dwWidth);
        report_dword("dd_display_height", mode.dwHeight);
        report_dword("dd_display_pitch", mode.lPitch);
        report_dword("dd_display_bpp", mode.ddpfPixelFormat.dwRGBBitCount);
        report_dword("dd_display_pixel_flags", mode.ddpfPixelFormat.dwFlags);
        report_dword("dd_display_red_mask", mode.ddpfPixelFormat.dwRBitMask);
        report_dword("dd_display_green_mask", mode.ddpfPixelFormat.dwGBitMask);
        report_dword("dd_display_blue_mask", mode.ddpfPixelFormat.dwBBitMask);
    }
    directDraw->lpVtbl->Release(directDraw);
}
#endif

struct vertex { float x, y, z, rhw; DWORD color; };

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show)
{
    HWND hwnd = NULL;
    IDirect3D9 *d3d = NULL;
    IDirect3DDevice9 *device = NULL;
    D3DPRESENT_PARAMETERS pp;
    struct vertex triangle[3];
    HRESULT hr;
    DWORD start_tick, elapsed;
    UINT adapter, adapter_count;
    unsigned frame;
    int result = 1;
    (void)instance; (void)previous; (void)command; (void)show;

    report_hr("begin", S_OK);
#if defined(NVX_WIN98_D3D9_HAL_PROBE) || \
    defined(NVX_XDDM_D3D9_HAL_PROBE) || defined(NVX_XP_D3D9_HAL_PROBE)
    report_directdraw_caps();
#if defined(NVX_WIN98_D3D9_HAL_PROBE)
    report_dd_hal_escape();
#endif
#endif
    d3d = Direct3DCreate9(D3D_SDK_VERSION);
    if (!d3d) { report_hr("Direct3DCreate9-NULL", E_FAIL); goto done; }
    report_hr("Direct3DCreate9", S_OK);
    report_d3d_object_module(d3d);
#if defined(NVX_D3D9_HAL_PROBE) || defined(NVX_XDDM_D3D9_HAL_PROBE) || \
    defined(NVX_XP_D3D9_HAL_PROBE)
#if defined(NVX_XDDM_D3D9_HAL_PROBE) || defined(NVX_XP_D3D9_HAL_PROBE)
    report_xddm_display_format();
#endif
#if defined(_WIN64) && (defined(NVX_XDDM_D3D9_HAL_PROBE) || \
    defined(NVX_XP_D3D9_HAL_PROBE))
    {
        static const char runtime_suffix[] =
            "\\NVX_D3D9_EXPERIMENTAL\\probe\\d3d9.dll";
        HMODULE runtime_module = GetModuleHandleA("d3d9.dll");
        char runtime_path[MAX_PATH];
        DWORD runtime_path_length;
        size_t suffix_length = sizeof(runtime_suffix) - 1U;
        if (!runtime_module) {
            report_hr("Microsoft-runtime-module-not-loaded", E_FAIL);
            goto done;
        }
        runtime_path_length = GetModuleFileNameA(runtime_module,
            runtime_path, MAX_PATH);
        if (!runtime_path_length || runtime_path_length >= MAX_PATH ||
            runtime_path_length < suffix_length ||
            lstrcmpiA(runtime_path + runtime_path_length - suffix_length,
                runtime_suffix) != 0) {
            report_hr("Microsoft-runtime-not-app-local", E_FAIL);
            goto done;
        }
        report_hr("Microsoft-runtime-app-local-loaded", S_OK);
    }
#else
    if (!GetModuleHandleA("msd3d9.dll")) {
        report_hr("Microsoft-runtime-module-not-loaded", E_FAIL);
        goto done;
    }
    report_hr("Microsoft-runtime-module-loaded", S_OK);
#endif
#endif
    report_caps(d3d);
    hwnd = CreateWindowA("STATIC", D3D9_PROBE_TITLE, WS_OVERLAPPEDWINDOW,
        30, 30, 640, 480, NULL, NULL, GetModuleHandleA(NULL), NULL);
    if (!hwnd) { report_hr("CreateWindow", HRESULT_FROM_WIN32(GetLastError())); goto done; }
    ShowWindow(hwnd, SW_SHOW);

    ZeroMemory(&pp, sizeof(pp));
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.BackBufferFormat = D3DFMT_UNKNOWN;
    pp.BackBufferWidth = 640;
    pp.BackBufferHeight = 480;
    pp.hDeviceWindow = hwnd;
    adapter_count = IDirect3D9_GetAdapterCount(d3d);
    for (adapter = 0; adapter < adapter_count; ++adapter) {
        IDirect3DDevice9 *candidate = NULL;
        D3DPRESENT_PARAMETERS adapter_pp = pp;
        char step[80];
        hr = IDirect3D9_CreateDevice(d3d, adapter, D3DDEVTYPE_HAL, hwnd,
            D3DCREATE_HARDWARE_VERTEXPROCESSING, &adapter_pp, &candidate);
        wsprintfA(step, "CreateDevice-HAL-HWVP-adapter%u", adapter);
        report_hr(step, hr);
        if (SUCCEEDED(hr) && candidate) {
            if (!device) {
                device = candidate;
                lstrcpyA(step, "selected_device_adapter");
                report_dword(step, adapter);
            } else {
                IDirect3DDevice9_Release(candidate);
            }
        }
    }
    if (!device) goto done;
#ifdef NVX_D3D9_HAL_PROBE
    if (!GetModuleHandleA("nvxdd9.dll")) {
        report_hr("NVX-D3DHAL-module-not-loaded", E_FAIL);
        goto done;
    }
    report_hr("NVX-D3DHAL-module-loaded", S_OK);
#endif

    hr = IDirect3DDevice9_SetFVF(device, D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    report_hr("SetFVF", hr);
    if (FAILED(hr)) goto done;
    triangle[0].x = 80.0f; triangle[0].y = 400.0f;
    triangle[1].x = 320.0f; triangle[1].y = 80.0f;
    triangle[2].x = 560.0f; triangle[2].y = 400.0f;
    triangle[0].z = triangle[1].z = triangle[2].z = 0.5f;
    triangle[0].rhw = triangle[1].rhw = triangle[2].rhw = 1.0f;
    triangle[0].color = 0xffff4040; triangle[1].color = 0xff40ff40;
    triangle[2].color = 0xff4040ff;
    hr = set_render_state(device, D3DRS_CULLMODE, D3DCULL_NONE,
        "SetRenderState-CULLMODE");
    if (FAILED(hr)) goto done;
    hr = set_render_state(device, D3DRS_ZENABLE, FALSE,
        "SetRenderState-ZENABLE");
    if (FAILED(hr)) goto done;
    hr = set_render_state(device, D3DRS_LIGHTING, FALSE,
        "SetRenderState-LIGHTING");
    if (FAILED(hr)) goto done;
    hr = set_render_state(device, D3DRS_SCISSORTESTENABLE, FALSE,
        "SetRenderState-SCISSORTESTENABLE");
    if (FAILED(hr)) goto done;

    report_hr("Frame-loop-begin", S_OK);
    start_tick = GetTickCount();
    for (frame = 0; frame < NINE_TEST_FRAMES; ++frame) {
        BYTE red = (BYTE)((frame * 4) & 0xff);
        D3DCOLOR clear = D3DCOLOR_XRGB(red, 32, 255 - red);

        hr = IDirect3DDevice9_Clear(device, 0, NULL, D3DCLEAR_TARGET,
            clear, 1.0f, 0);
        if (FAILED(hr)) { report_hr("Frame-Clear", hr); goto done; }
        hr = IDirect3DDevice9_BeginScene(device);
        if (FAILED(hr)) { report_hr("Frame-BeginScene", hr); goto done; }
        hr = IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLELIST, 1,
            triangle, sizeof(triangle[0]));
        if (FAILED(hr)) { report_hr("Frame-DrawPrimitiveUP-triangle", hr); goto done; }
        hr = IDirect3DDevice9_EndScene(device);
        if (FAILED(hr)) { report_hr("Frame-EndScene", hr); goto done; }
        hr = IDirect3DDevice9_Present(device, NULL, NULL, NULL, NULL);
        if (FAILED(hr)) { report_hr("Frame-Present", hr); goto done; }

        if ((frame + 1) % 10 == 0 || frame + 1 == NINE_TEST_FRAMES) {
            char line[96];
            wsprintfA(line, "[%s] frames=%u/%u elapsed_ms=%lu\r\n",
                D3D9_PROBE_PREFIX, frame + 1, NINE_TEST_FRAMES,
                (unsigned long)(GetTickCount() - start_tick));
            report_text(line);
        }
    }
    elapsed = GetTickCount() - start_tick;
    if (!elapsed) elapsed = 1;
    {
        char line[128];
        wsprintfA(line, "[%s] RESULT frames=%u elapsed_ms=%lu fps=%lu\r\n",
            D3D9_PROBE_PREFIX, NINE_TEST_FRAMES, (unsigned long)elapsed,
            (unsigned long)((NINE_TEST_FRAMES * 1000UL) / elapsed));
        report_text(line);
    }
    report_hr("PASS-D3D9-60-frame-triangle", S_OK);
    result = 0;

done:
    if (device) IDirect3DDevice9_Release(device);
    if (d3d) IDirect3D9_Release(d3d);
    if (hwnd) DestroyWindow(hwnd);
    if (serial_handle != INVALID_HANDLE_VALUE) {
        CloseHandle(serial_handle);
        serial_handle = INVALID_HANDLE_VALUE;
    }
    return result;
}
