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
#include <stddef.h>
#include "../../submodules/x64/wine/include/d3dhal.h"
#include "../../src_shared/nvx_d3d9_legacy_fvf.h"
#include "../../src_shared/nvx_d3d9_legacy_caps.h"
#include "nvx_mesa9_bridge.h"

#include "../winvbe_drv/wvbdd.h"

#ifndef D3DPMISCCAPS_COLORWRITEENABLE
#define D3DPMISCCAPS_COLORWRITEENABLE 0x00000080UL
#endif

/* The bundled Wine DDK header only defines the DX7 DP2 token set. */
#define D3DDP2OP_MULTIPLYTRANSFORM 65U
typedef struct _NVX_D3DHAL_DP2MULTIPLYTRANSFORM {
    D3DTRANSFORMSTATETYPE xfrmType;
    D3DMATRIX matrix;
} NVX_D3DHAL_DP2MULTIPLYTRANSFORM;
#define D3DHAL_DP2MULTIPLYTRANSFORM NVX_D3DHAL_DP2MULTIPLYTRANSFORM
#define NVX_D3DDP2OP_SETCLIPPLANE 44U
#define NVX_D3DDP2OP_SETSCISSORRECT 79U
typedef struct _NVX_D3DHAL_DP2SETCLIPPLANE {
    DWORD dwIndex;
    D3DVALUE plane[4];
} NVX_D3DHAL_DP2SETCLIPPLANE;

#define NVX_D3D9_CONTEXT_MAGIC 0x3944564eUL
#define NVX_D3D9_CONTEXT_BAD ((ULONG_PTR)0)
#define NVX_D3D9_MAX_CLEAR_RECTS 256UL
#define NVX_D3D9_MAX_TRIANGLES 1024UL
#define NVX_D3D9_MAX_PROCESSES 64UL
#define NVX_D3D9_MAX_SURFACES 256UL
#define NVX_D3D9_CONTEXT_TEXTURES 32UL
#define NVX_D3D9_MAX_TEXTURE_BYTES (16UL * 1024UL * 1024UL)
#define NVX_D3D9_DP2OP_CREATEVERTEXSHADERDECL 71U
#define NVX_D3D9_DP2OP_DELETEVERTEXSHADERDECL 72U
#define NVX_D3D9_DP2OP_SETVERTEXSHADERDECL 73U
#define NVX_D3D9_DP2OP_SETVERTEXSHADERFUNC 76U
#define NVX_D3D9_DP2OP_SETVERTEXSHADER 47U
#define NVX_D3D9_DP2OP_SETPIXELSHADER 56U
#define NVX_D3D9_DP2OP_SETSTREAMSOURCEUM 50U
#define NVX_D3D9_DP2OP_SETSTREAMSOURCE 49U
#define NVX_D3D9_DP2OP_SETSTREAMSOURCE2 80U
#define NVX_D3D9_DP2OP_DRAWPRIMITIVE 52U
#define NVX_D3D9_DP2OP_DRAWPRIMITIVE2 59U
#define NVX_D3D9_DP2OP_SETINDICES 51U
#define NVX_D3D9_DP2OP_DRAWINDEXEDPRIMITIVE2 60U
#define NVX_D3DHAL2_CB32_SETRENDERTARGET 0x00000001UL
#define NVX_D3DHAL3_CB32_DRAWPRIMITIVES2 0x00000008UL
#define NVX_DDHAL_MISC2_CB32_CREATESURFACEEX 0x00000002UL
#define NVX_D3DHAL3_CB32_VALIDATETEXTURESTAGESTATE 0x00000004UL
#define NVX_D3DCLEAR_TARGET 1UL
#define NVX_D3DGDI2_MAGIC 0xffffffffUL
#define NVX_D3DGDI2_TYPE_GETD3DCAPS8 0x00000001UL
#define NVX_D3DGDI2_TYPE_GETFORMATCOUNT 0x00000002UL
#define NVX_D3DGDI2_TYPE_GETFORMAT 0x00000003UL
#define NVX_D3DGDI2_TYPE_DXVERSION 0x00000004UL
#define NVX_D3DGDI2_TYPE_GETD3DCAPS9 0x00000010UL
#define NVX_D3DGDI2_TYPE_GETEXTENDEDMODECOUNT 0x00000011UL
#define NVX_D3DGDI2_TYPE_GETDDIVERSION 0x00000023UL
#define NVX_DX9_DDI_VERSION 4UL
#define NVX_GUID_D3DCALLBACKS2 {0x0BA584E1,0x70B6,0x11D0,{0x88,0x9D,0x00,0xAA,0x00,0xBB,0xB7,0x6A}}
#define NVX_GUID_D3DCALLBACKS3 {0xDDF41230,0xEC0A,0x11D0,{0xA9,0xB6,0x00,0xAA,0x00,0xC0,0x99,0x3E}}
#define NVX_GUID_GETDRIVERINFO2 {0xF828169C,0xA8E8,0x11D2,{0xA1,0xF2,0x00,0xA0,0xC9,0x83,0xEA,0xF6}}
#define NVX_GUID_D3DEXTENDEDCAPS {0x7DE41F80,0x9D93,0x11D0,{0x89,0xAB,0x00,0xA0,0xC9,0x05,0x41,0x29}}
#ifndef D3DERR_COMMAND_UNPARSED
#define D3DERR_COMMAND_UNPARSED ((HRESULT)0x88760BB8L)
#endif

#if defined(NVX_WIN98_D3D9_TRACE) && NVX_WIN98_D3D9_TRACE
static volatile LONG g_NvxD3d9TraceCounts[8];

static void NvxD3D9TraceHex(char *output, DWORD value)
{
    static const char digits[] = "0123456789ABCDEF";
    LONG index;
    for (index = 7; index >= 0; --index) {
        output[index] = digits[value & 0x0fUL];
        value >>= 4;
    }
}

static void NvxD3D9TraceWrite(const char *message, DWORD bytes)
{
    HANDLE file;
    DWORD written;
    OutputDebugStringA(message);
    file = CreateFileA("C:\\test_accel\\win98\\nvxdd9_trace.log",
        FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        /* Keep callback discovery observable even when the test directory is
         * unavailable during DirectDraw's early driver-load phase. */
        file = CreateFileA("C:\\NVXDD9.LOG", FILE_APPEND_DATA,
            FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL, NULL);
    }
    if (file != INVALID_HANDLE_VALUE) {
        (void)WriteFile(file, message, bytes, &written, NULL);
        CloseHandle(file);
    }
}

static void NvxD3D9TraceDriverInfo(DWORD guid, DWORD expected)
{
    static const char prefix[] = "NVX-D3D9: GetDriverInfo guid=";
    static const char middle[] = " expected=";
    char message[96];
    DWORD index = 0, i;
    if (InterlockedIncrement(&g_NvxD3d9TraceCounts[6]) > 32)
        return;
    for (i = 0; i < sizeof(prefix) - 1; ++i)
        message[index++] = prefix[i];
    NvxD3D9TraceHex(message + index, guid);
    index += 8;
    for (i = 0; i < sizeof(middle) - 1; ++i)
        message[index++] = middle[i];
    NvxD3D9TraceHex(message + index, expected);
    index += 8;
    message[index++] = '\r';
    message[index++] = '\n';
    message[index] = '\0';
    NvxD3D9TraceWrite(message, index);
}

static void NvxD3D9TraceEvent(unsigned index, LONG limit, const char *message)
{
    if (index < sizeof(g_NvxD3d9TraceCounts) /
            sizeof(g_NvxD3d9TraceCounts[0]) &&
        InterlockedIncrement(&g_NvxD3d9TraceCounts[index]) <= limit) {
        DWORD bytes = lstrlenA(message);
        NvxD3D9TraceWrite(message, bytes);
    }
}

#define NVX_D3D9_TRACE_EVENT(_index, _limit, _message) \
    NvxD3D9TraceEvent((_index), (_limit), (_message))
#else
#define NVX_D3D9_TRACE_EVENT(_index, _limit, _message) ((void)0)
#endif

typedef struct _NVX_D3D9_CONTEXT {
    DWORD Magic;
    DWORD OwnerProcessId;
    LPDDRAWI_DIRECTDRAW_LCL DirectDraw;
    NVX_MESA9_API *Api;
    NVX_MESA9_DEVICE *Device;
    NVX_MESA9_SURFACE *Readback;
    LPDDRAWI_DDRAWSURFACE_LCL Target;
    LPDDRAWI_DDRAWSURFACE_LCL DepthTarget;
    DWORD Width;
    DWORD Height;
    DWORD BytesPerPixel;
    LONG TargetPitch;
    DWORD Format;
    BOOL HasDepth;
    DWORD Stream0Handle;
    DWORD Stream0Offset;
    DWORD Stream0Stride;
    BOOL Stream0UserMemory;
    DWORD IndexBufferHandle;
    DWORD IndexBufferStride;
    DWORD BoundTextureHandle;
    struct { DWORD Handle; NVX_MESA9_TEXTURE *Texture; } Textures[NVX_D3D9_CONTEXT_TEXTURES];
    volatile LONG Busy;
    HANDLE Heap;
    struct _NVX_D3D9_CONTEXT *Next;
} NVX_D3D9_CONTEXT, *PNVX_D3D9_CONTEXT;

typedef struct _NVX_D3D9_DP2_SETSTREAMSOURCEUM {
    DWORD Stream;
    DWORD Stride;
} NVX_D3D9_DP2_SETSTREAMSOURCEUM;

typedef struct _NVX_D3D9_DP2_SETVERTEXSHADER {
    DWORD Handle;
} NVX_D3D9_DP2_SETVERTEXSHADER;

typedef struct _NVX_D3D9_DP2_SETPIXELSHADER {
    DWORD Handle;
} NVX_D3D9_DP2_SETPIXELSHADER;

typedef struct _NVX_D3D9_DP2_CREATEVERTEXSHADERDECL {
    DWORD Handle;
    DWORD ElementCount;
} NVX_D3D9_DP2_CREATEVERTEXSHADERDECL;

typedef struct _NVX_D3D9_DP2_SETSTREAMSOURCE {
    DWORD Stream;
    DWORD VertexBuffer;
    DWORD Stride;
} NVX_D3D9_DP2_SETSTREAMSOURCE;

typedef struct _NVX_D3D9_DP2_SETSTREAMSOURCE2 {
    DWORD Stream;
    DWORD VertexBuffer;
    DWORD Offset;
    DWORD Stride;
} NVX_D3D9_DP2_SETSTREAMSOURCE2;

typedef struct _NVX_D3D9_DP2_DRAWPRIMITIVE {
    DWORD PrimitiveType;
    DWORD VertexStart;
    DWORD PrimitiveCount;
} NVX_D3D9_DP2_DRAWPRIMITIVE;

typedef struct _NVX_D3D9_DP2_DRAWPRIMITIVE2 {
    DWORD PrimitiveType;
    DWORD FirstVertexOffset;
    DWORD PrimitiveCount;
} NVX_D3D9_DP2_DRAWPRIMITIVE2;

typedef struct _NVX_D3D9_DP2_SETINDICES {
    DWORD IndexBuffer;
    DWORD Stride;
} NVX_D3D9_DP2_SETINDICES;

typedef struct _NVX_D3D9_DP2_DRAWINDEXEDPRIMITIVE2 {
    DWORD PrimitiveType;
    LONG BaseVertexOffset;
    DWORD MinIndex;
    DWORD NumVertices;
    DWORD StartIndexOffset;
    DWORD PrimitiveCount;
} NVX_D3D9_DP2_DRAWINDEXEDPRIMITIVE2;

typedef struct _NVX_D3D9_SURFACE_ENTRY {
    DWORD ProcessId;
    LPDDRAWI_DIRECTDRAW_LCL DirectDraw;
    DWORD Handle;
    LPDDRAWI_DDRAWSURFACE_LCL Surface;
} NVX_D3D9_SURFACE_ENTRY;

typedef struct _NVX_D3D9_CREATESURFACEEX_DATA {
    DWORD Flags;
    LPDDRAWI_DIRECTDRAW_LCL DirectDraw;
    LPDDRAWI_DDRAWSURFACE_LCL Surface;
    HRESULT Result;
} NVX_D3D9_CREATESURFACEEX_DATA;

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

typedef struct _NVX_D3D9_VALIDATE_TSS_DATA {
    ULONG_PTR Context;
    DWORD Flags;
    ULONG_PTR Reserved;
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

typedef struct _NVX_DD_GETFORMATCOUNTDATA {
    NVX_D3D9_GDI2 Header;
    DWORD FormatCount, Reserved;
} NVX_DD_GETFORMATCOUNTDATA;
typedef struct _NVX_DD_GETFORMATDATA {
    NVX_D3D9_GDI2 Header;
    DWORD FormatIndex;
    DDPIXELFORMAT Format;
} NVX_DD_GETFORMATDATA;
typedef struct _NVX_DD_GETDDIVERSIONDATA {
    NVX_D3D9_GDI2 Header;
    DWORD DXVersion, DDIVersion;
} NVX_DD_GETDDIVERSIONDATA;
typedef struct _NVX_DD_GETEXTENDEDMODECOUNTDATA {
    NVX_D3D9_GDI2 Header;
    DWORD ModeCount, Reserved;
} NVX_DD_GETEXTENDEDMODECOUNTDATA;
typedef struct _NVX_D3D9_SHADERCAPS4 { DWORD Values[4]; }
    NVX_D3D9_SHADERCAPS4;
typedef struct _NVX_D3D9_SHADERCAPS5 { DWORD Values[5]; }
    NVX_D3D9_SHADERCAPS5;
typedef struct _NVX_D3DCAPS9 {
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
    float PixelShader1xMaxValue;
    DWORD DevCaps2;
    float MaxNpatchTessellationLevel;
    DWORD Reserved5, MasterAdapterOrdinal, AdapterOrdinalInGroup;
    DWORD NumberOfAdaptersInGroup, DeclTypes, NumSimultaneousRTs;
    DWORD StretchRectFilterCaps;
    NVX_D3D9_SHADERCAPS4 VS20Caps;
    NVX_D3D9_SHADERCAPS5 PS20Caps;
    DWORD VertexTextureFilterCaps, MaxVShaderInstructionsExecuted;
    DWORD MaxPShaderInstructionsExecuted, MaxVertexShader30InstructionSlots;
    DWORD MaxPixelShader30InstructionSlots;
} NVX_D3DCAPS9;

typedef char NVX_D3D9_GDI2_SIZE_MUST_BE_16[
    sizeof(NVX_D3D9_GDI2) == 16 ? 1 : -1];
typedef char NVX_D3D9_DXVERSION_SIZE_MUST_BE_24[
    sizeof(NVX_D3D9_DXVERSION) == 24 ? 1 : -1];
typedef char NVX_D3D9_VALIDATE_TSS_SIZE_MUST_BE_20[
    sizeof(NVX_D3D9_VALIDATE_TSS_DATA) == 20 ? 1 : -1];
typedef char NVX_D3DCAPS8_SIZE_MUST_BE_212[
    sizeof(NVX_D3DCAPS8) == 212 ? 1 : -1];
typedef char NVX_D3DCAPS9_SIZE_MUST_BE_304[
    sizeof(NVX_D3DCAPS9) == 304 ? 1 : -1];
typedef char NVX_D3DHAL_CALLBACKS3_SIZE_MUST_BE_24[
    sizeof(D3DHAL_CALLBACKS3) == 24 ? 1 : -1];
/* The Win98 Microsoft runtime and this helper are both 32-bit. These
 * structures are the callback ABI, including the context-create target field
 * read below and the DP2 command-surface fields. */
typedef char NVX_D3DHAL_CONTEXTCREATEDATA_SIZE_MUST_BE_24[
    sizeof(D3DHAL_CONTEXTCREATEDATA) == 24 ? 1 : -1];
typedef char NVX_D3DHAL_CONTEXTCREATEDATA_CONTEXT_OFFSET_MUST_BE_16[
    offsetof(D3DHAL_CONTEXTCREATEDATA, dwhContext) == 16 ? 1 : -1];
typedef char NVX_D3DHAL_CONTEXTCREATEDATA_RESULT_OFFSET_MUST_BE_20[
    offsetof(D3DHAL_CONTEXTCREATEDATA, ddrval) == 20 ? 1 : -1];
typedef char NVX_D3DHAL_SETRENDERTARGETDATA_SIZE_MUST_BE_16[
    sizeof(D3DHAL_SETRENDERTARGETDATA) == 16 ? 1 : -1];
typedef char NVX_D3DHAL_DRAWPRIMITIVES2DATA_SIZE_MUST_BE_56[
    sizeof(D3DHAL_DRAWPRIMITIVES2DATA) == 56 ? 1 : -1];
typedef char NVX_D3DHAL_DRAWPRIMITIVES2DATA_COMMAND_OFFSET_MUST_BE_12[
    offsetof(D3DHAL_DRAWPRIMITIVES2DATA, lpDDCommands) == 12 ? 1 : -1];
typedef char NVX_D3DHAL_DRAWPRIMITIVES2DATA_ERROR_OFFSET_MUST_BE_52[
    offsetof(D3DHAL_DRAWPRIMITIVES2DATA, dwErrorOffset) == 52 ? 1 : -1];

#define NVX_D3DCAPS2_CANRENDERWINDOWED 0x00080000UL
#define NVX_D3DPRESENT_INTERVAL_IMMEDIATE 0x80000000UL
#define NVX_D3DPRESENT_INTERVAL_ONE 0x00000001UL
#define NVX_D3DDEVCAPS_DRAWPRIMITIVES2 0x00002000UL
#define NVX_D3DDEVCAPS_FLOATTLVERTEX 0x00000001UL
#define NVX_D3DPMISCCAPS_CULLNONE 0x00000010UL
#define NVX_D3DPMISCCAPS_CULLCW 0x00000020UL
#define NVX_D3DPMISCCAPS_CULLCCW 0x00000040UL
#define NVX_D3DPSHADECAPS_COLORGOURAUDRGB 0x00000008UL
#define NVX_D3DDEVCAPS_TEXTURESYSTEMMEMORY 0x00000100UL
#define NVX_D3DCAPS8_TEX_PERSPECTIVE 0x00000001UL
#define NVX_D3DCAPS8_TEX_POW2 0x00000002UL
#define NVX_D3DCAPS8_FILTER_MIN_POINT 0x00000100UL
#define NVX_D3DCAPS8_FILTER_MIN_LINEAR 0x00000200UL
#define NVX_D3DCAPS8_FILTER_MAG_POINT 0x01000000UL
#define NVX_D3DCAPS8_FILTER_MAG_LINEAR 0x02000000UL
#define NVX_D3DCAPS8_ADDRESS_WRAP 0x00000001UL
#define NVX_D3DCAPS8_ADDRESS_CLAMP 0x00000004UL
#define NVX_D3DCAPS8_TEXOP_DISABLE 0x00000001UL
#define NVX_D3DCAPS8_TEXOP_SELECTARG1 0x00000002UL
#define NVX_D3DCAPS8_TEXOP_SELECTARG2 0x00000004UL
#define NVX_D3DCAPS8_TEXOP_MODULATE 0x00000008UL

/* The helper DLL's data section is shared by Win9x processes. Store private
 * heap pointers only in a PID-owned slot and never walk another PID's list. */
static NVX_D3D9_PROCESS_STATE g_ProcessStates[NVX_D3D9_MAX_PROCESSES];
static NVX_D3D9_SURFACE_ENTRY g_D3D9Surfaces[NVX_D3D9_MAX_SURFACES];
static DDSURFACEDESC g_D3D9TextureFormats[3];
static volatile LONG g_ProcessStateLock;
static volatile LONG g_ContextCreates;
static const GUID g_GuidD3DCallbacks2 = NVX_GUID_D3DCALLBACKS2;
static const GUID g_GuidD3DCallbacks3 = NVX_GUID_D3DCALLBACKS3;
static const GUID g_GuidGetDriverInfo2 = NVX_GUID_GETDRIVERINFO2;
static const GUID g_GuidD3DExtendedCaps = NVX_GUID_D3DEXTENDEDCAPS;
static const GUID g_GuidMiscellaneous2Callbacks =
    {0x406B2F00,0x3E5A,0x11D1,{0xB6,0x40,0x00,0xAA,0x00,0xA1,0xF9,0x6A}};

static void NvxD3D9ReleaseContextUse(PNVX_D3D9_CONTEXT context);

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

static LPDDRAWI_DDRAWSURFACE_LCL NvxD3D9FindSurface(
    LPDDRAWI_DIRECTDRAW_LCL directDraw, DWORD handle)
{
    DWORD i;
    LPDDRAWI_DDRAWSURFACE_LCL surface = NULL;
    NvxD3D9LockProcessStates();
    for (i = 0; i < NVX_D3D9_MAX_SURFACES; ++i) {
        if (g_D3D9Surfaces[i].ProcessId == GetCurrentProcessId() &&
            g_D3D9Surfaces[i].DirectDraw == directDraw &&
            g_D3D9Surfaces[i].Handle == handle) {
            surface = g_D3D9Surfaces[i].Surface;
            break;
        }
    }
    NvxD3D9UnlockProcessStates();
    return surface;
}

static DWORD WINAPI NvxD3D9CreateSurfaceEx(LPDDHAL_CREATESURFACEEXDATA opaque)
{
    NVX_D3D9_CREATESURFACEEX_DATA *data =
        (NVX_D3D9_CREATESURFACEEX_DATA *)opaque;
    DWORD i, freeIndex = NVX_D3D9_MAX_SURFACES;
    DWORD matchIndex = NVX_D3D9_MAX_SURFACES;
    LPDDRAWI_DDRAWSURFACE_LCL surface;
    if (!data) return DDHAL_DRIVER_NOTHANDLED;
    data->Result = DDERR_INVALIDPARAMS;
    surface = data->Surface;
    if (!data->DirectDraw || !surface || !surface->lpSurfMore)
        return DDHAL_DRIVER_HANDLED;
    if (!surface->lpGbl || !surface->lpGbl->fpVidMem) {
        NVX_D3D9_PROCESS_STATE *state =
            NvxD3D9GetProcessState(GetCurrentProcessId(), FALSE);
        PNVX_D3D9_CONTEXT context, contexts;
        BOOL busy;
        do {
            busy = FALSE;
            NvxD3D9LockProcessStates();
            if (InterlockedCompareExchange(&g_ContextCreates, 0, 0) != 0)
                busy = TRUE;
            if (state) {
                for (context = state->Contexts; context;
                     context = context->Next) {
                    if (busy)
                        break;
                    if (InterlockedCompareExchange(&context->Busy, 0, 0)) {
                        busy = TRUE;
                        break;
                    }
                }
                if (!busy) {
                    for (context = state->Contexts; context;
                         context = context->Next)
                        (void)InterlockedCompareExchange(&context->Busy, 1, 0);
                }
            }
            if (!busy) {
                for (i = 0; i < NVX_D3D9_MAX_SURFACES; ++i) {
                    NVX_D3D9_SURFACE_ENTRY *entry = &g_D3D9Surfaces[i];
                    if (entry->ProcessId == GetCurrentProcessId() &&
                        entry->DirectDraw == data->DirectDraw &&
                        entry->Handle == surface->lpSurfMore->dwSurfaceHandle)
                        NvxD3D9ZeroMemory(entry, sizeof(*entry));
                }
                contexts = state ? state->Contexts : NULL;
            } else {
                contexts = NULL;
            }
            NvxD3D9UnlockProcessStates();
            if (busy)
                Sleep(0);
        } while (busy);

        for (context = contexts; context; context = context->Next) {
            DWORD textureIndex;
            if (context->DirectDraw != data->DirectDraw)
                continue;
            if (context->Stream0Handle == surface->lpSurfMore->dwSurfaceHandle) {
                context->Stream0Handle = 0;
                context->Stream0Offset = 0;
                context->Stream0Stride = 0;
                context->Stream0UserMemory = FALSE;
            }
            if (context->IndexBufferHandle ==
                    surface->lpSurfMore->dwSurfaceHandle) {
                context->IndexBufferHandle = 0;
                context->IndexBufferStride = 0;
            }
            if (context->Target == surface)
                context->Target = NULL;
            if (context->DepthTarget == surface) {
                context->DepthTarget = NULL;
                context->HasDepth = FALSE;
            }
            for (textureIndex = 0; textureIndex < NVX_D3D9_CONTEXT_TEXTURES;
                 ++textureIndex) {
                if (context->Textures[textureIndex].Texture &&
                    context->Textures[textureIndex].Handle ==
                        surface->lpSurfMore->dwSurfaceHandle) {
                    if (context->BoundTextureHandle ==
                        surface->lpSurfMore->dwSurfaceHandle) {
                        (void)NvxMesa9SetTexture(context->Device, 0, NULL);
                        context->BoundTextureHandle = 0;
                    }
                    NvxMesa9DestroyTexture(
                        context->Textures[textureIndex].Texture);
                    context->Textures[textureIndex].Texture = NULL;
                    context->Textures[textureIndex].Handle = 0;
                }
            }
        }
        for (context = contexts; context; ) {
            PNVX_D3D9_CONTEXT next = context->Next;
            NvxD3D9ReleaseContextUse(context);
            context = next;
        }
        data->Result = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }
    NvxD3D9LockProcessStates();
    for (i = 0; i < NVX_D3D9_MAX_SURFACES; ++i) {
        NVX_D3D9_SURFACE_ENTRY *entry = &g_D3D9Surfaces[i];
        if (entry->ProcessId == GetCurrentProcessId() &&
            entry->DirectDraw == data->DirectDraw &&
            entry->Handle == surface->lpSurfMore->dwSurfaceHandle) {
            matchIndex = i;
            break;
        }
        if (!entry->ProcessId && freeIndex == NVX_D3D9_MAX_SURFACES)
            freeIndex = i;
    }
    if (matchIndex < NVX_D3D9_MAX_SURFACES)
        freeIndex = matchIndex;
    if (!surface->lpGbl || !surface->lpGbl->fpVidMem) {
        if (freeIndex < NVX_D3D9_MAX_SURFACES)
            NvxD3D9ZeroMemory(&g_D3D9Surfaces[freeIndex],
                sizeof(g_D3D9Surfaces[freeIndex]));
        data->Result = DD_OK;
    } else if (freeIndex < NVX_D3D9_MAX_SURFACES) {
        g_D3D9Surfaces[freeIndex].ProcessId = GetCurrentProcessId();
        g_D3D9Surfaces[freeIndex].DirectDraw = data->DirectDraw;
        g_D3D9Surfaces[freeIndex].Handle = surface->lpSurfMore->dwSurfaceHandle;
        g_D3D9Surfaces[freeIndex].Surface = surface;
        data->Result = DD_OK;
    } else {
        data->Result = DDERR_OUTOFMEMORY;
    }
    NvxD3D9UnlockProcessStates();
    return DDHAL_DRIVER_HANDLED;
}

static void NvxD3D9ReleaseTextures(PNVX_D3D9_CONTEXT context)
{
    DWORD i;
    if (!context) return;
    if (context->BoundTextureHandle) {
        (void)NvxMesa9SetTexture(context->Device, 0, NULL);
        context->BoundTextureHandle = 0;
    }
    for (i = 0; i < NVX_D3D9_CONTEXT_TEXTURES; ++i) {
        if (context->Textures[i].Texture) {
            NvxMesa9DestroyTexture(context->Textures[i].Texture);
            context->Textures[i].Texture = NULL;
            context->Textures[i].Handle = 0;
        }
    }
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
    if (!(pf->dwFlags & DDPF_RGB) ||
        (pf->dwFlags & (DDPF_FOURCC | DDPF_YUV | DDPF_ZBUFFER)))
        return FALSE;

    *width = surface->lpGbl->wWidth;
    *height = surface->lpGbl->wHeight;
    *format = NvxD3d9LegacyRgbFormat(pf->dwRGBBitCount,
        pf->dwRBitMask, pf->dwGBitMask, pf->dwBBitMask,
        pf->dwRGBAlphaBitMask, (pf->dwFlags & DDPF_ALPHAPIXELS) != 0,
        bytesPerPixel);
    *pitch = surface->lpGbl->lPitch;
    if (!*format || *pitch <= 0 || !*width || !*height ||
        *width > 8192UL || *height > 8192UL ||
        *width > 0xffffffffUL / *bytesPerPixel ||
        (DWORD)*pitch < *width * *bytesPerPixel ||
        (DWORD)*pitch > 0xffffffffUL / *height ||
        (DWORD)*pitch * *height > surface->lpGbl->dwLinearSize)
        return FALSE;

    return TRUE;
}

static void NvxD3D9ReleaseContext(PNVX_D3D9_CONTEXT context)
{
    HANDLE heap;
    if (!context)
        return;
    heap = context->Heap;
    NvxD3D9ReleaseTextures(context);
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
static PNVX_D3D9_CONTEXT NvxD3D9AcquireContext(ULONG_PTR handle,
                                               BOOL *busyOut)
{
    NVX_D3D9_PROCESS_STATE *state =
        NvxD3D9GetProcessState(GetCurrentProcessId(), FALSE);
    PNVX_D3D9_CONTEXT context;
    if (busyOut)
        *busyOut = FALSE;
    if (!state)
        return NULL;
    NvxD3D9LockProcessStates();
    for (context = state->Contexts; context; context = context->Next)
        if ((ULONG_PTR)context == handle &&
            context->Magic == NVX_D3D9_CONTEXT_MAGIC &&
            context->OwnerProcessId == GetCurrentProcessId()) {
            if (InterlockedCompareExchange(&context->Busy, 1, 0) != 0) {
                if (busyOut)
                    *busyOut = TRUE;
                NvxD3D9UnlockProcessStates();
                return NULL;
            }
            NvxD3D9UnlockProcessStates();
            return context;
        }
    NvxD3D9UnlockProcessStates();
    return NULL;
}

static void NvxD3D9ReleaseContextUse(PNVX_D3D9_CONTEXT context)
{
    if (context)
        InterlockedExchange(&context->Busy, 0);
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
    DWORD primitiveCount, DWORD fvf, DWORD stride)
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
    if (!stride || vertexCount > ((DWORD)~0U) / stride)
        return DDERR_INVALIDPARAMS;
    expanded = HeapAlloc(GetProcessHeap(), 0, vertexCount * stride);
    if (!expanded)
        return DDERR_OUTOFMEMORY;
    for (i = 0; i < vertexCount; ++i) {
        DWORD sourceOffset = (DWORD)indices[i] * stride;
        if (sourceOffset > vertexBytes || stride > vertexBytes - sourceOffset) {
            HeapFree(GetProcessHeap(), 0, expanded);
            return DDERR_INVALIDPARAMS;
        }
        NvxD3D9CopyMemory(expanded + i * stride,
            vertexBase + sourceOffset, stride);
    }
    hr = NvxMesa9DrawPrimitive(context->Device, expanded, primitiveCount,
        fvf, stride, D3DPT_TRIANGLELIST);
    HeapFree(GetProcessHeap(), 0, expanded);
    if (SUCCEEDED(hr))
        hr = NvxD3D9CopyBack(context);
    return hr;
}

static HRESULT NvxD3D9DrawVertexIndices32(PNVX_D3D9_CONTEXT context,
    const BYTE *vertexBase, DWORD vertexBytes, const DWORD *indices,
    DWORD primitiveCount, DWORD fvf, DWORD stride)
{
    BYTE *expanded;
    DWORD i, vertexCount;
    HRESULT hr;
    if (!context || primitiveCount > NVX_D3D9_MAX_TRIANGLES)
        return DDERR_INVALIDPARAMS;
    if (!primitiveCount)
        return DD_OK;
    if (!vertexBase || !indices || !stride)
        return DDERR_INVALIDPARAMS;
    vertexCount = primitiveCount * 3U;
    if (vertexCount > ((DWORD)~0U) / stride)
        return DDERR_INVALIDPARAMS;
    expanded = HeapAlloc(GetProcessHeap(), 0, vertexCount * stride);
    if (!expanded)
        return DDERR_OUTOFMEMORY;
    for (i = 0; i < vertexCount; ++i) {
        DWORD sourceOffset;
        if (indices[i] > ((DWORD)~0U) / stride) {
            HeapFree(GetProcessHeap(), 0, expanded);
            return DDERR_INVALIDPARAMS;
        }
        sourceOffset = indices[i] * stride;
        if (sourceOffset > vertexBytes || stride > vertexBytes - sourceOffset) {
            HeapFree(GetProcessHeap(), 0, expanded);
            return DDERR_INVALIDPARAMS;
        }
        NvxD3D9CopyMemory(expanded + i * stride,
            vertexBase + sourceOffset, stride);
    }
    hr = NvxMesa9DrawPrimitive(context->Device, expanded, primitiveCount,
        fvf, stride, D3DPT_TRIANGLELIST);
    HeapFree(GetProcessHeap(), 0, expanded);
    if (SUCCEEDED(hr))
        hr = NvxD3D9CopyBack(context);
    return hr;
}

static DWORD NvxD3D9ReadBoundIndex(const BYTE *indices, DWORD indexStride,
    DWORD index)
{
    DWORD value = 0;
    NvxD3D9CopyMemory(&value, indices + index * indexStride, indexStride);
    return value;
}

static DWORD WINAPI NvxD3D9ContextCreate(LPD3DHAL_CONTEXTCREATEDATA data)
{
    PNVX_D3D9_CONTEXT context = NULL;
    LPDDRAWI_DDRAWSURFACE_LCL target = NULL;
    ULONG_PTR runtimeVersion;
    DWORD width, height, bytesPerPixel;
    LONG pitch;
    DWORD format;
    NVX_D3D9_PROCESS_STATE *state;
    LPDDRAWI_DDRAWSURFACE_LCL depth;
    BOOL surfaceRegistered = FALSE;
    BOOL depthRegistered = FALSE;
    DWORD surfaceIndex;

    NVX_D3D9_TRACE_EVENT(0, 16, "NVX-D3D9: ContextCreate entered\r\n");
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
    depth = data->lpDDSZLcl;
    NvxD3D9LockProcessStates();
    InterlockedIncrement(&g_ContextCreates);
    if (data->lpDDLcl && target && target->lpSurfMore &&
        target->lpSurfMore->dwSurfaceHandle) {
        for (surfaceIndex = 0; surfaceIndex < NVX_D3D9_MAX_SURFACES;
             ++surfaceIndex) {
            NVX_D3D9_SURFACE_ENTRY *entry = &g_D3D9Surfaces[surfaceIndex];
            if (entry->ProcessId == data->dwPID &&
                entry->DirectDraw == data->lpDDLcl &&
                entry->Handle == target->lpSurfMore->dwSurfaceHandle &&
                entry->Surface == target) {
                surfaceRegistered = TRUE;
                break;
            }
        }
    }
    if (depth && data->lpDDLcl) {
        for (surfaceIndex = 0; surfaceIndex < NVX_D3D9_MAX_SURFACES;
             ++surfaceIndex) {
            NVX_D3D9_SURFACE_ENTRY *entry = &g_D3D9Surfaces[surfaceIndex];
            if (entry->ProcessId == data->dwPID &&
                entry->DirectDraw == data->lpDDLcl &&
                entry->Surface == depth && depth->lpSurfMore &&
                entry->Handle == depth->lpSurfMore->dwSurfaceHandle) {
                depthRegistered = TRUE;
                break;
            }
        }
    }
    NvxD3D9UnlockProcessStates();
    if (!surfaceRegistered ||
        !NvxD3D9SurfaceInfo(target, &width, &height, &bytesPerPixel,
            &pitch, &format))
        goto context_create_done;
    if (depth && (!depthRegistered || !depth->lpGbl || !depth->lpGbl->fpVidMem ||
            !(depth->lpGbl->ddpfSurface.dwFlags & DDPF_ZBUFFER) ||
            depth->lpGbl->ddpfSurface.dwZBufferBitDepth != 16 ||
            depth->lpGbl->wWidth != width || depth->lpGbl->wHeight != height))
        goto context_create_done;

    state = NvxD3D9GetProcessState(data->dwPID, TRUE);
    if (!state)
        goto context_create_done;
    context = (PNVX_D3D9_CONTEXT)HeapAlloc(state->Heap, HEAP_ZERO_MEMORY,
        sizeof(*context));
    if (!context)
        goto context_create_done;

    context->Target = target;
    context->DepthTarget = depth;
    context->DirectDraw = data->lpDDLcl;
    context->OwnerProcessId = data->dwPID;
    context->Width = width;
    context->Height = height;
    context->BytesPerPixel = bytesPerPixel;
    context->TargetPitch = pitch;
    context->Format = format;
    context->HasDepth = data->lpDDSZLcl != NULL;
    context->Heap = state->Heap;
    context->Api = NvxMesa9Create();
    if (!context->Api || !NvxMesa9CreateDevice(context->Api,
            context->Width, context->Height, context->Format,
            context->HasDepth,
            &context->Device, &context->Readback)) {
        NvxD3D9ReleaseContext(context);
        context = NULL;
        goto context_create_done;
    }

    context->Magic = NVX_D3D9_CONTEXT_MAGIC;
    NvxD3D9LockProcessStates();
    {
        BOOL registered = FALSE;
        for (surfaceIndex = 0; surfaceIndex < NVX_D3D9_MAX_SURFACES;
             ++surfaceIndex) {
            NVX_D3D9_SURFACE_ENTRY *entry = &g_D3D9Surfaces[surfaceIndex];
            if (entry->ProcessId == data->dwPID &&
                entry->DirectDraw == data->lpDDLcl &&
                entry->Handle == target->lpSurfMore->dwSurfaceHandle &&
                entry->Surface == target) {
                registered = TRUE;
                break;
            }
        }
        if (!registered) {
            NvxD3D9UnlockProcessStates();
            NvxD3D9ReleaseContext(context);
            context = NULL;
            goto context_create_done;
        }
    }
    context->Next = state->Contexts;
    state->Contexts = context;
    NvxD3D9UnlockProcessStates();
    data->dwhContext = (ULONG_PTR)context;
    data->ddrval = DD_OK;
    NVX_D3D9_TRACE_EVENT(1, 16, "NVX-D3D9: ContextCreate succeeded\r\n");
context_create_done:
    NvxD3D9LockProcessStates();
    InterlockedDecrement(&g_ContextCreates);
    NvxD3D9UnlockProcessStates();
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9ContextDestroy(LPD3DHAL_CONTEXTDESTROYDATA data)
{
    PNVX_D3D9_CONTEXT context;
    BOOL busy;
    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    context = NvxD3D9AcquireContext(data->dwhContext, &busy);
    if (!context) {
        data->ddrval = busy ? DDERR_WASSTILLDRAWING : DDERR_INVALIDOBJECT;
        return DDHAL_DRIVER_HANDLED;
    }
    NvxD3D9UnlinkContext(context);
    /* Destroy owns Busy until every Nine object has been released. */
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
        if (InterlockedCompareExchange(&g_ContextCreates, 0, 0) != 0) {
            NvxD3D9UnlockProcessStates();
            data->ddrval = DDERR_WASSTILLDRAWING;
            return DDHAL_DRIVER_HANDLED;
        }
        {
            PNVX_D3D9_CONTEXT check;
            for (check = state->Contexts; check; check = check->Next) {
                if (InterlockedCompareExchange(&check->Busy, 0, 0) != 0) {
                    NvxD3D9UnlockProcessStates();
                    data->ddrval = DDERR_WASSTILLDRAWING;
                    return DDHAL_DRIVER_HANDLED;
                }
            }
            for (check = state->Contexts; check; check = check->Next)
                (void)InterlockedCompareExchange(&check->Busy, 1, 0);
        }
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

static void NvxD3D9InitTextureFormats(void)
{
    NvxD3D9ZeroMemory(g_D3D9TextureFormats, sizeof(g_D3D9TextureFormats));
    g_D3D9TextureFormats[0].dwSize = sizeof(DDSURFACEDESC);
    g_D3D9TextureFormats[0].dwFlags = DDSD_PIXELFORMAT;
    g_D3D9TextureFormats[0].ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    g_D3D9TextureFormats[0].ddpfPixelFormat.dwFlags = DDPF_RGB;
    g_D3D9TextureFormats[0].ddpfPixelFormat.dwRGBBitCount = 16;
    g_D3D9TextureFormats[0].ddpfPixelFormat.dwRBitMask =
        NVX_D3D9_LEGACY_RGB565_RMASK;
    g_D3D9TextureFormats[0].ddpfPixelFormat.dwGBitMask =
        NVX_D3D9_LEGACY_RGB565_GMASK;
    g_D3D9TextureFormats[0].ddpfPixelFormat.dwBBitMask =
        NVX_D3D9_LEGACY_RGB565_BMASK;
    g_D3D9TextureFormats[1].dwSize = sizeof(DDSURFACEDESC);
    g_D3D9TextureFormats[1].dwFlags = DDSD_PIXELFORMAT;
    g_D3D9TextureFormats[1].ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    g_D3D9TextureFormats[1].ddpfPixelFormat.dwFlags = DDPF_RGB;
    g_D3D9TextureFormats[1].ddpfPixelFormat.dwRGBBitCount = 32;
    g_D3D9TextureFormats[1].ddpfPixelFormat.dwRBitMask =
        NVX_D3D9_LEGACY_RGB888_RMASK;
    g_D3D9TextureFormats[1].ddpfPixelFormat.dwGBitMask =
        NVX_D3D9_LEGACY_RGB888_GMASK;
    g_D3D9TextureFormats[1].ddpfPixelFormat.dwBBitMask =
        NVX_D3D9_LEGACY_RGB888_BMASK;
    g_D3D9TextureFormats[2].dwSize = sizeof(DDSURFACEDESC);
    g_D3D9TextureFormats[2].dwFlags = DDSD_PIXELFORMAT;
    g_D3D9TextureFormats[2].ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    g_D3D9TextureFormats[2].ddpfPixelFormat.dwFlags =
        DDPF_RGB | DDPF_ALPHAPIXELS;
    g_D3D9TextureFormats[2].ddpfPixelFormat.dwRGBBitCount = 32;
    g_D3D9TextureFormats[2].ddpfPixelFormat.dwRBitMask =
        NVX_D3D9_LEGACY_RGB888_RMASK;
    g_D3D9TextureFormats[2].ddpfPixelFormat.dwGBitMask =
        NVX_D3D9_LEGACY_RGB888_GMASK;
    g_D3D9TextureFormats[2].ddpfPixelFormat.dwBBitMask =
        NVX_D3D9_LEGACY_RGB888_BMASK;
    g_D3D9TextureFormats[2].ddpfPixelFormat.dwRGBAlphaBitMask =
        NVX_D3D9_LEGACY_A8_MASK;
}

static DWORD WINAPI NvxD3D9SetRenderTarget(LPD3DHAL_SETRENDERTARGETDATA data)
{
    PNVX_D3D9_CONTEXT context;
    LPDDRAWI_DDRAWSURFACE_LCL target;
    DWORD width, height, bytesPerPixel;
    LONG pitch;
    DWORD format;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    target = *(LPDDRAWI_DDRAWSURFACE_LCL *)((BYTE *)data + sizeof(ULONG_PTR));
    context = NvxD3D9AcquireContext(data->dwhContext, NULL);
    if (!context || data->lpDDSZLcl != context->DepthTarget ||
        !target || !target->lpSurfMore ||
        !target->lpSurfMore->dwSurfaceHandle ||
        NvxD3D9FindSurface(context->DirectDraw,
            target->lpSurfMore->dwSurfaceHandle) != target ||
        !NvxD3D9SurfaceInfo(target, &width, &height, &bytesPerPixel,
            &pitch, &format)) {
        goto set_target_done;
    }
    if (width != context->Width || height != context->Height || format != context->Format) {
        data->ddrval = DDERR_UNSUPPORTED;
        goto set_target_done;
    }
    context->Target = target;
    context->TargetPitch = pitch;
    context->BytesPerPixel = bytesPerPixel;
    data->ddrval = DD_OK;
set_target_done:
    NvxD3D9ReleaseContextUse(context);
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9DrawPrimitives2(LPD3DHAL_DRAWPRIMITIVES2DATA data)
{
    PNVX_D3D9_CONTEXT context = NULL;
    BYTE *commands;
    BYTE *vertexBase = NULL;
    DWORD vertexBytes = 0;
    DWORD vertexStride;
    BOOL userStreamBound = FALSE;
    BOOL bufferStreamBound = FALSE;
    DWORD vertexCapacity = 0;
    DWORD offset = 0;

    NVX_D3D9_TRACE_EVENT(2, 32, "NVX-D3D9: DrawPrimitives2 entered\r\n");
    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    context = NvxD3D9AcquireContext(data->dwhContext, NULL);
    if (!context || !data->lpDDCommands ||
        !data->lpDDCommands->lpGbl || !data->lpDDCommands->lpSurfMore ||
        !data->lpDDCommands->lpGbl->fpVidMem ||
        !(data->lpDDCommands->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY))
        goto draw_done;

    /* DP2 command offsets are relative to the command surface. Reject wrap
     * and spans beyond its allocation before deriving an application pointer. */
    if (data->dwCommandLength >
            data->lpDDCommands->lpSurfMore->dwBytesAllocated ||
        data->dwCommandOffset >
            data->lpDDCommands->lpSurfMore->dwBytesAllocated -
                data->dwCommandLength) {
        data->dwErrorOffset = data->dwCommandOffset;
        data->ddrval = DDERR_INVALIDPARAMS;
        goto draw_done;
    }

    if ((ULONG_PTR)data->lpDDCommands->lpGbl->fpVidMem >
        ~(ULONG_PTR)0 - data->dwCommandOffset) {
        data->dwErrorOffset = data->dwCommandOffset;
        data->ddrval = DDERR_INVALIDPARAMS;
        goto draw_done;
    }
    commands = (BYTE *)(ULONG_PTR)data->lpDDCommands->lpGbl->fpVidMem +
        data->dwCommandOffset;
    vertexStride = NvxD3d9LegacyFvfStride(data->dwVertexType);
    userStreamBound = (data->dwFlags & D3DHALDP2_USERMEMVERTICES) != 0 &&
        vertexStride != 0;
    if (vertexStride && context->Stream0Handle &&
        !context->Stream0UserMemory &&
        !(data->dwFlags & D3DHALDP2_USERMEMVERTICES)) {
        LPDDRAWI_DDRAWSURFACE_LCL stream = NvxD3D9FindSurface(
            context->DirectDraw, context->Stream0Handle);
        if (stream && stream->lpGbl && stream->lpSurfMore &&
            stream->lpGbl->fpVidMem &&
            (stream->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) &&
            context->Stream0Stride == vertexStride &&
            context->Stream0Offset <= stream->lpSurfMore->dwBytesAllocated) {
            ULONG_PTR address = (ULONG_PTR)stream->lpGbl->fpVidMem;
            vertexBytes = stream->lpSurfMore->dwBytesAllocated -
                context->Stream0Offset;
            if (address <= ~(ULONG_PTR)0 - context->Stream0Offset) {
                vertexBase = (BYTE *)(address + context->Stream0Offset);
                vertexCapacity = vertexBytes / vertexStride;
                bufferStreamBound = TRUE;
            }
        }
        if (!bufferStreamBound) {
            data->dwErrorOffset = data->dwCommandOffset;
            data->ddrval = DDERR_INVALIDPARAMS;
            goto draw_done;
        }
    }
    if (vertexStride && data->dwVertexLength && !bufferStreamBound) {
        /* dwVertexLength is a vertex count; dwVertexOffset is in bytes. */
        if (data->dwVertexLength > 0xffffffffUL / vertexStride)
            goto draw_done;
        vertexBytes = data->dwVertexLength * vertexStride;
        if (data->dwFlags & D3DHALDP2_USERMEMVERTICES) {
            vertexBase = (BYTE *)data->lpVertices;
            if (vertexBase && (ULONG_PTR)vertexBase >
                    ~(ULONG_PTR)0 - data->dwVertexOffset)
                vertexBase = NULL;
        } else if (data->lpDDVertex && data->lpDDVertex->lpGbl &&
                   data->lpDDVertex->lpGbl->fpVidMem &&
                   data->dwVertexOffset <= data->lpDDVertex->lpGbl->dwLinearSize &&
                   vertexBytes <=
                       data->lpDDVertex->lpGbl->dwLinearSize - data->dwVertexOffset) {
            vertexBase = (BYTE *)(ULONG_PTR)data->lpDDVertex->lpGbl->fpVidMem;
        }
        if (vertexBase) {
            if ((ULONG_PTR)vertexBase >
                ~(ULONG_PTR)0 - data->dwVertexOffset)
                vertexBase = NULL;
            else
                vertexBase += data->dwVertexOffset;
        }
        if (!bufferStreamBound)
            vertexCapacity = data->dwVertexLength;
    }
    while (offset <= data->dwCommandLength &&
           sizeof(D3DHAL_DP2COMMAND) <= data->dwCommandLength - offset) {
        const D3DHAL_DP2COMMAND *header = (const D3DHAL_DP2COMMAND *)(commands + offset);
        const BYTE *payload = (const BYTE *)(header + 1);
        DWORD count = header->wPrimitiveCount;
        DWORD payloadBytes;

        offset += sizeof(*header);
        if (header->bCommand == NVX_D3D9_DP2OP_SETPIXELSHADER) {
            NVX_D3D9_DP2_SETPIXELSHADER shader;
            if (count > 1U || sizeof(shader) >
                    data->dwCommandLength - offset) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            NvxD3D9CopyMemory(&shader, commands + offset, sizeof(shader));
            if (shader.Handle != 0U) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            /* A null pixel shader selects the fixed-function texture stages. */
            payloadBytes = sizeof(shader);
        } else if (header->bCommand ==
                NVX_D3D9_DP2OP_CREATEVERTEXSHADERDECL) {
            NVX_D3D9_DP2_CREATEVERTEXSHADERDECL declaration;
            DWORD remaining, declarationBytes;
            if (count != 1U ||
                sizeof(declaration) > data->dwCommandLength - offset) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            NvxD3D9CopyMemory(&declaration, commands + offset,
                sizeof(declaration));
            remaining = data->dwCommandLength - offset - sizeof(declaration);
            if (declaration.Handle != data->dwVertexType ||
                !NvxD3d9LegacyFvfStride(declaration.Handle) ||
                declaration.ElementCount > remaining / 8U) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            declarationBytes = declaration.ElementCount * 8U;
            payloadBytes = sizeof(declaration) + declarationBytes;
        } else if (header->bCommand ==
                NVX_D3D9_DP2OP_SETVERTEXSHADERFUNC) {
            DWORD handle;
            if (count != 1U || sizeof(handle) >
                    data->dwCommandLength - offset) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            NvxD3D9CopyMemory(&handle, commands + offset, sizeof(handle));
            if (handle != 0U) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            payloadBytes = sizeof(handle);
        } else if (header->bCommand ==
                NVX_D3D9_DP2OP_DELETEVERTEXSHADERDECL ||
                   header->bCommand == NVX_D3D9_DP2OP_SETVERTEXSHADER ||
                   header->bCommand == NVX_D3D9_DP2OP_SETVERTEXSHADERDECL) {
            NVX_D3D9_DP2_SETVERTEXSHADER shader;
            BOOL mustMatch = header->bCommand !=
                NVX_D3D9_DP2OP_DELETEVERTEXSHADERDECL;
            if (count != 1U ||
                sizeof(shader) > data->dwCommandLength - offset) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            NvxD3D9CopyMemory(&shader, commands + offset, sizeof(shader));
            /* With programmable shaders unadvertised, this DX8+ token carries
             * the FVF that describes stream zero's fixed-function vertices. */
            if ((mustMatch && shader.Handle != data->dwVertexType) ||
                !NvxD3d9LegacyFvfStride(shader.Handle)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            payloadBytes = sizeof(shader);
        } else if (header->bCommand == NVX_D3D9_DP2OP_SETSTREAMSOURCEUM) {
            NVX_D3D9_DP2_SETSTREAMSOURCEUM source;
            if (count != 1U ||
                sizeof(source) > data->dwCommandLength - offset) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            NvxD3D9CopyMemory(&source, commands + offset, sizeof(source));
            if (source.Stream != 0U ||
                source.Stride != vertexStride || !vertexStride ||
                !(data->dwFlags & D3DHALDP2_USERMEMVERTICES) ||
                !vertexBase) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            userStreamBound = TRUE;
            bufferStreamBound = FALSE;
            context->Stream0Handle = 0;
            context->Stream0Offset = 0;
            context->Stream0Stride = source.Stride;
            context->Stream0UserMemory = TRUE;
            payloadBytes = sizeof(source);
        } else if (header->bCommand == NVX_D3D9_DP2OP_SETSTREAMSOURCE ||
                   header->bCommand == NVX_D3D9_DP2OP_SETSTREAMSOURCE2) {
            DWORD i;
            DWORD recordBytes = header->bCommand ==
                NVX_D3D9_DP2OP_SETSTREAMSOURCE ?
                sizeof(NVX_D3D9_DP2_SETSTREAMSOURCE) :
                sizeof(NVX_D3D9_DP2_SETSTREAMSOURCE2);
            if (!count || count > 16U ||
                count > (data->dwCommandLength - offset) / recordBytes) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            for (i = 0; i < count; ++i) {
                DWORD streamId, handle, streamOffset, stride;
                LPDDRAWI_DDRAWSURFACE_LCL stream = NULL;
                if (header->bCommand == NVX_D3D9_DP2OP_SETSTREAMSOURCE) {
                    NVX_D3D9_DP2_SETSTREAMSOURCE source;
                    NvxD3D9CopyMemory(&source, commands + offset +
                        i * recordBytes, sizeof(source));
                    streamId = source.Stream;
                    handle = source.VertexBuffer;
                    streamOffset = 0;
                    stride = source.Stride;
                } else {
                    NVX_D3D9_DP2_SETSTREAMSOURCE2 source;
                    NvxD3D9CopyMemory(&source, commands + offset +
                        i * recordBytes, sizeof(source));
                    streamId = source.Stream;
                    handle = source.VertexBuffer;
                    streamOffset = source.Offset;
                    stride = source.Stride;
                }
                if (streamId != 0U || (handle &&
                        (!vertexStride || stride != vertexStride))) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * recordBytes;
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                if (handle) {
                    ULONG_PTR address;
                    stream = NvxD3D9FindSurface(context->DirectDraw, handle);
                    if (!stream || !stream->lpGbl || !stream->lpSurfMore ||
                        !stream->lpGbl->fpVidMem ||
                        !(stream->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
                        stream->lpSurfMore->dwSurfaceHandle != handle ||
                        streamOffset > stream->lpSurfMore->dwBytesAllocated) {
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            i * recordBytes;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto draw_done;
                    }
                    address = (ULONG_PTR)stream->lpGbl->fpVidMem;
                    if (address > ~(ULONG_PTR)0 - streamOffset) {
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            i * recordBytes;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto draw_done;
                    }
                    vertexBase = (BYTE *)(address + streamOffset);
                    vertexBytes = stream->lpSurfMore->dwBytesAllocated -
                        streamOffset;
                    vertexCapacity = vertexStride ?
                        vertexBytes / vertexStride : 0;
                    bufferStreamBound = TRUE;
                } else {
                    vertexBase = NULL;
                    vertexBytes = 0;
                    vertexCapacity = 0;
                    bufferStreamBound = FALSE;
                }
                context->Stream0Handle = handle;
                context->Stream0Offset = streamOffset;
                context->Stream0Stride = stride;
                context->Stream0UserMemory = FALSE;
                userStreamBound = FALSE;
            }
            payloadBytes = count * recordBytes;
        } else if (header->bCommand == NVX_D3D9_DP2OP_SETINDICES) {
            NVX_D3D9_DP2_SETINDICES indices;
            LPDDRAWI_DDRAWSURFACE_LCL indexSurface;
            if (count != 1U ||
                sizeof(indices) > data->dwCommandLength - offset) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            NvxD3D9CopyMemory(&indices, commands + offset, sizeof(indices));
            if (indices.IndexBuffer && indices.Stride != sizeof(WORD) &&
                indices.Stride != sizeof(DWORD)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            indexSurface = indices.IndexBuffer ? NvxD3D9FindSurface(
                context->DirectDraw, indices.IndexBuffer) : NULL;
            if (indices.IndexBuffer && (!indexSurface || !indexSurface->lpGbl ||
                    !indexSurface->lpSurfMore ||
                    !indexSurface->lpGbl->fpVidMem ||
                    !(indexSurface->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
                    indexSurface->lpSurfMore->dwSurfaceHandle !=
                        indices.IndexBuffer)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            context->IndexBufferHandle = indices.IndexBuffer;
            context->IndexBufferStride = indices.Stride;
            payloadBytes = sizeof(indices);
        } else if (header->bCommand ==
                   NVX_D3D9_DP2OP_DRAWINDEXEDPRIMITIVE2) {
            LPDDRAWI_DDRAWSURFACE_LCL indexSurface;
            DWORD i, totalPrimitives = 0;
            if (count > (data->dwCommandLength - offset) /
                    sizeof(NVX_D3D9_DP2_DRAWINDEXEDPRIMITIVE2)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            if (!context->IndexBufferHandle ||
                (context->IndexBufferStride != sizeof(WORD) &&
                 context->IndexBufferStride != sizeof(DWORD)) ||
                !bufferStreamBound || !vertexBase || !vertexStride ||
                (data->dwFlags & D3DHALDP2_USERMEMVERTICES)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            indexSurface = NvxD3D9FindSurface(context->DirectDraw,
                context->IndexBufferHandle);
            if (!indexSurface || !indexSurface->lpGbl ||
                !indexSurface->lpSurfMore || !indexSurface->lpGbl->fpVidMem ||
                !(indexSurface->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = count *
                sizeof(NVX_D3D9_DP2_DRAWINDEXEDPRIMITIVE2);
            for (i = 0; i < count; ++i) {
                NVX_D3D9_DP2_DRAWINDEXEDPRIMITIVE2 draw;
                DWORD indexCount, j;
                DWORD *expandedIndices;
                DWORD drawOffset = offset + i * sizeof(draw);
                HRESULT hr;
                NvxD3D9CopyMemory(&draw, commands + drawOffset, sizeof(draw));
                if (draw.PrimitiveCount >
                        NVX_D3D9_MAX_TRIANGLES - totalPrimitives) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                totalPrimitives += draw.PrimitiveCount;
                if (draw.PrimitiveType != D3DPT_TRIANGLELIST &&
                    draw.PrimitiveType != D3DPT_TRIANGLESTRIP &&
                    draw.PrimitiveType != D3DPT_TRIANGLEFAN) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                if (!draw.PrimitiveCount)
                    continue;
                indexCount = draw.PrimitiveType == D3DPT_TRIANGLELIST ?
                    draw.PrimitiveCount * 3U : draw.PrimitiveCount + 2U;
                if ((draw.StartIndexOffset &
                        (context->IndexBufferStride - 1U)) ||
                    draw.BaseVertexOffset % (LONG)vertexStride != 0 ||
                    draw.StartIndexOffset >
                        indexSurface->lpSurfMore->dwBytesAllocated ||
                    indexCount > (indexSurface->lpSurfMore->dwBytesAllocated -
                        draw.StartIndexOffset) / context->IndexBufferStride) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                if ((ULONG_PTR)indexSurface->lpGbl->fpVidMem >
                        ~(ULONG_PTR)0 - draw.StartIndexOffset -
                            indexCount * context->IndexBufferStride) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                expandedIndices = HeapAlloc(GetProcessHeap(), 0,
                    draw.PrimitiveCount * 3U * sizeof(*expandedIndices));
                if (!expandedIndices) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    goto draw_done;
                }
                for (j = 0; j < draw.PrimitiveCount; ++j) {
                    DWORD raw[3], k, indexPosition[3];
                    const BYTE *indexBase =
                        (const BYTE *)(ULONG_PTR)indexSurface->lpGbl->fpVidMem +
                        draw.StartIndexOffset;
                    if (draw.PrimitiveType == D3DPT_TRIANGLELIST) {
                        indexPosition[0] = j * 3U;
                        indexPosition[1] = indexPosition[0] + 1U;
                        indexPosition[2] = indexPosition[0] + 2U;
                    } else if (draw.PrimitiveType == D3DPT_TRIANGLEFAN) {
                        indexPosition[0] = j + 1U;
                        indexPosition[1] = j + 2U;
                        indexPosition[2] = 0;
                    } else {
                        indexPosition[0] = j;
                        indexPosition[1] = j + 1U;
                        indexPosition[2] = j + 2U;
                        if (j & 1U) {
                            DWORD swap = indexPosition[1];
                            indexPosition[1] = indexPosition[2];
                            indexPosition[2] = swap;
                        }
                    }
                    for (k = 0; k < 3U; ++k)
                        raw[k] = NvxD3D9ReadBoundIndex(indexBase,
                            context->IndexBufferStride, indexPosition[k]);
                    for (k = 0; k < 3U; ++k) {
                        LONGLONG adjusted;
                        if (raw[k] < draw.MinIndex ||
                            raw[k] - draw.MinIndex >= draw.NumVertices) {
                            HeapFree(GetProcessHeap(), 0, expandedIndices);
                            data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                            data->ddrval = DDERR_INVALIDPARAMS;
                            goto draw_done;
                        }
                        adjusted = (LONGLONG)raw[k] +
                            draw.BaseVertexOffset / (LONG)vertexStride;
                        if (adjusted < 0 || adjusted > 0xffffffffLL) {
                            HeapFree(GetProcessHeap(), 0, expandedIndices);
                            data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                            data->ddrval = DDERR_INVALIDPARAMS;
                            goto draw_done;
                        }
                        expandedIndices[j * 3U + k] = (DWORD)adjusted;
                    }
                }
                hr = NvxD3D9DrawVertexIndices32(context, vertexBase,
                    vertexBytes, expandedIndices, draw.PrimitiveCount,
                    data->dwVertexType, vertexStride);
                HeapFree(GetProcessHeap(), 0, expandedIndices);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = hr;
                    goto draw_done;
                }
            }
        } else if (header->bCommand == NVX_D3D9_DP2OP_DRAWPRIMITIVE) {
            DWORD i, totalPrimitives = 0;
            if (count > (data->dwCommandLength - offset) /
                    sizeof(NVX_D3D9_DP2_DRAWPRIMITIVE)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            if (count && ((!userStreamBound && !bufferStreamBound) ||
                !vertexBase || !vertexStride ||
                (userStreamBound &&
                    !(data->dwFlags & D3DHALDP2_USERMEMVERTICES)) ||
                (bufferStreamBound &&
                    (data->dwFlags & D3DHALDP2_USERMEMVERTICES)))) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            payloadBytes = count * sizeof(NVX_D3D9_DP2_DRAWPRIMITIVE);
            for (i = 0; i < count; ++i) {
                NVX_D3D9_DP2_DRAWPRIMITIVE draw;
                DWORD requiredVertices, sourceOffset, drawBytes;
                DWORD primitiveType;
                DWORD drawOffset = offset + i * sizeof(draw);
                HRESULT hr;
                NvxD3D9CopyMemory(&draw, commands + drawOffset,
                    sizeof(draw));
                if (draw.PrimitiveCount >
                        NVX_D3D9_MAX_TRIANGLES - totalPrimitives) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                totalPrimitives += draw.PrimitiveCount;
                switch (draw.PrimitiveType) {
                case D3DPT_POINTLIST:
                    primitiveType = D3DPT_POINTLIST;
                    requiredVertices = draw.PrimitiveCount;
                    break;
                case D3DPT_LINELIST:
                    primitiveType = D3DPT_LINELIST;
                    requiredVertices = draw.PrimitiveCount * 2U;
                    break;
                case D3DPT_LINESTRIP:
                    primitiveType = D3DPT_LINESTRIP;
                    requiredVertices = draw.PrimitiveCount ?
                        draw.PrimitiveCount + 1U : 0U;
                    break;
                case D3DPT_TRIANGLELIST:
                    primitiveType = D3DPT_TRIANGLELIST;
                    requiredVertices = draw.PrimitiveCount * 3U;
                    break;
                case D3DPT_TRIANGLESTRIP:
                case D3DPT_TRIANGLEFAN:
                    primitiveType = draw.PrimitiveType;
                    requiredVertices = draw.PrimitiveCount ?
                        draw.PrimitiveCount + 2U : 0U;
                    break;
                default:
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                if (draw.VertexStart > vertexCapacity ||
                    requiredVertices >
                        vertexCapacity - draw.VertexStart ||
                    draw.VertexStart > 0xffffffffUL / vertexStride ||
                    requiredVertices > 0xffffffffUL / vertexStride) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                sourceOffset = draw.VertexStart * vertexStride;
                drawBytes = requiredVertices * vertexStride;
                if (sourceOffset > vertexBytes ||
                    drawBytes > vertexBytes - sourceOffset) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                if (draw.PrimitiveCount) {
                    hr = NvxMesa9DrawPrimitive(context->Device,
                        vertexBase + sourceOffset, draw.PrimitiveCount,
                        data->dwVertexType, vertexStride, primitiveType);
                    if (SUCCEEDED(hr))
                        hr = NvxD3D9CopyBack(context);
                    if (FAILED(hr)) {
                        data->dwErrorOffset = data->dwCommandOffset +
                            drawOffset;
                        data->ddrval = hr;
                        goto draw_done;
                    }
                }
            }
        } else if (header->bCommand == NVX_D3D9_DP2OP_DRAWPRIMITIVE2) {
            DWORD i, totalPrimitives = 0;
            if (count > (data->dwCommandLength - offset) /
                    sizeof(NVX_D3D9_DP2_DRAWPRIMITIVE2)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            if (count && (!bufferStreamBound || !vertexBase ||
                    !vertexStride ||
                    (data->dwFlags & D3DHALDP2_USERMEMVERTICES))) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
            }
            payloadBytes = count * sizeof(NVX_D3D9_DP2_DRAWPRIMITIVE2);
            for (i = 0; i < count; ++i) {
                NVX_D3D9_DP2_DRAWPRIMITIVE2 draw;
                DWORD requiredVertices, startVertex, sourceOffset, drawBytes;
                DWORD primitiveType;
                DWORD drawOffset = offset + i * sizeof(draw);
                HRESULT hr;
                NvxD3D9CopyMemory(&draw, commands + drawOffset,
                    sizeof(draw));
                if (draw.PrimitiveCount >
                        NVX_D3D9_MAX_TRIANGLES - totalPrimitives ||
                    draw.FirstVertexOffset % vertexStride) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                totalPrimitives += draw.PrimitiveCount;
                switch (draw.PrimitiveType) {
                case D3DPT_POINTLIST:
                    primitiveType = D3DPT_POINTLIST;
                    requiredVertices = draw.PrimitiveCount;
                    break;
                case D3DPT_LINELIST:
                    primitiveType = D3DPT_LINELIST;
                    requiredVertices = draw.PrimitiveCount * 2U;
                    break;
                case D3DPT_LINESTRIP:
                    primitiveType = D3DPT_LINESTRIP;
                    requiredVertices = draw.PrimitiveCount ?
                        draw.PrimitiveCount + 1U : 0U;
                    break;
                case D3DPT_TRIANGLELIST:
                    primitiveType = D3DPT_TRIANGLELIST;
                    requiredVertices = draw.PrimitiveCount * 3U;
                    break;
                case D3DPT_TRIANGLESTRIP:
                case D3DPT_TRIANGLEFAN:
                    primitiveType = draw.PrimitiveType;
                    requiredVertices = draw.PrimitiveCount ?
                        draw.PrimitiveCount + 2U : 0U;
                    break;
                default:
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                startVertex = draw.FirstVertexOffset / vertexStride;
                if (startVertex > vertexCapacity ||
                    requiredVertices > vertexCapacity - startVertex ||
                    startVertex > 0xffffffffUL / vertexStride ||
                    requiredVertices > 0xffffffffUL / vertexStride) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                sourceOffset = startVertex * vertexStride;
                drawBytes = requiredVertices * vertexStride;
                if (sourceOffset > vertexBytes ||
                    drawBytes > vertexBytes - sourceOffset) {
                    data->dwErrorOffset = data->dwCommandOffset + drawOffset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                if (draw.PrimitiveCount) {
                    hr = NvxMesa9DrawPrimitive(context->Device,
                        vertexBase + sourceOffset, draw.PrimitiveCount,
                        data->dwVertexType, vertexStride, primitiveType);
                    if (SUCCEEDED(hr))
                        hr = NvxD3D9CopyBack(context);
                    if (FAILED(hr)) {
                        data->dwErrorOffset = data->dwCommandOffset +
                            drawOffset;
                        data->ddrval = hr;
                        goto draw_done;
                    }
                }
            }
        } else if (header->bCommand == D3DDP2OP_SETTRANSFORM) {
            const D3DHAL_DP2SETTRANSFORM *transforms =
                (const D3DHAL_DP2SETTRANSFORM *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) /
                    sizeof(*transforms)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = count * sizeof(*transforms);
            for (i = 0; i < count; ++i) {
                HRESULT hr;
                if ((DWORD)transforms[i].xfrmType != 1U &&
                    (DWORD)transforms[i].xfrmType != 2U &&
                    (DWORD)transforms[i].xfrmType != 3U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*transforms);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                hr = NvxMesa9SetTransform(context->Device,
                    (DWORD)transforms[i].xfrmType == 1U ? 256U :
                        (DWORD)transforms[i].xfrmType,
                    &transforms[i].matrix);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*transforms);
                    goto draw_done;
                }
            }
        } else if (header->bCommand == D3DDP2OP_MULTIPLYTRANSFORM) {
            const D3DHAL_DP2MULTIPLYTRANSFORM *transforms =
                (const D3DHAL_DP2MULTIPLYTRANSFORM *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) /
                    sizeof(*transforms)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = count * sizeof(*transforms);
            for (i = 0; i < count; ++i) {
                HRESULT hr;
                if ((DWORD)transforms[i].xfrmType != 1U &&
                    (DWORD)transforms[i].xfrmType != 2U &&
                    (DWORD)transforms[i].xfrmType != 3U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*transforms);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                hr = NvxMesa9MultiplyTransform(context->Device,
                    (DWORD)transforms[i].xfrmType == 1U ? 256U :
                        (DWORD)transforms[i].xfrmType,
                    &transforms[i].matrix);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*transforms);
                    goto draw_done;
                }
            }
        } else if (header->bCommand == NVX_D3DDP2OP_SETCLIPPLANE) {
            const NVX_D3DHAL_DP2SETCLIPPLANE *planes =
                (const NVX_D3DHAL_DP2SETCLIPPLANE *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) / sizeof(*planes)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = count * sizeof(*planes);
            for (i = 0; i < count; ++i) {
                HRESULT hr;
                if (planes[i].dwIndex >= 8U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*planes);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                hr = NvxMesa9SetClipPlane(context->Device,
                    planes[i].dwIndex, planes[i].plane);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*planes);
                    goto draw_done;
                }
            }
        } else if (header->bCommand == D3DDP2OP_ZRANGE) {
            const D3DHAL_DP2ZRANGE *ranges =
                (const D3DHAL_DP2ZRANGE *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) / sizeof(*ranges)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = count * sizeof(*ranges);
            for (i = 0; i < count; ++i) {
                HRESULT hr;
                if (ranges[i].dvMinZ != ranges[i].dvMinZ ||
                    ranges[i].dvMaxZ != ranges[i].dvMaxZ ||
                    ranges[i].dvMinZ < 0.0f || ranges[i].dvMaxZ > 1.0f ||
                    ranges[i].dvMinZ > ranges[i].dvMaxZ) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*ranges);
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                hr = NvxMesa9SetDepthRange(context->Device,
                    ranges[i].dvMinZ, ranges[i].dvMaxZ);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*ranges);
                    data->ddrval = hr;
                    goto draw_done;
                }
            }
        } else if (header->bCommand == NVX_D3DDP2OP_SETSCISSORRECT) {
            RECT rect;
            HRESULT hr;
            if (count != 1U || sizeof(rect) >
                    data->dwCommandLength - offset) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            rect.left = ((const RECT *)payload)->left;
            rect.top = ((const RECT *)payload)->top;
            rect.right = ((const RECT *)payload)->right;
            rect.bottom = ((const RECT *)payload)->bottom;
            if (rect.left > rect.right || rect.top > rect.bottom) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            hr = NvxMesa9SetScissorRect(context->Device, &rect);
            if (FAILED(hr)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = hr;
                goto draw_done;
            }
            payloadBytes = sizeof(rect);
        } else if (header->bCommand == D3DDP2OP_SETMATERIAL) {
            DWORD i;
            if (count > (data->dwCommandLength - offset) /
                    sizeof(D3DHAL_DP2SETMATERIAL)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            for (i = 0; i < count; ++i) {
                HRESULT hr = NvxMesa9SetMaterial(context->Device,
                    &((const D3DHAL_DP2SETMATERIAL *)payload)[i]);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(D3DHAL_DP2SETMATERIAL);
                    data->ddrval = hr;
                    goto draw_done;
                }
            }
            payloadBytes = count * sizeof(D3DHAL_DP2SETMATERIAL);
        } else if (header->bCommand == D3DDP2OP_SETLIGHT) {
            DWORD cursor = offset, i;
            for (i = 0; i < count; ++i) {
                D3DHAL_DP2SETLIGHT light;
                const void *lightData = NULL;
                HRESULT hr;
                if (sizeof(light) > data->dwCommandLength - cursor) {
                    data->dwErrorOffset = data->dwCommandOffset + cursor;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                NvxD3D9CopyMemory(&light, commands + cursor, sizeof(light));
                cursor += sizeof(light);
                if (light.dwDataType == D3DHAL_SETLIGHT_DATA) {
                    if (sizeof(D3DLIGHT7) > data->dwCommandLength - cursor) {
                        data->dwErrorOffset = data->dwCommandOffset + cursor;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto draw_done;
                    }
                    lightData = commands + cursor;
                    cursor += sizeof(D3DLIGHT7);
                }
                if (light.dwIndex >= 8U || light.dwDataType >
                        D3DHAL_SETLIGHT_DATA) {
                    data->dwErrorOffset = data->dwCommandOffset + cursor -
                        sizeof(light);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                hr = NvxMesa9SetLight(context->Device, light.dwIndex,
                    light.dwDataType, lightData);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + cursor -
                        sizeof(light) - (lightData ? sizeof(D3DLIGHT7) : 0U);
                    data->ddrval = hr;
                    goto draw_done;
                }
            }
            payloadBytes = cursor - offset;
        } else if (header->bCommand == D3DDP2OP_CREATELIGHT) {
            const D3DHAL_DP2CREATELIGHT *lights =
                (const D3DHAL_DP2CREATELIGHT *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) / sizeof(*lights)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            for (i = 0; i < count; ++i) {
                if (lights[i].dwIndex >= 8U) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*lights);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
            }
            payloadBytes = count * sizeof(*lights);
        } else if (header->bCommand == D3DDP2OP_CLEAR) {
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
                goto draw_done;
            }
            if ((clear->dwFlags & ~(NVX_D3DCLEAR_TARGET | 2UL)) ||
                ((clear->dwFlags & 2UL) && !context->HasDepth)) {
                data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
                data->ddrval = DDERR_UNSUPPORTED;
                goto draw_done;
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
                goto draw_done;
            }
            payloadBytes = sizeof(*clear) - sizeof(RECT) + count * sizeof(RECT);
        } else if (header->bCommand == D3DDP2OP_RENDERSTATE) {
            const D3DHAL_DP2RENDERSTATE *states =
                (const D3DHAL_DP2RENDERSTATE *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) / sizeof(*states)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            for (i = 0; i < count; ++i) {
                if (states[i].RenderState == 7UL &&
                    states[i].dwState != 0UL && !context->HasDepth) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*states);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                HRESULT hr = NvxMesa9SetRenderState(context->Device,
                    (DWORD)states[i].RenderState, states[i].dwState);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*states);
                    data->ddrval = hr;
                    goto draw_done;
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
                goto draw_done;
            }
            for (i = 0; i < count; ++i) {
                HRESULT hr;
                if (states[i].wStage != 0U) {
                    data->ddrval = DDERR_UNSUPPORTED;
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*states);
                    goto draw_done;
                }
                if (states[i].TSState == D3DTSS_TEXTUREMAP) {
                    NVX_MESA9_TEXTURE *texture = NULL;
                    DWORD slot;
                    for (slot = 0; states[i].dwValue &&
                         slot < NVX_D3D9_CONTEXT_TEXTURES; ++slot)
                        if (context->Textures[slot].Handle == states[i].dwValue)
                            texture = context->Textures[slot].Texture;
                    if (states[i].dwValue && !texture) {
                        data->ddrval = DDERR_INVALIDPARAMS;
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            i * sizeof(*states);
                        goto draw_done;
                    }
                    hr = NvxMesa9SetTexture(context->Device,
                        states[i].wStage, texture);
                    if (SUCCEEDED(hr) && states[i].wStage == 0)
                        context->BoundTextureHandle = states[i].dwValue;
                } else {
                    hr = NvxMesa9SetTextureStageState(context->Device,
                        states[i].wStage, states[i].TSState, states[i].dwValue);
                }
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*states);
                    data->ddrval = hr;
                    goto draw_done;
                }
            }
            payloadBytes = count * sizeof(*states);
        } else if (header->bCommand == D3DDP2OP_SETTEXLOD) {
            const D3DHAL_DP2SETTEXLOD *lods =
                (const D3DHAL_DP2SETTEXLOD *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) / sizeof(*lods)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            for (i = 0; i < count; ++i) {
                LPDDRAWI_DDRAWSURFACE_LCL texture = NvxD3D9FindSurface(
                    context->DirectDraw, lods[i].dwDDSurface);
                if (lods[i].dwLOD != 0 || !texture ||
                    !(texture->ddsCaps.dwCaps & DDSCAPS_TEXTURE) ||
                    (texture->ddsCaps.dwCaps &
                        (DDSCAPS_MIPMAP | DDSCAPS_COMPLEX))) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*lods);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
            }
            payloadBytes = count * sizeof(*lods);
        } else if (header->bCommand == D3DDP2OP_TEXBLT) {
            const D3DHAL_DP2TEXBLT *blts =
                (const D3DHAL_DP2TEXBLT *)payload;
            DWORD i;
            if (count > (data->dwCommandLength - offset) / sizeof(*blts)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            for (i = 0; i < count; ++i) {
                LPDDRAWI_DDRAWSURFACE_LCL src = NvxD3D9FindSurface(
                    context->DirectDraw, blts[i].dwDDSrcSurface);
                LPDDRAWI_DDRAWSURFACE_LCL dst = NvxD3D9FindSurface(
                    context->DirectDraw, blts[i].dwDDDestSurface);
                DWORD sw, sh, sbpp, sf, dw, dh, dbpp, df, slot;
                LONG spitch, dpitch;
                NVX_MESA9_TEXTURE *created = NULL;
                HRESULT hr;
                if (!src || !dst || !src->lpGbl || !dst->lpGbl ||
                    !(src->ddsCaps.dwCaps & DDSCAPS_TEXTURE) ||
                    !(dst->ddsCaps.dwCaps & DDSCAPS_TEXTURE) ||
                    !(src->ddsCaps.dwCaps & DDSCAPS_SYSTEMMEMORY) ||
                    ((src->ddsCaps.dwCaps | dst->ddsCaps.dwCaps) &
                        (DDSCAPS_MIPMAP | DDSCAPS_COMPLEX)) ||
                    !NvxD3D9SurfaceInfo(src, &sw, &sh, &sbpp, &spitch, &sf) ||
                    !NvxD3D9SurfaceInfo(dst, &dw, &dh, &dbpp, &dpitch, &df) ||
                    sw != dw || sh != dh || sbpp != dbpp || sf != df ||
                    blts[i].pDest.x || blts[i].pDest.y || blts[i].dwFlags ||
                    blts[i].rSrc.left || blts[i].rSrc.top ||
                    blts[i].rSrc.right != (LONG)sw ||
                    blts[i].rSrc.bottom != (LONG)sh ||
                    (DWORD)spitch > NVX_D3D9_MAX_TEXTURE_BYTES / sh) {
                    data->ddrval = DDERR_UNSUPPORTED;
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*blts);
                    goto draw_done;
                }
                for (slot = 0; slot < NVX_D3D9_CONTEXT_TEXTURES; ++slot)
                    if (context->Textures[slot].Texture &&
                        context->Textures[slot].Handle ==
                            blts[i].dwDDDestSurface)
                        break;
                if (slot == NVX_D3D9_CONTEXT_TEXTURES)
                    for (slot = 0; slot < NVX_D3D9_CONTEXT_TEXTURES; ++slot)
                        if (!context->Textures[slot].Texture)
                            break;
                if (slot == NVX_D3D9_CONTEXT_TEXTURES) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    goto draw_done;
                }
                hr = NvxMesa9CreateTexture(context->Device, dw, dh, df,
                    (const BYTE *)(ULONG_PTR)src->lpGbl->fpVidMem,
                    (DWORD)spitch, &created);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*blts);
                    goto draw_done;
                }
                if (context->Textures[slot].Texture &&
                    context->BoundTextureHandle ==
                        blts[i].dwDDDestSurface) {
                    hr = NvxMesa9SetTexture(context->Device, 0, created);
                    if (FAILED(hr)) {
                        NvxMesa9DestroyTexture(created);
                        data->ddrval = hr;
                        data->dwErrorOffset = data->dwCommandOffset + offset +
                            i * sizeof(*blts);
                        goto draw_done;
                    }
                }
                if (context->Textures[slot].Texture)
                    NvxMesa9DestroyTexture(context->Textures[slot].Texture);
                context->Textures[slot].Handle = blts[i].dwDDDestSurface;
                context->Textures[slot].Texture = created;
            }
            payloadBytes = count * sizeof(*blts);
        } else if (header->bCommand == D3DDP2OP_VIEWPORTINFO) {
            const D3DHAL_DP2VIEWPORTINFO *viewport =
                (const D3DHAL_DP2VIEWPORTINFO *)payload;
            HRESULT hr;
            if (sizeof(*viewport) > data->dwCommandLength - offset ||
                !viewport->dwWidth || !viewport->dwHeight ||
                viewport->dwX > context->Width ||
                viewport->dwY > context->Height ||
                viewport->dwWidth > context->Width - viewport->dwX ||
                viewport->dwHeight > context->Height - viewport->dwY) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            hr = NvxMesa9SetViewport(context->Device, viewport->dwX,
                viewport->dwY, viewport->dwWidth, viewport->dwHeight);
            if (FAILED(hr)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = hr;
                goto draw_done;
            }
            payloadBytes = sizeof(*viewport);
        } else if (header->bCommand == D3DDP2OP_POINTS) {
            const D3DHAL_DP2POINTS *batches =
                (const D3DHAL_DP2POINTS *)payload;
            DWORD i;
            HRESULT hr;
            if (count > NVX_D3D9_MAX_TRIANGLES ||
                count > (data->dwCommandLength - offset) / sizeof(*batches) ||
                (count && !vertexBase) || !vertexStride) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = count * sizeof(*batches);
            for (i = 0; i < count; ++i) {
                DWORD sourceOffset = (DWORD)batches[i].wVStart * vertexStride;
                DWORD drawBytes = (DWORD)batches[i].wCount * vertexStride;
                if (batches[i].wCount > NVX_D3D9_MAX_TRIANGLES) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*batches);
                    data->ddrval = DDERR_UNSUPPORTED;
                    goto draw_done;
                }
                if (sourceOffset > vertexBytes ||
                    drawBytes > vertexBytes - sourceOffset) {
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*batches);
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                if (!batches[i].wCount)
                    continue;
                hr = NvxMesa9DrawPrimitive(context->Device,
                    vertexBase + sourceOffset, batches[i].wCount,
                    data->dwVertexType, vertexStride, D3DPT_POINTLIST);
                if (SUCCEEDED(hr))
                    hr = NvxD3D9CopyBack(context);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset +
                        i * sizeof(*batches);
                    goto draw_done;
                }
            }
        } else if (header->bCommand == D3DDP2OP_INDEXEDLINELIST) {
            const D3DHAL_DP2INDEXEDLINELIST *indices =
                (const D3DHAL_DP2INDEXEDLINELIST *)payload;
            BYTE *expanded = NULL;
            DWORD i, vertexCount, expandedBytes;
            HRESULT hr;
            if (count > NVX_D3D9_MAX_TRIANGLES || (count && !vertexBase) ||
                !vertexStride || count >
                    (data->dwCommandLength - offset) /
                        sizeof(*indices)) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = count * sizeof(*indices);
            vertexCount = count * 2U;
            if (count) {
                expandedBytes = vertexCount * vertexStride;
                expanded = HeapAlloc(GetProcessHeap(), 0, expandedBytes);
                if (!expanded) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    goto draw_done;
                }
                for (i = 0; i < vertexCount; ++i) {
                    WORD index;
                    DWORD sourceOffset;
                    NvxD3D9CopyMemory(&index,
                        ((const BYTE *)indices) + i * sizeof(index),
                        sizeof(index));
                    sourceOffset = (DWORD)index * vertexStride;
                    if (sourceOffset > vertexBytes ||
                        vertexStride > vertexBytes - sourceOffset) {
                        HeapFree(GetProcessHeap(), 0, expanded);
                        data->dwErrorOffset = data->dwCommandOffset + offset;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto draw_done;
                    }
                    NvxD3D9CopyMemory(expanded + i * vertexStride,
                        vertexBase + sourceOffset, vertexStride);
                }
                hr = NvxMesa9DrawPrimitive(context->Device, expanded, count,
                    data->dwVertexType, vertexStride, D3DPT_LINELIST);
                HeapFree(GetProcessHeap(), 0, expanded);
                if (SUCCEEDED(hr))
                    hr = NvxD3D9CopyBack(context);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    goto draw_done;
                }
            }
        } else if (header->bCommand == D3DDP2OP_INDEXEDLINESTRIP) {
            DWORD lineVertexCount, i;
            WORD baseVertex;
            BYTE *expanded = NULL;
            HRESULT hr = DD_OK;
            if (count > NVX_D3D9_MAX_TRIANGLES ||
                sizeof(WORD) + (count + 1U) * sizeof(WORD) >
                    data->dwCommandLength - offset ||
                (count && !vertexBase) || !vertexStride) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = sizeof(WORD) + (count + 1U) * sizeof(WORD);
            NvxD3D9CopyMemory(&baseVertex, payload, sizeof(baseVertex));
            lineVertexCount = count * 2U;
            if (lineVertexCount) {
                DWORD expandedBytes;
                if (lineVertexCount > ((DWORD)~0U) / vertexStride) {
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                expandedBytes = lineVertexCount * vertexStride;
                expanded = HeapAlloc(GetProcessHeap(), 0, expandedBytes);
                if (!expanded) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    goto draw_done;
                }
                for (i = 0; i < count; ++i) {
                    WORD relative[2];
                    DWORD endpoint;
                    DWORD vertexIndex;
                    NvxD3D9CopyMemory(relative,
                        payload + sizeof(WORD) + i * sizeof(WORD),
                        sizeof(WORD));
                    NvxD3D9CopyMemory(relative + 1,
                        payload + sizeof(WORD) + (i + 1U) * sizeof(WORD),
                        sizeof(WORD));
                    for (endpoint = 0; endpoint < 2U; ++endpoint) {
                        DWORD sourceOffset;
                        vertexIndex = (DWORD)baseVertex + relative[endpoint];
                        sourceOffset = vertexIndex * vertexStride;
                        if (sourceOffset > vertexBytes ||
                            vertexStride > vertexBytes - sourceOffset) {
                            HeapFree(GetProcessHeap(), 0, expanded);
                            data->dwErrorOffset = data->dwCommandOffset + offset;
                            data->ddrval = DDERR_INVALIDPARAMS;
                            goto draw_done;
                        }
                        NvxD3D9CopyMemory(expanded +
                            (i * 2U + endpoint) * vertexStride,
                            vertexBase + sourceOffset, vertexStride);
                    }
                }
                hr = NvxMesa9DrawPrimitive(context->Device, expanded, count,
                    data->dwVertexType, vertexStride, D3DPT_LINELIST);
                HeapFree(GetProcessHeap(), 0, expanded);
                if (SUCCEEDED(hr))
                    hr = NvxD3D9CopyBack(context);
            }
            if (FAILED(hr)) {
                data->dwErrorOffset = data->dwCommandOffset + offset;
                data->ddrval = hr;
                goto draw_done;
            }
        } else if (header->bCommand == D3DDP2OP_LINELIST ||
                   header->bCommand == D3DDP2OP_LINESTRIP) {
            const D3DHAL_DP2LINELIST *line =
                (const D3DHAL_DP2LINELIST *)payload;
            DWORD sourceOffset, drawBytes;
            HRESULT hr;
            if (count > NVX_D3D9_MAX_TRIANGLES || (count && !vertexBase) ||
                !vertexStride ||
                sizeof(*line) > data->dwCommandLength - offset) {
                data->dwErrorOffset = data->dwCommandOffset + offset -
                    sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = sizeof(*line);
            if (count) {
                sourceOffset = (DWORD)line->wVStart * vertexStride;
                drawBytes = (header->bCommand == D3DDP2OP_LINESTRIP ?
                    (count ? count + 1U : 0U) : count * 2U) * vertexStride;
                if (sourceOffset > vertexBytes ||
                    drawBytes > vertexBytes - sourceOffset) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                hr = NvxMesa9DrawPrimitive(context->Device,
                    vertexBase + sourceOffset, count, data->dwVertexType,
                    vertexStride,
                    header->bCommand == D3DDP2OP_LINESTRIP ?
                        D3DPT_LINESTRIP : D3DPT_LINELIST);
                if (SUCCEEDED(hr))
                    hr = NvxD3D9CopyBack(context);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    goto draw_done;
                }
            }
        } else if (header->bCommand == D3DDP2OP_TRIANGLELIST) {
            const D3DHAL_DP2TRIANGLELIST *triangle =
                (const D3DHAL_DP2TRIANGLELIST *)payload;
            BYTE *expanded = NULL;
            DWORD sourceOffset, drawBytes;
            HRESULT hr;
            if (count > NVX_D3D9_MAX_TRIANGLES || (count && !vertexBase) ||
                !vertexStride ||
                sizeof(*triangle) > data->dwCommandLength - offset ||
                (count && vertexBytes < 3U * vertexStride)) {
                data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            payloadBytes = sizeof(*triangle);
            if (count) {
                sourceOffset = (DWORD)triangle->wVStart * vertexStride;
                drawBytes = count * 3U * vertexStride;
                if (sourceOffset > vertexBytes ||
                    drawBytes > vertexBytes - sourceOffset) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                expanded = HeapAlloc(GetProcessHeap(), 0,
                    drawBytes);
                if (!expanded) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    goto draw_done;
                }
                NvxD3D9CopyMemory(expanded, vertexBase + sourceOffset,
                    drawBytes);
                hr = NvxMesa9DrawPrimitive(context->Device, expanded, count,
                    data->dwVertexType, vertexStride, D3DPT_TRIANGLELIST);
                HeapFree(GetProcessHeap(), 0, expanded);
                if (SUCCEEDED(hr))
                    hr = NvxD3D9CopyBack(context);
                if (FAILED(hr)) {
                    data->ddrval = hr;
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    goto draw_done;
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
                !vertexStride ||
                data->dwCommandLength - offset <
                    (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U) ||
                count > (data->dwCommandLength - offset -
                    (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U)) /
                    recordBytes) {
                data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            /* LIST2 adds a start-vertex base; legacy LIST has absolute indices. */
            payloadBytes = (hasBase ? sizeof(D3DHAL_DP2STARTVERTEX) : 0U) +
                count * recordBytes;
            if (count) {
                indices = HeapAlloc(GetProcessHeap(), 0,
                    count * 3U * sizeof(*indices));
                if (!indices) {
                    data->ddrval = DDERR_OUTOFMEMORY;
                    goto draw_done;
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
                            goto draw_done;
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
                        goto draw_done;
                    }
                    indices[i * 3U] = (WORD)(baseVertex + v1);
                    indices[i * 3U + 1U] = (WORD)(baseVertex + v2);
                    indices[i * 3U + 2U] = (WORD)(baseVertex + v3);
                }
                hr = NvxD3D9DrawVertexIndices(context, vertexBase, vertexBytes,
                    indices, count, data->dwVertexType, vertexStride);
                HeapFree(GetProcessHeap(), 0, indices);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = hr;
                    goto draw_done;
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
                !vertexStride) {
                data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
                data->ddrval = count > NVX_D3D9_MAX_TRIANGLES ?
                    DDERR_UNSUPPORTED : DDERR_INVALIDPARAMS;
                goto draw_done;
            }
            if (indexed) {
                /* DP2 indexed strips/fans use one base vertex followed by
                 * wPrimitiveCount + 2 WORD indices, not fixed triplets. */
                recordBytes = sizeof(D3DHAL_DP2STARTVERTEX) +
                    (count + 2U) * sizeof(WORD);
                if (recordBytes > data->dwCommandLength - offset) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
                }
                baseVertex = ((const D3DHAL_DP2STARTVERTEX *)payload)->wVStart;
                indexData = (const WORD *)(payload + sizeof(D3DHAL_DP2STARTVERTEX));
            } else {
                recordBytes = fan ? sizeof(D3DHAL_DP2TRIANGLEFAN) :
                    sizeof(D3DHAL_DP2TRIANGLESTRIP);
                if (recordBytes > data->dwCommandLength - offset) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = DDERR_INVALIDPARAMS;
                    goto draw_done;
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
                    goto draw_done;
                }
                for (i = 0; i < count; ++i) {
                    DWORD a, b, c;
                    if (indexed) {
                        if (fan) {
                            /* The first index is the shared fan vertex. */
                            a = baseVertex + indexData[i + 1U];
                            b = baseVertex + indexData[i + 2U];
                            c = baseVertex + indexData[0];
                        } else {
                            a = baseVertex + indexData[i];
                            b = baseVertex + indexData[i + 1U];
                            c = baseVertex + indexData[i + 2U];
                        }
                        if (!fan && (i & 1U)) {
                            DWORD swap = b;
                            b = c;
                            c = swap;
                        }
                    } else if (fan) {
                        a = baseVertex + i + 1U;
                        b = baseVertex + i + 2U;
                        c = baseVertex;
                    } else if (i & 1U) {
                        a = baseVertex + i;
                        b = baseVertex + i + 2U;
                        c = baseVertex + i + 1U;
                    } else {
                        a = baseVertex + i;
                        b = baseVertex + i + 1U;
                        c = baseVertex + i + 2U;
                    }
                    if (a > 0xffffU || b > 0xffffU || c > 0xffffU) {
                        HeapFree(GetProcessHeap(), 0, indices);
                        data->dwErrorOffset = data->dwCommandOffset + offset;
                        data->ddrval = DDERR_INVALIDPARAMS;
                        goto draw_done;
                    }
                    indices[i * 3U] = (WORD)a;
                    indices[i * 3U + 1U] = (WORD)b;
                    indices[i * 3U + 2U] = (WORD)c;
                }
                hr = NvxD3D9DrawVertexIndices(context, vertexBase, vertexBytes,
                    indices, count, data->dwVertexType, vertexStride);
                HeapFree(GetProcessHeap(), 0, indices);
                if (FAILED(hr)) {
                    data->dwErrorOffset = data->dwCommandOffset + offset;
                    data->ddrval = hr;
                    goto draw_done;
                }
            }
        } else {
            data->dwErrorOffset = data->dwCommandOffset + offset - sizeof(*header);
            data->ddrval = D3DERR_COMMAND_UNPARSED;
            goto draw_done;
        }
        if (payloadBytes > data->dwCommandLength - offset) {
            data->dwErrorOffset = data->dwCommandOffset + offset;
            data->ddrval = DDERR_INVALIDPARAMS;
            goto draw_done;
        }
        offset += payloadBytes;
    }

    if (offset != data->dwCommandLength) {
        data->dwErrorOffset = data->dwCommandOffset + offset;
        data->ddrval = DDERR_INVALIDPARAMS;
    } else {
        data->ddrval = DD_OK;
    }
    draw_done:
    NvxD3D9ReleaseContextUse(context);
    return DDHAL_DRIVER_HANDLED;
}

static D3DHAL_GLOBALDRIVERDATA g_D3DGlobal;
static D3DHAL_CALLBACKS g_D3DCallbacks;

static DWORD WINAPI NvxD3D9ValidateTextureStageState(
    LPD3DHAL_VALIDATETEXTURESTAGESTATEDATA opaque)
{
    NVX_D3D9_VALIDATE_TSS_DATA *data =
        (NVX_D3D9_VALIDATE_TSS_DATA *)opaque;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->PassCount = 0;
    {
        PNVX_D3D9_CONTEXT context = NvxD3D9AcquireContext(data->Context,
            NULL);
        data->Result = context ? NvxMesa9ValidateDevice(context->Device,
            &data->PassCount) : DDERR_WASSTILLDRAWING;
        if (context) {
            if (FAILED(data->Result))
                data->PassCount = 0;
            NvxD3D9ReleaseContextUse(context);
        }
    }
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9GetDriverInfo2(LPDDHAL_GETDRIVERINFODATA data)
{
    NVX_D3D9_GDI2 *request;
    DWORD copyBytes;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    if (!data->lpvData) {
        data->dwActualSize = 0;
        data->ddRVal = DDERR_INVALIDPARAMS;
        return DDHAL_DRIVER_HANDLED;
    }

    request = (NVX_D3D9_GDI2 *)data->lpvData;
    if (request->Magic != NVX_D3DGDI2_MAGIC) {
        /* GUID_GetDriverInfo2 aliases GUID_DDStereoMode. */
        data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
        data->dwActualSize = 0;
        return DDHAL_DRIVER_HANDLED;
    }

    if (request->Type == NVX_D3DGDI2_TYPE_DXVERSION) {
        NVX_D3D9_DXVERSION version;
        if (request->ExpectedSize < sizeof(version)) {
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
        if (request->ExpectedSize < sizeof(caps)) {
            data->dwActualSize = sizeof(caps);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9ZeroMemory(&caps, sizeof(caps));
        caps.DeviceType = 1UL; /* D3DDEVTYPE_HAL */
        caps.AdapterOrdinal = 0;
        caps.Caps2 = NVX_D3DCAPS2_CANRENDERWINDOWED;
        caps.PresentationIntervals = NVX_D3DPRESENT_INTERVAL_IMMEDIATE |
            NVX_D3DPRESENT_INTERVAL_ONE;
        caps.DevCaps = NVX_D3DDEVCAPS_DRAWPRIMITIVES2 |
            NVX_D3DDEVCAPS_FLOATTLVERTEX |
            NVX_D3DDEVCAPS_TEXTURESYSTEMMEMORY |
            D3DDEVCAPS_HWTRANSFORMANDLIGHT;
        caps.PrimitiveMiscCaps = NVX_D3DPMISCCAPS_CULLNONE |
            NVX_D3DPMISCCAPS_CULLCW | NVX_D3DPMISCCAPS_CULLCCW |
            D3DPMISCCAPS_COLORWRITEENABLE;
        caps.LineCaps = 0x0000001fUL;
        /* D3DCAPS8 raster bits: DITHER | ZTEST | FOGVERTEX |
         * FOGTABLE | FOGRANGE. DX9-only bits are returned below. */
        caps.RasterCaps = NVX_D3D9_CAPS8_RASTER_FIXED;
        caps.ZCmpCaps = 0x000000ffUL; /* all depth comparisons */
        caps.AlphaCmpCaps = 0x000000ffUL;
        caps.SrcBlendCaps = 0x0000003fUL;
        caps.DestBlendCaps = 0x0000003fUL;
        caps.ShadeCaps = NVX_D3DPSHADECAPS_COLORGOURAUDRGB |
            0x00004000UL; /* ALPHAGOURAUDBLEND */
        caps.TextureCaps = NVX_D3DCAPS8_TEX_PERSPECTIVE |
            NVX_D3DCAPS8_TEX_POW2 | 0x00000004UL; /* ALPHA */
        caps.TextureFilterCaps = NVX_D3DCAPS8_FILTER_MIN_POINT |
            NVX_D3DCAPS8_FILTER_MIN_LINEAR |
            NVX_D3DCAPS8_FILTER_MAG_POINT |
            NVX_D3DCAPS8_FILTER_MAG_LINEAR;
        caps.TextureAddressCaps = NVX_D3DCAPS8_ADDRESS_WRAP |
            NVX_D3DCAPS8_ADDRESS_CLAMP;
        /* The upload path bounds a pitched texture image to 16 MiB. */
        caps.MaxTextureWidth = 2048;
        caps.MaxTextureHeight = 2048;
        caps.MaxTextureRepeat = 8192;
        caps.MaxTextureAspectRatio = 2048;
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
        caps.MaxPrimitiveCount = NVX_D3D9_MAX_TRIANGLES;
        caps.MaxVertexIndex = 0xffffUL;
        caps.MaxStreams = 1;
        caps.MaxStreamStride = NVX_D3D9_LEGACY_MAX_VERTEX_STRIDE;
        copyBytes = sizeof(caps);
        NvxD3D9CopyMemory(data->lpvData, &caps, copyBytes);
        data->dwActualSize = copyBytes;
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (request->Type == NVX_D3DGDI2_TYPE_GETD3DCAPS9) {
        NVX_D3DCAPS9 caps;
        if (request->ExpectedSize < sizeof(caps)) {
            data->dwActualSize = sizeof(caps);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9ZeroMemory(&caps, sizeof(caps));
        caps.DeviceType = 1UL; /* D3DDEVTYPE_HAL */
        caps.Caps2 = NVX_D3DCAPS2_CANRENDERWINDOWED;
        caps.PresentationIntervals = NVX_D3DPRESENT_INTERVAL_IMMEDIATE |
            NVX_D3DPRESENT_INTERVAL_ONE;
        caps.DevCaps = NVX_D3DDEVCAPS_FLOATTLVERTEX |
            NVX_D3DDEVCAPS_DRAWPRIMITIVES2 |
            NVX_D3DDEVCAPS_TEXTURESYSTEMMEMORY | 0x00080000UL |
            D3DDEVCAPS_HWTRANSFORMANDLIGHT;
        caps.PrimitiveMiscCaps = NVX_D3DPMISCCAPS_CULLNONE |
            NVX_D3DPMISCCAPS_CULLCW | NVX_D3DPMISCCAPS_CULLCCW |
            D3DPMISCCAPS_COLORWRITEENABLE;
        caps.LineCaps = 0x0000001fUL;
        /* TEXTURE | ZTEST | BLEND | ALPHACMP | FOG */
        caps.RasterCaps = NVX_D3D9_CAPS9_RASTER_FIXED;
        /* DITHER | ZTEST | FOGVERTEX | FOGTABLE | FOGRANGE |
         * SCISSORTEST | SLOPESCALEDEPTHBIAS | DEPTHBIAS */
        caps.ZCmpCaps = 0x000000ffUL; /* all depth comparisons */
        caps.AlphaCmpCaps = 0x000000ffUL;
        caps.SrcBlendCaps = 0x0000003fUL;
        caps.DestBlendCaps = 0x0000003fUL;
        caps.ShadeCaps = NVX_D3DPSHADECAPS_COLORGOURAUDRGB |
            0x00004000UL; /* ALPHAGOURAUDBLEND */
        caps.TextureCaps = NVX_D3DCAPS8_TEX_PERSPECTIVE |
            NVX_D3DCAPS8_TEX_POW2 | 0x00000004UL;
        caps.TextureFilterCaps = NVX_D3DCAPS8_FILTER_MIN_POINT |
            NVX_D3DCAPS8_FILTER_MIN_LINEAR |
            NVX_D3DCAPS8_FILTER_MAG_POINT |
            NVX_D3DCAPS8_FILTER_MAG_LINEAR;
        caps.TextureAddressCaps = NVX_D3DCAPS8_ADDRESS_WRAP |
            NVX_D3DCAPS8_ADDRESS_CLAMP;
        caps.MaxTextureWidth = 2048;
        caps.MaxTextureHeight = 2048;
        caps.MaxTextureRepeat = 8192;
        caps.MaxTextureAspectRatio = 2048;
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
        caps.MaxPrimitiveCount = NVX_D3D9_MAX_TRIANGLES;
        caps.NumSimultaneousRTs = 1;
        caps.MaxVertexIndex = 0xffffUL;
        caps.MaxStreams = 1;
        caps.MaxStreamStride = NVX_D3D9_LEGACY_MAX_VERTEX_STRIDE;
        copyBytes = sizeof(caps);
        NvxD3D9CopyMemory(data->lpvData, &caps, copyBytes);
        data->dwActualSize = copyBytes;
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (request->Type == NVX_D3DGDI2_TYPE_GETDDIVERSION) {
        NVX_DD_GETDDIVERSIONDATA *version =
            (NVX_DD_GETDDIVERSIONDATA *)request;
        if (request->ExpectedSize < sizeof(*version)) {
            data->dwActualSize = sizeof(*version);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        version->DDIVersion = version->DXVersion >= 9UL ?
            NVX_DX9_DDI_VERSION : (version->DXVersion >= 8UL ? 3UL : 0UL);
        data->dwActualSize = sizeof(*version);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (request->Type == NVX_D3DGDI2_TYPE_GETEXTENDEDMODECOUNT) {
        NVX_DD_GETEXTENDEDMODECOUNTDATA *modes =
            (NVX_DD_GETEXTENDEDMODECOUNTDATA *)request;
        if (request->ExpectedSize < sizeof(*modes)) {
            data->dwActualSize = sizeof(*modes);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        modes->ModeCount = 0;
        data->dwActualSize = sizeof(*modes);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (request->Type == NVX_D3DGDI2_TYPE_GETFORMATCOUNT) {
        NVX_DD_GETFORMATCOUNTDATA *formats =
            (NVX_DD_GETFORMATCOUNTDATA *)request;
        if (request->ExpectedSize < sizeof(*formats)) {
            data->dwActualSize = sizeof(*formats);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        formats->FormatCount = 3;
        formats->Reserved = 0;
        data->dwActualSize = sizeof(*formats);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (request->Type == NVX_D3DGDI2_TYPE_GETFORMAT) {
        NVX_DD_GETFORMATDATA *format = (NVX_DD_GETFORMATDATA *)request;
        DDPIXELFORMAT pixel;
        if (request->ExpectedSize < sizeof(*format)) {
            data->dwActualSize = sizeof(*format);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        if (format->FormatIndex > 2UL) {
            data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
            data->dwActualSize = 0;
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9ZeroMemory(&pixel, sizeof(pixel));
        pixel.dwSize = sizeof(pixel);
        pixel.dwFlags = DDPF_RGB;
        if (format->FormatIndex == 0UL) {
            pixel.dwRGBBitCount = 16UL;
            pixel.dwRBitMask = 0xf800UL;
            pixel.dwGBitMask = 0x07e0UL;
            pixel.dwBBitMask = 0x001fUL;
        } else if (format->FormatIndex == 1UL) {
            pixel.dwRGBBitCount = 32UL;
            pixel.dwRBitMask = 0x00ff0000UL;
            pixel.dwGBitMask = 0x0000ff00UL;
            pixel.dwBBitMask = 0x000000ffUL;
        } else {
            pixel.dwFlags |= DDPF_ALPHAPIXELS;
            pixel.dwRGBBitCount = 32UL;
            pixel.dwRBitMask = 0x00ff0000UL;
            pixel.dwGBitMask = 0x0000ff00UL;
            pixel.dwBBitMask = 0x000000ffUL;
            pixel.dwRGBAlphaBitMask = 0xff000000UL;
        }
        format->Format = pixel;
        data->dwActualSize = sizeof(*format);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
    data->dwActualSize = 0;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI NvxD3D9GetDriverInfo(LPDDHAL_GETDRIVERINFODATA data)
{
    NVX_D3D9_TRACE_EVENT(3, 32, "NVX-D3D9: GetDriverInfo entered\r\n");
    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
#if defined(NVX_WIN98_D3D9_TRACE) && NVX_WIN98_D3D9_TRACE
    NvxD3D9TraceDriverInfo(data->guidInfo.Data1, data->dwExpectedSize);
#endif

    if (NvxD3D9GuidEqual(&data->guidInfo, &g_GuidGetDriverInfo2))
        return NvxD3D9GetDriverInfo2(data);

    if (NvxD3D9GuidEqual(&data->guidInfo,
            &g_GuidMiscellaneous2Callbacks)) {
        DDHAL_DDMISCELLANEOUS2CALLBACKS callbacks;
        if (data->dwExpectedSize < sizeof(callbacks)) {
            data->dwActualSize = sizeof(callbacks);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        if (!data->lpvData) {
            data->dwActualSize = sizeof(callbacks);
            data->ddRVal = DDERR_INVALIDPARAMS;
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.dwSize = sizeof(callbacks);
        callbacks.dwFlags = NVX_DDHAL_MISC2_CB32_CREATESURFACEEX;
        callbacks.CreateSurfaceEx = NvxD3D9CreateSurfaceEx;
        NvxD3D9CopyMemory(data->lpvData, &callbacks, sizeof(callbacks));
        data->dwActualSize = sizeof(callbacks);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (NvxD3D9GuidEqual(&data->guidInfo, &g_GuidD3DExtendedCaps)) {
        D3DHAL_D3DEXTENDEDCAPS caps;
        NvxD3D9ZeroMemory(&caps, sizeof(caps));
        caps.dwSize = sizeof(caps);
        caps.dwMinTextureWidth = 1;
        caps.dwMaxTextureWidth = 2048;
        caps.dwMinTextureHeight = 1;
        caps.dwMaxTextureHeight = 2048;
        caps.dwMaxTextureRepeat = 8192;
        caps.dwMaxTextureAspectRatio = 2048;
        caps.dwFVFCaps = 1;
        caps.dwTextureOpCaps = NVX_D3D9_TEXOP_FIXED;
        caps.wMaxTextureBlendStages = 1;
        caps.wMaxSimultaneousTextures = 1;
        if (data->dwExpectedSize < sizeof(caps)) {
            data->dwActualSize = sizeof(caps);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        if (!data->lpvData) {
            data->dwActualSize = sizeof(caps);
            data->ddRVal = DDERR_INVALIDPARAMS;
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9CopyMemory(data->lpvData, &caps, sizeof(caps));
        data->dwActualSize = sizeof(caps);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (NvxD3D9GuidEqual(&data->guidInfo, &g_GuidD3DCallbacks2)) {
        D3DHAL_CALLBACKS2 callbacks;
        if (data->dwExpectedSize < sizeof(callbacks)) {
            data->dwActualSize = sizeof(callbacks);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        if (!data->lpvData) {
            data->dwActualSize = sizeof(callbacks);
            data->ddRVal = DDERR_INVALIDPARAMS;
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.dwSize = sizeof(callbacks);
        callbacks.dwFlags = NVX_D3DHAL2_CB32_SETRENDERTARGET;
        callbacks.SetRenderTarget = NvxD3D9SetRenderTarget;
        NvxD3D9CopyMemory(data->lpvData, &callbacks, sizeof(callbacks));
        data->dwActualSize = sizeof(callbacks);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    if (NvxD3D9GuidEqual(&data->guidInfo, &g_GuidD3DCallbacks3)) {
        D3DHAL_CALLBACKS3 callbacks;
        if (data->dwExpectedSize < sizeof(callbacks)) {
            data->dwActualSize = sizeof(callbacks);
            data->ddRVal = DDERR_MOREDATA;
            return DDHAL_DRIVER_HANDLED;
        }
        if (!data->lpvData) {
            data->dwActualSize = sizeof(callbacks);
            data->ddRVal = DDERR_INVALIDPARAMS;
            return DDHAL_DRIVER_HANDLED;
        }
        NvxD3D9ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.dwSize = sizeof(callbacks);
        callbacks.dwFlags = NVX_D3DHAL3_CB32_VALIDATETEXTURESTAGESTATE |
            NVX_D3DHAL3_CB32_DRAWPRIMITIVES2;
        callbacks.ValidateTextureStageState =
            (LPD3DHAL_VALIDATETEXTURESTAGESTATECB)
                NvxD3D9ValidateTextureStageState;
        callbacks.DrawPrimitives2 = NvxD3D9DrawPrimitives2;
        NvxD3D9CopyMemory(data->lpvData, &callbacks, sizeof(callbacks));
        data->dwActualSize = sizeof(callbacks);
        data->ddRVal = DD_OK;
        return DDHAL_DRIVER_HANDLED;
    }

    data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
    return DDHAL_DRIVER_HANDLED;
}

DWORD WINAPI DriverInit(DWORD sharedContext)
{
    WVBDD *shared = (WVBDD *)(ULONG_PTR)sharedContext;
    NVX_D3D9_TRACE_EVENT(4, 4, "NVX-D3D9: DriverInit entered\r\n");
    if (!shared || shared->size != sizeof(*shared) || shared->version != WD_VERSION)
        return 0;

    {
        NVX_MESA9_API *probe = NvxMesa9Create();
        if (!probe) {
            NVX_D3D9_TRACE_EVENT(7, 4,
                "NVX-D3D9: Mesa bridge probe failed\r\n");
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
        D3DDD_TRICAPS | D3DDD_DEVICERENDERBITDEPTH |
        D3DDD_DEVICEZBUFFERBITDEPTH | D3DDD_MAXVERTEXCOUNT |
        D3DDD_TRANSFORMCAPS | D3DDD_LIGHTINGCAPS;
    g_D3DGlobal.hwCaps.dcmColorModel = D3DCOLOR_RGB;
    /* Textures are system-memory, one-stage RGB565/XRGB8888/A8R8G8B8 and
     * uploaded through the bounded full-surface DP2 TEXBLT path. */
    g_D3DGlobal.hwCaps.dwDevCaps = D3DDEVCAPS_HWRASTERIZATION |
        D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_FLOATTLVERTEX |
        NVX_D3DDEVCAPS_TEXTURESYSTEMMEMORY |
        D3DDEVCAPS_HWTRANSFORMANDLIGHT;
    g_D3DGlobal.hwCaps.dtcTransformCaps.dwSize = sizeof(D3DTRANSFORMCAPS);
    g_D3DGlobal.hwCaps.dlcLightingCaps.dwSize = sizeof(D3DLIGHTINGCAPS);
    g_D3DGlobal.hwCaps.dtcTransformCaps.dwCaps = D3DTRANSFORMCAPS_CLIP;
    g_D3DGlobal.hwCaps.dlcLightingCaps.dwCaps = D3DLIGHTCAPS_POINT |
        D3DLIGHTCAPS_SPOT | D3DLIGHTCAPS_DIRECTIONAL;
    g_D3DGlobal.hwCaps.dlcLightingCaps.dwLightingModel = D3DLIGHTINGMODEL_RGB;
    g_D3DGlobal.hwCaps.dlcLightingCaps.dwNumLights = 8;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwSize = sizeof(D3DPRIMCAPS);
    /* Advertise the diffuse triangle and bounded one-stage texture paths;
     * depth testing is limited to a matching D16 attachment and shaders stay
     * disabled. */
    g_D3DGlobal.hwCaps.dpcTriCaps.dwMiscCaps = D3DPMISCCAPS_CULLNONE |
        D3DPMISCCAPS_CULLCW | D3DPMISCCAPS_CULLCCW |
        D3DPMISCCAPS_COLORWRITEENABLE;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwRasterCaps = 0x00000010UL;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwRasterCaps |=
        0x00000080UL | 0x00000100UL | 0x00010000UL |
        0x01000000UL | 0x02000000UL | 0x04000000UL | 0x00000001UL;
    /* FOGVERTEX | FOGTABLE | FOGRANGE | SLOPESCALEDEPTHBIAS | DEPTHBIAS */
    g_D3DGlobal.hwCaps.dpcTriCaps.dwZCmpCaps = 0x000000ffUL;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwAlphaCmpCaps = 0x000000ffUL;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwSrcBlendCaps = 0x0000003fUL;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwDestBlendCaps = 0x0000003fUL;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwShadeCaps =
        D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwTextureCaps =
        NVX_D3DCAPS8_TEX_PERSPECTIVE | NVX_D3DCAPS8_TEX_POW2 |
        D3DPTEXTURECAPS_ALPHA;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwTextureFilterCaps =
        NVX_D3DCAPS8_FILTER_MIN_POINT | NVX_D3DCAPS8_FILTER_MIN_LINEAR |
        NVX_D3DCAPS8_FILTER_MAG_POINT | NVX_D3DCAPS8_FILTER_MAG_LINEAR;
    g_D3DGlobal.hwCaps.dpcTriCaps.dwTextureAddressCaps =
        NVX_D3DCAPS8_ADDRESS_WRAP | NVX_D3DCAPS8_ADDRESS_CLAMP;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwSize = sizeof(D3DPRIMCAPS);
    g_D3DGlobal.hwCaps.dpcLineCaps.dwMiscCaps =
        D3DPMISCCAPS_COLORWRITEENABLE;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwRasterCaps =
        0x00000010UL | 0x00000080UL | 0x00000100UL | 0x00010000UL |
        0x01000000UL | 0x02000000UL | 0x04000000UL | 0x00000001UL;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwZCmpCaps = 0x000000ffUL;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwAlphaCmpCaps = 0x000000ffUL;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwSrcBlendCaps = 0x0000003fUL;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwDestBlendCaps = 0x0000003fUL;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwShadeCaps =
        D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_ALPHAGOURAUDBLEND;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwTextureCaps =
        NVX_D3DCAPS8_TEX_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwTextureFilterCaps =
        NVX_D3DCAPS8_FILTER_MIN_POINT | NVX_D3DCAPS8_FILTER_MIN_LINEAR |
        NVX_D3DCAPS8_FILTER_MAG_POINT | NVX_D3DCAPS8_FILTER_MAG_LINEAR;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwTextureBlendCaps =
        D3DPTBLENDCAPS_MODULATE | D3DPTBLENDCAPS_COPY;
    g_D3DGlobal.hwCaps.dpcLineCaps.dwTextureAddressCaps =
        NVX_D3DCAPS8_ADDRESS_WRAP | NVX_D3DCAPS8_ADDRESS_CLAMP;
    g_D3DGlobal.hwCaps.dwDeviceRenderBitDepth = DDBD_16 | DDBD_32;
    g_D3DGlobal.hwCaps.dwDeviceZBufferBitDepth = DDBD_16;
    g_D3DGlobal.hwCaps.dwMaxVertexCount = NVX_D3D9_MAX_TRIANGLES * 3U;
    NvxD3D9InitTextureFormats();
    g_D3DGlobal.dwNumTextureFormats = 3;
    g_D3DGlobal.lpTextureFormats = g_D3D9TextureFormats;

    NvxD3D9ZeroMemory(&g_D3DCallbacks, sizeof(g_D3DCallbacks));
    g_D3DCallbacks.dwSize = sizeof(g_D3DCallbacks);
    g_D3DCallbacks.ContextCreate = NvxD3D9ContextCreate;
    g_D3DCallbacks.ContextDestroy = NvxD3D9ContextDestroy;
    g_D3DCallbacks.ContextDestroyAll = NvxD3D9ContextDestroyAll;

    shared->d3dglobal = (WD32)(ULONG_PTR)&g_D3DGlobal;
    shared->d3dcb = (WD32)(ULONG_PTR)&g_D3DCallbacks;
    shared->getdriverinfo = (WD32)(ULONG_PTR)NvxD3D9GetDriverInfo;
    shared->d3d_surface_caps = WD_D3D_SURFACE_CAPS_EXPLICIT |
        WD_D3D_SURFACE_TEXTURE;
    NVX_D3D9_TRACE_EVENT(5, 4, "NVX-D3D9: DriverInit registered callbacks\r\n");
    return 1;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)instance;
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH)
        NVX_D3D9_TRACE_EVENT(7, 4,
            "NVX-D3D9: DLL_PROCESS_ATTACH entered\r\n");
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
