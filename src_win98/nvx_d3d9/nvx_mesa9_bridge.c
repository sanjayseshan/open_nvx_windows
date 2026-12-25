/* D3D9-only side of the Win9x HAL bridge. */
#define COBJMACROS
#define DIRECT3D_VERSION 0x0900
#include <windows.h>
#include <d3d9.h>
#include "nvx_mesa9_bridge.h"
#include "../../src_shared/nvx_nine_com.h"

typedef IDirect3D9 *(WINAPI *PFN_DIRECT3DCREATE9)(UINT);

static void NvxMesa9ZeroMemory(void *dst, SIZE_T bytes)
{
    BYTE *p = (BYTE *)dst;
    while (bytes--)
        *p++ = 0;
}

static void NvxMesa9CopyMemory(void *dst, const void *src, SIZE_T bytes)
{
    BYTE *d = (BYTE *)dst;
    const BYTE *s = (const BYTE *)src;
    while (bytes--)
        *d++ = *s++;
}

struct _NVX_MESA9_API {
    HMODULE module;
    IDirect3D9 *d3d;
};
struct _NVX_MESA9_DEVICE { IDirect3DDevice9 *device; };
struct _NVX_MESA9_SURFACE { IDirect3DSurface9 *surface; };
struct _NVX_MESA9_TEXTURE { IDirect3DTexture9 *texture; };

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
    DWORD format, BOOL enableDepth, NVX_MESA9_DEVICE **deviceOut,
    NVX_MESA9_SURFACE **readbackOut)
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
    pp.EnableAutoDepthStencil = enableDepth;
    pp.AutoDepthStencilFormat = D3DFMT_D16;
    pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
    hr = IDirect3D9_CreateDevice(api->d3d, D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL,
        NULL, D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE,
        &pp, &device->device);
    if (FAILED(hr) || !device->device)
        goto failed;
    hr = NvxNineComSetRenderState(device->device, D3DRS_ZENABLE, FALSE);
    if (FAILED(hr)) goto failed;
    hr = NvxNineComSetRenderState(device->device, D3DRS_CULLMODE, D3DCULL_NONE);
    if (FAILED(hr)) goto failed;
    hr = NvxNineComSetRenderState(device->device, D3DRS_ALPHABLENDENABLE, FALSE);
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
    return NvxNineComClear(device->device, count,
        (const D3DRECT *)rects, flags, color, depth, stencil);
}

HRESULT NvxMesa9DrawPrimitive(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount, DWORD fvf, DWORD stride,
    DWORD primitiveType)
{
    HRESULT hr;
    if (!device || !device->device || !vertices || !primitiveCount)
        return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_SetFVF(device->device, fvf);
    if (FAILED(hr)) return hr;
    hr = IDirect3DDevice9_BeginScene(device->device);
    if (FAILED(hr)) return hr;
    hr = NvxNineComDrawPrimitiveUP(device->device,
        primitiveType, primitiveCount, vertices, stride);
    {
        HRESULT endHr = IDirect3DDevice9_EndScene(device->device);
        return FAILED(hr) ? hr : endHr;
    }
}

HRESULT NvxMesa9DrawXyzrhwDiffuse(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount)
{
    return NvxMesa9DrawPrimitive(device, vertices, primitiveCount,
        D3DFVF_XYZRHW | D3DFVF_DIFFUSE, 20U, D3DPT_TRIANGLELIST);
}

HRESULT NvxMesa9DrawXyzrhwDiffuseTex1(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount)
{
    return NvxMesa9DrawPrimitive(device, vertices, primitiveCount,
        D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, 28U,
        D3DPT_TRIANGLELIST);
}

HRESULT NvxMesa9DrawXyzrhwDiffuseLines(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount, BOOL textured,
    BOOL lineStrip)
{
    return NvxMesa9DrawPrimitive(device, vertices, primitiveCount,
        D3DFVF_XYZRHW | D3DFVF_DIFFUSE |
            (textured ? D3DFVF_TEX1 : 0U),
        textured ? 28U : 20U,
        lineStrip ? D3DPT_LINESTRIP : D3DPT_LINELIST);
}

HRESULT NvxMesa9DrawXyzrhwDiffusePoints(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD pointCount, BOOL textured)
{
    return NvxMesa9DrawPrimitive(device, vertices, pointCount,
        D3DFVF_XYZRHW | D3DFVF_DIFFUSE |
            (textured ? D3DFVF_TEX1 : 0U),
        textured ? 28U : 20U, D3DPT_POINTLIST);
}

HRESULT NvxMesa9SetRenderState(NVX_MESA9_DEVICE *device, DWORD state,
    DWORD value)
{
    if (!device || !device->device)
        return D3DERR_INVALIDCALL;
    return NvxNineComSetLegacyRenderState(device->device, state, value);
}

HRESULT NvxMesa9SetTransform(NVX_MESA9_DEVICE *device, DWORD state,
    const D3DMATRIX *matrix)
{
    if (!device || !device->device || !matrix ||
        (state != D3DTS_WORLD && state != D3DTS_VIEW &&
         state != D3DTS_PROJECTION))
        return D3DERR_INVALIDCALL;
    return IDirect3DDevice9_SetTransform(device->device,
        (D3DTRANSFORMSTATETYPE)state, matrix);
}

HRESULT NvxMesa9MultiplyTransform(NVX_MESA9_DEVICE *device, DWORD state,
    const D3DMATRIX *matrix)
{
    if (!device || !device->device || !matrix ||
        (state != D3DTS_WORLD && state != D3DTS_VIEW &&
         state != D3DTS_PROJECTION))
        return D3DERR_INVALIDCALL;
    return NvxNineComMultiplyTransform(device->device,
        (D3DTRANSFORMSTATETYPE)state, matrix);
}

HRESULT NvxMesa9SetClipPlane(NVX_MESA9_DEVICE *device, DWORD index,
    const float plane[4])
{
    if (!device || !device->device || !plane || index >= 8U)
        return D3DERR_INVALIDCALL;
    return NvxNineComSetClipPlane(device->device, index, plane);
}

HRESULT NvxMesa9SetDepthRange(NVX_MESA9_DEVICE *device, float minZ,
    float maxZ)
{
    if (!device || !device->device)
        return D3DERR_INVALIDCALL;
    return NvxNineComSetDepthRange(device->device, minZ, maxZ);
}

HRESULT NvxMesa9SetScissorRect(NVX_MESA9_DEVICE *device, const RECT *rect)
{
    if (!device || !device->device)
        return D3DERR_INVALIDCALL;
    return NvxNineComSetScissorRect(device->device, rect);
}

HRESULT NvxMesa9SetMaterial(NVX_MESA9_DEVICE *device, const void *material7)
{
    D3DMATERIAL9 material;
    if (!device || !device->device || !material7)
        return D3DERR_INVALIDCALL;
    NvxMesa9CopyMemory(&material, material7, sizeof(material));
    return NvxNineComSetMaterial(device->device, &material);
}

HRESULT NvxMesa9SetLight(NVX_MESA9_DEVICE *device, DWORD index,
    DWORD operation, const void *light7)
{
    D3DLIGHT9 light;
    if (!device || !device->device || index >= 8U || operation > 2U)
        return D3DERR_INVALIDCALL;
    if (operation == 2U) {
        if (!light7)
            return D3DERR_INVALIDCALL;
        NvxMesa9CopyMemory(&light, light7, sizeof(light));
        return NvxNineComSetLight(device->device, index, operation, &light);
    }
    return NvxNineComSetLight(device->device, index, operation, NULL);
}

HRESULT NvxMesa9SetTextureStageState(NVX_MESA9_DEVICE *device, DWORD stage,
    DWORD state, DWORD value)
{
    if (!device || !device->device || stage >= 8U)
        return D3DERR_INVALIDCALL;
    return NvxNineComSetLegacyTextureStageState(device->device, stage, state,
        value);
}

HRESULT NvxMesa9ValidateDevice(NVX_MESA9_DEVICE *device, DWORD *passCount)
{
    if (!device || !device->device || !passCount)
        return D3DERR_INVALIDCALL;
    *passCount = 0;
    return IDirect3DDevice9_ValidateDevice(device->device, passCount);
}

HRESULT NvxMesa9CreateTexture(NVX_MESA9_DEVICE *device, DWORD width,
    DWORD height, DWORD format, const BYTE *pixels, DWORD pitch,
    NVX_MESA9_TEXTURE **textureOut)
{
    NVX_MESA9_TEXTURE *texture;
    HRESULT hr;
    if (!device || !device->device || !textureOut)
        return D3DERR_INVALIDCALL;
    *textureOut = NULL;
    texture = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*texture));
    if (!texture)
        return E_OUTOFMEMORY;
    hr = NvxNineComCreateTextureFromMemory(device->device, width, height,
        (D3DFORMAT)format, pixels, pitch, &texture->texture);
    if (FAILED(hr)) {
        HeapFree(GetProcessHeap(), 0, texture);
        return hr;
    }
    *textureOut = texture;
    return D3D_OK;
}

HRESULT NvxMesa9SetTexture(NVX_MESA9_DEVICE *device, DWORD stage,
    NVX_MESA9_TEXTURE *texture)
{
    if (!device || !device->device || stage >= 8U)
        return D3DERR_INVALIDCALL;
    return NvxNineComSetTexture(device->device, stage,
        texture ? (IDirect3DBaseTexture9 *)texture->texture : NULL);
}

void NvxMesa9DestroyTexture(NVX_MESA9_TEXTURE *texture)
{
    if (!texture)
        return;
    if (texture->texture)
        IDirect3DTexture9_Release(texture->texture);
    HeapFree(GetProcessHeap(), 0, texture);
}

HRESULT NvxMesa9SetViewport(NVX_MESA9_DEVICE *device, DWORD x, DWORD y,
    DWORD width, DWORD height)
{
    D3DVIEWPORT9 viewport;
    if (!device || !device->device || !width || !height)
        return D3DERR_INVALIDCALL;
    viewport.X = x;
    viewport.Y = y;
    viewport.Width = width;
    viewport.Height = height;
    viewport.MinZ = 0.0f;
    viewport.MaxZ = 1.0f;
    return NvxNineComSetViewport(device->device, &viewport);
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
    if (locked.Pitch <= 0 || (DWORD)locked.Pitch < rowBytes ||
        destinationPitch < (LONG)rowBytes) {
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
