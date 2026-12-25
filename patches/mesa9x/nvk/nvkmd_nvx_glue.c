/* Glue for linking the shared NVX user-mode winsys (nvx_winsys.c) into NVK.
 * nvx_winsys.c still references two nvc0/Gallium-era hooks that live in the
 * Gallium nouveau winsys; NVK has neither the BO sub-allocator pool nor the
 * WGL pushbuf recorder, so they are no-ops here.
 * SPDX-License-Identifier: MIT
 */
#include <stdint.h>

struct NVX_WINSYS_DEVICE;

void NvxWglRecordNouveauPushbufItem(uint32_t kind, uint32_t index,
                                    uint32_t a, uint32_t b, uint32_t c,
                                    uint32_t d, uint32_t e, uint32_t f);

void
NvxWglRecordNouveauPushbufItem(uint32_t kind, uint32_t index,
                               uint32_t a, uint32_t b, uint32_t c,
                               uint32_t d, uint32_t e, uint32_t f)
{
   (void)kind; (void)index; (void)a; (void)b; (void)c; (void)d; (void)e;
   (void)f;
}

void NvxNouveauBoPoolFlush(struct NVX_WINSYS_DEVICE *device);

void
NvxNouveauBoPoolFlush(struct NVX_WINSYS_DEVICE *device)
{
   (void)device;
}

/* nvx_winsys_win9x.c (the Win9x DIOC transport) records init failures in the
 * WGL ICD's diagnostics; NVK logs them itself (nvx_nvk_log). */
void NvxWglRecordMesaInitFailure(const char *stage, int error);

void
NvxWglRecordMesaInitFailure(const char *stage, int error)
{
   (void)stage; (void)error;
}
