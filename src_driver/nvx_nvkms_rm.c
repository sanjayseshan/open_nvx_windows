/* OpenRM RMAPI bridge for the upstream NVKMS kernel client. */
#include "miniport.h"
#include "nvx_gsp.h"
#include <nv.h>

#include <nvos.h>
#include <kernel/rmapi/rmapi.h>
#include <kernel/rmapi/exports.h>
#include <kernel/rmapi/rs_utils.h>
#include <nv-kernel-rmapi-ops.h>
#include <nvidia-modeset-os-interface.h>
#include <ctrl/ctrl0002.h>
#include <ctrl/ctrl0073/ctrl0073dp.h>
#include <ctrl/ctrl0073/ctrl0073specific.h>
#include <ctrl/ctrl5070/ctrl5070system.h>
#include <ctrl/ctrl5070/ctrl5070chnc.h>
#include <ctrl/ctrl0080/ctrl0080unix.h>
#include <ctrl/ctrl2080/ctrl2080bus.h>
#include <ctrl/ctrl2080/ctrl2080unix.h>
#include <class/cl0002.h>
#include <class/cl003e.h>
#include <class/cl0040.h>

extern void *nvx_rm_port_get_owner(void);
extern void NV_API_CALL rm_kernel_rmapi_op(nvidia_stack_t *stack,
                                            void *ops);
extern volatile LONG g_NvxNvkmsSurfaceRegistration;
static volatile LONG g_NvxNvkmsRmTraceCount;
static volatile LONG g_NvxNvkmsChannelStateTraceCount;

/* Match nvidia-modeset-linux.c: nvkms_call_rm() -> RM kernel dispatcher,
 * including the alternate RM stack required by the upstream x64 entry path. */
static NV_STATUS nvx_nvkms_call_openrm(nvidia_kernel_rmapi_ops_t *ops)
{
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    nvidia_stack_t *stack;

    if (!owner)
        return NV_ERR_INVALID_STATE;

    if (__sync_fetch_and_add(&g_NvxNvkmsRmTraceCount, 1) < 1024) {
        LogStr("NVX [NVKMS-RMAPI]: enter op=");
        LogHex(ops->op);
        if (ops->op == NV04_CONTROL) {
            LogStr(" cmd=");LogHex(ops->params.control.cmd);
            LogStr(" obj=");LogHex(ops->params.control.hObject);
        }
        LogStr("\n");
    }

    if (InterlockedCompareExchange(&g_NvxNvkmsSurfaceRegistration, 1, 1) == 1) {
        LogStr("NVX [NVKMS-RM]: surface operation begin op=");
        LogHex(ops->op);LogStr("\n");
    }

    stack = VideoPortAllocatePool(owner, VpNonPagedPool, sizeof(*stack),
                                  0x4B4D564EUL);
    if (!stack)
        return NV_ERR_NO_MEMORY;

    stack->size = sizeof(stack->stack);
    stack->top = stack->stack + stack->size;
    rm_kernel_rmapi_op(stack, ops);
    VideoPortFreePool(owner, stack);
    if (g_NvxNvkmsRmTraceCount <= 1024) {
        NvU32 rmStatus = NV_OK;
        switch (ops->op) {
        case NV04_ALLOC: rmStatus = ops->params.alloc.status; break;
        case NV01_ALLOC_MEMORY: rmStatus = ops->params.allocMemory64.status; break;
        case NV04_CONTROL: rmStatus = ops->params.control.status; break;
        case NV04_DUP_OBJECT: rmStatus = ops->params.dupObject.status; break;
        case NV01_FREE: rmStatus = ops->params.free.status; break;
        case NV04_MAP_MEMORY: rmStatus = ops->params.mapMemory.status; break;
        case NV04_UNMAP_MEMORY: rmStatus = ops->params.unmapMemory.status; break;
        case NV04_ALLOC_CONTEXT_DMA: rmStatus = ops->params.allocContextDma2.status; break;
        case NV04_MAP_MEMORY_DMA: rmStatus = ops->params.mapMemoryDma.status; break;
        case NV04_UNMAP_MEMORY_DMA: rmStatus = ops->params.unmapMemoryDma.status; break;
        case NV04_BIND_CONTEXT_DMA: rmStatus = ops->params.bindContextDma.status; break;
        default: break;
        }
        LogStr("NVX [NVKMS-RMAPI]: return op=");
        LogHex(ops->op);LogStr(" status=");LogHex(rmStatus);LogStr("\n");
    }
    if (InterlockedCompareExchange(&g_NvxNvkmsSurfaceRegistration, 1, 1) == 1) {
        NvU32 rmStatus = NV_OK;
        switch (ops->op) {
        case NV04_ALLOC: rmStatus = ops->params.alloc.status; break;
        case NV01_ALLOC_MEMORY: rmStatus = ops->params.allocMemory64.status; break;
        case NV04_CONTROL: rmStatus = ops->params.control.status; break;
        case NV04_DUP_OBJECT: rmStatus = ops->params.dupObject.status; break;
        case NV01_FREE: rmStatus = ops->params.free.status; break;
        case NV04_MAP_MEMORY: rmStatus = ops->params.mapMemory.status; break;
        case NV04_UNMAP_MEMORY: rmStatus = ops->params.unmapMemory.status; break;
        case NV04_ALLOC_CONTEXT_DMA: rmStatus = ops->params.allocContextDma2.status; break;
        case NV04_MAP_MEMORY_DMA: rmStatus = ops->params.mapMemoryDma.status; break;
        case NV04_UNMAP_MEMORY_DMA: rmStatus = ops->params.unmapMemoryDma.status; break;
        case NV04_BIND_CONTEXT_DMA: rmStatus = ops->params.bindContextDma.status; break;
        default: break;
        }
        LogStr("NVX [NVKMS-RM]: surface operation returned op=");
        LogHex(ops->op);LogStr(" status=");LogHex(rmStatus);LogStr("\n");
    }
    return NV_OK;
}

static void nvx_nvkms_log_failure(const char *operation, NvU32 status,
                                  NvU32 object, NvU32 detail)
{
    if (status == NVOS_STATUS_SUCCESS)
        return;
    LogStr("NVX [NVKMS-RM]: ");
    LogStr(operation);
    LogStr(" failed status=");LogHex(status);
    LogStr(" object=");LogHex(object);
    LogStr(" detail=");LogHex(detail);
    LogStr("\n");
}

/* Match the upstream nvkms_call_rm() contract while retaining the XP-only
 * handling for Unix VT and GC6 controls. */
void nvkms_call_rm(void *opaque)
{
    nvidia_kernel_rmapi_ops_t *ops = opaque;
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    NV_STATUS status = NV_ERR_NOT_SUPPORTED;

    if (!ops)
        return;

    switch (ops->op) {
    case NV04_ALLOC: {
        NVOS64_PARAMETERS *p = &ops->params.alloc; /* 620: NVOS64 */
        void *allocParams = NvP64_VALUE(p->pAllocParms);
        status = nvx_nvkms_call_openrm(ops);
        if (status == NV_OK)
            status = p->status;
        else
            p->status = status;
        /* Linux NVKMS's nvRmApiAlloc() leaves NVOS21.paramsSize at zero.
         * The pointed-to class parameters remain valid in this callback. */
        if (allocParams && (p->hClass == NV01_MEMORY_SYSTEM ||
                            p->hClass == NV01_MEMORY_LOCAL_USER)) {
            /* NVKMS uses NV04_ALLOC/NVOS21 for NV01_MEMORY_SYSTEM. Keep the
             * pointed-to class parameters, but do not interpret them through
             * NVOS02: the two API structs have different layouts. */
            NV_MEMORY_ALLOCATION_PARAMS *memory = allocParams;
            LogStr("NVX [NVKMS-RM]: EVO-MEM object=");LogHex(p->hObjectNew);
            LogStr(" class=");LogHex(p->hClass);
            LogStr(" owner=");LogHex(memory->owner);
            LogStr(" type=");LogHex(memory->type);
            LogStr(" size=");LogHex(memory->size);
            LogStr(" attr=");LogHex(memory->attr);
            LogStr(" attr2=");LogHex(memory->attr2);
            LogStr(" offset=");LogHex(memory->offset);
            LogStr(" limit=");LogHex(memory->limit);
            LogStr(" status=");LogHex(status);LogStr("\n");
        } else if (allocParams && p->hClass == NV01_CONTEXT_DMA) {
            NV_CONTEXT_DMA_ALLOCATION_PARAMS *dma = allocParams;
            LogStr("NVX [NVKMS-RM]: CTX-DMA object=");LogHex(p->hObjectNew);
            LogStr(" memory=");LogHex(dma->hMemory);
            LogStr(" flags=");LogHex(dma->flags);
            LogStr(" offset=");LogHex(dma->offset);
            LogStr(" limit=");LogHex(dma->limit);
            LogStr(" status=");LogHex(status);LogStr("\n");
        } else if (allocParams && (p->hClass & 0xF000U) == 0xC000U) {
            NV50VAIO_CHANNELDMA_ALLOCATION_PARAMETERS *channel = allocParams;
            LogStr("NVX [NVKMS-RM]: EVO-CHANNEL object=");
            LogHex(p->hObjectNew);LogStr(" class=");LogHex(p->hClass);
            LogStr(" instance=");LogHex(channel->channelInstance);
            LogStr(" pushContext=");LogHex(channel->hObjectBuffer);
            LogStr(" notifyContext=");LogHex(channel->hObjectNotify);
            LogStr(" offset=");LogHex(channel->offset);
            LogStr(" controlOut=");
            LogHex((NvU64)(NvUPtr)NvP64_VALUE(channel->pControl));
            LogStr(" status=");LogHex(status);LogStr("\n");
        }
        if (allocParams && (p->hClass == NV01_MEMORY_SYSTEM ||
                p->hClass == NV01_CONTEXT_DMA ||
                (p->hClass & 0xF000U) == 0xC000U)) {
            LogStr("NVX [NVKMS-RM]: ALLOC-PARAMS class=");LogHex(p->hClass);
            LogStr(" bytes=");LogHex(p->paramsSize);
            LogStr(" ptr=");LogHex((NvU64)(NvUPtr)allocParams);
            LogStr("\n");
        }
        if (owner && p->hClass == owner->OpenRmDisplayWindowClass) {
            RmClient *rmClient = NULL;
            CLIENT_ENTRY *rmClientEntry = NULL;
            RsResourceRef *resourceRef = NULL;
            NV_STATUS apiLockStatus = rmapiLockAcquire(
                RMAPI_LOCK_FLAGS_READ, RM_LOCK_MODULES_DISP);
            NV_STATUS clientLockStatus = apiLockStatus;
            NV_STATUS lookupStatus = apiLockStatus;
            NvU32 internalClass = 0;
            NvU32 resourceCount = 0;

            if (apiLockStatus == NV_OK) {
                clientLockStatus = serverutilAcquireClient(p->hRoot,
                    LOCK_ACCESS_READ, &rmClientEntry, &rmClient);
                lookupStatus = clientLockStatus;
                if (clientLockStatus == NV_OK) {
                    resourceCount = mapCount(
                        &staticCast(rmClient, RsClient)->resourceMap);
                    lookupStatus = clientGetResourceRef(
                        staticCast(rmClient, RsClient), p->hObjectNew,
                        &resourceRef);
                    if (lookupStatus == NV_OK)
                        internalClass = resourceRef->internalClassId;
                    serverutilReleaseClient(LOCK_ACCESS_READ, rmClientEntry);
                }
                rmapiLockRelease();
            }
            LogStr("NVX [NVKMS-RM]: post-alloc channel lookup client=");
            LogHex(p->hRoot);LogStr(" handle=");LogHex(p->hObjectNew);
            LogStr(" rmClient=");
            LogHex((unsigned long long)(ULONG_PTR)rmClient);
            LogStr(" apiLockStatus=");LogHex(apiLockStatus);
            LogStr(" clientLockStatus=");LogHex(clientLockStatus);
            LogStr(" lookupStatus=");LogHex(lookupStatus);
            LogStr(" internalClass=");LogHex(internalClass);
            LogStr(" mapCount=");LogHex(resourceCount);
            LogStr("\n");
        }
        LogStr("NVX [NVKMS-RM]: ALLOC args client=");LogHex(p->hRoot);
        LogStr(" parent=");LogHex(p->hObjectParent);LogStr(" object=");
        LogHex(p->hObjectNew);LogStr(" class=");LogHex(p->hClass);
        LogStr(" status=");LogHex(status);LogStr("\n");
        nvx_nvkms_log_failure("ALLOC", status, p->hObjectNew,
                              p->hClass);
        break;
    }
    case NV01_ALLOC_MEMORY: {
        NVOS02_PARAMETERS *p = &ops->params.allocMemory64;
        NV_MEMORY_ALLOCATION_PARAMS *memory = NvP64_VALUE(p->pMemory);
        status = nvx_nvkms_call_openrm(ops);
        if (status != NV_OK)
            p->status = status;
        if (memory) {
            LogStr("NVX [NVKMS-RM]: EVO-MEM object=");LogHex(p->hObjectNew);
            LogStr(" class=");LogHex(p->hClass);
            LogStr(" owner=");LogHex(memory->owner);
            LogStr(" size=");LogHex(memory->size);
            LogStr(" attr=");LogHex(memory->attr);
            LogStr(" attr2=");LogHex(memory->attr2);
            LogStr(" status=");LogHex(p->status);LogStr("\n");
        }
        nvx_nvkms_log_failure("ALLOC_MEMORY",
            p->status, p->hObjectNew, p->hClass);
        break;
    }
    case NV04_CONTROL: {
        NVOS54_PARAMETERS *p = &ops->params.control;
        void *params = NvP64_VALUE(p->params);
        if (p->cmd == NV0080_CTRL_CMD_OS_UNIX_VT_GET_FB_INFO) {
            if (!params || p->paramsSize !=
                    sizeof(NV0080_CTRL_OS_UNIX_VT_GET_FB_INFO_PARAMS)) {
                status = NV_ERR_INVALID_ARGUMENT;
            } else {
                /* XP's display stack owns the console and does not expose a
                 * Unix VT framebuffer for NVKMS console restoration. */
                RtlZeroMemory(params,
                    sizeof(NV0080_CTRL_OS_UNIX_VT_GET_FB_INFO_PARAMS));
                status = NV_OK;
            }
        } else if (p->cmd == NV0080_CTRL_CMD_OS_UNIX_VT_SWITCH) {
            NV0080_CTRL_OS_UNIX_VT_SWITCH_PARAMS *vt = params;
            if (!vt || p->paramsSize != sizeof(*vt)) {
                status = NV_ERR_INVALID_ARGUMENT;
            } else if (vt->cmd ==
                           NV0080_CTRL_OS_UNIX_VT_SWITCH_CMD_SAVE_VT_STATE ||
                       vt->cmd ==
                           NV0080_CTRL_OS_UNIX_VT_SWITCH_CMD_RESTORE_VT_STATE ||
                       vt->cmd ==
                           NV0080_CTRL_OS_UNIX_VT_SWITCH_CMD_CONSOLE_RESTORED) {
                /* Windows owns console transitions; there is no Linux VT
                 * framebuffer state for RM to save or restore. */
                status = NV_OK;
            } else {
                status = NV_ERR_INVALID_ARGUMENT;
            }
        } else if (p->cmd == NV2080_CTRL_CMD_OS_UNIX_GC6_BLOCKER_REFCNT) {
            NV2080_CTRL_OS_UNIX_GC6_BLOCKER_REFCNT_PARAMS *gc6 = params;
            if (!gc6 || p->paramsSize != sizeof(*gc6)) {
                status = NV_ERR_INVALID_ARGUMENT;
            } else if (gc6->action ==
                       NV2080_CTRL_OS_UNIX_GC6_BLOCKER_REFCNT_INC) {
                status = nvx_openrm_set_gc6_blocked(owner, NV_TRUE);
            } else if (gc6->action ==
                       NV2080_CTRL_OS_UNIX_GC6_BLOCKER_REFCNT_DEC) {
                status = nvx_openrm_set_gc6_blocked(owner, NV_FALSE);
            } else {
                status = NV_ERR_INVALID_ARGUMENT;
            }
        } else if (p->cmd == NV0073_CTRL_CMD_DP_AUXCH_CTRL) {
            /* Linux NVKMS reaches AUX through its internal kernel RMAPI
             * dispatcher. On XP that path returns NV_ERR_GENERIC. Reissue
             * this unchanged control against OpenRM's already-owned display
             * object through the external RMAPI contract, as our proven
             * DPCD discovery path does. */
            if (!params || p->paramsSize !=
                    sizeof(NV0073_CTRL_DP_AUXCH_CTRL_PARAMS)) {
                status = NV_ERR_INVALID_ARGUMENT;
            } else if (!owner) {
                status = NV_ERR_INVALID_STATE;
            } else {
                status = nvx_openrm_core_control(owner,
                    owner->GspDisplayHandle, p->cmd, params,
                    p->paramsSize) ? NV_OK : NV_ERR_GENERIC;
            }
        } else {
            status = nvx_nvkms_call_openrm(ops);
            if (status == NV_OK)
                status = p->status;
            else
                p->status = status;
        }
        p->status = status;
        if (p->cmd == NV5070_CTRL_CMD_GET_CHANNEL_INFO && params &&
            p->paramsSize ==
                sizeof(NV5070_CTRL_CMD_GET_CHANNEL_INFO_PARAMS) &&
            __sync_fetch_and_add(&g_NvxNvkmsChannelStateTraceCount, 1) < 512) {
            const NV5070_CTRL_CMD_GET_CHANNEL_INFO_PARAMS *channel = params;
            LogStr("NVX [NVKMS-RM]: CHANNEL-STATE status=");
            LogHex(status);
            LogStr(" subdev=");LogHex(channel->base.subdeviceIndex);
            LogStr(" class=");LogHex(channel->channelClass);
            LogStr(" instance=");LogHex(channel->channelInstance);
            LogStr(" debug=");LogHex(channel->IsChannelInDebugMode);
            LogStr(" state=");LogHex(channel->channelState);
            LogStr("\n");
        }
        if (p->cmd == NV2080_CTRL_CMD_BUS_GET_INFO && params &&
            p->paramsSize == sizeof(NV2080_CTRL_BUS_GET_INFO_PARAMS)) {
            NV2080_CTRL_BUS_GET_INFO_PARAMS *bus = params;
            NV2080_CTRL_BUS_INFO *info = NvP64_VALUE(bus->busInfoList);
            NvU32 i, count = bus->busInfoListSize;
            if (count > 8U) count = 8U;
            LogStr("NVX [NVKMS-RM]: BUS-INFO count=");LogHex(count);
            LogStr(" status=");LogHex(status);
            for (i = 0; info && i < count; ++i) {
                LogStr(" [");LogHex(info[i].index);LogStr("]=");
                LogHex(info[i].data);
            }
            LogStr("\n");
        }
        if (p->cmd == NV5070_CTRL_CMD_SYSTEM_GET_CAPS_V2 && params &&
            p->paramsSize == sizeof(NV5070_CTRL_SYSTEM_GET_CAPS_V2_PARAMS)) {
            NV5070_CTRL_SYSTEM_GET_CAPS_V2_PARAMS *caps = params;
            LogStr("NVX [NVKMS-RM]: DISPLAY-CAPS status=");
            LogHex(status);
            LogStr(" bytes=");LogHex(p->paramsSize);
            LogStr(" caps0=");LogHex(caps->capsTbl[0]);
            LogStr(" bug644815=");
            LogHex((caps->capsTbl[0] & 0x40U) != 0);
            LogStr("\n");
        }
        if (status != NVOS_STATUS_SUCCESS) {
            LogStr("NVX [NVKMS-RM]: CONTROL args client=");
            LogHex(p->hClient);LogStr(" object=");LogHex(p->hObject);
            LogStr(" command=");LogHex(p->cmd);LogStr(" params=");
            LogHex((unsigned long long)(NvUPtr)NvP64_VALUE(p->params));
            LogStr(" bytes=");
            LogHex(p->paramsSize);LogStr(" flags=");LogHex(p->flags);
            if (p->cmd == NV0002_CTRL_CMD_BIND_CONTEXTDMA &&
                params && p->paramsSize ==
                    sizeof(NV0002_CTRL_BIND_CONTEXTDMA_PARAMS)) {
                NV0002_CTRL_BIND_CONTEXTDMA_PARAMS *bind = params;
                LogStr(" channel=");LogHex(bind->hChannel);
            }
            if (p->cmd == NV0073_CTRL_CMD_DP_CTRL && params &&
                p->paramsSize == sizeof(NV0073_CTRL_DP_CTRL_PARAMS)) {
                const NV0073_CTRL_DP_CTRL_PARAMS *dp = params;
                LogStr(" dpSubdev=");LogHex(dp->subDeviceInstance);
                LogStr(" dpDisplay=");LogHex(dp->displayId);
                LogStr(" dpCommand=");LogHex(dp->cmd);
                LogStr(" dpData=");LogHex(dp->data);
                LogStr(" dpErr=");LogHex(dp->err);
                LogStr(" dpRetryMs=");LogHex(dp->retryTimeMs);
                LogStr(" dp8LaneDpcd=");LogHex(dp->eightLaneDpcdBaseAddr);
            }
            if (p->cmd == NV0073_CTRL_CMD_DP_AUXCH_CTRL && params &&
                p->paramsSize == sizeof(NV0073_CTRL_DP_AUXCH_CTRL_PARAMS)) {
                const NV0073_CTRL_DP_AUXCH_CTRL_PARAMS *aux = params;
                LogStr(" auxSubdev=");LogHex(aux->subDeviceInstance);
                LogStr(" auxDisplay=");LogHex(aux->displayId);
                LogStr(" auxAddrOnly=");LogHex(aux->bAddrOnly);
                LogStr(" auxCmd=");LogHex(aux->cmd);
                LogStr(" auxAddr=");LogHex(aux->addr);
                LogStr(" auxSize=");LogHex(aux->size);
                LogStr(" auxReply=");LogHex(aux->replyType);
                LogStr(" auxRetryMs=");LogHex(aux->retryTimeMs);
                LogStr(" auxData0=");LogHex(aux->data[0]);
                LogStr(" auxData1=");LogHex(aux->data[1]);
                LogStr(" auxData2=");LogHex(aux->data[2]);
                LogStr(" auxData3=");LogHex(aux->data[3]);
            }
            LogStr("\n");
        }
        nvx_nvkms_log_failure("CONTROL", status, p->hObject, p->cmd);
        break;
    }
    case NV04_DUP_OBJECT: {
        NVOS55_PARAMETERS *p = &ops->params.dupObject;
        if (owner && p->hClientSrc == owner->GspClientHandle) {
            NV_STATUS shareStatus = nvx_openrm_share_scanout_object_to_client(
                owner, p->hClientSrc, p->hObjectSrc, p->hClient);
            if (shareStatus != NV_OK) {
                LogStr("NVX [NVKMS-RM]: source share status=");
                LogHex(shareStatus);LogStr(" object=");
                LogHex(p->hObjectSrc);LogStr(" destination client=");
                LogHex(p->hClient);LogStr("\n");
            }
        }
        status = nvx_nvkms_call_openrm(ops);
        if (status == NV_OK)
            status = p->status;
        else
            p->status = status;
        LogStr("NVX [NVKMS-RM]: DUP_OBJECT args client=");
        LogHex(p->hClient);LogStr(" parent=");LogHex(p->hParent);
        LogStr(" sourceClient=");LogHex(p->hClientSrc);
        LogStr(" sourceObject=");LogHex(p->hObjectSrc);
        LogStr(" destination=");LogHex(p->hObject);
        LogStr(" status=");LogHex(status);LogStr("\n");
        nvx_nvkms_log_failure("DUP_OBJECT", status, p->hObject,
                              p->hObjectSrc);
        break;
    }
    case NV01_FREE: {
        NVOS00_PARAMETERS *p = &ops->params.free;
        status = nvx_nvkms_call_openrm(ops);
        if (status == NV_OK)
            status = p->status;
        else
            p->status = status;
        LogStr("NVX [NVKMS-RM]: FREE args client=");LogHex(p->hRoot);
        LogStr(" parent=");LogHex(p->hObjectParent);LogStr(" object=");
        LogHex(p->hObjectOld);LogStr(" status=");LogHex(status);
        LogStr("\n");
        nvx_nvkms_log_failure("FREE", status, p->hObjectOld,
                              p->hObjectParent);
        break;
    }
    case NV04_VID_HEAP_CONTROL:
        if (ops->params.pVidHeapControl) {
            status = nvx_nvkms_call_openrm(ops);
            if (status != NV_OK)
                ops->params.pVidHeapControl->status = status;
        }
        break;
    case NV04_MAP_MEMORY: {
        NVOS33_PARAMETERS *p = &ops->params.mapMemory;
        status = nvx_nvkms_call_openrm(ops);
        if (status == NV_OK)
            status = p->status;
        else
            p->status = status;
        LogStr("NVX [NVKMS-RM]: MAP object=");LogHex(p->hMemory);
        LogStr(" device=");LogHex(p->hDevice);
        LogStr(" offset=");LogHex(p->offset);
        LogStr(" length=");LogHex(p->length);
        LogStr(" address=");
        LogHex((NvU64)(NvUPtr)NvP64_VALUE(p->pLinearAddress));
        LogStr(" flags=");LogHex(p->flags);
        LogStr(" status=");LogHex(status);LogStr("\n");
        nvx_nvkms_log_failure("MAP_MEMORY", status, p->hMemory,
                              p->hDevice);
        break;
    }
    case NV04_UNMAP_MEMORY: {
        NVOS34_PARAMETERS *p = &ops->params.unmapMemory;
        status = nvx_nvkms_call_openrm(ops);
        if (status == NV_OK)
            status = p->status;
        else
            p->status = status;
        nvx_nvkms_log_failure("UNMAP_MEMORY", status, p->hMemory,
                              p->hDevice);
        break;
    }
    case NV04_ALLOC_CONTEXT_DMA:
        status = nvx_nvkms_call_openrm(ops);
        if (status != NV_OK)
            ops->params.allocContextDma2.status = status;
        nvx_nvkms_log_failure("ALLOC_CONTEXT_DMA",
            ops->params.allocContextDma2.status,
            ops->params.allocContextDma2.hObjectNew,
            ops->params.allocContextDma2.hClass);
        break;
    case NV04_MAP_MEMORY_DMA: {
        NVOS46_PARAMETERS *p = &ops->params.mapMemoryDma;
        status = nvx_nvkms_call_openrm(ops);
        if (status == NV_OK)
            status = p->status;
        else
            p->status = status;
        nvx_nvkms_log_failure("MAP_MEMORY_DMA", status, p->hMemory,
                              p->hDma);
        break;
    }
    case NV04_UNMAP_MEMORY_DMA: {
        NVOS47_PARAMETERS *p = &ops->params.unmapMemoryDma;
        status = nvx_nvkms_call_openrm(ops);
        if (status == NV_OK)
            status = p->status;
        else
            p->status = status;
        nvx_nvkms_log_failure("UNMAP_MEMORY_DMA", status, p->hMemory,
                              p->hDma);
        break;
    }
    case NV04_BIND_CONTEXT_DMA:
        status = nvx_nvkms_call_openrm(ops);
        if (status == NV_OK)
            status = ops->params.bindContextDma.status;
        else
            ops->params.bindContextDma.status = status;
        nvx_nvkms_log_failure("BIND_CONTEXT_DMA",
            ops->params.bindContextDma.status,
            ops->params.bindContextDma.hChannel,
            ops->params.bindContextDma.hCtxDma);
        break;
    case NV04_SHARE:
        status = nvx_nvkms_call_openrm(ops);
        if (status != NV_OK)
            ops->params.share.status = status;
        break;
    case NV04_ADD_VBLANK_CALLBACK:
        status = nvx_nvkms_call_openrm(ops);
        if (status != NV_OK)
            ops->params.addVblankCallback.status = status;
        break;
    default:
        /* Unknown RM operations must remain failures; never report success. */
        break;
    }
}
