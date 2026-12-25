/*
 * NVX XP XDDM Display Driver
 *
 * Implements DDI entry points, physical device creation, and GDI hook routing.
 */

#include "driver.h"

static DRVFN DrvFunctionTable[] =
{
    {INDEX_DrvEnablePDEV,       (PFN)DrvEnablePDEV},
    {INDEX_DrvCompletePDEV,     (PFN)DrvCompletePDEV},
    {INDEX_DrvDisablePDEV,      (PFN)DrvDisablePDEV},
    {INDEX_DrvEnableSurface,    (PFN)DrvEnableSurface},
    {INDEX_DrvDisableSurface,   (PFN)DrvDisableSurface},
    {INDEX_DrvAssertMode,       (PFN)DrvAssertMode},
    {INDEX_DrvGetModes,         (PFN)DrvGetModes},
    {INDEX_DrvSetPalette,       (PFN)DrvSetPalette},
    {INDEX_DrvSetPointerShape,  (PFN)DrvSetPointerShape},
    {INDEX_DrvMovePointer,      (PFN)DrvMovePointer},
    {INDEX_DrvBitBlt,           (PFN)DrvBitBlt},
    {INDEX_DrvCopyBits,         (PFN)DrvCopyBits},
    {INDEX_DrvTextOut,          (PFN)DrvTextOut},
    {INDEX_DrvStrokePath,       (PFN)DrvStrokePath},
    {INDEX_DrvFillPath,         (PFN)DrvFillPath},
    {INDEX_DrvStrokeAndFillPath,(PFN)DrvStrokeAndFillPath},
    {INDEX_DrvPaint,            (PFN)DrvPaint},
    {INDEX_DrvLineTo,           (PFN)DrvLineTo},
    {INDEX_DrvStretchBlt,       (PFN)DrvStretchBlt},
#ifndef NVX_DDI_NT4
    {INDEX_DrvPlgBlt,           (PFN)DrvPlgBlt},
    /* NT 5.x only: absent from NT 4 WIN32K.SYS, which the NT4 build targets. */
    {INDEX_DrvStretchBltROP,    (PFN)DrvStretchBltROP},
    {INDEX_DrvTransparentBlt,   (PFN)DrvTransparentBlt},
    {INDEX_DrvAlphaBlend,       (PFN)DrvAlphaBlend},
    {INDEX_DrvGradientFill,     (PFN)DrvGradientFill},
#endif
    {INDEX_DrvDitherColor,      (PFN)DrvDitherColor},
    {INDEX_DrvSynchronize,      (PFN)DrvSynchronize},
    {INDEX_DrvEscape,           (PFN)DrvEscape},
#ifndef NVX_DDI_NT4
    {INDEX_DrvGetDirectDrawInfo,(PFN)DrvGetDirectDrawInfo},
    {INDEX_DrvEnableDirectDraw,(PFN)DrvEnableDirectDraw},
    {INDEX_DrvDisableDirectDraw,(PFN)DrvDisableDirectDraw},
#endif
#if defined(NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI) && NVX_ENABLE_EXPERIMENTAL_OPENGL_DDI
    /* Advertise native pixel formats for the registered OpenGL ICD. The
       feature remains opt-in while XP system WGL dispatch is being validated. */
    {INDEX_DrvDescribePixelFormat, (PFN)DrvDescribePixelFormat},
    {INDEX_DrvSetPixelFormat,   (PFN)DrvSetPixelFormat},
    {INDEX_DrvSwapBuffers,      (PFN)DrvSwapBuffers},
#endif
    {INDEX_DrvDisableDriver,    (PFN)DrvDisableDriver}
};

/* GDI engine version from DrvEnableDriver; NT4 (< NT5) needs NT4-sized
   DEVMODEs and DDI version. */
ULONG g_NvxEngineVersion = DDI_DRIVER_VERSION_NT5_01;

BOOL APIENTRY
DrvEnableDriver(
    ULONG iEngineVersion,
    ULONG cj,
    PDRVENABLEDATA pded)
{
    g_NvxEngineVersion = iEngineVersion;
#ifndef NVX_DDI_NT4
    NvxDispLogEvent(15,iEngineVersion,cj,0);
    if (!NvxXpD3d9Initialize()) {
        NvxDispLogEvent(18,FALSE,iEngineVersion,cj);
        return FALSE;
    }
    NvxDispLogEvent(18,TRUE,iEngineVersion,cj);
#endif
    NvxDispLogEvent(0,iEngineVersion,cj,0);
    if (cj < sizeof(DRVENABLEDATA) || !pded)
    {
        NvxDispLogEvent(16,FALSE,cj,0);
        return FALSE;
    }

    pded->c = sizeof(DrvFunctionTable) / sizeof(DRVFN);
    pded->pdrvfn = DrvFunctionTable;

#ifdef _WIN64
    pded->iDriverVersion = DDI_DRIVER_VERSION_NT5_01;
#else
    /* The OpenGL DDI callbacks (DescribePixelFormat, SetPixelFormat,
       SwapBuffers) are NT 5.x entries. XP x86 accepts DDI versions through
       NT5_01_SP1; advertising NT4 makes GDI ignore those callback indexes and
       silently selects the generic pixel formats/renderer. */
    pded->iDriverVersion = DDI_DRIVER_VERSION_NT5_01;
    /* NT4 GDI (engine version < NT5) rejects a driver claiming a newer DDI. */
    if (iEngineVersion < DDI_DRIVER_VERSION_NT5)
        pded->iDriverVersion = DDI_DRIVER_VERSION_NT4;
#endif

    NvxDispLogEvent(16,TRUE,pded->c,pded->iDriverVersion);
    return TRUE;
}

VOID APIENTRY
DrvDisableDriver(VOID)
{
#ifndef NVX_DDI_NT4
    NvxXpD3d9Shutdown();
#endif
    NvxDispLogEvent(17,0,0,0);
    NvxDispCloseLog();
}
