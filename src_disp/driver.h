#ifndef _NVX_DISP_DRIVER_H_
#define _NVX_DISP_DRIVER_H_

#include <stdarg.h>
#include <windef.h>
#include <wingdi.h>

/* Fake ddraw structs to satisfy winddi.h */
typedef struct _DD_SURFACE_LOCAL DD_SURFACE_LOCAL, *PDD_SURFACE_LOCAL;
typedef struct _DD_DIRECTDRAW_GLOBAL DD_DIRECTDRAW_GLOBAL, *PDD_DIRECTDRAW_GLOBAL;
typedef struct _DD_CALLBACKS DD_CALLBACKS;
typedef struct _DD_SURFACECALLBACKS DD_SURFACECALLBACKS;
typedef struct _DD_PALETTECALLBACKS DD_PALETTECALLBACKS;
typedef struct _DD_HALINFO DD_HALINFO;
typedef struct _VIDEOMEMORY VIDEOMEMORY;

#include <winddi.h>
#include <winioctl.h>
#include <ntddvdeo.h>
#include "../src_driver/nvx_3d_abi.h"
#include "../src_driver/include/nvx_openrm_rmapi_abi.h"
#include "xddm_d3d9/nvx_xpdm_d3d9_broker.h"


/* Custom Miniport Hardware Acceleration IOCTLs */
#define IOCTL_NVX_ACCEL_COPY             CTL_CODE(FILE_DEVICE_VIDEO, 0x200, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_ACCEL_FILL             CTL_CODE(FILE_DEVICE_VIDEO, 0x201, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_ACCEL_UPLOAD           CTL_CODE(FILE_DEVICE_VIDEO, 0x202, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_SCANOUT_GPU_VA         CTL_CODE(FILE_DEVICE_VIDEO, 0x203, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_DIAGNOSTIC_TRACE       CTL_CODE(FILE_DEVICE_VIDEO, 0x204, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_SCANOUT_READBACK       CTL_CODE(FILE_DEVICE_VIDEO, 0x21C, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_SCANOUT_UPLOAD         CTL_CODE(FILE_DEVICE_VIDEO, 0x21D, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_SCANOUT_UPLOAD_SPANS   CTL_CODE(FILE_DEVICE_VIDEO, 0x240, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_DIAGNOSTIC_STATE       CTL_CODE(FILE_DEVICE_VIDEO, 0x205, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_GET_LOG                CTL_CODE(FILE_DEVICE_VIDEO, 0x206, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_QUERY_CAPS          CTL_CODE(FILE_DEVICE_VIDEO, 0x207, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_ALLOC_BUFFER        CTL_CODE(FILE_DEVICE_VIDEO, 0x208, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_SUBMIT              CTL_CODE(FILE_DEVICE_VIDEO, 0x209, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_WAIT_FENCE          CTL_CODE(FILE_DEVICE_VIDEO, 0x20A, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_FREE_BUFFER         CTL_CODE(FILE_DEVICE_VIDEO, 0x20B, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_UPLOAD_BUFFER       CTL_CODE(FILE_DEVICE_VIDEO, 0x20C, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_READBACK_BUFFER     CTL_CODE(FILE_DEVICE_VIDEO, 0x20D, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_NVC0_CLEAR          CTL_CODE(FILE_DEVICE_VIDEO, 0x20E, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_NVC0_NATIVE_CLEAR   CTL_CODE(FILE_DEVICE_VIDEO, 0x211, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_DOWNLOAD_BUFFER     CTL_CODE(FILE_DEVICE_VIDEO, 0x20F, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_VALIDATE_BATCH     CTL_CODE(FILE_DEVICE_VIDEO, 0x210, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_SUBMIT_BATCH       CTL_CODE(FILE_DEVICE_VIDEO, 0x215, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_CLIENT_OPEN         CTL_CODE(FILE_DEVICE_VIDEO, 0x212, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_CLIENT_CLOSE        CTL_CODE(FILE_DEVICE_VIDEO, 0x213, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_CHANNEL_LEASE       CTL_CODE(FILE_DEVICE_VIDEO, 0x214, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_PRESENT_COPY        CTL_CODE(FILE_DEVICE_VIDEO, 0x216, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_UPLOAD_SPANS         CTL_CODE(FILE_DEVICE_VIDEO, 0x217, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_ACCEL_FILL_RECT        CTL_CODE(FILE_DEVICE_VIDEO, 0x21A, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_ACCEL_FILL_RECTS       CTL_CODE(FILE_DEVICE_VIDEO, 0x21F, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define NVX_ACCEL_FILL_RECTS_MAX         64UL
#define IOCTL_NVX_3D_PRESENT_BATCH        CTL_CODE(FILE_DEVICE_VIDEO, 0x218, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_MAP_BUFFER           CTL_CODE(FILE_DEVICE_VIDEO, 0x219, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_OPEN  CTL_CODE(FILE_DEVICE_VIDEO, 0x250, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_CLOSE CTL_CODE(FILE_DEVICE_VIDEO, 0x251, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_REGISTER CTL_CODE(FILE_DEVICE_VIDEO, 0x252, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_SUBMIT CTL_CODE(FILE_DEVICE_VIDEO, 0x253, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_XPDM_D3D9_BROKER_ACK CTL_CODE(FILE_DEVICE_VIDEO, 0x254, METHOD_BUFFERED, FILE_ANY_ACCESS)
/* NVK-style raw GPFIFO submit / fence wait (NVX_3D_FEATURE_NVK_EXEC). */
#define IOCTL_NVX_3D_NVK_EXEC             CTL_CODE(FILE_DEVICE_VIDEO, 0x260, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_NVK_WAIT             CTL_CODE(FILE_DEVICE_VIDEO, 0x261, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_3D_IMPORT_RM            CTL_CODE(FILE_DEVICE_VIDEO, 0x262, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define IOCTL_NVX_OPENRM_RMAPI            CTL_CODE(FILE_DEVICE_VIDEO, NVX_OPENRM_RMAPI_IOCTL_FUNCTION, METHOD_BUFFERED, FILE_ANY_ACCESS)
#define NVX_ACCEL_UPLOAD_MAX_BYTES       0x0000F000UL
#define NVX_UPLOAD_KIND_COPYBITS         1UL
#define NVX_UPLOAD_KIND_BITBLT           2UL
#define NVX_UPLOAD_KIND_TEXTOUT          3UL
#define NVX_ACCEL_UPLOAD_HEADER_BYTES    16UL

typedef struct _NVX_DIAGNOSTIC_TRACE {
    ULONG Stage;
    ULONG Value0;
    ULONG Value1;
    ULONG Value2;
} NVX_DIAGNOSTIC_TRACE, *PNVX_DIAGNOSTIC_TRACE;
typedef struct _NVX_DIAGNOSTIC_STATE {
    ULONG Flags;
    ULONG NumModes;
    ULONG CurrentModeIndex;
    ULONG MonitorCount;
    ULONG64 GspVramGpuVa;
} NVX_DIAGNOSTIC_STATE, *PNVX_DIAGNOSTIC_STATE;
VOID NvxDispLogEvent(ULONG stage, ULONG value0, ULONG value1, ULONG value2);
VOID NvxDispFlushMiniportLog(HANDLE hDriver);
VOID NvxDispCloseLog(VOID);
BOOL NvxXpD3d9Initialize(VOID);
VOID NvxXpD3d9Shutdown(VOID);
DWORD NvxDispCurrentProcessId(VOID);
BOOL NvxXpD3d9BindProcess(DWORD processId, DHPDEV dhpdev);
BOOL NvxXpD3d9RegisterWorker(DWORD processId, DHPDEV dhpdev);
BOOL NvxXpD3d9SignalWorker(DWORD processId, DHPDEV dhpdev);
VOID NvxXpD3d9UnregisterWorker(DWORD processId, DHPDEV dhpdev);
BOOL NvxXpD3d9BeginBrokerWait(VOID);
BOOL NvxXpD3d9WaitBrokerEvent(ULONG timeoutMs);
VOID NvxXpD3d9EndBrokerWait(VOID);
BOOL NvxXpD3d9BrokerRoundTrip(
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
    DWORD resultCapacity);
DHPDEV NvxXpD3d9LookupProcess(DWORD processId);
VOID NvxXpD3d9UnbindPdev(DHPDEV dhpdev);
/* Diagnostic mode is available for isolating direct BAR1 surface writes. */
#define NVX_SOFTWARE_SCANOUT_DIAGNOSTIC  0

typedef struct _NVX_ACCEL_COPY_PARAMS {
    ULONG64 DstGpuVa;
    ULONG64 SrcGpuVa;
    ULONG   BytesPerLine;
    ULONG   SrcPitch;
    ULONG   DstPitch;
    ULONG   LineCount;
} NVX_ACCEL_COPY_PARAMS, *PNVX_ACCEL_COPY_PARAMS;

typedef struct _NVX_ACCEL_FILL_PARAMS {
    ULONG64 DstGpuVa;
    ULONG   Color;
    ULONG   Bytes;
} NVX_ACCEL_FILL_PARAMS, *PNVX_ACCEL_FILL_PARAMS;

/* Pitched solid fill of a screen rectangle (one IOCTL for all rows). */
typedef struct _NVX_ACCEL_FILL_RECT_PARAMS {
    ULONG64 DstGpuVa;
    ULONG   Color;
    ULONG   Pitch;
    ULONG   BytesPerLine;
    ULONG   LineCount;
} NVX_ACCEL_FILL_RECT_PARAMS, *PNVX_ACCEL_FILL_RECT_PARAMS;

typedef struct _NVX_ACCEL_FILL_RECTS_PARAMS {
    ULONG64 BaseGpuVa;
    ULONG   Color;
    ULONG   Pitch;
    ULONG   Count;
    ULONG   Reserved;
    LONG    Rects[1][4]; /* left, top, right, bottom */
} NVX_ACCEL_FILL_RECTS_PARAMS, *PNVX_ACCEL_FILL_RECTS_PARAMS;

typedef struct _NVX_ACCEL_UPLOAD_PARAMS {
    ULONG64 DstGpuVa;
    ULONG   Bytes;
    ULONG   Reserved;
    UCHAR   Data[1];
} NVX_ACCEL_UPLOAD_PARAMS, *PNVX_ACCEL_UPLOAD_PARAMS;

#define ALLOC_TAG 'XVND'

typedef struct _PDEV
{
    HANDLE   hDriver;
    HDEV     hDevEng;
    HSURF    hSurfEng;
    ULONG    ModeIndex;
    ULONG    ScreenWidth;
    ULONG    ScreenHeight;
    ULONG    ScreenDelta;
    BYTE     BitsPerPixel;
    ULONG    RedMask;
    ULONG    GreenMask;
    ULONG    BlueMask;
    PVOID    ScreenPtr; /* coherent GDI desktop bitmap */
    PVOID    MappedFramebuffer;
    ULONG    MappedFramebufferLength;
    BOOL     DirectFramebuffer; /* GDI bitmap is the RM-backed BAR1 scanout */
    BOOL     ScanoutReadbackChecked;
    PVOID    PresentedPixels; /* last successfully uploaded bitmap */
    BOOL     PresentationValid;
    HPALETTE DefaultPalette;
    PALETTEENTRY *PaletteEntries;
    HSURF HatchPatterns[HS_DDI_MAX];
    ULONG    iDitherFormat;
    ULONG64  ScreenGpuVaBase; /* 0x20000000 */
    ULONG    AccelCopies;
    ULONG    AccelFills;
    PVOID    CopyScratch; /* temporary source snapshot for safe CopyBits fallback */
    PVOID    UploadScratch; /* pre-allocated buffer for IOCTL_NVX_SCANOUT_UPLOAD */
    ULONG    CopyScratchBytes;
    ULONG    CursorHotX;
    ULONG    CursorHotY;
    BOOL     HwCursorActive;
    BOOL     HwCursorVisible;
    /* Screen areas that GPU-rendered (OpenGL) pixels may still occupy. The
       shadow never saw those pixels, so the next upload must rewrite them. */
    RECTL    GlDirty[8];
    ULONG    GlDirtyCount;
    /* Last OpenGL swap area and when it happened (QPC ticks). */
    RECTL    GlSwapRect;
    LONGLONG GlSwapTime;
    BOOL     GlSwapValid;
    BOOL     GlTouched;
} PDEV, *PPDEV;

/* DDI Prototypes */
extern ULONG g_NvxEngineVersion;
BOOL APIENTRY DrvEnableDriver(ULONG iEngineVersion, ULONG cj, PDRVENABLEDATA pded);
VOID APIENTRY DrvDisableDriver(VOID);
DHPDEV APIENTRY DrvEnablePDEV(DEVMODEW *pdm, LPWSTR pwszLogAddress, ULONG cPat, HSURF *phsurfPatterns, ULONG cjCaps, ULONG *pdevcaps, ULONG cjDevInfo, DEVINFO *pdi, HDEV hdev, LPWSTR pwszDeviceName, HANDLE hDriver);
VOID APIENTRY DrvCompletePDEV(DHPDEV dhpdev, HDEV hdev);
VOID APIENTRY DrvDisablePDEV(DHPDEV dhpdev);
HSURF APIENTRY DrvEnableSurface(DHPDEV dhpdev);
VOID APIENTRY DrvDisableSurface(DHPDEV dhpdev);
BOOL APIENTRY DrvAssertMode(DHPDEV dhpdev, BOOL bEnable);
ULONG APIENTRY DrvGetModes(HANDLE hDriver, ULONG cjSize, DEVMODEW *pdm);
BOOL APIENTRY DrvBitBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclTrg, POINTL *pptlSrc, POINTL *pptlMask, BRUSHOBJ *pbo, POINTL *pptlBrush, ROP4 rop4);
BOOL APIENTRY DrvCopyBits(SURFOBJ *psoDest, SURFOBJ *psoSrc, CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclDest, POINTL *pptlSrc);
BOOL NvxUploadSurfaceRect(PPDEV ppdev, SURFOBJ *pso, RECTL *prcl, ULONG kind);
LONGLONG NvxNow100ns(VOID);
#define NVX_GL_IDLE_100NS 2500000LL /* 250 ms */
VOID NvxMarkRegionDirty(PPDEV ppdev, const RECTL *rc);
BOOL NvxUploadDrawnRect(SURFOBJ *pso, CLIPOBJ *pco, const RECTL *bounds, ULONG kind);
BOOL APIENTRY DrvStrokePath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco, XFORMOBJ *pxo, BRUSHOBJ *pbo, POINTL *pptlBrushOrg, LINEATTRS *plineattrs, MIX mix);
BOOL APIENTRY DrvFillPath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco, BRUSHOBJ *pbo, POINTL *pptlBrushOrg, MIX mix, FLONG flOptions);
BOOL APIENTRY DrvStrokeAndFillPath(SURFOBJ *pso, PATHOBJ *ppo, CLIPOBJ *pco, XFORMOBJ *pxo, BRUSHOBJ *pboStroke, LINEATTRS *plineattrs, BRUSHOBJ *pboFill, POINTL *pptlBrushOrg, MIX mixFill, FLONG flOptions);
BOOL APIENTRY DrvPaint(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo, POINTL *pptlBrushOrg, MIX mix);
BOOL APIENTRY DrvLineTo(SURFOBJ *pso, CLIPOBJ *pco, BRUSHOBJ *pbo, LONG x1, LONG y1, LONG x2, LONG y2, RECTL *prclBounds, MIX mix);
BOOL APIENTRY DrvStretchBlt(SURFOBJ *psoDest, SURFOBJ *psoSrc, SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca, POINTL *pptlHTOrg, RECTL *prclDest, RECTL *prclSrc, POINTL *pptlMask, ULONG iMode);
BOOL APIENTRY DrvPlgBlt(SURFOBJ *psoTrg, SURFOBJ *psoSrc, SURFOBJ *psoMsk, CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca, POINTL *pptlBrushOrg, POINTFIX *pptfx, RECTL *prcl, POINTL *pptl, ULONG iMode);
#ifndef NVX_DDI_NT4
BOOL APIENTRY DrvStretchBltROP(SURFOBJ *psoDest, SURFOBJ *psoSrc, SURFOBJ *psoMask, CLIPOBJ *pco, XLATEOBJ *pxlo, COLORADJUSTMENT *pca, POINTL *pptlHTOrg, RECTL *prclDest, RECTL *prclSrc, POINTL *pptlMask, ULONG iMode, BRUSHOBJ *pbo, DWORD rop4);
BOOL APIENTRY DrvTransparentBlt(SURFOBJ *psoDst, SURFOBJ *psoSrc, CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclDst, RECTL *prclSrc, ULONG iTransColor, ULONG ulReserved);
BOOL APIENTRY DrvAlphaBlend(SURFOBJ *psoDest, SURFOBJ *psoSrc, CLIPOBJ *pco, XLATEOBJ *pxlo, RECTL *prclDest, RECTL *prclSrc, BLENDOBJ *pBlendObj);
BOOL APIENTRY DrvGradientFill(SURFOBJ *psoDest, CLIPOBJ *pco, XLATEOBJ *pxlo, TRIVERTEX *pVertex, ULONG nVertex, PVOID pMesh, ULONG nMesh, RECTL *prclExtents, POINTL *pptlDitherOrg, ULONG ulMode);
#endif
BOOL APIENTRY DrvTextOut(SURFOBJ *pso, STROBJ *pstro, FONTOBJ *pfo, CLIPOBJ *pco, RECTL *prclExtra, RECTL *prclOpaque, BRUSHOBJ *pboFore, BRUSHOBJ *pboOpaque, POINTL *pptlOrg, MIX mix);
ULONG APIENTRY DrvDitherColor(DHPDEV dhpdev, ULONG iMode, ULONG rgb, ULONG *pul);
BOOL APIENTRY DrvSetPalette(DHPDEV dhpdev, PALOBJ *ppalo, ULONG fl, ULONG iStart, ULONG cColors);
VOID APIENTRY DrvSynchronize(DHPDEV dhpdev, RECTL *prcl);
ULONG APIENTRY DrvSetPointerShape(SURFOBJ *pso, SURFOBJ *psoMask, SURFOBJ *psoColor, XLATEOBJ *pxlo, LONG xHot, LONG yHot, LONG x, LONG y, RECTL *prcl, FLONG fl);
VOID APIENTRY DrvMovePointer(SURFOBJ *pso, LONG x, LONG y, RECTL *prcl);
LONG APIENTRY DrvDescribePixelFormat(DHPDEV dhpdev, LONG iPixelFormat, ULONG cjDesc, PPIXELFORMATDESCRIPTOR ppfd);
BOOL APIENTRY DrvSetPixelFormat(SURFOBJ *pso, LONG iPixelFormat, HWND hwnd);
BOOL APIENTRY DrvSwapBuffers(SURFOBJ *pso, WNDOBJ *pwo);
ULONG APIENTRY DrvEscape(SURFOBJ *pso, ULONG iEsc, ULONG cjIn, PVOID pvIn,
                         ULONG cjOut, PVOID pvOut);

#endif /* _NVX_DISP_DRIVER_H_ */
