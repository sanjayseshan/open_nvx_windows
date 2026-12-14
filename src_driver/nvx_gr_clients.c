/* Included by nvx_gsp.c: XP ownership adapter for OpenRM channel resources.
 * Uses the same ALLOC/CONTROL/FREE transport as boot, without borrowing its
 * USERD, FIFO, context backing, channel ID or render state. */

NVX_GR_CLIENT_CHANNEL *NvxGspFindClientChannel(PVOID extension,ULONG64 token)
{
    PNVX_DEVICE_EXTENSION dev=extension;
    if(!dev||!token) return NULL;
    for(ULONG i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++)
        if(dev->Nvx3dClientSessions[i].ClientToken==token&&
           dev->Nvx3dClientSessions[i].Graphics.ClientToken==token)
            return &dev->Nvx3dClientSessions[i].Graphics;
    return NULL;
}

BOOLEAN NvxGspGetClientChannel(PVOID extension,NVX_3D_CHANNEL_LEASE *lease)
{
    NVX_GR_CLIENT_CHANNEL *c;
    if(!lease) return FALSE;
    c=NvxGspFindClientChannel(extension,lease->ClientToken);
    if(!c||!c->Ready||c->Faulted) return FALSE;
    lease->ChannelHandle=c->Channel;
    lease->GraphicsObjectHandle=c->Objects[0];
    lease->ComputeObjectHandle=c->Objects[1];
    lease->GraphicsClassEngineId=c->ClassIds[0];
    lease->ComputeClassEngineId=c->ClassIds[1];
    lease->M2mfClassEngineId=c->ClassIds[2];
    lease->TwoDClassEngineId=c->ClassIds[3];
    lease->CopyClassEngineId=c->ClassIds[4];
    lease->GraphicsClassId=c->ObjectClasses[0];
    lease->ComputeClassId=c->ObjectClasses[1];
    lease->M2mfClassId=c->ObjectClasses[2];
    lease->TwoDClassId=c->ObjectClasses[3];
    lease->CopyClassId=c->ObjectClasses[4];
    lease->UserdOffset=c->UserdOffset;
    lease->UserdAperture=c->UserdAperture;
    lease->UserdAttribute=c->UserdAttribute;
    lease->GpfifoEntries=c->GpfifoEntries;
    return TRUE;
}

/* Caller owns NvxGrUserSubmitBusy. On any unacknowledged teardown, preserve
 * backing and handles: a failed FREE is not permission to recycle GPU memory. */
static BOOLEAN NvxGrDestroyClient(PNVX_DEVICE_EXTENSION dev,NVX_GR_CLIENT_CHANNEL *c)
{
    NVA06F_CTRL_STOP_CHANNEL_PARAMS stop={0};
    NV2080_CTRL_GPU_EVICT_CTX_PARAMS evict={0};
    /* Match GspRmFree: the object identifies its parent, so the wire parent
       is NV01_NULL_OBJECT, including frees of children of a TSG. */
    ULONG release[4]={dev->GspClientHandle,0,0,0};
    c->Ready=FALSE;
#if defined(NVX_OPENRM_FULL_RM)
    if(c->OpenRmObjects) {
        NVC36F_CTRL_GPFIFO_SCHEDULE_PARAMS unschedule={NV_FALSE,NV_FALSE};
        ULONG clientHandle,deviceHandle,subdeviceHandle,vaSpaceHandle;
        if(!Nvx3dOpenRmGetSessionHandles(dev,c->ClientToken,&clientHandle,
                &deviceHandle,&subdeviceHandle,&vaSpaceHandle))
            goto unsafe;
        (void)clientHandle;(void)subdeviceHandle;(void)vaSpaceHandle;
        if(c->Scheduled) {
            if(!Nvx3dOpenRmControlObject(dev,c->ClientToken,c->Channel,
                    NVC36F_CTRL_CMD_GPFIFO_SCHEDULE,&unschedule,
                    sizeof(unschedule)))
                goto unsafe;
            c->Scheduled=FALSE;
        }
        if(c->Channel) {
            if(!Nvx3dOpenRmFreeObject(dev,c->ClientToken,c->Tsg,c->Channel))
                goto unsafe;
            c->Channel=0;
        }
        c->UsermodeMapping=NULL; /* Device-owned doorbell mapping is shared. */
        if(c->TsgAllocated) {
            if(!Nvx3dOpenRmFreeObject(dev,c->ClientToken,deviceHandle,c->Tsg))
                goto unsafe;
            c->TsgAllocated=FALSE;
        }
        if(c->NotifierAllocated) {
            if(!Nvx3dOpenRmFreeObject(dev,c->ClientToken,deviceHandle,
                                      c->Notifier))
                goto unsafe;
            c->NotifierAllocated=FALSE;
        }
        c->MemoryAllocated=FALSE; /* Backing BO owns this RM memory object. */
        c->HardwareIdAllocated=FALSE; /* The upstream channel owns its CID. */
        c->Faulted=FALSE;
        c->OpenRmObjects=FALSE;
        return TRUE;
    }
#endif
    if(c->Scheduled) {
        if(!NvxGspControl(dev,c->Channel,NVA06F_CTRL_CMD_STOP_CHANNEL,&stop,sizeof(stop)))
            goto unsafe;
        c->Scheduled=FALSE;
    }
    /* Match nvGpuOpsStopChannel: stop submission, then retire the promoted
       GR context before releasing its channel and backing memory. A host
       flag change does not remove firmware context bindings. */
    if(c->Promoted) {
        evict.engineType=NV2080_ENGINE_TYPE_GRAPHICS;
        evict.hClient=evict.hChanClient=dev->GspClientHandle;
        evict.hObject=c->Channel;
        if(!NvxGspControl(dev,dev->GspSubdeviceHandle,
                         NV2080_CTRL_CMD_GPU_EVICT_CTX,&evict,sizeof(evict)))
            goto unsafe;
        c->Promoted=FALSE;
    }
    if(c->Channel) {
        /* kchannelDestruct sends the channel FREE before freeing its group.
           Its acknowledgement retires the GSP mapping of the method buffer.
           Clear the handle only on success so failed cleanup is retryable. */
        release[2]=c->Channel;
        if(!NvxGspCall(dev,10,release,sizeof(release))) goto unsafe;
        LogStr("NVX [GR-CLIENT]: channel FREE acknowledged handle=");
        LogHex(c->Channel);LogStr(" chid=");LogHex(c->HardwareChannelId);
        LogStr("\n");
        c->Channel=0;
    }
    if(c->TsgAllocated) {
        release[2]=c->Tsg;
        if(!NvxGspCall(dev,10,release,sizeof(release))) goto unsafe;
        c->TsgAllocated=FALSE; /* Retain identity for a retry of BO unmap. */
    }
    if(c->NotifierAllocated) {
        release[2]=c->Notifier;
        if(!NvxGspCall(dev,10,release,sizeof(release))) goto unsafe;
        c->NotifierAllocated=FALSE;
    }
    if(c->MemoryAllocated) {
        release[2]=c->Memory;
        if(!NvxGspCall(dev,10,release,sizeof(release))) goto unsafe;
        c->MemoryAllocated=FALSE;
    }
    if(c->HardwareIdAllocated) {
        /* Drain any pending GSP notifications before releasing the ChID */
        (void)NvxGspGetName(dev);
        if(nvx_openrm_chid_free(dev->GspChannelIdHeap,&c->ClientToken,
                               c->HardwareChannelId)!=NV_OK) goto unsafe;
        c->HardwareIdAllocated=FALSE;
    }
    c->Faulted=FALSE;
    return TRUE;
unsafe:
    c->Faulted=TRUE;
    LogStr("NVX [GR-CLIENT]: teardown unconfirmed; retaining backing token=");
    LogHex(c->ClientToken);LogStr("\n");
    return FALSE;
}

BOOLEAN NvxGspCloseClientChannel(PVOID extension,ULONG64 token)
{
    PNVX_DEVICE_EXTENSION dev=extension;
    NVX_GR_CLIENT_CHANNEL *c;
    BOOLEAN ok;
    ULONG wait;
    if(!dev) return FALSE;
    for(wait=0;wait<20000U;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10U);
    }
    if(wait==20000U) return FALSE;
    c=NvxGspFindClientChannel(dev,token);
    ok=!c||NvxGrDestroyClient(dev,c);
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return ok;
}

#if defined(NVX_OPENRM_FULL_RM)
static BOOLEAN NvxGrOpenRmChannelClasses(PNVX_DEVICE_EXTENSION dev,
    ULONG64 token, ULONG *channelClass, ULONG classes[5])
{
    const ULONG candidates[]={AMPERE_CHANNEL_GPFIFO_A,TURING_CHANNEL_GPFIFO_A,
        AMPERE_B,AMPERE_A,TURING_A,
        AMPERE_COMPUTE_B,AMPERE_COMPUTE_A,TURING_COMPUTE_A,
        NVX_RM_CLASS_KEPLER_I2M_B,NVX_RM_CLASS_FERMI_2D_A,
        AMPERE_DMA_COPY_B,AMPERE_DMA_COPY_A,TURING_DMA_COPY_A};
    ULONG supported[sizeof(candidates)/sizeof(candidates[0])];

    if (!dev || !channelClass || !classes ||
        !Nvx3dOpenRmFilterSupportedClasses(dev,token,candidates,
            sizeof(candidates)/sizeof(candidates[0]),supported))
        return FALSE;
    *channelClass=supported[0]?supported[0]:supported[1];
    classes[0]=supported[2]?supported[2]:supported[3]?supported[3]:
        supported[4];
    classes[1]=supported[5]?supported[5]:supported[6]?supported[6]:
        supported[7];
    classes[2]=supported[8];
    classes[3]=supported[9];
    classes[4]=supported[10]?supported[10]:supported[11]?supported[11]:
        supported[12];
    return *channelClass && classes[0] && classes[1] && classes[2] &&
        classes[3] && classes[4];
}

static BOOLEAN NvxGrOpenRmChannelBacking(PNVX_DEVICE_EXTENSION dev,
    ULONG64 token, ULONG memoryHandle, ULONG64 gpuVa, NV_CHANNEL_ALLOC_PARAMS *chan,
    ULONG *userdOffset, ULONG *userdAperture, ULONG *userdAttribute)
{
    ULONG aperture, attribute;
    if(!dev||!memoryHandle||!gpuVa||!chan||!userdOffset||
       !userdAperture||!userdAttribute||
       !Nvx3dOpenRmGetUserdLocation(dev,token,&aperture,&attribute))
        return FALSE;
    *userdOffset=0x1000U;
    *userdAperture=aperture;
    *userdAttribute=attribute;
    chan->gpFifoOffset=gpuVa+0x9000U;
    chan->gpFifoEntries=512U;
    chan->hUserdMemory[0]=memoryHandle;
    chan->userdOffset[0]=*userdOffset;
    chan->hVASpace=0; /* hContextShare supplies the session VA space. */
    LogStr("NVX [OPENRM-CHANNEL-MEMORY]: handle=");LogHex(memoryHandle);
    LogStr(" gpuVa=");LogHex(gpuVa);LogStr(" USERD-aperture=");
    LogHex(aperture);LogStr(" USERD-attribute=");LogHex(attribute);
    LogStr(" USERD-offset=");LogHex(*userdOffset);LogStr(" GPFIFO-va=");
    LogHex(chan->gpFifoOffset);LogStr(" GPFIFO-entries=");
    LogHex(chan->gpFifoEntries);LogStr("\n");
    return TRUE;
}

static BOOLEAN NvxGrOpenRmGetClassEngineId(PNVX_DEVICE_EXTENSION dev,
    ULONG64 token, ULONG channel, ULONG object, ULONG classId, ULONG *engineId)
{
    NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS params={0};
    if (!dev || !channel || !object || !classId || !engineId)
        return FALSE;
    params.hObject=object;
    if (!Nvx3dOpenRmControlObject(dev,token,channel,
            NVC36F_CTRL_GET_CLASS_ENGINEID,&params,sizeof(params)) ||
        !params.classEngineID || params.classID != classId)
        return FALSE;
    *engineId=params.classEngineID;
    return TRUE;
}
#endif

/* Bind only the class and fence the private queue. No boot draw state is
 * inherited. This also makes a 3D completion tail valid if Mesa's first batch
 * contains only auxiliary-engine setup before its own 3D SET_OBJECT. The
 * OpenRM-managed channel implementation is part of the production RM profile;
 * only the direct-GSP diagnostic path remains probe-gated. */
#if NVX_ENABLE_GR_CHANNEL_PROBE || defined(NVX_OPENRM_FULL_RM)
/* Caller holds NvxGrUserSubmitBusy. Use CE to distinguish stale GART
 * translations from FIFO/context state, without modifying the failed queue. */
#if !defined(NVX_OPENRM_FULL_RM)
static VOID NvxGrCheckQueueMapping(PNVX_DEVICE_EXTENSION dev,
                                  NVX_GR_CLIENT_CHANNEL *c)
{
    const ULONG offsets[2]={0x9000,0xf000};
    const ULONG sizes[2]={8,28};
    PUCHAR readback=(PUCHAR)dev->GspDmaVirtual+GSP_SCRATCH_OFFSET+0xe000;
    if(!NvxGspLockEngine()) return;
    for(ULONG part=0;part<2;part++) {
        ULONG mismatch=0;
        BOOLEAN copied=NvxGspSubmitCopyUnlocked(dev,
            dev->GspScratchGpuVa+0xe000,c->GpuVa+offsets[part],
            sizes[part],sizes[part],sizes[part],1);
        __sync_synchronize();
        if(copied) for(ULONG i=0;i<sizes[part];i++)
            if(readback[i]!=((PUCHAR)c->Virtual)[offsets[part]+i]) mismatch++;
        LogStr("NVX [GR-CLIENT-MAP]: offset=");LogHex(offsets[part]);
        LogStr(" copy=");LogHex(copied);LogStr(" mismatches=");LogHex(mismatch);
        LogStr(" instancePA=");LogHex((ULONG64)c->Physical.QuadPart+0xa000);
        LogStr("\n");
        if(!copied) break;
    }
    NvxGspUnlockEngine();
}
#endif

static BOOLEAN NvxGrVerifyClientQueue(PNVX_DEVICE_EXTENSION dev,NVX_GR_CLIENT_CHANNEL *c)
{
    PUCHAR scratch=c->Virtual;
    PULONG push=(PULONG)(scratch+0xf000);
    volatile ULONG *fence=(volatile ULONG *)(scratch+0x5000);
    volatile ULONG *userd=(volatile ULONG *)(scratch+c->UserdOffset);
    volatile ULONG64 *fifo=(volatile ULONG64 *)(scratch+0x9000);
    ULONG semaphoreMethod,semaphoreRelease;
    ULONG64 va=c->GpuVa+0xf000,fenceVa=c->GpuVa+0x5000;
    if(!NvxGspGetGraphicsSemaphoreRelease(c->ObjectClasses[0],
            &semaphoreMethod,&semaphoreRelease)) return FALSE;
    fence[0]=0;
    push[0]=(NVC56F_DMA_INCR_OPCODE_VALUE<<29)|(1U<<16)|(NVC56F_SET_OBJECT>>2);
    push[1]=c->ClassIds[0];
    push[2]=(NVC56F_DMA_INCR_OPCODE_VALUE<<29)|(4U<<16)|(semaphoreMethod>>2);
    push[3]=(ULONG)(fenceVa>>32);push[4]=(ULONG)fenceVa;push[5]=0x4752434cU;
    push[6]=semaphoreRelease;
    fifo[0]=(va&0xfffffffcULL)|(((va>>32)&0xffULL)<<32)|(7ULL<<42);
    __sync_synchronize();
    c->Put=1;userd[NVX_RM_USERD_GP_PUT_OFFSET/4]=1;
    __sync_synchronize();
#if defined(NVX_OPENRM_FULL_RM)
    if(c->OpenRmObjects) {
        volatile ULONG *doorbell;
        if(!c->UsermodeMapping ||
           NVX_RM_USERMODE_DOORBELL_OFFSET>NVX_RM_USERMODE_BYTES-sizeof(ULONG)) {
            c->Faulted=TRUE;
            return FALSE;
        }
        doorbell=(volatile ULONG *)((PUCHAR)c->UsermodeMapping+
            NVX_RM_USERMODE_DOORBELL_OFFSET);
        *doorbell=c->SubmitToken;
        NVX_DOORBELL_FLUSH(doorbell);
        __sync_synchronize();
    } else if(nvx_openrm_kick(dev->Bar0MmioVirtual,dev->Bar0Length,
            c->RunlistBase,c->HardwareChannelId,c->SubmitToken)!=NV_OK) {
#else
    if(nvx_openrm_kick(dev->Bar0MmioVirtual,dev->Bar0Length,c->RunlistBase,
            c->HardwareChannelId,c->SubmitToken)!=NV_OK) {
#endif
        c->Faulted=TRUE;
        return FALSE;
    }
    for(ULONG wait=0;wait<50000U;wait++) {
        if(fence[0]==0x4752434cU) {
            __sync_synchronize();
#if defined(NVX_OPENRM_FULL_RM)
            if(c->OpenRmObjects)
                return !c->Faulted;
#endif
            return NvxGspGetName(dev)&&!c->Faulted&&!dev->GspGraphicsDeviceFaulted&&!dev->GspMmuFaultQueued;
        }
        if(c->Faulted||dev->GspGraphicsDeviceFaulted||dev->GspMmuFaultQueued) break;
        VideoPortStallExecution(100U);
    }
    LogStr("NVX [GR-CLIENT]: queue verification timeout chid=");LogHex(c->HardwareChannelId);
    LogStr(" USERD_GET=");LogHex(userd[NVX_RM_USERD_GP_GET_OFFSET/4]);
    LogStr(" USERD_PUT=");LogHex(userd[NVX_RM_USERD_GP_PUT_OFFSET/4]);
    LogStr(" FIFO0=");LogHex(fifo[0]);
    LogStr(" RAMFC_CHID=");LogHex(((volatile ULONG *)(scratch+0xa000))[0xe8/4]);
    LogStr("\n");
#if defined(NVX_OPENRM_FULL_RM)
    c->Faulted=TRUE;
    return FALSE;
#else
    /* A userd GPGet may have been retained in the PBDMA diagnostics without
       a firmware RC notification. Capture channel fetch/interrupt state
       before STOP_CHANNEL and FREE erase the evidence. */
    NvxGspLogPbdmaFault(dev);
    NvxGrCheckQueueMapping(dev,c);
    if(c->RunlistBase&&dev->Bar0Length>=c->RunlistBase+0x10U) {
        ULONG cfg=VideoPortReadRegisterUlong((PULONG)
            ((PUCHAR)dev->Bar0MmioVirtual+c->RunlistBase+4U));
        ULONG chram=(cfg&0xfffffff0U)+c->HardwareChannelId*4U;
        if(chram<=dev->Bar0Length-4U) {
            ULONG state=VideoPortReadRegisterUlong((PULONG)
                ((PUCHAR)dev->Bar0MmioVirtual+chram));
            LogStr("NVX [GR-CLIENT]: CHRAM config=");LogHex(cfg);
            LogStr(" state=");LogHex(state);LogStr("\n");
        }
    }
    (void)NvxGspGetName(dev); /* Drain delayed firmware errors before teardown. */
    c->Faulted=TRUE;
    return FALSE;
#endif
}

#endif

BOOLEAN NvxGspOpenClientChannel(PVOID extension,NVX_3D_CHANNEL_LEASE *lease,
    PVOID backing,PHYSICAL_ADDRESS physical,ULONG64 gpuVa,ULONG64 bufferId,
    ULONG rmMemoryHandle)
{
#if NVX_ENABLE_GR_CHANNEL_PROBE || defined(NVX_OPENRM_FULL_RM)
    PNVX_DEVICE_EXTENSION dev=extension;
    NVX_GR_CLIENT_CHANNEL *c=NULL;
    NV_CHANNEL_ALLOC_PARAMS chan={0};
    NV_CONTEXT_DMA_ALLOCATION_PARAMS dma={0};
    NV_CHANNEL_GROUP_ALLOCATION_PARAMETERS tsg={0};
    NV_CTXSHARE_ALLOCATION_PARAMETERS share={0};
    NV2080_CTRL_GPU_PROMOTE_CTX_PARAMS *promote;
    const char *stage="preconditions";
    ULONG registration[46]={0};
    NVA06F_CTRL_BIND_PARAMS bind={NV2080_ENGINE_TYPE_GRAPHICS};
    ULONG slot,base,doorbellConfig;
#if defined(NVX_OPENRM_FULL_RM)
    ULONG classes[5]={0};
#else
    ULONG classes[5]={AMPERE_B,NVX_RM_CLASS_AMPERE_COMPUTE_B,
        NVX_RM_CLASS_KEPLER_I2M_B,NVX_RM_CLASS_FERMI_2D_A,
        NVX_RM_CLASS_AMPERE_DMA_COPY_B};
#endif
    NvU32 expectedToken,channelId;
    NVA06F_CTRL_GPFIFO_SCHEDULE_PARAMS schedule={NV_TRUE,NV_FALSE};
    BOOLEAN ok=FALSE;
    BOOLEAN openRm=FALSE;
#if !defined(NVX_OPENRM_FULL_RM)
    (void)openRm;
    (void)rmMemoryHandle;
#endif
#if defined(NVX_OPENRM_FULL_RM)
    ULONG channelClass=0;
    ULONG openRmClient=0,openRmDevice=0,openRmSubdevice=0,openRmVaSpace=0;
#endif
#if defined(NVX_OPENRM_FULL_RM)
    openRm=rmMemoryHandle &&
        Nvx3dOpenRmGetSessionHandles(dev,lease?lease->ClientToken:0,
            &openRmClient,&openRmDevice,&openRmSubdevice,&openRmVaSpace);
#endif
    if(!dev||!lease||!backing||!gpuVa||!bufferId||
#if defined(NVX_OPENRM_FULL_RM)
       !openRm||
       (openRm?!dev->OpenRmLifecycleState:
#endif
       (!dev->GspGrPromotionAccepted||!dev->GspClientGrLayout.count||
        !dev->GspGartReady||dev->GspGraphicsDeviceFaulted||
        dev->GspMmuFaultQueued)
#if defined(NVX_OPENRM_FULL_RM)
       )||
#else
       ||
#endif
       __sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) return FALSE;
    for(slot=0;slot<NVX_3D_CLIENT_SESSION_SLOTS;slot++)
        if(dev->Nvx3dClientSessions[slot].ClientToken==lease->ClientToken) break;
    if(slot==NVX_3D_CLIENT_SESSION_SLOTS) goto done;
    c=&dev->Nvx3dClientSessions[slot].Graphics;
    if(c->ClientToken) goto done; /* Never replace an existing live context. */
    VideoPortZeroMemory(c,sizeof(*c));
    c->ClientToken=lease->ClientToken;c->Virtual=backing;c->Physical=physical;
    c->GpuVa=gpuVa;c->BackingBufferId=bufferId;
#if defined(NVX_OPENRM_FULL_RM)
    c->OpenRmObjects=openRm;
#endif
    /* Handles are unique in the RM client namespace, including child objects. */
    base=0x61000000U+slot*0x100U;
    c->Memory=base+1;c->Notifier=base+2;c->Tsg=base+3;c->ContextShare=base+4;
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        if(!rmMemoryHandle) goto fail;
        c->Memory=rmMemoryHandle; /* Owned by the existing private BO entry. */
    } else {
#endif
        registration[0]=dev->GspClientHandle;registration[1]=dev->GspDeviceHandle;
        registration[2]=c->Memory;registration[3]=0x81;
        registration[4]=0x40000010U;registration[8]=0x10000U;
        registration[10]=16;registration[12]=16U<<16;
        for(ULONG i=0;i<16;i++) {
            ULONG64 page=((ULONG64)physical.QuadPart>>12)+i;
            registration[14+i*2]=(ULONG)page;registration[15+i*2]=(ULONG)(page>>32);
        }
        stage="scratch registration";
        if(!NvxGspCall(dev,4,registration,sizeof(registration))) goto fail;
        c->MemoryAllocated=TRUE;
#if defined(NVX_OPENRM_FULL_RM)
    }
#endif
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        if(!dev->GspUserdVirtual) {
            stage="device usermode doorbell mapping";
            goto fail;
        }
        /* RM maps one device-wide doorbell aperture during bootstrap.
         * Each private channel carries its own work-submit token, so sharing
         * this MMIO address does not share USERD, GPFIFO, TSG, or GR state. */
        c->UsermodeMapping=dev->GspUserdVirtual;
    }
#endif
    dma.flags=DRF_DEF(OS03,_FLAGS,_MAPPING,_KERNEL)|DRF_DEF(OS03,_FLAGS,_HASH_TABLE,_DISABLE);
    dma.hMemory=c->Memory;dma.offset=0xe000;dma.limit=0xfff;
    stage="notifier";
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        if(!Nvx3dOpenRmAllocObject(dev,c->ClientToken,openRmDevice,
                c->Notifier,NV01_CONTEXT_DMA,&dma,sizeof(dma))) goto fail;
    } else if(!NvxGspAlloc(dev,dev->GspDeviceHandle,c->Notifier,
                NV01_CONTEXT_DMA,&dma,sizeof(dma))) goto fail;
#else
    if(!NvxGspAlloc(dev,dev->GspDeviceHandle,c->Notifier,
                NV01_CONTEXT_DMA,&dma,sizeof(dma))) goto fail;
#endif
    c->NotifierAllocated=TRUE;
    tsg.hVASpace=dev->GspVaSpaceHandle;
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) tsg.hVASpace=openRmVaSpace;
#endif
    tsg.engineType=NV2080_ENGINE_TYPE_GRAPHICS;
    stage="TSG";
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        if(!Nvx3dOpenRmAllocObject(dev,c->ClientToken,openRmDevice,c->Tsg,
                KEPLER_CHANNEL_GROUP_A,&tsg,sizeof(tsg))) goto fail;
    } else if(!NvxGspAlloc(dev,dev->GspDeviceHandle,c->Tsg,
                KEPLER_CHANNEL_GROUP_A,&tsg,sizeof(tsg))) goto fail;
#else
    if(!NvxGspAlloc(dev,dev->GspDeviceHandle,c->Tsg,
            KEPLER_CHANNEL_GROUP_A,&tsg,sizeof(tsg))) goto fail;
#endif
    c->TsgAllocated=TRUE;
    share.hVASpace=dev->GspVaSpaceHandle;
    share.flags=NV_CTXSHARE_ALLOCATION_FLAGS_SUBCONTEXT_SYNC;
    stage="context share";
#if defined(NVX_OPENRM_FULL_RM)
    share.hVASpace=openRm?openRmVaSpace:dev->GspVaSpaceHandle;
    if(openRm) {
        if(!Nvx3dOpenRmAllocObject(dev,c->ClientToken,c->Tsg,c->ContextShare,
                FERMI_CONTEXT_SHARE_A,&share,sizeof(share))) goto fail;
    } else if(!NvxGspAlloc(dev,c->Tsg,c->ContextShare,
                FERMI_CONTEXT_SHARE_A,&share,sizeof(share))) goto fail;
#else
    if(!NvxGspAlloc(dev,c->Tsg,c->ContextShare,
            FERMI_CONTEXT_SHARE_A,&share,sizeof(share))) goto fail;
#endif
    /* Direct GSP allocation needs the explicit context object, as does the
     * verified boot setup; full host RM normally creates it in the TSG path. */
    stage="kernel graphics context";
#if defined(NVX_OPENRM_FULL_RM)
    if(!openRm && !NvxGspAlloc(dev,c->Tsg,base+6,
            KERNEL_GRAPHICS_CONTEXT,NULL,0)) goto fail;
#else
    if(!NvxGspAlloc(dev,c->Tsg,base+6,KERNEL_GRAPHICS_CONTEXT,NULL,0)) goto fail;
#endif
    chan.gpFifoOffset=gpuVa+0x9000;chan.gpFifoEntries=512;
#if defined(NVX_OPENRM_FULL_RM)
    stage="supported channel classes";
    if(openRm && !NvxGrOpenRmChannelClasses(dev,c->ClientToken,
            &channelClass,classes)) goto fail;
    stage="OpenRM USERD and GPFIFO layout";
    if(openRm && !NvxGrOpenRmChannelBacking(dev,c->ClientToken,c->Memory,
            gpuVa,&chan,&c->UserdOffset,&c->UserdAperture,
            &c->UserdAttribute)) goto fail;
#endif
    /* The actual upstream allocator chooses the ChID and enforces USERD
     * owner isolation. This adapter supplies OS ownership, not page arithmetic. */
    stage="upstream channel-ID allocation";
#if defined(NVX_OPENRM_FULL_RM)
    if(!openRm) {
#endif
    if(!dev->GspChannelIdHeap&&
       nvx_openrm_chid_heap_create(&dev->GspChannelIdHeap)!=NV_OK) goto fail;
    if(nvx_openrm_chid_alloc(dev->GspChannelIdHeap,&c->ClientToken,
            NVX_GR_CLIENT_USERD_OFFSET,&channelId)!=NV_OK) goto fail;
    c->HardwareChannelId=channelId;c->HardwareIdAllocated=TRUE;
    if(!nvx_openrm_channel_identity(channelId,0,&chan.flags,&expectedToken)) goto fail;
#if defined(NVX_OPENRM_FULL_RM)
    }
#endif
    chan.hContextShare=c->ContextShare;chan.engineType=NV2080_ENGINE_TYPE_GRAPHICS;
    chan.hObjectError=c->Notifier;
    if(!openRm) {
        chan.hUserdMemory[0]=c->Memory;
        chan.userdOffset[0]=NVX_GR_CLIENT_USERD_OFFSET;
    }
    c->GpfifoEntries=chan.gpFifoEntries;
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        chan.hVASpace=0; /* hContextShare carries the session VASpace. */
        chan.internalFlags=0; /* OpenRM derives internal channel policy. */
    } else
#endif
    chan.internalFlags=nvx_openrm_channel_internal_flags();
    stage="channel memory descriptors";
#if defined(NVX_OPENRM_FULL_RM)
    if(!openRm) {
#endif
        if(!nvx_openrm_channel_memory(&chan,(NvU64)physical.QuadPart+0xa000,
            (NvU64)physical.QuadPart+NVX_GR_CLIENT_USERD_OFFSET,
            (NvU64)physical.QuadPart+0xc000,
            (NvU64)physical.QuadPart+0xe000)) goto fail;
#if defined(NVX_OPENRM_FULL_RM)
    }
#endif
    /* Explicitly zero USERD, RAMFC, GPFIFO, and pushbuffer scratch regions
       before RM publishes descriptors and the hardware channel is scheduled. */
    if(openRm)
        VideoPortZeroMemory((PUCHAR)backing+c->UserdOffset,0x200U);
    VideoPortZeroMemory((PUCHAR)backing+0x9000,0x7000);
    __sync_synchronize();
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        stage="OpenRM GPFIFO allocation";
        if(!Nvx3dOpenRmAllocObject(dev,c->ClientToken,c->Tsg,base+5,
                channelClass,&chan,sizeof(chan))) goto fail;
        stage="OpenRM GPFIFO entries";
        c->GpfifoEntries=chan.gpFifoEntries;
        if(!c->GpfifoEntries||
           c->GpfifoEntries>(NVX_GR_CLIENT_BACKING_BYTES-0x9000U)/8U)
            goto fail;
        c->Channel=base+5;
        channelId=chan.cid;
        stage="OpenRM channel ID";
        if(!channelId) goto fail;
        c->HardwareChannelId=channelId;
    } else
#endif
    {
        if(!NvxGspAlloc(dev,c->Tsg,base+5,AMPERE_CHANNEL_GPFIFO_A,
                &chan,sizeof(chan))) goto fail;
        c->Channel=base+5;
    }
    stage="engine objects";
    for(ULONG i=0;i<5;i++) {
        ULONG object=base+0x10U+i;
        if(!classes[i]) continue;
#if defined(NVX_OPENRM_FULL_RM)
        if(openRm) {
            if(!Nvx3dOpenRmAllocObject(dev,c->ClientToken,c->Channel,
                    object,classes[i],NULL,0)) goto fail;
        } else
#endif
        if(!NvxGspAlloc(dev,c->Channel,object,classes[i],NULL,0)) goto fail;
        c->Objects[i]=object;
        c->ObjectClasses[i]=classes[i];
#if defined(NVX_OPENRM_FULL_RM)
        if(openRm) {
            if(!NvxGrOpenRmGetClassEngineId(dev,c->ClientToken,c->Channel,
                    object,classes[i],&c->ClassIds[i])) goto fail;
        } else
#endif
        if(!NvxGspGetClassEngineId(dev,c->Channel,object,&c->ClassIds[i])) goto fail;
    }
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        NVC36F_CTRL_CMD_GPFIFO_GET_WORK_SUBMIT_TOKEN_PARAMS tokenParams={0};
        /* OpenRM's channel submission contract queries this only after an
         * engine object is attached to the newly allocated channel. Match
         * nvGpuOps engineAllocate(), which creates its engine object before
         * asking RM for the channel-specific doorbell token. */
        stage="OpenRM submit token";
        if(!Nvx3dOpenRmControlObject(dev,c->ClientToken,c->Channel,
                NVC36F_CTRL_CMD_GPFIFO_GET_WORK_SUBMIT_TOKEN,&tokenParams,
                sizeof(tokenParams)) || !tokenParams.workSubmitToken) goto fail;
        expectedToken=tokenParams.workSubmitToken;
    }
#endif
    stage="bind";
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        if(!Nvx3dOpenRmControlObject(dev,c->ClientToken,c->Channel,
                NVC36F_CTRL_CMD_BIND,&bind,sizeof(bind))) goto fail;
    } else
#endif
    if(!NvxGspControl(dev,c->Channel,NVA06F_CTRL_CMD_BIND,&bind,sizeof(bind))) goto fail;
#if defined(NVX_OPENRM_FULL_RM)
    if(!openRm) {
#endif
    /* Upstream selects which buffers need physical initialization. All global
     * IDs use the boot backing, already initialized before client admission. */
    promote=(NV2080_CTRL_GPU_PROMOTE_CTX_PARAMS *)&dev->GrContextInfoParams;
    VideoPortZeroMemory(promote,sizeof(*promote));
    promote->engineType=NV2080_ENGINE_TYPE_GRAPHICS;
    promote->hChanClient=dev->GspClientHandle;promote->hObject=c->Channel;
    for(ULONG i=0;i<dev->GspClientGrLayout.count;i++) {
        const NVX_GR_BUFFER *b=&dev->GspClientGrLayout.buffers[i];
        NvBool global=nvx_openrm_context_is_global(b->id),add;
        NvU64 physicalBase=global?(NvU64)dev->GspGrContextPhysical.QuadPart:
            (NvU64)physical.QuadPart+NVX_GR_CLIENT_CONTEXT_OFFSET;
        if(nvx_openrm_context_init_entry(b->id,physicalBase+b->offset,b->size,
            global,&promote->promoteEntry[promote->entryCount],&add)!=NV_OK) goto fail;
        if(add) promote->entryCount++;
    }
    stage="physical context initialization";
    __sync_synchronize();
    if(!NvxGspControl(dev,dev->GspSubdeviceHandle,NV2080_CTRL_CMD_GPU_PROMOTE_CTX,promote,sizeof(*promote))) goto fail;
    VideoPortZeroMemory(promote,sizeof(*promote));
    promote->engineType=NV2080_ENGINE_TYPE_GRAPHICS;
    promote->hChanClient=dev->GspClientHandle;promote->hObject=c->Channel;
    promote->entryCount=dev->GspClientGrLayout.count;
    for(ULONG i=0;i<dev->GspClientGrLayout.count;i++) {
        const NVX_GR_BUFFER *b=&dev->GspClientGrLayout.buffers[i];
        promote->promoteEntry[i].bufferId=(NvU16)b->id;
        promote->promoteEntry[i].gpuVirtAddr=(nvx_openrm_context_is_global(b->id)?GSP_GR_CONTEXT_GPU_VA:
            gpuVa+NVX_GR_CLIENT_CONTEXT_OFFSET)+b->offset;
    }
    /* A failed promote may have installed a subset of bindings. Evict before
     * releasing backing even when the control returns failure. */
    stage="context VA binding";
    c->Promoted=TRUE;
    if(!NvxGspControl(dev,dev->GspSubdeviceHandle,NV2080_CTRL_CMD_GPU_PROMOTE_CTX,promote,sizeof(*promote))) goto fail;
#if defined(NVX_OPENRM_FULL_RM)
    }
#endif
    stage="runlist identity";
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        c->RunlistBase=0;
        c->RunlistId=0;
    } else
#endif
    if(!NvxGspQueryGraphicsRunlist(dev,&c->RunlistBase)) goto fail;
#if defined(NVX_OPENRM_FULL_RM)
    if(!openRm) {
#endif
    if(!c->RunlistBase||dev->Bar0Length<0x30094||c->RunlistBase>dev->Bar0Length-0x304) goto fail;
    doorbellConfig=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+c->RunlistBase+8));
    if(doorbellConfig==0xffffffffU||(doorbellConfig&0xffff0000U)==0xbadf0000U) goto fail;
    c->RunlistId=(doorbellConfig>>16)&0x7fU;
#if defined(NVX_OPENRM_FULL_RM)
    if(!openRm && !nvx_openrm_channel_identity(channelId,
            c->RunlistId,&chan.flags,&expectedToken)) goto fail;
#else
    if(!nvx_openrm_channel_identity(channelId,c->RunlistId,
            &chan.flags,&expectedToken)) goto fail;
#endif
#if defined(NVX_OPENRM_FULL_RM)
    }
#endif
    /* GET_WORK_SUBMIT_TOKEN is not implemented by the pinned direct GSP
     * path. Supply the host-RM service using the explicitly reserved ChID.
     * Avoid sending the known-unsupported firmware control on each open. */
    c->SubmitToken=expectedToken;
    stage="schedule";
#if defined(NVX_OPENRM_FULL_RM)
    if(openRm) {
        NVC36F_CTRL_GPFIFO_SCHEDULE_PARAMS rmSchedule={NV_TRUE,NV_FALSE};
        if(!Nvx3dOpenRmControlObject(dev,c->ClientToken,c->Channel,
                NVC36F_CTRL_CMD_GPFIFO_SCHEDULE,&rmSchedule,
                sizeof(rmSchedule))) goto fail;
    } else
#endif
    if(!NvxGspControl(dev,c->Channel,NVA06F_CTRL_CMD_GPFIFO_SCHEDULE,
            &schedule,sizeof(schedule))) goto fail;
    c->Scheduled=TRUE;
    stage="private queue fence verification";
    if(!NvxGrVerifyClientQueue(dev,c)) goto fail;
    c->Ready=TRUE;
    ok=NvxGspGetClientChannel(dev,lease);
    LogStr("NVX [GR-CLIENT]: private queue verified token=");LogHex(c->ClientToken);
    LogStr(" channel=");LogHex(c->Channel);LogStr(" submit-token=");LogHex(c->SubmitToken);
    LogStr(" USERD-page=");LogHex(channelId/8U);
    LogStr(" USERD-slot=");LogHex(channelId%8U);
    LogStr(" queueVA=");LogHex(c->GpuVa);LogStr(" contextVA=");
    LogHex(c->GpuVa+NVX_GR_CLIENT_CONTEXT_OFFSET);LogStr("\n");
    goto done;
fail:
    LogStr("NVX [GR-CLIENT]: creation failed token=");LogHex(c->ClientToken);
    LogStr(" stage=");LogStr(stage);LogStr("\n");
    (void)NvxGrDestroyClient(dev,c);
done:
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return ok;
#else
    (void)extension;(void)lease;(void)backing;(void)physical;(void)gpuVa;(void)bufferId;(void)rmMemoryHandle;
    return FALSE;
#endif
}
