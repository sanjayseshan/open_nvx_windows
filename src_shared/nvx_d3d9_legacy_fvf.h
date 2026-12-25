/* Shared fixed-function FVF contract for the separate XDDM and Win9x DDI
 * adapters. Keep this header independent of D3D/DDI structures so the XP
 * kernel validator and both user-mode render paths use identical strides. */
#ifndef NVX_D3D9_LEGACY_FVF_H
#define NVX_D3D9_LEGACY_FVF_H

#define NVX_D3D9_LEGACY_FVF_XYZRHW_DIFFUSE          0x00000044UL
#define NVX_D3D9_LEGACY_FVF_XYZRHW_DIFFUSE_TEX1     0x00000144UL
#define NVX_D3D9_LEGACY_FVF_XYZ_DIFFUSE             0x00000042UL
#define NVX_D3D9_LEGACY_FVF_XYZ_DIFFUSE_TEX1        0x00000142UL
#define NVX_D3D9_LEGACY_FVF_XYZ_NORMAL_DIFFUSE      0x00000052UL
#define NVX_D3D9_LEGACY_FVF_XYZ_NORMAL_DIFFUSE_TEX1 0x00000152UL
#define NVX_D3D9_LEGACY_FVF_XYZ_NORMAL_DIFFUSE_SPECULAR \
    0x000000d2UL
#define NVX_D3D9_LEGACY_FVF_XYZ_NORMAL_DIFFUSE_SPECULAR_TEX1 \
    0x000001d2UL
#define NVX_D3D9_LEGACY_MAX_VERTEX_STRIDE 40U

#define NVX_D3D9_LEGACY_FORMAT_A8R8G8B8 21UL
#define NVX_D3D9_LEGACY_FORMAT_X8R8G8B8 22UL
#define NVX_D3D9_LEGACY_FORMAT_R5G6B5  23UL
#define NVX_D3D9_LEGACY_RGB565_RMASK 0x0000f800UL
#define NVX_D3D9_LEGACY_RGB565_GMASK 0x000007e0UL
#define NVX_D3D9_LEGACY_RGB565_BMASK 0x0000001fUL
#define NVX_D3D9_LEGACY_RGB888_RMASK 0x00ff0000UL
#define NVX_D3D9_LEGACY_RGB888_GMASK 0x0000ff00UL
#define NVX_D3D9_LEGACY_RGB888_BMASK 0x000000ffUL
#define NVX_D3D9_LEGACY_A8_MASK 0xff000000UL

static __inline DWORD
NvxD3d9LegacyFvfStride(DWORD fvf)
{
    switch (fvf) {
    case NVX_D3D9_LEGACY_FVF_XYZRHW_DIFFUSE: return 20U;
    case NVX_D3D9_LEGACY_FVF_XYZRHW_DIFFUSE_TEX1: return 28U;
    case NVX_D3D9_LEGACY_FVF_XYZ_DIFFUSE: return 16U;
    case NVX_D3D9_LEGACY_FVF_XYZ_DIFFUSE_TEX1: return 24U;
    case NVX_D3D9_LEGACY_FVF_XYZ_NORMAL_DIFFUSE: return 28U;
    case NVX_D3D9_LEGACY_FVF_XYZ_NORMAL_DIFFUSE_TEX1: return 36U;
    case NVX_D3D9_LEGACY_FVF_XYZ_NORMAL_DIFFUSE_SPECULAR: return 32U;
    case NVX_D3D9_LEGACY_FVF_XYZ_NORMAL_DIFFUSE_SPECULAR_TEX1: return 40U;
    default: return 0U;
    }
}

/* Validate the RGB channel layout shared by legacy render targets and
 * texture uploads. Alpha is accepted only as a full high byte. */
static __inline DWORD
NvxD3d9LegacyRgbFormat(DWORD bitCount, DWORD redMask, DWORD greenMask,
                       DWORD blueMask, DWORD alphaMask, BOOL alphaPixels,
                       DWORD *bytesPerPixel)
{
    if (!bytesPerPixel)
        return 0U;
    if (bitCount == 16U && redMask == NVX_D3D9_LEGACY_RGB565_RMASK &&
        greenMask == NVX_D3D9_LEGACY_RGB565_GMASK &&
        blueMask == NVX_D3D9_LEGACY_RGB565_BMASK && !alphaPixels &&
        alphaMask == 0U) {
        *bytesPerPixel = 2U;
        return NVX_D3D9_LEGACY_FORMAT_R5G6B5;
    }
    if (bitCount == 32U && redMask == NVX_D3D9_LEGACY_RGB888_RMASK &&
        greenMask == NVX_D3D9_LEGACY_RGB888_GMASK &&
        blueMask == NVX_D3D9_LEGACY_RGB888_BMASK) {
        if (alphaPixels && alphaMask == NVX_D3D9_LEGACY_A8_MASK) {
            *bytesPerPixel = 4U;
            return NVX_D3D9_LEGACY_FORMAT_A8R8G8B8;
        }
        if (!alphaPixels && alphaMask == 0U) {
            *bytesPerPixel = 4U;
            return NVX_D3D9_LEGACY_FORMAT_X8R8G8B8;
        }
    }
    return 0U;
}

#endif
