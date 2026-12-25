#include "nvx_winsys_win32.h"
#include <string.h>
#include <stdlib.h>
#if defined(NVX_WIN98_DIOC)
#include "nvx_winsys_win9x.h"
#endif

#if !defined(NVX_WIN98_DIOC)
/* The transport DC belongs to one display device. A process that changes the
 * display mode (3DMark05 going fullscreen) can leave the old DC unable to
 * reach the miniport: every escape then returns 0 and all GPU allocation
 * fails. Keep the device name and re-create the DC when an escape fails. */
typedef struct nvx_hdc_transport {
   HDC hdc;
   char device[CCHDEVICENAME];
} nvx_hdc_transport;

static int
nvx_winsys_escape_hdc(void *opaque, uint32_t escape, uint32_t input_bytes,
                      const void *input, uint32_t output_bytes, void *output)
{
   nvx_hdc_transport *t = (nvx_hdc_transport *)opaque;
   /* Preserve ExtEscape's numeric result. Readback callers use it to verify
    * the exact byte count, while other ABI calls only test for nonzero. */
   int r = ExtEscape(t->hdc, (int)escape, (int)input_bytes, (LPCSTR)input,
                     (int)output_bytes, (LPSTR)output);
   if (r <= 0) {
      HDC fresh = CreateDCA("DISPLAY", t->device, NULL, NULL);
      if (fresh) {
         int r2 = ExtEscape(fresh, (int)escape, (int)input_bytes, (LPCSTR)input,
                            (int)output_bytes, (LPSTR)output);
         if (r2 > 0) {
            DeleteDC(t->hdc);
            t->hdc = fresh;
            return r2;
         }
         DeleteDC(fresh);
      }
   }
   return r;
}

static void
nvx_winsys_release_hdc(void *opaque)
{
   nvx_hdc_transport *t = (nvx_hdc_transport *)opaque;
   DeleteDC(t->hdc);
   free(t);
}
#endif

int
NvxWinsysInitHdc(NVX_WINSYS_DEVICE *device, HDC hdc)
{
#if defined(NVX_WIN98_DIOC)
   /* Win9x has no XDDM miniport escape callback behind this HDC. Use the
    * synchronous DIOC transport to the NVX VxD while keeping Mesa's existing
    * winsys and miniport ABI unchanged. */
   (void)hdc;
   return NvxWinsysInitWin9xVxd(device);
#else
   HDC transport;
   nvx_hdc_transport *tp;
   MONITORINFOEXA monitor;
   HWND window;
   if (!device)
      return 0;
   memset(device, 0, sizeof(*device));
   if (!hdc) {
      device->InitFailure = NVX_WINSYS_INIT_HDC_MISSING;
      return 0;
   }
   /* WineD3D destroys its adapter-probe window/DC while Mesa retains the
    * process screen. Own the transport DC for the whole client lifetime. */
   memset(&monitor, 0, sizeof(monitor));
   monitor.cbSize = sizeof(monitor);
   window = WindowFromDC(hdc);
   if (!GetMonitorInfoA(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY),
                        (MONITORINFO *)&monitor)) {
      device->InitFailure = NVX_WINSYS_INIT_HDC_MONITOR;
      return 0;
   }
   transport = CreateDCA("DISPLAY", monitor.szDevice, NULL, NULL);
   if (!transport) {
      device->InitFailure = NVX_WINSYS_INIT_HDC_CREATE;
      return 0;
   }
   tp = (nvx_hdc_transport *)calloc(1, sizeof(*tp));
   if (!tp) {
      DeleteDC(transport);
      return 0;
   }
   tp->hdc = transport;
   lstrcpynA(tp->device, monitor.szDevice, sizeof(tp->device));
   if (!NvxWinsysInit(device, nvx_winsys_escape_hdc, tp)) {
      DeleteDC(transport);
      free(tp);
      return 0;
   }
   device->release_transport = nvx_winsys_release_hdc;
   return 1;
#endif
}
