#ifndef NVX_MESA9_BRIDGE_H
#define NVX_MESA9_BRIDGE_H

#include <windows.h>

typedef struct _NVX_MESA9_DEVICE NVX_MESA9_DEVICE;
typedef struct _NVX_MESA9_SURFACE NVX_MESA9_SURFACE;
typedef struct _NVX_MESA9_TEXTURE NVX_MESA9_TEXTURE;
typedef struct _NVX_MESA9_API NVX_MESA9_API;

NVX_MESA9_API *NvxMesa9Create(void);
void NvxMesa9Destroy(NVX_MESA9_API *api);
BOOL NvxMesa9CreateDevice(NVX_MESA9_API *api, UINT width, UINT height,
    DWORD format, BOOL enableDepth, NVX_MESA9_DEVICE **device,
    NVX_MESA9_SURFACE **readback);
void NvxMesa9DestroyDevice(NVX_MESA9_API *api, NVX_MESA9_DEVICE *device,
    NVX_MESA9_SURFACE *readback);
HRESULT NvxMesa9Clear(NVX_MESA9_DEVICE *device, DWORD count,
    const RECT *rects, DWORD flags, DWORD color, float depth, DWORD stencil);
HRESULT NvxMesa9DrawXyzrhwDiffuse(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount);
HRESULT NvxMesa9DrawXyzrhwDiffuseTex1(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount);
HRESULT NvxMesa9DrawXyzrhwDiffuseLines(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount, BOOL textured,
    BOOL lineStrip);
HRESULT NvxMesa9DrawXyzrhwDiffusePoints(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD pointCount, BOOL textured);
HRESULT NvxMesa9DrawPrimitive(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount, DWORD fvf, DWORD stride,
    DWORD primitiveType);
HRESULT NvxMesa9SetRenderState(NVX_MESA9_DEVICE *device, DWORD state,
    DWORD value);
HRESULT NvxMesa9SetTransform(NVX_MESA9_DEVICE *device, DWORD state,
    const D3DMATRIX *matrix);
HRESULT NvxMesa9MultiplyTransform(NVX_MESA9_DEVICE *device, DWORD state,
    const D3DMATRIX *matrix);
HRESULT NvxMesa9SetClipPlane(NVX_MESA9_DEVICE *device, DWORD index,
    const float plane[4]);
HRESULT NvxMesa9SetDepthRange(NVX_MESA9_DEVICE *device, float minZ,
    float maxZ);
HRESULT NvxMesa9SetScissorRect(NVX_MESA9_DEVICE *device, const RECT *rect);
HRESULT NvxMesa9SetMaterial(NVX_MESA9_DEVICE *device, const void *material7);
HRESULT NvxMesa9SetLight(NVX_MESA9_DEVICE *device, DWORD index,
    DWORD operation, const void *light7);
HRESULT NvxMesa9SetTextureStageState(NVX_MESA9_DEVICE *device, DWORD stage,
    DWORD state, DWORD value);
HRESULT NvxMesa9ValidateDevice(NVX_MESA9_DEVICE *device, DWORD *passCount);
HRESULT NvxMesa9CreateTexture(NVX_MESA9_DEVICE *device, DWORD width,
    DWORD height, DWORD format, const BYTE *pixels, DWORD pitch,
    NVX_MESA9_TEXTURE **texture);
HRESULT NvxMesa9SetTexture(NVX_MESA9_DEVICE *device, DWORD stage,
    NVX_MESA9_TEXTURE *texture);
void NvxMesa9DestroyTexture(NVX_MESA9_TEXTURE *texture);
HRESULT NvxMesa9SetViewport(NVX_MESA9_DEVICE *device, DWORD x, DWORD y,
    DWORD width, DWORD height);
HRESULT NvxMesa9CopyBack(NVX_MESA9_DEVICE *device, NVX_MESA9_SURFACE *readback,
    BYTE *destination, DWORD width, DWORD height, DWORD bytesPerPixel,
    LONG destinationPitch);

#endif
