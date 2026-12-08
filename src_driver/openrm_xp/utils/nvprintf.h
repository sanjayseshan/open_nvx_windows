#ifndef NVX_OPENRM_XP_PRINTF_H
#define NVX_OPENRM_XP_PRINTF_H
/* Keep upstream levels and helper macros while routing RM diagnostics to the
 * miniport logger only after a production logging backend is available. */
#include <libraries/utils/nvprintf.h>
#undef NV_PRINTF
#define NV_PRINTF(...) ((void)0)
#endif
