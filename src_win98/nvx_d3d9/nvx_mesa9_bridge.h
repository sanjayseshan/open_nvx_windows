#ifndef NVX_MESA9_BRIDGE_H
#define NVX_MESA9_BRIDGE_H

#include <windows.h>

typedef struct _NVX_MESA9_DEVICE NVX_MESA9_DEVICE;
typedef struct _NVX_MESA9_SURFACE NVX_MESA9_SURFACE;
typedef struct _NVX_MESA9_API NVX_MESA9_API;

NVX_MESA9_API *NvxMesa9Create(void);
void NvxMesa9Destroy(NVX_MESA9_API *api);
BOOL NvxMesa9CreateDevice(NVX_MESA9_API *api, UINT width, UINT height,
    DWORD format, NVX_MESA9_DEVICE **device, NVX_MESA9_SURFACE **readback);
void NvxMesa9DestroyDevice(NVX_MESA9_API *api, NVX_MESA9_DEVICE *device,
    NVX_MESA9_SURFACE *readback);
HRESULT NvxMesa9Clear(NVX_MESA9_DEVICE *device, DWORD count,
    const RECT *rects, DWORD flags, DWORD color, float depth, DWORD stencil);
HRESULT NvxMesa9DrawXyzrhwDiffuse(NVX_MESA9_DEVICE *device,
    const void *vertices, DWORD primitiveCount);
HRESULT NvxMesa9SetRenderState(NVX_MESA9_DEVICE *device, DWORD state,
    DWORD value);
HRESULT NvxMesa9SetTextureStageState(NVX_MESA9_DEVICE *device, DWORD stage,
    DWORD state, DWORD value);
HRESULT NvxMesa9CopyBack(NVX_MESA9_DEVICE *device, NVX_MESA9_SURFACE *readback,
    BYTE *destination, DWORD width, DWORD height, DWORD bytesPerPixel,
    LONG destinationPitch);

#endif
