/* Route the existing buffered VideoPort control path into OpenRM RMAPI. */
#include "miniport.h"
#include "nvx_gsp.h"
#include "include/nvx_openrm_rmapi_abi.h"

#if defined(NVX_OPENRM_FULL_RM)
#include <nvos.h>
#include <nvsecurityinfo.h>
#include <kernel/rmapi/exports.h>
#include <class/cl003e.h>

extern HANDLE NTAPI PsGetCurrentProcessId(VOID);

_Static_assert(sizeof(NVX_OPENRM_RMAPI_REQUEST) == 80,
               "OpenRM RMAPI wire envelope ABI");
_Static_assert(sizeof(NVOS21_PARAMETERS) == 32,
               "NVOS21 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS64_PARAMETERS) == 48,
               "NVOS64 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS00_PARAMETERS) == 16,
               "NVOS00 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS54_PARAMETERS) == 32,
               "NVOS54 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS33_PARAMETERS) == 48,
               "NVOS33 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS34_PARAMETERS) == 32,
               "NVOS34 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS02_PARAMETERS) == 48,
               "NVOS02 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS46_PARAMETERS) == 56,
               "NVOS46 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS47_PARAMETERS) == 40,
               "NVOS47 must retain its cross-architecture layout");
_Static_assert(sizeof(NVOS55_PARAMETERS) == 28,
               "NVOS55 must retain its cross-architecture layout");

ULONG nvx_openrm_dispatch_rmapi(const void *input, ULONG inputBytes,
                                void *output, ULONG outputBytes)
{
    NVX_OPENRM_RMAPI_REQUEST request;
    PNVX_DEVICE_EXTENSION owner;
    ULONG expectedBytes;

    if (!input || !output || inputBytes < sizeof(request) ||
        outputBytes < sizeof(request))
        return ERROR_INVALID_PARAMETER;

    VideoPortMoveMemory(&request, (PVOID)input, sizeof(request));
    if (request.Size != sizeof(request) || request.Reserved != 0)
        return ERROR_INVALID_PARAMETER;

    switch (request.Operation) {
    case NVX_OPENRM_RMAPI_ALLOC:
        expectedBytes = sizeof(NVOS21_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_FREE:
        expectedBytes = sizeof(NVOS00_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_CONTROL:
        expectedBytes = sizeof(NVOS54_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_MAP_MEMORY:
        expectedBytes = sizeof(NVOS33_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_UNMAP_MEMORY:
        expectedBytes = sizeof(NVOS34_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_DUP_OBJECT:
        expectedBytes = sizeof(NVOS55_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_SHARE:
        expectedBytes = sizeof(NVOS57_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_ALLOC_WITH_ACCESS:
        expectedBytes = sizeof(NVOS64_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_ALLOC_MEMORY:
        expectedBytes = sizeof(NVOS02_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_MAP_MEMORY_DMA:
        expectedBytes = sizeof(NVOS46_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_UNMAP_MEMORY_DMA:
        expectedBytes = sizeof(NVOS47_PARAMETERS);
        break;
    case NVX_OPENRM_RMAPI_BIND_CLIENT:
        expectedBytes = sizeof(NVX_OPENRM_BIND_CLIENT);
        break;
    case NVX_OPENRM_RMAPI_SHARE_SCANOUT:
        expectedBytes = sizeof(NVX_OPENRM_SHARE_SCANOUT);
        break;
    default:
        return ERROR_INVALID_FUNCTION;
    }
    if (request.ApiBytes != expectedBytes ||
        expectedBytes > sizeof(request.Api))
        return ERROR_INVALID_PARAMETER;

    owner = (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    if (!owner || !owner->OpenRmLifecycleState)
        return ERROR_NOT_READY;

    if (request.Operation == NVX_OPENRM_RMAPI_BIND_CLIENT) {
        NVX_OPENRM_BIND_CLIENT bind;
        VideoPortZeroMemory(&bind, sizeof(bind));
        VideoPortMoveMemory(&bind, request.Api, sizeof(bind));
        if (!Nvx3dBindOpenRmClient(owner, bind.ClientToken,
                bind.ClientHandle, bind.DeviceHandle,
                bind.SubdeviceHandle, bind.VaSpaceHandle))
            return ERROR_ACCESS_DENIED;
        VideoPortMoveMemory(output, &request, sizeof(request));
        return NO_ERROR;
    }

    if (request.Operation == NVX_OPENRM_RMAPI_SHARE_SCANOUT) {
        NVX_OPENRM_SHARE_SCANOUT scanout;
        ULONG processId = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();

        VideoPortZeroMemory(&scanout, sizeof(scanout));
        VideoPortMoveMemory(&scanout, request.Api, sizeof(scanout));
        if (!processId || !scanout.ClientToken || scanout.Slot >= 2 ||
            scanout.Reserved || scanout.SourceClient ||
            scanout.SourceMemory || scanout.Bytes ||
            !Nvx3dOpenRmValidateCurrentSession(owner, scanout.ClientToken))
            return ERROR_ACCESS_DENIED;
        if (!nvx_openrm_share_scanout(owner, scanout.Slot, processId,
                &scanout.SourceClient, &scanout.SourceMemory,
                &scanout.Bytes))
            return ERROR_ACCESS_DENIED;
        VideoPortZeroMemory(request.Api, sizeof(request.Api));
        VideoPortMoveMemory(request.Api, &scanout, sizeof(scanout));
        VideoPortMoveMemory(output, &request, sizeof(request));
        return NO_ERROR;
    }

    switch (request.Operation) {
    case NVX_OPENRM_RMAPI_ALLOC: {
        NVOS21_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        /* Match the upstream Unix escape: user clients always receive the
         * restricted client root class, even if they requested NV01_ROOT. */
        if (api.hClass == NV01_ROOT)
            api.hClass = NV01_ROOT_CLIENT;
        Nv04AllocUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_FREE: {
        NVOS00_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv01FreeUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_CONTROL: {
        NVOS54_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv04ControlUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_DUP_OBJECT: {
        NVOS55_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv04DupObjectUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_SHARE: {
        NVOS57_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv04ShareUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_ALLOC_WITH_ACCESS: {
        NVOS64_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        if (api.hClass == NV01_ROOT)
            api.hClass = NV01_ROOT_CLIENT;
        Nv04AllocWithAccessUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_ALLOC_MEMORY: {
        NVOS02_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv01AllocMemoryUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_MAP_MEMORY_DMA: {
        NVOS46_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv04MapMemoryDmaUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_UNMAP_MEMORY_DMA: {
        NVOS47_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv04UnmapMemoryDmaUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_MAP_MEMORY: {
        NVOS33_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv04MapMemoryUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_UNMAP_MEMORY: {
        NVOS34_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        Nv04UnmapMemoryUser(&api);
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    default:
        return ERROR_INVALID_FUNCTION;
    }

    VideoPortMoveMemory(output, &request, sizeof(request));
    return NO_ERROR;
}

#else

ULONG nvx_openrm_dispatch_rmapi(const void *input, ULONG inputBytes,
                                void *output, ULONG outputBytes)
{
    (void)input;
    (void)inputBytes;
    (void)output;
    (void)outputBytes;
    return ERROR_NOT_SUPPORTED;
}

#endif
