/* Route the existing buffered VideoPort control path into OpenRM RMAPI. */
#include "miniport.h"
#include "nvx_gsp.h"
#include "include/nvx_openrm_rmapi_abi.h"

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
_Static_assert(sizeof(NVX_OPENRM_WIRE_NVOS46) == 56,
               "NVOS46 wire layout (535) must stay fixed");
_Static_assert(sizeof(NVX_OPENRM_WIRE_NVOS47) == 40,
               "NVOS47 wire layout (535) must stay fixed");
_Static_assert(sizeof(NVOS55_PARAMETERS) == 28,
               "NVOS55 must retain its cross-architecture layout");

static ULONG s_nvxOpenRmApiTraceCount;

static ULONG
nvx_openrm_api_result_status(const NVX_OPENRM_RMAPI_REQUEST *request)
{
    switch (request->Operation) {
    case NVX_OPENRM_RMAPI_ALLOC:
        return ((const NVOS21_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_FREE:
        return ((const NVOS00_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_CONTROL:
        return ((const NVOS54_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_MAP_MEMORY:
        return ((const NVOS33_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_UNMAP_MEMORY:
        return ((const NVOS34_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_DUP_OBJECT:
        return ((const NVOS55_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_SHARE:
        return ((const NVOS57_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_ALLOC_WITH_ACCESS:
        return ((const NVOS64_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_ALLOC_MEMORY:
        return ((const NVOS02_PARAMETERS *)request->Api)->status;
    case NVX_OPENRM_RMAPI_MAP_MEMORY_DMA:
        return ((const NVX_OPENRM_WIRE_NVOS46 *)request->Api)->status;
    case NVX_OPENRM_RMAPI_UNMAP_MEMORY_DMA:
        return ((const NVX_OPENRM_WIRE_NVOS47 *)request->Api)->status;
    default:
        return 0;
    }
}

static void
nvx_openrm_trace_api(const NVX_OPENRM_RMAPI_REQUEST *request,
                     ULONG dispatchStatus)
{
    static ULONG s_nvxOpenRmApiFailTraceCount;
    ULONG apiStatus = nvx_openrm_api_result_status(request);
    /* The first 64 calls trace; failures always trace (own bound) so a late
     * user-mode fallback is never silent. */
    if (apiStatus || dispatchStatus) {
        if (__sync_add_and_fetch(&s_nvxOpenRmApiFailTraceCount, 1UL) > 64UL)
            return;
    } else if (__sync_add_and_fetch(&s_nvxOpenRmApiTraceCount, 1UL) > 64UL) {
        return;
    }
    LogStr("NVX [RMAPI-DIOC]: op=");
    LogHex(request->Operation);
    LogStr(" api_status=");
    LogHex(nvx_openrm_api_result_status(request));
    LogStr(" dispatch_status=");
    LogHex(dispatchStatus);
    if (request->Operation == NVX_OPENRM_RMAPI_ALLOC) {
        const NVOS21_PARAMETERS *api =
            (const NVOS21_PARAMETERS *)request->Api;
        LogStr(" class=");
        LogHex(api->hClass);
        LogStr(" handle=");
        LogHex(api->hObjectNew);
    } else if (request->Operation == NVX_OPENRM_RMAPI_CONTROL) {
        const NVOS54_PARAMETERS *api =
            (const NVOS54_PARAMETERS *)request->Api;
        LogStr(" cmd=");
        LogHex(api->cmd);
    } else if (request->Operation == NVX_OPENRM_RMAPI_MAP_MEMORY) {
        const NVOS33_PARAMETERS *api =
            (const NVOS33_PARAMETERS *)request->Api;
        LogStr(" mem=");
        LogHex(api->hMemory);
        LogStr(" off=");
        LogHex(api->offset);
        LogStr(" len=");
        LogHex(api->length);
        LogStr(" flags=");
        LogHex(api->flags);
    }
    LogStr("\n");
}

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
        expectedBytes = sizeof(NVX_OPENRM_WIRE_NVOS46);
        break;
    case NVX_OPENRM_RMAPI_UNMAP_MEMORY_DMA:
        expectedBytes = sizeof(NVX_OPENRM_WIRE_NVOS47);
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
        LogStr("NVX [RMAPI-DIOC]: bind request token=");
        LogHex(bind.ClientToken);LogStr(" client=");LogHex(bind.ClientHandle);
        LogStr(" device=");LogHex(bind.DeviceHandle);LogStr(" subdevice=");
        LogHex(bind.SubdeviceHandle);LogStr(" vaspace=");
        LogHex(bind.VaSpaceHandle);LogStr("\n");
        if (!Nvx3dBindOpenRmClient(owner, bind.ClientToken,
                bind.ClientHandle, bind.DeviceHandle,
                bind.SubdeviceHandle, bind.VaSpaceHandle))
            return ERROR_ACCESS_DENIED;
        nvx_openrm_trace_api(&request, NO_ERROR);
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
        nvx_openrm_trace_api(&request, NO_ERROR);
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
        if (api.status == 0 && api.hClass == NV01_ROOT_CLIENT)
            Nvx3dTrackUserRmRoot(api.hObjectNew,
                (ULONG)(ULONG_PTR)PsGetCurrentProcessId());
        VideoPortMoveMemory(request.Api, &api, sizeof(api));
        break;
    }
    case NVX_OPENRM_RMAPI_FREE: {
        NVOS00_PARAMETERS api;
        VideoPortZeroMemory(&api, sizeof(api));
        VideoPortMoveMemory(&api, request.Api, sizeof(api));
        if (api.hObjectOld && api.hObjectOld == api.hRoot)
            Nvx3dForgetUserRmRoot(api.hRoot);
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
        if (api.status == 0 && api.hClass == NV01_ROOT_CLIENT)
            Nvx3dTrackUserRmRoot(api.hObjectNew,
                (ULONG)(ULONG_PTR)PsGetCurrentProcessId());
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
        NVX_OPENRM_WIRE_NVOS46 wire;
        NVOS46_PARAMETERS api;
        VideoPortMoveMemory(&wire, request.Api, sizeof(wire));
        VideoPortZeroMemory(&api, sizeof(api));
        api.hClient = wire.hClient;
        api.hDevice = wire.hDevice;
        api.hDma = wire.hDma;
        api.hMemory = wire.hMemory;
        api.offset = wire.offset;
        api.length = wire.length;
        api.flags = wire.flags;
        api.dmaOffset = wire.dmaOffset;
        Nv04MapMemoryDmaUser(&api);
        wire.dmaOffset = api.dmaOffset;
        wire.status = api.status;
        VideoPortMoveMemory(request.Api, &wire, sizeof(wire));
        break;
    }
    case NVX_OPENRM_RMAPI_UNMAP_MEMORY_DMA: {
        NVX_OPENRM_WIRE_NVOS47 wire;
        NVOS47_PARAMETERS api;
        VideoPortMoveMemory(&wire, request.Api, sizeof(wire));
        VideoPortZeroMemory(&api, sizeof(api));
        api.hClient = wire.hClient;
        api.hDevice = wire.hDevice;
        api.hDma = wire.hDma;
        api.hMemory = wire.hMemory;
        api.flags = wire.flags;
        api.dmaOffset = wire.dmaOffset;
        api.size = 0; /* whole mapping, as in 535 */
        Nv04UnmapMemoryDmaUser(&api);
        wire.status = api.status;
        VideoPortMoveMemory(request.Api, &wire, sizeof(wire));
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

    nvx_openrm_trace_api(&request, NO_ERROR);
    VideoPortMoveMemory(output, &request, sizeof(request));
    return NO_ERROR;
}

