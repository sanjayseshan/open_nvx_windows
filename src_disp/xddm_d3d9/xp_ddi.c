#include "../driver.h"
#include "nvx_xp_ddi_abi.h"
#include "../../src_shared/nvx_d3d9_legacy_caps.h"
#include "../../src_shared/nvx_d3d9_legacy_fvf.h"

#if !defined(NVX_DDI_NT4) && \
    (!defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0501)
extern HANDLE NTAPI PsGetCurrentProcessId(VOID);
extern VOID NTAPI KeClearEvent(PVOID Event);
extern VOID NTAPI KeInitializeEvent(PVOID Event, ULONG Type, BOOLEAN State);
extern LONG NTAPI KeSetEvent(PVOID Event, LONG Increment, BOOLEAN Wait);
extern LONG NTAPI KeWaitForSingleObject(
    PVOID Object, ULONG WaitReason, ULONG WaitMode, BOOLEAN Alertable,
    PLARGE_INTEGER Timeout);
#define NVX_XP_D3D9_WIN32K_EVENT_API 0
#elif !defined(NVX_DDI_NT4)
#define NVX_XP_D3D9_WIN32K_EVENT_API 1
#endif
#if !defined(NVX_DDI_NT4) && NVX_XP_D3D9_WIN32K_EVENT_API
#define NVX_XP_D3D9_SIGNAL_EVENT(event) ((void)EngSetEvent(event))
#define NVX_XP_D3D9_CLEAR_EVENT(event) EngClearEvent(event)
#elif !defined(NVX_DDI_NT4)
#define NVX_XP_D3D9_SIGNAL_EVENT(event) \
    ((void)KeSetEvent(event, 0, FALSE))
#define NVX_XP_D3D9_CLEAR_EVENT(event) ((void)KeClearEvent(event))
#endif

DWORD
NvxDispCurrentProcessId(VOID)
{
#ifdef NVX_DDI_NT4
    /* NT4 WIN32K.SYS has no EngGetCurrentProcessId; the process handle is a stable per-process token. */
    return (DWORD)(ULONG_PTR)EngGetProcessHandle();
#elif NVX_XP_D3D9_WIN32K_EVENT_API
    return (DWORD)(ULONG_PTR)EngGetCurrentProcessId();
#else
    return (DWORD)(ULONG_PTR)PsGetCurrentProcessId();
#endif
}
#include <ddrawi.h>
#include <d3dhal.h>

#ifndef D3DPMISCCAPS_COLORWRITEENABLE
#define D3DPMISCCAPS_COLORWRITEENABLE 0x00000080UL
#endif

/* Wine's legacy DDK header stops at the DX7 DP2 token set. The DX8+ token
 * layout is the D3D9 contract used by the runtime on Windows 2000/XP. */
#ifndef D3DDP2OP_MULTIPLYTRANSFORM
#define D3DDP2OP_MULTIPLYTRANSFORM 65U
typedef struct _NVX_XP_D3DHAL_DP2MULTIPLYTRANSFORM {
    D3DTRANSFORMSTATETYPE xfrmType;
    D3DMATRIX matrix;
} NVX_XP_D3DHAL_DP2MULTIPLYTRANSFORM;
#define D3DHAL_DP2MULTIPLYTRANSFORM NVX_XP_D3DHAL_DP2MULTIPLYTRANSFORM
#endif
#define NVX_XP_D3DDP2OP_SETCLIPPLANE 44U
#define NVX_XP_D3DDP2OP_SETSCISSORRECT 79U
typedef struct _NVX_XP_D3DHAL_DP2SETCLIPPLANE {
    DWORD dwIndex;
    D3DVALUE plane[4];
} NVX_XP_D3DHAL_DP2SETCLIPPLANE;

#define NVX_XP_D3DGDI2_MAGIC 0xffffffffUL
#define NVX_XP_D3DGDI2_TYPE_GETD3DCAPS8 0x01UL
#define NVX_XP_D3DGDI2_TYPE_GETD3DCAPS9 0x10UL
#define NVX_XP_D3DGDI2_TYPE_GETFORMATCOUNT 0x02UL
#define NVX_XP_D3DGDI2_TYPE_GETFORMAT 0x03UL
#define NVX_XP_D3DGDI2_TYPE_DXVERSION 0x04UL
#define NVX_XP_D3DGDI2_TYPE_GETDDIVERSION 0x23UL
#define NVX_XP_D3DGDI2_TYPE_GETEXTENDEDMODECOUNT 0x11UL
#define NVX_XP_D3DGDI2_TYPE_GETADAPTERGROUP 0x13UL
#define NVX_XP_D3DGDI2_TYPE_DEFERRED_AGP_AWARE 0x18UL
#define NVX_XP_D3DGDI2_TYPE_GETD3DQUERYCOUNT 0x21UL
#define NVX_XP_DX9_DDI_VERSION 4UL
#define NVX_XP_DX9_RUNTIME_VERSION 0x00000900UL
#define NVX_XP_D3DDEVCAPS_FLOATTLVERTEX 0x00000001UL
#define NVX_XP_D3DDEVCAPS_TEXTURESYSTEMMEMORY 0x00000100UL
#define NVX_XP_D3DDEVCAPS_DRAWPRIMITIVES2 0x00002000UL
#define NVX_XP_D3DDEVCAPS_HWRASTERIZATION 0x00080000UL

typedef struct _NVX_XP_DD_GETDRIVERINFO2DATA {
    DWORD dwReserved, dwMagic, dwType, dwExpectedSize;
} NVX_XP_DD_GETDRIVERINFO2DATA;
typedef struct _NVX_XP_DD_DXVERSION {
    NVX_XP_DD_GETDRIVERINFO2DATA gdi2;
    DWORD dwDXVersion, dwReserved;
} NVX_XP_DD_DXVERSION;
typedef struct _NVX_XP_DD_GETDDIVERSIONDATA {
    NVX_XP_DD_GETDRIVERINFO2DATA gdi2;
    DWORD dwDXVersion, dwDDIVersion;
} NVX_XP_DD_GETDDIVERSIONDATA;
typedef struct _NVX_XP_DD_GETFORMATCOUNTDATA {
    NVX_XP_DD_GETDRIVERINFO2DATA gdi2;
    DWORD dwFormatCount, dwReserved;
} NVX_XP_DD_GETFORMATCOUNTDATA;
typedef struct _NVX_XP_DD_GETFORMATDATA {
    NVX_XP_DD_GETDRIVERINFO2DATA gdi2;
    DWORD dwFormatIndex;
    DDPIXELFORMAT format;
} NVX_XP_DD_GETFORMATDATA;
typedef struct _NVX_XP_DD_GETEXTENDEDMODECOUNTDATA {
    NVX_XP_DD_GETDRIVERINFO2DATA gdi2;
    DWORD dwModeCount, dwReserved;
} NVX_XP_DD_GETEXTENDEDMODECOUNTDATA;
typedef struct _NVX_XP_DD_GETADAPTERGROUPDATA {
    NVX_XP_DD_GETDRIVERINFO2DATA gdi2;
    ULONG_PTR ulUniqueAdapterGroupId;
    DWORD dwReserved1, dwReserved2;
} NVX_XP_DD_GETADAPTERGROUPDATA;
typedef struct _NVX_XP_DD_GETD3DQUERYCOUNTDATA {
    NVX_XP_DD_GETDRIVERINFO2DATA gdi2;
    DWORD dwNumQueries;
} NVX_XP_DD_GETD3DQUERYCOUNTDATA;
typedef struct _NVX_XP_SHADERCAPS4 { DWORD v[4]; } NVX_XP_SHADERCAPS4;
typedef struct _NVX_XP_SHADERCAPS5 { DWORD v[5]; } NVX_XP_SHADERCAPS5;
typedef struct _NVX_XP_D3DCAPS8 {
    DWORD DeviceType, AdapterOrdinal;
    DWORD Caps, Caps2, Caps3, PresentationIntervals;
    DWORD CursorCaps, DevCaps;
    DWORD PrimitiveMiscCaps, RasterCaps, ZCmpCaps, SrcBlendCaps;
    DWORD DestBlendCaps, AlphaCmpCaps, ShadeCaps, TextureCaps;
    DWORD TextureFilterCaps, CubeTextureFilterCaps, VolumeTextureFilterCaps;
    DWORD TextureAddressCaps, VolumeTextureAddressCaps, LineCaps;
    DWORD MaxTextureWidth, MaxTextureHeight, MaxVolumeExtent;
    DWORD MaxTextureRepeat, MaxTextureAspectRatio, MaxAnisotropy;
    float MaxVertexW, GuardBandLeft, GuardBandTop, GuardBandRight;
    float GuardBandBottom, ExtentsAdjust;
    DWORD StencilCaps, FVFCaps, TextureOpCaps, MaxTextureBlendStages;
    DWORD MaxSimultaneousTextures, VertexProcessingCaps, MaxActiveLights;
    DWORD MaxUserClipPlanes, MaxVertexBlendMatrices;
    DWORD MaxVertexBlendMatrixIndex;
    float MaxPointSize;
    DWORD MaxPrimitiveCount, MaxVertexIndex, MaxStreams, MaxStreamStride;
    DWORD VertexShaderVersion, MaxVertexShaderConst, PixelShaderVersion;
    float MaxPixelShaderValue;
} NVX_XP_D3DCAPS8;
typedef struct _NVX_XP_D3DCAPS9 {
    DWORD DeviceType, AdapterOrdinal;
    DWORD Caps, Caps2, Caps3, PresentationIntervals;
    DWORD CursorCaps, DevCaps;
    DWORD PrimitiveMiscCaps, RasterCaps, ZCmpCaps, SrcBlendCaps;
    DWORD DestBlendCaps, AlphaCmpCaps, ShadeCaps, TextureCaps;
    DWORD TextureFilterCaps, CubeTextureFilterCaps, VolumeTextureFilterCaps;
    DWORD TextureAddressCaps, VolumeTextureAddressCaps, LineCaps;
    DWORD MaxTextureWidth, MaxTextureHeight, MaxVolumeExtent;
    DWORD MaxTextureRepeat, MaxTextureAspectRatio, MaxAnisotropy;
    float MaxVertexW, GuardBandLeft, GuardBandTop, GuardBandRight;
    float GuardBandBottom, ExtentsAdjust;
    DWORD StencilCaps, FVFCaps, TextureOpCaps, MaxTextureBlendStages;
    DWORD MaxSimultaneousTextures, VertexProcessingCaps, MaxActiveLights;
    DWORD MaxUserClipPlanes, MaxVertexBlendMatrices;
    DWORD MaxVertexBlendMatrixIndex;
    float MaxPointSize;
    DWORD MaxPrimitiveCount, MaxVertexIndex, MaxStreams, MaxStreamStride;
    DWORD VertexShaderVersion, MaxVertexShaderConst;
    DWORD PixelShaderVersion;
    float PixelShader1xMaxValue;
    DWORD DevCaps2;
    float MaxNpatchTessellationLevel;
    DWORD Reserved5, MasterAdapterOrdinal, AdapterOrdinalInGroup;
    DWORD NumberOfAdaptersInGroup, DeclTypes, NumSimultaneousRTs;
    DWORD StretchRectFilterCaps;
    NVX_XP_SHADERCAPS4 VS20Caps;
    NVX_XP_SHADERCAPS5 PS20Caps;
    DWORD VertexTextureFilterCaps, MaxVShaderInstructionsExecuted;
    DWORD MaxPShaderInstructionsExecuted, MaxVertexShader30InstructionSlots;
    DWORD MaxPixelShader30InstructionSlots;
} NVX_XP_D3DCAPS9;
typedef char NVX_XP_D3DCAPS8_SIZE_CHECK[
    sizeof(NVX_XP_D3DCAPS8) == 212 ? 1 : -1];
typedef char NVX_XP_D3DCAPS9_SIZE_CHECK[
    sizeof(NVX_XP_D3DCAPS9) == 304 ? 1 : -1];

#define NVX_XP_D3D9_BINDING_COUNT 32U
#define NVX_XP_D3D9_SURFACE_BINDING_COUNT 256U
#define NVX_XP_D3D9_CONTEXT_BINDING_COUNT 64U
#define NVX_XP_DDHAL_MISC2_CREATESURFACEEX 0x00000002UL
#define NVX_XP_D3DHAL3_DRAWPRIMITIVES2 0x00000008UL
#define NVX_XP_D3DHAL3_VALIDATETEXTURESTAGESTATE 0x00000004UL
#define NVX_XP_D3DCLEAR_TARGET 0x00000001UL
#define NVX_XP_D3DRS_ZENABLE 7UL
#define NVX_XP_D3DZB_FALSE 0UL
#define NVX_XP_D3D9_MAX_CLEAR_RECTS 128U
#define NVX_XP_D3DDP2OP_CREATEVERTEXSHADERDECL 71U
#define NVX_XP_D3DDP2OP_DELETEVERTEXSHADERDECL 72U
#define NVX_XP_D3DDP2OP_SETVERTEXSHADERDECL 73U
#define NVX_XP_D3DDP2OP_SETVERTEXSHADERFUNC 76U
#define NVX_XP_D3DDP2OP_SETVERTEXSHADER 47U
#define NVX_XP_D3DDP2OP_SETPIXELSHADER 56U
#define NVX_XP_D3DDP2OP_SETSTREAMSOURCE 49U
#define NVX_XP_D3DDP2OP_SETSTREAMSOURCEUM 50U
#define NVX_XP_D3DDP2OP_SETSTREAMSOURCE2 80U
#define NVX_XP_D3DDP2OP_SETINDICES 51U
#define NVX_XP_D3DDP2OP_DRAWPRIMITIVE2 59U
#define NVX_XP_D3DDP2OP_DRAWINDEXEDPRIMITIVE2 60U
#define NVX_XP_D3DDP2OP_DRAWPRIMITIVE 52U

static BOOL NvxXpD3d9UserSpanValid(ULONG_PTR address, DWORD bytes)
{
    ULONG_PTR highestUserAddress;

#if defined(_WIN64)
    /* Windows XP x64 uses an 8-TB user address space. */
    highestUserAddress = (ULONG_PTR)0x000007FFFFFFFFFFULL;
#else
    /* Conservative default 2-GB split. /3GB allocations fail closed here. */
    highestUserAddress = (ULONG_PTR)0x7FFEFFFFUL;
#endif
    return address <= highestUserAddress &&
        (!bytes || (ULONG_PTR)(bytes - 1U) <= highestUserAddress - address);
}

typedef struct _NVX_XP_D3D9_PROCESS_BINDING {
    DWORD ProcessId;
    DHPDEV Device;
} NVX_XP_D3D9_PROCESS_BINDING;

#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
typedef struct _NVX_XP_D3D9_SURFACE_BINDING {
    DWORD ProcessId;
    LPDDRAWI_DIRECTDRAW_LCL DirectDraw;
    DWORD SurfaceHandle;
    LPDDRAWI_DDRAWSURFACE_LCL Surface;
} NVX_XP_D3D9_SURFACE_BINDING;

typedef struct _NVX_XP_D3D9_CONTEXT_BINDING {
    DWORD ProcessId;
    DWORD ContextId;
    DHPDEV Device;
    LPDDRAWI_DIRECTDRAW_LCL DirectDraw;
    LPDDRAWI_DDRAWSURFACE_LCL Target;
    LPDDRAWI_DDRAWSURFACE_LCL DepthTarget;
    BOOL DepthEnabled;
    DWORD Stream0Handle;
    DWORD Stream0Offset;
    DWORD Stream0Stride;
    BOOL Stream0UserMemory;
    DWORD IndexBufferHandle;
    DWORD IndexBufferStride;
} NVX_XP_D3D9_CONTEXT_BINDING;

typedef struct _NVX_XP_DDHAL_CREATESURFACEEXDATA {
    DWORD dwFlags;
    LPDDRAWI_DIRECTDRAW_LCL lpDDLcl;
    LPDDRAWI_DDRAWSURFACE_LCL lpDDSLcl;
    HRESULT ddRVal;
} NVX_XP_DDHAL_CREATESURFACEEXDATA;

typedef struct _NVX_XP_D3D9_CLEAR_PAYLOAD {
    NVX_XPDM_D3D9_BROKER_CLEAR Header;
    NVX_XPDM_D3D9_BROKER_RECT Rects[NVX_XP_D3D9_MAX_CLEAR_RECTS];
} NVX_XP_D3D9_CLEAR_PAYLOAD;

typedef struct _NVX_XP_D3D9_DP2_SETSTREAMSOURCEUM {
    DWORD Stream;
    DWORD Stride;
} NVX_XP_D3D9_DP2_SETSTREAMSOURCEUM;

typedef struct _NVX_XP_D3D9_DP2_SETVERTEXSHADER {
    DWORD Handle;
} NVX_XP_D3D9_DP2_SETVERTEXSHADER;

typedef struct _NVX_XP_D3D9_DP2_SETPIXELSHADER {
    DWORD Handle;
} NVX_XP_D3D9_DP2_SETPIXELSHADER;

typedef struct _NVX_XP_D3D9_DP2_CREATEVERTEXSHADERDECL {
    DWORD Handle;
    DWORD ElementCount;
} NVX_XP_D3D9_DP2_CREATEVERTEXSHADERDECL;

typedef struct _NVX_XP_D3D9_DP2_SETSTREAMSOURCE {
    DWORD Stream;
    DWORD VertexBuffer;
    DWORD Stride;
} NVX_XP_D3D9_DP2_SETSTREAMSOURCE;

typedef struct _NVX_XP_D3D9_DP2_SETSTREAMSOURCE2 {
    DWORD Stream;
    DWORD VertexBuffer;
    DWORD Offset;
    DWORD Stride;
} NVX_XP_D3D9_DP2_SETSTREAMSOURCE2;

typedef struct _NVX_XP_D3D9_DP2_SETINDICES {
    DWORD IndexBuffer;
    DWORD Stride;
} NVX_XP_D3D9_DP2_SETINDICES;

typedef struct _NVX_XP_D3D9_DP2_DRAWINDEXEDPRIMITIVE2 {
    D3DPRIMITIVETYPE primType;
    LONG BaseVertexOffset;
    DWORD MinIndex;
    DWORD NumVertices;
    DWORD StartIndexOffset;
    DWORD PrimitiveCount;
} NVX_XP_D3D9_DP2_DRAWINDEXEDPRIMITIVE2;
typedef char NVX_XP_D3D9_DP2_DRAWINDEXEDPRIMITIVE2_SIZE_CHECK[
    sizeof(NVX_XP_D3D9_DP2_DRAWINDEXEDPRIMITIVE2) == 24 ? 1 : -1];

typedef struct _NVX_XP_D3D9_DP2_DRAWPRIMITIVE2 {
    D3DPRIMITIVETYPE PrimitiveType;
    DWORD FirstVertexOffset;
    DWORD PrimitiveCount;
} NVX_XP_D3D9_DP2_DRAWPRIMITIVE2;

typedef struct _NVX_XP_D3D9_DP2_DRAWPRIMITIVE {
    DWORD PrimitiveType;
    DWORD VertexStart;
    DWORD PrimitiveCount;
} NVX_XP_D3D9_DP2_DRAWPRIMITIVE;

static BOOL
NvxXpD3d9NormalizedDrawExtent(const BYTE *bytes, DWORD byteCount,
                              DWORD *maxVertexExclusive)
{
    DWORD offset = 0, extent = 0;
    if (!bytes || !maxVertexExclusive)
        return FALSE;
    while (offset < byteCount) {
        D3DHAL_DP2COMMAND command;
        DWORD i;
        if (byteCount - offset < sizeof(command))
            return FALSE;
        CopyMemory(&command, bytes + offset, sizeof(command));
        offset += sizeof(command);
        if (command.bCommand == D3DDP2OP_POINTS) {
            DWORD count = command.wPrimitiveCount;
            if (count > (byteCount - offset) / sizeof(D3DHAL_DP2POINTS))
                return FALSE;
            for (i = 0; i < count; ++i) {
                D3DHAL_DP2POINTS points;
                DWORD end;
                CopyMemory(&points, bytes + offset + i * sizeof(points),
                    sizeof(points));
                end = (DWORD)points.wVStart + points.wCount;
                if (end < points.wVStart)
                    return FALSE;
                if (end > extent)
                    extent = end;
            }
            offset += count * sizeof(D3DHAL_DP2POINTS);
        } else if (command.bCommand == D3DDP2OP_INDEXEDTRIANGLELIST2 ||
                   command.bCommand == D3DDP2OP_INDEXEDTRIANGLESTRIP ||
                   command.bCommand == D3DDP2OP_INDEXEDTRIANGLEFAN) {
            WORD baseVertex;
            DWORD indexCount, i;
            if (byteCount - offset < sizeof(baseVertex))
                return FALSE;
            CopyMemory(&baseVertex, bytes + offset, sizeof(baseVertex));
            offset += sizeof(baseVertex);
            indexCount = command.bCommand == D3DDP2OP_INDEXEDTRIANGLELIST2 ?
                command.wPrimitiveCount * 3U :
                (DWORD)command.wPrimitiveCount + 2U;
            if (indexCount > (byteCount - offset) / sizeof(WORD))
                return FALSE;
            for (i = 0; i < indexCount; ++i) {
                WORD index;
                DWORD actual;
                CopyMemory(&index, bytes + offset + i * sizeof(index),
                    sizeof(index));
                actual = (DWORD)baseVertex + index;
                if (actual > 0xffffU)
                    return FALSE;
                if (actual + 1U > extent)
                    extent = actual + 1U;
            }
            offset += indexCount * sizeof(WORD);
        } else if (command.bCommand == D3DDP2OP_LINELIST ||
                   command.bCommand == D3DDP2OP_LINESTRIP ||
                   command.bCommand == D3DDP2OP_TRIANGLELIST ||
                   command.bCommand == D3DDP2OP_TRIANGLESTRIP ||
                   command.bCommand == D3DDP2OP_TRIANGLEFAN) {
            D3DHAL_DP2STARTVERTEX start;
            DWORD perPrimitive, extra, end;
            if (byteCount - offset < sizeof(start))
                return FALSE;
            CopyMemory(&start, bytes + offset, sizeof(start));
            offset += sizeof(start);
            if (command.bCommand == D3DDP2OP_LINELIST)
                perPrimitive = 2U, extra = 0U;
            else if (command.bCommand == D3DDP2OP_LINESTRIP)
                perPrimitive = 1U, extra = 1U;
            else if (command.bCommand == D3DDP2OP_TRIANGLELIST)
                perPrimitive = 3U, extra = 0U;
            else
                perPrimitive = 1U, extra = 2U;
            if (command.wPrimitiveCount > (0xffffffffUL - extra) /
                    perPrimitive)
                return FALSE;
            end = (DWORD)start.wVStart +
                command.wPrimitiveCount * perPrimitive + extra;
            if (end < start.wVStart)
                return FALSE;
            if (end > extent)
                extent = end;
        } else {
            return FALSE;
        }
    }
    *maxVertexExclusive = extent;
    return TRUE;
}

typedef struct _NVX_XP_D3D9_VALIDATE_TSS_DATA {
    ULONG_PTR Context;
    DWORD Flags;
    ULONG_PTR Reserved;
    DWORD PassCount;
    HRESULT Result;
} NVX_XP_D3D9_VALIDATE_TSS_DATA;
typedef char NVX_XP_D3D9_VALIDATE_TSS_SIZE_CHECK[
    sizeof(NVX_XP_D3D9_VALIDATE_TSS_DATA) ==
        (sizeof(ULONG_PTR) == 8 ? 32 : 20) ? 1 : -1];
#endif

static HANDLE g_NvxXpD3d9BindingSemaphore;
static HANDLE g_NvxXpD3d9BrokerStateSemaphore;
static HANDLE g_NvxXpD3d9BrokerWaitSemaphore;
static PEVENT g_NvxXpD3d9BrokerEvent;
static DWORD g_NvxXpD3d9WorkerProcessId;
static DHPDEV g_NvxXpD3d9WorkerDevice;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
static volatile LONG g_NvxXpD3d9NextContextId;
static D3DHAL_GLOBALDRIVERDATA g_NvxXpD3d9GlobalDriverData;
static D3DHAL_CALLBACKS g_NvxXpD3d9Callbacks;
static DDSURFACEDESC g_NvxXpD3d9TextureFormats[3];
static volatile LONG g_NvxXpD3d9DirectDrawInfoTraceCount;
static volatile LONG g_NvxXpD3d9DirectDrawCallbackTraceCount;
static volatile LONG g_NvxXpD3d9SurfaceCallbackTraceCount;
static volatile LONG g_NvxXpD3d9DiscoveryTraceCount;
static volatile LONG g_NvxXpD3d9ContextTraceCount;
static volatile LONG g_NvxXpD3d9DrawTraceCount;

static VOID
NvxXpD3d9TraceLimited(volatile LONG *counter, LONG limit, ULONG stage,
                      ULONG value0, ULONG value1, ULONG value2)
{
    if (InterlockedIncrement(counter) <= limit)
        NvxDispLogEvent(stage, value0, value1, value2);
}
#endif
static NVX_XP_D3D9_PROCESS_BINDING
    g_NvxXpD3d9Bindings[NVX_XP_D3D9_BINDING_COUNT];
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
static NVX_XP_D3D9_SURFACE_BINDING
    g_NvxXpD3d9Surfaces[NVX_XP_D3D9_SURFACE_BINDING_COUNT];
static NVX_XP_D3D9_CONTEXT_BINDING
    g_NvxXpD3d9Contexts[NVX_XP_D3D9_CONTEXT_BINDING_COUNT];
static const GUID g_NvxXpGuidMiscellaneous2Callbacks =
    {0x406b2f00,0x3e5a,0x11d1,{0xb6,0x40,0x00,0xaa,0x00,0xa1,0xf9,0x6a}};
static const GUID g_NvxXpGuidGetDriverInfo2 =
    {0xf828169c,0xa8e8,0x11d2,{0xa1,0xf2,0x00,0xa0,0xc9,0x83,0xea,0xf6}};
static const GUID g_NvxXpGuidD3DCallbacks2 =
    {0x0ba584e1,0x70b6,0x11d0,{0x88,0x9d,0x00,0xaa,0x00,0xbb,0xb7,0x6a}};
static const GUID g_NvxXpGuidD3DExtendedCaps =
    {0x7de41f80,0x9d93,0x11d0,{0x89,0xab,0x00,0xa0,0xc9,0x05,0x41,0x29}};
#endif

BOOL
NvxXpD3d9Initialize(VOID)
{
    ULONG failureMask;
    if (!g_NvxXpD3d9BindingSemaphore)
        g_NvxXpD3d9BindingSemaphore = EngCreateSemaphore();
    if (!g_NvxXpD3d9BrokerStateSemaphore)
        g_NvxXpD3d9BrokerStateSemaphore = EngCreateSemaphore();
    if (!g_NvxXpD3d9BrokerWaitSemaphore)
        g_NvxXpD3d9BrokerWaitSemaphore = EngCreateSemaphore();
#ifndef NVX_DDI_NT4
    if (!g_NvxXpD3d9BrokerEvent) {
#if NVX_XP_D3D9_WIN32K_EVENT_API
        if (!EngCreateEvent(&g_NvxXpD3d9BrokerEvent))
            g_NvxXpD3d9BrokerEvent = NULL;
#else
        g_NvxXpD3d9BrokerEvent = (PEVENT)EngAllocMem(
            FL_ZERO_MEMORY | FL_NONPAGED_MEMORY,
            sizeof(ULONG_PTR) * 8U, ALLOC_TAG);
        if (g_NvxXpD3d9BrokerEvent)
            KeInitializeEvent(g_NvxXpD3d9BrokerEvent, 1U, FALSE);
#endif
    }
#endif
    if (!g_NvxXpD3d9BindingSemaphore ||
        !g_NvxXpD3d9BrokerStateSemaphore ||
        !g_NvxXpD3d9BrokerWaitSemaphore
#ifndef NVX_DDI_NT4
        || !g_NvxXpD3d9BrokerEvent
#endif
        ) {
        failureMask =
            (g_NvxXpD3d9BindingSemaphore ? 0UL : 0x01UL) |
            (g_NvxXpD3d9BrokerStateSemaphore ? 0UL : 0x02UL) |
            (g_NvxXpD3d9BrokerWaitSemaphore ? 0UL : 0x04UL);
#ifndef NVX_DDI_NT4
        if (!g_NvxXpD3d9BrokerEvent)
            failureMask |= 0x08UL;
#endif
        NvxDispLogEvent(0xD30BUL,
            g_NvxXpD3d9BindingSemaphore != NULL,
            g_NvxXpD3d9BrokerStateSemaphore != NULL,
            g_NvxXpD3d9BrokerWaitSemaphore != NULL);
#ifndef NVX_DDI_NT4
        NvxDispLogEvent(0xD30CUL,
            g_NvxXpD3d9BrokerEvent != NULL,
            NVX_XP_D3D9_WIN32K_EVENT_API, 0);
#endif
        if (g_NvxXpD3d9BindingSemaphore)
            EngDeleteSemaphore(g_NvxXpD3d9BindingSemaphore);
        if (g_NvxXpD3d9BrokerStateSemaphore)
            EngDeleteSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
        if (g_NvxXpD3d9BrokerWaitSemaphore)
            EngDeleteSemaphore(g_NvxXpD3d9BrokerWaitSemaphore);
        if (g_NvxXpD3d9BrokerEvent) {
#if NVX_XP_D3D9_WIN32K_EVENT_API
            EngDeleteEvent(g_NvxXpD3d9BrokerEvent);
#else
            EngFreeMem(g_NvxXpD3d9BrokerEvent);
#endif
        }
        g_NvxXpD3d9BindingSemaphore = NULL;
        g_NvxXpD3d9BrokerStateSemaphore = NULL;
        g_NvxXpD3d9BrokerWaitSemaphore = NULL;
        g_NvxXpD3d9BrokerEvent = NULL;
        /* Stage 18 is already emitted on all supported diagnostic paths.
         * Put the failed object mask there too so the first failing create
         * is visible even when the lower-level D30x trace is filtered. */
        NvxDispLogEvent(18, failureMask, 0, 0);
        return FALSE;
    }
    return TRUE;
}

VOID
NvxXpD3d9Shutdown(VOID)
{
    HANDLE semaphore = g_NvxXpD3d9BindingSemaphore;
    HANDLE brokerStateSemaphore = g_NvxXpD3d9BrokerStateSemaphore;
    HANDLE brokerWaitSemaphore = g_NvxXpD3d9BrokerWaitSemaphore;
#ifndef NVX_DDI_NT4
    PEVENT brokerEvent = g_NvxXpD3d9BrokerEvent;
#endif
    g_NvxXpD3d9BindingSemaphore = NULL;
    g_NvxXpD3d9BrokerStateSemaphore = NULL;
    g_NvxXpD3d9BrokerWaitSemaphore = NULL;
    g_NvxXpD3d9BrokerEvent = NULL;
    if (semaphore)
        EngDeleteSemaphore(semaphore);
    if (brokerStateSemaphore)
        EngDeleteSemaphore(brokerStateSemaphore);
    if (brokerWaitSemaphore)
        EngDeleteSemaphore(brokerWaitSemaphore);
#ifndef NVX_DDI_NT4
    if (brokerEvent) {
#if NVX_XP_D3D9_WIN32K_EVENT_API
        EngDeleteEvent(brokerEvent);
#else
        EngFreeMem(brokerEvent);
#endif
    }
#endif
    g_NvxXpD3d9WorkerProcessId = 0;
    g_NvxXpD3d9WorkerDevice = NULL;
    ZeroMemory(g_NvxXpD3d9Bindings, sizeof(g_NvxXpD3d9Bindings));
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    ZeroMemory(g_NvxXpD3d9Surfaces, sizeof(g_NvxXpD3d9Surfaces));
    ZeroMemory(g_NvxXpD3d9Contexts, sizeof(g_NvxXpD3d9Contexts));
#endif
}

#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
static LPDDRAWI_DDRAWSURFACE_LCL
NvxXpD3d9LookupSurfaceLocked(DWORD processId,
                             LPDDRAWI_DIRECTDRAW_LCL directDraw,
                             DWORD surfaceHandle)
{
    ULONG i;
    if (!processId || !directDraw || !surfaceHandle)
        return NULL;
    for (i = 0; i < NVX_XP_D3D9_SURFACE_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_SURFACE_BINDING *entry = &g_NvxXpD3d9Surfaces[i];
        if (entry->ProcessId == processId &&
            entry->DirectDraw == directDraw &&
            entry->SurfaceHandle == surfaceHandle) {
            return entry->Surface;
        }
    }
    return NULL;
}

static LPDDRAWI_DIRECTDRAW_LCL
NvxXpD3d9LookupContextDirectDrawLocked(DWORD processId, DWORD contextId,
                                       DHPDEV device)
{
    ULONG i;
    if (!processId || !contextId || !device)
        return NULL;
    for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_CONTEXT_BINDING *entry = &g_NvxXpD3d9Contexts[i];
        if (entry->ProcessId == processId && entry->ContextId == contextId &&
            entry->Device == device) {
            return entry->DirectDraw;
        }
    }
    return NULL;
}

static BOOL
NvxXpD3d9SurfaceInfo(LPDDRAWI_DDRAWSURFACE_LCL surface,
                     DWORD *width, DWORD *height, DWORD *bytesPerPixel,
                     LONG *pitch, DWORD *format)
{
    const DDPIXELFORMAT *pf;
    if (!surface || !surface->lpGbl || !surface->lpSurfMore ||
        !surface->lpGbl->fpVidMem ||
        !width || !height || !bytesPerPixel || !pitch || !format)
        return FALSE;
    pf = &surface->lpGbl->ddpfSurface;
    *width = surface->lpGbl->wWidth;
    *height = surface->lpGbl->wHeight;
    *pitch = surface->lpGbl->lPitch;
    if (!(pf->dwFlags & DDPF_RGB) ||
        (pf->dwFlags & (DDPF_FOURCC | DDPF_YUV | DDPF_ZBUFFER)))
        return FALSE;
    if (!*width || !*height || *width > 8192U || *height > 8192U ||
        *pitch <= 0 || (DWORD)*pitch > 0xffffffffUL / *height)
        return FALSE;
    *format = NvxD3d9LegacyRgbFormat(pf->dwRGBBitCount,
        pf->dwRBitMask, pf->dwGBitMask, pf->dwBBitMask,
        pf->dwRGBAlphaBitMask, (pf->dwFlags & DDPF_ALPHAPIXELS) != 0,
        bytesPerPixel);
    if (!*format)
        return FALSE;
    if (*width > 0xffffffffUL / *bytesPerPixel ||
        (DWORD)*pitch < *width * *bytesPerPixel ||
        surface->lpSurfMore->dwBytesAllocated < (DWORD)*pitch * *height)
        return FALSE;
    return TRUE;
}

static BOOL
NvxXpD3d9ReadbackRect(DHPDEV device, DWORD contextId,
                      LPDDRAWI_DDRAWSURFACE_LCL target,
                      DWORD width, DWORD height, DWORD bytesPerPixel,
                      LONG pitch, DWORD surfaceHandle,
                      DWORD rectCount, const RECT *rects)
{
    NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
    NVX_XPDM_D3D9_BROKER_READBACK readback;
    BYTE *chunkBuffer;
    BYTE *destination;
    RECT fullRect;
    DWORD rowBytes, i;
    BOOL ok = FALSE;

    if (!device || !target || !target->lpGbl || !target->lpGbl->fpVidMem ||
        !(target->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) || pitch <= 0 ||
        !bytesPerPixel || !width || !height ||
        width > 0xffffffffUL / bytesPerPixel ||
        (DWORD)pitch > 0xffffffffUL / height)
        return FALSE;
    rowBytes = width * bytesPerPixel;
    if ((DWORD)pitch < rowBytes)
        return FALSE;
    if (!rectCount) {
        fullRect.left = 0;
        fullRect.top = 0;
        fullRect.right = (LONG)width;
        fullRect.bottom = (LONG)height;
        rects = &fullRect;
        rectCount = 1;
    }
    chunkBuffer = EngAllocMem(FL_ZERO_MEMORY,
        NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES, ALLOC_TAG);
    if (!chunkBuffer)
        return FALSE;
    destination = (BYTE *)(ULONG_PTR)target->lpGbl->fpVidMem;
    for (i = 0; i < rectCount; ++i) {
        DWORD y, leftBytes, rightBytes;
        if (rects[i].left < 0 || rects[i].top < 0 ||
            rects[i].right > (LONG)width || rects[i].bottom > (LONG)height ||
            rects[i].left >= rects[i].right || rects[i].top >= rects[i].bottom)
            goto done;
        leftBytes = (DWORD)rects[i].left * bytesPerPixel;
        rightBytes = (DWORD)rects[i].right * bytesPerPixel;
        for (y = (DWORD)rects[i].top; y < (DWORD)rects[i].bottom; ++y) {
            DWORD x = leftBytes;
            while (x < rightBytes) {
                DWORD bytes = rightBytes - x;
                if (bytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES)
                    bytes = NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES;
                readback.Offset = y * rowBytes + x;
                readback.Bytes = bytes;
                if (!NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_READBACK, contextId,
                        surfaceHandle, width, height, (DWORD)pitch,
                        0, 0, &readback, sizeof(readback), &completion,
                        chunkBuffer, bytes) ||
                    completion.Status != NVX_XPDM_D3D9_STATUS_OK ||
                    completion.ResultBytes != bytes)
                    goto done;
                CopyMemory(destination + y * (DWORD)pitch + x,
                    chunkBuffer, bytes);
                x += bytes;
            }
        }
    }
    ok = TRUE;
done:
    EngFreeMem(chunkBuffer);
    return ok;
}

static DWORD WINAPI
NvxXpD3d9DrawPrimitives2(LPD3DHAL_DRAWPRIMITIVES2DATA data)
{
    DWORD processId, contextId, width, height, bytesPerPixel, format;
    DWORD offset = 0;
    LONG pitch;
    DHPDEV device;
    LPDDRAWI_DDRAWSURFACE_LCL target, commands;
    LPDDRAWI_DDRAWSURFACE_LCL streamSurface = NULL;
    NVX_XP_D3D9_CONTEXT_BINDING *contextEntry = NULL;
    BYTE *commandBase;
    BYTE *normalizedDrawAllocation = NULL;
    BOOL bindingLocked = FALSE;
    ULONG contextIndex;
    DWORD userStreamStride = 0;
    BOOL userStreamBound = FALSE;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    data->dwErrorOffset = 0;
    contextId = (DWORD)data->dwhContext;
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DrawTraceCount, 16,
        0xD320UL, contextId, data->dwCommandLength, data->dwFlags);
    if (!contextId || (ULONG_PTR)contextId != data->dwhContext) {
        NvxXpD3d9TraceLimited(&g_NvxXpD3d9DrawTraceCount, 32,
            0xD321UL, contextId, (ULONG)data->ddrval, 0);
        return DDHAL_DRIVER_HANDLED;
    }
    processId = NvxDispCurrentProcessId();
    device = NvxXpD3d9LookupProcess(processId);
    if (!device || !g_NvxXpD3d9BindingSemaphore)
        goto invalid_context;
    /* Keep the context and surface records alive until all command parsing,
     * broker submissions, and readback have finished. CreateSurfaceEx and
     * ContextDestroy take this same lock before removing those records. */
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    bindingLocked = TRUE;
    target = NULL;
    for (contextIndex = 0; contextIndex < NVX_XP_D3D9_CONTEXT_BINDING_COUNT;
         ++contextIndex) {
        NVX_XP_D3D9_CONTEXT_BINDING *entry =
            &g_NvxXpD3d9Contexts[contextIndex];
        if (entry->ProcessId == processId && entry->ContextId == contextId &&
            entry->Device == device) {
            contextEntry = entry;
            target = entry->Target;
            break;
        }
    }
    if (!contextEntry || !target || !target->lpSurfMore ||
        !NvxXpD3d9SurfaceInfo(target, &width, &height, &bytesPerPixel,
            &pitch, &format)) {
        data->ddrval = DDERR_INVALIDOBJECT;
        goto done;
    }
    userStreamStride = contextEntry->Stream0Stride;
    userStreamBound = contextEntry->Stream0UserMemory;
    if (!data->dwCommandLength) {
        data->ddrval = DD_OK;
        goto done;
    }
    userStreamStride = NvxD3d9LegacyFvfStride(data->dwVertexType);
    userStreamBound = (data->dwFlags & D3DHALDP2_USERMEMVERTICES) != 0 &&
        userStreamStride != 0;
    commands = data->lpDDCommands;
    if (!commands || !commands->lpGbl || !commands->lpSurfMore ||
        !commands->lpGbl->fpVidMem ||
        !(commands->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
        data->dwCommandLength > commands->lpSurfMore->dwBytesAllocated ||
        data->dwCommandOffset >
            commands->lpSurfMore->dwBytesAllocated - data->dwCommandLength) {
        data->ddrval = DDERR_INVALIDPARAMS;
        goto done;
    }
    commandBase = (BYTE *)(ULONG_PTR)commands->lpGbl->fpVidMem +
        data->dwCommandOffset;
    while (offset < data->dwCommandLength) {
        D3DHAL_DP2COMMAND command;
        D3DHAL_DP2CLEAR clearHeader;
        NVX_XPDM_D3D9_BROKER_RENDER_STATE renderState;
        NVX_XPDM_D3D9_BROKER_TEXTURE_STAGE_STATE textureState;
        NVX_XPDM_D3D9_BROKER_TRANSFORM transform;
        NVX_XPDM_D3D9_BROKER_MATERIAL material;
        NVX_XPDM_D3D9_BROKER_LIGHT light;
        NVX_XP_D3D9_CLEAR_PAYLOAD payload;
        NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
        const BYTE *commandData;
        const BYTE *drawCommandData;
        BYTE normalizedDrawLocal[sizeof(D3DHAL_DP2COMMAND) +
            sizeof(D3DHAL_DP2POINTS)];
        DWORD normalizedDrawBytes = 0;
        DWORD rectCount, clearBytes, i;
        DWORD consumedCommandBytes;
        BOOL normalizedDrawPrimitive = FALSE;

        if (data->dwCommandLength - offset < sizeof(command)) {
            data->dwErrorOffset = data->dwCommandOffset + offset;
            break;
        }
        CopyMemory(&command, commandBase + offset, sizeof(command));
        drawCommandData = commandBase + offset;
        consumedCommandBytes = sizeof(command);
        if (command.bCommand == NVX_XP_D3DDP2OP_SETPIXELSHADER) {
            NVX_XP_D3D9_DP2_SETPIXELSHADER shader;
            if (command.wPrimitiveCount > 1U ||
                sizeof(shader) > data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            CopyMemory(&shader, commandBase + offset + sizeof(command),
                sizeof(shader));
            if (shader.Handle != 0U) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            /* A null pixel shader selects the fixed-function texture stages. */
            offset += sizeof(command) + sizeof(shader);
            continue;
        }
        if (command.bCommand ==
                NVX_XP_D3DDP2OP_CREATEVERTEXSHADERDECL) {
            NVX_XP_D3D9_DP2_CREATEVERTEXSHADERDECL declaration;
            DWORD remaining, declarationBytes;
            if (command.wPrimitiveCount != 1U ||
                sizeof(declaration) > data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            CopyMemory(&declaration,
                commandBase + offset + sizeof(command), sizeof(declaration));
            remaining = data->dwCommandLength - offset - sizeof(command) -
                sizeof(declaration);
            if (declaration.Handle != data->dwVertexType ||
                !NvxD3d9LegacyFvfStride(declaration.Handle) ||
                declaration.ElementCount > remaining / 8U) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            declarationBytes = declaration.ElementCount * 8U;
            offset += sizeof(command) + sizeof(declaration) +
                declarationBytes;
            continue;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_SETVERTEXSHADERFUNC) {
            DWORD handle;
            if (command.wPrimitiveCount != 1U ||
                sizeof(handle) > data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            CopyMemory(&handle, commandBase + offset + sizeof(command),
                sizeof(handle));
            if (handle != 0U) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            offset += sizeof(command) + sizeof(handle);
            continue;
        }
        if (command.bCommand ==
                NVX_XP_D3DDP2OP_DELETEVERTEXSHADERDECL ||
            command.bCommand == NVX_XP_D3DDP2OP_SETVERTEXSHADER ||
            command.bCommand == NVX_XP_D3DDP2OP_SETVERTEXSHADERDECL) {
            NVX_XP_D3D9_DP2_SETVERTEXSHADER shader;
            BOOL mustMatch = command.bCommand !=
                NVX_XP_D3DDP2OP_DELETEVERTEXSHADERDECL;
            if (command.wPrimitiveCount != 1U ||
                sizeof(shader) > data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            CopyMemory(&shader, commandBase + offset + sizeof(command),
                sizeof(shader));
            /* The fixed-function runtime sends its active FVF in this token
             * even when programmable vertex processing is not advertised. */
            if ((mustMatch && shader.Handle != data->dwVertexType) ||
                !NvxD3d9LegacyFvfStride(shader.Handle)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            offset += sizeof(command) + sizeof(shader);
            continue;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_SETSTREAMSOURCEUM) {
            NVX_XP_D3D9_DP2_SETSTREAMSOURCEUM source;
            DWORD sourceBytes = command.wPrimitiveCount * sizeof(source);
            if (command.wPrimitiveCount != 1U ||
                sourceBytes > data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            CopyMemory(&source, commandBase + offset + sizeof(command),
                sizeof(source));
            if (source.Stream != 0U ||
                source.Stride != NvxD3d9LegacyFvfStride(data->dwVertexType) ||
                !(data->dwFlags & D3DHALDP2_USERMEMVERTICES)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            userStreamStride = source.Stride;
            userStreamBound = TRUE;
            contextEntry->Stream0Handle = 0;
            contextEntry->Stream0Offset = 0;
            contextEntry->Stream0Stride = source.Stride;
            contextEntry->Stream0UserMemory = TRUE;
            offset += sizeof(command) + sourceBytes;
            continue;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_SETSTREAMSOURCE ||
            command.bCommand == NVX_XP_D3DDP2OP_SETSTREAMSOURCE2) {
            DWORD i;
            DWORD recordBytes = command.bCommand ==
                NVX_XP_D3DDP2OP_SETSTREAMSOURCE ?
                sizeof(NVX_XP_D3D9_DP2_SETSTREAMSOURCE) :
                sizeof(NVX_XP_D3D9_DP2_SETSTREAMSOURCE2);
            if (!command.wPrimitiveCount || command.wPrimitiveCount > 16U ||
                command.wPrimitiveCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        recordBytes) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                DWORD stream, handle, streamOffset, stride;
                LPDDRAWI_DDRAWSURFACE_LCL buffer = NULL;
                if (command.bCommand == NVX_XP_D3DDP2OP_SETSTREAMSOURCE) {
                    NVX_XP_D3D9_DP2_SETSTREAMSOURCE source;
                    CopyMemory(&source, commandBase + offset +
                        sizeof(command) + i * recordBytes, sizeof(source));
                    stream = source.Stream;
                    handle = source.VertexBuffer;
                    streamOffset = 0;
                    stride = source.Stride;
                } else {
                    NVX_XP_D3D9_DP2_SETSTREAMSOURCE2 source;
                    CopyMemory(&source, commandBase + offset +
                        sizeof(command) + i * recordBytes, sizeof(source));
                    stream = source.Stream;
                    handle = source.VertexBuffer;
                    streamOffset = source.Offset;
                    stride = source.Stride;
                }
                if (stream != 0U || (handle &&
                        stride != NvxD3d9LegacyFvfStride(data->dwVertexType))) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * recordBytes;
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                if (handle) {
                    buffer = NvxXpD3d9LookupSurfaceLocked(processId,
                        contextEntry->DirectDraw, handle);
                    if (!buffer || !buffer->lpGbl || !buffer->lpSurfMore ||
                        !buffer->lpGbl->fpVidMem ||
                        !(buffer->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
                        buffer->lpSurfMore->dwSurfaceHandle != handle ||
                        streamOffset > buffer->lpSurfMore->dwBytesAllocated) {
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            sizeof(command) + i * recordBytes;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto done;
                    }
                }
                contextEntry->Stream0Handle = handle;
                contextEntry->Stream0Offset = streamOffset;
                contextEntry->Stream0Stride = stride;
                contextEntry->Stream0UserMemory = FALSE;
            }
            userStreamStride = contextEntry->Stream0Stride;
            userStreamBound = contextEntry->Stream0UserMemory;
            offset += sizeof(command) +
                command.wPrimitiveCount * recordBytes;
            continue;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_SETINDICES) {
            NVX_XP_D3D9_DP2_SETINDICES indices;
            LPDDRAWI_DDRAWSURFACE_LCL buffer = NULL;
            if (command.wPrimitiveCount != 1U ||
                sizeof(indices) > data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            CopyMemory(&indices, commandBase + offset + sizeof(command),
                sizeof(indices));
            if (indices.IndexBuffer && indices.Stride != sizeof(WORD) &&
                indices.Stride != sizeof(DWORD)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            if (indices.IndexBuffer) {
                buffer = NvxXpD3d9LookupSurfaceLocked(processId,
                    contextEntry->DirectDraw, indices.IndexBuffer);
                if (!buffer || !buffer->lpGbl || !buffer->lpSurfMore ||
                    !buffer->lpGbl->fpVidMem ||
                    !(buffer->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
                    buffer->lpSurfMore->dwSurfaceHandle !=
                        indices.IndexBuffer) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
            }
            contextEntry->IndexBufferHandle = indices.IndexBuffer;
            contextEntry->IndexBufferStride = indices.Stride;
            offset += sizeof(command) + sizeof(indices);
            continue;
        }
        if (command.bCommand == D3DDP2OP_INDEXEDLINESTRIP) {
            DWORD recordCount = command.wPrimitiveCount;
            DWORD sourceIndexCount, sourceBytes, outputBytes, i;
            DWORD normalizedOffset = 0;
            BYTE *normalizedBytes;
            D3DHAL_DP2STARTVERTEX base;
            D3DHAL_DP2COMMAND normalized;
            if (recordCount > NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            sourceIndexCount = recordCount + 1U;
            if (sizeof(base) > data->dwCommandLength - offset -
                    sizeof(command) ||
                sourceIndexCount >
                    (data->dwCommandLength - offset - sizeof(command) -
                        sizeof(base)) / sizeof(WORD)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            sourceBytes = sizeof(base) + sourceIndexCount * sizeof(WORD);
            if (recordCount >
                    (NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES -
                        sizeof(command)) /
                            sizeof(D3DHAL_DP2INDEXEDLINELIST)) {
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            outputBytes = sizeof(command) + recordCount *
                sizeof(D3DHAL_DP2INDEXEDLINELIST);
            normalizedDrawAllocation = EngAllocMem(FL_ZERO_MEMORY,
                outputBytes, ALLOC_TAG);
            if (!normalizedDrawAllocation) {
                data->ddrval = DDERR_OUTOFMEMORY;
                goto done;
            }
            normalizedBytes = normalizedDrawAllocation;
            CopyMemory(&base, commandBase + offset + sizeof(command),
                sizeof(base));
            normalized = command;
            normalized.bCommand = D3DDP2OP_INDEXEDLINELIST;
            CopyMemory(normalizedBytes, &normalized, sizeof(normalized));
            normalizedOffset += sizeof(normalized);
            for (i = 0; i < recordCount; ++i) {
                WORD relative[2];
                D3DHAL_DP2INDEXEDLINELIST pair;
                DWORD first, second;
                CopyMemory(relative,
                    commandBase + offset + sizeof(command) + sizeof(base) +
                        i * sizeof(WORD), sizeof(WORD));
                CopyMemory(relative + 1,
                    commandBase + offset + sizeof(command) + sizeof(base) +
                        (i + 1U) * sizeof(WORD), sizeof(WORD));
                first = (DWORD)base.wVStart + relative[0];
                second = (DWORD)base.wVStart + relative[1];
                if (first > 0xffffU || second > 0xffffU) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                pair.wV1 = (WORD)first;
                pair.wV2 = (WORD)second;
                CopyMemory(normalizedBytes + normalizedOffset, &pair,
                    sizeof(pair));
                normalizedOffset += sizeof(pair);
            }
            CopyMemory(&command, normalizedBytes, sizeof(command));
            drawCommandData = normalizedBytes;
            normalizedDrawBytes = normalizedOffset;
            consumedCommandBytes = sizeof(command) + sourceBytes;
            normalizedDrawPrimitive = TRUE;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_DRAWPRIMITIVE2) {
            DWORD recordCount = command.wPrimitiveCount;
            DWORD sourceBytes, outputBytes = 0, totalPrimitives = 0, i;
            DWORD normalizedOffset = 0;
            BYTE *normalizedBytes;
            if (!recordCount || recordCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        sizeof(NVX_XP_D3D9_DP2_DRAWPRIMITIVE2)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            if (!contextEntry->Stream0Handle ||
                contextEntry->Stream0UserMemory ||
                (data->dwFlags & D3DHALDP2_USERMEMVERTICES) ||
                contextEntry->Stream0Stride !=
                    NvxD3d9LegacyFvfStride(data->dwVertexType)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            sourceBytes = recordCount *
                sizeof(NVX_XP_D3D9_DP2_DRAWPRIMITIVE2);
            for (i = 0; i < recordCount; ++i) {
                NVX_XP_D3D9_DP2_DRAWPRIMITIVE2 draw;
                DWORD bytesForDraw;
                CopyMemory(&draw, commandBase + offset + sizeof(command) +
                    i * sizeof(draw), sizeof(draw));
                if (!draw.PrimitiveCount)
                    continue;
                if (draw.PrimitiveCount >
                        NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES -
                            totalPrimitives ||
                    (draw.PrimitiveType != D3DPT_POINTLIST &&
                     draw.PrimitiveType != D3DPT_LINELIST &&
                     draw.PrimitiveType != D3DPT_LINESTRIP &&
                     draw.PrimitiveType != D3DPT_TRIANGLELIST &&
                     draw.PrimitiveType != D3DPT_TRIANGLESTRIP &&
                     draw.PrimitiveType != D3DPT_TRIANGLEFAN) ||
                    draw.FirstVertexOffset % contextEntry->Stream0Stride) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(draw);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                totalPrimitives += draw.PrimitiveCount;
                bytesForDraw = sizeof(D3DHAL_DP2COMMAND) +
                    (draw.PrimitiveType == D3DPT_POINTLIST ?
                        sizeof(D3DHAL_DP2POINTS) :
                        sizeof(D3DHAL_DP2STARTVERTEX));
                if (bytesForDraw >
                        NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES - outputBytes) {
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                outputBytes += bytesForDraw;
            }
            if (!outputBytes) {
                offset += sizeof(command) + sourceBytes;
                continue;
            }
            normalizedDrawAllocation = EngAllocMem(FL_ZERO_MEMORY,
                outputBytes, ALLOC_TAG);
            if (!normalizedDrawAllocation) {
                data->ddrval = DDERR_OUTOFMEMORY;
                goto done;
            }
            normalizedBytes = normalizedDrawAllocation;
            for (i = 0; i < recordCount; ++i) {
                NVX_XP_D3D9_DP2_DRAWPRIMITIVE2 draw;
                D3DHAL_DP2COMMAND normalized;
                DWORD startVertex;
                BYTE primitiveCommand;
                CopyMemory(&draw, commandBase + offset + sizeof(command) +
                    i * sizeof(draw), sizeof(draw));
                if (!draw.PrimitiveCount)
                    continue;
                startVertex = draw.FirstVertexOffset /
                    contextEntry->Stream0Stride;
                if (startVertex > 0xffffU || draw.PrimitiveCount > 0xffffU) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(draw);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                switch (draw.PrimitiveType) {
                case D3DPT_POINTLIST: primitiveCommand = D3DDP2OP_POINTS; break;
                case D3DPT_LINELIST: primitiveCommand = D3DDP2OP_LINELIST; break;
                case D3DPT_LINESTRIP: primitiveCommand = D3DDP2OP_LINESTRIP; break;
                case D3DPT_TRIANGLELIST: primitiveCommand = D3DDP2OP_TRIANGLELIST; break;
                case D3DPT_TRIANGLESTRIP: primitiveCommand = D3DDP2OP_TRIANGLESTRIP; break;
                default: primitiveCommand = D3DDP2OP_TRIANGLEFAN; break;
                }
                ZeroMemory(&normalized, sizeof(normalized));
                normalized.bCommand = primitiveCommand;
                normalized.wPrimitiveCount = primitiveCommand ==
                    D3DDP2OP_POINTS ? 1U : (WORD)draw.PrimitiveCount;
                CopyMemory(normalizedBytes + normalizedOffset, &normalized,
                    sizeof(normalized));
                normalizedOffset += sizeof(normalized);
                if (primitiveCommand == D3DDP2OP_POINTS) {
                    D3DHAL_DP2POINTS points;
                    points.wCount = (WORD)draw.PrimitiveCount;
                    points.wVStart = (WORD)startVertex;
                    CopyMemory(normalizedBytes + normalizedOffset, &points,
                        sizeof(points));
                    normalizedOffset += sizeof(points);
                } else {
                    D3DHAL_DP2STARTVERTEX start;
                    start.wVStart = (WORD)startVertex;
                    CopyMemory(normalizedBytes + normalizedOffset, &start,
                        sizeof(start));
                    normalizedOffset += sizeof(start);
                }
            }
            CopyMemory(&command, normalizedBytes, sizeof(command));
            drawCommandData = normalizedBytes;
            normalizedDrawBytes = normalizedOffset;
            consumedCommandBytes = sizeof(command) + sourceBytes;
            normalizedDrawPrimitive = TRUE;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_DRAWINDEXEDPRIMITIVE2) {
            DWORD recordCount = command.wPrimitiveCount;
            DWORD sourceBytes, i, totalPrimitives = 0, outputBytes = 0;
            BYTE *normalizedBytes;
            DWORD normalizedOffset = 0;
            LPDDRAWI_DDRAWSURFACE_LCL indexSurface;
            if (!recordCount || recordCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        sizeof(NVX_XP_D3D9_DP2_DRAWINDEXEDPRIMITIVE2)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            if (!(contextEntry->IndexBufferHandle) ||
                (contextEntry->IndexBufferStride != sizeof(WORD) &&
                 contextEntry->IndexBufferStride != sizeof(DWORD)) ||
                !contextEntry->Stream0Handle ||
                contextEntry->Stream0UserMemory ||
                (data->dwFlags & D3DHALDP2_USERMEMVERTICES)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            indexSurface = NvxXpD3d9LookupSurfaceLocked(processId,
                contextEntry->DirectDraw, contextEntry->IndexBufferHandle);
            if (!indexSurface || !indexSurface->lpGbl ||
                !indexSurface->lpSurfMore || !indexSurface->lpGbl->fpVidMem ||
                !(indexSurface->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            sourceBytes = recordCount *
                sizeof(NVX_XP_D3D9_DP2_DRAWINDEXEDPRIMITIVE2);
            for (i = 0; i < recordCount; ++i) {
                NVX_XP_D3D9_DP2_DRAWINDEXEDPRIMITIVE2 draw;
                DWORD indexCount, bytesForDraw;
                CopyMemory(&draw, commandBase + offset + sizeof(command) +
                    i * sizeof(draw), sizeof(draw));
                if (!draw.PrimitiveCount)
                    continue;
                if (draw.PrimitiveCount >
                        NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES - totalPrimitives ||
                    (draw.primType != D3DPT_TRIANGLELIST &&
                     draw.primType != D3DPT_TRIANGLESTRIP &&
                     draw.primType != D3DPT_TRIANGLEFAN)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(draw);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                totalPrimitives += draw.PrimitiveCount;
                if (draw.primType == D3DPT_TRIANGLELIST) {
                    if (draw.PrimitiveCount > 0xffffffffUL / 3U) {
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto done;
                    }
                    indexCount = draw.PrimitiveCount * 3U;
                    bytesForDraw = sizeof(D3DHAL_DP2COMMAND) + sizeof(WORD) +
                        indexCount * sizeof(WORD);
                } else {
                    indexCount = draw.PrimitiveCount + 2U;
                    bytesForDraw = sizeof(D3DHAL_DP2COMMAND) + sizeof(WORD) +
                        indexCount * sizeof(WORD);
                }
                if (bytesForDraw >
                        NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES - outputBytes) {
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                outputBytes += bytesForDraw;
            }
            if (!outputBytes) {
                offset += sizeof(command) + sourceBytes;
                continue;
            }
            normalizedDrawAllocation = EngAllocMem(FL_ZERO_MEMORY,
                outputBytes, ALLOC_TAG);
            if (!normalizedDrawAllocation) {
                data->ddrval = DDERR_OUTOFMEMORY;
                goto done;
            }
            normalizedBytes = normalizedDrawAllocation;
            for (i = 0; i < recordCount; ++i) {
                NVX_XP_D3D9_DP2_DRAWINDEXEDPRIMITIVE2 draw;
                D3DHAL_DP2COMMAND normalized;
                DWORD indexCount, j, indexOffset;
                WORD zeroBase = 0;
                CopyMemory(&draw, commandBase + offset + sizeof(command) +
                    i * sizeof(draw), sizeof(draw));
                if (!draw.PrimitiveCount)
                    continue;
                indexCount = draw.primType == D3DPT_TRIANGLELIST ?
                    draw.PrimitiveCount * 3U : draw.PrimitiveCount + 2U;
                if ((draw.StartIndexOffset &
                        (contextEntry->IndexBufferStride - 1U)) ||
                    !contextEntry->Stream0Stride ||
                    draw.BaseVertexOffset %
                        (LONG)contextEntry->Stream0Stride != 0) {
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                indexOffset = draw.StartIndexOffset;
                if (indexOffset > indexSurface->lpSurfMore->dwBytesAllocated ||
                    indexCount > (indexSurface->lpSurfMore->dwBytesAllocated -
                        indexOffset) / contextEntry->IndexBufferStride) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(draw);
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                if ((ULONG_PTR)indexSurface->lpGbl->fpVidMem >
                        ~(ULONG_PTR)0 - indexOffset -
                            indexCount * contextEntry->IndexBufferStride) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(draw);
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                ZeroMemory(&normalized, sizeof(normalized));
                normalized.bCommand = draw.primType == D3DPT_TRIANGLELIST ?
                    D3DDP2OP_INDEXEDTRIANGLELIST2 :
                    draw.primType == D3DPT_TRIANGLESTRIP ?
                        D3DDP2OP_INDEXEDTRIANGLESTRIP :
                        D3DDP2OP_INDEXEDTRIANGLEFAN;
                normalized.wPrimitiveCount = (WORD)draw.PrimitiveCount;
                if (draw.PrimitiveCount > 0xffffU) {
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                CopyMemory(normalizedBytes + normalizedOffset, &normalized,
                    sizeof(normalized));
                normalizedOffset += sizeof(normalized);
                CopyMemory(normalizedBytes + normalizedOffset, &zeroBase,
                    sizeof(zeroBase));
                normalizedOffset += sizeof(zeroBase);
                for (j = 0; j < indexCount; ++j) {
                    DWORD rawIndex = 0;
                    WORD adjustedIndex;
                    LONGLONG adjusted;
                    CopyMemory(&rawIndex,
                        (const BYTE *)(ULONG_PTR)indexSurface->lpGbl->fpVidMem +
                            indexOffset + j * contextEntry->IndexBufferStride,
                        contextEntry->IndexBufferStride);
                    if (rawIndex < draw.MinIndex ||
                        (DWORD)rawIndex - draw.MinIndex >= draw.NumVertices) {
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            sizeof(command) + i * sizeof(draw);
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto done;
                    }
                    adjusted = (LONGLONG)rawIndex +
                        draw.BaseVertexOffset /
                            (LONG)contextEntry->Stream0Stride;
                    if (adjusted < 0 || adjusted > 0xffff) {
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            sizeof(command) + i * sizeof(draw);
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto done;
                    }
                    adjustedIndex = (WORD)adjusted;
                    CopyMemory(normalizedBytes + normalizedOffset,
                        &adjustedIndex, sizeof(adjustedIndex));
                    normalizedOffset += sizeof(adjustedIndex);
                }
            }
            CopyMemory(&command, normalizedBytes, sizeof(command));
            drawCommandData = normalizedBytes;
            normalizedDrawBytes = normalizedOffset;
            consumedCommandBytes = sizeof(command) + sourceBytes;
            normalizedDrawPrimitive = TRUE;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_DRAWPRIMITIVE) {
            DWORD recordCount = command.wPrimitiveCount;
            DWORD sourceBytes, i, totalPrimitives = 0;
            BYTE *normalizedBytes = normalizedDrawLocal;
            DWORD normalizedCapacity;
            if (recordCount > (data->dwCommandLength - offset -
                    sizeof(command)) /
                    sizeof(NVX_XP_D3D9_DP2_DRAWPRIMITIVE)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            sourceBytes = recordCount *
                sizeof(NVX_XP_D3D9_DP2_DRAWPRIMITIVE);
            if (!recordCount) {
                offset += sizeof(command);
                continue;
            }
            if ((!userStreamBound && !contextEntry->Stream0Handle) ||
                userStreamStride !=
                    NvxD3d9LegacyFvfStride(data->dwVertexType) ||
                (userStreamBound &&
                    !(data->dwFlags & D3DHALDP2_USERMEMVERTICES)) ||
                (!userStreamBound &&
                    (data->dwFlags & D3DHALDP2_USERMEMVERTICES))) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            if (recordCount > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES / 8U) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            normalizedCapacity = recordCount * 8U;
            if (recordCount > 1U) {
                normalizedDrawAllocation = EngAllocMem(FL_ZERO_MEMORY,
                    normalizedCapacity, ALLOC_TAG);
                if (!normalizedDrawAllocation) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    goto done;
                }
                normalizedBytes = normalizedDrawAllocation;
            }
            for (i = 0; i < recordCount; ++i) {
                NVX_XP_D3D9_DP2_DRAWPRIMITIVE draw;
                D3DHAL_DP2COMMAND normalized;
                WORD startVertex;
                BYTE primitiveCommand;
                DWORD recordOffset = offset + sizeof(command) +
                    i * sizeof(draw);
                CopyMemory(&draw, commandBase + recordOffset, sizeof(draw));
                if (draw.VertexStart > 0xffffU ||
                    draw.PrimitiveCount >
                        NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES -
                            totalPrimitives) {
                    data->dwErrorOffset = data->dwCommandOffset +
                        recordOffset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                totalPrimitives += draw.PrimitiveCount;
                switch (draw.PrimitiveType) {
                case D3DPT_POINTLIST:
                    primitiveCommand = D3DDP2OP_POINTS;
                    break;
                case D3DPT_LINELIST:
                    primitiveCommand = D3DDP2OP_LINELIST;
                    break;
                case D3DPT_LINESTRIP:
                    primitiveCommand = D3DDP2OP_LINESTRIP;
                    break;
                case D3DPT_TRIANGLELIST:
                    primitiveCommand = D3DDP2OP_TRIANGLELIST;
                    break;
                case D3DPT_TRIANGLESTRIP:
                    primitiveCommand = D3DDP2OP_TRIANGLESTRIP;
                    break;
                case D3DPT_TRIANGLEFAN:
                    primitiveCommand = D3DDP2OP_TRIANGLEFAN;
                    break;
                default:
                    data->dwErrorOffset = data->dwCommandOffset +
                        recordOffset;
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                ZeroMemory(&normalized, sizeof(normalized));
                normalized.bCommand = primitiveCommand;
                normalized.wPrimitiveCount =
                    primitiveCommand == D3DDP2OP_POINTS ?
                        1U : (WORD)draw.PrimitiveCount;
                CopyMemory(normalizedBytes + normalizedDrawBytes,
                    &normalized, sizeof(normalized));
                normalizedDrawBytes += sizeof(normalized);
                if (primitiveCommand == D3DDP2OP_POINTS) {
                    D3DHAL_DP2POINTS points;
                    points.wCount = (WORD)draw.PrimitiveCount;
                    points.wVStart = (WORD)draw.VertexStart;
                    CopyMemory(normalizedBytes + normalizedDrawBytes,
                        &points, sizeof(points));
                    normalizedDrawBytes += sizeof(points);
                } else {
                    startVertex = (WORD)draw.VertexStart;
                    CopyMemory(normalizedBytes + normalizedDrawBytes,
                        &startVertex, sizeof(startVertex));
                    normalizedDrawBytes += sizeof(startVertex);
                }
            }
            CopyMemory(&command, normalizedBytes, sizeof(command));
            drawCommandData = normalizedBytes;
            consumedCommandBytes = sizeof(D3DHAL_DP2COMMAND) + sourceBytes;
            normalizedDrawPrimitive = TRUE;
        }
        if (command.bCommand == D3DDP2OP_SETTRANSFORM) {
            DWORD bytes, i;
            if (command.wPrimitiveCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        sizeof(D3DHAL_DP2SETTRANSFORM)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            bytes = command.wPrimitiveCount *
                sizeof(D3DHAL_DP2SETTRANSFORM);
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                D3DHAL_DP2SETTRANSFORM source;
                CopyMemory(&source, commandBase + offset + sizeof(command) +
                    i * sizeof(source), sizeof(source));
                if ((DWORD)source.xfrmType != 1U &&
                    (DWORD)source.xfrmType != 2U &&
                    (DWORD)source.xfrmType != 3U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                transform.State = (DWORD)source.xfrmType == 1U ? 256U :
                    (DWORD)source.xfrmType;
                CopyMemory(transform.Matrix, &source.matrix,
                    sizeof(transform.Matrix));
                ZeroMemory(&completion, sizeof(completion));
                if (!NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_SET_TRANSFORM, contextId,
                        target->lpSurfMore->dwSurfaceHandle, width, height,
                        (DWORD)pitch, format, 0, &transform,
                        sizeof(transform), &completion, NULL, 0) ||
                    completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_GENERIC;
                    goto done;
                }
            }
            offset += sizeof(command) + bytes;
            continue;
        }
        if (command.bCommand == D3DDP2OP_MULTIPLYTRANSFORM) {
            DWORD bytes, i;
            if (command.wPrimitiveCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        sizeof(D3DHAL_DP2MULTIPLYTRANSFORM)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            bytes = command.wPrimitiveCount *
                sizeof(D3DHAL_DP2MULTIPLYTRANSFORM);
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                D3DHAL_DP2MULTIPLYTRANSFORM source;
                CopyMemory(&source, commandBase + offset + sizeof(command) +
                    i * sizeof(source), sizeof(source));
                if ((DWORD)source.xfrmType != 1U &&
                    (DWORD)source.xfrmType != 2U &&
                    (DWORD)source.xfrmType != 3U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                transform.State = (DWORD)source.xfrmType == 1U ? 256U :
                    (DWORD)source.xfrmType;
                CopyMemory(transform.Matrix, &source.matrix,
                    sizeof(transform.Matrix));
                ZeroMemory(&completion, sizeof(completion));
                if (!NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_MULTIPLY_TRANSFORM, contextId,
                        target->lpSurfMore->dwSurfaceHandle, width, height,
                        (DWORD)pitch, format, 0, &transform,
                        sizeof(transform), &completion, NULL, 0) ||
                    completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_GENERIC;
                    goto done;
                }
            }
            offset += sizeof(command) + bytes;
            continue;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_SETCLIPPLANE) {
            DWORD bytes, i;
            if (command.wPrimitiveCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        sizeof(NVX_XP_D3DHAL_DP2SETCLIPPLANE)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            bytes = command.wPrimitiveCount *
                sizeof(NVX_XP_D3DHAL_DP2SETCLIPPLANE);
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                NVX_XP_D3DHAL_DP2SETCLIPPLANE source;
                NVX_XPDM_D3D9_BROKER_CLIP_PLANE plane;
                CopyMemory(&source, commandBase + offset + sizeof(command) +
                    i * sizeof(source), sizeof(source));
                if (source.dwIndex >= 8U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                plane.Index = source.dwIndex;
                CopyMemory(plane.Plane, source.plane, sizeof(plane.Plane));
                ZeroMemory(&completion, sizeof(completion));
                if (!NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_SET_CLIP_PLANE, contextId,
                        target->lpSurfMore->dwSurfaceHandle, width, height,
                        (DWORD)pitch, format, 0, &plane, sizeof(plane),
                        &completion, NULL, 0) ||
                    completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_GENERIC;
                    goto done;
                }
            }
            offset += sizeof(command) + bytes;
            continue;
        }
        if (command.bCommand == D3DDP2OP_ZRANGE) {
            DWORD bytes, i;
            if (command.wPrimitiveCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        sizeof(D3DHAL_DP2ZRANGE)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            bytes = command.wPrimitiveCount * sizeof(D3DHAL_DP2ZRANGE);
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                D3DHAL_DP2ZRANGE source;
                NVX_XPDM_D3D9_BROKER_DEPTH_RANGE range;
                CopyMemory(&source, commandBase + offset + sizeof(command) +
                    i * sizeof(source), sizeof(source));
                range.MinZ = source.dvMinZ;
                range.MaxZ = source.dvMaxZ;
                if (range.MinZ != range.MinZ || range.MaxZ != range.MaxZ ||
                    range.MinZ < 0.0f || range.MaxZ > 1.0f ||
                    range.MinZ > range.MaxZ) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                ZeroMemory(&completion, sizeof(completion));
                if (!NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_SET_DEPTH_RANGE, contextId,
                        target->lpSurfMore->dwSurfaceHandle, width, height,
                        (DWORD)pitch, format, 0, &range, sizeof(range),
                        &completion, NULL, 0) ||
                    completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_GENERIC;
                    goto done;
                }
            }
            offset += sizeof(command) + bytes;
            continue;
        }
        if (command.bCommand == D3DDP2OP_SETMATERIAL) {
            DWORD bytes, i;
            if (command.wPrimitiveCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        sizeof(D3DHAL_DP2SETMATERIAL)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            bytes = command.wPrimitiveCount *
                sizeof(D3DHAL_DP2SETMATERIAL);
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                D3DHAL_DP2SETMATERIAL source;
                CopyMemory(&source, commandBase + offset + sizeof(command) +
                    i * sizeof(source), sizeof(source));
                CopyMemory(&material, &source, sizeof(material));
                ZeroMemory(&completion, sizeof(completion));
                if (!NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_SET_MATERIAL, contextId,
                        target->lpSurfMore->dwSurfaceHandle, width, height,
                        (DWORD)pitch, format, 0, &material, sizeof(material),
                        &completion, NULL, 0) ||
                    completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_GENERIC;
                    goto done;
                }
            }
            offset += sizeof(command) + bytes;
            continue;
        }
        if (command.bCommand == D3DDP2OP_SETLIGHT) {
            DWORD cursor = offset + sizeof(command);
            DWORD i;
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                D3DHAL_DP2SETLIGHT source;
                DWORD required = sizeof(source);
                if (cursor > data->dwCommandLength ||
                    sizeof(source) > data->dwCommandLength - cursor) {
                    data->dwErrorOffset = data->dwCommandOffset + cursor;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                CopyMemory(&source, commandBase + cursor, sizeof(source));
                cursor += sizeof(source);
                if (source.dwIndex >= 8U || source.dwDataType > 2U) {
                    data->dwErrorOffset = data->dwCommandOffset + cursor -
                        sizeof(source);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                ZeroMemory(&light, sizeof(light));
                light.Index = source.dwIndex;
                light.Operation = source.dwDataType;
                if (source.dwDataType == 2U) {
                    D3DLIGHT7 lightData;
                    if (sizeof(lightData) > data->dwCommandLength - cursor) {
                        data->dwErrorOffset = data->dwCommandOffset + cursor;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto done;
                    }
                    CopyMemory(&lightData, commandBase + cursor,
                        sizeof(lightData));
                    CopyMemory(light.Light, &lightData, sizeof(light.Light));
                    cursor += sizeof(lightData);
                    required += sizeof(lightData);
                }
                ZeroMemory(&completion, sizeof(completion));
                if (!NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_SET_LIGHT, contextId,
                        target->lpSurfMore->dwSurfaceHandle, width, height,
                        (DWORD)pitch, format, 0, &light, sizeof(light),
                        &completion, NULL, 0) ||
                    completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + cursor -
                        required;
                    data->ddrval = DDERR_GENERIC;
                    goto done;
                }
            }
            offset = cursor;
            continue;
        }
        if (command.bCommand == D3DDP2OP_CREATELIGHT) {
            DWORD bytes, i;
            if (command.wPrimitiveCount >
                    (data->dwCommandLength - offset - sizeof(command)) /
                        sizeof(D3DHAL_DP2CREATELIGHT)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            bytes = command.wPrimitiveCount *
                sizeof(D3DHAL_DP2CREATELIGHT);
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                D3DHAL_DP2CREATELIGHT source;
                CopyMemory(&source, commandBase + offset + sizeof(command) +
                    i * sizeof(source), sizeof(source));
                if (source.dwIndex >= 8U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(source);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
            }
            offset += sizeof(command) + bytes;
            continue;
        }
        if (command.bCommand != D3DDP2OP_CLEAR &&
            command.bCommand != D3DDP2OP_RENDERSTATE &&
            command.bCommand != D3DDP2OP_TEXTURESTAGESTATE &&
            command.bCommand != D3DDP2OP_SETTEXLOD &&
            command.bCommand != D3DDP2OP_TEXBLT &&
            command.bCommand != D3DDP2OP_VIEWPORTINFO &&
            command.bCommand != D3DDP2OP_ZRANGE &&
            command.bCommand != NVX_XP_D3DDP2OP_SETSCISSORRECT &&
            command.bCommand != D3DDP2OP_POINTS &&
            command.bCommand != D3DDP2OP_SETTRANSFORM &&
            command.bCommand != D3DDP2OP_MULTIPLYTRANSFORM &&
            command.bCommand != NVX_XP_D3DDP2OP_SETCLIPPLANE &&
            command.bCommand != D3DDP2OP_INDEXEDLINELIST &&
            command.bCommand != D3DDP2OP_LINELIST &&
            command.bCommand != D3DDP2OP_LINESTRIP &&
            command.bCommand != D3DDP2OP_TRIANGLELIST &&
            command.bCommand != D3DDP2OP_TRIANGLESTRIP &&
            command.bCommand != D3DDP2OP_INDEXEDTRIANGLESTRIP &&
            command.bCommand != D3DDP2OP_TRIANGLEFAN &&
            command.bCommand != D3DDP2OP_INDEXEDTRIANGLEFAN &&
            command.bCommand != D3DDP2OP_INDEXEDTRIANGLELIST &&
            command.bCommand != D3DDP2OP_INDEXEDTRIANGLELIST2) {
            data->dwErrorOffset = data->dwCommandOffset + offset;
            data->ddrval = DDERR_UNSUPPORTED;
            break;
        }
        if (command.bCommand == D3DDP2OP_RENDERSTATE) {
            const D3DHAL_DP2RENDERSTATE *states;
            DWORD stateBytes, i;
            if (command.wPrimitiveCount >
                (data->dwCommandLength - offset - sizeof(command)) /
                    sizeof(*states)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            states = (const D3DHAL_DP2RENDERSTATE *)(commandBase + offset +
                sizeof(command));
            stateBytes = command.wPrimitiveCount * sizeof(*states);
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
                BOOL submitted;
                if (states[i].RenderState == NVX_XP_D3DRS_ZENABLE &&
                    states[i].dwState != NVX_XP_D3DZB_FALSE &&
                    !contextEntry->DepthEnabled) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(*states);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                ZeroMemory(&completion, sizeof(completion));
                renderState.State = (DWORD)states[i].RenderState;
                renderState.Value = states[i].dwState;
                submitted = NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_SET_RENDER_STATE, contextId,
                        target->lpSurfMore->dwSurfaceHandle,
                        width, height, (DWORD)pitch, format, 0,
                        &renderState, sizeof(renderState), &completion,
                        NULL, 0);
                if (!submitted || completion.Status !=
                    NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(*states);
                    data->ddrval = submitted && completion.Status ==
                        NVX_XPDM_D3D9_STATUS_UNSUPPORTED ? DDERR_UNSUPPORTED :
                        DDERR_GENERIC;
                    goto done;
                }
            }
            offset += sizeof(command) + stateBytes;
            continue;
        }
        if (command.bCommand == D3DDP2OP_SETTEXLOD) {
            const D3DHAL_DP2SETTEXLOD *lods;
            DWORD i;
            if (command.wPrimitiveCount >
                (data->dwCommandLength - offset - sizeof(command)) /
                    sizeof(*lods)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            lods = (const D3DHAL_DP2SETTEXLOD *)(commandBase + offset +
                sizeof(command));
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                LPDDRAWI_DDRAWSURFACE_LCL texture =
                    NvxXpD3d9LookupSurfaceLocked(processId,
                        contextEntry->DirectDraw, lods[i].dwDDSurface);
                if (lods[i].dwLOD != 0 || !texture ||
                    !(texture->ddsCaps.dwCaps & DDSCAPS_TEXTURE) ||
                    (texture->ddsCaps.dwCaps &
                        (DDSCAPS_MIPMAP | DDSCAPS_COMPLEX))) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(*lods);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
            }
            offset += sizeof(command) +
                command.wPrimitiveCount * sizeof(*lods);
            continue;
        }
        if (command.bCommand == D3DDP2OP_TEXBLT) {
            const D3DHAL_DP2TEXBLT *blits;
            LPDDRAWI_DIRECTDRAW_LCL directDraw =
                NvxXpD3d9LookupContextDirectDrawLocked(processId, contextId,
                    device);
            DWORD blitIndex;
            if (command.wPrimitiveCount >
                (data->dwCommandLength - offset - sizeof(command)) /
                    sizeof(*blits) || !directDraw) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            blits = (const D3DHAL_DP2TEXBLT *)(commandBase + offset +
                sizeof(command));
            for (blitIndex = 0; blitIndex < command.wPrimitiveCount;
                 ++blitIndex) {
                LPDDRAWI_DDRAWSURFACE_LCL source, destination;
                DWORD sourceWidth, sourceHeight, sourceBpp, sourceFormat;
                DWORD destinationWidth, destinationHeight, destinationBpp;
                DWORD destinationFormat, pixelBytes;
                LONG sourcePitch, destinationPitch;
                NVX_XPDM_D3D9_BROKER_TEXTURE_UPLOAD upload;
                NVX_XPDM_D3D9_BROKER_ACK_RESULT uploadCompletion;
                BYTE *uploadPayload;
                BOOL uploaded;
                const D3DHAL_DP2TEXBLT *blit = &blits[blitIndex];

                source = NvxXpD3d9LookupSurfaceLocked(processId, directDraw,
                    blit->dwDDSrcSurface);
                destination = NvxXpD3d9LookupSurfaceLocked(processId, directDraw,
                    blit->dwDDDestSurface);
                if (!source || !destination ||
                    !(source->ddsCaps.dwCaps & DDSCAPS_TEXTURE) ||
                    !(destination->ddsCaps.dwCaps & DDSCAPS_TEXTURE) ||
                    !(source->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
                    ((source->ddsCaps.dwCaps | destination->ddsCaps.dwCaps) &
                        (DDSCAPS_MIPMAP | DDSCAPS_COMPLEX)) ||
                    !source->lpGbl->fpVidMem ||
                    !source->lpSurfMore || !destination->lpSurfMore ||
                    !NvxXpD3d9SurfaceInfo(source, &sourceWidth, &sourceHeight,
                        &sourceBpp, &sourcePitch, &sourceFormat) ||
                    !NvxXpD3d9SurfaceInfo(destination, &destinationWidth,
                        &destinationHeight, &destinationBpp, &destinationPitch,
                        &destinationFormat) ||
                    sourceWidth != destinationWidth ||
                    sourceHeight != destinationHeight ||
                    sourceBpp != destinationBpp ||
                    sourceFormat != destinationFormat ||
                    sourcePitch <= 0 || destinationPitch <= 0 ||
                    blit->dwFlags || blit->pDest.x || blit->pDest.y ||
                    blit->rSrc.left || blit->rSrc.top ||
                    blit->rSrc.right != (LONG)sourceWidth ||
                    blit->rSrc.bottom != (LONG)sourceHeight ||
                    sourceHeight > 0xffffffffUL / (DWORD)sourcePitch) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + blitIndex * sizeof(*blits);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                pixelBytes = (DWORD)sourcePitch * sourceHeight;
                if (pixelBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES -
                        sizeof(upload) ||
                    pixelBytes > source->lpSurfMore->dwBytesAllocated) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + blitIndex * sizeof(*blits);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                uploadPayload = (BYTE *)EngAllocMem(FL_ZERO_MEMORY,
                    sizeof(upload) + pixelBytes, ALLOC_TAG);
                if (!uploadPayload) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    goto done;
                }
                upload.TextureToken = blit->dwDDDestSurface;
                upload.Width = destinationWidth;
                upload.Height = destinationHeight;
                upload.PitchBytes = (DWORD)sourcePitch;
                upload.Format = sourceFormat;
                upload.DataBytes = pixelBytes;
                CopyMemory(uploadPayload, &upload, sizeof(upload));
                CopyMemory(uploadPayload + sizeof(upload),
                    (const BYTE *)(ULONG_PTR)source->lpGbl->fpVidMem,
                    pixelBytes);
                ZeroMemory(&uploadCompletion, sizeof(uploadCompletion));
                uploaded = NvxXpD3d9BrokerRoundTrip(device,
                    NVX_XPDM_D3D9_OP_UPLOAD_TEXTURE, contextId,
                    target->lpSurfMore->dwSurfaceHandle, width, height,
                    (DWORD)pitch, format, 0, uploadPayload,
                    sizeof(upload) + pixelBytes, &uploadCompletion, NULL, 0);
                EngFreeMem(uploadPayload);
                if (!uploaded || uploadCompletion.Status !=
                        NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + blitIndex * sizeof(*blits);
                    data->ddrval = DDERR_GENERIC;
                    goto done;
                }
            }
            offset += sizeof(command) + command.wPrimitiveCount *
                sizeof(*blits);
            continue;
        }
        if (command.bCommand == D3DDP2OP_TEXTURESTAGESTATE) {
            const D3DHAL_DP2TEXTURESTAGESTATE *states;
            DWORD stateBytes;
            if (command.wPrimitiveCount >
                (data->dwCommandLength - offset - sizeof(command)) /
                    sizeof(*states)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            states = (const D3DHAL_DP2TEXTURESTAGESTATE *)(commandBase +
                offset + sizeof(command));
            stateBytes = command.wPrimitiveCount * sizeof(*states);
            for (i = 0; i < command.wPrimitiveCount; ++i) {
                BOOL submitted;
                ZeroMemory(&completion, sizeof(completion));
                if (states[i].wStage != 0U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(*states);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto done;
                }
                if (states[i].TSState == 0U) { /* D3DTSS_TEXTUREMAP */
                    NVX_XPDM_D3D9_BROKER_TEXTURE_BINDING binding;
                    LPDDRAWI_DIRECTDRAW_LCL directDraw =
                        NvxXpD3d9LookupContextDirectDrawLocked(processId,
                            contextId, device);
                    ZeroMemory(&binding, sizeof(binding));
                    binding.Stage = states[i].wStage;
                    if (states[i].dwValue != 0U) {
                        if (!directDraw || !NvxXpD3d9LookupSurfaceLocked(processId,
                                directDraw, states[i].dwValue)) {
                            data->dwErrorOffset = data->dwCommandOffset + offset +
                                sizeof(command) + i * sizeof(*states);
                            data->ddrval = DDERR_INVALIDPARAMS;
                            goto done;
                        }
                        binding.TextureToken = states[i].dwValue;
                        submitted = NvxXpD3d9BrokerRoundTrip(device,
                            NVX_XPDM_D3D9_OP_BIND_TEXTURE, contextId,
                            target->lpSurfMore->dwSurfaceHandle, width, height,
                            (DWORD)pitch, format, 0, &binding, sizeof(binding),
                            &completion, NULL, 0);
                        if (submitted && completion.Status ==
                                NVX_XPDM_D3D9_STATUS_OK)
                            continue;
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            sizeof(command) + i * sizeof(*states);
                        data->ddrval = DDERR_GENERIC;
                        goto done;
                    }
                    submitted = NvxXpD3d9BrokerRoundTrip(device,
                        NVX_XPDM_D3D9_OP_UNBIND_TEXTURE, contextId,
                        target->lpSurfMore->dwSurfaceHandle, width, height,
                        (DWORD)pitch, format, 0, &binding, sizeof(binding),
                        &completion, NULL, 0);
                    if (!submitted || completion.Status !=
                        NVX_XPDM_D3D9_STATUS_OK) {
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            sizeof(command) + i * sizeof(*states);
                        data->ddrval = DDERR_GENERIC;
                        goto done;
                    }
                    continue;
                }
                textureState.Stage = states[i].wStage;
                textureState.State = states[i].TSState;
                textureState.Value = states[i].dwValue;
                submitted = NvxXpD3d9BrokerRoundTrip(device,
                    NVX_XPDM_D3D9_OP_SET_TEXTURE_STAGE_STATE, contextId,
                    target->lpSurfMore->dwSurfaceHandle, width, height,
                    (DWORD)pitch, format, 0, &textureState,
                    sizeof(textureState), &completion, NULL, 0);
                if (!submitted || completion.Status !=
                    NVX_XPDM_D3D9_STATUS_OK) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        sizeof(command) + i * sizeof(*states);
                    data->ddrval = submitted && completion.Status ==
                        NVX_XPDM_D3D9_STATUS_UNSUPPORTED ? DDERR_UNSUPPORTED :
                        DDERR_GENERIC;
                    goto done;
                }
            }
            offset += sizeof(command) + stateBytes;
            continue;
        }
        if (command.bCommand == D3DDP2OP_VIEWPORTINFO) {
            const D3DHAL_DP2VIEWPORTINFO *source;
            NVX_XPDM_D3D9_BROKER_VIEWPORT viewport;
            BOOL submitted;
            if (sizeof(*source) > data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            source = (const D3DHAL_DP2VIEWPORTINFO *)(commandBase + offset +
                sizeof(command));
            viewport.X = source->dwX;
            viewport.Y = source->dwY;
            viewport.Width = source->dwWidth;
            viewport.Height = source->dwHeight;
            ZeroMemory(&completion, sizeof(completion));
            submitted = NvxXpD3d9BrokerRoundTrip(device,
                NVX_XPDM_D3D9_OP_SET_VIEWPORT, contextId,
                target->lpSurfMore->dwSurfaceHandle, width, height,
                (DWORD)pitch, format, 0, &viewport, sizeof(viewport),
                &completion, NULL, 0);
            if (!submitted || completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            offset += sizeof(command) + sizeof(*source);
            continue;
        }
        if (command.bCommand == NVX_XP_D3DDP2OP_SETSCISSORRECT) {
            RECT rect;
            NVX_XPDM_D3D9_BROKER_SCISSOR_RECT brokerRect;
            if (command.wPrimitiveCount != 1U ||
                sizeof(rect) > data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            CopyMemory(&rect, commandBase + offset + sizeof(command),
                sizeof(rect));
            if (rect.left > rect.right || rect.top > rect.bottom) {
                data->dwErrorOffset = data->dwCommandOffset + offset +
                    sizeof(command);
                data->ddrval = DDERR_INVALIDPARAMS;
                break;
            }
            brokerRect.Left = rect.left;
            brokerRect.Top = rect.top;
            brokerRect.Right = rect.right;
            brokerRect.Bottom = rect.bottom;
            ZeroMemory(&completion, sizeof(completion));
            if (!NvxXpD3d9BrokerRoundTrip(device,
                    NVX_XPDM_D3D9_OP_SET_SCISSOR_RECT, contextId,
                    target->lpSurfMore->dwSurfaceHandle, width, height,
                    (DWORD)pitch, format, 0, &brokerRect, sizeof(brokerRect),
                    &completion, NULL, 0) ||
                completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_GENERIC;
                break;
            }
            offset += sizeof(command) + sizeof(rect);
            continue;
        }
        if (command.bCommand == D3DDP2OP_LINELIST ||
            command.bCommand == D3DDP2OP_LINESTRIP ||
            command.bCommand == D3DDP2OP_INDEXEDLINELIST ||
            command.bCommand == D3DDP2OP_POINTS ||
            command.bCommand == D3DDP2OP_TRIANGLELIST ||
            command.bCommand == D3DDP2OP_TRIANGLESTRIP ||
            command.bCommand == D3DDP2OP_INDEXEDTRIANGLESTRIP ||
            command.bCommand == D3DDP2OP_TRIANGLEFAN ||
            command.bCommand == D3DDP2OP_INDEXEDTRIANGLEFAN ||
            command.bCommand == D3DDP2OP_INDEXEDTRIANGLELIST ||
            command.bCommand == D3DDP2OP_INDEXEDTRIANGLELIST2) {
            LPDDRAWI_DDRAWSURFACE_LCL vertices;
            NVX_XPDM_D3D9_BROKER_DP2_HEADER *header;
            const BYTE *vertexSource;
            BYTE *brokerPayload;
            DWORD vertexBytes;
            DWORD drawPayloadBytes;
            DWORD commandBytes;
            DWORD payloadBytes;
            BOOL userVertices;
            BOOL valid = FALSE;

            if (data->dwFlags &
                    ~(D3DHALDP2_EXECUTEBUFFER |
                      D3DHALDP2_USERMEMVERTICES)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            userVertices =
                (data->dwFlags & D3DHALDP2_USERMEMVERTICES) != 0;
            if (data->dwCommandLength - offset < sizeof(command) ||
                command.wPrimitiveCount >
                    NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            switch (command.bCommand) {
            case D3DDP2OP_POINTS:
                drawPayloadBytes = command.wPrimitiveCount *
                    sizeof(D3DHAL_DP2POINTS);
                break;
            case D3DDP2OP_LINELIST:
            case D3DDP2OP_LINESTRIP:
                drawPayloadBytes = sizeof(D3DHAL_DP2LINELIST);
                break;
            case D3DDP2OP_INDEXEDLINELIST:
                drawPayloadBytes = command.wPrimitiveCount *
                    sizeof(D3DHAL_DP2INDEXEDLINELIST);
                break;
            case D3DDP2OP_TRIANGLELIST:
            case D3DDP2OP_TRIANGLESTRIP:
            case D3DDP2OP_TRIANGLEFAN:
                drawPayloadBytes = sizeof(D3DHAL_DP2TRIANGLELIST);
                break;
            case D3DDP2OP_INDEXEDTRIANGLELIST:
                drawPayloadBytes = command.wPrimitiveCount *
                    sizeof(D3DHAL_DP2INDEXEDTRIANGLELIST);
                break;
            case D3DDP2OP_INDEXEDTRIANGLELIST2:
                drawPayloadBytes = sizeof(D3DHAL_DP2STARTVERTEX) +
                    command.wPrimitiveCount *
                        sizeof(D3DHAL_DP2INDEXEDTRIANGLELIST2);
                break;
            case D3DDP2OP_INDEXEDTRIANGLESTRIP:
            case D3DDP2OP_INDEXEDTRIANGLEFAN:
                drawPayloadBytes = sizeof(D3DHAL_DP2STARTVERTEX) +
                    (command.wPrimitiveCount + 2U) * sizeof(WORD);
                break;
            default:
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_UNSUPPORTED;
                goto done;
            }
            commandBytes = sizeof(command) + drawPayloadBytes;
            if (normalizedDrawBytes)
                commandBytes = normalizedDrawBytes;
            if (drawCommandData == commandBase + offset)
                consumedCommandBytes = commandBytes;
            if (!normalizedDrawBytes && drawPayloadBytes >
                    data->dwCommandLength - offset -
                    sizeof(command)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            if (!command.wPrimitiveCount) {
                offset += consumedCommandBytes;
                continue;
            }
            {
                DWORD vertexStride = NvxD3d9LegacyFvfStride(data->dwVertexType);
                if (!vertexStride) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                if (normalizedDrawPrimitive && !userVertices &&
                    contextEntry->Stream0Handle) {
                    DWORD maxVertexExclusive;
                    streamSurface = NvxXpD3d9LookupSurfaceLocked(processId,
                        contextEntry->DirectDraw,
                        contextEntry->Stream0Handle);
                    if (!streamSurface || !streamSurface->lpGbl ||
                        !streamSurface->lpSurfMore ||
                        !streamSurface->lpGbl->fpVidMem ||
                        !(streamSurface->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
                        contextEntry->Stream0Stride != vertexStride ||
                        !NvxXpD3d9NormalizedDrawExtent(drawCommandData,
                            commandBytes, &maxVertexExclusive) ||
                        maxVertexExclusive > 0xffffffffUL / vertexStride) {
                        data->dwErrorOffset = data->dwCommandOffset + offset;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto done;
                    }
                    vertexBytes = maxVertexExclusive * vertexStride;
                    if (contextEntry->Stream0Offset >
                            streamSurface->lpSurfMore->dwBytesAllocated ||
                        vertexBytes > streamSurface->lpSurfMore->dwBytesAllocated -
                            contextEntry->Stream0Offset) {
                        data->dwErrorOffset = data->dwCommandOffset + offset;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto done;
                    }
                    {
                        ULONG_PTR address = (ULONG_PTR)
                            streamSurface->lpGbl->fpVidMem;
                        if (address > ~(ULONG_PTR)0 -
                                contextEntry->Stream0Offset) {
                            data->dwErrorOffset =
                                data->dwCommandOffset + offset;
                            data->ddrval = DDERR_INVALIDPARAMS;
                            goto done;
                        }
                        vertexSource = (const BYTE *)(address +
                            contextEntry->Stream0Offset);
                    }
                } else {
                    if (data->dwVertexLength > 0xffffffffUL / vertexStride) {
                        data->dwErrorOffset = data->dwCommandOffset + offset;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto done;
                    }
                    vertexBytes = data->dwVertexLength * vertexStride;
                }
            }
            if (!NvxD3d9LegacyFvfStride(data->dwVertexType)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            if (normalizedDrawPrimitive && !userVertices &&
                contextEntry->Stream0Handle) {
                /* vertexSource and vertexBytes were derived from the bound
                 * stream above; do not consult lpDDVertex for DX8+ draws. */
            } else if (userVertices) {
                ULONG_PTR address = (ULONG_PTR)data->lpVertices;
                if (!data->lpVertices ||
                    address > ~(ULONG_PTR)0 - data->dwVertexOffset ||
                    !NvxXpD3d9UserSpanValid(
                        address + data->dwVertexOffset, vertexBytes)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                vertexSource = (const BYTE *)(address +
                    data->dwVertexOffset);
            } else {
                ULONG_PTR address;
                vertices = data->lpDDVertex;
                if (!vertices || !vertices->lpGbl ||
                    !vertices->lpSurfMore || !vertices->lpGbl->fpVidMem ||
                    !(vertices->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
                    data->dwVertexOffset >
                        vertices->lpSurfMore->dwBytesAllocated ||
                    vertexBytes > vertices->lpSurfMore->dwBytesAllocated -
                        data->dwVertexOffset) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                address = (ULONG_PTR)vertices->lpGbl->fpVidMem;
                if (address > ~(ULONG_PTR)0 - data->dwVertexOffset ||
                    address + data->dwVertexOffset >
                        ~(ULONG_PTR)0 - vertexBytes) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto done;
                }
                vertexSource = (const BYTE *)(address + data->dwVertexOffset);
            }
            if (vertexBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES ||
                commandBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES ||
                sizeof(*header) + commandBytes >
                    NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES - vertexBytes) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            payloadBytes = sizeof(*header) + commandBytes + vertexBytes;
            brokerPayload = EngAllocMem(FL_ZERO_MEMORY, payloadBytes, ALLOC_TAG);
            if (!brokerPayload) {
                data->ddrval = DDERR_OUTOFMEMORY;
                goto done;
            }
            header = (NVX_XPDM_D3D9_BROKER_DP2_HEADER *)brokerPayload;
            /* Earlier DP2 commands were applied through their individual
             * broker operations. Submit exactly this draw so the kernel can
             * continue processing later state and texture commands in order. */
            header->CommandBytes = commandBytes;
            header->VertexBytes = vertexBytes;
            header->VertexType = data->dwVertexType;
            ZeroMemory(&completion, sizeof(completion));
            header->VertexOffset = sizeof(*header) + commandBytes;
            CopyMemory(brokerPayload + sizeof(*header), drawCommandData,
                commandBytes);
            if (normalizedDrawAllocation) {
                EngFreeMem(normalizedDrawAllocation);
                normalizedDrawAllocation = NULL;
            }
            CopyMemory(brokerPayload + header->VertexOffset,
                vertexSource, vertexBytes);
            if (NvxXpD3d9BrokerRoundTrip(device, NVX_XPDM_D3D9_OP_DP2,
                    contextId, target->lpSurfMore->dwSurfaceHandle,
                    width, height, (DWORD)pitch, format, 0, brokerPayload,
                    payloadBytes, &completion, NULL, 0) &&
                completion.Status == NVX_XPDM_D3D9_STATUS_OK &&
                NvxXpD3d9ReadbackRect(device, contextId, target,
                    width, height, bytesPerPixel, pitch,
                    target->lpSurfMore->dwSurfaceHandle, 0, NULL))
                valid = TRUE;
            EngFreeMem(brokerPayload);
            if (!valid) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = completion.Status ==
                    NVX_XPDM_D3D9_STATUS_UNSUPPORTED ? DDERR_UNSUPPORTED :
                    DDERR_GENERIC;
                goto done;
            }
            offset += consumedCommandBytes;
            continue;
        }
        rectCount = command.wPrimitiveCount;
        if (rectCount > NVX_XP_D3D9_MAX_CLEAR_RECTS) {
            data->dwErrorOffset = data->dwCommandOffset + offset;
            data->ddrval = DDERR_UNSUPPORTED;
            break;
        }
        clearBytes = (DWORD)offsetof(D3DHAL_DP2CLEAR, Rects) +
            rectCount * (DWORD)sizeof(RECT);
        if (clearBytes > data->dwCommandLength - offset - sizeof(command)) {
            data->dwErrorOffset = data->dwCommandOffset + offset;
            data->ddrval = DDERR_INVALIDPARAMS;
            break;
        }
        commandData = commandBase + offset + sizeof(command);
        ZeroMemory(&clearHeader, sizeof(clearHeader));
        CopyMemory(&clearHeader, commandData,
            offsetof(D3DHAL_DP2CLEAR, Rects));
        if (!(clearHeader.dwFlags &
                (NVX_XP_D3DCLEAR_TARGET | 0x00000002UL)) ||
            (clearHeader.dwFlags &
                ~(NVX_XP_D3DCLEAR_TARGET | 0x00000002UL))) {
            data->dwErrorOffset = data->dwCommandOffset + offset;
            data->ddrval = DDERR_UNSUPPORTED;
            break;
        }
        if ((clearHeader.dwFlags & 0x00000002UL) &&
            !contextEntry->DepthEnabled) {
            data->dwErrorOffset = data->dwCommandOffset + offset;
            data->ddrval = DDERR_UNSUPPORTED;
            break;
        }
        ZeroMemory(&payload, sizeof(payload));
        payload.Header.Flags = clearHeader.dwFlags;
        payload.Header.Color = clearHeader.dwFillColor;
        CopyMemory(&payload.Header.DepthBits, &clearHeader.dvFillDepth,
            sizeof(payload.Header.DepthBits));
        payload.Header.Stencil = clearHeader.dwFillStencil;
        payload.Header.RectCount = rectCount;
        for (i = 0; i < rectCount; ++i) {
            RECT rect;
            CopyMemory(&rect, commandData + offsetof(D3DHAL_DP2CLEAR, Rects) +
                i * sizeof(RECT), sizeof(rect));
            if (rect.left < 0 || rect.top < 0 ||
                rect.right > (LONG)width || rect.bottom > (LONG)height ||
                rect.left >= rect.right || rect.top >= rect.bottom) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto done;
            }
            payload.Rects[i].Left = rect.left;
            payload.Rects[i].Top = rect.top;
            payload.Rects[i].Right = rect.right;
            payload.Rects[i].Bottom = rect.bottom;
        }
        if (!NvxXpD3d9BrokerRoundTrip(device, NVX_XPDM_D3D9_OP_CLEAR,
                contextId, target->lpSurfMore->dwSurfaceHandle,
                width, height, (DWORD)pitch, format, 0, &payload,
                sizeof(payload.Header) + rectCount * sizeof(payload.Rects[0]),
                &completion, NULL, 0) ||
            completion.Status != NVX_XPDM_D3D9_STATUS_OK ||
            !NvxXpD3d9ReadbackRect(device, contextId, target,
                width, height, bytesPerPixel, pitch,
                target->lpSurfMore->dwSurfaceHandle,
                rectCount, (const RECT *)payload.Rects)) {
            data->ddrval = DDERR_GENERIC;
            goto done;
        }
        offset += sizeof(command) + clearBytes;
    }
    if (offset == data->dwCommandLength)
        data->ddrval = DD_OK;
done:
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DrawTraceCount, 32,
        0xD321UL, contextId, (ULONG)data->ddrval, data->dwErrorOffset);
    if (normalizedDrawAllocation)
        EngFreeMem(normalizedDrawAllocation);
    if (bindingLocked)
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return DDHAL_DRIVER_HANDLED;

invalid_context:
    data->ddrval = DDERR_INVALIDOBJECT;
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DrawTraceCount, 32,
        0xD321UL, contextId, (ULONG)data->ddrval, 0);
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI
NvxXpD3d9ValidateTextureStageState(
    LPD3DHAL_VALIDATETEXTURESTAGESTATEDATA opaque)
{
    NVX_XP_D3D9_VALIDATE_TSS_DATA *data =
        (NVX_XP_D3D9_VALIDATE_TSS_DATA *)opaque;
    NVX_XPDM_D3D9_BROKER_VALIDATE_RESULT result;
    NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
    DWORD processId, contextId, width, height, bytesPerPixel, format;
    LONG pitch;
    DHPDEV device;
    LPDDRAWI_DDRAWSURFACE_LCL target = NULL;
    ULONG i;

    if (!data)
        return NVX_XP_DDHAL_DRIVER_NOTHANDLED;
    data->PassCount = 0;
    data->Result = DDERR_INVALIDPARAMS;
    contextId = (DWORD)data->Context;
    if (!contextId || (ULONG_PTR)contextId != data->Context ||
        !g_NvxXpD3d9BindingSemaphore)
        return NVX_XP_DDHAL_DRIVER_HANDLED;
    processId = NvxDispCurrentProcessId();
    device = NvxXpD3d9LookupProcess(processId);
    if (!device) {
        data->Result = DDERR_INVALIDOBJECT;
        return NVX_XP_DDHAL_DRIVER_HANDLED;
    }

    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_CONTEXT_BINDING *entry = &g_NvxXpD3d9Contexts[i];
        if (entry->ProcessId == processId && entry->ContextId == contextId &&
            entry->Device == device) {
            target = entry->Target;
            break;
        }
    }
    if (!target || !target->lpSurfMore ||
        !NvxXpD3d9SurfaceInfo(target, &width, &height, &bytesPerPixel,
            &pitch, &format)) {
        data->Result = DDERR_INVALIDOBJECT;
        goto done;
    }
    ZeroMemory(&result, sizeof(result));
    ZeroMemory(&completion, sizeof(completion));
    if (!NvxXpD3d9BrokerRoundTrip(device,
            NVX_XPDM_D3D9_OP_VALIDATE_DEVICE, contextId,
            target->lpSurfMore->dwSurfaceHandle, width, height,
            (DWORD)pitch, format, 0, NULL, 0, &completion, &result,
            sizeof(result)) ||
        completion.Status != NVX_XPDM_D3D9_STATUS_OK ||
        completion.ResultBytes != sizeof(result)) {
        data->Result = DDERR_GENERIC;
        goto done;
    }
    data->PassCount = result.PassCount;
    data->Result = result.Result;
done:
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return NVX_XP_DDHAL_DRIVER_HANDLED;
}

static VOID
NvxXpD3d9DestroySurfaceTextures(DWORD processId,
                                LPDDRAWI_DIRECTDRAW_LCL directDraw,
                                DWORD surfaceHandle)
{
    DWORD contextIds[NVX_XP_D3D9_CONTEXT_BINDING_COUNT];
    DHPDEV devices[NVX_XP_D3D9_CONTEXT_BINDING_COUNT];
    DWORD count = 0, i;
    if (!processId || !directDraw || !surfaceHandle ||
        !g_NvxXpD3d9BindingSemaphore)
        return;
    /* The caller holds g_NvxXpD3d9BindingSemaphore through these worker
     * requests, so no DrawPrimitives2 callback can use a texture after its
     * runtime surface has been removed. */
    for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_CONTEXT_BINDING *entry = &g_NvxXpD3d9Contexts[i];
        if (entry->ProcessId == processId && entry->DirectDraw == directDraw &&
            entry->ContextId && entry->Device && count <
                NVX_XP_D3D9_CONTEXT_BINDING_COUNT) {
            contextIds[count] = entry->ContextId;
            devices[count] = entry->Device;
            ++count;
        }
    }
    for (i = 0; i < count; ++i) {
        NVX_XPDM_D3D9_BROKER_TEXTURE_TOKEN token;
        NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
        token.TextureToken = surfaceHandle;
        ZeroMemory(&completion, sizeof(completion));
        (void)NvxXpD3d9BrokerRoundTrip(devices[i],
            NVX_XPDM_D3D9_OP_DESTROY_TEXTURE, contextIds[i], 0, 0, 0, 0, 0,
            0, &token, sizeof(token), &completion, NULL, 0);
    }
}

static DWORD WINAPI
NvxXpD3d9CreateSurfaceEx(LPDDHAL_CREATESURFACEEXDATA opaque)
{
    NVX_XP_DDHAL_CREATESURFACEEXDATA *data =
        (NVX_XP_DDHAL_CREATESURFACEEXDATA *)opaque;
    DWORD processId = NvxDispCurrentProcessId();
    DWORD surfaceHandle;
    ULONG i, empty = NVX_XP_D3D9_SURFACE_BINDING_COUNT;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddRVal = DDERR_INVALIDPARAMS;
    if (data->dwFlags || !data->lpDDLcl || !data->lpDDSLcl ||
        !data->lpDDSLcl->lpGbl || !data->lpDDSLcl->lpSurfMore ||
        !processId || !g_NvxXpD3d9BindingSemaphore)
        return DDHAL_DRIVER_HANDLED;
    surfaceHandle = data->lpDDSLcl->lpSurfMore->dwSurfaceHandle;
    if (!surfaceHandle)
        return DDHAL_DRIVER_HANDLED;
    if (!data->lpDDSLcl->lpGbl->fpVidMem) {
        /* Remove the target and surface bindings atomically with SetRenderTarget. */
        EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
        for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
            NVX_XP_D3D9_CONTEXT_BINDING *context = &g_NvxXpD3d9Contexts[i];
            if (context->ProcessId == processId &&
                context->DirectDraw == data->lpDDLcl &&
                context->Target == data->lpDDSLcl)
                context->Target = NULL;
            if (context->ProcessId == processId &&
                context->DirectDraw == data->lpDDLcl &&
                context->DepthTarget == data->lpDDSLcl) {
                context->DepthTarget = NULL;
                context->DepthEnabled = FALSE;
            }
            if (context->ProcessId == processId &&
                context->DirectDraw == data->lpDDLcl &&
                context->Stream0Handle == surfaceHandle) {
                context->Stream0Handle = 0;
                context->Stream0Offset = 0;
                context->Stream0Stride = 0;
                context->Stream0UserMemory = FALSE;
            }
            if (context->ProcessId == processId &&
                context->DirectDraw == data->lpDDLcl &&
                context->IndexBufferHandle == surfaceHandle) {
                context->IndexBufferHandle = 0;
                context->IndexBufferStride = 0;
            }
        }
        for (i = 0; i < NVX_XP_D3D9_SURFACE_BINDING_COUNT; ++i) {
            NVX_XP_D3D9_SURFACE_BINDING *surface = &g_NvxXpD3d9Surfaces[i];
            if (surface->ProcessId == processId &&
                surface->DirectDraw == data->lpDDLcl &&
                surface->SurfaceHandle == surfaceHandle)
                ZeroMemory(surface, sizeof(*surface));
        }
        NvxXpD3d9DestroySurfaceTextures(processId, data->lpDDLcl,
            surfaceHandle);
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_SURFACE_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_SURFACE_BINDING *entry = &g_NvxXpD3d9Surfaces[i];
        if (entry->ProcessId == processId &&
            entry->DirectDraw == data->lpDDLcl &&
            entry->SurfaceHandle == surfaceHandle) {
            entry->Surface = data->lpDDSLcl;
            EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
            data->ddRVal = DD_OK;
            return DDHAL_DRIVER_HANDLED;
        }
        if (!entry->ProcessId && empty == NVX_XP_D3D9_SURFACE_BINDING_COUNT)
            empty = i;
    }
    if (empty < NVX_XP_D3D9_SURFACE_BINDING_COUNT) {
        NVX_XP_D3D9_SURFACE_BINDING *entry = &g_NvxXpD3d9Surfaces[empty];
        entry->ProcessId = processId;
        entry->DirectDraw = data->lpDDLcl;
        entry->SurfaceHandle = surfaceHandle;
        entry->Surface = data->lpDDSLcl;
        data->ddRVal = DD_OK;
    } else {
        data->ddRVal = DDERR_OUTOFMEMORY;
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return DDHAL_DRIVER_HANDLED;
}
#endif

BOOL
NvxXpD3d9RegisterWorker(DWORD processId, DHPDEV dhpdev)
{
    BOOL changed;
    if (!processId || !dhpdev || !g_NvxXpD3d9BrokerStateSemaphore)
        return FALSE;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    /* Serialize worker replacement with callbacks that hold the binding lock
     * across their broker round trip. Keep the established lock order:
     * binding state before broker state. */
    if (!g_NvxXpD3d9BindingSemaphore)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
#endif
    EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    /* The miniport accepted this registration first, so it has already
     * enforced its one-worker rule and reaped any dead prior worker. */
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    /* Every successful broker registration is a fresh worker session. The
     * PID and PDEV may match a dead worker after PID reuse, but its Nine
     * context table cannot survive process teardown. */
    changed = TRUE;
#else
    changed = g_NvxXpD3d9WorkerProcessId != processId ||
        g_NvxXpD3d9WorkerDevice != dhpdev;
#endif
#ifndef NVX_DDI_NT4
    if (changed && g_NvxXpD3d9BrokerEvent)
        NVX_XP_D3D9_SIGNAL_EVENT(g_NvxXpD3d9BrokerEvent);
#endif
    g_NvxXpD3d9WorkerProcessId = processId;
    g_NvxXpD3d9WorkerDevice = dhpdev;
    EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    /* Every registration starts a fresh worker session with an empty Nine
     * context table. Invalidate all DDI contexts, including contexts for a
     * prior PDEV, so later callbacks cannot route stale IDs into this worker.
     * Do this after releasing the broker-state lock: DDI callbacks hold the
     * binding lock while entering the broker. */
    if (changed) {
        ULONG i;
        for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
            NVX_XP_D3D9_CONTEXT_BINDING *context =
                &g_NvxXpD3d9Contexts[i];
            if (context->ContextId)
                ZeroMemory(context, sizeof(*context));
        }
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
#endif
    return TRUE;
}

BOOL
NvxXpD3d9SignalWorker(DWORD processId, DHPDEV dhpdev)
{
    BOOL ok;
    if (!processId || !dhpdev || !g_NvxXpD3d9BrokerStateSemaphore ||
        !g_NvxXpD3d9BrokerEvent)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    ok = g_NvxXpD3d9WorkerProcessId == processId &&
        g_NvxXpD3d9WorkerDevice == dhpdev;
    if (ok) {
#ifndef NVX_DDI_NT4
        NVX_XP_D3D9_SIGNAL_EVENT(g_NvxXpD3d9BrokerEvent);
#endif
    }
    EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    return ok;
}

VOID
NvxXpD3d9UnregisterWorker(DWORD processId, DHPDEV dhpdev)
{
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    BOOL removed = FALSE;
#endif
    if (!processId || !dhpdev || !g_NvxXpD3d9BrokerStateSemaphore)
        return;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    if (!g_NvxXpD3d9BindingSemaphore)
        return;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
#endif
    EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    if (g_NvxXpD3d9WorkerProcessId == processId &&
        g_NvxXpD3d9WorkerDevice == dhpdev) {
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
        removed = TRUE;
#endif
        g_NvxXpD3d9WorkerProcessId = 0;
        g_NvxXpD3d9WorkerDevice = NULL;
#ifndef NVX_DDI_NT4
        if (g_NvxXpD3d9BrokerEvent)
            NVX_XP_D3D9_SIGNAL_EVENT(g_NvxXpD3d9BrokerEvent);
#endif
    }
    EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    if (removed) {
        ULONG i;
        for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
            NVX_XP_D3D9_CONTEXT_BINDING *context =
                &g_NvxXpD3d9Contexts[i];
            if (context->ContextId && context->Device == dhpdev)
                ZeroMemory(context, sizeof(*context));
        }
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
#endif
}

BOOL
NvxXpD3d9BeginBrokerWait(VOID)
{
#ifdef NVX_DDI_NT4
    return FALSE;
#else
    if (!g_NvxXpD3d9BrokerWaitSemaphore || !g_NvxXpD3d9BrokerEvent)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BrokerWaitSemaphore);
    NVX_XP_D3D9_CLEAR_EVENT(g_NvxXpD3d9BrokerEvent);
    return TRUE;
#endif
}

BOOL
NvxXpD3d9WaitBrokerEvent(ULONG timeoutMs)
{
#ifdef NVX_DDI_NT4
    (void)timeoutMs;
    return FALSE;
#else
    LARGE_INTEGER timeout;
    if (!g_NvxXpD3d9BrokerEvent)
        return FALSE;
    timeout.QuadPart = -((LONGLONG)timeoutMs * 10000LL);
#if NVX_XP_D3D9_WIN32K_EVENT_API
    return EngWaitForSingleObject(g_NvxXpD3d9BrokerEvent, &timeout);
#else
    {
        LONG status = KeWaitForSingleObject(g_NvxXpD3d9BrokerEvent,
            0, 0, FALSE, &timeout);
        return status == 0 || status == 0x00000102L;
    }
#endif
#endif
}

VOID
NvxXpD3d9EndBrokerWait(VOID)
{
    if (g_NvxXpD3d9BrokerWaitSemaphore)
        EngReleaseSemaphore(g_NvxXpD3d9BrokerWaitSemaphore);
}

static BOOL
NvxXpD3d9WorkerReady(DHPDEV dhpdev)
{
    BOOL ready;
    if (!dhpdev || !g_NvxXpD3d9BrokerStateSemaphore)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    ready = g_NvxXpD3d9WorkerProcessId != 0 &&
        g_NvxXpD3d9WorkerDevice == dhpdev;
    EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    return ready;
}

#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
static DWORD WINAPI
NvxXpD3d9ContextCreate(LPD3DHAL_CONTEXTCREATEDATA data)
{
    LPDDRAWI_DDRAWSURFACE_LCL surface;
    LPDDRAWI_DDRAWSURFACE_LCL depthSurface;
    NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT request;
    NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
    LPDDRAWI_DIRECTDRAW_LCL directDraw;
    DWORD processId;
    DWORD contextId, format, width, height, bytesPerPixel;
    ULONG i;
    LONG pitch;
    ULONG_PTR runtimeVersion;
    DHPDEV dhpdev;
    NVX_XP_D3D9_CONTEXT_BINDING *contextEntry = NULL;
    NVX_XP_D3D9_SURFACE_BINDING *surfaceEntry = NULL;
    BOOL depthRegistered = FALSE;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    runtimeVersion = data->dwhContext;
    data->dwhContext = 0;
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9ContextTraceCount, 16,
        0xD310UL, (ULONG)runtimeVersion, data->dwPID,
        NvxDispCurrentProcessId());
    if (runtimeVersion != 5U)
        return DDHAL_DRIVER_HANDLED;
    processId = NvxDispCurrentProcessId();
    if (!processId || data->dwPID != processId)
        return DDHAL_DRIVER_HANDLED;
    surface = data->lpDDSLcl;
    depthSurface = data->lpDDSZLcl;
    directDraw = data->lpDDLcl;
    if (!surface || !directDraw)
        return DDHAL_DRIVER_HANDLED;
    dhpdev = NvxXpD3d9LookupProcess(processId);
    if (!dhpdev)
        return DDHAL_DRIVER_HANDLED;
    /* Do not publish a context that cannot be serviced. The broker checks
     * readiness again during the round trip to cover worker-exit races. */
    if (!NvxXpD3d9WorkerReady(dhpdev)) {
        data->ddrval = DDERR_NOTINITIALIZED;
        return DDHAL_DRIVER_HANDLED;
    }
    contextId = (DWORD)InterlockedIncrement(&g_NvxXpD3d9NextContextId);
    if (!contextId)
        contextId = (DWORD)InterlockedIncrement(&g_NvxXpD3d9NextContextId);
    if (!g_NvxXpD3d9BindingSemaphore)
        return DDHAL_DRIVER_HANDLED;

    /* Keep the initial surface registered until its worker context exists. */
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_SURFACE_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_SURFACE_BINDING *entry = &g_NvxXpD3d9Surfaces[i];
        if (entry->ProcessId == processId && entry->DirectDraw == directDraw &&
            entry->Surface == surface) {
            surfaceEntry = entry;
            break;
        }
    }
    if (!surfaceEntry || !surfaceEntry->SurfaceHandle || !surface->lpGbl ||
        !surface->lpSurfMore ||
        surfaceEntry->SurfaceHandle != surface->lpSurfMore->dwSurfaceHandle ||
        !(surface->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
        !NvxXpD3d9SurfaceInfo(surface, &width, &height, &bytesPerPixel,
            &pitch, &format)) {
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        data->ddrval = DDERR_UNSUPPORTED;
        return DDHAL_DRIVER_HANDLED;
    }
    if (depthSurface && (!depthSurface->lpGbl ||
            !depthSurface->lpGbl->fpVidMem ||
            !(depthSurface->lpGbl->ddpfSurface.dwFlags & DDPF_ZBUFFER) ||
            depthSurface->lpGbl->ddpfSurface.dwZBufferBitDepth != 16 ||
            depthSurface->lpGbl->wWidth != width ||
            depthSurface->lpGbl->wHeight != height)) {
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        data->ddrval = DDERR_UNSUPPORTED;
        return DDHAL_DRIVER_HANDLED;
    }
    if (depthSurface) {
        for (i = 0; i < NVX_XP_D3D9_SURFACE_BINDING_COUNT; ++i) {
            NVX_XP_D3D9_SURFACE_BINDING *entry =
                &g_NvxXpD3d9Surfaces[i];
            if (entry->ProcessId == processId &&
                entry->DirectDraw == directDraw &&
                entry->Surface == depthSurface && depthSurface->lpSurfMore &&
                entry->SurfaceHandle ==
                    depthSurface->lpSurfMore->dwSurfaceHandle) {
                depthRegistered = TRUE;
                break;
            }
        }
        if (!depthRegistered) {
            EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
            data->ddrval = DDERR_INVALIDOBJECT;
            return DDHAL_DRIVER_HANDLED;
        }
    }
    for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_CONTEXT_BINDING *entry = &g_NvxXpD3d9Contexts[i];
        if (entry->ContextId == contextId) {
            EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
            data->ddrval = DDERR_INVALIDOBJECT;
            return DDHAL_DRIVER_HANDLED;
        }
        if (!entry->ContextId && !contextEntry)
            contextEntry = entry;
    }
    if (!contextEntry) {
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        data->ddrval = DDERR_OUTOFMEMORY;
        return DDHAL_DRIVER_HANDLED;
    }
    contextEntry->ProcessId = processId;
    contextEntry->ContextId = contextId;
    contextEntry->Device = dhpdev;
    contextEntry->DirectDraw = directDraw;
    contextEntry->Target = surface;
    contextEntry->DepthTarget = depthSurface;
    contextEntry->DepthEnabled = depthSurface != NULL;
    ZeroMemory(&request, sizeof(request));
    request.Width = width;
    request.Height = height;
    request.Format = format;
    request.TargetToken = surface->lpSurfMore->dwSurfaceHandle;
    request.EnableDepth = depthSurface != NULL;
    if (!NvxXpD3d9BrokerRoundTrip(dhpdev,
            NVX_XPDM_D3D9_OP_CREATE_CONTEXT, contextId,
            request.TargetToken, request.Width, request.Height,
            (DWORD)pitch, request.Format, 0,
            &request, sizeof(request), &completion, NULL, 0) ||
        completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
        ZeroMemory(contextEntry, sizeof(*contextEntry));
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        data->ddrval = DDERR_GENERIC;
        return DDHAL_DRIVER_HANDLED;
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    data->dwhContext = (ULONG_PTR)contextId;
    data->ddrval = DD_OK;
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9ContextTraceCount, 32,
        0xD311UL, contextId, width, height);
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI
NvxXpD3d9SetRenderTarget(LPD3DHAL_SETRENDERTARGETDATA data)
{
    NVX_XPDM_D3D9_BROKER_SET_TARGET request;
    NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
    LPDDRAWI_DDRAWSURFACE_LCL target;
    DWORD processId, contextId, width, height, bytesPerPixel, format;
    ULONG i;
    LONG pitch;
    DHPDEV dhpdev;
    NVX_XP_D3D9_CONTEXT_BINDING *contextEntry = NULL;
    NVX_XP_D3D9_SURFACE_BINDING *surfaceEntry = NULL;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    contextId = (DWORD)data->dwhContext;
    if (!contextId || (ULONG_PTR)contextId != data->dwhContext)
        return DDHAL_DRIVER_HANDLED;
    target = data->lpDDSLcl;
    if (!target)
        return DDHAL_DRIVER_HANDLED;
    processId = NvxDispCurrentProcessId();
    dhpdev = NvxXpD3d9LookupProcess(processId);
    if (!dhpdev || !NvxXpD3d9WorkerReady(dhpdev) ||
        !g_NvxXpD3d9BindingSemaphore)
        return DDHAL_DRIVER_HANDLED;
    /* Keep context and surface bindings stable until the worker has switched
     * targets. CreateSurfaceEx removal and ContextDestroy use this same lock. */
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_CONTEXT_BINDING *entry = &g_NvxXpD3d9Contexts[i];
        if (entry->ProcessId == processId && entry->ContextId == contextId &&
            entry->Device == dhpdev && entry->DirectDraw) {
            contextEntry = entry;
            break;
        }
    }
    if (!contextEntry)
        goto invalid_target;
    if (data->lpDDSZLcl != contextEntry->DepthTarget) {
        data->ddrval = DDERR_UNSUPPORTED;
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        return DDHAL_DRIVER_HANDLED;
    }
    for (i = 0; i < NVX_XP_D3D9_SURFACE_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_SURFACE_BINDING *entry = &g_NvxXpD3d9Surfaces[i];
        if (entry->ProcessId == processId &&
            entry->DirectDraw == contextEntry->DirectDraw &&
            entry->Surface == target) {
            surfaceEntry = entry;
            break;
        }
    }
    if (!surfaceEntry || !surfaceEntry->SurfaceHandle || !target->lpGbl ||
        !target->lpSurfMore ||
        surfaceEntry->SurfaceHandle != target->lpSurfMore->dwSurfaceHandle ||
        !(target->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
        !NvxXpD3d9SurfaceInfo(target, &width, &height, &bytesPerPixel,
            &pitch, &format)) {
        data->ddrval = DDERR_UNSUPPORTED;
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        return DDHAL_DRIVER_HANDLED;
    }
    ZeroMemory(&request, sizeof(request));
    request.TargetToken = surfaceEntry->SurfaceHandle;
    request.Width = width;
    request.Height = height;
    request.PitchBytes = (DWORD)pitch;
    request.Format = format;
    if (!NvxXpD3d9BrokerRoundTrip(dhpdev, NVX_XPDM_D3D9_OP_SET_TARGET,
            contextId, request.TargetToken, request.Width, request.Height,
            request.PitchBytes, request.Format, 0, &request, sizeof(request),
            &completion, NULL, 0) ||
        completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
        data->ddrval = DDERR_GENERIC;
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        return DDHAL_DRIVER_HANDLED;
    }
    contextEntry->Target = target;
    data->ddrval = DD_OK;
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return DDHAL_DRIVER_HANDLED;

invalid_target:
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI
NvxXpD3d9ContextDestroy(LPD3DHAL_CONTEXTDESTROYDATA data)
{
    NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
    DWORD contextId;
    ULONG i;
    DHPDEV dhpdev;
    DWORD processId;
    NVX_XP_D3D9_CONTEXT_BINDING *contextEntry = NULL;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    contextId = (DWORD)data->dwhContext;
    if (!contextId || (ULONG_PTR)contextId != data->dwhContext)
        return DDHAL_DRIVER_HANDLED;
    processId = NvxDispCurrentProcessId();
    dhpdev = NvxXpD3d9LookupProcess(processId);
    if (!dhpdev || !g_NvxXpD3d9BindingSemaphore)
        return DDHAL_DRIVER_HANDLED;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_CONTEXT_BINDING *entry = &g_NvxXpD3d9Contexts[i];
        if (entry->ProcessId == processId && entry->ContextId == contextId &&
            entry->Device == dhpdev) {
            contextEntry = entry;
            break;
        }
    }
    if (!contextEntry) {
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        return DDHAL_DRIVER_HANDLED;
    }
    if (!NvxXpD3d9BrokerRoundTrip(dhpdev,
            NVX_XPDM_D3D9_OP_DESTROY_CONTEXT, contextId,
            0, 0, 0, 0, 0, 0, NULL, 0, &completion, NULL, 0) ||
        completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
        EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
        data->ddrval = DDERR_INVALIDOBJECT;
        return DDHAL_DRIVER_HANDLED;
    }
    ZeroMemory(contextEntry, sizeof(*contextEntry));
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    data->ddrval = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

#endif

/* Synchronous kernel D3DHAL-to-user Mesa transaction. This is the transport
 * primitive callback implementations use; worker availability and every
 * result field are checked before returning to the runtime. */
BOOL
NvxXpD3d9BrokerRoundTrip(
    DHPDEV dhpdev,
    DWORD operation,
    DWORD contextId,
    DWORD targetToken,
    DWORD width,
    DWORD height,
    DWORD pitchBytes,
    DWORD format,
    DWORD flags,
    const VOID *payload,
    DWORD payloadBytes,
    NVX_XPDM_D3D9_BROKER_ACK_RESULT *completion,
    VOID *resultPayload,
    DWORD resultCapacity)
{
    PPDEV ppdev = (PPDEV)dhpdev;
    NVX_XPDM_D3D9_BROKER_SUBMIT *request;
    NVX_XPDM_D3D9_BROKER_SUBMIT_RESULT submitted;
    NVX_XPDM_D3D9_BROKER_ACK ack;
    NVX_XPDM_D3D9_BROKER_ACK_RESULT result;
    ULONG inputBytes, returned, attempt;
    PVOID input = NULL;
    PVOID ackBuffer = NULL;
    BOOL complete = FALSE;

    if (!ppdev || !ppdev->hDriver || !completion ||
        payloadBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES ||
        (payloadBytes && !payload) ||
        resultCapacity > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES ||
        (resultCapacity && !resultPayload) ||
        !NvxXpD3d9WorkerReady(dhpdev) ||
        !NvxXpD3d9BeginBrokerWait())
        return FALSE;

    ZeroMemory(completion, sizeof(*completion));
    inputBytes = sizeof(*request) + payloadBytes;
    input = EngAllocMem(FL_ZERO_MEMORY, inputBytes, ALLOC_TAG);
    ackBuffer = EngAllocMem(FL_ZERO_MEMORY,
        sizeof(NVX_XPDM_D3D9_BROKER_ACK_RESULT) +
        NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES, ALLOC_TAG);
    if (!input || !ackBuffer)
        goto done;
    request = (NVX_XPDM_D3D9_BROKER_SUBMIT *)input;
    request->Size = sizeof(*request);
    request->Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    request->Operation = operation;
    request->ContextId = contextId;
    request->TargetToken = targetToken;
    request->Width = width;
    request->Height = height;
    request->PitchBytes = pitchBytes;
    request->Format = format;
    request->Flags = flags;
    request->PayloadBytes = payloadBytes;
    if (payloadBytes)
        CopyMemory((BYTE *)(request + 1), payload, payloadBytes);

    ZeroMemory(&submitted, sizeof(submitted));
    returned = 0;
    if (EngDeviceIoControl(ppdev->hDriver,
            IOCTL_NVX_XPDM_D3D9_BROKER_SUBMIT,
            input, inputBytes, &submitted, sizeof(submitted), &returned) ||
        returned != sizeof(submitted) ||
        submitted.Size != sizeof(submitted) ||
        submitted.Version != NVX_XPDM_D3D9_BROKER_IOCTL_VERSION ||
        !submitted.Sequence || submitted.Reserved)
        goto done;

    ZeroMemory(&ack, sizeof(ack));
    ack.Size = sizeof(ack);
    ack.Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    ack.Sequence = submitted.Sequence;
    for (attempt = 0; attempt < 300U; ++attempt) {
        returned = 0;
        ZeroMemory(ackBuffer, sizeof(result) +
            NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES);
        if (EngDeviceIoControl(ppdev->hDriver,
                IOCTL_NVX_XPDM_D3D9_BROKER_ACK,
                &ack, sizeof(ack), ackBuffer,
                sizeof(result) + NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES,
                &returned)) {
            returned = 0;
        }
        CopyMemory(&result, ackBuffer, sizeof(result));
        if (returned == sizeof(result) + result.ResultBytes &&
            result.Size == sizeof(result) &&
            result.Version == NVX_XPDM_D3D9_BROKER_IOCTL_VERSION &&
            result.Sequence == submitted.Sequence &&
            result.Status > NVX_XPDM_D3D9_STATUS_PENDING &&
            result.Status <= NVX_XPDM_D3D9_STATUS_CANCELLED &&
            result.ResultBytes <= NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES) {
            *completion = result;
            if (result.ResultBytes <= resultCapacity) {
                if (result.ResultBytes)
                    CopyMemory(resultPayload,
                        (BYTE *)ackBuffer + sizeof(result),
                        result.ResultBytes);
                complete = TRUE;
            }
            break;
        }

        if (!NvxXpD3d9WorkerReady(dhpdev))
            break;

        /* A worker-registration wake may be stale. Clear it, then recheck
         * completion before sleeping so the final signal cannot be lost. */
#ifndef NVX_DDI_NT4
        NVX_XP_D3D9_CLEAR_EVENT(g_NvxXpD3d9BrokerEvent);
#endif
        returned = 0;
        ZeroMemory(ackBuffer, sizeof(result) +
            NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES);
        if (EngDeviceIoControl(ppdev->hDriver,
                IOCTL_NVX_XPDM_D3D9_BROKER_ACK,
                &ack, sizeof(ack), ackBuffer,
                sizeof(result) + NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES,
                &returned)) {
            returned = 0;
        }
        CopyMemory(&result, ackBuffer, sizeof(result));
        if (returned == sizeof(result) + result.ResultBytes &&
            result.Size == sizeof(result) &&
            result.Version == NVX_XPDM_D3D9_BROKER_IOCTL_VERSION &&
            result.Sequence == submitted.Sequence &&
            result.Status > NVX_XPDM_D3D9_STATUS_PENDING &&
            result.Status <= NVX_XPDM_D3D9_STATUS_CANCELLED &&
            result.ResultBytes <= NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES) {
            *completion = result;
            if (result.ResultBytes <= resultCapacity) {
                if (result.ResultBytes)
                    CopyMemory(resultPayload,
                        (BYTE *)ackBuffer + sizeof(result),
                        result.ResultBytes);
                complete = TRUE;
            }
            break;
        }
        (void)NvxXpD3d9WaitBrokerEvent(100U);
    }

done:
    if (input)
        EngFreeMem(input);
    if (ackBuffer)
        EngFreeMem(ackBuffer);
    NvxXpD3d9EndBrokerWait();
    return complete;
}

BOOL
NvxXpD3d9BindProcess(DWORD processId, DHPDEV dhpdev)
{
    ULONG i, empty = NVX_XP_D3D9_BINDING_COUNT;
    if (!processId || !dhpdev || !g_NvxXpD3d9BindingSemaphore)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_BINDING_COUNT; ++i) {
        if (g_NvxXpD3d9Bindings[i].ProcessId == processId) {
            BOOL matches = g_NvxXpD3d9Bindings[i].Device == dhpdev;
            EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
            return matches;
        }
        if (!g_NvxXpD3d9Bindings[i].ProcessId &&
            empty == NVX_XP_D3D9_BINDING_COUNT)
            empty = i;
    }
    if (empty < NVX_XP_D3D9_BINDING_COUNT) {
        g_NvxXpD3d9Bindings[empty].Device = dhpdev;
        g_NvxXpD3d9Bindings[empty].ProcessId = processId;
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return empty < NVX_XP_D3D9_BINDING_COUNT;
}

DHPDEV
NvxXpD3d9LookupProcess(DWORD processId)
{
    ULONG i;
    DHPDEV result = NULL;
    if (!processId || !g_NvxXpD3d9BindingSemaphore)
        return NULL;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_BINDING_COUNT; ++i) {
        if (g_NvxXpD3d9Bindings[i].ProcessId == processId) {
            result = g_NvxXpD3d9Bindings[i].Device;
            break;
        }
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return result;
}

VOID
NvxXpD3d9UnbindPdev(DHPDEV dhpdev)
{
    ULONG i;
    if (!dhpdev || !g_NvxXpD3d9BindingSemaphore)
        return;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    for (i = 0; i < NVX_XP_D3D9_CONTEXT_BINDING_COUNT; ++i) {
        NVX_XP_D3D9_CONTEXT_BINDING *context = &g_NvxXpD3d9Contexts[i];
        NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
        if (!context->ContextId || context->Device != dhpdev)
            continue;
        /* ContextDestroyAll is not legal in the Windows 2000+ callback
         * table. Release each worker context while the PDEV binding and
         * worker session are still available, then drop the kernel record. */
        ZeroMemory(&completion, sizeof(completion));
        (void)NvxXpD3d9BrokerRoundTrip(dhpdev,
            NVX_XPDM_D3D9_OP_DESTROY_CONTEXT, context->ContextId,
            0, 0, 0, 0, 0, 0, NULL, 0, &completion, NULL, 0);
        ZeroMemory(context, sizeof(*context));
    }
    for (i = 0; i < NVX_XP_D3D9_SURFACE_BINDING_COUNT; ++i) {
        ULONG j;
        NVX_XP_D3D9_SURFACE_BINDING *surface = &g_NvxXpD3d9Surfaces[i];
        if (!surface->ProcessId)
            continue;
        for (j = 0; j < NVX_XP_D3D9_BINDING_COUNT; ++j) {
            if (g_NvxXpD3d9Bindings[j].ProcessId == surface->ProcessId &&
                g_NvxXpD3d9Bindings[j].Device == dhpdev) {
                ZeroMemory(surface, sizeof(*surface));
                break;
            }
        }
    }
#endif
    for (i = 0; i < NVX_XP_D3D9_BINDING_COUNT; ++i) {
        if (g_NvxXpD3d9Bindings[i].Device == dhpdev)
            ZeroMemory(&g_NvxXpD3d9Bindings[i],
                       sizeof(g_NvxXpD3d9Bindings[i]));
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    if (g_NvxXpD3d9BrokerStateSemaphore) {
        EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
        if (g_NvxXpD3d9WorkerDevice == dhpdev) {
            g_NvxXpD3d9WorkerProcessId = 0;
            g_NvxXpD3d9WorkerDevice = NULL;
#ifndef NVX_DDI_NT4
            if (g_NvxXpD3d9BrokerEvent)
                NVX_XP_D3D9_SIGNAL_EVENT(g_NvxXpD3d9BrokerEvent);
#endif
        }
        EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    }
}

#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
static DWORD WINAPI
NvxXpGetDriverInfo2(NVX_XP_DD_GETDRIVERINFODATA *data)
{
    NVX_XP_DD_GETDRIVERINFO2DATA *request;

    if (!data)
        return NVX_XP_DDHAL_DRIVER_NOTHANDLED;
    if (!data->lpvData) {
        data->dwActualSize = 0;
        data->ddRVal = DDERR_INVALIDPARAMS;
        return NVX_XP_DDHAL_DRIVER_HANDLED;
    }

    request = (NVX_XP_DD_GETDRIVERINFO2DATA *)data->lpvData;
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DiscoveryTraceCount, 32,
        0xD302UL, request->dwMagic, request->dwType,
        request->dwExpectedSize);
    if (request->dwMagic != NVX_XP_D3DGDI2_MAGIC) {
        /* GUID_GetDriverInfo2 aliases GUID_DDStereoMode. */
        data->dwActualSize = 0;
        data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
        return NVX_XP_DDHAL_DRIVER_HANDLED;
    }

    data->dwActualSize = 0;
    data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
    switch (request->dwType) {
    case NVX_XP_D3DGDI2_TYPE_GETD3DCAPS8:
        {
            NVX_XP_D3DCAPS8 caps;
            if (request->dwExpectedSize < sizeof(caps)) {
                data->dwActualSize = sizeof(caps);
                data->ddRVal = DDERR_MOREDATA;
                break;
            }
            ZeroMemory(&caps, sizeof(caps));
            caps.DeviceType = 1; /* D3DDEVTYPE_HAL */
            caps.Caps2 = 0x00080000UL; /* CANRENDERWINDOWED */
            caps.PresentationIntervals = 0x80000000UL | 0x00000001UL;
            /* These caps match the implemented TL vertex, DP2, system-memory
             * texture, and hardware-rasterization paths. */
            caps.DevCaps = NVX_XP_D3DDEVCAPS_FLOATTLVERTEX |
                NVX_XP_D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                NVX_XP_D3DDEVCAPS_DRAWPRIMITIVES2 |
                NVX_XP_D3DDEVCAPS_HWRASTERIZATION |
                D3DDEVCAPS_HWTRANSFORMANDLIGHT;
            caps.PrimitiveMiscCaps = D3DPMISCCAPS_CULLNONE |
                D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW |
                D3DPMISCCAPS_COLORWRITEENABLE;
            caps.LineCaps = 0x0000001fUL;
            /* D3DCAPS8 raster bits: DITHER | ZTEST | FOGVERTEX |
             * FOGTABLE | FOGRANGE. DX9-only bits are returned below. */
            caps.RasterCaps = NVX_D3D9_CAPS8_RASTER_FIXED;
            caps.ZCmpCaps = 0x000000ffUL;
            caps.AlphaCmpCaps = 0x000000ffUL;
            /* D3DBLEND_ZERO, ONE, SRCCOLOR, INVSRCCOLOR, SRCALPHA,
             * and INVSRCALPHA are accepted by the render-state path. */
            caps.SrcBlendCaps = 0x0000003fUL;
            caps.DestBlendCaps = 0x0000003fUL;
            caps.ShadeCaps = 0x00000008UL | 0x00004000UL;
            /* COLORGOURAUDRGB | ALPHAGOURAUDBLEND */
            caps.TextureCaps = 0x00000001UL | 0x00000002UL |
                0x00000004UL; /* perspective, POW2, alpha */
            caps.TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT |
                D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
                D3DPTFILTERCAPS_MAGFLINEAR;
            caps.TextureAddressCaps = D3DPTADDRESSCAPS_WRAP |
                D3DPTADDRESSCAPS_CLAMP;
            /* TEXBLT uploads must fit one 64 KiB broker slot, including
             * metadata. 64x64 RGB32 is the largest power-of-two square. */
            caps.MaxTextureWidth = 64;
            caps.MaxTextureHeight = 64;
            caps.MaxTextureRepeat = 8192;
            caps.MaxTextureAspectRatio = 64;
            caps.FVFCaps = 1;
            caps.TextureOpCaps = NVX_D3D9_TEXOP_FIXED;
            caps.MaxTextureBlendStages = 1;
            caps.MaxSimultaneousTextures = 1;
            caps.VertexProcessingCaps = D3DVTXPCAPS_MATERIALSOURCE7 |
                D3DVTXPCAPS_DIRECTIONALLIGHTS |
                D3DVTXPCAPS_POSITIONALLIGHTS;
            caps.MaxActiveLights = 8;
            caps.MaxUserClipPlanes = 8;
            caps.MaxPointSize = 1.0f;
            caps.MaxPrimitiveCount = NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES;
            caps.MaxVertexIndex = 0xffffUL;
            caps.MaxStreams = 1;
            caps.MaxStreamStride = NVX_D3D9_LEGACY_MAX_VERTEX_STRIDE;
            CopyMemory(request, &caps, sizeof(caps));
            data->dwActualSize = sizeof(caps);
            data->ddRVal = DD_OK;
        }
        break;

    case NVX_XP_D3DGDI2_TYPE_DXVERSION:
        if (request->dwExpectedSize < sizeof(NVX_XP_DD_DXVERSION)) {
            data->dwActualSize = sizeof(NVX_XP_DD_DXVERSION);
            data->ddRVal = DDERR_MOREDATA;
            break;
        }
        /* DD_DXVERSION uses DD_RUNTIME_VERSION encoding (0x900 for DX9).
         * GETDDIVERSION below uses the separate integer value 9. */
        if (((NVX_XP_DD_DXVERSION *)request)->dwDXVersion <
                NVX_XP_DX9_RUNTIME_VERSION)
            break;
        /* Notification only; the runtime owns both input fields. */
        data->dwActualSize = sizeof(NVX_XP_DD_DXVERSION);
        data->ddRVal = DD_OK;
        break;

    case NVX_XP_D3DGDI2_TYPE_GETDDIVERSION:
        if (request->dwExpectedSize < sizeof(NVX_XP_DD_GETDDIVERSIONDATA)) {
            data->dwActualSize = sizeof(NVX_XP_DD_GETDDIVERSIONDATA);
            data->ddRVal = DDERR_MOREDATA;
            break;
        }
        ((NVX_XP_DD_GETDDIVERSIONDATA *)request)->dwDDIVersion =
            ((NVX_XP_DD_GETDDIVERSIONDATA *)request)->dwDXVersion >= 9UL ?
                NVX_XP_DX9_DDI_VERSION : 0UL;
        data->dwActualSize = sizeof(NVX_XP_DD_GETDDIVERSIONDATA);
        data->ddRVal = DD_OK;
        break;

    case NVX_XP_D3DGDI2_TYPE_GETEXTENDEDMODECOUNT:
        if (request->dwExpectedSize <
                sizeof(NVX_XP_DD_GETEXTENDEDMODECOUNTDATA)) {
            data->dwActualSize =
                sizeof(NVX_XP_DD_GETEXTENDEDMODECOUNTDATA);
            data->ddRVal = DDERR_MOREDATA;
            break;
        }
        ((NVX_XP_DD_GETEXTENDEDMODECOUNTDATA *)request)->dwModeCount = 0;
        data->dwActualSize =
            sizeof(NVX_XP_DD_GETEXTENDEDMODECOUNTDATA);
        data->ddRVal = DD_OK;
        break;

    case NVX_XP_D3DGDI2_TYPE_GETADAPTERGROUP:
        if (request->dwExpectedSize <
                sizeof(NVX_XP_DD_GETADAPTERGROUPDATA)) {
            data->dwActualSize = sizeof(NVX_XP_DD_GETADAPTERGROUPDATA);
            data->ddRVal = DDERR_MOREDATA;
            break;
        }
        /* Each NVX adapter is independent; this driver exposes no groups. */
        ((NVX_XP_DD_GETADAPTERGROUPDATA *)request)->ulUniqueAdapterGroupId = 0;
        ((NVX_XP_DD_GETADAPTERGROUPDATA *)request)->dwReserved1 = 0;
        ((NVX_XP_DD_GETADAPTERGROUPDATA *)request)->dwReserved2 = 0;
        data->dwActualSize = sizeof(NVX_XP_DD_GETADAPTERGROUPDATA);
        data->ddRVal = DD_OK;
        break;

    case NVX_XP_D3DGDI2_TYPE_DEFERRED_AGP_AWARE:
        /* No AGP aperture or deferred AGP allocations are used. */
        data->dwActualSize = sizeof(NVX_XP_DD_GETDRIVERINFO2DATA);
        data->ddRVal = DD_OK;
        break;

    case NVX_XP_D3DGDI2_TYPE_GETD3DQUERYCOUNT:
        if (request->dwExpectedSize <
                sizeof(NVX_XP_DD_GETD3DQUERYCOUNTDATA)) {
            data->dwActualSize = sizeof(NVX_XP_DD_GETD3DQUERYCOUNTDATA);
            data->ddRVal = DDERR_MOREDATA;
            break;
        }
        /* The DP2 path currently exposes no D3DQUERYTYPE objects. */
        ((NVX_XP_DD_GETD3DQUERYCOUNTDATA *)request)->dwNumQueries = 0;
        data->dwActualSize = sizeof(NVX_XP_DD_GETD3DQUERYCOUNTDATA);
        data->ddRVal = DD_OK;
        break;

    case NVX_XP_D3DGDI2_TYPE_GETD3DCAPS9:
        {
            NVX_XP_D3DCAPS9 caps;
            if (request->dwExpectedSize < sizeof(caps)) {
                data->dwActualSize = sizeof(caps);
                data->ddRVal = DDERR_MOREDATA;
                break;
            }
            ZeroMemory(&caps, sizeof(caps));
            caps.DeviceType = 1; /* D3DDEVTYPE_HAL */
            caps.Caps2 = 0x00080000UL; /* CANRENDERWINDOWED */
            caps.PresentationIntervals = 0x80000000UL | 0x00000001UL;
            caps.DevCaps = NVX_XP_D3DDEVCAPS_FLOATTLVERTEX |
                NVX_XP_D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                NVX_XP_D3DDEVCAPS_DRAWPRIMITIVES2 |
                NVX_XP_D3DDEVCAPS_HWRASTERIZATION |
                D3DDEVCAPS_HWTRANSFORMANDLIGHT;
            caps.PrimitiveMiscCaps = D3DPMISCCAPS_CULLNONE |
                D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW |
                D3DPMISCCAPS_COLORWRITEENABLE;
            caps.LineCaps = 0x0000001fUL;
            /* TEXTURE | ZTEST | BLEND | ALPHACMP | FOG */
            caps.RasterCaps = NVX_D3D9_CAPS9_RASTER_FIXED;
            /* DITHER | ZTEST | FOGVERTEX | FOGTABLE | FOGRANGE |
             * SCISSORTEST | SLOPESCALEDEPTHBIAS | DEPTHBIAS */
            caps.ZCmpCaps = 0x000000ffUL;
            caps.AlphaCmpCaps = 0x000000ffUL;
            caps.SrcBlendCaps = 0x0000003fUL;
            caps.DestBlendCaps = 0x0000003fUL;
            caps.ShadeCaps = 0x00000008UL | 0x00004000UL;
            caps.TextureCaps = 0x00000001UL | 0x00000002UL |
                0x00000004UL;
            caps.TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT |
                D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MAGFPOINT |
                D3DPTFILTERCAPS_MAGFLINEAR;
            caps.TextureAddressCaps = D3DPTADDRESSCAPS_WRAP |
                D3DPTADDRESSCAPS_CLAMP;
            caps.MaxTextureWidth = 64;
            caps.MaxTextureHeight = 64;
            caps.MaxTextureRepeat = 8192;
            caps.MaxTextureAspectRatio = 64;
            caps.FVFCaps = 1;
            caps.TextureOpCaps = NVX_D3D9_TEXOP_FIXED;
            caps.MaxTextureBlendStages = 1;
            caps.MaxSimultaneousTextures = 1;
            caps.VertexProcessingCaps = D3DVTXPCAPS_MATERIALSOURCE7 |
                D3DVTXPCAPS_DIRECTIONALLIGHTS |
                D3DVTXPCAPS_POSITIONALLIGHTS;
            caps.MaxActiveLights = 8;
            caps.MaxUserClipPlanes = 8;
            caps.MaxPointSize = 1.0f;
            caps.MaxPrimitiveCount =
                NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES;
            caps.NumSimultaneousRTs = 1;
            caps.MaxVertexIndex = 0xffffUL;
            caps.MaxStreams = 1;
            caps.MaxStreamStride = NVX_D3D9_LEGACY_MAX_VERTEX_STRIDE;
            CopyMemory(request, &caps, sizeof(caps));
            data->dwActualSize = sizeof(caps);
            data->ddRVal = DD_OK;
        }
        break;

    case NVX_XP_D3DGDI2_TYPE_GETFORMATCOUNT:
        if (request->dwExpectedSize < sizeof(NVX_XP_DD_GETFORMATCOUNTDATA)) {
            data->dwActualSize = sizeof(NVX_XP_DD_GETFORMATCOUNTDATA);
            data->ddRVal = DDERR_MOREDATA;
            break;
        }
        ((NVX_XP_DD_GETFORMATCOUNTDATA *)request)->dwFormatCount = 3;
        ((NVX_XP_DD_GETFORMATCOUNTDATA *)request)->dwReserved = 0;
        data->dwActualSize = sizeof(NVX_XP_DD_GETFORMATCOUNTDATA);
        data->ddRVal = DD_OK;
        break;

    case NVX_XP_D3DGDI2_TYPE_GETFORMAT:
        if (request->dwExpectedSize < sizeof(NVX_XP_DD_GETFORMATDATA)) {
            data->dwActualSize = sizeof(NVX_XP_DD_GETFORMATDATA);
            data->ddRVal = DDERR_MOREDATA;
            break;
        } else {
            NVX_XP_DD_GETFORMATDATA *format =
                (NVX_XP_DD_GETFORMATDATA *)request;
            DDPIXELFORMAT pixel;
            ZeroMemory(&pixel, sizeof(pixel));
            pixel.dwSize = sizeof(pixel);
            pixel.dwFlags = DDPF_RGB;
            if (format->dwFormatIndex == 0) {
                pixel.dwRGBBitCount = 16;
                pixel.dwRBitMask = 0xf800;
                pixel.dwGBitMask = 0x07e0;
                pixel.dwBBitMask = 0x001f;
            } else if (format->dwFormatIndex == 1) {
                pixel.dwRGBBitCount = 32;
                pixel.dwRBitMask = 0x00ff0000;
                pixel.dwGBitMask = 0x0000ff00;
                pixel.dwBBitMask = 0x000000ff;
            } else if (format->dwFormatIndex == 2) {
                pixel.dwFlags |= DDPF_ALPHAPIXELS;
                pixel.dwRGBBitCount = 32;
                pixel.dwRBitMask = 0x00ff0000;
                pixel.dwGBitMask = 0x0000ff00;
                pixel.dwBBitMask = 0x000000ff;
                pixel.dwRGBAlphaBitMask = 0xff000000;
            } else {
                break;
            }
            format->format = pixel;
            data->dwActualSize = sizeof(*format);
            data->ddRVal = DD_OK;
        }
        break;
    }
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DiscoveryTraceCount, 64,
        0xD31AUL, request->dwType, (DWORD)data->ddRVal,
        data->dwActualSize);
    return NVX_XP_DDHAL_DRIVER_HANDLED;
}
#endif

static DWORD WINAPI
NvxXpGetDriverInfo(NVX_XP_DD_GETDRIVERINFODATA *data)
{
    DWORD required = 0;
    DWORD processId;
    BOOL isD3dCallbacks;
    union {
        D3DHAL_CALLBACKS base;
        D3DHAL_CALLBACKS2 v2;
        D3DHAL_CALLBACKS3 v3;
        DDHAL_DDMISCELLANEOUS2CALLBACKS misc2;
    } callbacks;

    if (!data || data->dwSize < sizeof(*data))
        return NVX_XP_DDHAL_DRIVER_NOTHANDLED;
    isD3dCallbacks =
        IsEqualGUID(&data->guidInfo, &NVX_XP_GUID_D3D_CALLBACKS) ||
        IsEqualGUID(&data->guidInfo, &NVX_XP_GUID_D3D_CALLBACKS3);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    isD3dCallbacks = isD3dCallbacks ||
        IsEqualGUID(&data->guidInfo, &g_NvxXpGuidD3DCallbacks2) ||
        IsEqualGUID(&data->guidInfo, &g_NvxXpGuidMiscellaneous2Callbacks);
#endif
    data->dwActualSize = 0;
    data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    processId = NvxDispCurrentProcessId();
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DiscoveryTraceCount, 32,
        0xD301UL, data->guidInfo.Data1, data->dwExpectedSize, processId);
    if (isD3dCallbacks) {
        NvxXpD3d9TraceLimited(&g_NvxXpD3d9DiscoveryTraceCount, 32,
            0xD316UL, (DWORD)(ULONG_PTR)data->lpvData,
            data->dwExpectedSize, (DWORD)(ULONG_PTR)data->dhpdev);
    }
    if (IsEqualGUID(&data->guidInfo, &g_NvxXpGuidGetDriverInfo2)) {
        if (!data->dhpdev ||
            !NvxXpD3d9BindProcess(processId, data->dhpdev)) {
            data->ddRVal = DDERR_NOTINITIALIZED;
            return NVX_XP_DDHAL_DRIVER_HANDLED;
        }
        return NvxXpGetDriverInfo2(data);
    }
    if (IsEqualGUID(&data->guidInfo, &g_NvxXpGuidD3DExtendedCaps)) {
        D3DHAL_D3DEXTENDEDCAPS caps;
        if (!data->dhpdev ||
            !NvxXpD3d9BindProcess(processId, data->dhpdev)) {
            data->ddRVal = DDERR_NOTINITIALIZED;
            return NVX_XP_DDHAL_DRIVER_HANDLED;
        }
        ZeroMemory(&caps, sizeof(caps));
        caps.dwSize = sizeof(caps);
        caps.dwMinTextureWidth = 1U;
        caps.dwMaxTextureWidth = 64U;
        caps.dwMinTextureHeight = 1U;
        caps.dwMaxTextureHeight = 64U;
        caps.dwMaxTextureRepeat = 8192U;
        caps.dwMaxTextureAspectRatio = 64U;
        caps.dwFVFCaps = 1U;
        caps.dwTextureOpCaps = NVX_D3D9_TEXOP_FIXED;
        caps.wMaxTextureBlendStages = 1U;
        caps.wMaxSimultaneousTextures = 1U;
        if (data->dwExpectedSize < sizeof(caps)) {
            data->dwActualSize = sizeof(caps);
            data->ddRVal = DDERR_MOREDATA;
            return NVX_XP_DDHAL_DRIVER_HANDLED;
        }
        if (!data->lpvData) {
            data->dwActualSize = sizeof(caps);
            data->ddRVal = DDERR_INVALIDPARAMS;
            return NVX_XP_DDHAL_DRIVER_HANDLED;
        }
        CopyMemory(data->lpvData, &caps, sizeof(caps));
        data->dwActualSize = sizeof(caps);
        data->ddRVal = DD_OK;
        return NVX_XP_DDHAL_DRIVER_HANDLED;
    }
#endif
    if (!isD3dCallbacks)
        return NVX_XP_DDHAL_DRIVER_NOTHANDLED;

#if !defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) || defined(NVX_DDI_NT4)
    processId = NvxDispCurrentProcessId();
#endif
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    if (isD3dCallbacks) {
        BOOL workerReady = data->dhpdev &&
            NvxXpD3d9WorkerReady(data->dhpdev);
        NvxXpD3d9TraceLimited(&g_NvxXpD3d9DiscoveryTraceCount, 32,
            0xD318UL, 1UL,
            workerReady ? 1UL : 0UL,
            (DWORD)(ULONG_PTR)data->dhpdev);
    }
#endif
    if (!data->dhpdev ||
        !NvxXpD3d9BindProcess(processId, data->dhpdev))
        return NVX_XP_DDHAL_DRIVER_HANDLED;

    if (IsEqualGUID(&data->guidInfo, &NVX_XP_GUID_D3D_CALLBACKS)) {
        ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.base.dwSize = sizeof(callbacks.base);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
        callbacks.base.ContextCreate = NvxXpD3d9ContextCreate;
        callbacks.base.ContextDestroy = NvxXpD3d9ContextDestroy;
        /* Microsoft requires ContextDestroyAll to be NULL on Windows 2000+
         * drivers; contexts are destroyed individually through ContextDestroy. */
#endif
        required = sizeof(callbacks.base);
    } else if (IsEqualGUID(&data->guidInfo, &NVX_XP_GUID_D3D_CALLBACKS3)) {
        ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.v3.dwSize = sizeof(callbacks.v3);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
        callbacks.v3.dwFlags = NVX_XP_D3DHAL3_DRAWPRIMITIVES2 |
            NVX_XP_D3DHAL3_VALIDATETEXTURESTAGESTATE;
        callbacks.v3.ValidateTextureStageState =
            NvxXpD3d9ValidateTextureStageState;
        callbacks.v3.DrawPrimitives2 = NvxXpD3d9DrawPrimitives2;
#endif
        required = sizeof(callbacks.v3);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    } else if (IsEqualGUID(&data->guidInfo, &g_NvxXpGuidD3DCallbacks2)) {
        ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.v2.dwSize = sizeof(callbacks.v2);
        callbacks.v2.dwFlags = 0x00000001UL; /* D3DHAL2_CB32_SETRENDERTARGET */
        callbacks.v2.SetRenderTarget = NvxXpD3d9SetRenderTarget;
        required = sizeof(callbacks.v2);
    } else if (IsEqualGUID(&data->guidInfo,
                          &g_NvxXpGuidMiscellaneous2Callbacks)) {
        ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.misc2.dwSize = sizeof(callbacks.misc2);
        callbacks.misc2.dwFlags = NVX_XP_DDHAL_MISC2_CREATESURFACEEX;
        callbacks.misc2.CreateSurfaceEx = NvxXpD3d9CreateSurfaceEx;
        required = sizeof(callbacks.misc2);
#endif
    }

    data->dwActualSize = required;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    if (isD3dCallbacks) {
        NvxXpD3d9TraceLimited(&g_NvxXpD3d9DiscoveryTraceCount, 32,
            0xD317UL, required, data->dwExpectedSize,
            data->lpvData ? 1UL : 0UL);
    }
#endif
    if (!data->lpvData || data->dwExpectedSize < required) {
        data->ddRVal = DDERR_MOREDATA;
        return NVX_XP_DDHAL_DRIVER_HANDLED;
    }
    CopyMemory(data->lpvData, &callbacks, required);
    data->ddRVal = DD_OK;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DiscoveryTraceCount, 64,
        0xD303UL, data->guidInfo.Data1, required, data->dwExpectedSize);
#endif
    return NVX_XP_DDHAL_DRIVER_HANDLED;
}

BOOL APIENTRY
DrvGetDirectDrawInfo(DHPDEV dhpdev, DD_HALINFO *opaqueHalInfo,
                     DWORD *numHeaps, VIDEOMEMORY *heaps,
                     DWORD *numFourCC, DWORD *fourCC)
{
    DD_HALINFO *halInfo = opaqueHalInfo;
    PPDEV ppdev = (PPDEV)dhpdev;
    (void)fourCC;
    if (!halInfo || !numHeaps || !numFourCC)
        return FALSE;

    /* DD_HALINFO is an output record. Clear the complete record on each
     * discovery pass so caps and flag bits from an earlier mode/PDEV cannot
     * leak into the DirectDraw HAL description. */
    ZeroMemory(halInfo, sizeof(*halInfo));
    *numHeaps = 0;
    *numFourCC = 0;
    halInfo->dwSize = sizeof(*halInfo);
    halInfo->vmiData.dwDisplayWidth = ppdev ? ppdev->ScreenWidth : 0;
    halInfo->vmiData.dwDisplayHeight = ppdev ? ppdev->ScreenHeight : 0;
    halInfo->vmiData.lDisplayPitch = ppdev ? (LONG)ppdev->ScreenDelta : 0;
    halInfo->vmiData.ddpfDisplay.dwSize = sizeof(DDPIXELFORMAT);
    halInfo->vmiData.ddpfDisplay.dwFlags = DDPF_RGB;
    halInfo->vmiData.ddpfDisplay.dwRGBBitCount = ppdev ? ppdev->BitsPerPixel : 0;
    halInfo->vmiData.ddpfDisplay.dwRBitMask = ppdev ? ppdev->RedMask : 0;
    halInfo->vmiData.ddpfDisplay.dwGBitMask = ppdev ? ppdev->GreenMask : 0;
    halInfo->vmiData.ddpfDisplay.dwBBitMask = ppdev ? ppdev->BlueMask : 0;
    halInfo->ddCaps.dwSize = sizeof(halInfo->ddCaps);
    halInfo->GetDriverInfo = NvxXpGetDriverInfo;
    /* This PDEV is the active primary display adapter. DirectDraw/D3D uses
     * this bit when associating the HAL with the desktop display. */
    halInfo->dwFlags = NVX_XP_DDHALINFO_ISPRIMARYDISPLAY |
        NVX_XP_DDHALINFO_GETDRIVERINFOSET;
    halInfo->lpD3DGlobalDriverData = NULL;
    halInfo->lpD3DHALCallbacks = NULL;
    halInfo->lpD3DBufCallbacks = NULL;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    /* The opt-in miniport maps a real 16 MiB local-memory range after the
     * largest advertised scanout mode. Keep the primary at offset zero and
     * describe only that separate range as the DirectDraw heap. */
    if (ppdev && ppdev->MappedFramebuffer && ppdev->ScreenDelta &&
        ppdev->ScreenHeight <= (~0UL / ppdev->ScreenDelta)) {
        ULONG framebufferBytes = ppdev->ScreenDelta * ppdev->ScreenHeight;
        ULONG heapBytes = NVX_XP_D3D9_OFFSCREEN_HEAP_BYTES;
        if (ppdev->MappedFramebufferLength >= heapBytes &&
            ppdev->MappedFramebufferLength - heapBytes >= framebufferBytes) {
            ULONG heapStart = ppdev->MappedFramebufferLength - heapBytes;
            halInfo->vmiData.fpPrimary = 0;
            halInfo->vmiData.pvPrimary = ppdev->MappedFramebuffer;
            *numHeaps = 1;
            if (heaps) {
                VIDMEM *heap = (VIDMEM *)heaps;
                ZeroMemory(heap, sizeof(*heap));
                heap->dwFlags = VIDMEM_ISLINEAR;
                heap->fpStart = heapStart;
                heap->fpEnd = ppdev->MappedFramebufferLength - 1U;
                /* Keep unsupported depth/flip/overlay/mipmap surfaces out;
                 * the experimental D3D path uses system-memory render
                 * targets and textures. */
                heap->ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_FLIP |
                    DDSCAPS_OVERLAY | DDSCAPS_MIPMAP;
            }
            halInfo->ddCaps.dwVidMemTotal = heapBytes;
            halInfo->ddCaps.dwVidMemFree = heapBytes;
            NvxXpD3d9TraceLimited(&g_NvxXpD3d9DirectDrawInfoTraceCount, 96,
                0xD315UL, *numHeaps, heapBytes, heaps ? heapStart : 0UL);
        }
    }
    /* DirectDraw discovery can happen before the logon worker is started.
     * Advertise the implemented DDI independently of that process lifetime;
     * context and draw callbacks still fail closed until a worker registers. */
    {
        BOOL workerReady = NvxXpD3d9WorkerReady(dhpdev);
        NvxXpD3d9TraceLimited(&g_NvxXpD3d9DirectDrawInfoTraceCount, 96,
            0xD304UL, ppdev ? ppdev->BitsPerPixel : 0,
            ppdev ? ppdev->ScreenWidth : 0,
            ppdev ? ppdev->ScreenHeight : 0);
        NvxXpD3d9TraceLimited(&g_NvxXpD3d9DirectDrawInfoTraceCount, 96,
            0xD305UL, ppdev ? ppdev->RedMask : 0,
            ppdev ? ppdev->GreenMask : 0,
            ppdev ? ppdev->BlueMask : 0);
        NvxXpD3d9TraceLimited(&g_NvxXpD3d9DirectDrawInfoTraceCount, 96,
            0xD306UL, workerReady ? 1UL : 0UL,
            halInfo->dwFlags, halInfo->ddCaps.dwCaps);
    }
    ZeroMemory(&g_NvxXpD3d9GlobalDriverData,
        sizeof(g_NvxXpD3d9GlobalDriverData));
    g_NvxXpD3d9GlobalDriverData.dwSize =
        sizeof(g_NvxXpD3d9GlobalDriverData);
    g_NvxXpD3d9GlobalDriverData.hwCaps.dwSize =
        sizeof(g_NvxXpD3d9GlobalDriverData.hwCaps);
    g_NvxXpD3d9GlobalDriverData.hwCaps.dwFlags =
        D3DDD_COLORMODEL | D3DDD_DEVCAPS | D3DDD_TRICAPS |
        D3DDD_DEVICERENDERBITDEPTH | D3DDD_DEVICEZBUFFERBITDEPTH |
        D3DDD_MAXVERTEXCOUNT | D3DDD_TRANSFORMCAPS | D3DDD_LIGHTINGCAPS;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dcmColorModel = D3DCOLOR_RGB;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dwDevCaps =
        D3DDEVCAPS_HWRASTERIZATION | D3DDEVCAPS_DRAWPRIMITIVES2 |
        D3DDEVCAPS_FLOATTLVERTEX | D3DDEVCAPS_TEXTURESYSTEMMEMORY |
        D3DDEVCAPS_HWTRANSFORMANDLIGHT;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dtcTransformCaps.dwSize =
        sizeof(D3DTRANSFORMCAPS);
    g_NvxXpD3d9GlobalDriverData.hwCaps.dlcLightingCaps.dwSize =
        sizeof(D3DLIGHTINGCAPS);
    g_NvxXpD3d9GlobalDriverData.hwCaps.dtcTransformCaps.dwCaps =
        D3DTRANSFORMCAPS_CLIP;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dlcLightingCaps.dwCaps =
        D3DLIGHTCAPS_POINT | D3DLIGHTCAPS_SPOT | D3DLIGHTCAPS_DIRECTIONAL;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dlcLightingCaps.dwLightingModel =
        D3DLIGHTINGMODEL_RGB;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dlcLightingCaps.dwNumLights = 8;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwSize =
        sizeof(g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps);
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwSize =
        sizeof(g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps);
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwMiscCaps =
        D3DPMISCCAPS_COLORWRITEENABLE;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwRasterCaps =
        NVX_D3D9_CAPS9_RASTER_FIXED;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwZCmpCaps =
        0x000000ffUL;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwAlphaCmpCaps =
        0x000000ffUL;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwMiscCaps =
        D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
        D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwRasterCaps =
        NVX_D3D9_CAPS9_RASTER_FIXED;
    /* ZTEST | FOGVERTEX | FOGTABLE | FOGRANGE |
     * SLOPESCALEDEPTHBIAS | DEPTHBIAS */
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwZCmpCaps =
        0x000000ffUL; /* all depth comparisons */
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwAlphaCmpCaps =
        0x000000ffUL; /* all alpha comparisons */
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwSrcBlendCaps =
        0x0000003fUL;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwDestBlendCaps =
        0x0000003fUL;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwShadeCaps =
        D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwTextureCaps =
        D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwTextureFilterCaps =
        D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
        D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwTextureBlendCaps =
        D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_COPY;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcTriCaps.dwTextureAddressCaps =
        D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwSrcBlendCaps =
        0x0000003fUL;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwDestBlendCaps =
        0x0000003fUL;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwShadeCaps =
        D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwTextureCaps =
        D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwTextureFilterCaps =
        D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR |
        D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwTextureBlendCaps =
        D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_COPY;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dpcLineCaps.dwTextureAddressCaps =
        D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_CLAMP;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dwDeviceRenderBitDepth =
        DDBD_16 | DDBD_32;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dwDeviceZBufferBitDepth = DDBD_16;
    g_NvxXpD3d9GlobalDriverData.hwCaps.dwMaxVertexCount =
        NVX_XPDM_D3D9_BROKER_MAX_TRIANGLES * 3U;
    ZeroMemory(g_NvxXpD3d9TextureFormats,
        sizeof(g_NvxXpD3d9TextureFormats));
    g_NvxXpD3d9TextureFormats[0].dwSize = sizeof(DDSURFACEDESC);
    g_NvxXpD3d9TextureFormats[0].dwFlags = DDSD_PIXELFORMAT;
    g_NvxXpD3d9TextureFormats[0].ddpfPixelFormat.dwSize =
        sizeof(DDPIXELFORMAT);
    g_NvxXpD3d9TextureFormats[0].ddpfPixelFormat.dwFlags = DDPF_RGB;
    g_NvxXpD3d9TextureFormats[0].ddpfPixelFormat.dwRGBBitCount = 16U;
    g_NvxXpD3d9TextureFormats[0].ddpfPixelFormat.dwRBitMask =
        NVX_D3D9_LEGACY_RGB565_RMASK;
    g_NvxXpD3d9TextureFormats[0].ddpfPixelFormat.dwGBitMask =
        NVX_D3D9_LEGACY_RGB565_GMASK;
    g_NvxXpD3d9TextureFormats[0].ddpfPixelFormat.dwBBitMask =
        NVX_D3D9_LEGACY_RGB565_BMASK;
    g_NvxXpD3d9TextureFormats[1].dwSize = sizeof(DDSURFACEDESC);
    g_NvxXpD3d9TextureFormats[1].dwFlags = DDSD_PIXELFORMAT;
    g_NvxXpD3d9TextureFormats[1].ddpfPixelFormat.dwSize =
        sizeof(DDPIXELFORMAT);
    g_NvxXpD3d9TextureFormats[1].ddpfPixelFormat.dwFlags = DDPF_RGB;
    g_NvxXpD3d9TextureFormats[1].ddpfPixelFormat.dwRGBBitCount = 32U;
    g_NvxXpD3d9TextureFormats[1].ddpfPixelFormat.dwRBitMask =
        NVX_D3D9_LEGACY_RGB888_RMASK;
    g_NvxXpD3d9TextureFormats[1].ddpfPixelFormat.dwGBitMask =
        NVX_D3D9_LEGACY_RGB888_GMASK;
    g_NvxXpD3d9TextureFormats[1].ddpfPixelFormat.dwBBitMask =
        NVX_D3D9_LEGACY_RGB888_BMASK;
    g_NvxXpD3d9TextureFormats[2].dwSize = sizeof(DDSURFACEDESC);
    g_NvxXpD3d9TextureFormats[2].dwFlags = DDSD_PIXELFORMAT;
    g_NvxXpD3d9TextureFormats[2].ddpfPixelFormat.dwSize =
        sizeof(DDPIXELFORMAT);
    g_NvxXpD3d9TextureFormats[2].ddpfPixelFormat.dwFlags =
        DDPF_RGB | DDPF_ALPHAPIXELS;
    g_NvxXpD3d9TextureFormats[2].ddpfPixelFormat.dwRGBBitCount = 32U;
    g_NvxXpD3d9TextureFormats[2].ddpfPixelFormat.dwRBitMask =
        NVX_D3D9_LEGACY_RGB888_RMASK;
    g_NvxXpD3d9TextureFormats[2].ddpfPixelFormat.dwGBitMask =
        NVX_D3D9_LEGACY_RGB888_GMASK;
    g_NvxXpD3d9TextureFormats[2].ddpfPixelFormat.dwBBitMask =
        NVX_D3D9_LEGACY_RGB888_BMASK;
    g_NvxXpD3d9TextureFormats[2].ddpfPixelFormat.dwRGBAlphaBitMask =
        NVX_D3D9_LEGACY_A8_MASK;
    g_NvxXpD3d9GlobalDriverData.dwNumTextureFormats = 3U;
    g_NvxXpD3d9GlobalDriverData.lpTextureFormats =
        g_NvxXpD3d9TextureFormats;
    ZeroMemory(&g_NvxXpD3d9Callbacks, sizeof(g_NvxXpD3d9Callbacks));
    g_NvxXpD3d9Callbacks.dwSize = sizeof(g_NvxXpD3d9Callbacks);
    g_NvxXpD3d9Callbacks.ContextCreate = NvxXpD3d9ContextCreate;
    g_NvxXpD3d9Callbacks.ContextDestroy = NvxXpD3d9ContextDestroy;
    halInfo->dwFlags |= NVX_XP_DDHALINFO_GETDRIVERINFO2;
    halInfo->ddCaps.dwCaps |= DDCAPS_3D;
    /* The only advertised 2D operations are bounded system-memory BLTs:
     * same-format SRCCOPY and color fill, implemented below. */
    halInfo->ddCaps.dwCaps |= DDCAPS_BLT | DDCAPS_BLTCOLORFILL |
        DDCAPS_CANBLTSYSMEM;
    halInfo->ddCaps.dwRops[(SRCCOPY >> 16) / 32] |=
        1UL << ((SRCCOPY >> 16) % 32);
    halInfo->ddCaps.dwSSBCaps |= DDCAPS_BLT | DDCAPS_BLTCOLORFILL;
    halInfo->ddCaps.dwSSBRops[(SRCCOPY >> 16) / 32] |=
        1UL << ((SRCCOPY >> 16) % 32);
    /* These offscreen system-memory surface classes are tracked by D3D. */
    /* The primary surface is the mapped scanout allocation reported above;
     * include it in the surface caps so DirectDraw can retain the display
     * HAL when it reconciles the primary-only heap. */
    halInfo->ddCaps.ddsCaps.dwCaps |= DDSCAPS_PRIMARYSURFACE |
        DDSCAPS_OFFSCREENPLAIN |
        DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE;
    halInfo->lpD3DGlobalDriverData = &g_NvxXpD3d9GlobalDriverData;
    halInfo->lpD3DHALCallbacks = &g_NvxXpD3d9Callbacks;
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DirectDrawInfoTraceCount, 96,
        0xD307UL, halInfo->dwFlags,
        g_NvxXpD3d9GlobalDriverData.dwNumTextureFormats,
        halInfo->ddCaps.dwCaps);
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DirectDrawInfoTraceCount, 96,
        0xD319UL, heaps ? ((VIDMEM *)heaps)->ddsCaps.dwCaps : 0,
        halInfo->ddCaps.ddsCaps.dwCaps, halInfo->ddCaps.dwVidMemFree);
#endif
    return TRUE;
}

typedef struct _NVX_DD_CALLBACKS_HEADER {
    DWORD dwSize;
    DWORD dwFlags;
} NVX_DD_CALLBACKS_HEADER;

/* DD_CALLBACKS in the W2K/XP display DDK ends with MapMemory. The GDI
   callback slot types are pointers, so the private layout is pointer-width
   stable without importing the complete conflicting ddrawint.h. */
typedef struct _NVX_XP_DD_CALLBACKS {
    DWORD dwSize;
    DWORD dwFlags;
    PVOID DestroyDriver;
    PVOID CreateSurface;
    PVOID SetColorKey;
    PVOID SetMode;
    PVOID WaitForVerticalBlank;
    PVOID CanCreateSurface;
    PVOID CreatePalette;
    PVOID GetScanLine;
    PVOID MapMemory;
} NVX_XP_DD_CALLBACKS;

#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
#define NVX_XP_DDHAL_CB32_CREATESURFACE      0x00000002UL
#define NVX_XP_DDHAL_CB32_CANCREATESURFACE   0x00000020UL
#define NVX_XP_DDHAL_SURFCB32_LOCK           0x00000008UL
#define NVX_XP_DDHAL_SURFCB32_UNLOCK         0x00000010UL
#define NVX_XP_DDHAL_SURFCB32_BLT            0x00000020UL

static DWORD APIENTRY NvxXpD3d9Lock(LPDDHAL_LOCKDATA data);
static DWORD APIENTRY NvxXpD3d9Unlock(LPDDHAL_UNLOCKDATA data);

static DWORD APIENTRY
NvxXpD3d9CanCreateSurface(LPDDHAL_CANCREATESURFACEDATA data)
{
    const DDSURFACEDESC *desc;
    const DDPIXELFORMAT *pf;
    DWORD caps, bytesPerPixel = 0;
    BOOL supported = FALSE;

    if (!data || !data->lpDDSurfaceDesc) {
        if (data)
            data->ddRVal = DDERR_INVALIDPARAMS;
        return DDHAL_DRIVER_HANDLED;
    }

    desc = data->lpDDSurfaceDesc;
    caps = desc->ddsCaps.dwCaps;
    if (!(caps & (DDSCAPS_3DDEVICE | DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER)))
        return DDHAL_DRIVER_NOTHANDLED;

    data->ddRVal = DDERR_INVALIDPIXELFORMAT;
    if (caps & DDSCAPS_VIDEOMEMORY) {
        data->ddRVal = DDERR_OUTOFVIDEOMEMORY;
        return DDHAL_DRIVER_HANDLED;
    }
    if (!desc->dwWidth || !desc->dwHeight ||
        desc->dwWidth > 8192U || desc->dwHeight > 8192U)
        return DDHAL_DRIVER_HANDLED;

    if ((desc->dwFlags & DDSD_PIXELFORMAT) &&
        desc->ddpfPixelFormat.dwSize >= sizeof(DDPIXELFORMAT)) {
        pf = &desc->ddpfPixelFormat;
        if ((caps & DDSCAPS_ZBUFFER) && (pf->dwFlags & DDPF_ZBUFFER)) {
            supported = pf->dwZBufferBitDepth == 16U;
        } else if (!(caps & DDSCAPS_ZBUFFER) &&
                   (pf->dwFlags & DDPF_RGB) &&
                   !(pf->dwFlags & (DDPF_FOURCC | DDPF_YUV | DDPF_ZBUFFER))) {
            supported = NvxD3d9LegacyRgbFormat(
                pf->dwRGBBitCount, pf->dwRBitMask, pf->dwGBitMask,
                pf->dwBBitMask, pf->dwRGBAlphaBitMask,
                (pf->dwFlags & DDPF_ALPHAPIXELS) != 0,
                &bytesPerPixel) != 0;
        }
    } else if ((caps & DDSCAPS_3DDEVICE) && !(caps & DDSCAPS_TEXTURE) &&
               !(caps & DDSCAPS_ZBUFFER)) {
        /* An implicit render target uses this PDEV's current display format. */
        supported = TRUE;
    }

    if (supported)
        data->ddRVal = DD_OK;
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9SurfaceCallbackTraceCount, 64,
        0xD313UL, caps, (DWORD)data->ddRVal,
        ((desc->dwWidth & 0xffffUL) << 16) | (desc->dwHeight & 0xffffUL));
    return DDHAL_DRIVER_HANDLED;
}

static DWORD APIENTRY
NvxXpD3d9CreateSurface(LPDDHAL_CREATESURFACEDATA data)
{
    /* These surfaces live in system memory. DirectDraw owns their allocation;
     * the D3D CreateSurfaceEx callback records each surface for the worker. */
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9SurfaceCallbackTraceCount, 64,
        0xD314UL, data ? data->dwSCnt : 0,
        data ? (DWORD)data->ddRVal : 0, 0);
    return DDHAL_DRIVER_NOTHANDLED;
}

static BOOL
NvxXpD3d9SurfaceLayout(LPDDRAWI_DDRAWSURFACE_LCL surface,
                       PBYTE *pixels, ULONG *pitch, ULONG *bytesPerPixel,
                       ULONG *width, ULONG *height,
                       const DDPIXELFORMAT **pixelFormat)
{
    LPDDRAWI_DDRAWSURFACE_GBL global;
    ULONG rgbBytes;

    if (!surface || !surface->lpGbl || !pixels || !pitch ||
        !bytesPerPixel || !width || !height || !pixelFormat)
        return FALSE;
    global = surface->lpGbl;
    if (!global->fpVidMem || global->lPitch <= 0 ||
        !global->wWidth || !global->wHeight ||
        global->wWidth > 8192U || global->wHeight > 8192U ||
        (surface->ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY) ||
        !(surface->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
        global->ddpfSurface.dwSize < sizeof(DDPIXELFORMAT) ||
        !(global->ddpfSurface.dwFlags & DDPF_RGB) ||
        (global->ddpfSurface.dwFlags &
            (DDPF_FOURCC | DDPF_YUV | DDPF_ZBUFFER)) ||
        !NvxD3d9LegacyRgbFormat(
            global->ddpfSurface.dwRGBBitCount,
            global->ddpfSurface.dwRBitMask,
            global->ddpfSurface.dwGBitMask,
            global->ddpfSurface.dwBBitMask,
            global->ddpfSurface.dwRGBAlphaBitMask,
            (global->ddpfSurface.dwFlags & DDPF_ALPHAPIXELS) != 0,
            &rgbBytes))
        return FALSE;

    if ((ULONG)global->lPitch > 36864U ||
        global->wWidth > (ULONG)global->lPitch / rgbBytes)
        return FALSE;
    *pixels = (PBYTE)(ULONG_PTR)global->fpVidMem;
    *pitch = (ULONG)global->lPitch;
    *bytesPerPixel = rgbBytes;
    *width = global->wWidth;
    *height = global->wHeight;
    *pixelFormat = &global->ddpfSurface;
    return TRUE;
}

static VOID
NvxXpD3d9MoveBytes(PBYTE destination, const BYTE *source, ULONG bytes)
{
    ULONG i;
    if ((ULONG_PTR)destination > (ULONG_PTR)source &&
        (ULONG_PTR)destination < (ULONG_PTR)source + bytes) {
        for (i = bytes; i != 0; --i)
            destination[i - 1U] = source[i - 1U];
    } else {
        for (i = 0; i < bytes; ++i)
            destination[i] = source[i];
    }
}

static DWORD APIENTRY
NvxXpD3d9Lock(LPDDHAL_LOCKDATA data)
{
    PBYTE pixels;
    ULONG pitch, bytesPerPixel, width, height;
    const DDPIXELFORMAT *pixelFormat;
    LONG left = 0, top = 0, right, bottom;

    if (!data || !data->lpDDSurface) {
        if (data)
            data->ddRVal = DDERR_INVALIDPARAMS;
        return DDHAL_DRIVER_HANDLED;
    }
    if (!NvxXpD3d9SurfaceLayout(data->lpDDSurface, &pixels, &pitch,
            &bytesPerPixel, &width, &height, &pixelFormat))
        return DDHAL_DRIVER_NOTHANDLED;
    (void)pixelFormat;
    right = (LONG)width;
    bottom = (LONG)height;
    if (data->bHasRect) {
        left = data->rArea.left;
        top = data->rArea.top;
        right = data->rArea.right;
        bottom = data->rArea.bottom;
        if (left < 0 || top < 0 || right > (LONG)width ||
            bottom > (LONG)height || right <= left || bottom <= top) {
            data->ddRVal = DDERR_INVALIDPARAMS;
            return DDHAL_DRIVER_HANDLED;
        }
    }
    data->lpSurfData = pixels + (ULONG)top * pitch +
        (ULONG)left * bytesPerPixel;
    data->ddRVal = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD APIENTRY
NvxXpD3d9Unlock(LPDDHAL_UNLOCKDATA data)
{
    PBYTE pixels;
    ULONG pitch, bytesPerPixel, width, height;
    const DDPIXELFORMAT *pixelFormat;

    if (!data || !data->lpDDSurface) {
        if (data)
            data->ddRVal = DDERR_INVALIDPARAMS;
        return DDHAL_DRIVER_HANDLED;
    }
    if (!NvxXpD3d9SurfaceLayout(data->lpDDSurface, &pixels, &pitch,
            &bytesPerPixel, &width, &height, &pixelFormat))
        return DDHAL_DRIVER_NOTHANDLED;
    (void)pixels;
    (void)pitch;
    (void)bytesPerPixel;
    (void)width;
    (void)height;
    (void)pixelFormat;
    data->ddRVal = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD APIENTRY
NvxXpD3d9Blt(LPDDHAL_BLTDATA data)
{
    PBYTE dstPixels, srcPixels = NULL;
    ULONG dstPitch, srcPitch = 0, dstBpp, srcBpp = 0;
    ULONG dstWidth, dstHeight, srcWidth = 0, srcHeight = 0;
    const DDPIXELFORMAT *dstFormat, *srcFormat = NULL;
    LONG dstWidthRect, dstHeightRect, srcWidthRect = 0, srcHeightRect = 0;
    ULONG row, column;
    BOOL colorFill;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddRVal = DDERR_UNSUPPORTED;
    if (!NvxXpD3d9SurfaceLayout(data->lpDDDestSurface, &dstPixels,
            &dstPitch, &dstBpp, &dstWidth, &dstHeight, &dstFormat))
        return DDHAL_DRIVER_NOTHANDLED;

    colorFill = (data->dwFlags & DDBLT_COLORFILL) != 0;
    if ((data->dwFlags & ~(DDBLT_COLORFILL | DDBLT_WAIT)) ||
        data->IsClipped || data->dwRectCnt != 0U ||
        data->rDest.left < 0 || data->rDest.top < 0 ||
        data->rDest.right > (LONG)dstWidth ||
        data->rDest.bottom > (LONG)dstHeight ||
        data->rDest.right <= data->rDest.left ||
        data->rDest.bottom <= data->rDest.top)
        return DDHAL_DRIVER_NOTHANDLED;

    dstWidthRect = data->rDest.right - data->rDest.left;
    dstHeightRect = data->rDest.bottom - data->rDest.top;
    if (!colorFill) {
        if (!NvxXpD3d9SurfaceLayout(data->lpDDSrcSurface, &srcPixels,
                &srcPitch, &srcBpp, &srcWidth, &srcHeight, &srcFormat) ||
            (srcBpp != dstBpp) ||
            srcFormat->dwRBitMask != dstFormat->dwRBitMask ||
            srcFormat->dwGBitMask != dstFormat->dwGBitMask ||
            srcFormat->dwBBitMask != dstFormat->dwBBitMask ||
            srcFormat->dwRGBAlphaBitMask != dstFormat->dwRGBAlphaBitMask ||
            data->rSrc.left < 0 || data->rSrc.top < 0 ||
            data->rSrc.right > (LONG)srcWidth ||
            data->rSrc.bottom > (LONG)srcHeight ||
            data->rSrc.right <= data->rSrc.left ||
            data->rSrc.bottom <= data->rSrc.top)
            return DDHAL_DRIVER_NOTHANDLED;
        srcWidthRect = data->rSrc.right - data->rSrc.left;
        srcHeightRect = data->rSrc.bottom - data->rSrc.top;
        if (srcWidthRect != dstWidthRect || srcHeightRect != dstHeightRect)
            return DDHAL_DRIVER_NOTHANDLED;
    }

    if (colorFill) {
        ULONG fill = data->bltFX.dwFillColor;
        for (row = 0; row < (ULONG)dstHeightRect; ++row) {
            PULONG dst = (PULONG)(dstPixels +
                (ULONG)data->rDest.top * dstPitch +
                (ULONG)data->rDest.left * dstBpp + row * dstPitch);
            for (column = 0; column < (ULONG)dstWidthRect; ++column) {
                PBYTE pixel = (PBYTE)dst + column * dstBpp;
                pixel[0] = (BYTE)fill;
                pixel[1] = (BYTE)(fill >> 8);
                if (dstBpp > 2U) {
                    pixel[2] = (BYTE)(fill >> 16);
                    pixel[3] = (BYTE)(fill >> 24);
                }
            }
        }
    } else {
        ULONG rowBytes = (ULONG)dstWidthRect * dstBpp;
        PBYTE dstStart = dstPixels + (ULONG)data->rDest.top * dstPitch +
            (ULONG)data->rDest.left * dstBpp;
        PBYTE srcStart = srcPixels + (ULONG)data->rSrc.top * srcPitch +
            (ULONG)data->rSrc.left * srcBpp;

        if (dstPixels == srcPixels && dstStart > srcStart &&
            dstStart < srcStart + (ULONG)(dstHeightRect - 1) * srcPitch +
                rowBytes) {
            for (row = (ULONG)dstHeightRect; row != 0; --row)
                NvxXpD3d9MoveBytes(dstStart + (row - 1U) * dstPitch,
                    srcStart + (row - 1U) * srcPitch, rowBytes);
        } else {
            for (row = 0; row < (ULONG)dstHeightRect; ++row)
                NvxXpD3d9MoveBytes(dstStart + row * dstPitch,
                    srcStart + row * srcPitch, rowBytes);
        }
    }

    data->ddRVal = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}
#endif

BOOL APIENTRY
DrvEnableDirectDraw(DHPDEV dhpdev, DD_CALLBACKS *callbacks,
                    DD_SURFACECALLBACKS *surfaceCallbacks,
                    DD_PALETTECALLBACKS *paletteCallbacks)
{
    /* All XP DirectDraw callback tables begin with dwSize/dwFlags. Expose
       only the explicitly implemented callbacks in the experimental path. */
    (void)dhpdev;
    if (callbacks) {
        NVX_DD_CALLBACKS_HEADER *header = (NVX_DD_CALLBACKS_HEADER *)callbacks;
        header->dwSize = sizeof(NVX_XP_DD_CALLBACKS);
        header->dwFlags = 0;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
        {
            NVX_XP_DD_CALLBACKS *xpCallbacks =
                (NVX_XP_DD_CALLBACKS *)callbacks;
            xpCallbacks->dwFlags = NVX_XP_DDHAL_CB32_CANCREATESURFACE |
                NVX_XP_DDHAL_CB32_CREATESURFACE;
            xpCallbacks->CreateSurface = NvxXpD3d9CreateSurface;
            xpCallbacks->CanCreateSurface = NvxXpD3d9CanCreateSurface;
        }
#endif
    }
    if (surfaceCallbacks) {
        NVX_DD_CALLBACKS_HEADER *header =
            (NVX_DD_CALLBACKS_HEADER *)surfaceCallbacks;
        header->dwSize = sizeof(DDHAL_DDSURFACECALLBACKS);
        header->dwFlags = 0;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
        {
            DDHAL_DDSURFACECALLBACKS *xpSurfaceCallbacks =
                (DDHAL_DDSURFACECALLBACKS *)surfaceCallbacks;
            xpSurfaceCallbacks->dwFlags = NVX_XP_DDHAL_SURFCB32_LOCK |
                NVX_XP_DDHAL_SURFCB32_UNLOCK |
                NVX_XP_DDHAL_SURFCB32_BLT;
            xpSurfaceCallbacks->Lock = NvxXpD3d9Lock;
            xpSurfaceCallbacks->Unlock = NvxXpD3d9Unlock;
            xpSurfaceCallbacks->Blt = NvxXpD3d9Blt;
        }
#endif
    }
    if (paletteCallbacks) {
        NVX_DD_CALLBACKS_HEADER *header =
            (NVX_DD_CALLBACKS_HEADER *)paletteCallbacks;
        header->dwSize = sizeof(DDHAL_DDPALETTECALLBACKS);
        header->dwFlags = 0;
    }
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    NvxXpD3d9TraceLimited(&g_NvxXpD3d9DirectDrawCallbackTraceCount, 32,
        0xD312UL,
        callbacks ? ((NVX_DD_CALLBACKS_HEADER *)callbacks)->dwSize : 0,
        callbacks ? ((NVX_DD_CALLBACKS_HEADER *)callbacks)->dwFlags : 0,
        surfaceCallbacks ?
            ((NVX_DD_CALLBACKS_HEADER *)surfaceCallbacks)->dwSize : 0);
#endif
    return TRUE;
}

VOID APIENTRY
DrvDisableDirectDraw(DHPDEV dhpdev)
{
    (void)dhpdev;
}
