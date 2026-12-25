/*
 * Experimental XPDM D3D9 broker worker.
 *
 * This is deliberately not part of the normal build or package path. It owns
 * the one registered broker queue and services the experimental XP D3D9
 * context and target-clear path through mesa99.dll.
 */
#define COBJMACROS
#define DIRECT3D_VERSION 0x0900
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wingdi.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <d3d9.h>
#include <stdint.h>
#include <stdio.h>

#include "nvx_xpdm_d3d9_broker.h"
#include "../../src_shared/nvx_nine_com.h"
#include "../../src_shared/nvx_d3d9_legacy_fvf.h"
#include "../../src_driver/nvx_3d_abi.h"

#ifndef OPENGL_GETINFO
#define OPENGL_GETINFO 4353U
#endif

typedef IDirect3D9 *(WINAPI *PFN_DIRECT3DCREATE9)(UINT);

typedef struct NVX_WORKER_CONTEXT {
    uint32_t Id;
    IDirect3DDevice9 *Device;
    IDirect3DSurface9 *TargetSurface;
    IDirect3DSurface9 *Readback;
    uint32_t Width;
    uint32_t Height;
    uint32_t Format;
    uint32_t TargetToken;
    uint32_t DepthEnabled;
    struct {
        uint32_t Token;
        IDirect3DTexture9 *Texture;
    } Textures[32];
} NVX_WORKER_CONTEXT;

#define NVX_WORKER_CONTEXTS 64U
#define NVX_D3DFMT_X8R8G8B8 NVX_D3D9_LEGACY_FORMAT_X8R8G8B8
#define NVX_D3DFMT_R5G6B5 NVX_D3D9_LEGACY_FORMAT_R5G6B5
#define NVX_D3DFMT_A8R8G8B8 NVX_D3D9_LEGACY_FORMAT_A8R8G8B8
#define NVX_DP2OP_RENDERSTATE 8U
#define NVX_DP2OP_TEXTURESTAGESTATE 25U
#define NVX_DP2OP_LINELIST 15U
#define NVX_DP2OP_LINESTRIP 16U
#define NVX_DP2OP_INDEXEDLINELIST 2U
#define NVX_DP2OP_POINTS 1U
#define NVX_DP2OP_TRIANGLELIST 18U
#define NVX_DP2OP_INDEXEDTRIANGLELIST 3U
#define NVX_DP2OP_TRIANGLESTRIP 19U
#define NVX_DP2OP_INDEXEDTRIANGLESTRIP 20U
#define NVX_DP2OP_TRIANGLEFAN 21U
#define NVX_DP2OP_INDEXEDTRIANGLEFAN 22U
#define NVX_DP2OP_INDEXEDTRIANGLELIST2 26U
#define NVX_DP2OP_VIEWPORTINFO 28U
#define NVX_DP2OP_CLEAR 42U
typedef struct NVX_DP2_COMMAND {
    uint8_t Command;
    uint8_t Reserved;
    uint16_t Count;
} NVX_DP2_COMMAND;
typedef struct NVX_DP2_RENDER_STATE {
    uint32_t State;
    uint32_t Value;
} NVX_DP2_RENDER_STATE;
typedef struct NVX_DP2_TEXTURE_STAGE_STATE {
    uint16_t Stage;
    uint16_t State;
    uint32_t Value;
} NVX_DP2_TEXTURE_STAGE_STATE;
typedef struct NVX_DP2_TRIANGLE_LIST {
    uint16_t StartVertex;
} NVX_DP2_TRIANGLE_LIST;
typedef struct NVX_DP2_INDEXED_TRIANGLE_LIST {
    uint16_t V1, V2, V3, Flags;
} NVX_DP2_INDEXED_TRIANGLE_LIST;
typedef struct NVX_DP2_INDEXED_TRIANGLE_LIST2 {
    uint16_t V1, V2, V3;
} NVX_DP2_INDEXED_TRIANGLE_LIST2;
typedef struct NVX_DP2_START_VERTEX {
    uint16_t StartVertex;
} NVX_DP2_START_VERTEX;
typedef struct NVX_DP2_POINTS {
    uint16_t Count;
    uint16_t StartVertex;
} NVX_DP2_POINTS;
typedef struct NVX_DP2_CLEAR {
    uint32_t Flags;
    uint32_t FillColor;
    float FillDepth;
    uint32_t FillStencil;
    RECT Rects[1];
} NVX_DP2_CLEAR;
typedef struct NVX_DP2_VIEWPORT_INFO {
    uint32_t X;
    uint32_t Y;
    uint32_t Width;
    uint32_t Height;
} NVX_DP2_VIEWPORT_INFO;

static HRESULT NvxDrawIndexedTriangles(IDirect3DDevice9 *device,
    const BYTE *vertices, uint32_t vertexBytes, const uint16_t *indices,
    uint32_t triangleCount, uint32_t vertexStride)
{
    BYTE *expanded;
    uint32_t i, j;
    HRESULT hr;
    if (!device || (!vertices && triangleCount) ||
        (!indices && triangleCount) || triangleCount >
            NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES)
        return D3DERR_INVALIDCALL;
    if (!triangleCount)
        return D3D_OK;
    if (vertexStride != 20U && vertexStride != 28U)
        return D3DERR_INVALIDCALL;
    expanded = (BYTE *)HeapAlloc(GetProcessHeap(), 0,
        triangleCount * 3U * vertexStride);
    if (!expanded)
        return E_OUTOFMEMORY;
    for (i = 0; i < triangleCount * 3U; ++i) {
        uint32_t offset = (uint32_t)indices[i] * vertexStride;
        if (offset > vertexBytes || vertexStride > vertexBytes - offset) {
            HeapFree(GetProcessHeap(), 0, expanded);
            return D3DERR_INVALIDCALL;
        }
        for (j = 0; j < vertexStride; ++j)
            expanded[i * vertexStride + j] = vertices[offset + j];
    }
    hr = IDirect3DDevice9_BeginScene(device);
    if (SUCCEEDED(hr)) {
        hr = NvxNineComDrawPrimitiveUP(device, D3DPT_TRIANGLELIST,
            triangleCount, expanded, vertexStride);
        if (FAILED(IDirect3DDevice9_EndScene(device)) && SUCCEEDED(hr))
            hr = D3DERR_DEVICELOST;
    }
    HeapFree(GetProcessHeap(), 0, expanded);
    return hr;
}

static NVX_WORKER_CONTEXT g_Contexts[NVX_WORKER_CONTEXTS];
static HMODULE g_MesaModule;
static IDirect3D9 *g_D3D;
static HWND g_Window;
static HANDLE g_InstanceMutex;
static HDC g_DisplayDc;
static NVX_XPDM_D3D9_BROKER_SHARED *g_Shared;
static uint64_t g_ClientToken;
static BOOL g_BrokerOpened;
static BOOL g_WorkerLogStarted;

static void NvxWorkerLog(const char *stage, DWORD error)
{
    HANDLE file;
    char line[160];
    DWORD written;
    DWORD creation;
    int length;
    creation = g_WorkerLogStarted ? OPEN_ALWAYS : CREATE_ALWAYS;
    file = CreateFileA("C:\\test_accel\\nvx_xp_nine_worker.log",
        FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        creation, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    g_WorkerLogStarted = TRUE;
    length = wsprintfA(line, "[NVX_XP_NINE_WORKER] %s error=%lu\r\n",
        stage, (unsigned long)error);
    if (length > 0 && (DWORD)length < sizeof(line))
        (void)WriteFile(file, line, (DWORD)length, &written, NULL);
    CloseHandle(file);
}

static void NvxWorkerLogDisplay(uint32_t index,
    const DISPLAY_DEVICEA *display)
{
    HANDLE file;
    char line[512];
    DWORD written;
    int length;

    if (!display)
        return;
    file = CreateFileA("C:\\test_accel\\nvx_xp_nine_worker.log",
        FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE)
        return;
    g_WorkerLogStarted = TRUE;
    length = wsprintfA(line,
        "[NVX_XP_NINE_WORKER] display index=%lu name=%s string=%s flags=%08lX key=%s\r\n",
        (unsigned long)index, display->DeviceName, display->DeviceString,
        (unsigned long)display->StateFlags, display->DeviceKey);
    if (length > 0 && (DWORD)length < sizeof(line))
        (void)WriteFile(file, line, (DWORD)length, &written, NULL);
    CloseHandle(file);
}

static void NvxWorkerLogPresentDisplayDevnodes(void)
{
    static const GUID displayClass = {
        0x4d36e968, 0xe325, 0x11ce,
        {0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18}
    };
    HDEVINFO devices;
    DWORD index;

    devices = SetupDiGetClassDevsA(&displayClass, NULL, NULL, DIGCF_PRESENT);
    if (devices == INVALID_HANDLE_VALUE) {
        NvxWorkerLog("SetupDiGetClassDevs display failed", GetLastError());
        return;
    }
    for (index = 0; index < 32U; ++index) {
        SP_DEVINFO_DATA info;
        char instance[512];
        char service[128];
        DWORD propertyType = 0;
        DWORD required = 0;
        ULONG devInst = 0;
        ULONG status = 0;
        ULONG problem = 0;
        CONFIGRET cr;
        HANDLE file;
        char line[768];
        DWORD written;
        int length;

        ZeroMemory(&info, sizeof(info));
        info.cbSize = sizeof(info);
        if (!SetupDiEnumDeviceInfo(devices, index, &info))
            break;
        instance[0] = '\0';
        service[0] = '\0';
        if (!SetupDiGetDeviceInstanceIdA(devices, &info, instance,
                sizeof(instance), NULL))
            lstrcpyA(instance, "<instance-id-unavailable>");
        (void)SetupDiGetDeviceRegistryPropertyA(devices, &info,
            SPDRP_SERVICE, &propertyType, (PBYTE)service, sizeof(service),
            &required);
        cr = CM_Locate_DevNodeA(&devInst, instance,
            CM_LOCATE_DEVNODE_NORMAL);
        if (cr == CR_SUCCESS)
            cr = CM_Get_DevNode_Status(&status, &problem, devInst, 0);

        file = CreateFileA("C:\\test_accel\\nvx_xp_nine_worker.log",
            FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (file == INVALID_HANDLE_VALUE)
            continue;
        g_WorkerLogStarted = TRUE;
        length = wsprintfA(line,
            "[NVX_XP_NINE_WORKER] display devnode id=%s service=%s cm=%08lX status=%08lX problem=%08lX\r\n",
            instance, service, (unsigned long)cr,
            (unsigned long)status, (unsigned long)problem);
        if (length > 0 && (DWORD)length < sizeof(line))
            (void)WriteFile(file, line, (DWORD)length, &written, NULL);
        CloseHandle(file);
    }
    SetupDiDestroyDeviceInfoList(devices);
}

static BOOL NvxDisplayUsesNvxDriver(const DISPLAY_DEVICEA *display)
{
    static const char prefix[] = "\\Registry\\Machine\\";
    HKEY key;
    char value[512];
    DWORD type = 0;
    DWORD bytes = sizeof(value);
    const char *subkey;
    char *cursor;

    if (!display || strncmp(display->DeviceKey, prefix,
            sizeof(prefix) - 1U) != 0)
        return FALSE;
    subkey = display->DeviceKey + sizeof(prefix) - 1U;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, subkey, 0, KEY_QUERY_VALUE,
            &key) != ERROR_SUCCESS)
        return FALSE;
    if (RegQueryValueExA(key, "InstalledDisplayDrivers", NULL, &type,
            (LPBYTE)value, &bytes) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_MULTI_SZ)) {
        RegCloseKey(key);
        return FALSE;
    }
    RegCloseKey(key);
    value[sizeof(value) - 1U] = '\0';
    for (cursor = value; *cursor; cursor += strlen(cursor) + 1U) {
        if (_stricmp(cursor, "nvxdisp") == 0 ||
            _stricmp(cursor, "nvxdisp.dll") == 0)
            return TRUE;
        if (type == REG_SZ)
            break;
    }
    return FALSE;
}

static uint32_t NvxLoadAcquire(volatile uint32_t *value)
{
    LONG result = InterlockedCompareExchange((volatile LONG *)value, 0, 0);
    MemoryBarrier();
    return (uint32_t)result;
}

static void NvxStoreRelease(volatile uint32_t *value, uint32_t next)
{
    MemoryBarrier();
    InterlockedExchange((volatile LONG *)value, (LONG)next);
}

static NVX_WORKER_CONTEXT *NvxFindContext(uint32_t id)
{
    uint32_t i;
    for (i = 0; i < NVX_WORKER_CONTEXTS; ++i)
        if (g_Contexts[i].Id == id)
            return &g_Contexts[i];
    return NULL;
}

static NVX_WORKER_CONTEXT *NvxAllocContext(uint32_t id)
{
    uint32_t i;
    for (i = 0; i < NVX_WORKER_CONTEXTS; ++i) {
        if (!g_Contexts[i].Id) {
            g_Contexts[i].Id = id;
            return &g_Contexts[i];
        }
    }
    return NULL;
}

static D3DFORMAT NvxFormat(uint32_t format)
{
    if (format == NVX_D3DFMT_A8R8G8B8)
        return D3DFMT_A8R8G8B8;
    if (format == NVX_D3DFMT_X8R8G8B8)
        return D3DFMT_X8R8G8B8;
    if (format == NVX_D3DFMT_R5G6B5)
        return D3DFMT_R5G6B5;
    return D3DFMT_UNKNOWN;
}

static HRESULT NvxCreateDevice(uint32_t width, uint32_t height,
    uint32_t format, BOOL enableDepth, IDirect3DDevice9 **deviceOut,
    IDirect3DSurface9 **targetOut, IDirect3DSurface9 **readbackOut)
{
    D3DPRESENT_PARAMETERS pp;
    D3DFORMAT d3dFormat = NvxFormat(format);
    HRESULT hr;
    if (!g_D3D || !deviceOut || !targetOut || !readbackOut || !width || !height ||
        width > 8192U || height > 8192U || d3dFormat == D3DFMT_UNKNOWN)
        return D3DERR_INVALIDCALL;
    *deviceOut = NULL;
    *targetOut = NULL;
    *readbackOut = NULL;
    ZeroMemory(&pp, sizeof(pp));
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.BackBufferFormat = d3dFormat;
    pp.BackBufferCount = 1;
    pp.MultiSampleType = D3DMULTISAMPLE_NONE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = g_Window;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = enableDepth;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    hr = IDirect3D9_CreateDevice(g_D3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
        g_Window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
        &pp, deviceOut);
    if (FAILED(hr) || !*deviceOut)
        return FAILED(hr) ? hr : D3DERR_NOTAVAILABLE;
    hr = IDirect3DDevice9_GetRenderTarget(*deviceOut, 0, targetOut);
    if (FAILED(hr) || !*targetOut) {
        IDirect3DDevice9_Release(*deviceOut);
        *deviceOut = NULL;
        return FAILED(hr) ? hr : D3DERR_NOTAVAILABLE;
    }
    hr = IDirect3DDevice9_CreateOffscreenPlainSurface(*deviceOut, width,
        height, d3dFormat, D3DPOOL_SYSTEMMEM, readbackOut, NULL);
    if (FAILED(hr) || !*readbackOut) {
        IDirect3DSurface9_Release(*targetOut);
        *targetOut = NULL;
        IDirect3DDevice9_Release(*deviceOut);
        *deviceOut = NULL;
        return FAILED(hr) ? hr : D3DERR_NOTAVAILABLE;
    }
    return D3D_OK;
}

static uint32_t NvxProcessRequest(const NVX_XPDM_D3D9_BROKER_SLOT *slot,
    uint8_t *resultPayload, uint32_t *resultBytes)
{
    NVX_WORKER_CONTEXT *context;
    HRESULT hr;

    if (!resultBytes)
        return NVX_XPDM_D3D9_STATUS_INVALID;
    *resultBytes = 0;

    if (!NvxXpdmD3d9BrokerRequestValid(slot))
        return NVX_XPDM_D3D9_STATUS_INVALID;

    switch (slot->Operation) {
    case NVX_XPDM_D3D9_OP_CREATE_CONTEXT: {
        const NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT *create =
            (const NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT *)slot->Payload;
        if (NvxFindContext(slot->ContextId))
            return NVX_XPDM_D3D9_STATUS_INVALID;
        context = NvxAllocContext(slot->ContextId);
        if (!context)
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        hr = NvxCreateDevice(create->Width, create->Height, create->Format,
            create->EnableDepth != 0,
            &context->Device, &context->TargetSurface, &context->Readback);
        if (FAILED(hr)) {
            ZeroMemory(context, sizeof(*context));
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        }
        context->Width = create->Width;
        context->Height = create->Height;
        context->Format = create->Format;
        context->TargetToken = create->TargetToken;
        context->DepthEnabled = create->EnableDepth;
        return NVX_XPDM_D3D9_STATUS_OK;
    }
    case NVX_XPDM_D3D9_OP_DESTROY_CONTEXT:
        context = NvxFindContext(slot->ContextId);
        if (!context)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        {
            uint32_t i;
            for (i = 0; i < 32U; ++i) {
                if (context->Textures[i].Texture)
                    IDirect3DTexture9_Release(context->Textures[i].Texture);
            }
        }
        if (context->Device)
            IDirect3DDevice9_Release(context->Device);
        if (context->TargetSurface)
            IDirect3DSurface9_Release(context->TargetSurface);
        if (context->Readback)
            IDirect3DSurface9_Release(context->Readback);
        ZeroMemory(context, sizeof(*context));
        return NVX_XPDM_D3D9_STATUS_OK;
    case NVX_XPDM_D3D9_OP_SET_TARGET: {
        const NVX_XPDM_D3D9_BROKER_SET_TARGET *target =
            (const NVX_XPDM_D3D9_BROKER_SET_TARGET *)slot->Payload;
        IDirect3DSurface9 *replacementTarget = NULL;
        IDirect3DSurface9 *replacementReadback = NULL;
        D3DVIEWPORT9 viewport;
        D3DFORMAT d3dFormat = NvxFormat(target->Format);
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device || d3dFormat == D3DFMT_UNKNOWN ||
            !target->Width || !target->Height || target->Width > 8192U ||
            target->Height > 8192U)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = IDirect3DDevice9_CreateRenderTarget(context->Device,
            target->Width, target->Height, d3dFormat,
            D3DMULTISAMPLE_NONE, 0, FALSE, &replacementTarget, NULL);
        if (FAILED(hr))
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        hr = IDirect3DDevice9_CreateOffscreenPlainSurface(context->Device,
            target->Width, target->Height, d3dFormat, D3DPOOL_SYSTEMMEM,
            &replacementReadback, NULL);
        if (FAILED(hr)) {
            IDirect3DSurface9_Release(replacementTarget);
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        }
        hr = IDirect3DDevice9_SetRenderTarget(context->Device, 0,
            replacementTarget);
        if (FAILED(hr)) {
            IDirect3DSurface9_Release(replacementTarget);
            IDirect3DSurface9_Release(replacementReadback);
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        }
        ZeroMemory(&viewport, sizeof(viewport));
        viewport.Width = target->Width;
        viewport.Height = target->Height;
        viewport.MaxZ = 1.0f;
        hr = IDirect3DDevice9_SetViewport(context->Device, &viewport);
        if (FAILED(hr)) {
            (void)IDirect3DDevice9_SetRenderTarget(context->Device, 0,
                context->TargetSurface);
            IDirect3DSurface9_Release(replacementTarget);
            IDirect3DSurface9_Release(replacementReadback);
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        }
        if (context->TargetSurface)
            IDirect3DSurface9_Release(context->TargetSurface);
        if (context->Readback)
            IDirect3DSurface9_Release(context->Readback);
        context->TargetSurface = replacementTarget;
        context->Readback = replacementReadback;
        context->Width = target->Width;
        context->Height = target->Height;
        context->Format = target->Format;
        context->TargetToken = target->TargetToken;
        return NVX_XPDM_D3D9_STATUS_OK;
    }
    case NVX_XPDM_D3D9_OP_FLUSH:
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = IDirect3DDevice9_Present(context->Device, NULL, NULL, NULL, NULL);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
    case NVX_XPDM_D3D9_OP_SET_RENDER_STATE: {
        const NVX_XPDM_D3D9_BROKER_RENDER_STATE *state =
            (const NVX_XPDM_D3D9_BROKER_RENDER_STATE *)slot->Payload;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width ||
            context->Height != slot->Height ||
            context->Format != slot->Format)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        if (state->State == D3DRS_ZENABLE && state->Value != D3DZB_FALSE &&
            !context->DepthEnabled)
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        hr = NvxNineComSetLegacyRenderState(context->Device, state->State,
            state->Value);
        if (hr == D3DERR_NOTAVAILABLE)
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
    }
    case NVX_XPDM_D3D9_OP_SET_TEXTURE_STAGE_STATE: {
        const NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE *state =
            (const NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE *)slot->Payload;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format || state->Stage != 0U)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = NvxNineComSetLegacyTextureStageState(context->Device,
            state->Stage, state->State, state->Value);
        if (hr == D3DERR_NOTAVAILABLE)
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
    }
    case NVX_XPDM_D3D9_OP_VALIDATE_DEVICE: {
        NVX_XPDM_D3D9_BROKER_VALIDATE_RESULT result;
        DWORD passCount = 0;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device || !resultPayload ||
            !resultBytes)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        result.PassCount = 0;
        result.Result = IDirect3DDevice9_ValidateDevice(context->Device,
            &passCount);
        result.PassCount = passCount;
        if (FAILED(result.Result))
            result.PassCount = 0;
        CopyMemory(resultPayload, &result, sizeof(result));
        *resultBytes = sizeof(result);
        return NVX_XPDM_D3D9_STATUS_OK;
    }
    case NVX_XPDM_D3D9_OP_UNBIND_TEXTURE: {
        const NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING *binding =
            (const NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING *)slot->Payload;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format || binding->Stage >= 8U)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = NvxNineComSetTexture(context->Device, binding->Stage, NULL);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
    }
    case NVX_XPDM_D3D9_OP_UPLOAD_TEXTURE: {
        const NVX_XPDM_D3D9_BROKER_TEXTURE_UPLOAD *upload =
            (const NVX_XPDM_D3D9_BROKER_TEXTURE_UPLOAD *)slot->Payload;
        IDirect3DTexture9 *texture = NULL;
        uint32_t i, stage, freeSlot = 32U;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            slot->PayloadBytes < sizeof(*upload) || !upload->TextureToken ||
            !upload->Width || !upload->Height || !upload->PitchBytes ||
            upload->DataBytes != slot->PayloadBytes - sizeof(*upload) ||
            upload->PitchBytes > 0xffffffffU / upload->Height ||
            upload->DataBytes < upload->PitchBytes * upload->Height)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        for (i = 0; i < 32U; ++i) {
            if (context->Textures[i].Token == upload->TextureToken) {
                freeSlot = i;
                break;
            }
            if (!context->Textures[i].Token && freeSlot == 32U)
                freeSlot = i;
        }
        if (freeSlot == 32U)
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        hr = NvxNineComCreateTextureFromMemory(context->Device,
            upload->Width, upload->Height, (D3DFORMAT)upload->Format,
            slot->Payload + sizeof(*upload), upload->PitchBytes, &texture);
        if (FAILED(hr) || !texture)
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        if (context->Textures[freeSlot].Texture) {
            for (stage = 0; stage < 8U; ++stage) {
                IDirect3DBaseTexture9 *bound = NULL;
                hr = IDirect3DDevice9_GetTexture(context->Device, stage,
                    &bound);
                if (SUCCEEDED(hr) && bound ==
                        (IDirect3DBaseTexture9 *)
                            context->Textures[freeSlot].Texture) {
                    hr = NvxNineComSetTexture(context->Device, stage,
                        (IDirect3DBaseTexture9 *)texture);
                    if (FAILED(hr)) {
                        if (bound)
                            IDirect3DBaseTexture9_Release(bound);
                        IDirect3DTexture9_Release(texture);
                        return NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
                    }
                }
                if (bound)
                    IDirect3DBaseTexture9_Release(bound);
            }
            IDirect3DTexture9_Release(context->Textures[freeSlot].Texture);
        }
        context->Textures[freeSlot].Token = upload->TextureToken;
        context->Textures[freeSlot].Texture = texture;
        return NVX_XPDM_D3D9_STATUS_OK;
    }
    case NVX_XPDM_D3D9_OP_BIND_TEXTURE: {
        const NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING *binding =
            (const NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING *)slot->Payload;
        uint32_t i;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format || binding->Stage >= 8U)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        for (i = 0; i < 32U; ++i) {
            if (context->Textures[i].Token == binding->TextureToken &&
                context->Textures[i].Texture) {
                hr = NvxNineComSetTexture(context->Device, binding->Stage,
                    (IDirect3DBaseTexture9 *)context->Textures[i].Texture);
                return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
                    NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
            }
        }
        return NVX_XPDM_D3D9_STATUS_INVALID;
    }
    case NVX_XPDM_D3D9_OP_DESTROY_TEXTURE: {
        const NVX_XPDM_D3D9_BROKER_TEXTURE_TOKEN *token =
            (const NVX_XPDM_D3D9_BROKER_TEXTURE_TOKEN *)slot->Payload;
        uint32_t i, stage;
        HRESULT unbindHr = D3D_OK;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        for (i = 0; i < 32U; ++i) {
            if (context->Textures[i].Token != token->TextureToken ||
                !context->Textures[i].Texture)
                continue;
            for (stage = 0; stage < 8U; ++stage) {
                IDirect3DBaseTexture9 *bound = NULL;
                hr = IDirect3DDevice9_GetTexture(context->Device, stage,
                    &bound);
                if (SUCCEEDED(hr) && bound ==
                        (IDirect3DBaseTexture9 *)context->Textures[i].Texture) {
                    hr = NvxNineComSetTexture(context->Device, stage, NULL);
                    if (FAILED(hr))
                        unbindHr = hr;
                }
                if (bound)
                    IDirect3DBaseTexture9_Release(bound);
            }
            IDirect3DTexture9_Release(context->Textures[i].Texture);
            context->Textures[i].Texture = NULL;
            context->Textures[i].Token = 0;
            return SUCCEEDED(unbindHr) ? NVX_XPDM_D3D9_STATUS_OK :
                NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
        }
        return NVX_XPDM_D3D9_STATUS_OK;
    }
    case NVX_XPDM_D3D9_OP_SET_VIEWPORT: {
        const NVX_XPDM_D3D9_BROKER_VIEWPORT *source =
            (const NVX_XPDM_D3D9_BROKER_VIEWPORT *)slot->Payload;
        D3DVIEWPORT9 viewport;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format || !source->Width ||
            !source->Height || source->X > context->Width ||
            source->Y > context->Height ||
            source->Width > context->Width - source->X ||
            source->Height > context->Height - source->Y)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        viewport.X = source->X;
        viewport.Y = source->Y;
        viewport.Width = source->Width;
        viewport.Height = source->Height;
        viewport.MinZ = 0.0f;
        viewport.MaxZ = 1.0f;
        hr = NvxNineComSetViewport(context->Device, &viewport);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
    }
    case NVX_XPDM_D3D9_OP_SET_TRANSFORM: {
        const NVX_XPDM_D3D9_BROKER_TRANSFORM *source =
            (const NVX_XPDM_D3D9_BROKER_TRANSFORM *)slot->Payload;
        D3DMATRIX matrix;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            slot->PayloadBytes != sizeof(*source) ||
            (source->State != D3DTS_VIEW &&
             source->State != D3DTS_PROJECTION &&
             source->State != D3DTS_WORLD))
            return NVX_XPDM_D3D9_STATUS_INVALID;
        CopyMemory(&matrix, source->Matrix, sizeof(matrix));
        hr = IDirect3DDevice9_SetTransform(context->Device,
            (D3DTRANSFORMSTATETYPE)source->State, &matrix);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
    }
    case NVX_XPDM_D3D9_OP_MULTIPLY_TRANSFORM: {
        const NVX_XPDM_D3D9_BROKER_TRANSFORM *source =
            (const NVX_XPDM_D3D9_BROKER_TRANSFORM *)slot->Payload;
        D3DMATRIX matrix;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            slot->PayloadBytes != sizeof(*source) ||
            (source->State != D3DTS_VIEW &&
             source->State != D3DTS_PROJECTION &&
             source->State != D3DTS_WORLD))
            return NVX_XPDM_D3D9_STATUS_INVALID;
        CopyMemory(&matrix, source->Matrix, sizeof(matrix));
        hr = NvxNineComMultiplyTransform(context->Device,
            (D3DTRANSFORMSTATETYPE)source->State, &matrix);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
    }
    case NVX_XPDM_D3D9_OP_SET_CLIP_PLANE: {
        const NVX_XPDM_D3D9_BROKER_CLIP_PLANE *source =
            (const NVX_XPDM_D3D9_BROKER_CLIP_PLANE *)slot->Payload;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            slot->PayloadBytes != sizeof(*source) || source->Index >= 8U)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = NvxNineComSetClipPlane(context->Device, source->Index,
                                    source->Plane);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
    }
    case NVX_XPDM_D3D9_OP_SET_DEPTH_RANGE: {
        const NVX_XPDM_D3D9_BROKER_DEPTH_RANGE *source =
            (const NVX_XPDM_D3D9_BROKER_DEPTH_RANGE *)slot->Payload;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            slot->PayloadBytes != sizeof(*source) ||
            source->MinZ != source->MinZ || source->MaxZ != source->MaxZ ||
            source->MinZ < 0.0f ||
            source->MaxZ > 1.0f || source->MinZ > source->MaxZ)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = NvxNineComSetDepthRange(context->Device, source->MinZ,
                                     source->MaxZ);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
    }
    case NVX_XPDM_D3D9_OP_SET_SCISSOR_RECT: {
        const NVX_XPDM_D3D9_BROKER_SCISSOR_RECT *source =
            (const NVX_XPDM_D3D9_BROKER_SCISSOR_RECT *)slot->Payload;
        RECT rect;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            slot->PayloadBytes != sizeof(*source) ||
            source->Left > source->Right || source->Top > source->Bottom)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        rect.left = source->Left;
        rect.top = source->Top;
        rect.right = source->Right;
        rect.bottom = source->Bottom;
        hr = NvxNineComSetScissorRect(context->Device, &rect);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
    }
    case NVX_XPDM_D3D9_OP_SET_MATERIAL: {
        const NVX_XPDM_D3D9_BROKER_MATERIAL *source =
            (const NVX_XPDM_D3D9_BROKER_MATERIAL *)slot->Payload;
        D3DMATERIAL9 material;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            slot->PayloadBytes != sizeof(*source))
            return NVX_XPDM_D3D9_STATUS_INVALID;
        CopyMemory(&material, source, sizeof(material));
        hr = NvxNineComSetMaterial(context->Device, &material);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
    }
    case NVX_XPDM_D3D9_OP_SET_LIGHT: {
        const NVX_XPDM_D3D9_BROKER_LIGHT *source =
            (const NVX_XPDM_D3D9_BROKER_LIGHT *)slot->Payload;
        D3DLIGHT9 light;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            slot->PayloadBytes != sizeof(*source) || source->Index >= 8U ||
            source->Operation > 2U)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        if (source->Operation == 2U) {
            CopyMemory(&light, source->Light, sizeof(light));
            hr = NvxNineComSetLight(context->Device, source->Index,
                source->Operation, &light);
        } else {
            hr = NvxNineComSetLight(context->Device, source->Index,
                source->Operation, NULL);
        }
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
    }
    case NVX_XPDM_D3D9_OP_DP2:
    {
        const NVX_XPDM_D3D9_BROKER_DP2_HEADER *dp2;
        const BYTE *commands;
        const BYTE *vertices;
        uint32_t offset = 0;
        if (slot->PayloadBytes < sizeof(*dp2))
            return NVX_XPDM_D3D9_STATUS_INVALID;
        dp2 = (const NVX_XPDM_D3D9_BROKER_DP2_HEADER *)slot->Payload;
        if (dp2->CommandBytes > slot->PayloadBytes - sizeof(*dp2) ||
            dp2->VertexOffset < sizeof(*dp2) + dp2->CommandBytes ||
            dp2->VertexOffset > slot->PayloadBytes ||
            dp2->VertexBytes > slot->PayloadBytes - dp2->VertexOffset)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        commands = slot->Payload + sizeof(*dp2);
        vertices = slot->Payload + dp2->VertexOffset;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device || !context->Readback ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width || context->Height != slot->Height ||
            context->Format != slot->Format ||
            !NvxD3d9LegacyFvfStride(dp2->VertexType))
            return NVX_XPDM_D3D9_STATUS_INVALID;
        {
            uint32_t vertexStride = NvxD3d9LegacyFvfStride(dp2->VertexType);
        hr = IDirect3DDevice9_SetFVF(context->Device, dp2->VertexType);
        if (FAILED(hr))
            return NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
        while (offset < dp2->CommandBytes) {
            NVX_DP2_COMMAND command;
            const BYTE *payload;
            uint32_t count, bytes, i;
            if (dp2->CommandBytes - offset < sizeof(command))
                return NVX_XPDM_D3D9_STATUS_INVALID;
            CopyMemory(&command, commands + offset, sizeof(command));
            /* D3DHAL_DP2COMMAND.bReserved is reserved for system use and
             * Microsoft requires drivers to ignore it. */
            payload = commands + offset + sizeof(command);
            count = command.Count;
            if (command.Command == NVX_DP2OP_RENDERSTATE) {
                const NVX_DP2_RENDER_STATE *states =
                    (const NVX_DP2_RENDER_STATE *)payload;
                if (count > (dp2->CommandBytes - offset - sizeof(command)) /
                        sizeof(*states))
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                for (i = 0; i < count; ++i) {
                        if (states[i].State == D3DRS_ZENABLE &&
                            states[i].Value != D3DZB_FALSE &&
                            !context->DepthEnabled)
                            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                    hr = NvxNineComSetLegacyRenderState(context->Device,
                        states[i].State, states[i].Value);
                    if (hr == D3DERR_NOTAVAILABLE)
                        return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                    if (FAILED(hr))
                        return NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
                }
                bytes = count * sizeof(*states);
            } else if (command.Command == NVX_DP2OP_CLEAR) {
                const NVX_DP2_CLEAR *clear = (const NVX_DP2_CLEAR *)payload;
                D3DRECT *rects = NULL;
                uint32_t fixedBytes = (uint32_t)offsetof(NVX_DP2_CLEAR, Rects);
                if (!(clear->Flags & (D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER)) ||
                    (clear->Flags & ~(D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER)) ||
                    ((clear->Flags & D3DCLEAR_ZBUFFER) &&
                        !context->DepthEnabled) || count > 128U ||
                    fixedBytes > dp2->CommandBytes - offset - sizeof(command) ||
                    count > (dp2->CommandBytes - offset - sizeof(command) -
                        fixedBytes) / sizeof(RECT))
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                bytes = fixedBytes + count * sizeof(RECT);
                if (count) {
                    uint32_t j;
                    rects = (D3DRECT *)HeapAlloc(GetProcessHeap(), 0,
                        count * sizeof(*rects));
                    if (!rects)
                        return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                    for (j = 0; j < count; ++j) {
                        if (clear->Rects[j].left < 0 ||
                            clear->Rects[j].top < 0 ||
                            clear->Rects[j].right > (LONG)context->Width ||
                            clear->Rects[j].bottom > (LONG)context->Height ||
                            clear->Rects[j].left >= clear->Rects[j].right ||
                            clear->Rects[j].top >= clear->Rects[j].bottom) {
                            HeapFree(GetProcessHeap(), 0, rects);
                            return NVX_XPDM_D3D9_STATUS_INVALID;
                        }
                        rects[j].x1 = clear->Rects[j].left;
                        rects[j].y1 = clear->Rects[j].top;
                        rects[j].x2 = clear->Rects[j].right;
                        rects[j].y2 = clear->Rects[j].bottom;
                    }
                }
                hr = NvxNineComClear(context->Device, count, rects,
                    clear->Flags, clear->FillColor, clear->FillDepth,
                    clear->FillStencil);
                HeapFree(GetProcessHeap(), 0, rects);
                if (FAILED(hr))
                    return NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
            } else if (command.Command == NVX_DP2OP_TEXTURESTAGESTATE) {
                const NVX_DP2_TEXTURE_STAGE_STATE *states =
                    (const NVX_DP2_TEXTURE_STAGE_STATE *)payload;
                if (count > (dp2->CommandBytes - offset - sizeof(command)) /
                        sizeof(*states))
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                for (i = 0; i < count; ++i) {
                    if (states[i].State == 0U) {
                        IDirect3DBaseTexture9 *texture = NULL;
                        uint32_t textureIndex;
                        if (states[i].Stage >= 8U)
                            return NVX_XPDM_D3D9_STATUS_INVALID;
                        if (states[i].Value != 0U) {
                            for (textureIndex = 0; textureIndex < 32U;
                                 ++textureIndex) {
                                if (context->Textures[textureIndex].Token ==
                                        states[i].Value &&
                                    context->Textures[textureIndex].Texture) {
                                    texture = (IDirect3DBaseTexture9 *)
                                        context->Textures[textureIndex].Texture;
                                    break;
                                }
                            }
                            if (!texture)
                                return NVX_XPDM_D3D9_STATUS_INVALID;
                        }
                        hr = NvxNineComSetTexture(context->Device,
                            states[i].Stage, texture);
                    } else {
                        hr = NvxNineComSetLegacyTextureStageState(
                            context->Device, states[i].Stage, states[i].State,
                            states[i].Value);
                    }
                    if (hr == D3DERR_NOTAVAILABLE)
                        return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                    if (FAILED(hr))
                        return NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
                }
                bytes = count * sizeof(*states);
            } else if (command.Command == NVX_DP2OP_VIEWPORTINFO) {
                const NVX_DP2_VIEWPORT_INFO *source =
                    (const NVX_DP2_VIEWPORT_INFO *)payload;
                D3DVIEWPORT9 viewport;
                if (sizeof(*source) >
                    dp2->CommandBytes - offset - sizeof(command) ||
                    !source->Width || !source->Height ||
                    source->X > context->Width || source->Y > context->Height ||
                    source->Width > context->Width - source->X ||
                    source->Height > context->Height - source->Y)
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                viewport.X = source->X;
                viewport.Y = source->Y;
                viewport.Width = source->Width;
                viewport.Height = source->Height;
                viewport.MinZ = 0.0f;
                viewport.MaxZ = 1.0f;
                hr = NvxNineComSetViewport(context->Device, &viewport);
                if (FAILED(hr))
                    return NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
                bytes = sizeof(*source);
            } else if (command.Command == NVX_DP2OP_LINELIST ||
                       command.Command == NVX_DP2OP_LINESTRIP) {
                uint16_t startVertex;
                uint32_t vertexCount = command.Command ==
                    NVX_DP2OP_LINESTRIP ?
                    (count ? (uint32_t)count + 1U : 0U) :
                    (uint32_t)count * 2U;
                D3DPRIMITIVETYPE primitiveType = command.Command ==
                    NVX_DP2OP_LINESTRIP ? D3DPT_LINESTRIP : D3DPT_LINELIST;
                uint32_t startOffset, drawBytes;
                if (count > NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES ||
                    sizeof(startVertex) >
                        dp2->CommandBytes - offset - sizeof(command))
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                CopyMemory(&startVertex, payload, sizeof(startVertex));
                bytes = sizeof(startVertex);
                startOffset = (uint32_t)startVertex * vertexStride;
                drawBytes = vertexCount * vertexStride;
                if (startOffset > dp2->VertexBytes ||
                    drawBytes > dp2->VertexBytes - startOffset)
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                if (count) {
                    hr = IDirect3DDevice9_BeginScene(context->Device);
                    if (SUCCEEDED(hr)) {
                        hr = NvxNineComDrawPrimitiveUP(context->Device,
                            primitiveType, count, vertices + startOffset,
                            vertexStride);
                        if (FAILED(IDirect3DDevice9_EndScene(context->Device)) &&
                            SUCCEEDED(hr))
                            hr = D3DERR_DEVICELOST;
                    }
                    if (FAILED(hr))
                        return hr == D3DERR_INVALIDCALL ?
                            NVX_XPDM_D3D9_STATUS_INVALID :
                            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
                }
            } else if (command.Command == NVX_DP2OP_INDEXEDLINELIST) {
                uint32_t recordBytes = 2U * sizeof(uint16_t);
                uint32_t i;
                if (count > NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES ||
                    count > (dp2->CommandBytes - offset - sizeof(command)) /
                        recordBytes ||
                    (count && count > (0xffffffffU / (2U * vertexStride))))
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                bytes = count * recordBytes;
                if (count) {
                    uint32_t outBytes = count * 2U * vertexStride;
                    BYTE *verticesOut = (BYTE *)HeapAlloc(GetProcessHeap(),
                        0, outBytes);
                    if (!verticesOut)
                        return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                    for (i = 0; i < count * 2U; ++i) {
                        uint16_t index;
                        uint32_t sourceOffset;
                        CopyMemory(&index, payload + i * sizeof(index),
                            sizeof(index));
                        sourceOffset = (uint32_t)index * vertexStride;
                        if (sourceOffset > dp2->VertexBytes ||
                            vertexStride > dp2->VertexBytes - sourceOffset) {
                            HeapFree(GetProcessHeap(), 0, verticesOut);
                            return NVX_XPDM_D3D9_STATUS_INVALID;
                        }
                        CopyMemory(verticesOut + i * vertexStride,
                            vertices + sourceOffset, vertexStride);
                    }
                    hr = IDirect3DDevice9_BeginScene(context->Device);
                    if (SUCCEEDED(hr)) {
                        hr = NvxNineComDrawPrimitiveUP(context->Device,
                            D3DPT_LINELIST, count, verticesOut, vertexStride);
                        if (FAILED(IDirect3DDevice9_EndScene(context->Device)) &&
                            SUCCEEDED(hr))
                            hr = D3DERR_DEVICELOST;
                    }
                    HeapFree(GetProcessHeap(), 0, verticesOut);
                    if (FAILED(hr))
                        return hr == D3DERR_INVALIDCALL ?
                            NVX_XPDM_D3D9_STATUS_INVALID :
                            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
                }
            } else if (command.Command == NVX_DP2OP_POINTS) {
                const NVX_DP2_POINTS *pointBatches =
                    (const NVX_DP2_POINTS *)payload;
                uint32_t i;
                if (count > (dp2->CommandBytes - offset - sizeof(command)) /
                        sizeof(NVX_DP2_POINTS))
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                bytes = count * sizeof(NVX_DP2_POINTS);
                for (i = 0; i < count; ++i) {
                    uint16_t pointCount = pointBatches[i].Count;
                    uint16_t startVertex = pointBatches[i].StartVertex;
                    uint32_t startOffset, drawBytes;
                    if (pointCount > NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES)
                        return NVX_XPDM_D3D9_STATUS_INVALID;
                    startOffset = (uint32_t)startVertex * vertexStride;
                    drawBytes = (uint32_t)pointCount * vertexStride;
                    if (startOffset > dp2->VertexBytes ||
                        drawBytes > dp2->VertexBytes - startOffset)
                        return NVX_XPDM_D3D9_STATUS_INVALID;
                    if (!pointCount)
                        continue;
                    hr = IDirect3DDevice9_BeginScene(context->Device);
                    if (SUCCEEDED(hr)) {
                        hr = NvxNineComDrawPrimitiveUP(context->Device,
                            D3DPT_POINTLIST, pointCount,
                            vertices + startOffset, vertexStride);
                        if (FAILED(IDirect3DDevice9_EndScene(context->Device)) &&
                            SUCCEEDED(hr))
                            hr = D3DERR_DEVICELOST;
                    }
                    if (FAILED(hr))
                        return hr == D3DERR_INVALIDCALL ?
                            NVX_XPDM_D3D9_STATUS_INVALID :
                            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
                }
            } else if (command.Command == NVX_DP2OP_INDEXEDTRIANGLELIST ||
                       command.Command == NVX_DP2OP_INDEXEDTRIANGLELIST2) {
                BOOL hasBase = command.Command ==
                    NVX_DP2OP_INDEXEDTRIANGLELIST2;
                uint32_t prefixBytes = hasBase ? sizeof(uint16_t) : 0U;
                uint32_t recordBytes = hasBase ?
                    sizeof(NVX_DP2_INDEXED_TRIANGLE_LIST2) :
                    sizeof(NVX_DP2_INDEXED_TRIANGLE_LIST);
                uint16_t baseVertex = 0;
                uint16_t *indices;
                if (count > NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES || prefixBytes >
                    dp2->CommandBytes - offset - sizeof(command) ||
                    count > (dp2->CommandBytes - offset - sizeof(command) -
                        prefixBytes) / recordBytes)
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                if (hasBase)
                    CopyMemory(&baseVertex, payload, sizeof(baseVertex));
                bytes = prefixBytes + count * recordBytes;
                indices = count ? (uint16_t *)HeapAlloc(GetProcessHeap(), 0,
                    count * 3U * sizeof(*indices)) : NULL;
                if (count && !indices)
                    return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                for (i = 0; i < count; ++i) {
                    uint16_t v[4] = {0, 0, 0, 0};
                    const BYTE *record = payload + prefixBytes + i * recordBytes;
                    uint32_t k;
                    CopyMemory(v, record, recordBytes);
                    if (!hasBase && v[3] != 0) {
                        HeapFree(GetProcessHeap(), 0, indices);
                        return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                    }
                    for (k = 0; k < 3U; ++k) {
                        uint32_t index = (uint32_t)baseVertex + v[k];
                        if (index > 0xffffU) {
                            HeapFree(GetProcessHeap(), 0, indices);
                            return NVX_XPDM_D3D9_STATUS_INVALID;
                        }
                        indices[i * 3U + k] = (uint16_t)index;
                    }
                }
                hr = NvxDrawIndexedTriangles(context->Device, vertices,
                    dp2->VertexBytes, indices, count, vertexStride);
                HeapFree(GetProcessHeap(), 0, indices);
                if (FAILED(hr))
                    return hr == D3DERR_INVALIDCALL ?
                        NVX_XPDM_D3D9_STATUS_INVALID :
                        NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
            } else if (command.Command == NVX_DP2OP_INDEXEDTRIANGLESTRIP ||
                       command.Command == NVX_DP2OP_INDEXEDTRIANGLEFAN) {
                BOOL fan = command.Command == NVX_DP2OP_INDEXEDTRIANGLEFAN;
                uint32_t indexCount = count + 2U;
                uint32_t prefixBytes = sizeof(NVX_DP2_START_VERTEX);
                uint16_t baseVertex;
                uint16_t *indices;
                if (count > NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES ||
                    prefixBytes + indexCount * 2U >
                    dp2->CommandBytes - offset - sizeof(command))
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                CopyMemory(&baseVertex, payload, sizeof(baseVertex));
                bytes = prefixBytes + indexCount * 2U;
                indices = count ? (uint16_t *)HeapAlloc(GetProcessHeap(), 0,
                    count * 3U * sizeof(*indices)) : NULL;
                if (count && !indices)
                    return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                for (i = 0; i < count; ++i) {
                    uint16_t raw[3];
                    uint32_t k;
                    if (fan) {
                        CopyMemory(&raw[0], payload + prefixBytes,
                            sizeof(raw[0]));
                        CopyMemory(&raw[1], payload + prefixBytes +
                            (i + 1U) * 2U, sizeof(raw[1]));
                        CopyMemory(&raw[2], payload + prefixBytes +
                            (i + 2U) * 2U, sizeof(raw[2]));
                        /* DP2 fan order is (v[i+1], v[i+2], v[0]). */
                        {
                            uint16_t center = raw[0];
                            raw[0] = raw[1];
                            raw[1] = raw[2];
                            raw[2] = center;
                        }
                    } else {
                        CopyMemory(raw, payload + prefixBytes + i * 2U,
                            sizeof(uint16_t) * 3U);
                        if (i & 1U) {
                            uint16_t swap = raw[1];
                            raw[1] = raw[2];
                            raw[2] = swap;
                        }
                    }
                    for (k = 0; k < 3U; ++k) {
                        uint32_t index = (uint32_t)baseVertex + raw[k];
                        if (index > 0xffffU) {
                            HeapFree(GetProcessHeap(), 0, indices);
                            return NVX_XPDM_D3D9_STATUS_INVALID;
                        }
                        indices[i * 3U + k] = (uint16_t)index;
                    }
                }
                hr = NvxDrawIndexedTriangles(context->Device, vertices,
                    dp2->VertexBytes, indices, count, vertexStride);
                HeapFree(GetProcessHeap(), 0, indices);
                if (FAILED(hr))
                    return hr == D3DERR_INVALIDCALL ?
                        NVX_XPDM_D3D9_STATUS_INVALID :
                        NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
            } else if (command.Command == NVX_DP2OP_TRIANGLELIST ||
                       command.Command == NVX_DP2OP_TRIANGLESTRIP ||
                       command.Command == NVX_DP2OP_TRIANGLEFAN) {
                BOOL strip = command.Command == NVX_DP2OP_TRIANGLESTRIP;
                BOOL fan = command.Command == NVX_DP2OP_TRIANGLEFAN;
                uint16_t startVertex;
                uint16_t *indices;
                if (count > NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES ||
                    sizeof(NVX_DP2_TRIANGLE_LIST) >
                    dp2->CommandBytes - offset - sizeof(command))
                    return NVX_XPDM_D3D9_STATUS_INVALID;
                CopyMemory(&startVertex, payload, sizeof(startVertex));
                bytes = sizeof(NVX_DP2_TRIANGLE_LIST);
                indices = count ? (uint16_t *)HeapAlloc(GetProcessHeap(), 0,
                    count * 3U * sizeof(*indices)) : NULL;
                if (count && !indices)
                    return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
                for (i = 0; i < count; ++i) {
                    uint32_t a, b, c;
                    if (fan) {
                        a = (uint32_t)startVertex + i + 1U;
                        b = (uint32_t)startVertex + i + 2U;
                        c = startVertex;
                    } else if (strip && (i & 1U)) {
                        a = (uint32_t)startVertex + i;
                        b = (uint32_t)startVertex + i + 2U;
                        c = (uint32_t)startVertex + i + 1U;
                    } else if (strip) {
                        a = (uint32_t)startVertex + i;
                        b = (uint32_t)startVertex + i + 1U;
                        c = (uint32_t)startVertex + i + 2U;
                    } else {
                        a = (uint32_t)startVertex + i * 3U;
                        b = a + 1U;
                        c = a + 2U;
                    }
                    if (a > 0xffffU || b > 0xffffU || c > 0xffffU) {
                        HeapFree(GetProcessHeap(), 0, indices);
                        return NVX_XPDM_D3D9_STATUS_INVALID;
                    }
                    indices[i * 3U] = (uint16_t)a;
                    indices[i * 3U + 1U] = (uint16_t)b;
                    indices[i * 3U + 2U] = (uint16_t)c;
                }
                hr = NvxDrawIndexedTriangles(context->Device, vertices,
                    dp2->VertexBytes, indices, count, vertexStride);
                HeapFree(GetProcessHeap(), 0, indices);
                if (FAILED(hr))
                    return hr == D3DERR_INVALIDCALL ?
                        NVX_XPDM_D3D9_STATUS_INVALID :
                        NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
            } else {
                return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
            }
            offset += sizeof(command) + bytes;
        }
        }
        {
            hr = IDirect3DDevice9_GetRenderTargetData(context->Device,
                context->TargetSurface, context->Readback);
        }
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
    }
    case NVX_XPDM_D3D9_OP_CLEAR: {
        const NVX_XPDM_D3D9_BROKER_CLEAR *clear =
            (const NVX_XPDM_D3D9_BROKER_CLEAR *)slot->Payload;
        D3DRECT rects[NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES /
            sizeof(NVX_XPDM_D3D9_BROKER_RECT)];
        uint32_t i;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device || !context->Readback ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width ||
            context->Height != slot->Height ||
            context->Format != slot->Format ||
            clear->Flags != 1U ||
            clear->RectCount > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES /
                sizeof(NVX_XPDM_D3D9_BROKER_RECT))
            return NVX_XPDM_D3D9_STATUS_INVALID;
        for (i = 0; i < clear->RectCount; ++i) {
            const NVX_XPDM_D3D9_BROKER_RECT *source =
                (const NVX_XPDM_D3D9_BROKER_RECT *)(clear + 1) + i;
            rects[i].x1 = source->Left;
            rects[i].y1 = source->Top;
            rects[i].x2 = source->Right;
            rects[i].y2 = source->Bottom;
            if (source->Left < 0 || source->Top < 0 ||
                source->Right > (int32_t)context->Width ||
                source->Bottom > (int32_t)context->Height ||
                source->Left >= source->Right || source->Top >= source->Bottom)
                return NVX_XPDM_D3D9_STATUS_INVALID;
        }
        hr = NvxNineComClear(context->Device, clear->RectCount,
            clear->RectCount ? rects : NULL, D3DCLEAR_TARGET,
            clear->Color, 1.0f, 0);
        if (FAILED(hr))
            return NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
        hr = IDirect3DDevice9_GetRenderTargetData(context->Device,
            context->TargetSurface, context->Readback);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
    }
    case NVX_XPDM_D3D9_OP_READBACK: {
        const NVX_XPDM_D3D9_BROKER_READBACK *readback =
            (const NVX_XPDM_D3D9_BROKER_READBACK *)slot->Payload;
        D3DLOCKED_RECT locked;
        uint32_t bytesPerPixel, rowBytes, totalBytes, offset, remaining;
        uint8_t *out = resultPayload;
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Readback || !resultPayload ||
            context->TargetToken != slot->TargetToken ||
            context->Width != slot->Width ||
            context->Height != slot->Height ||
            context->Format != slot->Format ||
            !readback->Bytes)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        bytesPerPixel = context->Format == NVX_D3DFMT_R5G6B5 ? 2U : 4U;
        rowBytes = context->Width * bytesPerPixel;
        if (context->Height > 0xffffffffU / rowBytes)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        totalBytes = rowBytes * context->Height;
        if (readback->Offset > totalBytes ||
            readback->Bytes > totalBytes - readback->Offset ||
            readback->Bytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = IDirect3DSurface9_LockRect(context->Readback, &locked,
            NULL, D3DLOCK_READONLY);
        if (FAILED(hr))
            return NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
        offset = readback->Offset;
        remaining = readback->Bytes;
        if (locked.Pitch <= 0 || (uint32_t)locked.Pitch < rowBytes) {
            IDirect3DSurface9_UnlockRect(context->Readback);
            return NVX_XPDM_D3D9_STATUS_INVALID;
        }
        while (remaining) {
            uint32_t y = offset / rowBytes;
            uint32_t x = offset % rowBytes;
            uint32_t chunk = rowBytes - x;
            uint32_t j;
            if (chunk > remaining)
                chunk = remaining;
            for (j = 0; j < chunk; ++j)
                out[j] = *((const uint8_t *)locked.pBits +
                    y * (uint32_t)locked.Pitch + x + j);
            out += chunk;
            offset += chunk;
            remaining -= chunk;
        }
        IDirect3DSurface9_UnlockRect(context->Readback);
        *resultBytes = readback->Bytes;
        return NVX_XPDM_D3D9_STATUS_OK;
    }
    default:
        return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
    }
}

static BOOL NvxSignal(uint32_t sequence)
{
    NVX_XPDM_D3D9_BROKER_SIGNAL signal;
    ZeroMemory(&signal, sizeof(signal));
    signal.Size = sizeof(signal);
    signal.Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    signal.Sequence = sequence;
    return ExtEscape(g_DisplayDc, NVX_ESCAPE_XPDM_D3D9_BROKER_SIGNAL,
        sizeof(signal), (LPCSTR)&signal, 0, NULL) > 0;
}

static BOOL NvxOpenBroker(void)
{
    uint32_t i;
    BOOL selected = FALSE;
    NVX_3D_CLIENT_SESSION client;
    NVX_XPDM_D3D9_BROKER_OPEN openRequest;
    NVX_XPDM_D3D9_BROKER_REGISTER registration;
    PFN_DIRECT3DCREATE9 create9;
    DISPLAY_DEVICEA display;
    int escapeResult;
    DWORD escapeCode;

    NvxWorkerLogPresentDisplayDevnodes();
    ZeroMemory(&display, sizeof(display));
    display.cb = sizeof(display);
    for (i = 0; i < 8U; ++i) {
        ZeroMemory(&display, sizeof(display));
        display.cb = sizeof(display);
        if (!EnumDisplayDevicesA(NULL, i, &display, 0))
            break;
        NvxWorkerLogDisplay(i, &display);
        if (NvxDisplayUsesNvxDriver(&display)) {
            selected = TRUE;
            break;
        }
    }
    if (!selected || !display.DeviceName[0]) {
        NvxWorkerLog("no enumerated display uses nvxdisp", 0);
        return FALSE;
    }
    NvxWorkerLogDisplay(i, &display);
    g_DisplayDc = CreateDCA(display.DeviceName, NULL, NULL, NULL);
    if (!g_DisplayDc) {
        NvxWorkerLog("CreateDC for NVX display failed", GetLastError());
        return FALSE;
    }
    NvxWorkerLog("NVX display DC opened", 0);

    escapeCode = OPENGL_GETINFO;
    escapeResult = Escape(g_DisplayDc, QUERYESCSUPPORT,
        sizeof(escapeCode), (LPCSTR)&escapeCode, NULL);
    NvxWorkerLog("OPENGL_GETINFO QUERYESCSUPPORT result",
        (DWORD)escapeResult);

    escapeCode = NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN;
    escapeResult = Escape(g_DisplayDc, QUERYESCSUPPORT,
        sizeof(escapeCode), (LPCSTR)&escapeCode, NULL);
    NvxWorkerLog("D3D9 broker open QUERYESCSUPPORT result",
        (DWORD)escapeResult);

    ZeroMemory(&client, sizeof(client));
    client.Size = sizeof(client);
    client.Version = NVX_3D_ABI_VERSION;
    client.Operation = NVX_3D_CLIENT_OPEN;
    /* QUERYESCSUPPORT is consumed by GDI on XP and does not reach DrvEscape
     * for this private escape. Submit it directly and use ExtEscape's return
     * value as the authoritative support/result signal. */
    escapeResult = ExtEscape(g_DisplayDc, NVX_ESCAPE_3D_CLIENT_OPEN,
        sizeof(client), (LPCSTR)&client, sizeof(client), (LPSTR)&client);
    NvxWorkerLog("3D client open ExtEscape result", (DWORD)escapeResult);
    if (escapeResult <= 0) {
        NvxWorkerLog("3D client open failed", GetLastError());
        return FALSE;
    }
    if (!client.ClientToken) {
        NvxWorkerLog("3D client open returned no token", 0);
        return FALSE;
    }
    g_ClientToken = client.ClientToken;

    ZeroMemory(&openRequest, sizeof(openRequest));
    openRequest.Size = sizeof(openRequest);
    openRequest.Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    openRequest.ClientToken = g_ClientToken;
    escapeResult = ExtEscape(g_DisplayDc,
        NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN, sizeof(openRequest),
        (LPCSTR)&openRequest, sizeof(openRequest), (LPSTR)&openRequest);
    NvxWorkerLog("broker open ExtEscape result", (DWORD)escapeResult);
    if (escapeResult <= 0) {
        NvxWorkerLog("broker open escape failed", GetLastError());
        return FALSE;
    }
    g_BrokerOpened = TRUE;
    if (
        openRequest.Size != sizeof(openRequest) ||
        openRequest.Version != NVX_XPDM_D3D9_BROKER_IOCTL_VERSION ||
        openRequest.ClientToken != g_ClientToken ||
        !openRequest.UserAddress ||
        openRequest.SharedBytes < sizeof(NVX_XPDM_D3D9_BROKER_SHARED))
    {
        NvxWorkerLog("broker open response invalid", 0);
        return FALSE;
    }
    for (i = 0; i < 3; ++i)
        if (openRequest.Reserved[i]) {
            NvxWorkerLog("broker open reserved fields invalid", 0);
            return FALSE;
        }
    if (!NvxXpdmD3d9BrokerSharedValid(
            (const NVX_XPDM_D3D9_BROKER_SHARED *)(ULONG_PTR)openRequest.UserAddress,
            openRequest.SharedBytes)) {
        NvxWorkerLog("broker shared mapping invalid", 0);
        return FALSE;
    }
    g_Shared = (NVX_XPDM_D3D9_BROKER_SHARED *)(ULONG_PTR)openRequest.UserAddress;

    g_MesaModule = LoadLibraryA("mesa99.dll");
    if (!g_MesaModule) {
        NvxWorkerLog("LoadLibrary mesa99.dll failed", GetLastError());
        return FALSE;
    }
    {
        FARPROC entry = GetProcAddress(g_MesaModule, "Direct3DCreate9");
        if (!entry) {
            NvxWorkerLog("Direct3DCreate9 export missing", GetLastError());
            return FALSE;
        }
        create9 = (PFN_DIRECT3DCREATE9)(uintptr_t)entry;
    }
    g_D3D = create9(D3D_SDK_VERSION);
    if (!g_D3D) {
        NvxWorkerLog("Mesa Direct3DCreate9 failed", 0);
        return FALSE;
    }

    /* Publish worker readiness only after the Mesa Nine runtime is usable.
     * Otherwise ContextCreate could enqueue a request into a registered
     * worker that has not finished backend initialization. */
    ZeroMemory(&registration, sizeof(registration));
    registration.Size = sizeof(registration);
    registration.Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    registration.ClientToken = g_ClientToken;
    if (ExtEscape(g_DisplayDc, NVX_ESCAPE_XPDM_D3D9_BROKER_REGISTER,
            sizeof(registration), (LPCSTR)&registration, 0, NULL) <= 0) {
        NvxWorkerLog("broker worker registration failed", GetLastError());
        return FALSE;
    }
    NvxWorkerLog("broker worker registered", 0);
    return TRUE;
}

static void NvxCloseBroker(void)
{
    uint32_t i;
    for (i = 0; i < NVX_WORKER_CONTEXTS; ++i) {
        uint32_t textureIndex;
        for (textureIndex = 0; textureIndex < 32U; ++textureIndex) {
            if (g_Contexts[i].Textures[textureIndex].Texture)
                IDirect3DTexture9_Release(
                    g_Contexts[i].Textures[textureIndex].Texture);
        }
        if (g_Contexts[i].Device)
            IDirect3DDevice9_Release(g_Contexts[i].Device);
        if (g_Contexts[i].TargetSurface)
            IDirect3DSurface9_Release(g_Contexts[i].TargetSurface);
        if (g_Contexts[i].Readback)
            IDirect3DSurface9_Release(g_Contexts[i].Readback);
        ZeroMemory(&g_Contexts[i], sizeof(g_Contexts[i]));
    }
    if (g_D3D) {
        IDirect3D9_Release(g_D3D);
        g_D3D = NULL;
    }
    if (g_MesaModule) {
        FreeLibrary(g_MesaModule);
        g_MesaModule = NULL;
    }
    g_Shared = NULL;
    if (g_DisplayDc && g_BrokerOpened) {
        NVX_XPDM_D3D9_BROKER_CLOSE closeRequest;
        ZeroMemory(&closeRequest, sizeof(closeRequest));
        closeRequest.Size = sizeof(closeRequest);
        closeRequest.Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
        closeRequest.ClientToken = g_ClientToken;
        (void)ExtEscape(g_DisplayDc, NVX_ESCAPE_XPDM_D3D9_BROKER_CLOSE,
            sizeof(closeRequest), (LPCSTR)&closeRequest, 0, NULL);
        g_BrokerOpened = FALSE;
    }
    if (g_DisplayDc && g_ClientToken) {
        NVX_3D_CLIENT_SESSION closeClient;
        ZeroMemory(&closeClient, sizeof(closeClient));
        closeClient.Size = sizeof(closeClient);
        closeClient.Version = NVX_3D_ABI_VERSION;
        closeClient.Operation = NVX_3D_CLIENT_CLOSE;
        closeClient.ClientToken = g_ClientToken;
        (void)ExtEscape(g_DisplayDc, NVX_ESCAPE_3D_CLIENT_CLOSE,
            sizeof(closeClient), (LPCSTR)&closeClient, 0, NULL);
        g_ClientToken = 0;
    }
    if (g_DisplayDc) {
        DeleteDC(g_DisplayDc);
        g_DisplayDc = NULL;
    }
    if (g_Window) {
        DestroyWindow(g_Window);
        g_Window = NULL;
    }
}

static LRESULT CALLBACK NvxWorkerWindowProc(HWND window, UINT message,
    WPARAM wParam, LPARAM lParam)
{
    return DefWindowProcA(window, message, wParam, lParam);
}

static BOOL NvxCreateWindow(void)
{
    WNDCLASSA wc;
    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = NvxWorkerWindowProc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "NVX_XPDM_D3D9_WORKER";
    if (!RegisterClassA(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
        return FALSE;
    g_Window = CreateWindowA(wc.lpszClassName, "NVX D3D9 worker",
        WS_POPUP, 0, 0, 64, 64, NULL, NULL, wc.hInstance, NULL);
    return g_Window != NULL;
}

static void NvxRun(void)
{
    uint8_t resultPayload[NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES];
    DWORD nextHealthTick = GetTickCount() + 1000U;
    while (g_Shared && !g_Shared->Shutdown) {
        uint32_t counter;
        uint32_t resultBytes = 0;
        uint32_t status;
        NVX_XPDM_D3D9_BROKER_SLOT *slot;
        if (!NvxXpdmD3d9BrokerClaimConsumer(g_Shared, NvxLoadAcquire,
                NvxStoreRelease, &counter, &slot)) {
            DWORD now = GetTickCount();
            if ((LONG)(now - nextHealthTick) >= 0) {
                /* The DDI clears its worker/PDEV registration when that PDEV
                 * goes away. Exit then so the singleton and broker session
                 * are released and the user can launch a fresh worker. */
                if (!NvxSignal(1U))
                    break;
                nextHealthTick = now + 1000U;
            }
            Sleep(2);
            continue;
        }
        (void)counter;
        status = NvxProcessRequest(slot, resultPayload, &resultBytes);
        if (resultBytes)
            CopyMemory(slot->Payload, resultPayload, resultBytes);
        NvxXpdmD3d9BrokerPublishCompletion(slot, slot->Sequence,
            status, resultBytes, 0, NvxStoreRelease);
        if (!NvxSignal(slot->Sequence))
            break;
    }
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR commandLine,
    int showCommand)
{
    int exitCode = 1;
    (void)instance;
    (void)previous;
    (void)commandLine;
    (void)showCommand;

    /* One broker consumer is supported per adapter. Keep a second manual or
     * Startup-folder launch from replacing the live worker registration. */
    g_InstanceMutex = CreateMutexA(NULL, TRUE,
        "NVX_XPDM_D3D9_WORKER_SINGLETON");
    if (!g_InstanceMutex)
    {
        NvxWorkerLog("CreateMutex failed", GetLastError());
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        NvxWorkerLog("another worker already owns singleton", 0);
        CloseHandle(g_InstanceMutex);
        g_InstanceMutex = NULL;
        return 0;
    }

    if (!NvxCreateWindow()) {
        NvxWorkerLog("CreateWindow failed", GetLastError());
    } else if (NvxOpenBroker()) {
        exitCode = 0;
        NvxRun();
    } else {
        NvxWorkerLog("worker startup failed", GetLastError());
    }
    NvxCloseBroker();
    ReleaseMutex(g_InstanceMutex);
    CloseHandle(g_InstanceMutex);
    g_InstanceMutex = NULL;
    return exitCode;
}
