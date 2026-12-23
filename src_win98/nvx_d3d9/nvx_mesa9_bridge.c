/* D3D9-only side of the Win9x HAL bridge. */
#define COBJMACROS
#define DIRECT3D_VERSION 0x0900
#include <windows.h>
#include <d3d9.h>
#include "nvx_mesa9_bridge.h"

typedef IDirect3D9 *(WINAPI *PFN_DIRECT3DCREATE9)(UINT);

static void NvxMesa9ZeroMemory(void *dst, SIZE_T bytes)
{
    BYTE *p = (BYTE *)dst;
    while (bytes--)
        *p++ = 0;
}

struct _NVX_MESA9_API {
    HMODULE module;
    IDirect3D9 *d3d;
};
struct _NVX_MESA9_DEVICE { IDirect3DDevice9 *device; };
struct _NVX_MESA9_SURFACE { IDirect3DSurface9 *surface; };

NVX_MESA9_API *NvxMesa9Create(void)
{
    NVX_MESA9_API *api = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*api));
    PFN_DIRECT3DCREATE9 create9;
    if (!api)
        return NULL;
    api->module = LoadLibraryA("mesa99.dll");
    if (!api->module)
        goto failed;
    create9 = (PFN_DIRECT3DCREATE9)GetProcAddress(api->module, "Direct3DCreate9");
    if (!create9)
        goto failed;
    api->d3d = create9(D3D_SDK_VERSION);
    if (!api->d3d)
        goto failed;
    return api;
failed:
    if (api->module)
        FreeLibrary(api->module);
    HeapFree(GetProcessHeap(), 0, api);
    return NULL;
}

void NvxMesa9Destroy(NVX_MESA9_API *api)
{
    if (!api)
        return;
    if (api->d3d)
        IDirect3D9_Release(api->d3d);
    if (api->module)
        FreeLibrary(api->module);
    HeapFree(GetProcessHeap(), 0, api);
}

BOOL NvxMesa9CreateDevice(NVX_MESA9_API *api, UINT width, UINT height,
    DWORD format, NVX_MESA9_DEVICE **deviceOut, NVX_MESA9_SURFACE **readbackOut)
{
    NVX_MESA9_DEVICE *device = NULL;
    NVX_MESA9_SURFACE *readback = NULL;
    D3DPRESENT_PARAMETERS pp;
    IDirect3DSurface9 *backBuffer = NULL;
    HRESULT hr;
    if (!api || !api->d3d || !deviceOut || !readbackOut)
        return FALSE;
    *deviceOut = NULL;
    *readbackOut = NULL;
    device = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*device));
    readback = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*readback));
    if (!device || !readback)
        goto failed;
    NvxMesa9ZeroMemory(&pp, sizeof(pp));
    pp.BackBufferWidth = width;
    pp.BackBufferHeight = height;
    pp.BackBufferFormat = (D3DFORMAT)format;
    pp.BackBufferCount = 1;
    pp.MultiSampleType = D3DMULTISAMPLE_NONE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.Windowed = TRUE;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    hr = IDirect3D9_CreateDevice(api->d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
        NULL, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
        &pp, &device->device);
    if (FAILED(hr) || !device->device)
        goto failed;
    hr = IDirect3DDevice9_SetRenderState(device->device, D3DRS_LIGHTING, FALSE);
    if (FAILED(hr)) goto failed;
    hr = IDirect3DDevice9_SetRenderState(device->device, D3DRS_ZENABLE, FALSE);
    if (FAILED(hr)) goto failed;
    hr = IDirect3DDevice9_SetRenderState(device->device, D3DRS_CULLMODE, D3DCULL_NONE);
    if (FAILED(hr)) goto failed;
    hr = IDirect3DDevice9_SetRenderState(device->device, D3DRS_ALPHABLENDENABLE, FALSE);
    if (FAILED(hr)) goto failed;
    hr = IDirect3DDevice9_GetBackBuffer(device->device, 0, 0,
        D3DBACKBUFFER_TYPE_MONO, &backBuffer);
    if (FAILED(hr) || !backBuffer)
        goto failed;
    hr = IDirect3DDevice9_CreateOffscreenPlainSurface(device->device, width,
        height, (D3DFORMAT)format, D3DPOOL_SYSTEMMEM, &readback->surface, NULL);
    IDirect3DSurface9_Release(backBuffer);
    backBuffer = NULL;
    if (FAILED(hr) || !readback->surface)
        goto failed;
    *deviceOut = device;
    *readbackOut = readback;
    return TRUE;
failed:
    if (backBuffer)
        IDirect3DSurface9_Release(backBuffer);
    if (readback && readback->surface)
        IDirect3DSurface9_Release(readback->surface);
    if (device && device->device)
        IDirect3DDevice9_Release(device->device);
    if (readback)
        HeapFree(GetProcessHeap(), 0, readback);
    if (device)
        HeapFree(GetProcessHeap(), 0, device);
    return FALSE;
}

void NvxMesa9DestroyDevice(NVX_MESA9_API *api, NVX_MESA9_DEVICE *device,
    NVX_MESA9_SURFACE *readback)
{
    (void)api;
    if (readback) {
        if (readback->surface)
            IDirect3DSurface9_Release(readback->surface);
        HeapFree(GetProcessHeap(), 0, readback);
    }
    if (device) {
        if (device->device)
            IDirect3DDevice9_Release(device->device);
        HeapFree(GetProcessHeap(), 0, device);
    }
}

HRESULT NvxMesa9Clear(NVX_MESA9_DEVICE *device, DWORD count,
    const RECT *rects, DWORD flags, DWORD color, float depth, DWORD stencil)
{
    if (!device || !device->device)
        return D3DERR_INVALIDCALL;
    return IDirect3DDevice9_Clear(device->device, count,
        (const D3DRECT *)rects, flags, color, depth, stencil);
}

HRESULT NvxMesa9DrawXyzrhwDiffuse(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount)
{
    HRESULT hr;
    if (!device || !device->device || !vertices || !primitiveCount)
        return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_SetFVF(device->device,
        D3DFVF_XYZRHW | D3DFVF_DIFFUSE);
    if (FAILED(hr)) return hr;
    hr = IDirect3DDevice9_BeginScene(device->device);
    if (FAILED(hr)) return hr;
    hr = IDirect3DDevice9_DrawPrimitiveUP(device->device,
        D3DPT_TRIANGLELIST, primitiveCount, vertices, 20U);
    {
        HRESULT endHr = IDirect3DDevice9_EndScene(device->device);
        return FAILED(hr) ? hr : endHr;
    }
}

HRESULT NvxMesa9SetRenderState(NVX_MESA9_DEVICE *device, DWORD state,
    DWORD value)
{
    if (!device || !device->device)
        return D3DERR_INVALIDCALL;
    switch (state) {
    case D3DRS_ZENABLE:
    case D3DRS_FILLMODE:
    case D3DRS_SHADEMODE:
    case D3DRS_ZWRITEENABLE:
    case D3DRS_ALPHATESTENABLE:
    case D3DRS_SRCBLEND:
    case D3DRS_DESTBLEND:
    case D3DRS_CULLMODE:
    case D3DRS_ZFUNC:
    case D3DRS_ALPHAREF:
    case D3DRS_ALPHAFUNC:
    case D3DRS_ALPHABLENDENABLE:
    case D3DRS_FOGENABLE:
    case D3DRS_FOGCOLOR:
    case D3DRS_FOGSTART:
    case D3DRS_FOGEND:
    case D3DRS_FOGDENSITY:
    case D3DRS_STENCILENABLE:
    case D3DRS_STENCILFAIL:
    case D3DRS_STENCILZFAIL:
    case D3DRS_STENCILPASS:
    case D3DRS_STENCILFUNC:
    case D3DRS_STENCILREF:
    case D3DRS_STENCILMASK:
    case D3DRS_STENCILWRITEMASK:
    case D3DRS_TEXTUREFACTOR:
    case D3DRS_LIGHTING:
    case D3DRS_COLORVERTEX:
    case D3DRS_AMBIENT:
    case D3DRS_CLIPPING:
    case D3DRS_CLIPPLANEENABLE:
    case D3DRS_POINTSIZE:
    case D3DRS_POINTSIZE_MIN:
    case D3DRS_POINTSPRITEENABLE:
    case D3DRS_MULTISAMPLEANTIALIAS:
        return IDirect3DDevice9_SetRenderState(device->device,
            (D3DRENDERSTATETYPE)state, value);
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

HRESULT NvxMesa9SetTextureStageState(NVX_MESA9_DEVICE *device, DWORD stage,
    DWORD state, DWORD value)
{
    if (!device || !device->device || stage >= 8U)
        return D3DERR_INVALIDCALL;
    switch (state) {
    case D3DTSS_COLOROP:
    case D3DTSS_COLORARG1:
    case D3DTSS_COLORARG2:
    case D3DTSS_ALPHAOP:
    case D3DTSS_ALPHAARG1:
    case D3DTSS_ALPHAARG2:
    case D3DTSS_TEXCOORDINDEX:
    case D3DTSS_TEXTURETRANSFORMFLAGS:
    case D3DTSS_COLORARG0:
    case D3DTSS_ALPHAARG0:
    case D3DTSS_RESULTARG:
    case D3DTSS_CONSTANT:
        return IDirect3DDevice9_SetTextureStageState(device->device, stage,
            (D3DTEXTURESTAGESTATETYPE)state, value);
    case 13U: /* legacy D3DTSS_ADDRESSU -> D3D9 sampler state */
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_ADDRESSU, value);
    case 14U:
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_ADDRESSV, value);
    case 15U:
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_BORDERCOLOR, value);
    case 16U:
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_MAGFILTER, value);
    case 17U:
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_MINFILTER, value);
    case 18U:
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_MIPFILTER, value);
    case 19U:
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_MIPMAPLODBIAS, value);
    case 20U:
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_MAXMIPLEVEL, value);
    case 21U:
        return IDirect3DDevice9_SetSamplerState(device->device, stage,
            D3DSAMP_MAXANISOTROPY, value);
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

HRESULT NvxMesa9CopyBack(NVX_MESA9_DEVICE *device, NVX_MESA9_SURFACE *readback,
    BYTE *destination, DWORD width, DWORD height, DWORD bytesPerPixel,
    LONG destinationPitch)
{
    IDirect3DSurface9 *backBuffer = NULL;
    D3DLOCKED_RECT locked;
    HRESULT hr;
    DWORD rowBytes, y, x;
    if (!device || !device->device || !readback || !readback->surface || !destination)
        return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_GetBackBuffer(device->device, 0, 0,
        D3DBACKBUFFER_TYPE_MONO, &backBuffer);
    if (FAILED(hr) || !backBuffer)
        return FAILED(hr) ? hr : D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_GetRenderTargetData(device->device, backBuffer, readback->surface);
    IDirect3DSurface9_Release(backBuffer);
    if (FAILED(hr))
        return hr;
    hr = IDirect3DSurface9_LockRect(readback->surface, &locked, NULL, D3DLOCK_READONLY);
    if (FAILED(hr))
        return hr;
    rowBytes = width * bytesPerPixel;
    if (destinationPitch < (LONG)rowBytes) {
        IDirect3DSurface9_UnlockRect(readback->surface);
        return D3DERR_INVALIDCALL;
    }
    for (y = 0; y < height; ++y) {
        const BYTE *source = (const BYTE *)locked.pBits + y * locked.Pitch;
        BYTE *target = destination + y * destinationPitch;
        for (x = 0; x < rowBytes; ++x)
            target[x] = source[x];
    }
    IDirect3DSurface9_UnlockRect(readback->surface);
    return D3D_OK;
}
