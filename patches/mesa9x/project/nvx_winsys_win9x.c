#include <string.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>

#include "nvx_winsys_win9x.h"

void NvxWglRecordMesaInitFailure(const char *stage, int error);

#define NVX_FILE_DEVICE_VIDEO 0x00000023U
#define NVX_METHOD_BUFFERED 0U
#define NVX_FILE_ANY_ACCESS 0U
#define NVX_CTL_CODE(device, function, method, access) \
   (((device) << 16) | ((access) << 14) | ((function) << 2) | (method))

#define NVX_IOCTL_3D_QUERY_CAPS       NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x207, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_ALLOC_BUFFER     NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x208, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_SUBMIT           NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x209, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_WAIT_FENCE       NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x20a, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_FREE_BUFFER      NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x20b, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_UPLOAD_BUFFER    NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x20c, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_READBACK_BUFFER  NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x20d, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_NVC0_CLEAR       NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x20e, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_DOWNLOAD_BUFFER  NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x20f, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_VALIDATE_BATCH   NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x210, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_NATIVE_CLEAR     NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x211, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_CLIENT_OPEN      NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x212, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_CLIENT_CLOSE     NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x213, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_CHANNEL_LEASE    NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x214, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_SUBMIT_BATCH     NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x215, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_PRESENT_COPY     NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x216, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_UPLOAD_SPANS     NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x217, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_PRESENT_BATCH    NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x218, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_MAP_BUFFER       NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x219, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_OPENRM_RMAPI        NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x21b, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_NVK_EXEC         NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x260, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_NVK_WAIT         NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x261, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)
#define NVX_IOCTL_3D_IMPORT_RM        NVX_CTL_CODE(NVX_FILE_DEVICE_VIDEO, 0x262, NVX_METHOD_BUFFERED, NVX_FILE_ANY_ACCESS)

static DWORD
nvx_win9x_ioctl(uint32_t escape)
{
   switch (escape) {
   case NVX_ESCAPE_OPENRM_RMAPI: return NVX_IOCTL_OPENRM_RMAPI;
   case NVX_ESCAPE_3D_QUERY_CAPS: return NVX_IOCTL_3D_QUERY_CAPS;
   case NVX_ESCAPE_3D_ALLOC: return NVX_IOCTL_3D_ALLOC_BUFFER;
   case NVX_ESCAPE_3D_SUBMIT: return NVX_IOCTL_3D_SUBMIT;
   case NVX_ESCAPE_3D_WAIT: return NVX_IOCTL_3D_WAIT_FENCE;
   case NVX_ESCAPE_3D_FREE: return NVX_IOCTL_3D_FREE_BUFFER;
   case NVX_ESCAPE_3D_UPLOAD: return NVX_IOCTL_3D_UPLOAD_BUFFER;
   case NVX_ESCAPE_3D_READBACK: return NVX_IOCTL_3D_READBACK_BUFFER;
   case NVX_ESCAPE_3D_NVC0_CLEAR: return NVX_IOCTL_3D_NVC0_CLEAR;
   case NVX_ESCAPE_3D_DOWNLOAD: return NVX_IOCTL_3D_DOWNLOAD_BUFFER;
   case NVX_ESCAPE_3D_VALIDATE_BATCH: return NVX_IOCTL_3D_VALIDATE_BATCH;
   case NVX_ESCAPE_3D_NVC0_NATIVE_CLEAR: return NVX_IOCTL_3D_NATIVE_CLEAR;
   case NVX_ESCAPE_3D_CLIENT_OPEN: return NVX_IOCTL_3D_CLIENT_OPEN;
   case NVX_ESCAPE_3D_CLIENT_CLOSE: return NVX_IOCTL_3D_CLIENT_CLOSE;
   case NVX_ESCAPE_3D_CHANNEL_LEASE: return NVX_IOCTL_3D_CHANNEL_LEASE;
   case NVX_ESCAPE_3D_SUBMIT_BATCH: return NVX_IOCTL_3D_SUBMIT_BATCH;
   case NVX_ESCAPE_3D_PRESENT_COPY: return NVX_IOCTL_3D_PRESENT_COPY;
   case NVX_ESCAPE_3D_UPLOAD_SPANS: return NVX_IOCTL_3D_UPLOAD_SPANS;
   case NVX_ESCAPE_3D_PRESENT_BATCH: return NVX_IOCTL_3D_PRESENT_BATCH;
   case NVX_ESCAPE_3D_MAP_BUFFER: return NVX_IOCTL_3D_MAP_BUFFER;
   case NVX_ESCAPE_3D_NVK_EXEC: return NVX_IOCTL_3D_NVK_EXEC;
   case NVX_ESCAPE_3D_NVK_WAIT: return NVX_IOCTL_3D_NVK_WAIT;
   case NVX_ESCAPE_3D_IMPORT_RM: return NVX_IOCTL_3D_IMPORT_RM;
   default: return 0;
   }
}

static HANDLE g_nvx_vxd_saved;

static int
nvx_winsys_escape_vxd(void *opaque, uint32_t escape, uint32_t input_bytes,
                      const void *input, uint32_t output_bytes, void *output)
{
   HANDLE vxd = (HANDLE)opaque;
   DWORD ioctl_code = nvx_win9x_ioctl(escape);
   DWORD bytes_returned = 0;
   static HANDLE reopened;
   static unsigned long ncalls;
   ncalls++;
   if (reopened) vxd = reopened;
   if ((ncalls & 1023) == 0) {
      /* Handle-leak probe: Win9x hands out the lowest free slot, so a value
       * that climbs over time means the process is leaking handles. */
      static int nprobe;
      HANDLE pe = CreateEventA(NULL, FALSE, FALSE, NULL);
      if (pe) CloseHandle(pe);
      if (nprobe++ < 300) {
         HANDLE f = CreateFileA("C:\\nvx_handles.log", GENERIC_WRITE, 0, NULL,
                                OPEN_ALWAYS, 0, NULL);
         if (f != INVALID_HANDLE_VALUE) {
            char b[96]; DWORD n;
            SetFilePointer(f, 0, NULL, FILE_END);
            n = wsprintfA(b, "t=%lu ncalls=%lu probe=%lx\r\n", GetTickCount(),
                          ncalls, (DWORD)pe);
            WriteFile(f, b, n, &n, NULL);
            {
               /* Win98 PDB (fs:[0x30]) +0x44 -> handle table {count, {flags,obj}[]};
                * each K32 object starts with its type byte. Histogram live types. */
               DWORD pdb = 0, *tbl, cnt, i, hist[32];
               char hb[400]; int hn;
               __asm__ volatile("movl %%fs:0x30, %0" : "=r"(pdb));
               memset(hist, 0, sizeof(hist));
               tbl = (pdb && !IsBadReadPtr((void *)(pdb + 0x44), 4)) ? *(DWORD **)(pdb + 0x44) : NULL;
               cnt = (tbl && !IsBadReadPtr(tbl, 4)) ? tbl[0] : 0;
               if (cnt > 0x40000) cnt = 0;
               if (cnt && IsBadReadPtr(tbl, 4 + cnt * 8)) cnt = 0;
               for (i = 0; i < cnt; ++i) {
                  DWORD obj = tbl[1 + i * 2 + 1];
                  if (!obj) continue;
                  if (IsBadReadPtr((void *)obj, 1)) { hist[31]++; continue; }
                  hist[*(BYTE *)obj & 31]++;
               }
               hn = wsprintfA(hb, "  pdb=%lx tbl=%p cnt=%lu types:", pdb, tbl, cnt);
               for (i = 0; i < 32; ++i)
                  if (hist[i]) hn += wsprintfA(hb + hn, " %lu=%lu", i, hist[i]);
               hn += wsprintfA(hb + hn, "\r\n");
               WriteFile(f, hb, hn, &n, NULL);
            }
            CloseHandle(f);
         }
      }
   }

   if (!vxd || vxd == INVALID_HANDLE_VALUE || !ioctl_code ||
       (input_bytes && !input) || (output_bytes && !output))
      return 0;

   if (!DeviceIoControl(vxd, ioctl_code, (LPVOID)input, input_bytes,
                        output, output_bytes, &bytes_returned, NULL) ||
       (output_bytes && bytes_returned != output_bytes)) {
      static int nfail;
      DWORD e0 = GetLastError();
      if (e0 == 6 && !reopened) {
         HANDLE nh = CreateFileA("\\\\.\\NVX", 0, 0, NULL, 0, FILE_FLAG_DELETE_ON_CLOSE, NULL);
         DWORD ne = GetLastError(), nb = 0;
         int ok = (nh != INVALID_HANDLE_VALUE) &&
                  DeviceIoControl(nh, ioctl_code, (LPVOID)input, input_bytes, output, output_bytes, &nb, NULL);
         HANDLE f = CreateFileA("C:\\nvx_esc_fail.log", GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, 0, NULL);
         if (f != INVALID_HANDLE_VALUE) {
            char b[96]; DWORD n;
            SetFilePointer(f, 0, NULL, FILE_END);
            n = wsprintfA(b, "reopen h=%lx ok=%d err=%lu ncalls=%lu t=%lu\r\n", (DWORD)nh, ok, ne, ncalls, GetTickCount());
            WriteFile(f, b, n, &n, NULL); CloseHandle(f);
         }
         if (ok) { reopened = nh; return output_bytes ? (int)nb : 1; }
      }
      HANDLE probe = CreateEventA(NULL, FALSE, FALSE, NULL);
      DWORD ft = (DWORD)probe; if (probe) CloseHandle(probe);
      if (nfail < 400 && escape != 0x8021) {
         char b[160]; DWORD n, e = e0;
         HANDLE f = CreateFileA("C:\\nvx_esc_fail.log", GENERIC_WRITE, 0, NULL,
                                OPEN_ALWAYS, 0, NULL);
         nfail++;
         if (f != INVALID_HANDLE_VALUE) {
            SetFilePointer(f, 0, NULL, FILE_END);
            n = wsprintfA(b, "t=%lu ft=%lu h=%lx saved=%lx esc=%x ioctl=%x err=%lu ret=%lu want=%lu in=%lu\r\n",
                          GetTickCount(), ft, (DWORD)vxd, (DWORD)g_nvx_vxd_saved, escape, ioctl_code, e, bytes_returned, output_bytes, input_bytes);
            WriteFile(f, b, n, &n, NULL);
            CloseHandle(f);
         }
      }
      return 0;
   }
   /* Match the XP transport's return convention: exact output bytes when
    * present, and a nonzero success marker for successful no-output calls. */
   return output_bytes ? (int)bytes_returned : 1;
}

static void
nvx_winsys_release_vxd(void *opaque)
{
   HANDLE vxd = (HANDLE)opaque;
   {
      HANDLE f = CreateFileA("C:\\nvx_esc_fail.log", GENERIC_WRITE, 0, NULL, OPEN_ALWAYS, 0, NULL);
      if (f != INVALID_HANDLE_VALUE) {
         char b[64]; DWORD n;
         SetFilePointer(f, 0, NULL, FILE_END);
         n = wsprintfA(b, "t=%lu release_vxd h=%lx\r\n", GetTickCount(), (DWORD)vxd);
         WriteFile(f, b, n, &n, NULL); CloseHandle(f);
      }
   }
   if (vxd && vxd != INVALID_HANDLE_VALUE)
      CloseHandle(vxd);
}

int
NvxWinsysInitWin9xVxd(NVX_WINSYS_DEVICE *device)
{
   HANDLE vxd;

   if (!device)
      return 0;
   /* Win9x exposes a VxD DIOC endpoint with the legacy CreateFile form used
    * by nvxload/attach_sec: zero access/share/creation and
    * FILE_FLAG_DELETE_ON_CLOSE. WDM-style OPEN_EXISTING plus GENERIC_READ/
    * GENERIC_WRITE is rejected by the VxD loader (ERROR_NOT_SUPPORTED), so
    * no 3D caps or client-open IOCTL ever reached the shared miniport. */
   vxd = CreateFileA("\\\\.\\NVX", 0, 0, NULL, 0,
                     FILE_FLAG_DELETE_ON_CLOSE, NULL);
   g_nvx_vxd_saved = vxd;
   if (vxd == INVALID_HANDLE_VALUE) {
      NvxWglRecordMesaInitFailure("Win98 VxD CreateFile", (int)GetLastError());
      return 0;
   }

   if (!NvxWinsysInit(device, nvx_winsys_escape_vxd, vxd)) {
      NvxWglRecordMesaInitFailure("Win98 VxD caps/client-open DIOC",
                                  (int)GetLastError());
      CloseHandle(vxd);
      return 0;
   }
   device->release_transport = nvx_winsys_release_vxd;
   return 1;
}
