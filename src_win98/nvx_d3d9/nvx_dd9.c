/*
 * NVX Win9x Microsoft-runtime D3D HAL prototype.
 *
 * The 16-bit display driver loads this helper through DDGET32BITDRIVERNAME.
 * DirectDraw calls DriverInit with the shared WVBDD block. The D3D callbacks
 * below are called by Microsoft's Direct3D HAL runtime in the application
 * process. This first slice handles HAL context lifetime, render-target
 * selection, and DP2 clear by rendering through Mesa Nine and copying the
 * completed backbuffer into the DirectDraw-owned surface.
 */
#include <windows.h>
#include <ddrawi.h>
#include "../../submodules/x64/wine/include/d3dhal.h"
#include "nvx_mesa9_bridge.h"

#include "../winvbe_drv/wvbdd.h"

#define NVX_D3D9_CONTEXT_MAGIC 0x3944564eUL
#define NVX_D3D9_CONTEXT_BAD ((ULONG_PTR)0)
#define NVX_D3D9_MAX_CLEAR_RECTS 256UL
#define NVX_D3D9_MAX_TRIANGLES 1024UL
#define NVX_D3D9_MAX_PROCESSES 64UL
#define NVX_D3D9_FVF_XYZRHW_DIFFUSE 0x00000044UL
#define NVX_D3DHAL2_CB32_SETRENDERTARGET 0x00000001UL
#define NVX_D3DHAL3_CB32_DRAWPRIMITIVES2 0x00000008UL
#define NVX_D3DHAL3_CB32_CLEAR2 0x00000001UL
#define NVX_D3DHAL3_CB32_VALIDATETEXTURESTAGESTATE 0x00000004UL
#define NVX_D3DCLEAR_TARGET 1UL
#define NVX_D3DGDI2_MAGIC 0xffffffffUL
#define NVX_D3DGDI2_TYPE_GETD3DCAPS8 0x00000001UL
#define NVX_D3DGDI2_TYPE_DXVERSION 0x00000004UL
#define NVX_GUID_D3DCALLBACKS2 {0x0BA584E1,0x70B6,0x11D0,{0x88,0x9D,0x00,0xAA,0x00,0xBB,0xB7,0x6A}}
#define NVX_GUID_D3DCALLBACKS3 {0xDDF41230,0xEC0A,0x11D0,{0xA9,0xB6,0x00,0xAA,0x00,0xC0,0x99,0x3E}}
#define NVX_GUID_GETDRIVERINFO2 {0xF828169C,0xA8E8,0x11D2,{0xA1,0xF2,0x00,0xA0,0xC9,0x83,0xEA,0xF6}}
#ifndef D3DERR_COMMAND_UNPARSED
#define D3DERR_COMMAND_UNPARSED ((HRESULT)0x88760BB8L)
#endif

typedef struct _NVX_D3D9_CONTEXT {
    DWORD Magic;
    DWORD OwnerProcessId;
    NVX_MESA9_API *Api;
    NVX_MESA9_DEVICE *Device;
    NVX_MESA9_SURFACE *Readback;
    LPDDRAWI_DDRAWSURFACE_LCL Target;
    DWORD Width;
    DWORD Height;
    DWORD BytesPerPixel;
    LONG TargetPitch;
    DWORD Format;
    HANDLE Heap;
    struct _NVX_D3D9_CONTEXT *Next;
} NVX_D3D9_CONTEXT, *PNVX_D3D9_CONTEXT;

typedef struct _NVX_D3D9_PROCESS_STATE {
    DWORD ProcessId;
    HANDLE Heap;
    PNVX_D3D9_CONTEXT Contexts;
} NVX_D3D9_PROCESS_STATE;

/* DDI 8 GetDriverInfo2 payloads are absent from the legacy DirectDraw
 * headers used by the 16-bit display-driver project. Keep the wire layout
 * local and fixed-width, matching the DDK structures. */
typedef struct _NVX_D3D9_GDI2 {
    DWORD Reserved;
    DWORD Magic;
    DWORD Type;
    DWORD ExpectedSize;
} NVX_D3D9_GDI2;

typedef struct _NVX_D3D9_DXVERSION {
    NVX_D3D9_GDI2 Header;
    DWORD RuntimeVersion;
    DWORD Reserved;
} NVX_D3D9_DXVERSION;

typedef struct _NVX_D3D9_CLEAR2_DATA {
    ULONG_PTR Context;
    DWORD Flags;
    DWORD FillColor;
    D3DVALUE FillDepth;
    DWORD FillStencil;
    LPD3DRECT Rects;
    DWORD RectCount;
    HRESULT Result;
} NVX_D3D9_CLEAR2_DATA;

typedef struct _NVX_D3D9_VALIDATE_TSS_DATA {
    ULONG_PTR Context;
    DWORD Flags;
    DWORD Reserved;
    DWORD PassCount;
    HRESULT Result;
} NVX_D3D9_VALIDATE_TSS_DATA;

typedef struct _NVX_D3DCAPS8 {
    DWORD DeviceType, AdapterOrdinal;
    DWORD Caps, Caps2, Caps3, PresentationIntervals;
    DWORD CursorCaps, DevCaps;
    DWORD PrimitiveMiscCaps, RasterCaps, ZCmpCaps, SrcBlendCaps;
    DWORD DestBlendCaps, AlphaCmpCaps, ShadeCaps, TextureCaps;
    DWORD TextureFilterCaps, CubeTextureFilterCaps, VolumeTextureFilterCaps;
    DWORD TextureAddressCaps, VolumeTextureAddressCaps, LineCaps;
    DWORD MaxTextureWidth, MaxTextureHeight, MaxVolumeExtent;
    DWORD MaxTextureRepeat, MaxTextureAspectRatio, MaxAnisotropy;
    float MaxVertexW;
    float GuardBandLeft, GuardBandTop, GuardBandRight, GuardBandBottom;
    float ExtentsAdjust;
    DWORD StencilCaps, FVFCaps, TextureOpCaps;
    DWORD MaxTextureBlendStages, MaxSimultaneousTextures;
    DWORD VertexProcessingCaps, MaxActiveLights, MaxUserClipPlanes;
    DWORD MaxVertexBlendMatrices, MaxVertexBlendMatrixIndex;
    float MaxPointSize;
    DWORD MaxPrimitiveCount, MaxVertexIndex, MaxStreams, MaxStreamStride;
    DWORD VertexShaderVersion, MaxVertexShaderConst, PixelShaderVersion;
    float MaxPixelShaderValue;
} NVX_D3DCAPS8;

typedef char NVX_D3D9_GDI2_SIZE_MUST_BE_16[
    sizeof(NVX_D3D9_GDI2) == 16 ? 1 : -1];
typedef char NVX_D3D9_DXVERSION_SIZE_MUST_BE_24[
    sizeof(NVX_D3D9_DXVERSION) == 24 ? 1 : -1];
typedef char NVX_D3D9_CLEAR2_SIZE_MUST_BE_32[
    sizeof(NVX_D3D9_CLEAR2_DATA) == 32 ? 1 : -1];
typedef char NVX_D3D9_VALIDATE_TSS_SIZE_MUST_BE_20[
    sizeof(NVX_D3D9_VALIDATE_TSS_DATA) == 20 ? 1 : -1];
typedef char NVX_D3DCAPS8_SIZE_MUST_BE_212[
    sizeof(NVX_D3DCAPS8) == 212 ? 1 : -1];
typedef char NVX_D3DHAL_CALLBACKS3_SIZE_MUST_BE_24[
    sizeof(D3DHAL_CALLBACKS3) == 24 ? 1 : -1];

#define NVX_D3DCAPS2_CANRENDERWINDOWED 0x00080000UL
#define NVX_D3DPRESENT_INTERVAL_IMMEDIATE 0x80000000UL
#define NVX_D3DPRESENT_INTERVAL_ONE 0x00000001UL
#define NVX_D3DDEVCAPS_DRAWPRIMITIVES2 0x00002000UL
#define NVX_D3DDEVCAPS_FLOATTLVERTEX 0x00000001UL
#define NVX_D3DPMISCCAPS_CULLNONE 0x00000010UL
#define NVX_D3DPSHADECAPS_COLORGOURAUDRGB 0x00000008UL

/* The helper DLL's data section is shared by Win9x processes. Store private
 * heap pointers only in a PID-owned slot and never walk another PID's list. */
static NVX_D3D9_PROCESS_STATE g_ProcessStates[NVX_D3D9_MAX_PROCESSES];
static volatile LONG g_ProcessStateLock;
static const GUID g_GuidD3DCallbacks2 = NVX_GUID_D3DCALLBACKS2;
static const GUID g_GuidD3DCallbacks3 = NVX_GUID_D3DCALLBACKS3;
static const GUID g_GuidGetDriverInfo2 = NVX_GUID_GETDRIVERINFO2;

static void NvxD3D9LockProcessStates(void)
{
    while (InterlockedCompareExchange(&g_ProcessStateLock, 1, 0) != 0)
        Sleep(0);
}

static void NvxD3D9UnlockProcessStates(void)
{
    InterlockedExchange(&g_ProcessStateLock, 0);
}

static NVX_D3D9_PROCESS_STATE *NvxD3D9GetProcessState(DWORD processId,
    BOOL create)
{
    NVX_D3D9_PROCESS_STATE *empty = NULL;
    DWORD i;
    NvxD3D9LockProcessStates();
    for (i = 0; i < NVX_D3D9_MAX_PROCESSES; ++i) {
        NVX_D3D9_PROCESS_STATE *state = &g_ProcessStates[i];
        if (state->ProcessId == processId) {
            NvxD3D9UnlockProcessStates();
            return state;
        }
        if (!state->ProcessId && !empty)
            empty = state;
    }
    if (create && empty) {
        HANDLE heap = HeapCreate(0, 0x10000, 0);
        if (heap) {
            empty->Heap = heap;
            empty->Contexts = NULL;
            empty->ProcessId = processId;
        } else {
            empty = NULL;
        }
    } else {
        empty = NULL;
    }
    NvxD3D9UnlockProcessStates();
    return empty;
}

static void NvxD3D9ZeroMemory(void *dst, SIZE_T bytes)
{
    BYTE *p = (BYTE *)dst;
    while (bytes--)
        *p++ = 0;
}

static void NvxD3D9CopyMemory(void *dst, const void *src, SIZE_T bytes)
{
    BYTE *d = (BYTE *)dst;
    const BYTE *s = (const BYTE *)src;
    while (bytes--)
        *d++ = *s++;
}

static BOOL NvxD3D9GuidEqual(const GUID *a, const GUID *b)
{
    return a->Data1 == b->Data1 && a->Data2 == b->Data2 &&
        a->Data3 == b->Data3 && a->Data4[0] == b->Data4[0] &&
        a->Data4[1] == b->Data4[1] && a->Data4[2] == b->Data4[2] &&
        a->Data4[3] == b->Data4[3] && a->Data4[4] == b->Data4[4] &&
        a->Data4[5] == b->Data4[5] && a->Data4[6] == b->Data4[6] &&
        a->Data4[7] == b->Data4[7];
}

static BOOL NvxD3D9SurfaceInfo(
    LPDDRAWI_DDRAWSURFACE_LCL surface,
    DWORD *width,
    DWORD *height,
    DWORD *bytesPerPixel,
    LONG *pitch,
    DWORD *format)
{
    const DDPIXELFORMAT *pf;

    if (!surface || !surface->lpGbl || !surface->lpGbl->fpVidMem ||
        !width || !height || !bytesPerPixel || !pitch || !format)
        return FALSE;

    pf = &surface->lpGbl->ddpfSurface;
    if (!pf->dwRGBBitCount || (pf->dwRGBBitCount != 16 && pf->dwRGBBitCount != 32))
        return FALSE;

    *width = surface->lpGbl->wWidth;
    *height = surface->lpGbl->wHeight;
    *bytesPerPixel = pf->dwRGBBitCount / 8;
    *pitch = surface->lpGbl->lPitch;
    if (*pitch <= 0 || !*width || !*height)
        return FALSE;

    if (pf->dwRGBBitCount == 16 && pf->dwRBitMask == 0xF800 &&
        pf->dwGBitMask == 0x07E0 && pf->dwBBitMask == 0x001F) {
        *format = 23;
        return TRUE;
    }
    if (pf->dwRGBBitCount == 32 && pf->dwRBitMask == 0x00FF0000 &&
        pf->dwGBitMask == 0x0000FF00 && pf->dwBBitMask == 0x000000FF) {
        *format = 22;
        return TRUE;
    }
    return FALSE;
}

static void NvxD3D9ReleaseContext(PNVX_D3D9_CONTEXT context)
{
    HANDLE heap;
    if (!context)
        return;
    heap = context->Heap;
    NvxMesa9DestroyDevice(context->Api, context->Device, context->Readback);
    NvxMesa9Destroy(context->Api);
    context->Magic = 0;
    if (heap)
        HeapFree(heap, 0, context);
}

static void NvxD3D9UnlinkContext(PNVX_D3D9_CONTEXT context)
{
    NVX_D3D9_PROCESS_STATE *state =
        NvxD3D9GetProcessState(GetCurrentProcessId(), FALSE);
    PNVX_D3D9_CONTEXT *link;
    if (!state)
        return;
    NvxD3D9LockProcessStates();
    link = &state->Contexts;
    while (*link) {
        if (*link == context) {
            *link = context->Next;
            context->Next = NULL;
            NvxD3D9UnlockProcessStates();
            return;
        }
        link = &(*link)->Next;
    }
    NvxD3D9UnlockProcessStates();
}

/* Runtime context values are opaque handles. Validate membership before
 * dereferencing one so stale or foreign values cannot become arbitrary reads. */
static PNVX_D3D9_CONTEXT NvxD3D9FindContext(ULONG_PTR handle)
{
    NVX_D3D9_PROCESS_STATE *state =
        NvxD3D9GetProcessState(GetCurrentProcessId(), FALSE);
    PNVX_D3D9_CONTEXT context;
    if (!state)
        return NULL;
    NvxD3D9LockProcessStates();
    for (context = state->Contexts; context; context = context->Next)
        if ((ULONG_PTR)context == handle &&
            context->Magic == NVX_D3D9_CONTEXT_MAGIC &&
            context->OwnerProcessId == GetCurrentProcessId()) {
            NvxD3D9UnlockProcessStates();
            return context;
        }
    NvxD3D9UnlockProcessStates();
    return NULL;
}

static HRESULT NvxD3D9CopyBack(PNVX_D3D9_CONTEXT context)
{
    if (!context || context->Magic != NVX_D3D9_CONTEXT_MAGIC || !context->Target ||
        !context->Target->lpGbl || !context->Device || !context->Readback)
        return DDERR_INVALIDOBJECT;
    return NvxMesa9CopyBack(context->Device, context->Readback,
        (BYTE *)(ULONG_PTR)context->Target->lpGbl->fpVidMem,
        context->Width, context->Height, context->BytesPerPixel,
        context->TargetPitch);
}

static HRESULT NvxD3D9DrawVertexIndices(PNVX_D3D9_CONTEXT context,
    const BYTE *vertexBase, DWORD vertexBytes, const WORD *indices,
    DWORD primitiveCount)
{
    BYTE *expanded;
    DWORD i, vertexCount;
    HRESULT hr;
    if (!context || primitiveCount > NVX_D3D9_MAX_TRIANGLES)
        return DDERR_INVALIDPARAMS;
    if (!primitiveCount)
        return DD_OK;
    if (!vertexBase || !indices)
        return DDERR_INVALIDPARAMS;
    vertexCount = primitiveCount * 3U;
    if (vertexCount > ((DWORD)~0U) / 20U)
        return DDERR_INVALIDPARAMS;
    expanded = HeapAlloc(GetProcessHeap(), 0, vertexCount * 20U);
    if (!expanded)
        return DDERR_OUTOFMEMORY;
    for (i = 0; i < vertexCount; ++i) {
        DWORD sourceOffset = (DWORD)indices[i] * 20U;
        if (sourceOffset > vertexBytes || 20U > vertexBytes - sourceOffset) {
            HeapFree(GetProcessHeap(), 0, expanded);
            return DDERR_INVALIDPARAMS;
        }
        NvxD3D9CopyMemory(expanded + i * 20U, vertexBase + sourceOffset, 20U);
    }
    hr = NvxMesa9DrawXyzrhwDiffuse(context->Device, expanded, primitiveCount);
    HeapFree(GetProcessHeap(), 0, expanded);
    if (SUCCEEDED(hr))
        hr = NvxD3D9CopyBack(context);
    return hr;
}

static DWORD WINAPI NvxD3D9ContextCreate(LPD3DHAL_CONTEXTCREATEDATA data)
{
    PNVX_D3D9_CONTEXT context;
    LPDDRAWI_DDRAWSURFACE_LCL target;
    ULONG_PTR runtimeVersion;
    DWORD width, height, bytesPerPixel;
    LONG pitch;
    DWORD format;
    NVX_D3D9_PROCESS_STATE *state;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    runtimeVersion = data->dwhContext;
    data->ddrval = DDERR_INVALIDPARAMS;
    data->dwhContext = NVX_D3D9_CONTEXT_BAD;
    /* D3DHAL uses 4 for the DirectX 8 runtime and 5 for DirectX 9. */
    if ((runtimeVersion != 4U && runtimeVersion != 5U) || !data->dwPID ||
        data->dwPID != GetCurrentProcessId())
        return DDHAL_DRIVER_HANDLED;
    target = *(LPDDRAWI_DDRAWSURFACE_LCL *)((BYTE *)data + sizeof(void *));
    if (!NvxD3D9SurfaceInfo(target, &width, &height, &bytesPerPixel, &pitch, &format))
        return DDHAL_DRIVER_HANDLED;

    state = NvxD3D9GetProcessState(data->dwPID, TRUE);
    if (!state)
        return DDHAL_DRIVER_HANDLED;
    context = (PNVX_D3D9_CONTEXT)HeapAlloc(state->Heap, HEAP_ZERO_MEMORY,
        sizeof(*context));
    if (!context)
        return DDHAL_DRIVER_HANDLED;

    context->Target = target;
    context->OwnerProcessId = data->dwPID;
    context->Width = width;
    context->Height = height;
    context->BytesPerPixel = bytesPerPixel;
    context->TargetPitch = pitch;
    context->Format = format;
    context->Heap = state->Heap;
    context->Api = NvxMesa9Create();
    if (!context->Api || !NvxMesa9CreateDevice(context->Api,
            context->Width, context->Height, context->Format,
            &context->Device, &context->Readback)) {
        NvxD3D9ReleaseContext(context);
        return DDHAL_DRIVER_HANDLED;
    }

    context->Magic = NVX_D3D9_CONTEXT_MAGIC;
    NvxD3D9LockProcessStates();
    context->Next = state->Contexts;
    state->Contexts = context;
    NvxD3D9UnlockProcessStates();
    data->dwhContext = (ULONG_PTR)context;
    data->ddrval = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9ContextDestroy(LPD3DHAL_CONTEXTDESTROYDATA data)
{
    PNVX_D3D9_CONTEXT context;
    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    context = NvxD3D9FindContext(data->dwhContext);
    if (!context) {
        data->ddrval = DDERR_INVALIDOBJECT;
        return DDHAL_DRIVER_HANDLED;
    }
    NvxD3D9UnlinkContext(context);
    NvxD3D9ReleaseContext(context);
    data->ddrval = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9ContextDestroyAll(LPD3DHAL_CONTEXTDESTROYALLDATA data)
{
    DWORD owner;
    PNVX_D3D9_CONTEXT *link;
    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    owner = data->dwPID;
    if (!owner || owner != GetCurrentProcessId()) {
        data->ddrval = DDERR_INVALIDPARAMS;
        return DDHAL_DRIVER_HANDLED;
    }
    {
        NVX_D3D9_PROCESS_STATE *state = NvxD3D9GetProcessState(owner, FALSE);
        if (!state) {
            data->ddrval = DD_OK;
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9LockProcessStates();
        link = &state->Contexts;
        {
            PNVX_D3D9_CONTEXT contexts = *link;
            *link = NULL;
            NvxD3D9UnlockProcessStates();
            while (contexts) {
                PNVX_D3D9_CONTEXT context = contexts;
                contexts = context->Next;
                context->Next = NULL;
                NvxD3D9ReleaseContext(context);
            }
        }
    }
    data->ddrval = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9SetRenderTarget(LPD3DHAL_SETRENDERTARGETDATA data)
{
    PNVX_D3D9_CONTEXT context;
    DWORD width, height, bytesPerPixel;
    LONG pitch;
    DWORD format;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    context = NvxD3D9FindContext(data->dwhContext);
    if (!context ||
        !NvxD3D9SurfaceInfo(*(LPDDRAWI_DDRAWSURFACE_LCL *)((BYTE *)data + sizeof(ULONG_PTR)), &width, &height, &bytesPerPixel, &pitch, &format)) {
        data->ddrval = DDERR_INVALIDPARAMS;
        return DDHAL_DRIVER_HANDLED;
    }
    if (width != context->Width || height != context->Height || format != context->Format) {
        data->ddrval = DDERR_UNSUPPORTED;
        return DDHAL_DRIVER_HANDLED;
    }
    context->Target = *(LPDDRAWI_DDRAWSURFACE_LCL *)((BYTE *)data + sizeof(ULONG_PTR));
    context->TargetPitch = pitch;
    context->BytesPerPixel = bytesPerPixel;
    data->ddrval = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9DrawPrimitives2(LPD3DHAL_DRAWPRIMITIVES2DATA data)
{
    PNVX_D3D9_CONTEXT context;
    BYTE *commands;
    BYTE *vertexBase = NULL;
    DWORD vertexBytes = 0;
    DWORD offset = 0;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    context = NvxD3D9FindContext(data->dwhContext);
    if (!context || !data->lpDDCommands ||
        !data->lpDDCommands->lpGbl || !data->lpDDCommands->lpGbl->fpVidMem)
        return DDHAL_DRIVER_HANDLED;

    /* DP2 command offsets are relative to the command surface. Reject wrap
     * and spans beyond its allocation before deriving an application pointer. */
    if (data->dwCommandOffset > data->lpDDCommands->lpGbl->dwLinearSize ||
        data->dwCommandLength >
            data->lpDDCommands->lpGbl->dwLinearSize - data->dwCommandOffset) {
        data->dwErrorOffset = data->dwCommandOffset;
        data->ddrval = DDERR_INVALIDPARAMS;
        return DDHAL_DRIVER_HANDLED;
    }

    commands = (BYTE *)(ULONG_PTR)data->lpDDCommands->lpGbl->fpVidMem + data->dwCommandOffset;
    if (data->dwVertexType == NVX_D3D9_FVF_XYZRHW_DIFFUSE && data->dwVertexLength) {
        if (data->dwFlags & D3DHALDP2_USERMEMVERTICES) {
            vertexBase = (BYTE *)data->lpVertices;
            vertexBytes = data->dwVertexLength;
        } else if (data->lpDDVertex && data->lpDDVertex->lpGbl &&
                   data->lpDDVertex->lpGbl->fpVidMem &&
                   data->dwVertexOffset <= data->lpDDVertex->lpGbl->dwLinearSize &&
                   data->dwVertexLength <=
                       data->lpDDVertex->lpGbl->dwLinearSize - data->dwVertexOffset) {
            vertexBase = (BYTE *)(ULONG_PTR)data->lpDDVertex->lpGbl->fpVidMem;
            vertexBytes = data->dwVertexLength;
        }
        if (vertexBase) {
            if ((ULONG_PTR)vertexBase >
                ~(ULONG_PTR)0 - data->dwVertexOffset)
                vertexBase = NULL;
            else
                vertexBase += data->dwVertexOffset;
        }
    }
    while (offset + sizeof(D3DHAL_DP2COMMAND) <= data->dwCommandLength) {
        const D3DHAL_DP2COMMAND *header = (const D3DHAL_DP2COMMAND *)(commands + offset);
        const BYTE *payload = (const BYTE *)(header + 1);
        DWORD count = header->wPrimitiveCount;
        DWORD payloadBytes;

        offset += sizeof(*header);
        if (header->bCommand == D3DDP2OP_CLEAR) {
            const D3DHAL_DP2CLEAR *clear = (const D3DHAL_DP2CLEAR *)payload;
            RECT rects[NVX_D3D9_MAX_CLEAR_RECTS];
            DWORD i;
            HRESULT hr;

            DWORD fixedBytes = sizeof(*clear) - sizeof(RECT);
            if (fixedBytes > data->dwCommandLength - offset ||
                count > NVX_D3D9_MAX_CLEAR_RECTS ||
                count > (data->dwCommandLength - offset - fixedBytes) / sizeof(RECT)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                return DDHAL_DRIVER_HANDLED;
            }
            for (i = 0; i < count; ++i) {
                rects[i].left = clear->Rects[i].left;
                rects[i].top = clear->Rects[i].top;
                rects[i].right = clear->Rects[i].right;
                rects[i].bottom = clear->Rects[i].bottom;
            }
            hr = NvxMesa9Clear(
                context->Device,
                count,
                count ? rects : NULL,
                clear->dwFlags,
                clear->dwFillColor,
                clear->dvFillDepth,
                clear->dwFillStencil);
            if (SUCCEEDED(hr) && (clear->dwFlags & NVX_D3DCLEAR_TARGET))
                hr = NvxD3D9CopyBack(context);
            if (FAILED(hr)) {
                data->ddrval = hr;
                data->dwErrorOffset = data->dwCommandOffset + offset;
                return DDHAL_DRIVER_HANDLED;
            }
            payloadBytes = sizeof(*clear) - sizeof(RECT) + count * sizeof(RECT);
        } else if (header->bCommand == D3DDP2OP_RENDERSTATE) {
            const D3DHAL_DP2RENDERSTATE *states =
                (const D3DHAL_DP2RENDERSTATE *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) / sizeof(*states)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                return DDHAL_DRIVER_HANDLED;
            }
            for (i = 0; i < count; ++i) {
                HRESULT hr = NvxMesa9SetRenderState(context->Device,
                    (DWORD)states[i].RenderState, states[i].dwState);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*states);
                    data->ddrval = hr;
                    return DDHAL_DRIVER_HANDLED;
                }
            }
            payloadBytes = count * sizeof(*states);
        } else if (header->bCommand == D3DDP2OP_TEXTURESTAGESTATE) {
            const D3DHAL_DP2TEXTURESTAGESTATE *states =
                (const D3DHAL_DP2TEXTURESTAGESTATE *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) / sizeof(*states)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                return DDHAL_DRIVER_HANDLED;
            }
            for (i = 0; i < count; ++i) {
                HRESULT hr = NvxMesa9SetTextureStageState(context->Device,
                    states[i].wStage, states[i].TSState, states[i].dwValue);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*states);
                    data->ddrval = hr;
                    return DDHAL_DRIVER_HANDLED;
                }
            }
            payloadBytes = count * sizeof(*states);
        } else if (header->bCommand == D3DDP2OP_TRIANGLELIST) {
            const D3DHAL_DP2TRIANGLELIST *triangles =
                (const D3DHAL_DP2TRIANGLELIST *)payload;
            BYTE *expanded = NULL;
            DWORD i;
            HRESULT hr;
            if (count > NVX_D3D9_MAX_TRIANGLES || (count && !vertexBase) ||
                data->dwVertexType != NVX_D3D9_FVF_XYZRHW_DIFFUSE ||
                count > (data->dwCommandLength - offset) / sizeof(*triangles) ||
                (count && vertexBytes < 3U * 20U)) {
                data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                return DDHAL_DRIVER_HANDLED;
            }
            payloadBytes = count * sizeof(*triangles);
            if (count) {
                expanded = HeapAlloc(GetProcessHeap(), 0,
                    count * 3U * 20U);
                if (!expanded) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    return DDHAL_DRIVER_HANDLED;
                }
                for (i = 0; i < count; ++i) {
                    DWORD sourceOffset = (DWORD)triangles[i].wVStart * 20U;
                    if (sourceOffset > vertexBytes ||
                        3U * 20U > vertexBytes - sourceOffset) {
                        HeapFree(GetProcessHeap(), 0, expanded);
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            i * sizeof(*triangles);
                        data->ddrval = DDERR_INVALIDPARAMS;
                        return DDHAL_DRIVER_HANDLED;
                    }
                    NvxD3D9CopyMemory(expanded + i * 3U * 20U,
                        vertexBase + sourceOffset, 3U * 20U);
                }
                hr = NvxMesa9DrawXyzrhwDiffuse(context->Device, expanded, count);
                HeapFree(GetProcessHeap(), 0, expanded);
                if (SUCCEEDED(hr))
                    hr = NvxD3D9CopyBack(context);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    return DDHAL_DRIVER_HANDLED;
                }
            }
        } else if (header->bCommand == D3DDP2OP_INDEXEDTRIANGLELIST ||
                   header->bCommand == D3DDP2OP_INDEXEDTRIANGLELIST2) {
            BOOL hasBase = header->bCommand == D3DDP2OP_INDEXEDTRIANGLELIST2;
            const D3DHAL_DP2STARTVERTEX *start =
                hasBase ? (const D3DHAL_DP2STARTVERTEX *)payload : NULL;
            const BYTE *records = payload +
                (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U);
            DWORD recordBytes = !hasBase ?
                sizeof(D3DHAL_DP2INDEXEDTRIANGLELIST) :
                sizeof(D3DHAL_DP2INDEXEDTRIANGLELIST2);
            WORD *indices = NULL;
            DWORD i;
            HRESULT hr;
            if (count > NVX_D3D9_MAX_TRIANGLES || (count && !vertexBase) ||
                data->dwVertexType != NVX_D3D9_FVF_XYZRHW_DIFFUSE ||
                data->dwCommandLength - offset <
                    (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U) ||
                count > (data->dwCommandLength - offset -
                    (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U)) /
                    recordBytes) {
                data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                return DDHAL_DRIVER_HANDLED;
            }
            /* LIST2 adds a start-vertex base; legacy LIST has absolute indices. */
            payloadBytes = (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U) +
                count * recordBytes;
            if (count) {
                indices = HeapAlloc(GetProcessHeap(), 0,
                    count * 3U * sizeof(*indices));
                if (!indices) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    return DDHAL_DRIVER_HANDLED;
                }
                for (i = 0; i < count; ++i) {
                    WORD v1, v2, v3;
                    DWORD baseVertex = hasBase ? start->wVStart : 0U;
                    if (!hasBase) {
                        const D3DHAL_DP2INDEXEDTRIANGLELIST *triangle =
                            (const D3DHAL_DP2INDEXEDTRIANGLELIST *)
                                (records + i * recordBytes);
                        v1 = triangle->wV1;
                        v2 = triangle->wV2;
                        v3 = triangle->wV3;
                        if (triangle->wFlags) {
                            HeapFree(GetProcessHeap(), 0, indices);
                            data->dwErrorOffset = data->dwCommandOffset + offset +
                                (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U) +
                                i * recordBytes;
                            data->ddrval = DDERR_UNSUPPORTED;
                            return DDHAL_DRIVER_HANDLED;
                        }
                    } else {
                        const D3DHAL_DP2INDEXEDTRIANGLELIST2 *triangle =
                            (const D3DHAL_DP2INDEXEDTRIANGLELIST2 *)
                                (records + i * recordBytes);
                        v1 = triangle->wV1;
                        v2 = triangle->wV2;
                        v3 = triangle->wV3;
                    }
                    if (baseVertex + v1 > 0xffffU ||
                        baseVertex + v2 > 0xffffU ||
                        baseVertex + v3 > 0xffffU) {
                        HeapFree(GetProcessHeap(), 0, indices);
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U) +
                            i * recordBytes;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        return DDHAL_DRIVER_HANDLED;
                    }
                    indices[i * 3U] = (WORD)(baseVertex + v1);
                    indices[i * 3U + 1U] = (WORD)(baseVertex + v2);
                    indices[i * 3U + 2U] = (WORD)(baseVertex + v3);
                }
                hr = NvxD3D9DrawVertexIndices(context, vertexBase, vertexBytes,
                    indices, count);
                HeapFree(GetProcessHeap(), 0, indices);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = hr;
                    return DDHAL_DRIVER_HANDLED;
                }
            }
        } else if (header->bCommand == D3DDP2OP_TRIANGLESTRIP ||
                   header->bCommand == D3DDP2OP_TRIANGLEFAN ||
                   header->bCommand == D3DDP2OP_INDEXEDTRIANGLESTRIP ||
                   header->bCommand == D3DDP2OP_INDEXEDTRIANGLEFAN) {
            BOOL indexed =
                header->bCommand == D3DDP2OP_INDEXEDTRIANGLESTRIP ||
                header->bCommand == D3DDP2OP_INDEXEDTRIANGLEFAN;
            BOOL fan = header->bCommand == D3DDP2OP_TRIANGLEFAN ||
                header->bCommand == D3DDP2OP_INDEXEDTRIANGLEFAN;
            DWORD recordBytes, indexCount, i;
            const WORD *indexData = NULL;
            DWORD baseVertex = 0;
            WORD *indices = NULL;
            HRESULT hr;

            if (count > NVX_D3D9_MAX_TRIANGLES || (count && !vertexBase) ||
                data->dwVertexType != NVX_D3D9_FVF_XYZRHW_DIFFUSE) {
                data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                return DDHAL_DRIVER_HANDLED;
            }
            if (indexed) {
                /* DP2 indexed strips/fans use one base vertex followed by
                 * wPrimitiveCount + 2 WORD indices, not fixed triplets. */
                recordBytes = sizeof(D3DHAL_DP2STARTVERTEX) +
                    (count + 2U) * sizeof(WORD);
                if (recordBytes > data->dwCommandLength - offset) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    return DDHAL_DRIVER_HANDLED;
                }
                baseVertex = ((const D3DHAL_DP2STARTVERTEX *)payload)->wVStart;
                indexData = (const WORD *)(payload + sizeof(D3DHAL_DP2STARTVERTEX));
            } else {
                recordBytes = fan ? sizeof(D3DHAL_DP2TRIANGLEFAN) :
                    sizeof(D3DHAL_DP2TRIANGLESTRIP);
                if (recordBytes > data->dwCommandLength - offset) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    return DDHAL_DRIVER_HANDLED;
                }
                baseVertex = fan ?
                    ((const D3DHAL_DP2TRIANGLEFAN *)payload)->wVStart :
                    ((const D3DHAL_DP2TRIANGLESTRIP *)payload)->wVStart;
            }
            payloadBytes = recordBytes;
            if (count) {
                indexCount = count * 3U;
                indices = HeapAlloc(GetProcessHeap(), 0,
                    indexCount * sizeof(*indices));
                if (!indices) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    return DDHAL_DRIVER_HANDLED;
                }
                for (i = 0; i < count; ++i) {
                    DWORD a, b, c;
                    if (indexed) {
                        a = baseVertex + indexData[i];
                        b = baseVertex + indexData[i + 1U];
                        c = baseVertex + indexData[i + 2U];
                        if (!fan && (i & 1U)) {
                            DWORD swap = b;
                            b = c;
                            c = swap;
                        }
                    } else if (fan) {
                        a = baseVertex;
                        b = baseVertex + i + 1U;
                        c = baseVertex + i + 2U;
                    } else if (i & 1U) {
                        a = baseVertex + i + 1U;
                        b = baseVertex + i;
                        c = baseVertex + i + 2U;
                    } else {
                        a = baseVertex + i;
                        b = baseVertex + i + 1U;
                        c = baseVertex + i + 2U;
                    }
                    if (a > 0xffffU || b > 0xffffU || c > 0xffffU) {
                        HeapFree(GetProcessHeap(), 0, indices);
                        data->dwErrorOffset = data->dwCommandOffset + offset;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        return DDHAL_DRIVER_HANDLED;
                    }
                    indices[i * 3U] = (WORD)a;
                    indices[i * 3U + 1U] = (WORD)b;
                    indices[i * 3U + 2U] = (WORD)c;
                }
                hr = NvxD3D9DrawVertexIndices(context, vertexBase, vertexBytes,
                    indices, count);
                HeapFree(GetProcessHeap(), 0, indices);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = hr;
                    return DDHAL_DRIVER_HANDLED;
                }
            }
        } else {
            data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
            data->ddrval = D3DERR_COMMAND_UNPARSED;
            return DDHAL_DRIVER_HANDLED;
        }
        if (payloadBytes > data->dwCommandLength - offset) {
            data->dwErrorOffset = data->dwCommandOffset + offset;
            data->ddrval = DDERR_INVALIDPARAMS;
            return DDHAL_DRIVER_HANDLED;
        }
        offset += payloadBytes;
    }

    if (offset != data->dwCommandLength) {
        data->dwErrorOffset = data->dwCommandOffset + offset;
        data->ddrval = DDERR_INVALIDPARAMS;
    } else {
        data->ddrval = DD_OK;
    }
    return DDHAL_DRIVER_HANDLED;
}

static D3DHAL_GLOBALDRIVERDATA g_D3DGlobal;
static D3DHAL_CALLBACKS g_D3DCallbacks;

static DWORD WINAPI NvxD3D9Clear2(LPD3DHAL_CLEAR2DATA opaque)
{
    NVX_D3D9_CLEAR2_DATA *data = (NVX_D3D9_CLEAR2_DATA *)opaque;
    PNVX_D3D9_CONTEXT context;
    RECT rects[NVX_D3D9_MAX_CLEAR_RECTS];
    DWORD i;
    HRESULT hr;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->Result = DDERR_INVALIDPARAMS;
    context = NvxD3D9FindContext(data->Context);
    if (!context || data->RectCount > NVX_D3D9_MAX_CLEAR_RECTS ||
        (data->RectCount && !data->Rects))
        return DDHAL_DRIVER_HANDLED;
    if (data->Flags & ~NVX_D3DCLEAR_TARGET) {
        data->Result = DDERR_UNSUPPORTED;
        return DDHAL_DRIVER_HANDLED;
    }
    if (!data->Flags) {
        data->Result = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }
    for (i = 0; i < data->RectCount; ++i) {
        rects[i].left = data->Rects[i].x1;
        rects[i].top = data->Rects[i].y1;
        rects[i].right = data->Rects[i].x2;
        rects[i].bottom = data->Rects[i].y2;
        if (rects[i].left >= rects[i].right ||
            rects[i].top >= rects[i].bottom) {
            data->Result = DDERR_INVALIDPARAMS;
            return DDHAL_DRIVER_HANDLED;
        }
    }
    hr = NvxMesa9Clear(context->Device, data->RectCount,
        data->RectCount ? rects : NULL, data->Flags, data->FillColor,
        data->FillDepth, data->FillStencil);
    if (SUCCEEDED(hr) && (data->Flags & NVX_D3DCLEAR_TARGET))
        hr = NvxD3D9CopyBack(context);
    data->Result = hr;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9ValidateTextureStageState(
    LPD3DHAL_VALIDATETEXTURESTAGESTATEDATA opaque)
{
    NVX_D3D9_VALIDATE_TSS_DATA *data =
        (NVX_D3D9_VALIDATE_TSS_DATA *)opaque;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->PassCount = 0;
    if (data->Flags || data->Reserved) {
        data->Result = DDERR_INVALIDPARAMS;
        return DDHAL_DRIVER_HANDLED;
    }
    data->Result = NvxD3D9FindContext(data->Context) ? DD_OK :
        DDERR_INVALIDOBJECT;
    if (SUCCEEDED(data->Result))
        data->PassCount = 1;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9GetDriverInfo2(LPDDHAL_GETDRIVERINFODATA data)
{
    NVX_D3D9_GDI2 *request;
    DWORD copyBytes;

    if (!data || !data->lpvData ||
        data->dwExpectedSize < sizeof(NVX_D3D9_GDI2))
        return DDHAL_DRIVER_NOTHANDLED;

    request = (NVX_D3D9_GDI2 *)data->lpvData;
    if (request->Magic != NVX_D3DGDI2_MAGIC) {
        /* GUID_GetDriverInfo2 aliases GUID_DDStereoMode. */
        data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
        data->dwActualSize = 0;
        return DDHAL_DRIVER_HANDLED;
    }

    if (request->Type == NVX_D3DGDI2_TYPE_DXVERSION) {
        NVX_D3D9_DXVERSION version;
        if (data->dwExpectedSize < sizeof(version) ||
            request->ExpectedSize < sizeof(version)) {
            data->ddRVal = DDERR_MOREDATA;
            data->dwActualSize = sizeof(version);
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9CopyMemory(&version, request, sizeof(version));
        if (version.RuntimeVersion < 0x700UL) {
            data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
            data->dwActualSize = 0;
            return DDHAL_DRIVER_HANDLED;
        }
        /* DDI 8 is forward compatible with the DX9 runtime. */
        data->dwActualSize = sizeof(version);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (request->Type == NVX_D3DGDI2_TYPE_GETD3DCAPS8) {
        NVX_D3DCAPS8 caps;
        NvxD3D9ZeroMemory(&caps, sizeof(caps));
        caps.DeviceType = 1UL; /* D3DDEVTYPE_HAL */
        caps.AdapterOrdinal = 0;
        caps.Caps2 = NVX_D3DCAPS2_CANRENDERWINDOWED;
        caps.PresentationIntervals = NVX_D3DPRESENT_INTERVAL_IMMEDIATE |
            NVX_D3DPRESENT_INTERVAL_ONE;
        caps.DevCaps = NVX_D3DDEVCAPS_DRAWPRIMITIVES2 |
            NVX_D3DDEVCAPS_FLOATTLVERTEX;
        caps.PrimitiveMiscCaps = NVX_D3DPMISCCAPS_CULLNONE;
        caps.ShadeCaps = NVX_D3DPSHADECAPS_COLORGOURAUDRGB;
        caps.MaxPrimitiveCount = NVX_D3D9_MAX_TRIANGLES;
        caps.MaxVertexIndex = 0xffffUL;
        copyBytes = request->ExpectedSize < sizeof(caps) ?
            request->ExpectedSize : sizeof(caps);
        if (copyBytes > data->dwExpectedSize)
            copyBytes = data->dwExpectedSize;
        if (copyBytes)
            NvxD3D9CopyMemory(data->lpvData, &caps, copyBytes);
        data->dwActualSize = copyBytes;
        data->ddRVal = copyBytes ? DD_OK : DDERR_MOREDATA;
        return DDHAL_DRIVER_HANDLED;
    }

    data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
    data->dwActualSize = 0;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9GetDriverInfo(LPDDHAL_GETDRIVERINFODATA data)
{
    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;

    if (NvxD3D9GuidEqual(&data->guidInfo, &g_GuidGetDriverInfo2))
        return NvxD3D9GetDriverInfo2(data);

    if (NvxD3D9GuidEqual(&data->guidInfo, &g_GuidD3DCallbacks2)) {
        D3DHAL_CALLBACKS2 callbacks;
        DWORD bytes;
        NvxD3D9ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.dwSize = sizeof(callbacks);
        callbacks.dwFlags = NVX_D3DHAL2_CB32_SETRENDERTARGET;
        callbacks.SetRenderTarget = NvxD3D9SetRenderTarget;
        bytes = data->dwExpectedSize < sizeof(callbacks) ? data->dwExpectedSize : sizeof(callbacks);
        if (data->lpvData && bytes)
            NvxD3D9CopyMemory(data->lpvData, &callbacks, bytes);
        data->dwActualSize = sizeof(callbacks);
        data->ddRVal = bytes ? DD_OK : DDERR_MOREDATA;
        return DDHAL_DRIVER_HANDLED;
    }

    if (NvxD3D9GuidEqual(&data->guidInfo, &g_GuidD3DCallbacks3)) {
        D3DHAL_CALLBACKS3 callbacks;
        DWORD bytes;
        NvxD3D9ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.dwSize = sizeof(callbacks);
        callbacks.dwFlags = NVX_D3DHAL3_CB32_CLEAR2 |
            NVX_D3DHAL3_CB32_VALIDATETEXTURESTAGESTATE |
            NVX_D3DHAL3_CB32_DRAWPRIMITIVES2;
        callbacks.Clear2 = (LPD3DHAL_CLEAR2CB)NvxD3D9Clear2;
        callbacks.ValidateTextureStageState =
            (LPD3DHAL_VALIDATETEXTURESTAGESTATECB)
                NvxD3D9ValidateTextureStageState;
        callbacks.DrawPrimitives2 = NvxD3D9DrawPrimitives2;
        bytes = data->dwExpectedSize < sizeof(callbacks) ? data->dwExpectedSize : sizeof(callbacks);
        if (data->lpvData && bytes)
            NvxD3D9CopyMemory(data->lpvData, &callbacks, bytes);
        data->dwActualSize = sizeof(callbacks);
        data->ddRVal = bytes ? DD_OK : DDERR_MOREDATA;
        return DDHAL_DRIVER_HANDLED;
    }

    data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
    return DDHAL_DRIVER_HANDLED;
}

DWORD WINAPI DriverInit(DWORD sharedContext)
{
    WVBDD *shared = (WVBDD *)(ULONG_PTR)sharedContext;
    if (!shared || shared->size != sizeof(*shared) || shared->version != WD_VERSION)
        return 0;

    {
        NVX_MESA9_API *probe = NvxMesa9Create();
        if (!probe) {
            shared->d3dglobal = 0;
            shared->d3dcb = 0;
            shared->getdriverinfo = 0;
            return 1;
        }
        NvxMesa9Destroy(probe);
    }
    NvxD3D9ZeroMemory(&g_D3DGlobal, sizeof(g_D3DGlobal));
    g_D3DGlobal.dwSize = sizeof(g_D3DGlobal);
    g_D3DGlobal.hwCaps.dwSize = sizeof(g_D3DGlobal.hwCaps);
    g_D3DGlobal.hwCaps.dwFlags = D3DDD_COLORMODEL | D3DDD_DEVCAPS |
        D3DDD_TRICAPS | D3DDD_DEVICERENDERBITDEPTH | D3DDD_MAXVERTEXCOUNT;
    g_D3DGlobal.hwCaps.dcmColorModel = D3DCOLOR_RGB;
    /* Only transformed, diffuse triangle lists and clear are implemented. */
    g_D3DGlobal.hwCaps.dwDevCaps = D3DDEVCAPS_HWRASTERIZATION |
        D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_FLOATTLVERTEX;
    g_D3DGlobal.hwCaps.dtcTransformCaps.dwSize = sizeof(D3DTRANSFORMCAPS);
    g_D3DGlobal.hwCaps.dlcLightingCaps.dwSize = sizeof(D3DLIGHTINGCAPS);
    g_D3DGlobal.hwCaps.dpcTriCaps.dwSize = sizeof(D3DPRIMCAPS);
    /* Advertise only the transformed diffuse triangle path implemented by
     * DP2. In particular, do not claim texture, depth, or shader features. */
    g_D3DGlobal.hwCaps.dpcTriCaps.dwMiscCaps = D3DPMISCCAPS_CULLNONE;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB;
    g_D3DGlobal.hwCaps.dwDeviceRenderBitDepth = DDBD_16 | DDBD_32;
    g_D3DGlobal.hwCaps.dwMaxVertexCount = NVX_D3D9_MAX_TRIANGLES * 3U;

    NvxD3D9ZeroMemory(&g_D3DCallbacks, sizeof(g_D3DCallbacks));
    g_D3DCallbacks.dwSize = sizeof(g_D3DCallbacks);
    g_D3DCallbacks.ContextCreate = NvxD3D9ContextCreate;
    g_D3DCallbacks.ContextDestroy = NvxD3D9ContextDestroy;
    g_D3DCallbacks.ContextDestroyAll = NvxD3D9ContextDestroyAll;

    shared->d3dglobal = (WD32)(ULONG_PTR)&g_D3DGlobal;
    shared->d3dcb = (WD32)(ULONG_PTR)&g_D3DCallbacks;
    shared->getdriverinfo = (WD32)(ULONG_PTR)NvxD3D9GetDriverInfo;
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        DWORD processId = GetCurrentProcessId();
        NVX_D3D9_PROCESS_STATE *state =
            NvxD3D9GetProcessState(processId, FALSE);
        if (state) {
            HANDLE heap;
            NvxD3D9LockProcessStates();
            heap = state->Heap;
            state->Contexts = NULL;
            state->Heap = NULL;
            state->ProcessId = 0;
            NvxD3D9UnlockProcessStates();
            /* Process teardown reclaims device state and heap contents. Avoid
             * calling into Mesa while the DLL loader lock is held. */
            if (heap)
                HeapDestroy(heap);
        }
    }
    return TRUE;
}
