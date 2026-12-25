/* Shared IDirect3DDevice9 calls used by the WDDM and legacy D3D9 adapters.
 * DDI structures, resource ownership, synchronization, and presentation stay
 * in each operating-system adapter. Include after windows.h/d3d9.h. */
#ifndef NVX_NINE_COM_H
#define NVX_NINE_COM_H

static __inline HRESULT
NvxNineComSetRenderState(IDirect3DDevice9 *device,
                         D3DRENDERSTATETYPE state, DWORD value)
{
    return IDirect3DDevice9_SetRenderState(device, state, value);
}

static __inline HRESULT
NvxNineComSetMaterial(IDirect3DDevice9 *device,
                      const D3DMATERIAL9 *material)
{
    if (!device || !material)
        return D3DERR_INVALIDCALL;
    return IDirect3DDevice9_SetMaterial(device, material);
}

static __inline HRESULT
NvxNineComMultiplyTransform(IDirect3DDevice9 *device,
                            D3DTRANSFORMSTATETYPE state,
                            const D3DMATRIX *matrix)
{
    if (!device || !matrix)
        return D3DERR_INVALIDCALL;
    return IDirect3DDevice9_MultiplyTransform(device, state, matrix);
}

static __inline HRESULT
NvxNineComSetClipPlane(IDirect3DDevice9 *device, DWORD index,
                       const float plane[4])
{
    if (!device || !plane || index >= 8U)
        return D3DERR_INVALIDCALL;
    return IDirect3DDevice9_SetClipPlane(device, index, plane);
}

static __inline HRESULT
NvxNineComSetDepthRange(IDirect3DDevice9 *device, float minZ, float maxZ)
{
    D3DVIEWPORT9 viewport;
    HRESULT hr;
    if (!device || minZ != minZ || maxZ != maxZ || minZ < 0.0f ||
        maxZ > 1.0f || minZ > maxZ)
        return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_GetViewport(device, &viewport);
    if (FAILED(hr))
        return hr;
    viewport.MinZ = minZ;
    viewport.MaxZ = maxZ;
    return IDirect3DDevice9_SetViewport(device, &viewport);
}

static __inline HRESULT
NvxNineComSetScissorRect(IDirect3DDevice9 *device, const RECT *rect)
{
    IDirect3DSurface9 *target = NULL;
    D3DSURFACE_DESC desc;
    HRESULT hr;
    if (!device || !rect || rect->left < 0 || rect->top < 0 ||
        rect->left > rect->right || rect->top > rect->bottom)
        return D3DERR_INVALIDCALL;
    hr = IDirect3DDevice9_GetRenderTarget(device, 0, &target);
    if (FAILED(hr))
        return hr;
    hr = IDirect3DSurface9_GetDesc(target, &desc);
    IDirect3DSurface9_Release(target);
    if (FAILED(hr))
        return hr;
    if ((DWORD)rect->right > desc.Width ||
        (DWORD)rect->bottom > desc.Height)
        return D3DERR_INVALIDCALL;
    return IDirect3DDevice9_SetScissorRect(device, rect);
}

/* Legacy D3DHAL and WDDM both use the operation values enable=0, disable=1,
 * and set-data=2 after their OS-specific records have been normalized. */
static __inline HRESULT
NvxNineComSetLight(IDirect3DDevice9 *device, DWORD index, DWORD operation,
                   const D3DLIGHT9 *light)
{
    if (!device || index >= 8U || operation > 2U)
        return D3DERR_INVALIDCALL;
    if (operation == 2U) {
        if (!light)
            return D3DERR_INVALIDCALL;
        if (light->Type < D3DLIGHT_POINT ||
            light->Type > D3DLIGHT_DIRECTIONAL)
            return D3DERR_NOTAVAILABLE;
        return IDirect3DDevice9_SetLight(device, index, light);
    }
    return IDirect3DDevice9_LightEnable(device, index, operation == 0U);
}

static __inline HRESULT
NvxNineComSetLegacyRenderState(IDirect3DDevice9 *device, DWORD state,
                               DWORD value)
{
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
    case D3DRS_LASTPIXEL:
    case D3DRS_DITHERENABLE:
    case D3DRS_FOGENABLE:
    case D3DRS_FOGCOLOR:
    case D3DRS_FOGSTART:
    case D3DRS_FOGEND:
    case D3DRS_FOGDENSITY:
    case D3DRS_RANGEFOGENABLE:
    case D3DRS_TEXTUREFACTOR:
    case D3DRS_LIGHTING:
    case D3DRS_COLORVERTEX:
    case D3DRS_AMBIENT:
    case D3DRS_SPECULARENABLE:
    case D3DRS_LOCALVIEWER:
    case D3DRS_NORMALIZENORMALS:
    case D3DRS_DIFFUSEMATERIALSOURCE:
    case D3DRS_SPECULARMATERIALSOURCE:
    case D3DRS_AMBIENTMATERIALSOURCE:
    case D3DRS_EMISSIVEMATERIALSOURCE:
    case D3DRS_CLIPPING:
    case D3DRS_CLIPPLANEENABLE:
    case D3DRS_SCISSORTESTENABLE:
    case D3DRS_SLOPESCALEDEPTHBIAS:
    case D3DRS_POINTSPRITEENABLE:
    case D3DRS_MULTISAMPLEANTIALIAS:
        return NvxNineComSetRenderState(device,
            (D3DRENDERSTATETYPE)state, value);
    case D3DRS_POINTSIZE:
    case D3DRS_POINTSIZE_MIN: {
        union {
            DWORD Bits;
            float Value;
        } pointSize;
        pointSize.Bits = value;
        if (pointSize.Value != pointSize.Value || pointSize.Value < 0.0f ||
            pointSize.Value > 1.0f)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetRenderState(device,
            (D3DRENDERSTATETYPE)state, value);
    }
    case D3DRS_COLORWRITEENABLE:
        if (value & ~0x0fU)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetRenderState(device,
            (D3DRENDERSTATETYPE)state, value);
    case D3DRS_DEPTHBIAS:
        return NvxNineComSetRenderState(device,
            (D3DRENDERSTATETYPE)state, value);
    case D3DRS_FOGVERTEXMODE:
    case D3DRS_FOGTABLEMODE:
        if (value != D3DFOG_NONE && value != D3DFOG_EXP &&
            value != D3DFOG_EXP2 && value != D3DFOG_LINEAR)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetRenderState(device,
            (D3DRENDERSTATETYPE)state, value);
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

static __inline HRESULT
NvxNineComSetTextureStageState(IDirect3DDevice9 *device, DWORD stage,
                               D3DTEXTURESTAGESTATETYPE state, DWORD value);
static __inline HRESULT
NvxNineComSetSamplerState(IDirect3DDevice9 *device, DWORD stage,
                          D3DSAMPLERSTATETYPE state, DWORD value);

static __inline HRESULT
NvxNineComSetTexture(IDirect3DDevice9 *device, DWORD stage,
                     IDirect3DBaseTexture9 *texture)
{
    return IDirect3DDevice9_SetTexture(device, stage, texture);
}

static __inline HRESULT
NvxNineComCreateTextureFromMemory(IDirect3DDevice9 *device, UINT width,
                                  UINT height, D3DFORMAT format,
                                  const BYTE *pixels, UINT sourcePitch,
                                  IDirect3DTexture9 **textureOut)
{
    IDirect3DTexture9 *texture = NULL;
    D3DLOCKED_RECT locked;
    UINT bytesPerPixel, rowBytes, y;
    HRESULT hr;

    if (!device || !width || !height || !pixels || !textureOut)
        return D3DERR_INVALIDCALL;
    *textureOut = NULL;
    if (format == D3DFMT_A8R8G8B8 || format == D3DFMT_X8R8G8B8)
        bytesPerPixel = 4U;
    else if (format == D3DFMT_R5G6B5)
        bytesPerPixel = 2U;
    else
        return D3DERR_NOTAVAILABLE;
    if (width > 0xffffffffU / bytesPerPixel)
        return D3DERR_INVALIDCALL;
    rowBytes = width * bytesPerPixel;
    if (sourcePitch < rowBytes ||
        (SIZE_T)height > (SIZE_T)-1 / (SIZE_T)sourcePitch)
        return D3DERR_INVALIDCALL;

    hr = IDirect3DDevice9_CreateTexture(device, width, height, 1U, 0U,
        format, D3DPOOL_MANAGED, &texture, NULL);
    if (FAILED(hr) || !texture)
        return FAILED(hr) ? hr : D3DERR_INVALIDCALL;
    hr = IDirect3DTexture9_LockRect(texture, 0U, &locked, NULL, 0U);
    if (FAILED(hr)) {
        IDirect3DTexture9_Release(texture);
        return hr;
    }
    if (!locked.pBits || locked.Pitch <= 0 || (UINT)locked.Pitch < rowBytes) {
        IDirect3DTexture9_UnlockRect(texture, 0U);
        IDirect3DTexture9_Release(texture);
        return D3DERR_INVALIDCALL;
    }
    for (y = 0; y < height; ++y) {
        const BYTE *source = pixels + (SIZE_T)y * sourcePitch;
        BYTE *destination = (BYTE *)locked.pBits + (SIZE_T)y * locked.Pitch;
        UINT x;
        for (x = 0; x < rowBytes; ++x)
            destination[x] = source[x];
    }
    hr = IDirect3DTexture9_UnlockRect(texture, 0U);
    if (FAILED(hr)) {
        IDirect3DTexture9_Release(texture);
        return hr;
    }
    *textureOut = texture;
    return D3D_OK;
}

static __inline HRESULT
NvxNineComSetLegacyTextureStageState(IDirect3DDevice9 *device, DWORD stage,
                                     DWORD state, DWORD value)
{
    if (stage >= 8U)
        return D3DERR_INVALIDCALL;
    if (state == 0U) /* legacy D3DTSS_TEXTUREMAP; zero means unbind */
        return value == 0U ? NvxNineComSetTexture(device, stage, NULL) :
            D3DERR_NOTAVAILABLE;
    switch (state) {
    case D3DTSS_COLOROP:
    case D3DTSS_COLORARG1:
    case D3DTSS_COLORARG2:
    case D3DTSS_ALPHAOP:
    case D3DTSS_ALPHAARG1:
    case D3DTSS_ALPHAARG2:
    case D3DTSS_COLORARG0:
    case D3DTSS_ALPHAARG0:
    case D3DTSS_RESULTARG:
    case D3DTSS_CONSTANT:
        if ((state == D3DTSS_COLOROP || state == D3DTSS_ALPHAOP) &&
            value != D3DTOP_DISABLE && value != D3DTOP_SELECTARG1 &&
            value != D3DTOP_SELECTARG2 &&
            value != D3DTOP_MODULATE)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetTextureStageState(device, stage,
            (D3DTEXTURESTAGESTATETYPE)state, value);
    case D3DTSS_TEXCOORDINDEX:
    case D3DTSS_TEXTURETRANSFORMFLAGS:
        if (value != 0U)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetTextureStageState(device, stage,
            (D3DTEXTURESTAGESTATETYPE)state, value);
    case 13U: /* legacy D3DTSS_ADDRESSU */
        if (value != D3DTADDRESS_WRAP && value != D3DTADDRESS_CLAMP)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetSamplerState(device, stage, D3DSAMP_ADDRESSU,
            value);
    case 14U:
        if (value != D3DTADDRESS_WRAP && value != D3DTADDRESS_CLAMP)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetSamplerState(device, stage, D3DSAMP_ADDRESSV,
            value);
    case 15U:
        return D3DERR_NOTAVAILABLE; /* border addressing is not advertised */
    case 16U:
        if (value != D3DTEXF_POINT && value != D3DTEXF_LINEAR)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetSamplerState(device, stage, D3DSAMP_MAGFILTER,
            value);
    case 17U:
        if (value != D3DTEXF_POINT && value != D3DTEXF_LINEAR)
            return D3DERR_NOTAVAILABLE;
        return NvxNineComSetSamplerState(device, stage, D3DSAMP_MINFILTER,
            value);
    case 18U:
        if (value != D3DTEXF_NONE)
            return D3DERR_NOTAVAILABLE; /* one-level textures */
        return NvxNineComSetSamplerState(device, stage, D3DSAMP_MIPFILTER,
            value);
    case 19U: /* mip LOD bias is not meaningful for one-level textures */
    case 20U: /* maximum mip level is not advertised */
    case 21U: /* anisotropic filtering is not advertised */
        return D3DERR_NOTAVAILABLE;
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

static __inline HRESULT
NvxNineComSetTextureStageState(IDirect3DDevice9 *device, DWORD stage,
                               D3DTEXTURESTAGESTATETYPE state, DWORD value)
{
    return IDirect3DDevice9_SetTextureStageState(device, stage, state, value);
}

static __inline HRESULT
NvxNineComSetSamplerState(IDirect3DDevice9 *device, DWORD stage,
                          D3DSAMPLERSTATETYPE state, DWORD value)
{
    return IDirect3DDevice9_SetSamplerState(device, stage, state, value);
}

static __inline HRESULT
NvxNineComSetViewport(IDirect3DDevice9 *device, const D3DVIEWPORT9 *viewport)
{
    return IDirect3DDevice9_SetViewport(device, viewport);
}

static __inline HRESULT
NvxNineComSetRenderTarget(IDirect3DDevice9 *device, DWORD index,
                          IDirect3DSurface9 *surface)
{
    return IDirect3DDevice9_SetRenderTarget(device, index, surface);
}

static __inline HRESULT
NvxNineComClear(IDirect3DDevice9 *device, DWORD count, const D3DRECT *rects,
                DWORD flags, DWORD color, float depth, DWORD stencil)
{
    return IDirect3DDevice9_Clear(device, count, rects, flags, color, depth,
                                  stencil);
}

static __inline HRESULT
NvxNineComDrawPrimitive(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type,
                        UINT startVertex, UINT primitiveCount)
{
    return IDirect3DDevice9_DrawPrimitive(device, type, startVertex,
                                          primitiveCount);
}

static __inline HRESULT
NvxNineComDrawPrimitiveUP(IDirect3DDevice9 *device, D3DPRIMITIVETYPE type,
                          UINT primitiveCount, const void *vertices,
                          UINT stride)
{
    return IDirect3DDevice9_DrawPrimitiveUP(device, type, primitiveCount,
                                            vertices, stride);
}

#endif
