#ifndef NVX_DPLIB_H
#define NVX_DPLIB_H

#ifdef __cplusplus
extern "C" {
#endif
#include "nvx_gsp.h"
#ifdef __cplusplus
}
#endif

#if defined(NVX_OPENRM_FULL_RM)
extern "C" {
BOOLEAN nvx_dplib_initialize(PNVX_DEVICE_EXTENSION owner);
VOID nvx_dplib_shutdown(PNVX_DEVICE_EXTENSION owner);
BOOLEAN nvx_dplib_notify(PNVX_DEVICE_EXTENSION owner, ULONG displayId,
                         BOOLEAN connected);
BOOLEAN nvx_dplib_attach_begin(PNVX_DEVICE_EXTENSION owner, ULONG displayId,
                               ULONG head,
                               const NVX_DISPLAY_TIMING *timing);
VOID nvx_dplib_attach_end(PNVX_DEVICE_EXTENSION owner, ULONG displayId,
                          BOOLEAN cancelled);
}
#endif

#endif
