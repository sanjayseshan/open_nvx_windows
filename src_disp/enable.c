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
    {INDEX_DrvDitherColor,      (PFN)DrvDitherColor},
    {INDEX_DrvSynchronize,      (PFN)DrvSynchronize},
    {INDEX_DrvEscape,           (PFN)DrvEscape},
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
    NvxDispLogEvent(0,iEngineVersion,cj,0);
    if (cj < sizeof(DRVENABLEDATA) || !pded)
    {
        NvxDispLogEvent(16,FALSE,cj,0);
        return FALSE;
    }

    pded->c = sizeof(DrvFunctionTable) / sizeof(DRVFN);
    pded->pdrvfn = DrvFunctionTable;
#ifdef NVX_NT4_DROP_MASK
    /* Diagnostic: on NT4, drop optional DDI entries selected by the mask
       (bit = INDEX_Drv*). */
    if (iEngineVersion < DDI_DRIVER_VERSION_NT5) {
        static DRVFN nt4Table[sizeof(DrvFunctionTable) / sizeof(DRVFN)];
        ULONG i, n = 0;
        for (i = 0; i < sizeof(DrvFunctionTable) / sizeof(DRVFN); i++) {
            ULONG idx = DrvFunctionTable[i].iFunc;
            if (idx < 64 && (((unsigned long long)(NVX_NT4_DROP_MASK) >> idx) & 1)) continue;
            nt4Table[n++] = DrvFunctionTable[i];
        }
        pded->c = n;
        pded->pdrvfn = nt4Table;
    }
#endif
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
    NvxDispLogEvent(17,0,0,0);
    NvxDispCloseLog();
}
