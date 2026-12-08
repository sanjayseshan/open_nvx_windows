#include "nvx_nouveau_device.h"

#include <string.h>

#define NVX_TU102_3D_CLASS 0x0000c597U
#define NVX_GA100_3D_CLASS 0x0000c697U
#define NVX_AMPERE_B_3D_CLASS 0x0000c797U

static int
nvx_nouveau_supported_3d_class(uint32_t class_3d)
{
   return class_3d == NVX_TU102_3D_CLASS ||
          class_3d == NVX_GA100_3D_CLASS ||
          class_3d == NVX_AMPERE_B_3D_CLASS;
}

#ifdef _WIN32
#include "nvx_winsys_win32.h"
#endif

int
NvxNouveauDeviceInitFromWinsys(NVX_NOUVEAU_DEVICE *device,
                               const NVX_WINSYS_DEVICE *winsys)
{
   uint32_t chipset;
   int openrm;

   openrm = winsys && winsys->OpenRmReady &&
            winsys->OpenRmClientHandle && winsys->OpenRmDeviceHandle &&
            winsys->OpenRmSubdeviceHandle && winsys->OpenRmGraphUnits;

   if (!device || !winsys || !winsys->escape || !winsys->opaque ||
       winsys->caps.Version != NVX_3D_ABI_VERSION ||
       winsys->caps.Size != sizeof(winsys->caps) ||
       !nvx_nouveau_supported_3d_class(winsys->caps.GraphicsClass) ||
       (!openrm && (
        !(winsys->caps.Features & NVX_3D_FEATURE_GR_CHANNEL) ||
        !(winsys->caps.Features & NVX_3D_FEATURE_USER_ALLOC) ||
        !(winsys->caps.Features & NVX_3D_FEATURE_UPLOAD) ||
        !(winsys->caps.Features & NVX_3D_FEATURE_DOWNLOAD))) ||
       !winsys->caps.VramApertureBytes)
      return 0;

   /* Chipset identity comes from PMC_BOOT_0 in the miniport. PCI product IDs
    * are not a reliable generation discriminator across mobile/revisions. */
   chipset = winsys->caps.Chipset;
   if (!chipset ||
       ((chipset & 0x1f0U) != 0x160U &&
        (chipset & 0x1f0U) != 0x170U &&
        (chipset & 0x1f0U) != 0x180U &&
        (chipset & 0x1f0U) != 0x190U))
      return 0;

   memset(device, 0, sizeof(*device));
   device->winsys = *winsys;
   device->device_id = winsys->caps.DeviceId;
   device->chipset = chipset;
   device->class_3d = winsys->caps.GraphicsClass;
   device->vram_aperture_bytes = winsys->caps.VramApertureBytes;
   device->gart_size = winsys->caps.GartBytes;
   return 1;
}

#ifdef _WIN32
int
NvxNouveauDeviceInitHdc(NVX_NOUVEAU_DEVICE *device, HDC hdc)
{
   NVX_WINSYS_DEVICE winsys;

   if (!NvxWinsysInitHdc(&winsys, hdc))
      return 0;
   return NvxNouveauDeviceInitFromWinsys(device, &winsys);
}
#endif
