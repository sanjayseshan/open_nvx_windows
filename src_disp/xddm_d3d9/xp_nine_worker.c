/*
 * Experimental XPDM D3D9 broker worker.
 *
 * This is deliberately not part of the normal build or package path. It owns
 * the one registered broker queue, services context lifetime requests through
 * mesa99.dll, and rejects draw operations until a safe surface readback path
 * is available.
 */
#define COBJMACROS
#define DIRECT3D_VERSION 0x0900
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <wingdi.h>
#include <d3d9.h>
#include <stdint.h>
#include <stdio.h>

#include "nvx_xpdm_d3d9_broker.h"
#include "../../src_driver/nvx_3d_abi.h"

typedef IDirect3D9 *(WINAPI *PFN_DIRECT3DCREATE9)(UINT);

typedef struct NVX_WORKER_CONTEXT {
    uint32_t Id;
    IDirect3DDevice9 *Device;
} NVX_WORKER_CONTEXT;

#define NVX_WORKER_CONTEXTS 64U
#define NVX_D3DFMT_X8R8G8B8 22U
#define NVX_D3DFMT_R5G6B5 23U

static NVX_WORKER_CONTEXT g_Contexts[NVX_WORKER_CONTEXTS];
static HMODULE g_MesaModule;
static IDirect3D9 *g_D3D;
static HWND g_Window;
static HDC g_DisplayDc;
static NVX_XPDM_D3D9_BROKER_SHARED *g_Shared;
static uint64_t g_ClientToken;
static BOOL g_BrokerOpened;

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
    if (format == NVX_D3DFMT_X8R8G8B8)
        return D3DFMT_X8R8G8B8;
    if (format == NVX_D3DFMT_R5G6B5)
        return D3DFMT_R5G6B5;
    return D3DFMT_UNKNOWN;
}

static HRESULT NvxCreateDevice(uint32_t width, uint32_t height,
    uint32_t format, IDirect3DDevice9 **deviceOut)
{
    D3DPRESENT_PARAMETERS pp;
    D3DFORMAT d3dFormat = NvxFormat(format);
    if (!g_D3D || !deviceOut || !width || !height ||
        width > 8192U || height > 8192U || d3dFormat == D3DFMT_UNKNOWN)
        return D3DERR_INVALIDCALL;
    ZeroMemory(&pp, sizeof(pp));
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.BackBufferFormat = d3dFormat;
    pp.BackBufferCount = 1;
    pp.MultiSampleType = D3DMULTISAMPLE_NONE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.hDeviceWindow = g_Window;
    pp.Windowed = TRUE;
    pp.EnableAutoDepthStencil = FALSE;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    return IDirect3D9_CreateDevice(g_D3D, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
        g_Window, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
        &pp, deviceOut);
}

static uint32_t NvxProcessRequest(const NVX_XPDM_D3D9_BROKER_SLOT *slot)
{
    NVX_WORKER_CONTEXT *context;
    HRESULT hr;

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
            &context->Device);
        if (FAILED(hr)) {
            ZeroMemory(context, sizeof(*context));
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        }
        return NVX_XPDM_D3D9_STATUS_OK;
    }
    case NVX_XPDM_D3D9_OP_DESTROY_CONTEXT:
        context = NvxFindContext(slot->ContextId);
        if (!context)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        if (context->Device)
            IDirect3DDevice9_Release(context->Device);
        ZeroMemory(context, sizeof(*context));
        return NVX_XPDM_D3D9_STATUS_OK;
    case NVX_XPDM_D3D9_OP_SET_TARGET: {
        const NVX_XPDM_D3D9_BROKER_SET_TARGET *target =
            (const NVX_XPDM_D3D9_BROKER_SET_TARGET *)slot->Payload;
        IDirect3DDevice9 *replacement = NULL;
        context = NvxFindContext(slot->ContextId);
        if (!context)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = NvxCreateDevice(target->Width, target->Height, target->Format,
            &replacement);
        if (FAILED(hr))
            return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
        if (context->Device)
            IDirect3DDevice9_Release(context->Device);
        context->Device = replacement;
        return NVX_XPDM_D3D9_STATUS_OK;
    }
    case NVX_XPDM_D3D9_OP_FLUSH:
        context = NvxFindContext(slot->ContextId);
        if (!context || !context->Device)
            return NVX_XPDM_D3D9_STATUS_INVALID;
        hr = IDirect3DDevice9_Present(context->Device, NULL, NULL, NULL, NULL);
        return SUCCEEDED(hr) ? NVX_XPDM_D3D9_STATUS_OK :
            NVX_XPDM_D3D9_STATUS_DEVICE_LOST;
    case NVX_XPDM_D3D9_OP_DP2:
        /* Rendering requires a validated readback-to-DirectDraw target path. */
        return NVX_XPDM_D3D9_STATUS_UNSUPPORTED;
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
    NVX_3D_CLIENT_SESSION client;
    NVX_XPDM_D3D9_BROKER_OPEN openRequest;
    NVX_XPDM_D3D9_BROKER_REGISTER registration;
    PFN_DIRECT3DCREATE9 create9;

    g_DisplayDc = CreateDCA("DISPLAY", NULL, NULL, NULL);
    if (!g_DisplayDc)
        return FALSE;

    ZeroMemory(&client, sizeof(client));
    client.Size = sizeof(client);
    client.Version = NVX_3D_ABI_VERSION;
    client.Operation = NVX_3D_CLIENT_OPEN;
    if (ExtEscape(g_DisplayDc, NVX_ESCAPE_3D_CLIENT_OPEN, sizeof(client),
            (LPCSTR)&client, sizeof(client), (LPSTR)&client) <= 0 ||
        !client.ClientToken)
        return FALSE;
    g_ClientToken = client.ClientToken;

    ZeroMemory(&openRequest, sizeof(openRequest));
    openRequest.Size = sizeof(openRequest);
    openRequest.Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    openRequest.ClientToken = g_ClientToken;
    if (ExtEscape(g_DisplayDc, NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN,
            sizeof(openRequest), (LPCSTR)&openRequest,
            sizeof(openRequest), (LPSTR)&openRequest) <= 0)
        return FALSE;
    g_BrokerOpened = TRUE;
    if (
        openRequest.Size != sizeof(openRequest) ||
        openRequest.Version != NVX_XPDM_D3D9_BROKER_IOCTL_VERSION ||
        openRequest.ClientToken != g_ClientToken ||
        !openRequest.UserAddress ||
        openRequest.SharedBytes < sizeof(NVX_XPDM_D3D9_BROKER_SHARED))
        return FALSE;
    for (i = 0; i < 3; ++i)
        if (openRequest.Reserved[i])
            return FALSE;
    if (!NvxXpdmD3d9BrokerSharedValid(
            (const NVX_XPDM_D3D9_BROKER_SHARED *)(ULONG_PTR)openRequest.UserAddress,
            openRequest.SharedBytes))
        return FALSE;
    g_Shared = (NVX_XPDM_D3D9_BROKER_SHARED *)(ULONG_PTR)openRequest.UserAddress;

    ZeroMemory(&registration, sizeof(registration));
    registration.Size = sizeof(registration);
    registration.Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    registration.ClientToken = g_ClientToken;
    if (ExtEscape(g_DisplayDc, NVX_ESCAPE_XPDM_D3D9_BROKER_REGISTER,
            sizeof(registration), (LPCSTR)&registration, 0, NULL) <= 0)
        return FALSE;

    g_MesaModule = LoadLibraryA("mesa99.dll");
    if (!g_MesaModule)
        return FALSE;
    {
        FARPROC entry = GetProcAddress(g_MesaModule, "Direct3DCreate9");
        if (!entry)
            return FALSE;
        create9 = (PFN_DIRECT3DCREATE9)(uintptr_t)entry;
    }
    g_D3D = create9(D3D_SDK_VERSION);
    if (!g_D3D)
        return FALSE;
    return TRUE;
}

static void NvxCloseBroker(void)
{
    uint32_t i;
    for (i = 0; i < NVX_WORKER_CONTEXTS; ++i) {
        if (g_Contexts[i].Device)
            IDirect3DDevice9_Release(g_Contexts[i].Device);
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
    while (g_Shared && !g_Shared->Shutdown) {
        uint32_t counter;
        NVX_XPDM_D3D9_BROKER_SLOT *slot;
        if (!NvxXpdmD3d9BrokerClaimConsumer(g_Shared, NvxLoadAcquire,
                NvxStoreRelease, &counter, &slot)) {
            Sleep(2);
            continue;
        }
        (void)counter;
        NvxXpdmD3d9BrokerPublishCompletion(slot, slot->Sequence,
            NvxProcessRequest(slot), 0, 0, NvxStoreRelease);
        (void)NvxSignal(slot->Sequence);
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
    if (NvxCreateWindow() && NvxOpenBroker()) {
        exitCode = 0;
        NvxRun();
    }
    NvxCloseBroker();
    return exitCode;
}
