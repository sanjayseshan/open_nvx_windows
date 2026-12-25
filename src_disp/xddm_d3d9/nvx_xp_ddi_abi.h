/*
 * Windows 2000/XP DirectDraw display-driver ABI subset.
 * Field order follows Microsoft's ddrawint.h declarations for DD_HALINFO,
 * VIDEOMEMORYINFO, DDNTCORECAPS, and DD_GETDRIVERINFODATA. Keep this separate
 * from the Win98 DDHAL_GETDRIVERINFODATA ABI used by nvxdd9.dll.
 */
#ifndef NVX_XP_DDI_ABI_H
#define NVX_XP_DDI_ABI_H

#include <ddraw.h>

#define NVX_XP_DD_ROP_SPACE 8U
#define NVX_XP_D3D9_OFFSCREEN_HEAP_BYTES (16UL * 1024UL * 1024UL)
#define NVX_XP_DDHALINFO_ISPRIMARYDISPLAY 0x00000001UL
#define NVX_XP_DDHALINFO_GETDRIVERINFOSET 0x00000004UL
#define NVX_XP_DDHALINFO_GETDRIVERINFO2 0x00000008UL
#define NVX_XP_DDHAL_DRIVER_HANDLED 1UL
#define NVX_XP_DDHAL_DRIVER_NOTHANDLED 0UL

typedef struct _NVX_XP_VIDEOMEMORYINFO {
    ULONG_PTR fpPrimary;
    DWORD dwFlags;
    DWORD dwDisplayWidth;
    DWORD dwDisplayHeight;
    LONG lDisplayPitch;
    DDPIXELFORMAT ddpfDisplay;
    DWORD dwOffscreenAlign;
    DWORD dwOverlayAlign;
    DWORD dwTextureAlign;
    DWORD dwZBufferAlign;
    DWORD dwAlphaAlign;
    PVOID pvPrimary;
} NVX_XP_VIDEOMEMORYINFO;

typedef struct _NVX_XP_DDNTCORECAPS {
    DWORD dwSize;
    DWORD dwCaps;
    DWORD dwCaps2;
    DWORD dwCKeyCaps;
    DWORD dwFXCaps;
    DWORD dwFXAlphaCaps;
    DWORD dwPalCaps;
    DWORD dwSVCaps;
    DWORD dwAlphaBltConstBitDepths;
    DWORD dwAlphaBltPixelBitDepths;
    DWORD dwAlphaBltSurfaceBitDepths;
    DWORD dwAlphaOverlayConstBitDepths;
    DWORD dwAlphaOverlayPixelBitDepths;
    DWORD dwAlphaOverlaySurfaceBitDepths;
    DWORD dwZBufferBitDepths;
    DWORD dwVidMemTotal;
    DWORD dwVidMemFree;
    DWORD dwMaxVisibleOverlays;
    DWORD dwCurrVisibleOverlays;
    DWORD dwNumFourCCCodes;
    DWORD dwAlignBoundarySrc;
    DWORD dwAlignSizeSrc;
    DWORD dwAlignBoundaryDest;
    DWORD dwAlignSizeDest;
    DWORD dwAlignStrideAlign;
    DWORD dwRops[NVX_XP_DD_ROP_SPACE];
    DDSCAPS ddsCaps;
    DWORD dwMinOverlayStretch;
    DWORD dwMaxOverlayStretch;
    DWORD dwMinLiveVideoStretch;
    DWORD dwMaxLiveVideoStretch;
    DWORD dwMinHwCodecStretch;
    DWORD dwMaxHwCodecStretch;
    DWORD dwReserved1;
    DWORD dwReserved2;
    DWORD dwReserved3;
    DWORD dwSVBCaps;
    DWORD dwSVBCKeyCaps;
    DWORD dwSVBFXCaps;
    DWORD dwSVBRops[NVX_XP_DD_ROP_SPACE];
    DWORD dwVSBCaps;
    DWORD dwVSBCKeyCaps;
    DWORD dwVSBFXCaps;
    DWORD dwVSBRops[NVX_XP_DD_ROP_SPACE];
    DWORD dwSSBCaps;
    DWORD dwSSBCKeyCaps;
    DWORD dwSSBFXCaps;
    DWORD dwSSBRops[NVX_XP_DD_ROP_SPACE];
    DWORD dwMaxVideoPorts;
    DWORD dwCurrVideoPorts;
    DWORD dwSVBCaps2;
} NVX_XP_DDNTCORECAPS;

typedef struct _NVX_XP_DD_GETDRIVERINFODATA {
    PVOID dhpdev;
    DWORD dwSize;
    DWORD dwFlags;
    GUID guidInfo;
    DWORD dwExpectedSize;
    PVOID lpvData;
    DWORD dwActualSize;
    HRESULT ddRVal;
} NVX_XP_DD_GETDRIVERINFODATA;

typedef DWORD (WINAPI *NVX_XP_DD_GETDRIVERINFO)(
    NVX_XP_DD_GETDRIVERINFODATA *data);

typedef struct _DD_HALINFO {
    DWORD dwSize;
    NVX_XP_VIDEOMEMORYINFO vmiData;
    NVX_XP_DDNTCORECAPS ddCaps;
    NVX_XP_DD_GETDRIVERINFO GetDriverInfo;
    DWORD dwFlags;
    PVOID lpD3DGlobalDriverData;
    PVOID lpD3DHALCallbacks;
    PVOID lpD3DBufCallbacks;
} DD_HALINFO;

/* GUID_D3DCallbacks and GUID_D3DCallbacks3 from the XP DirectDraw DDK. */
static const GUID NVX_XP_GUID_D3D_CALLBACKS =
    {0x7bf06990,0x8794,0x11d0,{0x91,0x39,0x08,0x00,0x36,0xd2,0xef,0x02}};
static const GUID NVX_XP_GUID_D3D_CALLBACKS3 =
    {0xddf41230,0xec0a,0x11d0,{0xa9,0xb6,0x00,0xaa,0x00,0xc0,0x99,0x3e}};

#endif
