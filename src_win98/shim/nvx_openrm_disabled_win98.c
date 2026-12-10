/* Explicit link-time fallback for the legacy Win98 GSP profile.  The shared
 * miniport includes several OpenRM diagnostic call sites in that build; make
 * them fail closed instead of leaving accidental unresolved imports. */
#include "miniport.h"
#include "nvx_gsp.h"

BOOLEAN nvx_openrm_isr(PNVX_DEVICE_EXTENSION owner, PBOOLEAN queueDpc)
{
    (void)owner;
    if (queueDpc)
        *queueDpc = FALSE;
    return FALSE;
}

VOID nvx_openrm_isr_dpc(PNVX_DEVICE_EXTENSION owner)
{
    (void)owner;
}

BOOLEAN nvx_openrm_isr_top_pending(PNVX_DEVICE_EXTENSION owner)
{
    (void)owner;
    return FALSE;
}

BOOLEAN nvx_openrm_core_control(PNVX_DEVICE_EXTENSION owner, ULONG object,
                                ULONG command, PVOID parameters,
                                ULONG parametersSize)
{
    (void)owner;
    (void)object;
    (void)command;
    (void)parameters;
    (void)parametersSize;
    return FALSE;
}

BOOLEAN nvx_openrm_hash_scanout(PNVX_DEVICE_EXTENSION owner, NvU32 slot,
                                NvU64 offset, NvU32 bytes, NvU32 *hash)
{
    (void)owner;
    (void)slot;
    (void)offset;
    (void)bytes;
    if (hash)
        *hash = 0;
    return FALSE;
}

