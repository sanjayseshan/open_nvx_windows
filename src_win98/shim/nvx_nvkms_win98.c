/* Win98 currently reuses the miniport's existing display/mode path.  Keep
 * the shared miniport's optional NVKMS hooks linkable while bring-up focuses
 * on the upstream RM and GR submission path.  These fail closed so this
 * bridge never reports an NVKMS operation that did not reach the hardware. */
#include "miniport.h"
#include "nvx_gsp.h"

BOOLEAN nvx_nvkms_attach(PNVX_DEVICE_EXTENSION owner)
{
    (void)owner;
    return FALSE;
}

void nvx_nvkms_detach(PNVX_DEVICE_EXTENSION owner)
{
    (void)owner;
}

BOOLEAN nvx_nvkms_set_mode(PNVX_DEVICE_EXTENSION owner, NvU32 displayIndex,
                           NvU32 head, const NVX_DISPLAY_TIMING *timing,
                           NvU32 width, NvU32 height, NvU32 pitch,
                           NvU64 framebufferAddress)
{
    (void)owner;
    (void)displayIndex;
    (void)head;
    (void)timing;
    (void)width;
    (void)height;
    (void)pitch;
    (void)framebufferAddress;
    return FALSE;
}

BOOLEAN nvx_nvkms_set_cursor_image(PNVX_DEVICE_EXTENSION owner,
                                   const ULONG *argbPixels, ULONG width,
                                   ULONG height, BOOLEAN visible,
                                   ULONG displayIndex, ULONG head)
{
    (void)owner;
    (void)argbPixels;
    (void)width;
    (void)height;
    (void)visible;
    (void)displayIndex;
    (void)head;
    return FALSE;
}

BOOLEAN nvx_nvkms_move_cursor(PNVX_DEVICE_EXTENSION owner, LONG x, LONG y,
                              ULONG displayIndex, ULONG head)
{
    (void)owner;
    (void)x;
    (void)y;
    (void)displayIndex;
    (void)head;
    return FALSE;
}
