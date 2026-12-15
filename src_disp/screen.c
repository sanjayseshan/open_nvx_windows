/*
 * NVX XP XDDM Display Driver
 *
 * Screen modes, PDEV initialization, Palette and Surface management.
 */

#include "driver.h"

#define DEVICE_NAME L"nvxdisp"

static VOID NvxGdiTrace(HANDLE hDriver, ULONG stage, ULONG a, ULONG b, ULONG c)
{
    NVX_DIAGNOSTIC_TRACE trace;
    ULONG returned=0;
    ULONG traceStatus;
    NvxDispLogEvent(stage,a,b,c);
#ifdef NVX_NT4_NO_DIAG_IOCTL
    if (g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5) return;
#endif
    trace.Stage=stage;trace.Value0=a;trace.Value1=b;trace.Value2=c;
    traceStatus=EngDeviceIoControl(hDriver,IOCTL_NVX_DIAGNOSTIC_TRACE,
        &trace,sizeof(trace),NULL,0,&returned);
    NvxDispLogEvent(0x100,stage,traceStatus,returned);
    if(stage==11) {
        NVX_DIAGNOSTIC_STATE state;
        ULONG stateBytes=0;
        ULONG stateStatus=EngDeviceIoControl(hDriver,IOCTL_NVX_DIAGNOSTIC_STATE,
            NULL,0,&state,sizeof(state),&stateBytes);
        NvxDispLogEvent(0x101,stateStatus,stateBytes,
            stateStatus?0:state.Flags);
        if(!stateStatus && stateBytes>=sizeof(state)) {
            NvxDispLogEvent(0x102,state.NumModes,state.CurrentModeIndex,
                state.MonitorCount);
            NvxDispLogEvent(0x103,(ULONG)state.GspVramGpuVa,
                (ULONG)(state.GspVramGpuVa>>32),0);
        }
    }
    NvxDispFlushMiniportLog(hDriver);
}

static LOGFONTW SystemFont = { 16, 7, 0, 0, 700, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, VARIABLE_PITCH | FF_DONTCARE, L"System" };
static LOGFONTW AnsiVariableFont = { 12, 9, 0, 0, 400, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_STROKE_PRECIS, PROOF_QUALITY, VARIABLE_PITCH | FF_DONTCARE, L"MS Sans Serif" };
static LOGFONTW AnsiFixedFont = { 12, 9, 0, 0, 400, 0, 0, 0, ANSI_CHARSET, OUT_DEFAULT_PRECIS, CLIP_STROKE_PRECIS, PROOF_QUALITY, FIXED_PITCH | FF_DONTCARE, L"Courier" };

const PALETTEENTRY BASEPALETTE[20] =
{
    { 0x00, 0x00, 0x00, 0x00 },
    { 0x80, 0x00, 0x00, 0x00 },
    { 0x00, 0x80, 0x00, 0x00 },
    { 0x80, 0x80, 0x00, 0x00 },
    { 0x00, 0x00, 0x80, 0x00 },
    { 0x80, 0x00, 0x80, 0x00 },
    { 0x00, 0x80, 0x80, 0x00 },
    { 0xC0, 0xC0, 0xC0, 0x00 },
    { 0xC0, 0xDC, 0xC0, 0x00 },
    { 0xD4, 0xD0, 0xC8, 0x00 },
    { 0xFF, 0xFB, 0xF0, 0x00 },
    { 0x3A, 0x6E, 0xA5, 0x00 },
    { 0x80, 0x80, 0x80, 0x00 },
    { 0xFF, 0x00, 0x00, 0x00 },
    { 0x00, 0xFF, 0x00, 0x00 },
    { 0xFF, 0xFF, 0x00, 0x00 },
    { 0x00, 0x00, 0xFF, 0x00 },
    { 0xFF, 0x00, 0xFF, 0x00 },
    { 0x00, 0xFF, 0xFF, 0x00 },
    { 0xFF, 0xFF, 0xFF, 0x00 },
};

static DWORD
GetAvailableModes(
    HANDLE hDriver,
    PVIDEO_MODE_INFORMATION *ModeInfo,
    DWORD *ModeInfoSize)
{
    ULONG ulTemp;
    VIDEO_NUM_MODES Modes;
    PVIDEO_MODE_INFORMATION ModeInfoPtr;
    ULONG ioctlStatus;

    ulTemp=0;
    ioctlStatus=EngDeviceIoControl(hDriver, IOCTL_VIDEO_QUERY_NUM_AVAIL_MODES, NULL,
                           0, &Modes, sizeof(VIDEO_NUM_MODES), &ulTemp);
    NvxGdiTrace(hDriver,2,ioctlStatus,ioctlStatus?0:Modes.NumModes,
                ioctlStatus?0:Modes.ModeInformationLength);
    if (ioctlStatus)
    {
        return 0;
    }

    if (Modes.NumModes == 0)
        return 0;

    *ModeInfoSize = Modes.ModeInformationLength;
    *ModeInfo = (PVIDEO_MODE_INFORMATION)EngAllocMem(0, Modes.NumModes * Modes.ModeInformationLength, ALLOC_TAG);
    if (!*ModeInfo)
        return 0;

    ulTemp=0;
    ioctlStatus=EngDeviceIoControl(hDriver, IOCTL_VIDEO_QUERY_AVAIL_MODES, NULL, 0,
                           *ModeInfo, Modes.NumModes * Modes.ModeInformationLength,
                           &ulTemp);
    NvxGdiTrace(hDriver,3,ioctlStatus,ulTemp,Modes.NumModes);
    if (ioctlStatus)
    {
        EngFreeMem(*ModeInfo);
        *ModeInfo = NULL;
        return 0;
    }

    ulTemp = Modes.NumModes;
    ModeInfoPtr = *ModeInfo;

    while (ulTemp--)
    {
        if ((ModeInfoPtr->NumberOfPlanes != 1) ||
            !(ModeInfoPtr->AttributeFlags & VIDEO_MODE_GRAPHICS) ||
            ((ModeInfoPtr->BitsPerPlane != 8) &&
             (ModeInfoPtr->BitsPerPlane != 16) &&
             (ModeInfoPtr->BitsPerPlane != 24) &&
             (ModeInfoPtr->BitsPerPlane != 32)))
        {
            ModeInfoPtr->Length = 0;
        }

        ModeInfoPtr = (PVIDEO_MODE_INFORMATION)(((PUCHAR)ModeInfoPtr) + Modes.ModeInformationLength);
    }

    NvxGdiTrace(hDriver,4,Modes.NumModes,*ModeInfoSize,0);

    return Modes.NumModes;
}

ULONG APIENTRY
DrvGetModes(
    IN HANDLE hDriver,
    IN ULONG cjSize,
    OUT DEVMODEW *pdm)
{
    ULONG ModeCount;
    ULONG ModeInfoSize;
    PVIDEO_MODE_INFORMATION ModeInfo, ModeInfoPtr;
    ULONG OutputSize;
    ULONG dmStride = (g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5) ? 0xD4U : (ULONG)sizeof(DEVMODEW);

    NvxGdiTrace(hDriver,1,cjSize,pdm!=NULL,0); /* DrvGetModes entry */
    ModeCount = GetAvailableModes(hDriver, &ModeInfo, &ModeInfoSize);
    if (ModeCount == 0)
        return 0;

    if (!pdm)
    {
        EngFreeMem(ModeInfo);
        return ModeCount * dmStride;
    }

    OutputSize = 0;
    ModeInfoPtr = ModeInfo;

    while (ModeCount-- > 0 && cjSize >= dmStride)
    {
        if (ModeInfoPtr->Length == 0)
        {
            ModeInfoPtr = (PVIDEO_MODE_INFORMATION)(((ULONG_PTR)ModeInfoPtr) + ModeInfoSize);
            continue;
        }

        memset(pdm, 0, dmStride);
        memcpy(pdm->dmDeviceName, DEVICE_NAME, sizeof(DEVICE_NAME));
        if (g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5) {
            /* NT4 DEVMODEW: 0xD4 bytes, spec version 0x400. */
            pdm->dmSpecVersion = 0x400;
            pdm->dmDriverVersion = 0x400;
            pdm->dmSize = 0xD4;
        } else {
            pdm->dmSpecVersion = DM_SPECVERSION;
            pdm->dmDriverVersion = DM_SPECVERSION;
            pdm->dmSize = dmStride;
        }
        pdm->dmDriverExtra = 0;
        pdm->dmBitsPerPel = ModeInfoPtr->NumberOfPlanes * ModeInfoPtr->BitsPerPlane;
        pdm->dmPelsWidth = ModeInfoPtr->VisScreenWidth;
        pdm->dmPelsHeight = ModeInfoPtr->VisScreenHeight;
        pdm->dmDisplayFrequency = ModeInfoPtr->Frequency;
        pdm->dmDisplayFlags = 0;
        pdm->dmLogPixels = 96;
        pdm->dmFields = DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT |
                        DM_DISPLAYFREQUENCY | DM_DISPLAYFLAGS | DM_LOGPIXELS;
#ifdef NVX_NT4_PLAIN
        if (g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5) {
            pdm->dmLogPixels = 0;
            pdm->dmFields &= ~DM_LOGPIXELS;
        }
#endif

        ModeInfoPtr = (PVIDEO_MODE_INFORMATION)(((ULONG_PTR)ModeInfoPtr) + ModeInfoSize);
        pdm = (LPDEVMODEW)(((ULONG_PTR)pdm) + dmStride);
        OutputSize += dmStride;
        cjSize -= dmStride;
    }

    EngFreeMem(ModeInfo);
    return OutputSize;
}

static BOOL
InitPalette(PPDEV ppdev, PDEVINFO pDevInfo)
{
    ULONG ColorLoop;
    PALETTEENTRY *PaletteEntryPtr;

    if (ppdev->BitsPerPixel > 8)
    {
        ppdev->DefaultPalette = pDevInfo->hpalDefault =
            EngCreatePalette(PAL_BITFIELDS, 0, NULL,
                             ppdev->RedMask, ppdev->GreenMask, ppdev->BlueMask);
    }
    else
    {
        ppdev->PaletteEntries = (PALETTEENTRY *)EngAllocMem(0, sizeof(PALETTEENTRY) * 256, ALLOC_TAG);
        if (!ppdev->PaletteEntries)
            return FALSE;

        for (ColorLoop = 256, PaletteEntryPtr = ppdev->PaletteEntries;
             ColorLoop != 0;
             ColorLoop--, PaletteEntryPtr++)
        {
            PaletteEntryPtr->peRed   = ((ColorLoop >> 5) & 7) * 255 / 7;
            PaletteEntryPtr->peGreen = ((ColorLoop >> 3) & 3) * 255 / 3;
            PaletteEntryPtr->peBlue  = (ColorLoop & 7) * 255 / 7;
            PaletteEntryPtr->peFlags = 0;
        }

        memcpy(ppdev->PaletteEntries, BASEPALETTE, 10 * sizeof(PALETTEENTRY));
        memcpy(ppdev->PaletteEntries + 246, BASEPALETTE + 10, 10 * sizeof(PALETTEENTRY));

        ppdev->DefaultPalette = pDevInfo->hpalDefault =
            EngCreatePalette(PAL_INDEXED, 256, (PULONG)ppdev->PaletteEntries, 0, 0, 0);
    }

    return (ppdev->DefaultPalette != NULL);
}

DHPDEV APIENTRY
DrvEnablePDEV(
    DEVMODEW *pdm,
    LPWSTR pwszLogAddress,
    ULONG cPat,
    HSURF *phsurfPatterns,
    ULONG cjCaps,
    ULONG *pdevcaps,
    ULONG cjDevInfo,
    DEVINFO *pdiOut,
    HDEV hdev,
    LPWSTR pwszDeviceName,
    HANDLE hDriver)
{
    PPDEV ppdev;
    ULONG ModeCount;
    ULONG ModeInfoSize;
    PVIDEO_MODE_INFORMATION ModeInfo, ModeInfoPtr, SelectedMode = NULL;
    /* Fill full-size local copies and hand win32k only as many bytes as it
       owns: NT4's GDIINFO/DEVINFO are shorter than the XP structures, and
       writing past them corrupts win32k state (garbage system metrics). */
    GDIINFO giLocal;
    DEVINFO diLocal;
    PGDIINFO pGdiInfo = &giLocal;
    DEVINFO *pdi = &diLocal;

    memset(&giLocal, 0, sizeof(giLocal));
    memset(&diLocal, 0, sizeof(diLocal));
    NvxGdiTrace(hDriver,30,cjCaps,cjDevInfo,
                (sizeof(GDIINFO)<<16)|(sizeof(DEVINFO)&0xffff));
    NvxGdiTrace(hDriver,5,pdm?pdm->dmPelsWidth:0,
        pdm?pdm->dmPelsHeight:0,pdm?pdm->dmBitsPerPel:0);

    ppdev = (PPDEV)EngAllocMem(FL_ZERO_MEMORY, sizeof(PDEV), ALLOC_TAG);
    if (!ppdev)
        return NULL;

    ppdev->hDriver = hDriver;
    ppdev->ScreenGpuVaBase = 0; /* Queried after the adapter is mapped. */

    ModeCount = GetAvailableModes(hDriver, &ModeInfo, &ModeInfoSize);
    if (ModeCount == 0)
    {
        EngFreeMem(ppdev);
        return NULL;
    }

    /* Recover a saved low-resolution startup choice when this board has a
       BIOS-validated 1080p format. The user requested a 1080p primary. */
    if(pdm->dmPelsWidth<=800 && pdm->dmPelsHeight<=600) {
        PVIDEO_MODE_INFORMATION candidate=ModeInfo;
        for(ULONG i=0;i<ModeCount;i++) {
            if(candidate->Length && candidate->VisScreenWidth==1920 &&
               candidate->VisScreenHeight==1080 && candidate->BitsPerPlane==32)
                SelectedMode=candidate;
            candidate=(PVIDEO_MODE_INFORMATION)((PUCHAR)candidate+ModeInfoSize);
        }
    }
    if(SelectedMode) {
        /* Keep recovered native primary selection. */
    } else
    if (pdm->dmPelsWidth == 0 && pdm->dmPelsHeight == 0 &&
        pdm->dmBitsPerPel == 0 && pdm->dmDisplayFrequency == 0)
    {
        ModeInfoPtr = ModeInfo;
        while (ModeCount-- > 0)
        {
            if (ModeInfoPtr->Length == 0)
            {
                ModeInfoPtr = (PVIDEO_MODE_INFORMATION)(((PUCHAR)ModeInfoPtr) + ModeInfoSize);
                continue;
            }
            SelectedMode = ModeInfoPtr;
            break;
        }
    }
    else
    {
        ModeInfoPtr = ModeInfo;
        while (ModeCount-- > 0)
        {
            if (ModeInfoPtr->Length > 0 &&
                pdm->dmPelsWidth == ModeInfoPtr->VisScreenWidth &&
                pdm->dmPelsHeight == ModeInfoPtr->VisScreenHeight &&
                pdm->dmBitsPerPel == (ModeInfoPtr->BitsPerPlane * ModeInfoPtr->NumberOfPlanes) &&
                (pdm->dmDisplayFrequency <= 1 || /* 0/1 = hardware default (NT4 VRefresh=1) */
                 pdm->dmDisplayFrequency == ModeInfoPtr->Frequency))
            {
                SelectedMode = ModeInfoPtr;
                break;
            }

            ModeInfoPtr = (PVIDEO_MODE_INFORMATION)(((PUCHAR)ModeInfoPtr) + ModeInfoSize);
        }
    }

    if (!SelectedMode)
    {
        NvxGdiTrace(hDriver,6,ModeCount,0,0);
        EngFreeMem(ModeInfo);
        EngFreeMem(ppdev);
        return NULL;
    }

    ppdev->ModeIndex    = SelectedMode->ModeIndex;
    ppdev->ScreenWidth  = SelectedMode->VisScreenWidth;
    ppdev->ScreenHeight = SelectedMode->VisScreenHeight;
    ppdev->ScreenDelta  = SelectedMode->ScreenStride;
    ppdev->BitsPerPixel = (BYTE)(SelectedMode->BitsPerPlane * SelectedMode->NumberOfPlanes);
    ppdev->RedMask      = SelectedMode->RedMask;
    ppdev->GreenMask    = SelectedMode->GreenMask;
    ppdev->BlueMask     = SelectedMode->BlueMask;
    NvxGdiTrace(hDriver,7,ppdev->ModeIndex,ppdev->ScreenWidth,
        (ppdev->ScreenHeight&0xffff)|(ppdev->BitsPerPixel<<16));

    pGdiInfo->ulVersion         = GDI_DRIVER_VERSION;
    pGdiInfo->ulTechnology      = DT_RASDISPLAY;
    /* NT4 passes a DEVMODE whose dmLogPixels is 0 (only the DefaultSettings
       registry fields are filled) and the miniport leaves the physical size
       at 0. A zero DPI/size makes win32k's system font and dialog base units
       collapse (0-height taskbar, 32767-wide dialogs), so default to 96 DPI. */
    {
        ULONG dpi=pdm->dmLogPixels;
        ULONG xmm=SelectedMode->XMillimeter, ymm=SelectedMode->YMillimeter;
        if(dpi<48||dpi>480) dpi=96;
        if(!xmm) xmm=(SelectedMode->VisScreenWidth*254UL+dpi*5UL)/(dpi*10UL);
        if(!ymm) ymm=(SelectedMode->VisScreenHeight*254UL+dpi*5UL)/(dpi*10UL);
        pGdiInfo->ulHorzSize        = xmm;
        pGdiInfo->ulVertSize        = ymm;
#ifdef NVX_NT4_PLAIN
        if (g_NvxEngineVersion >= DDI_DRIVER_VERSION_NT5)
#endif
        pdm->dmLogPixels            = (USHORT)dpi;
        pGdiInfo->ulLogPixelsX      = dpi;
        pGdiInfo->ulLogPixelsY      = dpi;
    }
    pGdiInfo->ulHorzRes         = SelectedMode->VisScreenWidth;
    pGdiInfo->ulVertRes         = SelectedMode->VisScreenHeight;
    pGdiInfo->ulPanningHorzRes  = SelectedMode->VisScreenWidth;
    pGdiInfo->ulPanningVertRes  = SelectedMode->VisScreenHeight;
    pGdiInfo->cBitsPixel        = SelectedMode->BitsPerPlane;
    pGdiInfo->cPlanes           = SelectedMode->NumberOfPlanes;
    pGdiInfo->ulVRefresh        = SelectedMode->Frequency;
    pGdiInfo->ulBltAlignment    = 1;
    pGdiInfo->flTextCaps        = TC_RA_ABLE;
    pGdiInfo->flRaster          = 0;
    pGdiInfo->ulDACRed          = SelectedMode->NumberRedBits;
    pGdiInfo->ulDACGreen        = SelectedMode->NumberGreenBits;
    pGdiInfo->ulDACBlue         = SelectedMode->NumberBlueBits;
    pGdiInfo->ulAspectX         = 0x24;
    pGdiInfo->ulAspectY         = 0x24;
    pGdiInfo->ulAspectXY        = 0x33;
    pGdiInfo->xStyleStep        = 1;
    pGdiInfo->yStyleStep        = 1;
    pGdiInfo->denStyleStep      = 3;
    pGdiInfo->ptlPhysOffset.x   = 0;
    pGdiInfo->ptlPhysOffset.y   = 0;
    pGdiInfo->szlPhysSize.cx    = 0;
    pGdiInfo->szlPhysSize.cy    = 0;

    pGdiInfo->ciDevice.Red.x            = 6700;
    pGdiInfo->ciDevice.Red.y            = 3300;
    pGdiInfo->ciDevice.Green.x          = 2100;
    pGdiInfo->ciDevice.Green.y          = 7100;
    pGdiInfo->ciDevice.Blue.x           = 1400;
    pGdiInfo->ciDevice.Blue.y           = 800;
    pGdiInfo->ciDevice.AlignmentWhite.x = 3127;
    pGdiInfo->ciDevice.AlignmentWhite.y = 3290;
    pGdiInfo->ciDevice.AlignmentWhite.Y = 0;
    pGdiInfo->ciDevice.RedGamma         = 20000;
    pGdiInfo->ciDevice.GreenGamma       = 20000;
    pGdiInfo->ciDevice.BlueGamma        = 20000;
    pGdiInfo->ciDevice.Red.Y            = 0;
    pGdiInfo->ciDevice.Green.Y          = 0;
    pGdiInfo->ciDevice.Blue.Y           = 0;
    pGdiInfo->ciDevice.Cyan.x           = 0;
    pGdiInfo->ciDevice.Cyan.y           = 0;
    pGdiInfo->ciDevice.Cyan.Y           = 0;
    pGdiInfo->ciDevice.Magenta.x        = 0;
    pGdiInfo->ciDevice.Magenta.y        = 0;
    pGdiInfo->ciDevice.Magenta.Y        = 0;
    pGdiInfo->ciDevice.Yellow.x         = 0;
    pGdiInfo->ciDevice.Yellow.y         = 0;
    pGdiInfo->ciDevice.Yellow.Y         = 0;
    pGdiInfo->ciDevice.MagentaInCyanDye = 0;
    pGdiInfo->ciDevice.YellowInCyanDye  = 0;
    pGdiInfo->ciDevice.CyanInMagentaDye = 0;
    pGdiInfo->ciDevice.YellowInMagentaDye = 0;
    pGdiInfo->ciDevice.CyanInYellowDye  = 0;
    pGdiInfo->ciDevice.MagentaInYellowDye = 0;
    pGdiInfo->ulDevicePelsDPI           = 0;
    pGdiInfo->ulPrimaryOrder            = PRIMARY_ORDER_CBA;
    pGdiInfo->ulHTPatternSize           = HT_PATSIZE_4x4_M;
    pGdiInfo->flHTFlags                 = HT_FLAG_ADDITIVE_PRIMS;

    pdi->flGraphicsCaps  = GCAPS_OPAQUERECT | GCAPS_MONO_DITHER;
    pdi->lfDefaultFont   = SystemFont;
    pdi->lfAnsiVarFont   = AnsiVariableFont;
    pdi->lfAnsiFixFont   = AnsiFixedFont;
    pdi->cFonts          = 0;
    /* NT4's halftone setup misbehaves with a zero dither cell and corrupts
       USER's system metrics (0-height taskbar, 32767-wide dialogs); use the
       standard 8x8 cell as the NT4 sample/WINVBE drivers do. */
    pdi->cxDither        = 8;
    pdi->cyDither        = 8;
    pdi->hpalDefault     = 0;
    /* DrvSetPointerShape accepts and uploads premultiplied alpha shapes. */
    /* flGraphicsCaps2 is an NT5 DEVINFO field; NT4's DEVINFO is shorter and
       writing it there corrupts GDI's caller-owned buffer. */
    if (cjDevInfo >= FIELD_OFFSET(DEVINFO, flGraphicsCaps2) + sizeof(pdi->flGraphicsCaps2))
        pdi->flGraphicsCaps2 = GCAPS2_ALPHACURSOR;

    if (ppdev->BitsPerPixel == 8)
    {
        pGdiInfo->ulNumColors      = 20;
        pGdiInfo->ulNumPalReg      = 256;
        pGdiInfo->ulHTOutputFormat = HT_FORMAT_8BPP;
        pdi->flGraphicsCaps       |= GCAPS_PALMANAGED;
        pdi->iDitherFormat         = BMF_8BPP;
    }
    else
    {
        pGdiInfo->ulNumColors = (ULONG)-1;
        pGdiInfo->ulNumPalReg = 0;
        switch (ppdev->BitsPerPixel)
        {
            case 16:
                pGdiInfo->ulHTOutputFormat = HT_FORMAT_16BPP;
                pdi->iDitherFormat         = BMF_16BPP;
                break;
            case 24:
                pGdiInfo->ulHTOutputFormat = HT_FORMAT_24BPP;
                pdi->iDitherFormat         = BMF_24BPP;
                break;
            default:
                pGdiInfo->ulHTOutputFormat = HT_FORMAT_32BPP;
                pdi->iDitherFormat         = BMF_32BPP;
                break;
        }
    }

    /* Standard 8x8 hatch brushes. NT4 GDI does not supply defaults when the
       driver leaves phsurfPatterns empty (XP does). */
    if (phsurfPatterns && cPat)
    {
        static const BYTE hatch[HS_DDI_MAX][8] = {
            { 0xFF, 0xFF, 0xFF, 0x00, 0xFF, 0xFF, 0xFF, 0xFF },
            { 0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7, 0xF7 },
            { 0x7F, 0xBF, 0xDF, 0xEF, 0xF7, 0xFB, 0xFD, 0xFE },
            { 0xFE, 0xFD, 0xFB, 0xF7, 0xEF, 0xDF, 0xBF, 0x7F },
            { 0xF7, 0xF7, 0xF7, 0x00, 0xF7, 0xF7, 0xF7, 0xF7 },
            { 0x7E, 0xBD, 0xDB, 0xE7, 0xE7, 0xDB, 0xBD, 0x7E },
        };
        SIZEL patSize = { 8, 8 };
        ULONG i, r;
        for (i = 0; i < HS_DDI_MAX && i < cPat; i++)
        {
            HSURF hs = (HSURF)EngCreateBitmap(patSize, 4, BMF_1BPP, BMF_TOPDOWN, NULL);
            if (hs)
            {
                SURFOBJ *so = EngLockSurface(hs);
                if (so)
                {
                    BYTE *bits = (BYTE *)so->pvScan0;
                    for (r = 0; r < 8; r++) bits[r * so->lDelta] = hatch[i][r];
                    EngUnlockSurface(so);
                }
            }
            ppdev->HatchPatterns[i] = hs;
            phsurfPatterns[i] = hs;
        }
    }

    if (!InitPalette(ppdev, pdi))
    {
        EngFreeMem(ModeInfo);
        EngFreeMem(ppdev);
        return NULL;
    }

    EngFreeMem(ModeInfo);
#ifdef NVX_NT4_DUMP_CAPS
    {
        ULONG k, *g = (ULONG *)&giLocal, *d = (ULONG *)&diLocal;
        for (k = 0; k < cjCaps / 4 && k < sizeof(giLocal) / 4; k += 3)
            NvxDispLogEvent(0x200 + k, g[k], g[k + 1], g[k + 2]);
        for (k = 0; k < cjDevInfo / 4 && k < sizeof(diLocal) / 4; k += 3)
            NvxDispLogEvent(0x300 + k, d[k], d[k + 1], d[k + 2]);
        NvxDispLogEvent(0x3FF, pdm->dmSize, pdm->dmFields, pdm->dmDriverExtra);
        g = (ULONG *)pdm;
        for (k = 0; k < 0xD4 / 4; k += 3)
            NvxDispLogEvent(0x400 + k, g[k], g[k + 1], g[k + 2]);
    }
#endif
    memcpy(pdevcaps, &giLocal, cjCaps < sizeof(giLocal) ? cjCaps : sizeof(giLocal));
    memcpy(pdiOut, &diLocal, cjDevInfo < sizeof(diLocal) ? cjDevInfo : sizeof(diLocal));
    return (DHPDEV)ppdev;
}

VOID APIENTRY
DrvCompletePDEV(
    DHPDEV dhpdev,
    HDEV hdev)
{
    ((PPDEV)dhpdev)->hDevEng = hdev;
}

VOID APIENTRY
DrvDisablePDEV(
    DHPDEV dhpdev)
{
    PPDEV ppdev = (PPDEV)dhpdev;
    if (ppdev && ppdev->hDriver) {
        NvxDispFlushMiniportLog(ppdev->hDriver);
    }
    NvxDispCloseLog();
    for (ULONG i = 0; i < HS_DDI_MAX; i++)
        if (ppdev->HatchPatterns[i]) EngDeleteSurface(ppdev->HatchPatterns[i]);
    if (ppdev->DefaultPalette)
        EngDeletePalette(ppdev->DefaultPalette);
    if (ppdev->PaletteEntries)
        EngFreeMem(ppdev->PaletteEntries);
    EngFreeMem(ppdev);
}

HSURF APIENTRY
DrvEnableSurface(
    IN DHPDEV dhpdev)
{
    PPDEV ppdev = (PPDEV)dhpdev;
    HSURF hSurface;
    ULONG BitmapType;
    SIZEL ScreenSize;
    VIDEO_MEMORY VideoMemory;
    VIDEO_MEMORY_INFORMATION VideoMemoryInfo;
    ULONG outBytes;
    ULONG ioctlStatus;
    FLONG flHooks;

    NvxGdiTrace(ppdev->hDriver,8,ppdev->ModeIndex,ppdev->ScreenWidth,
                (ppdev->ScreenHeight&0xffff)|(ppdev->BitsPerPixel<<16));
    outBytes=0;
    ioctlStatus=EngDeviceIoControl(ppdev->hDriver, IOCTL_VIDEO_SET_CURRENT_MODE,
                           &(ppdev->ModeIndex), sizeof(ULONG), NULL, 0,
                           &outBytes);
    NvxGdiTrace(ppdev->hDriver,9,ioctlStatus,ppdev->ModeIndex,outBytes);
    if (ioctlStatus)
    {
        return NULL;
    }

    VideoMemory.RequestedVirtualAddress = NULL;
    outBytes=0;
    ioctlStatus=EngDeviceIoControl(ppdev->hDriver, IOCTL_VIDEO_MAP_VIDEO_MEMORY,
                           &VideoMemory, sizeof(VIDEO_MEMORY),
                           &VideoMemoryInfo, sizeof(VIDEO_MEMORY_INFORMATION),
                           &outBytes);
    NvxGdiTrace(ppdev->hDriver,10,ioctlStatus,outBytes,0);
    if (ioctlStatus)
    {
        return NULL;
    }

    outBytes=0;
#ifdef NVX_NT4_NO_DIAG_IOCTL
    if (g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5) ioctlStatus=1; else
#endif
    ioctlStatus=EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_SCANOUT_GPU_VA,NULL,0,
                          &ppdev->ScreenGpuVaBase,sizeof(ppdev->ScreenGpuVaBase),&outBytes);
    NvxGdiTrace(ppdev->hDriver,11,ioctlStatus,outBytes,
                (ULONG)(ppdev->ScreenGpuVaBase>>32));
    {
        NVX_3D_QUERY_CAPS caps;
        ULONG capsStatus,capsBytes=0;
        memset(&caps,0,sizeof(caps));
#ifdef NVX_NT4_NO_DIAG_IOCTL
        if (g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5) capsStatus=1; else
#endif
        capsStatus=EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_3D_QUERY_CAPS,
                                      NULL,0,&caps,sizeof(caps),&capsBytes);
        NvxGdiTrace(ppdev->hDriver,18,capsStatus,
                    capsStatus?0:caps.Features,
                    capsStatus?0:caps.GraphicsClass);
    }
    ppdev->MappedFramebuffer = VideoMemoryInfo.FrameBufferBase;
    if (!ppdev->ScreenDelta || ppdev->ScreenHeight > (~0UL / ppdev->ScreenDelta))
    {
        DrvDisableSurface(dhpdev);
        return NULL;
    }
    {
        ULONG framebufferBytes=ppdev->ScreenDelta*ppdev->ScreenHeight;
        BOOL haveGpuScanout=!ioctlStatus &&
            outBytes==sizeof(ppdev->ScreenGpuVaBase) && ppdev->ScreenGpuVaBase;
        /* Always give GDI a coherent system-memory bitmap. If the optional
           GSP copy VA is unavailable, NvxUploadSurfaceRect presents changed
           rows through the mapped pitch-linear RM allocation with CPU copies.
           This avoids exposing BAR1 directly as a GDI bitmap, which lets GDI
           bypass the driver's presentation bookkeeping for some raster ops. */
        if (!ppdev->MappedFramebuffer ||
            VideoMemoryInfo.FrameBufferLength < framebufferBytes) {
            NvxDispLogEvent(16,ioctlStatus,
                VideoMemoryInfo.FrameBufferLength,framebufferBytes);
            DrvDisableSurface(dhpdev);
            return NULL;
        }
#ifdef NVX_NT4_DIRECT_FB
        if (g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5) {
            /* Diagnostic: unshadowed linear framebuffer, as WINVBE on NT4. */
            ppdev->ScreenPtr=ppdev->MappedFramebuffer;
            ppdev->DirectFramebuffer=TRUE;
            ppdev->PresentedPixels=NULL;
            ppdev->PresentationValid=FALSE;
            goto nvx_surface_memory_done;
        }
#endif
        ppdev->ScreenPtr=EngAllocMem(FL_ZERO_MEMORY,framebufferBytes,ALLOC_TAG);
        if (!ppdev->ScreenPtr) {
            DrvDisableSurface(dhpdev);
            return NULL;
        }
        ppdev->PresentedPixels=EngAllocMem(FL_ZERO_MEMORY,
            framebufferBytes,ALLOC_TAG);
        if(!ppdev->PresentedPixels) {
            DrvDisableSurface(dhpdev);
            return NULL;
        }
        ppdev->DirectFramebuffer=FALSE;
        ppdev->PresentationValid=FALSE;
        NvxDispLogEvent(haveGpuScanout?17:19,haveGpuScanout,
                        framebufferBytes,ppdev->ModeIndex);
    }
#ifdef NVX_NT4_DIRECT_FB
nvx_surface_memory_done:
#endif
    ppdev->PresentationValid=FALSE;

    switch (ppdev->BitsPerPixel)
    {
        case 8:  BitmapType = BMF_8BPP; break;
        case 16: BitmapType = BMF_16BPP; break;
        case 24: BitmapType = BMF_24BPP; break;
        case 32: BitmapType = BMF_32BPP; break;
        default: DrvDisableSurface(dhpdev); return NULL;
    }

    ppdev->iDitherFormat = BitmapType;
    ScreenSize.cx = ppdev->ScreenWidth;
    ScreenSize.cy = ppdev->ScreenHeight;

    /* Use the verified GSP shadow when available, otherwise use the RM-backed
       BAR1 mapping established by the miniport's successful NVKMS modeset. */
    hSurface = (HSURF)EngCreateBitmap(ScreenSize, ppdev->ScreenDelta, BitmapType,
                                      (ppdev->ScreenDelta > 0) ? BMF_TOPDOWN : 0,
                                      ppdev->ScreenPtr);
    if (!hSurface) {
        DrvDisableSurface(dhpdev);
        return NULL;
    }

    /* Keep the GDI hooks: on v109 the unhooked primary surface stayed black. */
    flHooks = HOOK_BITBLT | HOOK_COPYBITS | HOOK_TEXTOUT | HOOK_SYNCHRONIZE;
#ifdef NVX_NT4_HOOK_MASK
    if (g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5)
        flHooks &= NVX_NT4_HOOK_MASK;
#endif

    if (!EngAssociateSurface(hSurface, ppdev->hDevEng, flHooks))
    {
        EngDeleteSurface(hSurface);
        DrvDisableSurface(dhpdev);
        return NULL;
    }

    ppdev->hSurfEng = hSurface;
    {
        SURFOBJ *screenSurface=EngLockSurface(hSurface);
#ifdef NVX_NT4_NO_INITIAL_UPLOAD
        if (screenSurface && g_NvxEngineVersion < DDI_DRIVER_VERSION_NT5) {
            EngUnlockSurface(screenSurface);
            screenSurface = NULL;
        }
#endif
        if (screenSurface) {
            RECTL fullScreen={0,0,(LONG)ppdev->ScreenWidth,
                              (LONG)ppdev->ScreenHeight};
            (void)NvxUploadSurfaceRect(ppdev,screenSurface,&fullScreen,
                                       NVX_UPLOAD_KIND_COPYBITS);
            EngUnlockSurface(screenSurface);
        }
    }
    NvxGdiTrace(ppdev->hDriver,12,ppdev->ScreenWidth,ppdev->ScreenHeight,
                ppdev->BitsPerPixel);
    return hSurface;
}

VOID APIENTRY
DrvDisableSurface(
    IN DHPDEV dhpdev)
{
    DWORD ulTemp;
    VIDEO_MEMORY VideoMemory;
    PPDEV ppdev = (PPDEV)dhpdev;

    if (ppdev->hSurfEng)
    {
        EngDeleteSurface(ppdev->hSurfEng);
        ppdev->hSurfEng = NULL;
    }

    VideoMemory.RequestedVirtualAddress = ppdev->MappedFramebuffer;
    EngDeviceIoControl(ppdev->hDriver, IOCTL_VIDEO_UNMAP_VIDEO_MEMORY,
                       &VideoMemory, sizeof(VIDEO_MEMORY), NULL, 0, &ulTemp);
    if (ppdev->hDriver) {
        NvxDispFlushMiniportLog(ppdev->hDriver);
    }
    if (ppdev->ScreenPtr && !ppdev->DirectFramebuffer)
        EngFreeMem(ppdev->ScreenPtr);
    if (ppdev->PresentedPixels) EngFreeMem(ppdev->PresentedPixels);
    if (ppdev->CopyScratch) EngFreeMem(ppdev->CopyScratch);
    ppdev->CopyScratch=NULL;
    ppdev->CopyScratchBytes=0;
    ppdev->PresentedPixels=NULL;
    ppdev->PresentationValid=FALSE;
    ppdev->DirectFramebuffer=FALSE;
    ppdev->ScreenPtr = NULL;
    ppdev->MappedFramebuffer = NULL;
}

BOOL APIENTRY
DrvAssertMode(
    IN DHPDEV dhpdev,
    IN BOOL bEnable)
{
    PPDEV ppdev = (PPDEV)dhpdev;
    ULONG ulTemp;
    ULONG status;

    ppdev->PresentationValid=FALSE;
    NvxDispLogEvent(13,bEnable,ppdev->ModeIndex,0);
    if (bEnable)
    {
        ulTemp=0;
        status=EngDeviceIoControl(ppdev->hDriver, IOCTL_VIDEO_SET_CURRENT_MODE,
                                  &(ppdev->ModeIndex), sizeof(ULONG), NULL, 0, &ulTemp);
        NvxDispLogEvent(14,status,ppdev->ModeIndex,ulTemp);
        return !status;
    }
    else
    {
        ulTemp=0;
        status=EngDeviceIoControl(ppdev->hDriver, IOCTL_VIDEO_RESET_DEVICE,
                                  NULL, 0, NULL, 0, &ulTemp);
        NvxDispLogEvent(15,status,ulTemp,0);
        return !status;
    }
}

BOOL APIENTRY
DrvSetPalette(
    IN DHPDEV dhpdev,
    IN PALOBJ *ppalo,
    IN ULONG fl,
    IN ULONG iStart,
    IN ULONG cColors)
{
    PPDEV ppdev = (PPDEV)dhpdev;
    PVIDEO_CLUT pScreenClut;
    ULONG ulTemp;
    BOOL bResult;

    pScreenClut = (PVIDEO_CLUT)EngAllocMem(0, sizeof(VIDEO_CLUT) + (sizeof(ULONG) * 256), ALLOC_TAG);
    if (!pScreenClut)
        return FALSE;

    pScreenClut->FirstEntry = (USHORT)iStart;
    pScreenClut->NumEntries = (USHORT)cColors;

    if (ppalo)
    {
        PALOBJ_cGetColors(ppalo, iStart, cColors, (PULONG)pScreenClut->LookupTable);
    }
    else
    {
        memcpy(pScreenClut->LookupTable, ppdev->PaletteEntries + iStart, cColors * sizeof(PALETTEENTRY));
    }

    bResult = !EngDeviceIoControl(ppdev->hDriver, IOCTL_VIDEO_SET_COLOR_REGISTERS,
                                  pScreenClut, sizeof(VIDEO_CLUT) + (sizeof(ULONG) * cColors),
                                  NULL, 0, &ulTemp);

    EngFreeMem(pScreenClut);
    return bResult;
}

ULONG APIENTRY
DrvDitherColor(
    IN DHPDEV dhpdev,
    IN ULONG iMode,
    IN ULONG rgb,
    OUT ULONG *pul)
{
    return DCR_HALFTONE;
}

VOID APIENTRY
DrvSynchronize(
    IN DHPDEV dhpdev,
    IN RECTL *prcl)
{
    PPDEV ppdev=(PPDEV)dhpdev;
    SURFOBJ *pso;
    RECTL fullScreen;
    (void)prcl;
    if(!ppdev||!ppdev->hSurfEng) return;
    pso=EngLockSurface(ppdev->hSurfEng);
    if(!pso) return;
    fullScreen.left=0;fullScreen.top=0;
    fullScreen.right=(LONG)ppdev->ScreenWidth;
    fullScreen.bottom=(LONG)ppdev->ScreenHeight;
    (void)NvxUploadSurfaceRect(ppdev,pso,&fullScreen,
                               NVX_UPLOAD_KIND_COPYBITS);
    EngUnlockSurface(pso);
}

static volatile LONG g_NvxCursorDiagCount;

static VOID
NvxCursorLog(ULONG stage, ULONG value0, ULONG value1, ULONG value2)
{
    if (__sync_fetch_and_add(&g_NvxCursorDiagCount, 1) < 48)
        NvxDispLogEvent(stage, value0, value1, value2);
}

static VOID
NvxSetHardwareCursorVisible(PPDEV ppdev, BOOLEAN visible)
{
    ULONG request[4] = {0, 0, visible ? 1U : 0U, 0};
    ULONG bytes = 0;

    if (ppdev && ppdev->hDriver &&
        EngDeviceIoControl(ppdev->hDriver, 0x00230880UL, request,
                           sizeof(request), NULL, 0, &bytes) == 0)
        ppdev->HwCursorVisible = visible;
}

ULONG APIENTRY
DrvSetPointerShape(
    SURFOBJ *pso,
    SURFOBJ *psoMask,
    SURFOBJ *psoColor,
    XLATEOBJ *pxlo,
    LONG xHot,
    LONG yHot,
    LONG x,
    LONG y,
    RECTL *prcl,
    FLONG fl)
{
    PPDEV ppdev = (pso && pso->dhpdev) ? (PPDEV)pso->dhpdev : NULL;
    typedef struct { ULONG Width; ULONG Height; ULONG Visible; ULONG Reserved; ULONG Pixels[64 * 64]; } NVX_CURSOR_IMAGE_IOCTL;
    NVX_CURSOR_IMAGE_IOCTL *ioctlBuf;
    ULONG w = 0, h = 0, ix, iy, bytes = 0;
    BOOL ok = FALSE;

    NvxCursorLog(0x120, psoMask ? psoMask->iBitmapFormat : 0,
                 psoColor ? psoColor->iBitmapFormat : 0, fl);

    if ((fl & ~(SPS_CHANGE | SPS_ALPHA)) != 0 ||
        ((fl & SPS_ALPHA) && (psoMask || !psoColor ||
                              psoColor->iBitmapFormat != BMF_32BPP))) {
        NvxCursorLog(0x122, 1, fl,
                     psoColor ? psoColor->iBitmapFormat : 0);
        NvxSetHardwareCursorVisible(ppdev, FALSE);
        if (ppdev) ppdev->HwCursorActive = FALSE;
        {
            ULONG result = EngSetPointerShape(pso, psoMask, psoColor,
                pxlo, xHot, yHot, x, y, prcl, fl);
            if (ppdev && prcl && prcl->right > prcl->left &&
                prcl->bottom > prcl->top)
                (void)NvxUploadSurfaceRect(ppdev, pso, prcl,
                                           NVX_UPLOAD_KIND_COPYBITS);
            NvxCursorLog(0x124, result, (ULONG)x, (ULONG)y);
            return result;
        }
    }

    if (ppdev && ppdev->hDriver) {
        if (!psoMask && !psoColor) {
            NvxSetHardwareCursorVisible(ppdev, FALSE);
            ppdev->HwCursorActive = FALSE;
            return SPS_ACCEPT_NOEXCLUDE;
        }
        ioctlBuf = (NVX_CURSOR_IMAGE_IOCTL *)EngAllocMem(FL_ZERO_MEMORY, sizeof(*ioctlBuf), ALLOC_TAG);
        if (ioctlBuf) {
            if (psoColor &&
                psoColor->sizlBitmap.cx > 0 && psoColor->sizlBitmap.cy > 0 &&
                psoColor->sizlBitmap.cx <= 64 && psoColor->sizlBitmap.cy <= 64) {
                w = (ULONG)psoColor->sizlBitmap.cx;
                h = (ULONG)psoColor->sizlBitmap.cy;
                if ((fl & SPS_ALPHA) && psoColor->iBitmapFormat == BMF_32BPP && psoColor->pvScan0) {
                    for (iy = 0; iy < h; ++iy) {
                        const ULONG *src = (const ULONG *)((const BYTE *)psoColor->pvScan0 + iy * psoColor->lDelta);
                        for (ix = 0; ix < w; ++ix)
                            ioctlBuf->Pixels[iy * w + ix] = src[ix];
                    }
                    ok = TRUE;
                } else if (!(fl & SPS_ALPHA) && psoColor->pvScan0 &&
                           (psoColor->iBitmapFormat == BMF_32BPP ||
                           psoColor->iBitmapFormat == BMF_24BPP ||
                           psoColor->iBitmapFormat == BMF_16BPP ||
                           psoColor->iBitmapFormat == BMF_8BPP ||
                           psoColor->iBitmapFormat == BMF_4BPP)) {
                    for (iy = 0; iy < h; ++iy) {
                        const BYTE *src = (const BYTE *)psoColor->pvScan0 + iy * psoColor->lDelta;
                        const BYTE *andRow = (psoMask && psoMask->pvScan0 && psoMask->iBitmapFormat == BMF_1BPP)
                            ? ((const BYTE *)psoMask->pvScan0 + iy * psoMask->lDelta) : NULL;
                        for (ix = 0; ix < w; ++ix) {
                            ULONG raw = 0, rgb = 0;
                            BYTE maskBit = andRow ? ((andRow[ix >> 3] >> (7U - (ix & 7U))) & 1U) : 0U;
                            if (psoColor->iBitmapFormat == BMF_32BPP) {
                                raw = ((const ULONG *)src)[ix];
                                rgb = raw & 0x00FFFFFFUL;
                            } else if (psoColor->iBitmapFormat == BMF_24BPP) {
                                rgb = ((ULONG)src[ix * 3 + 2] << 16) | ((ULONG)src[ix * 3 + 1] << 8) | src[ix * 3];
                            } else if (psoColor->iBitmapFormat == BMF_16BPP) {
                                raw = ((const USHORT *)src)[ix];
                                rgb = pxlo ? XLATEOBJ_iXlate(pxlo, raw) :
                                    ((((raw >> 11) & 0x1F) * 255 / 31) << 16) |
                                    ((((raw >> 5) & 0x3F) * 255 / 63) << 8) |
                                    ((raw & 0x1F) * 255 / 31);
                            } else if (psoColor->iBitmapFormat == BMF_8BPP) {
                                raw = src[ix];
                                rgb = pxlo ? XLATEOBJ_iXlate(pxlo, raw) : (raw | (raw << 8) | (raw << 16));
                            } else {
                                raw = (ix & 1U) ? (src[ix >> 1] & 0x0FU) : (src[ix >> 1] >> 4);
                                rgb = pxlo ? XLATEOBJ_iXlate(pxlo, raw) : (raw * 0x111111UL);
                            }
                            ioctlBuf->Pixels[iy * w + ix] = (andRow && maskBit)
                                ? 0x00000000UL : (0xFF000000UL | (rgb & 0x00FFFFFFUL));
                        }
                    }
                    ok = TRUE;
                }
                } else if (!(fl & SPS_ALPHA) && psoMask && psoMask->pvScan0 && psoMask->iBitmapFormat == BMF_1BPP &&
                       psoMask->sizlBitmap.cx > 0 && psoMask->sizlBitmap.cy >= 2 &&
                       psoMask->sizlBitmap.cx <= 64 && (psoMask->sizlBitmap.cy / 2) <= 64) {
                w = (ULONG)psoMask->sizlBitmap.cx;
                h = (ULONG)(psoMask->sizlBitmap.cy / 2);
                for (iy = 0; iy < h; ++iy) {
                    const BYTE *andRow = (const BYTE *)psoMask->pvScan0 + iy * psoMask->lDelta;
                    const BYTE *xorRow = (const BYTE *)psoMask->pvScan0 + (iy + h) * psoMask->lDelta;
                    for (ix = 0; ix < w; ++ix) {
                        BYTE maskBit = (andRow[ix >> 3] >> (7U - (ix & 7U))) & 1U;
                        BYTE xorBit  = (xorRow[ix >> 3] >> (7U - (ix & 7U))) & 1U;
                        ULONG px;

                        /* Windows monochrome pointers use AND/XOR truth
                         * table semantics: 00=black, 01=white, 10=transparent,
                         * 11=invert. Alpha cursors cannot represent invert. */
                        if (maskBit && xorBit) {
                            ok = FALSE;
                            break;
                        }
                        if (!maskBit)
                            px = xorBit ? 0xFFFFFFFFUL : 0xFF000000UL;
                        else
                            px = 0x00000000UL;
                        ioctlBuf->Pixels[iy * w + ix] = px;
                    }
                    if (!ok && ix < w)
                        break;
                }
                if (ok || iy == h)
                    ok = TRUE;
            }
            if (ok) {
                ioctlBuf->Width = w;
                ioctlBuf->Height = h;
                /* The secondary PDEV uses negative X when the pointer is
                 * owned by another display. Upload its new shape without
                 * showing it there; DrvMovePointer restores visibility when
                 * the pointer returns to this PDEV. */
                ioctlBuf->Visible = x < 0 ? 0U : 1U;
                if (EngDeviceIoControl(ppdev->hDriver, 0x00230880UL,
                                       ioctlBuf, 16U + w * h * 4U, NULL, 0, &bytes) == 0) {
                    ppdev->CursorHotX = (ULONG)(xHot > 0 ? xHot : 0);
                    ppdev->CursorHotY = (ULONG)(yHot > 0 ? yHot : 0);
                    ppdev->HwCursorActive = TRUE;
                    ppdev->HwCursorVisible = ioctlBuf->Visible != 0;
                    if (ioctlBuf->Visible) {
                        { LONG pos[2] = { x - (LONG)ppdev->CursorHotX,
                                          y - (LONG)ppdev->CursorHotY };
                          ULONG moveStatus = EngDeviceIoControl(ppdev->hDriver,
                              0x00230884UL, pos, sizeof(pos), NULL, 0, &bytes);
                          NvxCursorLog(0x121, (w << 16) | h, moveStatus,
                              ((ULONG)ppdev->CursorHotX << 16) | ppdev->CursorHotY); }
                    } else {
                        NvxCursorLog(0x121, (w << 16) | h, 1,
                            ((ULONG)ppdev->CursorHotX << 16) | ppdev->CursorHotY);
                    }
                    EngFreeMem(ioctlBuf);
                    return SPS_ACCEPT_NOEXCLUDE;
                }
            }
            EngFreeMem(ioctlBuf);
        }
    }

    NvxCursorLog(0x122, 2, fl,
                 psoColor ? psoColor->iBitmapFormat :
                 (psoMask ? psoMask->iBitmapFormat : 0));
    /* Keep the last valid hardware cursor if NVKMS rejects a replacement.
     * Falling back here makes every subsequent pointer move upload a GDI
     * cursor rectangle to scanout, which is noticeably slower. */
    if (ppdev && ppdev->HwCursorActive && ppdev->HwCursorVisible)
        return SPS_ACCEPT_NOEXCLUDE;
    NvxSetHardwareCursorVisible(ppdev, FALSE);
    if (ppdev) ppdev->HwCursorActive = FALSE;
    {
        ULONG result = EngSetPointerShape(pso, psoMask, psoColor, pxlo,
                                          xHot, yHot, x, y, prcl, fl);
        if (ppdev && prcl && prcl->right > prcl->left &&
            prcl->bottom > prcl->top)
            (void)NvxUploadSurfaceRect(ppdev, pso, prcl,
                                       NVX_UPLOAD_KIND_COPYBITS);
        NvxCursorLog(0x124, result, (ULONG)x, (ULONG)y);
        return result;
    }
}

VOID APIENTRY
DrvMovePointer(
    SURFOBJ *pso,
    LONG x,
    LONG y,
    RECTL *prcl)
{
    PPDEV ppdev = (pso && pso->dhpdev) ? (PPDEV)pso->dhpdev : NULL;
    if (ppdev && ppdev->HwCursorActive && ppdev->hDriver) {
        ULONG bytes = 0;
        if (x < 0) {
            NvxSetHardwareCursorVisible(ppdev, FALSE);
        } else {
            LONG pos[2] = { x - (LONG)ppdev->CursorHotX,
                            y - (LONG)ppdev->CursorHotY };
            if (!ppdev->HwCursorVisible)
                NvxSetHardwareCursorVisible(ppdev, TRUE);
            {
                ULONG moveStatus = EngDeviceIoControl(ppdev->hDriver,
                    0x00230884UL, pos, sizeof(pos), NULL, 0, &bytes);
                NvxCursorLog(0x123, (ULONG)x, (ULONG)y,
                             (moveStatus << 2) | (ppdev->HwCursorVisible ? 2U : 0U) |
                             (ppdev->HwCursorActive ? 1U : 0U));
            }
        }
        return;
    }
    EngMovePointer(pso,x,y,prcl);
    if (ppdev && prcl && prcl->right > prcl->left &&
        prcl->bottom > prcl->top)
        (void)NvxUploadSurfaceRect(ppdev, pso, prcl,
                                   NVX_UPLOAD_KIND_COPYBITS);
}
