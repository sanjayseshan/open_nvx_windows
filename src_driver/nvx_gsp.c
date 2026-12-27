/*
 * NVIDIA GSP RPC, memory, channel, and submission services
 * Target: Windows XP XDDM miniport
 *
 * Implements Falcon IMEM DMA transfer, bootloader staging, queue initialization,
 * checked RM objects, and an isolated GPU copy/completion probe. Native
 * display channels and XDDM acceleration integration remain separate work.
 */

#include "nvx_gsp.h"
#include "nvx_fw.h"
#include "nvx_rpc.h"
#include "nvx_seq.h"
#include "nvx_mmu.h"
#include "nvx_gr_context.h"
#include "nvx_openrm_shim.h"
#include "nvx_3d_abi.h"
#include <class/cl0002.h>
#include <class/cl0090.h>
#include <class/clc369.h>
#include <class/clc597tex.h> /* 620 dropped clc097tex.h; the Turing TEXHEAD_BL/TEXSAMP layout is identical */
#include <class/clb069.h>
#include <ctrl/ctrlb069.h>
#include <ctrl/ctrl2080/ctrl2080internal.h>
#include <ctrl/ctrl2080/ctrl2080gpu.h>
#include <ctrl/ctrl2080/ctrl2080nvd.h>
#include <ctrl/ctrl2080/ctrl2080dma.h>
#include <ctrl/ctrl0080/ctrl0080gpu.h>
#include <class/clc46f.h>
#include <class/clc56f.h>
#include <class/clc597.h>
#include <class/clc5b5.h>
#include <class/clc5c0.h>
#include <class/clc697.h>
#include <class/clc6b5.h>
#include <class/clc6c0.h>
#include <class/clc797.h>
#include <class/clc7b5.h>
#include <class/clc7c0.h>
#include <class/clc997.h>
#include <class/clc9c0.h>
#include <ctrl/ctrlc36f.h>
#include <ctrl/ctrl906f.h>
#include <stddef.h>

static VOID NvxGspRecordNvc0BatchTiming(NVX_GR_CLIENT_CHANNEL *channel,
    ULONG dwordCount,ULONG64 pollCount,ULONG retries)
{
    if(!channel) return;
    channel->PerfSubmitCount++;
    channel->PerfDwordCount+=dwordCount;
    channel->PerfFenceWaitPolls+=pollCount;
    if(pollCount>channel->PerfFenceWaitMaxPolls)
        channel->PerfFenceWaitMaxPolls=pollCount;
    channel->PerfDoorbellRetries+=retries;
}

/* Build the class-defined semaphore release for the RM graphics object. */
static BOOLEAN NvxGspGetGraphicsSemaphoreRelease(ULONG graphicsClass,
    ULONG *method, ULONG *release)
{
    if(!method||!release) return FALSE;
    switch(graphicsClass) {
    case TURING_A:
        *method=NVC597_SET_REPORT_SEMAPHORE_A;
        *release=DRF_DEF(C597,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
            DRF_DEF(C597,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
            DRF_DEF(C597,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
            DRF_DEF(C597,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
        return TRUE;
    case AMPERE_A:
        *method=NVC697_SET_REPORT_SEMAPHORE_A;
        *release=DRF_DEF(C697,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
            DRF_DEF(C697,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
            DRF_DEF(C697,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
            DRF_DEF(C697,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
        return TRUE;
    case AMPERE_B:
        *method=NVC797_SET_REPORT_SEMAPHORE_A;
        *release=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
            DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
            DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
            DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
        return TRUE;
    default:
        return FALSE;
    }
}

static BOOLEAN NvxGspGetGraphicsWaitForIdle(ULONG graphicsClass,
                                            ULONG *method)
{
    if(!method) return FALSE;
    switch(graphicsClass) {
    case TURING_A:  *method=NVC597_WAIT_FOR_IDLE; return TRUE;
    case AMPERE_A:  *method=NVC697_WAIT_FOR_IDLE; return TRUE;
    case AMPERE_B:  *method=NVC797_WAIT_FOR_IDLE; return TRUE;
    default: return FALSE;
    }
}

static __inline ULONG64 NvxGspReadTsc(VOID)
{
    ULONG low,high;
    __asm__ __volatile__("rdtsc" : "=a"(low), "=d"(high));
    return ((ULONG64)high<<32)|low;
}

static VOID NvxGspCaptureNvc0Batch(PNVX_DEVICE_EXTENSION dev,
    NVX_GR_CLIENT_CHANNEL *channel,
    const ULONG *dwords,ULONG dwordCount,
    const NVX_3D_ALLOC_BUFFER *allocations,ULONG allocationCount,
    ULONG64 pushGpuVa,ULONG64 fenceValue)
{
    NVX_NVC0_BATCH_CAPTURE *capture;
    ULONG i,firstCount,lastCount;
    if(!dev||!channel||!dwords||!dwordCount) return;
    capture=&channel->Nvc0Captures[channel->Nvc0CaptureHead];
    /* The ring is overwritten incrementally. Clear only active metadata;
       the payload is bounded by CapturedDwords at fault-log time. */
    capture->FenceValue=fenceValue;
    capture->PushGpuVa=pushGpuVa;
    capture->DwordCount=dwordCount;
    capture->ReferenceCount=allocationCount;
    if(capture->ReferenceCount>NVX_3D_MAX_BATCH_BUFFERS)
        capture->ReferenceCount=NVX_3D_MAX_BATCH_BUFFERS;
    for(i=0;i<capture->ReferenceCount;i++) {
        capture->BufferIds[i]=allocations[i].BufferId;
        capture->BufferGpuVas[i]=allocations[i].GpuVa;
        capture->BufferBytes[i]=allocations[i].Bytes;
        capture->BufferUsage[i]=allocations[i].Usage;
        capture->BufferWidth[i]=allocations[i].Width;
        capture->BufferHeight[i]=allocations[i].Height;
        capture->BufferPitchBytes[i]=allocations[i].PitchBytes;
        capture->BufferTileMode[i]=allocations[i].TileMode;
        capture->BufferMemoryKind[i]=allocations[i].MemoryKind;
    }
    if(dwordCount<=NVX_NVC0_CAPTURE_DWORDS) {
        capture->CapturedDwords=dwordCount;
        VideoPortMoveMemory(capture->Dwords,(PVOID)dwords,
                            dwordCount*sizeof(ULONG));
    } else {
        firstCount=NVX_NVC0_CAPTURE_DWORDS/2U;
        lastCount=NVX_NVC0_CAPTURE_DWORDS-firstCount;
        capture->CapturedDwords=NVX_NVC0_CAPTURE_DWORDS;
        VideoPortMoveMemory(capture->Dwords,(PVOID)dwords,
                            firstCount*sizeof(ULONG));
        VideoPortMoveMemory(capture->Dwords+firstCount,
            (PVOID)(dwords+dwordCount-lastCount),lastCount*sizeof(ULONG));
        /* Keep only the bounded head/tail preview here. Copying a complete
           16K-dword push buffer on every submission materially perturbs the
           workload and can hide timing-sensitive faults. */
    }
    channel->Nvc0CaptureHead=(channel->Nvc0CaptureHead+1U)%
                            NVX_NVC0_CAPTURE_BATCH_SLOTS;
    if(channel->Nvc0CaptureCount<NVX_NVC0_CAPTURE_BATCH_SLOTS)
        channel->Nvc0CaptureCount++;
}

static VOID NvxGspLogCaptureDword(ULONG value)
{
    static const char digits[]="0123456789ABCDEF";
    char text[9];
    ULONG i;
    for(i=0;i<8U;i++) text[7U-i]=digits[(value>>(i*4U))&0xfU];
    text[8]='\0';
    LogStr(text);LogStr(" ");
}

static VOID NvxGspLogNvc0FaultCapture(PNVX_DEVICE_EXTENSION dev,
                                      NVX_GR_CLIENT_CHANNEL *channel,
                                      ULONG64 faultVa)
{
    ULONG i,j,index,fullCaptureRelevant=0;
    if(!dev||!channel||channel->FaultCaptureLogged) return;
    channel->FaultCaptureLogged=TRUE;
    LogStr("NVX [NVC0-FAULT-CAPTURE]: token=");LogHex(channel->ClientToken);
    LogStr(" batches=");LogHex(channel->Nvc0CaptureCount);LogStr("\n");
    for(i=0;i<channel->Nvc0CaptureCount;i++) {
        NVX_NVC0_BATCH_CAPTURE *capture;
        index=(channel->Nvc0CaptureHead+NVX_NVC0_CAPTURE_BATCH_SLOTS-
               channel->Nvc0CaptureCount+i)%NVX_NVC0_CAPTURE_BATCH_SLOTS;
        capture=&channel->Nvc0Captures[index];
        LogStr("NVX [NVC0-FAULT-BATCH]: fence=");LogHex(capture->FenceValue);
        LogStr(" pushVA=");LogHex(capture->PushGpuVa);
        LogStr(" sourceDwords=");LogHex(capture->DwordCount);
        LogStr(" capturedDwords=");LogHex(capture->CapturedDwords);
        LogStr(" refs=");LogHex(capture->ReferenceCount);LogStr("\n");
        for(j=0;j<capture->ReferenceCount;j++) {
            ULONG64 end=0;
            LogStr("NVX [NVC0-FAULT-BO]: id=");LogHex(capture->BufferIds[j]);
            LogStr(" gpuVA=");LogHex(capture->BufferGpuVas[j]);
            LogStr(" bytes=");LogHex(capture->BufferBytes[j]);
            LogStr(" usage=");LogHex(capture->BufferUsage[j]);
            LogStr(" width=");LogHex(capture->BufferWidth[j]);
            LogStr(" height=");LogHex(capture->BufferHeight[j]);
            LogStr(" pitch=");LogHex(capture->BufferPitchBytes[j]);
            LogStr(" tile=");LogHex(capture->BufferTileMode[j]);
            LogStr(" kind=");LogHex(capture->BufferMemoryKind[j]);
            if(capture->BufferGpuVas[j]<=~0ULL-capture->BufferBytes[j]) {
                end=capture->BufferGpuVas[j]+capture->BufferBytes[j];
                if(faultVa>=capture->BufferGpuVas[j]&&faultVa<end) {
                    LogStr(" faultOffset=");
                    LogHex(faultVa-capture->BufferGpuVas[j]);
                } else if(faultVa>=end) {
                    LogStr(" faultPastEnd=");LogHex(faultVa-end);
                }
            }
            LogStr("\n");
        }
        LogStr("NVX [NVC0-FAULT-DWORDS]: fence=");LogHex(capture->FenceValue);
        LogStr("\n");
        for(j=0;j<capture->CapturedDwords;j++) {
            if(j%8U==0U) LogStr("  ");
            NvxGspLogCaptureDword(capture->Dwords[j]);
            if(j%8U==7U||j+1U==capture->CapturedDwords) LogStr("\n");
        }
        if(capture->FenceValue==dev->Nvx3dFullCaptureFence&&
           capture->FenceValue&&
           dev->Nvx3dFullCaptureClientToken==channel->ClientToken)
            fullCaptureRelevant=1U;
    }
    if(fullCaptureRelevant&&
       dev->Nvx3dFullCaptureDwordCount<=NVX_3D_MAX_PUSH_DWORDS) {
        LogStr("NVX [NVC0-FAULT-FULL-DWORDS]: fence=");
        LogHex(dev->Nvx3dFullCaptureFence);
        LogStr(" count=");LogHex(dev->Nvx3dFullCaptureDwordCount);
        LogStr("\n");
        for(j=0;j<dev->Nvx3dFullCaptureDwordCount;j++) {
            if(j%8U==0U) LogStr("  ");
            NvxGspLogCaptureDword(dev->Nvx3dFullCaptureDwords[j]);
            if(j%8U==7U||j+1U==dev->Nvx3dFullCaptureDwordCount)
                LogStr("\n");
        }
    }
}

VOID NvxGspLogClientSubmissionStats(PVOID HwDeviceExtension,ULONG64 clientToken)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    NVX_GR_CLIENT_CHANNEL *channel;
    if(!dev) return;
    channel=NvxGspFindClientChannel(dev,clientToken);
    if(!channel||!channel->PerfSubmitCount) return;
    LogStr("NVX [NVC0-PERF]: token=");LogHex(clientToken);
    LogStr(" process_id=");LogHex(channel->ProcessId);
    LogStr(" batches=");LogHex(channel->PerfSubmitCount);
    LogStr(" gpu_completed_batches=");LogHex(channel->CompletedBatches);
    LogStr(" completed_fence=");LogHex(channel->CompletedFence);
    LogStr(" dwords=");LogHex(channel->PerfDwordCount);
    LogStr(" buffer_lookup_slots=");LogHex(channel->PerfSubmitLookupSlots);
    LogStr(" buffer_lookup_cycles=");LogHex(channel->PerfBufferLookupCycles);
    LogStr(" submit_ioctl_count=");LogHex(channel->PerfSubmitIoctlCount);
    LogStr(" submit_ioctl_cycles=");LogHex(channel->PerfSubmitIoctlCycles);
    LogStr(" submit_ioctl_max_cycles=");LogHex(channel->PerfSubmitIoctlMaxCycles);
    LogStr(" batch_copy_cycles=");LogHex(channel->PerfBatchCopyCycles);
    LogStr(" push_copy_cycles=");LogHex(channel->PerfPushCopyCycles);
    LogStr(" pending_wait_cycles=");LogHex(channel->PerfBatchPendingCycles);
    LogStr(" validation_cycles=");LogHex(channel->PerfBatchValidationCycles);
    LogStr(" packet_validation_cycles=");LogHex(channel->PerfNvc0PacketValidationCycles);
    LogStr(" binding_validation_cycles=");LogHex(channel->PerfNvc0BindingValidationCycles);
    LogStr(" refs_total=");LogHex(channel->PerfBufferReferenceCount);
    LogStr(" relocs_total=");LogHex(channel->PerfRelocationCount);
    LogStr(" submit_failures=");LogHex(channel->PerfSubmitFailures);
    LogStr(" submit_cycles=");LogHex(channel->PerfSubmitCycles);
    LogStr(" submit_max_cycles=");LogHex(channel->PerfSubmitMaxCycles);
    LogStr(" fence_fast_poll_1us=");LogHex(channel->PerfFenceFastPolls);
    LogStr(" fence_wait_poll_loops=");LogHex(channel->PerfFenceWaitPolls);
    LogStr(" max_fence_wait_polls=");LogHex(channel->PerfFenceWaitMaxPolls);
    LogStr(" fence_wait_calls=");LogHex(channel->PerfFenceWaitCalls);
    LogStr(" submit_lock_poll_10us=");LogHex(channel->PerfSubmitLockPolls);
    LogStr(" doorbell_retries=");LogHex(channel->PerfDoorbellRetries);
    LogStr("\n");
    if(channel->PerfSubmitCount&&channel->CompletedBatches&&
       channel->CompletedFence) {
        LogStr("[NVX_GPU_FENCE_PROOF] result=NVC0_GPU_FENCE_COMPLETED process_id=");
        LogHex(channel->ProcessId);LogStr(" token=");LogHex(clientToken);
        LogStr(" submitted_batches=");LogHex(channel->PerfSubmitCount);
        LogStr(" completed_batches=");LogHex(channel->CompletedBatches);
        LogStr(" completed_fence=");LogHex(channel->CompletedFence);
        LogStr("\n");
    }
}

/* Long-running applications may not close their context before a test
 * timeout. Emit a cumulative snapshot only at coarse submission intervals. */
VOID NvxGspLogClientPerfSample(PVOID HwDeviceExtension,ULONG64 clientToken)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    NVX_GR_CLIENT_CHANNEL *channel;
    if(!dev) return;
    channel=NvxGspFindClientChannel(dev,clientToken);
    if(!channel||!channel->PerfSubmitCount) return;
    LogStr("NVX [NVC0-PERF-SAMPLE]: token=");LogHex(clientToken);
    LogStr(" process_id=");LogHex(channel->ProcessId);
    LogStr(" batches=");LogHex(channel->PerfSubmitCount);
    LogStr(" completed=");LogHex(channel->CompletedBatches);
    LogStr(" submit_ioctl_cycles=");LogHex(channel->PerfSubmitIoctlCycles);
    LogStr(" submit_ioctl_count=");LogHex(channel->PerfSubmitIoctlCount);
    LogStr(" submit_ioctl_max_cycles=");LogHex(channel->PerfSubmitIoctlMaxCycles);
    LogStr(" batch_copy_cycles=");LogHex(channel->PerfBatchCopyCycles);
    LogStr(" push_copy_cycles=");LogHex(channel->PerfPushCopyCycles);
    LogStr(" pending_wait_cycles=");LogHex(channel->PerfBatchPendingCycles);
    LogStr(" validation_cycles=");LogHex(channel->PerfBatchValidationCycles);
    LogStr(" packet_validation_cycles=");LogHex(channel->PerfNvc0PacketValidationCycles);
    LogStr(" binding_validation_cycles=");LogHex(channel->PerfNvc0BindingValidationCycles);
    LogStr(" buffer_lookup_slots=");LogHex(channel->PerfSubmitLookupSlots);
    LogStr(" submit_cycles=");LogHex(channel->PerfSubmitCycles);
    LogStr(" buffer_lookup_cycles=");LogHex(channel->PerfBufferLookupCycles);
    LogStr(" refs_total=");LogHex(channel->PerfBufferReferenceCount);
    LogStr(" relocs_total=");LogHex(channel->PerfRelocationCount);
    LogStr(" submit_lock_poll_10us=");LogHex(channel->PerfSubmitLockPolls);
    LogStr(" fence_wait_calls=");LogHex(channel->PerfFenceWaitCalls);
    LogStr(" fence_wait_poll_loops=");LogHex(channel->PerfFenceWaitPolls);
    LogStr(" submit_failures=");LogHex(channel->PerfSubmitFailures);
    LogStr(" doorbell_retries=");LogHex(channel->PerfDoorbellRetries);
    LogStr("\n");
}

_Static_assert(GSP_VRAM_MAP_BYTES ==
               GSP_VRAM_SLICE_COUNT * GSP_VRAM_SLICE_BYTES,
               "VRAM PTE slices must cover the published aperture");
_Static_assert(GSP_VRAM_LPT_OFFSET + GSP_VRAM_SLICE_COUNT * 0x100UL ==
               GSP_VRAM_TABLE_BYTES,
               "VRAM allocation must contain all large-page tables");
_Static_assert(GSP_UPLOAD_PTE_OFFSET + 0x1000UL <= GSP_PAGE_TABLES_SIZE,
               "page-table allocation must contain the upload SPT");
_Static_assert(GSP_PAGE_TABLES_OFFSET + GSP_PAGE_TABLES_SIZE <=
               GSP_DISPLAY_PUSH_OFFSET,
               "page-table pool must not overlap display push buffers");

#ifndef NVX_ENABLE_GR_CHANNEL_PROBE
#define NVX_ENABLE_GR_CHANNEL_PROBE 0
#endif
#ifndef NVX_ENABLE_GR_SUBMISSION_PROBE
#define NVX_ENABLE_GR_SUBMISSION_PROBE 0
#endif
#ifndef NVX_ENABLE_GR_PROMOTE_PROBE
#define NVX_ENABLE_GR_PROMOTE_PROBE 0
#endif
#ifndef NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE
#define NVX_ENABLE_GR_UNPRIVILEGED_CONTEXT_PROBE 0
#endif

#define NVX_RM_CLASS_KEPLER_I2M_B        0x0000a140U
#define NVX_RM_CLASS_AMPERE_DMA_COPY_B   0x0000c7b5U
#define NVX_RM_CLASS_FERMI_2D_A          0x0000902dU
#define NVX_RM_OBJECT_NVC0_M2MF          0xc6970010U
#define NVX_RM_OBJECT_NVC0_COPY          0xc6970011U
#define NVX_RM_OBJECT_NVC0_2D            0xc6970012U
#define NVX_RM_OBJECT_NVC0_COMPUTE       0xc6970013U
#define NVX_RM_CLASS_AMPERE_COMPUTE_B    0x0000c7c0U

/* Convert a pixel coordinate in an Ampere/Turing 2D GOB ARGB target to its
   byte offset. TileMode carries the vertical GOB block height in bits 6:4.
   The intra-GOB sector ordering differs from the legacy Fermi helper below. */
static ULONG NvxGspBlockLinearPixelOffsetEx(ULONG x,ULONG y,
                                             ULONG widthPixels,
                                             ULONG tileMode)
{
    return Nvx3dTuringColorPixelOffset(x,y,widthPixels,tileMode);
}

static ULONG NvxGspBlockLinearPixelOffset(ULONG x,ULONG y,ULONG widthPixels)
{
    return NvxGspBlockLinearPixelOffsetEx(x,y,widthPixels,0);
}

static ULONG NvxGspReadBlockLinearPixel(const volatile UCHAR *bytes,
                                         ULONG x,ULONG y,ULONG widthPixels)
{
    return *(const volatile ULONG *)(bytes+
        NvxGspBlockLinearPixelOffset(x,y,widthPixels));
}

/* NVK's zeta surfaces use a one-GOB vertical block (y_log2 == 0), matching
   the bounded ZF32 diagnostic's SET_ZT_BLOCK_SIZE state. */
static ULONG NvxGspReadDepthBlockLinearPixel(const volatile UCHAR *bytes,
                                              ULONG x,ULONG y,
                                              ULONG widthPixels)
{
    ULONG lx=x&15U,ly=y&7U;
    ULONG k=(lx&1U)|((lx&2U))|((ly&1U)<<2)|((lx&4U)<<1)|
        ((ly&2U)<<3)|((ly&4U)<<3)|((lx&8U)<<3);
    ULONG gobsPerRow=(widthPixels+15U)/16U;
    ULONG gob=(y/8U)*gobsPerRow+(x/16U);
    return *(const volatile ULONG *)(bytes+gob*512U+k*4U);
}

#if NVX_ENABLE_GR_SUBMISSION_PROBE
/* The first two programs are NVIDIA's MIT-licensed Ampere head-surface
 * vertex and basic fragment shaders (offsets 0x000 and 0x300). */
__asm__(".section .rdata,\"dr\"\n"
        ".balign 256\n"
        ".globl NvxAmpereHeadSurfacePrograms\n"
        "NvxAmpereHeadSurfacePrograms:\n"
        ".incbin \"../submodules/open-gpu-kernel-modules/src/nvidia-modeset/src/shaders/g_ampere_shaders\", 0, 1408\n"
        ".text\n");
extern const UCHAR NvxAmpereHeadSurfacePrograms[1408];

static VOID NvxGspBuildProbeTexture(PULONG sampler, PULONG header, ULONG64 gpuVa)
{
    VideoPortZeroMemory(sampler,8*sizeof(ULONG));
    VideoPortZeroMemory(header,8*sizeof(ULONG));
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_COMPONENTS,_SIZES_A8B8G8R8,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_R_DATA_TYPE,_NUM_UNORM,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_G_DATA_TYPE,_NUM_UNORM,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_B_DATA_TYPE,_NUM_UNORM,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_A_DATA_TYPE,_NUM_UNORM,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_X_SOURCE,_IN_R,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_Y_SOURCE,_IN_G,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_Z_SOURCE,_IN_B,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_W_SOURCE,_IN_A,header);
    FLD_SET_DRF_NUM_MW(C597,_TEXHEAD_BL,_ADDRESS_BITS31TO9,(ULONG)(gpuVa>>9),header);
    FLD_SET_DRF_NUM_MW(C597,_TEXHEAD_BL,_ADDRESS_BITS48TO32,(ULONG)(gpuVa>>32),header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_HEADER_VERSION,_SELECT_BLOCKLINEAR,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_GOBS_PER_BLOCK_WIDTH,_ONE_GOB,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_GOBS_PER_BLOCK_HEIGHT,_ONE_GOB,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_GOBS_PER_BLOCK_DEPTH,_ONE_GOB,header);
    FLD_SET_DRF_NUM_MW(C597,_TEXHEAD_BL,_WIDTH_MINUS_ONE,0,header);
    FLD_SET_DRF_NUM_MW(C597,_TEXHEAD_BL,_HEIGHT_MINUS_ONE,0,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_TEXTURE_TYPE,_TWO_D_NO_MIPMAP,header);
    FLD_SET_DRF_DEF_MW(C597,_TEXHEAD_BL,_BORDER_SIZE,_BORDER_SAMPLER_COLOR,header);
    FLD_SET_DRF_NUM_MW(C597,_TEXHEAD_BL,_NORMALIZED_COORDS,0,header);
    sampler[0]=DRF_DEF(C597,_TEXSAMP0,_ADDRESS_U,_CLAMP_TO_EDGE)|
                DRF_DEF(C597,_TEXSAMP0,_ADDRESS_V,_CLAMP_TO_EDGE)|
                DRF_DEF(C597,_TEXSAMP0,_ADDRESS_P,_CLAMP_TO_EDGE);
    sampler[1]=DRF_DEF(C597,_TEXSAMP1,_MAG_FILTER,_MAG_POINT)|
                DRF_DEF(C597,_TEXSAMP1,_MIN_FILTER,_MIN_POINT)|
                DRF_DEF(C597,_TEXSAMP1,_MIP_FILTER,_MIP_NONE);
}

#endif

/* Convert one normalized 8-bit channel to its IEEE-754 single-precision bit
 * pattern without relying on floating-point runtime helpers in the miniport. */
static ULONG NvxUnorm8ToFloatBits(ULONG channel)
{
    int exponent=-1;
    ULONG64 significand;
    channel&=0xffU;
    if(!channel) return 0;
    if(channel==255U) return 0x3f800000U;
    while((((ULONG64)channel)<<(-exponent))<255U) exponent--;
    significand=(((ULONG64)channel)<<(23-exponent));
    significand=(significand+127U)/255U;
    return ((ULONG)(exponent+127)<<23)|
           ((ULONG)significand-0x00800000U);
}

static inline ULONG NvxGspFloatBits(float value)
{
    union { float f; ULONG u; } bits;
    bits.f=value;
    return bits.u;
}

/* ABI checks deliberately target firmware 535, not the current OpenRM ABI. */
_Static_assert(sizeof(GspFwWprMeta) == 256, "WPR ABI");
_Static_assert(offsetof(GspFwWprMeta, verified) == 248, "WPR verified ABI");
_Static_assert(sizeof(GSP_ARGUMENTS_CACHED) == 80, "535 RM args ABI");
_Static_assert(sizeof(NV2080_CTRL_INTERNAL_GMMU_REGISTER_CLIENT_SHADOW_FAULT_BUFFER_PARAMS)==24032, "fault registration ABI");
_Static_assert(offsetof(NVX_DEVICE_EXTENSION,RpcRxRecord)%8==0, "RPC scratch alignment");
#if NVX_ENABLE_GR_CHANNEL_PROBE
static VOID NvxGspDumpFaultShadow(PNVX_DEVICE_EXTENSION dev);
#endif
_Static_assert(sizeof(LIBOS_MEMORY_REGION_INIT_ARGUMENT) == 32, "LibOS ABI");
_Static_assert(offsetof(RM_RISCV_UCODE_DESC, MonitorCodeOffset) == 48, "BL ABI");
_Static_assert(sizeof(VP_DEVICE_DESCRIPTION) == 8, "VideoPort DMA ABI");
_Static_assert(offsetof(VP_DEVICE_DESCRIPTION, Dma64BitAddresses) == 2, "DMA flags ABI");
typedef struct {
    ULONG index,flags;
    ULONG64 size,startInternal,limitInternal;
    ULONG bigPageSize;
    ULONG64 base;
} NVX_VASPACE_535;
_Static_assert(sizeof(NVX_VASPACE_535)==48,"535 VASpace ABI");
_Static_assert(offsetof(NVX_VASPACE_535,base)==40,"535 VASpace base");
typedef struct {
    ULONG owner,type,flags,width,height,pitch,attr,attr2,format,comprCovg,zcullCovg;
    ULONG64 rangeLo,rangeHi,size,alignment,offset,limit,address;
    ULONG ctagOffset,hVASpace,internalflags,tag;
} NVX_MEMORY_535;
_Static_assert(sizeof(NVX_MEMORY_535)==120,"535 memory alloc ABI");
_Static_assert(offsetof(NVX_MEMORY_535,size)==64,"535 memory size offset");
typedef struct {
    ULONG64 base,limit,reserved;
    ULONG performance;
    UCHAR compressed,iso,protectedMemory,blackList[17];
} NVX_FB_REGION_535;
_Static_assert(sizeof(NVX_FB_REGION_535)==48,"535 FB region ABI");
_Static_assert(offsetof(NVX_FB_REGION_535,protectedMemory)==30,"535 FB region flags");

static VOID NvxGspLogPbdmaFault(PNVX_DEVICE_EXTENSION dev)
{
    ULONG i;
    if(!dev||!dev->Bar0MmioVirtual||dev->Bar0Length<4) return;
    for(i=0;i<NVX_GR_RUNLIST_PBDMA_CONFIG_COUNT;i++) {
        ULONG configOffset=dev->GspGraphicsRunlistBase+
                           NVX_GR_RUNLIST_PBDMA_CONFIG(i);
        ULONG config,pbdmaId,pbdmaBase;
        ULONG intrOffset,intr1Offset,methodOffset,dataOffset,targetOffset;
        ULONG gpBaseOffset,gpBaseHiOffset,gpGetOffset,gpPutOffset,gpFetchOffset;
        ULONG statusOffset,topGetOffset,topGetHiOffset,pbFetchOffset,pbFetchHiOffset;
        ULONG gpCrcOffset,pbCrcOffset;
        ULONG pbGetOffset,pbGetHiOffset,pbPutOffset,pbPutHiOffset;
        ULONG pbHeaderOffset,pbCountOffset;
        ULONG intr,intr1,method,data,target,status,topGet,topGetHi;
        ULONG gpBase,gpBaseHi,gpGet,gpPut,gpFetch,pbFetch,pbFetchHi,gpCrc,pbCrc;
        ULONG pbGet,pbGetHi,pbPut,pbPutHi,pbHeader,pbCount;
        if(configOffset>dev->Bar0Length-4) break;
        config=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+
                                                   configOffset));
        if(!(config&NVX_GR_RUNLIST_PBDMA_CONFIG_VALID)) continue;
        pbdmaId=config&0xffU;
        pbdmaBase=((config>>10)&0xffffU)<<10;
        intrOffset=pbdmaBase+NVX_PPBDMA_INTR_0_REL;
        intr1Offset=pbdmaBase+NVX_PPBDMA_INTR_1_REL;
        methodOffset=pbdmaBase+NVX_PPBDMA_METHOD0_REL;
        dataOffset=pbdmaBase+NVX_PPBDMA_DATA0_REL;
        targetOffset=pbdmaBase+NVX_PPBDMA_TARGET_REL;
        statusOffset=pbdmaBase+NVX_PPBDMA_STATUS_REL;
        topGetOffset=pbdmaBase+NVX_PPBDMA_TOP_LEVEL_GET_REL;
        topGetHiOffset=pbdmaBase+NVX_PPBDMA_TOP_LEVEL_GET_HI_REL;
        gpBaseOffset=pbdmaBase+NVX_PPBDMA_GP_BASE_REL;
        gpBaseHiOffset=pbdmaBase+NVX_PPBDMA_GP_BASE_HI_REL;
        gpGetOffset=pbdmaBase+NVX_PPBDMA_GP_GET_REL;
        gpPutOffset=pbdmaBase+NVX_PPBDMA_GP_PUT_REL;
        gpFetchOffset=pbdmaBase+NVX_PPBDMA_GP_FETCH_REL;
        pbFetchOffset=pbdmaBase+NVX_PPBDMA_PB_FETCH_REL;
        pbFetchHiOffset=pbdmaBase+NVX_PPBDMA_PB_FETCH_HI_REL;
        gpCrcOffset=pbdmaBase+NVX_PPBDMA_GP_CRC_REL;
        pbGetOffset=pbdmaBase+NVX_PPBDMA_PB_GET_REL;
        pbGetHiOffset=pbdmaBase+NVX_PPBDMA_PB_GET_HI_REL;
        pbPutOffset=pbdmaBase+NVX_PPBDMA_PB_PUT_REL;
        pbPutHiOffset=pbdmaBase+NVX_PPBDMA_PB_PUT_HI_REL;
        pbHeaderOffset=pbdmaBase+NVX_PPBDMA_PB_HEADER_REL;
        pbCountOffset=pbdmaBase+NVX_PPBDMA_PB_COUNT_REL;
        pbCrcOffset=pbdmaBase+NVX_PPBDMA_PB_CRC_REL;
        if(intrOffset>dev->Bar0Length-4||intr1Offset>dev->Bar0Length-4||
           statusOffset>dev->Bar0Length-4||topGetOffset>dev->Bar0Length-4||
           topGetHiOffset>dev->Bar0Length-4||
           methodOffset>dev->Bar0Length-4||dataOffset>dev->Bar0Length-4||
           targetOffset>dev->Bar0Length-4||gpBaseOffset>dev->Bar0Length-4||
           gpBaseHiOffset>dev->Bar0Length-4||gpGetOffset>dev->Bar0Length-4||
           gpPutOffset>dev->Bar0Length-4||gpFetchOffset>dev->Bar0Length-4||
           pbFetchOffset>dev->Bar0Length-4||pbFetchHiOffset>dev->Bar0Length-4||
           gpCrcOffset>dev->Bar0Length-4||pbCrcOffset>dev->Bar0Length-4||
           pbGetOffset>dev->Bar0Length-4||pbGetHiOffset>dev->Bar0Length-4||
           pbPutOffset>dev->Bar0Length-4||pbPutHiOffset>dev->Bar0Length-4||
           pbHeaderOffset>dev->Bar0Length-4||pbCountOffset>dev->Bar0Length-4) break;
        intr=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+intrOffset));
        if((intr&0xffff0000U)==0xbadf0000U) {
            LogStr("NVX [PBDMA]: BAR0 register window is unreadable at index=");
            LogHex(i);LogStr(" offset=");LogHex(intrOffset);LogStr(" value=");LogHex(intr);LogStr("\n");
            break;
        }
        intr1=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+intr1Offset));
        status=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+statusOffset));
        topGet=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+topGetOffset));
        topGetHi=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+topGetHiOffset));
        method=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+methodOffset));
        data=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+dataOffset));
        target=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+targetOffset));
        gpBase=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+gpBaseOffset));
        gpBaseHi=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+gpBaseHiOffset));
        gpGet=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+gpGetOffset));
        gpPut=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+gpPutOffset));
        gpFetch=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+gpFetchOffset));
        pbFetch=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbFetchOffset));
        pbFetchHi=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbFetchHiOffset));
        gpCrc=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+gpCrcOffset));
        pbGet=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbGetOffset));
        pbGetHi=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbGetHiOffset));
        pbPut=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbPutOffset));
        pbPutHi=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbPutHiOffset));
        pbHeader=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbHeaderOffset));
        pbCount=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbCountOffset));
        pbCrc=VideoPortReadRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual+pbCrcOffset));
        LogStr("NVX [PBDMA]: runlistIndex=");LogHex(i);
        LogStr(" id=");LogHex(pbdmaId);LogStr(" base=");LogHex(pbdmaBase);
        LogStr(" config=");LogHex(config);LogStr(" INTR0=");LogHex(intr);
        LogStr(" INTR1=");LogHex(intr1);LogStr(" STATUS=");LogHex(status);
        LogStr(" TARGET=");LogHex(target);
        LogStr(" METHOD0=");LogHex(method);LogStr(" DATA0=");LogHex(data);
        LogStr(" GP_BASE=");LogHex(gpBase);LogStr(" GP_BASE_HI=");LogHex(gpBaseHi);
        LogStr(" GP_GET=");LogHex(gpGet);LogStr(" GP_PUT=");LogHex(gpPut);LogStr("\n");
        LogStr("NVX [PBDMA-PB]: id=");LogHex(pbdmaId);
        LogStr(" TOP_GET=");LogHex(topGet);LogStr(" TOP_GET_HI=");LogHex(topGetHi);
        LogStr(" GP_FETCH=");LogHex(gpFetch);LogStr(" GP_CRC=");LogHex(gpCrc);
        LogStr(" PB_FETCH=");LogHex(pbFetch);LogStr(" PB_FETCH_HI=");LogHex(pbFetchHi);
        LogStr(" PB_GET=");LogHex(pbGet);
        LogStr(" PB_GET_HI=");LogHex(pbGetHi);LogStr(" PB_PUT=");LogHex(pbPut);
        LogStr(" PB_PUT_HI=");LogHex(pbPutHi);LogStr(" PB_HEADER=");LogHex(pbHeader);
        LogStr(" PB_COUNT=");LogHex(pbCount);LogStr(" PB_CRC=");LogHex(pbCrc);LogStr("\n");
    }
}

/* One synchronous post-init RPC. Unexpected events remain unconsumed. */
/* OpenRM permits 16 ring elements per RPC message. Publish the complete
   record atomically, including when its elements wrap around the ring. */
#define NVX_RPC_FRAME_PAYLOAD (NVX_RPC_MAX_ELEMENTS * NVX_RPC_SLOT_SIZE - NVX_RPC_HEADER_SIZE)
static BOOLEAN NvxGspSendRpcElement(PNVX_DEVICE_EXTENSION dev,
                                    const UCHAR *element,ULONG count)
{
    volatile NVX_MSGQ_HEADER *cmd=dev->CmdQueueVirtual,*stat=dev->StatQueueVirtual;
    if(!count||count>NVX_RPC_MAX_ELEMENTS) return FALSE;
    for(ULONG wait=0;wait<20000;wait++) {
        ULONG read=stat->ReadPtr,write=cmd->WritePtr;
        /* MSGQ_FLAGS_SWAP_RX places GSP's command consumer in stat. */
        if(write>=63||read>=63) return FALSE;
        if((read+63-write-1)%63>=count) {
            for(ULONG i=0;i<count;i++)
                VideoPortMoveMemory((PUCHAR)dev->CmdQueueVirtual+4096+((write+i)%63)*4096,
                                    (PVOID)(element+i*4096),4096);
            __sync_synchronize();cmd->WritePtr=(write+count)%63;__sync_synchronize();
            nvx_msgq_notify_remote(FCN_FLAG_NOTIFY_MSG_WRITE,dev);
            return TRUE;
        }
        VideoPortStallExecution(100);
    }
    LogStr("NVX [RM]: command queue stayed full during RPC.\n");
    return FALSE;
}

/* Match OpenRM _issueRpcLarge: fill each 64 KiB message before using
   CONTINUATION_RECORD. Sequence numbers count messages, not ring pages. */
static BOOLEAN NvxGspSendRpcLargeLocked(PNVX_DEVICE_EXTENSION dev,
                                        ULONG expected,const void *payload,
                                        ULONG bytes)
{
    const UCHAR *source=(const UCHAR *)payload;
    ULONG offset=0,fragments=0;
    do {
        ULONG chunk=bytes-offset;
        uint32_t elements=0;
        if(chunk>NVX_RPC_FRAME_PAYLOAD) chunk=NVX_RPC_FRAME_PAYLOAD;
        if(!NvxEncodeRpcRecord(dev->RpcTxRecord,sizeof(dev->RpcTxRecord),
              offset?NVX_RPC_FUNCTION_CONTINUATION_RECORD:expected,
              dev->RpcTxSequence,source?source+offset:NULL,chunk,&elements)||
           !NvxGspSendRpcElement(dev,dev->RpcTxRecord,elements)) {
            if(offset) dev->GspRpcFaulted=TRUE;
            return FALSE;
        }
        dev->RpcTxSequence++;
        offset+=chunk;
        if(offset<bytes) fragments++;
    } while(offset<bytes);
    if(fragments) {
        LogStr("NVX [RM]: streamed large RPC function=");LogHex(expected);
        LogStr(" continuation_records=");LogHex(fragments);LogStr(" bytes=");
        LogHex(bytes);LogStr("\n");
    }
    return TRUE;
}

/* OpenRM drains unsolicited RPC events while waiting for a synchronous
   response. Keep the event policy shared by normal RPC waits and the large
   bidirectional continuation receive path. */
static BOOLEAN NvxGspHandleRpcEvent(PNVX_DEVICE_EXTENSION dev,ULONG function,
                                    ULONG result,const ULONG *words)
{
    if(result) return FALSE;
    if(function==0x1006) {
        char message[257];
        if(words[14]<300) return FALSE;
        VideoPortMoveMemory(message,(PVOID)(words+23),256);message[256]=0;
        LogStr("NVX [RM ERROR]: type=");LogHex(words[20]);
        LogStr(" runlist=");LogHex(words[21]);LogStr(" channel=");LogHex(words[22]);
        LogStr(" message=");LogStr(message);LogStr("\n");
        if(words[20]==0x38) dev->NativeDisplayFaulted=TRUE;
    } else if(function==0x101b) {
        if(words[14]<36) return FALSE;
        /* OpenRM treats this as GSP_SEND_USER_SHARED_DATA: copy the
           gspAssertCount value into shared data. It is diagnostic state,
           not itself a channel/engine fault; RC and MMU events carry those. */
        if(words[20]>dev->GspAssertCount) {
            LogStr("NVX [RM]: GSP shared-data assert count advanced from=");
            LogHex(dev->GspAssertCount);LogStr(" to=");LogHex(words[20]);
            LogStr("; keeping queues active pending explicit RC/MMU fault.\n");
        }
        dev->GspAssertCount=words[20];
        LogStr("NVX [RM]: firmware assertion count=");LogHex(words[20]);LogStr("\n");
    } else if(function==0x1004) {
        if(words[14]<52) return FALSE;
        LogStr("NVX [RM]: channel RC fault engine=");LogHex(words[20]);
        LogStr(" chid=");LogHex(words[21]);LogStr(" type=");LogHex(words[22]);
        LogStr(" scope=");LogHex(words[23]);LogStr("\n");
        if(words[22]==ROBUST_CHANNEL_PBDMA_ERROR) NvxGspLogPbdmaFault(dev);
        if(words[22]==ROBUST_CHANNEL_FIFO_ERROR_MMU_ERR_FLT) {
            LogStr("NVX [GR-FAULT]: FIFO MMU RC received; shadow queue snapshot follows.\n");
#if NVX_ENABLE_GR_CHANNEL_PROBE
            NvxGspDumpFaultShadow(dev);
#endif
        }
        if(words[21]==1) dev->GspChannelFaulted=TRUE;
        if(words[21]==2) dev->GspGraphicsChannelFaulted=TRUE;
        for(ULONG i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
            NVX_GR_CLIENT_CHANNEL *c=&dev->Nvx3dClientSessions[i].Graphics;
            if(c->ClientToken&&c->HardwareIdAllocated&&c->HardwareChannelId==words[21]) {
                c->Faulted=TRUE;c->Ready=FALSE;
            }
        }
    } else if(function==0x1005) {
        if(words[14]<32) return FALSE;
#if NVX_ENABLE_GR_CHANNEL_PROBE
        NvxGspDumpFaultShadow(dev);
#endif
        dev->GspMmuFaultQueued=TRUE;
        dev->GspChannelFaulted=TRUE;
        dev->GspGraphicsChannelFaulted=TRUE;
        dev->GspGrContextAliasVerified=FALSE;
        LogStr("NVX [RM]: MMU fault queued; UVM fault handling unavailable, accelerated queues disabled.\n");
    } else if(function==0x100f) {
        LogStr("NVX [RM]: consumed asynchronous performance notification.\n");
    } else if(function==0x100c) {
        if(words[14]<40||words[21]>words[14]-40) return FALSE;
        LogStr("NVX [RM]: LibOS notification bytes=");LogHex(words[21]);LogStr("\n");
    } else {
        return FALSE;
    }
    return TRUE;
}

/* OpenRM's _issueRpcLarge bidirectional path receives one ordinary reply,
   then one function-71 record for every remaining request chunk. Reassemble
   those payload bytes in-place before exposing the reply to control callers. */
static BOOLEAN NvxGspGatherReplyLocked(PNVX_DEVICE_EXTENSION dev,
                                       uint32_t requestBytes,uint32_t *elements)
{
    volatile NVX_MSGQ_HEADER *cmd=dev->CmdQueueVirtual,*stat=dev->StatQueueVirtual;
    uint32_t first=*elements,recordCount=(requestBytes+NVX_RPC_FRAME_PAYLOAD-1)/NVX_RPC_FRAME_PAYLOAD;
    uint32_t firstLength=((uint32_t *)dev->RpcRxRecord)[14];
    uint32_t totalBytes=requestBytes;
    size_t received;
    if(firstLength<32||firstLength>first*4096-48) {
        LogStr("NVX [RM]: large reply first length invalid len=");LogHex(firstLength);
        LogStr(" elements=");LogHex(first);LogStr("\n");return FALSE;
    }
    received=firstLength-32;
    if(received>totalBytes) received=totalBytes;
    if(!recordCount) recordCount=1;
    for(ULONG index=1;index<recordCount&&received<totalBytes;index++) {
        BOOLEAN got=FALSE;
        for(ULONG wait=0;wait<20000;wait++) {
            uint32_t read=cmd->ReadPtr,head=stat->WritePtr,fragElements=0;
            uint32_t fragFunction=0,fragResult=0,fragSequence=0,decoded=0;
            int gathered;
            if(read>=63||head>=63) return FALSE;
            __sync_synchronize();
            gathered=NvxGatherRpc((PUCHAR)dev->StatQueueVirtual+4096,63*4096,
                63,read,head,dev->RpcTxRecord,sizeof(dev->RpcTxRecord),&fragElements);
            if(gathered<0) {
                LogStr("NVX [RM]: continuation queue record malformed read=");
                LogHex(read);LogStr(" write=");LogHex(head);
                LogStr(" elem_count=");LogHex(*(volatile ULONG *)((PUCHAR)dev->StatQueueVirtual+4096+read*4096+40));
                LogStr(" length=");LogHex(*(volatile ULONG *)((PUCHAR)dev->StatQueueVirtual+4096+read*4096+56));
                LogStr(" function=");LogHex(*(volatile ULONG *)((PUCHAR)dev->StatQueueVirtual+4096+read*4096+60));LogStr("\n");
                return FALSE;
            }
            if(!gathered) {VideoPortStallExecution(100);continue;}
            if(!NvxDecodeRpcRecord(dev->RpcTxRecord,fragElements*4096,&fragFunction,
                                   &fragResult,&fragSequence,&decoded)||decoded!=fragElements) {
                LogStr("NVX [RM]: continuation RPC header invalid len=");
                LogHex(*(ULONG *)(dev->RpcTxRecord+56));LogStr(" count=");
                LogHex(*(ULONG *)(dev->RpcTxRecord+40));LogStr(" function=");
                LogHex(*(ULONG *)(dev->RpcTxRecord+60));LogStr("\n");return FALSE;
            }
            if(fragSequence!=dev->RpcRxSequence) {
                LogStr("NVX [RM]: continuation sequence mismatch expected=");
                LogHex(dev->RpcRxSequence);LogStr(" actual=");
                LogHex(fragSequence);LogStr("\n");return FALSE;
            }
            if(fragFunction!=NVX_RPC_FUNCTION_CONTINUATION_RECORD) {
                if(NvxGspHandleRpcEvent(dev,fragFunction,fragResult,
                                      (const ULONG *)dev->RpcTxRecord)) {
                    __sync_synchronize();cmd->ReadPtr=(read+fragElements)%63;
                    __sync_synchronize();dev->RpcRxSequence++;
                    LogStr("NVX [RM]: drained async event while receiving large reply.\n");
                    continue;
                }
                LogStr("NVX [RM]: expected continuation function, received=");
                LogHex(fragFunction);LogStr(" seq=");LogHex(fragSequence);LogStr("\n");return FALSE;
            }
            if(!NvxRpcAppendContinuation(dev->RpcRxRecord,
                    sizeof(dev->RpcRxRecord),&received,dev->RpcTxRecord,
                    fragElements*4096,totalBytes)) {
                LogStr("NVX [RM]: continuation payload rejected len=");
                LogHex(*(ULONG *)(dev->RpcTxRecord+56));LogStr(" received=");
                LogHex(received);LogStr(" total=");LogHex(totalBytes);LogStr("\n");
                return FALSE;
            }
            __sync_synchronize();cmd->ReadPtr=(read+fragElements)%63;
            __sync_synchronize();dev->RpcRxSequence++;got=TRUE;break;
        }
        if(!got) {
            LogStr("NVX [RM]: continuation reply timed out index=");
            LogHex(index);LogStr(" received=");LogHex(received);
            LogStr(" expected=");LogHex(totalBytes);LogStr(" read=");
            LogHex(cmd->ReadPtr);LogStr(" write=");LogHex(stat->WritePtr);LogStr("\n");
            return FALSE;
        }
    }
    if(received!=totalBytes) {
        LogStr("NVX [RM]: large reply size mismatch received=");LogHex(received);
        LogStr(" expected=");LogHex(totalBytes);LogStr("\n");return FALSE;
    }
    /* Recreate the contiguous record as the OpenRM shim's callers expect. */
    if(!NvxRpcFinalizeLargeReply(dev->RpcRxRecord,sizeof(dev->RpcRxRecord),
                                  totalBytes,recordCount)) {
        LogStr("NVX [RM]: large reply finalization failed bytes=");
        LogHex(totalBytes);LogStr(" request_records=");LogHex(recordCount);LogStr("\n");
        return FALSE;
    }
#if NVX_TRACE_HOTPATH
    LogStr("NVX [RM]: reassembled large bidirectional reply bytes=");
    LogHex(totalBytes);LogStr(" queue_records=");LogHex(recordCount);LogStr("\n");
#endif
    return TRUE;
}

static BOOLEAN NvxGspCallLocked(PNVX_DEVICE_EXTENSION dev,ULONG expected,
                               const void *payload,ULONG bytes)
{
    volatile NVX_MSGQ_HEADER *cmd=dev->CmdQueueVirtual,*stat=dev->StatQueueVirtual;
    if(!dev->GspInitialized||dev->GspRpcFaulted||cmd->WritePtr>=63||
       cmd->ReadPtr>=63||stat->ReadPtr>=63) return FALSE;
    if(!NvxGspSendRpcLargeLocked(dev,expected,payload,bytes)) return FALSE;
#if NVX_TRACE_HOTPATH
    LogStr("NVX [RM]: RPC submitted function=");LogHex(expected);LogStr("\n");
#endif
    BOOLEAN initialReplyConsumed=FALSE;
    for(ULONG wait=0;wait<20000;wait++) {
        ULONG read=cmd->ReadPtr,head=stat->WritePtr;
        uint32_t elements=0,decoded=0,function=0,result=0,sequence=0;
        int gathered;
        if(head>=63||read>=63) return FALSE;
        __sync_synchronize();
        gathered=NvxGatherRpc((PUCHAR)dev->StatQueueVirtual+4096,63*4096,
            63,read,head,dev->RpcRxRecord,sizeof(dev->RpcRxRecord),&elements);
        if(gathered<0) {dev->GspRpcFaulted=TRUE;return FALSE;}
        if(!gathered) {VideoPortStallExecution(100);continue;}
        if(!NvxDecodeRpcRecord(dev->RpcRxRecord,elements*4096,&function,&result,&sequence,&decoded)||
            decoded!=elements||sequence!=dev->RpcRxSequence) {
            dev->GspRpcFaulted=TRUE;
            LogStr("NVX [RM]: RPC stream validation failed; queue quarantined.\n");
            return FALSE;
        }
        if(result || NVX_TRACE_HOTPATH) {
            LogStr("NVX [RM]: reply function=");LogHex(function);
            LogStr(" result=");LogHex(result);LogStr("\n");
        }
        if(!result && NvxGspHandleRpcEvent(dev,function,result,
                                          (const ULONG *)dev->RpcRxRecord)) {
            __sync_synchronize();cmd->ReadPtr=(read+elements)%63;__sync_synchronize();
            dev->RpcRxSequence++;
            continue;
        }
        if(function!=expected) {
            dev->GspRpcFaulted=TRUE;
            LogStr("NVX [RM]: unexpected RPC reply; queue quarantined. expected=");
            LogHex(expected);LogStr(" actual=");LogHex(function);LogStr("\n");
            return FALSE;
        }
        if(expected==76&&bytes>=24) {
            const ULONG *words=(const ULONG *)dev->RpcRxRecord;
            ULONG outputBytes=((const ULONG *)payload)[4];
            ULONG expectedReplyBytes=24+outputBytes;
            ULONG replyPayloadBytes=words[14]>=32?words[14]-32:0;
            ULONG requestRecords=(bytes+NVX_RPC_FRAME_PAYLOAD-1)/NVX_RPC_FRAME_PAYLOAD;
            if(requestRecords>1&&replyPayloadBytes<expectedReplyBytes) {
                LogStr("NVX [RM]: receiving large bidirectional reply bytes=");
                LogHex(expectedReplyBytes);LogStr(" continuation_records=");
                LogHex(requestRecords-1);LogStr("\n");
                __sync_synchronize();cmd->ReadPtr=(read+elements)%63;
                __sync_synchronize();dev->RpcRxSequence++;
                initialReplyConsumed=TRUE;
                if(!NvxGspGatherReplyLocked(dev,expectedReplyBytes,&elements)) {
                    dev->GspRpcFaulted=TRUE;
                    LogStr("NVX [RM]: large bidirectional reply invalid/incomplete; queue quarantined.\n");
                    return FALSE;
                }
            }
        }
        if(!initialReplyConsumed) {
            __sync_synchronize();cmd->ReadPtr=(cmd->ReadPtr+elements)%63;__sync_synchronize();
        }
        if(!initialReplyConsumed) dev->RpcRxSequence++;
        return result==0;
    }
    /* The request may still complete after our bounded wait. Do not send
       another command into a queue with an unconsumed/ambiguous response. */
    dev->GspRpcFaulted=TRUE;
    LogStr("NVX [RM]: RPC timed out; queue quarantined and staging retained.\n");
    return FALSE;
}

/* The GSP command/status queues are device-global. BO allocation, display
 * modesets, and GR channel lifetime can reach them concurrently; serialize
 * each request/reply pair so callers cannot consume each other's responses. */
static BOOLEAN NvxGspCall(PNVX_DEVICE_EXTENSION dev,ULONG expected,
                         const void *payload,ULONG bytes)
{
    ULONG wait;
    BOOLEAN result;
    if(!dev) return FALSE;
    for(wait=0;wait<500000U;wait++) {
        if(!__sync_lock_test_and_set(&dev->GspRpcBusy,1)) break;
        VideoPortStallExecution(10U);
    }
    if(wait==500000U) {
        LogStr("NVX [RM]: RPC queue lock timeout before submission.\n");
        return FALSE;
    }
    result=NvxGspCallLocked(dev,expected,payload,bytes);
    __sync_lock_release(&dev->GspRpcBusy);
    return result;
}

/* RM 535 GSP_RM_ALLOC: fixed 32-byte header followed by class parameters. */
static BOOLEAN NvxGspAlloc(PNVX_DEVICE_EXTENSION dev,ULONG parent,ULONG object,
                          ULONG hclass,const void *params,ULONG bytes)
{
    ULONG payload[128]={0};
    const ULONG *words=(const ULONG *)dev->RpcRxRecord;
    if(bytes>400||(bytes&&!params)) return FALSE;
    if(dev && dev->OpenRmLifecycleState)
        return nvx_openrm_core_alloc(dev,parent,object,hclass,
                                     (PVOID)params,bytes);
    payload[0]=0xc1d00001;payload[1]=parent;payload[2]=object;payload[3]=hclass;payload[5]=bytes;
    if(bytes) VideoPortMoveMemory(payload+8,(PVOID)params,bytes);
    if(!NvxGspCall(dev,103,payload,32+bytes)) {
        LogStr("NVX [RM]: GSP_RM_ALLOC RPC failed class=");LogHex(hclass);
        LogStr(" handle=");LogHex(object);LogStr("\n");return FALSE;
    }
    if(words[14]<64||words[20]!=payload[0]||words[21]!=parent||
       words[22]!=object||words[23]!=hclass) {
        LogStr("NVX [RM]: GSP_RM_ALLOC reply mismatch class=");LogHex(hclass);
        LogStr(" length=");LogHex(words[14]);LogStr(" client=");LogHex(words[20]);
        LogStr(" parent=");LogHex(words[21]);LogStr(" handle=");LogHex(words[22]);
        LogStr(" reply class=");LogHex(words[23]);LogStr("\n");return FALSE;
    }
    if(words[24] || NVX_TRACE_HOTPATH) {
        LogStr("NVX [RM]: allocation class=");LogHex(hclass);
        LogStr(" status=");LogHex(words[24]);LogStr("\n");
    }
    return words[24]==0;
}

static BOOLEAN NvxGspControl(PNVX_DEVICE_EXTENSION dev,ULONG object,ULONG cmd,
                            const void *params,ULONG bytes)
{
    ULONG *payload;
    const ULONG *words=(const ULONG *)dev->RpcRxRecord;
    ULONG wait;
    BOOLEAN result;
    if(bytes>sizeof(dev->RpcControlPayload)-24) return FALSE;
    if(bytes&&!params) return FALSE;
    if(dev && dev->OpenRmLifecycleState)
        return nvx_openrm_core_control(dev,object,cmd,(PVOID)params,bytes);

    /* The VxD executes on a small system stack. A 2 KB local RPC packet was
     * inlined into callers, making GR startup exceed that stack when
     * NvxGspCreateObjects called NvxGspCreateGraphicsProbe. Serialize before
     * constructing the shared packet so concurrent RM callers cannot
     * overwrite one another's request before submission. */
    for(wait=0;wait<500000U;wait++) {
        if(!__sync_lock_test_and_set(&dev->GspRpcBusy,1)) break;
        VideoPortStallExecution(10U);
    }
    if(wait==500000U) {
        LogStr("NVX [RM]: RPC queue lock timeout before control packet construction.\n");
        return FALSE;
    }
    payload=(ULONG *)dev->RpcControlPayload;
    VideoPortZeroMemory(payload,24+bytes);
    payload[0]=dev->GspClientHandle;
    payload[1]=object;
    payload[2]=cmd;
    payload[3]=0; /* status */
    payload[4]=bytes;
    payload[5]=0; /* flags */
    if(bytes&&params) VideoPortMoveMemory(payload+6,(PVOID)params,bytes);
    result=NvxGspCallLocked(dev,76,payload,24+bytes);
    __sync_lock_release(&dev->GspRpcBusy);
    if(!result) return FALSE;
    if(words[14]<56+bytes||words[20]!=payload[0]||words[21]!=object||
       words[22]!=cmd||words[23]!=0||words[24]!=bytes) {
        LogStr("NVX [RM]: control rejected cmd=");LogHex(cmd);
        LogStr(" reply length=");LogHex(words[14]);
        if(words[14]>=56) {
            LogStr(" status=");LogHex(words[23]);LogStr(" returned bytes=");LogHex(words[24]);
        }
        LogStr(" expected bytes=");LogHex(bytes);LogStr("\n");return FALSE;
    }
    return TRUE;
}

/* Resolve the GR runlist through RM's advertised engine list and runlist map.
 * OpenRM consumers discover engines before binding a channel; doing the same
 * here also makes a missing GR engine distinguishable from a bad runlist map.
 */
static __attribute__((unused)) BOOLEAN NvxGspQueryGraphicsRunlist(PNVX_DEVICE_EXTENSION dev,
                                          ULONG *runlistBase)
{
    /* Use the RPC transmit staging area for these small parameter blocks.
     * The VxD path has a much smaller stack than the XP kernel build. */
    NV2080_CTRL_GPU_GET_ENGINES_V2_PARAMS *engines;
    ULONG *query;
    const NV2080_CTRL_GPU_GET_ENGINES_V2_PARAMS *engineReply;
    const ULONG *runlistReply;
    ULONG i,count,assertBefore;
    BOOLEAN graphicsFound=FALSE;

    if(!dev||!runlistBase||!dev->GspSubdeviceHandle) return FALSE;
    *runlistBase=0;
    engines=(NV2080_CTRL_GPU_GET_ENGINES_V2_PARAMS *)dev->RpcTxRecord;
    query=(ULONG *)dev->RpcTxRecord;
    VideoPortZeroMemory(engines,sizeof(*engines));
    assertBefore=dev->GspAssertCount;
    if(!NvxGspControl(dev,dev->GspSubdeviceHandle,
                      NV2080_CTRL_CMD_GPU_GET_ENGINES_V2,
                      engines,sizeof(*engines))) {
        LogStr("NVX [GR-RUNLIST]: OpenRM engine discovery failed.\n");
        return FALSE;
    }
    engineReply=(const NV2080_CTRL_GPU_GET_ENGINES_V2_PARAMS *)
                (dev->RpcRxRecord+104);
    count=engineReply->engineCount;
    if(count>NV2080_GPU_MAX_ENGINES_LIST_SIZE) {
        LogStr("NVX [GR-RUNLIST]: RM returned invalid engine count=");
        LogHex(count);LogStr("\n");
        return FALSE;
    }
    for(i=0;i<count;i++) {
        if(engineReply->engineList[i]==NV2080_ENGINE_TYPE_GRAPHICS) {
            graphicsFound=TRUE;
            break;
        }
    }
    LogStr("NVX [GR-RUNLIST]: RM engine count=");LogHex(count);
    LogStr(" graphics=" );LogHex(graphicsFound);
    if(graphicsFound) { LogStr(" index=");LogHex(i); }
    LogStr(" assert-count=" );LogHex(dev->GspAssertCount);
    LogStr("\n");
    if(!graphicsFound) return FALSE;

    VideoPortZeroMemory(query,2*NV2080_GPU_MAX_ENGINES_LIST_SIZE*sizeof(ULONG));
    query[0]=NV2080_ENGINE_TYPE_GRAPHICS;
    assertBefore=dev->GspAssertCount;
    if(!NvxGspControl(dev,dev->GspSubdeviceHandle,
                      NV2080_CTRL_CMD_GPU_GET_ENGINE_RUNLIST_PRI_BASE,
                      query,2*NV2080_GPU_MAX_ENGINES_LIST_SIZE*sizeof(ULONG))) {
        const ULONG *words=(const ULONG *)dev->RpcRxRecord;
        if(words[14]>=56+2*NV2080_GPU_MAX_ENGINES_LIST_SIZE*sizeof(ULONG)) {
            runlistReply=words+26+NV2080_GPU_MAX_ENGINES_LIST_SIZE;
            LogStr("NVX [GR-RUNLIST]: graphics engine=0x1 mapped base=");
            LogHex(runlistReply[0]);LogStr(" null-base=");
            LogHex(NV2080_CTRL_GPU_GET_ENGINE_RUNLIST_PRI_BASE_NULL);
            LogStr(" error-base=");
            LogHex(NV2080_CTRL_GPU_GET_ENGINE_RUNLIST_PRI_BASE_ERROR);
            LogStr(" assert-before=");LogHex(assertBefore);
            LogStr(" assert-after=");LogHex(dev->GspAssertCount);
            LogStr("\n");
        }
        return FALSE;
    }
    runlistReply=(const ULONG *)dev->RpcRxRecord+26+
                 NV2080_GPU_MAX_ENGINES_LIST_SIZE;
    *runlistBase=runlistReply[0];
    if(!*runlistBase||
       *runlistBase==NV2080_CTRL_GPU_GET_ENGINE_RUNLIST_PRI_BASE_NULL||
       *runlistBase==NV2080_CTRL_GPU_GET_ENGINE_RUNLIST_PRI_BASE_ERROR) {
        LogStr("NVX [GR-RUNLIST]: RM returned invalid base=");
        LogHex(*runlistBase);LogStr("\n");
        return FALSE;
    }
    LogStr("NVX [GR-RUNLIST]: OpenRM graphics runlist base=");
    LogHex(*runlistBase);LogStr(" assert-before=");LogHex(assertBefore);
    LogStr(" assert-after=");LogHex(dev->GspAssertCount);LogStr("\n");
    return TRUE;
}

/* Register framebuffer pages with the GSP RM page-list RPC, which is the
   supported OpenRM path for this client. GSP RM rejects NV01_MEMORY_LOCAL_USER
   allocations from this miniport client; GPU VAs come from our existing
   aperture and XP installs the matching GPU PTEs after page registration. */
BOOLEAN NvxGspAllocateVramBo(PVOID HwDeviceExtension,ULONG memoryHandle,
                             ULONG64 physicalOffset,ULONG bytes,
                             ULONG alignment,ULONG64 *gpuVa)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    ULONG pageCount,i,payloadWords;
    ULONG *payload;
    ULONG64 mappedVa;
    if(!dev||!memoryHandle||!bytes||!gpuVa||!dev->GspInitialized||
       !dev->GspDeviceHandle||!dev->GspVramGpuVa||!alignment||
       (alignment&(alignment-1))||(physicalOffset&0xfffULL)||
       (bytes&0xfffU)||physicalOffset>dev->GspVramMapBytes||
       bytes>dev->GspVramMapBytes-physicalOffset||
       physicalOffset>dev->GspFbFreeLimit||
       bytes-1>dev->GspFbFreeLimit-physicalOffset||
       physicalOffset>~0ULL-dev->GspVramGpuVa) return FALSE;
    pageCount=bytes>>12;
    /* Keep enough RPC queue space for framing and sequence diagnostics. */
    if(!pageCount||pageCount>30000) return FALSE;
    mappedVa=dev->GspVramGpuVa+physicalOffset;
    if(mappedVa&(alignment-1)) return FALSE;
    payload=(ULONG *)dev->RpcControlPayload;
    VideoPortZeroMemory(payload,(14+pageCount*2)*sizeof(ULONG));
    payload[0]=dev->GspClientHandle;
    payload[1]=dev->GspDeviceHandle;
    payload[2]=memoryHandle;
    payload[3]=0x82; /* NV01_MEMORY_LIST_FBMEM */
    payload[4]=0x40000010U; /* NO_MAP | page-list supplied */
    payload[8]=bytes;
    payload[10]=pageCount;
    payload[12]=pageCount<<16; /* IDR_NONE and page count */
    for(i=0;i<pageCount;i++) {
        ULONG64 pfn=(physicalOffset>>12)+i;
        payload[14+i*2]=(ULONG)pfn;
        payload[15+i*2]=(ULONG)(pfn>>32);
    }
    payloadWords=14+pageCount*2;
    if(!NvxGspCall(dev,4,payload,payloadWords*sizeof(ULONG))) {
        LogStr("NVX [RM-BO]: OpenRM FB page-list registration failed handle=");
        LogHex(memoryHandle);LogStr(" offset=");LogHex(physicalOffset);
        LogStr(" pages=");LogHex(pageCount);LogStr("\n");return FALSE;
    }
    if(dev->OpenRmLifecycleState) {
        ULONG64 rmMappedVa=0;
        if(!nvx_openrm_map_vram_bo(dev,memoryHandle,bytes,&rmMappedVa)) {
            ULONG freePayload[4];
            freePayload[0]=dev->GspClientHandle;
            freePayload[1]=dev->GspDeviceHandle;
            freePayload[2]=memoryHandle;
            freePayload[3]=0;
            (void)NvxGspCall(dev,10,freePayload,sizeof(freePayload));
            return FALSE;
        }
        mappedVa=rmMappedVa;
    }
    *gpuVa=mappedVa;
#if NVX_TRACE_HOTPATH
    LogStr("NVX [RM-BO]: OpenRM registered FB pages handle=");LogHex(memoryHandle);
    LogStr(" va=");LogHex(mappedVa);LogStr(" physical-offset=");
    LogHex(physicalOffset);LogStr(" bytes=");LogHex(bytes);
    LogStr(" alignment=");LogHex(alignment);LogStr("\n");
#endif
    return TRUE;
}

BOOLEAN NvxGspFreeVramBo(PVOID HwDeviceExtension,ULONG memoryHandle,
                         ULONG64 dmaOffset)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    ULONG payload[4];
    if(!dev||!memoryHandle||
       (!dev->OpenRmLifecycleState&&dmaOffset<dev->GspVramGpuVa)||
       !dmaOffset) return FALSE;
    if(dev->OpenRmLifecycleState) {
        nvx_openrm_unmap_vram_bo(dev,memoryHandle,dmaOffset);
    }
    payload[0]=dev->GspClientHandle;payload[1]=dev->GspDeviceHandle;
    payload[2]=memoryHandle;payload[3]=0; /* NVOS00 status output */
    if(!NvxGspCall(dev,10,payload,sizeof(payload))) return FALSE;
    /* RPC FREE also reports success in the common header without echo data. */
#if NVX_TRACE_HOTPATH
    LogStr("NVX [RM-BO]: OpenRM deregistered FB pages handle=");
    LogHex(memoryHandle);LogStr(" va=");LogHex(dmaOffset);LogStr("\n");
#endif
    return TRUE;
}

static BOOLEAN __attribute__((unused)) NvxGspGetClassEngineId(PNVX_DEVICE_EXTENSION dev,
    ULONG channel,ULONG object,ULONG *classEngineId)
{
    NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS params={0};
    const NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS *reply;
    if(!dev||!channel||!object||!classEngineId) return FALSE;
    params.hObject=object;
    if(!NvxGspControl(dev,channel,NV906F_CTRL_GET_CLASS_ENGINEID,
                      &params,sizeof(params))) return FALSE;
    reply=(const NV906F_CTRL_GET_CLASS_ENGINEID_PARAMS *)(dev->RpcRxRecord+104);
    if(!reply->classEngineID) return FALSE;
    *classEngineId=reply->classEngineID;
    LogStr("NVX [GR-ROUTE]: object=");LogHex(object);
    LogStr(" class=");LogHex(reply->classID);
    LogStr(" engine=");LogHex(reply->engineID);
    LogStr(" binding=");LogHex(reply->classEngineID);LogStr("\n");
    return TRUE;
}

/* Apply Nouveau's requested memory kind to the existing 64KB VRAM leaf PTEs.
   Kind zero restores the ordinary linear mapping. */
static BOOLEAN NvxGspInvalidateVaSpace(PNVX_DEVICE_EXTENSION dev);


BOOLEAN NvxGspSetVramRangeKind(PVOID HwDeviceExtension,ULONG64 gpuVa,
                                ULONG bytes,ULONG kind,BOOLEAN map)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PULONG64 tables;
    ULONG done;
    ULONG64 offset;
    BOOLEAN changed=FALSE;
    if(!dev||!dev->GspVramPteVirtual||!dev->GspVaSpaceHandle||!bytes||
       gpuVa<dev->GspVramGpuVa||(gpuVa&0xffffULL)||(bytes&0xffffU)||
       (map&&kind>0xffU)||(!map&&kind!=0U))
        return FALSE;
    offset=gpuVa-dev->GspVramGpuVa;
    if(offset>dev->GspVramMapBytes||bytes>dev->GspVramMapBytes-offset)
        return FALSE;
    tables=(PULONG64)dev->GspVramPteVirtual;
    for(done=0;done<bytes;done+=0x10000U) {
        ULONG64 pageOffset=offset+done;
        ULONG slice=(ULONG)(pageOffset/GSP_VRAM_SLICE_BYTES);
        ULONG page=(ULONG)((pageOffset%GSP_VRAM_SLICE_BYTES)/0x10000ULL);
        PULONG64 lpt;
        ULONG64 val;
        if(slice>=GSP_VRAM_SLICE_COUNT||page>=32U)
            return FALSE;
        lpt=(PULONG64)((PUCHAR)tables+GSP_VRAM_LPT_OFFSET+slice*0x100);
        val=(pageOffset>>4)|1ULL|
            (map?((1ULL<<7)|((ULONG64)kind<<56)):0ULL);
        if(lpt[page]!=val) {
            lpt[page]=val;
            changed=TRUE;
        }
    }
    if(!changed)
        return TRUE;
    __sync_synchronize();
    if(!NvxGspInvalidateVaSpace(dev)) {
        if(map) {
            for(done=0;done<bytes;done+=0x10000U) {
                ULONG64 pageOffset=offset+done;
                ULONG slice=(ULONG)(pageOffset/GSP_VRAM_SLICE_BYTES);
                ULONG page=(ULONG)((pageOffset%GSP_VRAM_SLICE_BYTES)/0x10000ULL);
                PULONG64 lpt=(PULONG64)((PUCHAR)tables+GSP_VRAM_LPT_OFFSET+
                                        slice*0x100);
                lpt[page]=(pageOffset>>4)|1ULL;
            }
            __sync_synchronize();
            if(!NvxGspInvalidateVaSpace(dev))
                LogStr("NVX [MMU]: failed to invalidate rollback of VRAM kind range.\n");
        }
        return FALSE;
    }
#if NVX_TRACE_HOTPATH
    LogStr("NVX [MMU]: VRAM range ");LogHex(gpuVa);
    LogStr(map?" mapped kind ":" restored kind ");LogHex(map?kind:0U);
    LogStr(" bytes=");LogHex(bytes);LogStr("\n");
#endif
    return TRUE;
}

static BOOLEAN NvxGspInvalidateVaSpace(PNVX_DEVICE_EXTENSION dev)
{
    NV_STATUS status;
    if(!dev||!dev->GspVaSpaceHandle) return FALSE;
    status=nvx_openrm_invalidate_external(dev->Bar0MmioVirtual,dev->Bar0Length,
        (ULONG64)dev->GspDmaPhysical.QuadPart+GSP_PAGE_TABLES_OFFSET);
    if(status!=NV_OK) {
        LogStr("NVX [MMU]: external PDB invalidate failed status=");
        LogHex(status);LogStr("\n");
    }
    return status==NV_OK;
}

static volatile ULONG g_NvxGartPteBusy;

static BOOLEAN NvxGspLockGartPtes(VOID)
{
    ULONG wait;
    for(wait=0;wait<100000U;wait++) {
        if(!__sync_lock_test_and_set(&g_NvxGartPteBusy,1U)) return TRUE;
        VideoPortStallExecution(1U);
    }
    return FALSE;
}

static VOID NvxGspUnlockGartPtes(VOID)
{
    __sync_lock_release(&g_NvxGartPteBusy);
}

BOOLEAN NvxGspMapGartRange(PVOID HwDeviceExtension,ULONG firstPage,
                           ULONG pageCount,ULONG64 physical,ULONG bytes)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PULONG64 entries;
    ULONG capacity=NVX_GART_SLICE_COUNT*NVX_GART_PTES_PER_SLICE;
    ULONG clearBytes;
    if(!dev||!dev->GspGartReady||!dev->GspGartPteVirtual||
       !NvxGartPageRangeValid(firstPage,pageCount)||
       !bytes||(bytes&0xfffU)||(physical&0xfffULL)||
       physical>0x100000000ULL-bytes||
       (ULONG64)bytes>(ULONG64)pageCount*NVX_GART_PAGE_BYTES)
        return FALSE;
    if(!NvxGspLockGartPtes()) {
        LogStr("NVX [GART]: page-table lock timeout mapping page=");
        LogHex(firstPage);LogStr(" count=");LogHex(pageCount);
        LogStr(" bytes=");LogHex(bytes);LogStr("\n");
        return FALSE;
    }
    entries=(PULONG64)dev->GspGartPteVirtual;
    clearBytes=pageCount*sizeof(ULONG64);
    VideoPortZeroMemory(entries+firstPage,clearBytes);
    if(!NvxGartBuildPtes((uint64_t *)entries,capacity,firstPage,pageCount,
                         physical,bytes,0)) {
        LogStr("NVX [GART]: PTE build rejected page=");
        LogHex(firstPage);LogStr(" count=");LogHex(pageCount);
        LogStr(" physical=");LogHex(physical);LogStr(" bytes=");
        LogHex(bytes);LogStr("\n");
        NvxGspUnlockGartPtes();
        return FALSE;
    }
#if NVX_TRACE_ALLOCATIONS
    LogStr("NVX [GART]: mapped page=");LogHex(firstPage);
    LogStr(" count=");LogHex(pageCount);
    LogStr(" gpuVa=");LogHex(NvxGartGpuVaForPage(firstPage));
    LogStr(" physical=");LogHex(physical);
    LogStr(" bytes=");LogHex(bytes);
    LogStr(" pteTable=");LogHex(dev->GspGartPtePhysical.QuadPart);
    LogStr(" pte0=");LogHex(entries[firstPage]);
    LogStr(" pte1=");LogHex(pageCount>1?entries[firstPage+1U]:0);
    LogStr(" pte2=");LogHex(pageCount>2?entries[firstPage+2U]:0);
    LogStr(" pte3=");LogHex(pageCount>3?entries[firstPage+3U]:0);
    LogStr(" pte4=");LogHex(pageCount>4?entries[firstPage+4U]:0);
    LogStr(" pte5=");LogHex(pageCount>5?entries[firstPage+5U]:0);
    LogStr(" pte6=");LogHex(pageCount>6?entries[firstPage+6U]:0);
    LogStr(" pte7=");LogHex(pageCount>7?entries[firstPage+7U]:0);
    LogStr(" pteLast=");LogHex(entries[firstPage+(bytes>>12)-1U]);
    LogStr("\n");
#endif
    __sync_synchronize();
    /* On an unconfirmed invalidate, the caller must retain the physical
     * backing and VA reservation; stale translations may still reference it. */
    {
        BOOLEAN ok=NvxGspInvalidateVaSpace(dev);
        if(!ok) {
            LogStr("NVX [GART]: TLB invalidate failed mapping page=");
            LogHex(firstPage);LogStr(" count=");LogHex(pageCount);
            LogStr("\n");
        }
        NvxGspUnlockGartPtes();
        return ok;
    }
}

BOOLEAN NvxGspMapGartPfnArray(PVOID HwDeviceExtension,ULONG firstPage,
                             ULONG pageCount,PVOID pfnArray,ULONG bytes)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PULONG64 entries;
    uintptr_t *pfns=(uintptr_t *)pfnArray;
    ULONG pages,i,capacity=NVX_GART_SLICE_COUNT*NVX_GART_PTES_PER_SLICE;
    if(!dev||!dev->GspGartReady||!dev->GspGartPteVirtual||!pfns||!bytes||
       (bytes&0xfffU)||!NvxGartPageRangeValid(firstPage,pageCount)||
       bytes>(ULONG64)pageCount*NVX_GART_PAGE_BYTES)
        return FALSE;
    pages=bytes>>12;
    if(pages>pageCount||firstPage>capacity-pageCount) return FALSE;
    /* Validate the complete PFN list before touching live page tables. A bad
     * PFN must not leave a partially installed mapping behind. */
    for(i=0;i<pages;i++) {
        if((ULONG64)pfns[i]>=UINT64_C(0x100000)) {
            LogStr("NVX [GART]: PFN outside 32-bit DMA range index=");
            LogHex(i);LogStr(" pfn=");LogHex((ULONG64)pfns[i]);LogStr("\n");
            return FALSE;
        }
    }
    if(!NvxGspLockGartPtes()) {
        LogStr("NVX [GART]: page-table lock timeout mapping PFNs page=");
        LogHex(firstPage);LogStr(" count=");LogHex(pageCount);
        LogStr(" bytes=");LogHex(bytes);LogStr("\n");
        return FALSE;
    }
    entries=(PULONG64)dev->GspGartPteVirtual;
    VideoPortZeroMemory(entries+firstPage,pageCount*sizeof(ULONG64));
    for(i=0;i<pages;i++) {
        ULONG64 physical=(ULONG64)pfns[i]<<12;
        ULONG64 pte=NvxGartEncodePte(physical,0);
        if(!pte) {
            LogStr("NVX [GART]: invalid MDL PFN page=");LogHex(firstPage+i);
            LogStr(" pfn=");LogHex((ULONG64)pfns[i]);LogStr("\n");
            NvxGspUnlockGartPtes();
            return FALSE;
        }
        entries[firstPage+i]=pte;
    }
    __sync_synchronize();
    {
        BOOLEAN ok=NvxGspInvalidateVaSpace(dev);
        if(!ok) {
            LogStr("NVX [GART]: TLB invalidate failed mapping PFNs page=");
            LogHex(firstPage);LogStr(" count=");LogHex(pageCount);
            LogStr("\n");
        }
        NvxGspUnlockGartPtes();
        return ok;
    }
}

BOOLEAN NvxGspUnmapGartRange(PVOID HwDeviceExtension,ULONG firstPage,
                             ULONG pageCount)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PULONG64 entries;
    ULONG clearBytes;
    if(!dev||!dev->GspGartReady||!dev->GspGartPteVirtual||
       !NvxGartPageRangeValid(firstPage,pageCount))
        return FALSE;
    if(!NvxGspLockGartPtes()) {
        LogStr("NVX [GART]: page-table lock timeout unmapping page=");
        LogHex(firstPage);LogStr(" count=");LogHex(pageCount);LogStr("\n");
        return FALSE;
    }
    entries=(PULONG64)dev->GspGartPteVirtual;
    clearBytes=pageCount*sizeof(ULONG64);
    VideoPortZeroMemory(entries+firstPage,clearBytes);
    __sync_synchronize();
    {
        BOOLEAN ok=NvxGspInvalidateVaSpace(dev);
        NvxGspUnlockGartPtes();
        return ok;
    }
}

#if NVX_ENABLE_GR_CHANNEL_PROBE
#endif

static BOOLEAN NvxGspGetName(PNVX_DEVICE_EXTENSION dev)
{
    /* GET_NAME_STRING has a 132-byte fixed parameter struct, no pointers. */
    ULONG payload[39]={0};
    const ULONG *words=(const ULONG *)dev->RpcRxRecord;
    char name[65];
    payload[0]=dev->GspClientHandle;payload[1]=dev->GspSubdeviceHandle;
    payload[2]=0x20800110;payload[4]=132;
    if(!NvxGspCall(dev,76,payload,sizeof(payload))) return FALSE;
    if(words[14]<32+sizeof(payload)||words[20]!=payload[0]||words[21]!=payload[1]||
       words[22]!=payload[2]||words[24]!=132||words[23]) return FALSE;
    for(ULONG i=0;i<64;i++) {
        unsigned char c=dev->RpcRxRecord[108+i];
        name[i]=(c>=32&&c<=126)?c:0;
    }
    name[64]=0;
    LogStr("NVX [RM]: GPU name: ");LogStr(name);LogStr("\n");return TRUE;
}


#if NVX_ENABLE_GR_CHANNEL_PROBE
#endif


/* Keep this ~2.2 KB RPC request off callers' Win9x system stacks. */
static __attribute__((noinline)) BOOLEAN NvxGspGetFbLayout(PNVX_DEVICE_EXTENSION dev)
{
    /* Verified against 535 SDK types: GspStaticConfigInfo.fbRegionInfoParams
       is at 840, contains an 8-byte prefix and sixteen 48-byte entries.
       GET_GSP_STATIC_INFO is the same pointer-free RPC used by Nouveau. */
    const ULONG infoOffset=840,entriesOffset=848;
    ULONG request[542]={0}; /* sizeof(GspStaticConfigInfo) = 2168 in SDK 535. */
    const GSP_FW_WPR_META_V1 *wpr=(const void *)((PUCHAR)dev->GspDmaVirtual+GSP_WPR_META_OFFSET);
    ULONG count=0;
    ULONG64 freeBase=0,freeLimit=0;
    dev->GspFbLayoutValid=FALSE;dev->GspFbRegionCount=0;
    dev->GspFbFreeBase=dev->GspFbFreeLimit=0;
    dev->GspBar1PageDirectory=dev->GspBar2PageDirectory=0;
    if(!NvxGspCall(dev,65,request,sizeof(request))||((const ULONG *)dev->RpcRxRecord)[14]<32+sizeof(request)) return FALSE;
    VideoPortMoveMemory(&dev->GspBar1PageDirectory,dev->RpcRxRecord+80+2088,8);
    VideoPortMoveMemory(&dev->GspBar2PageDirectory,dev->RpcRxRecord+80+2096,8);
    LogStr("NVX [FB]: firmware BAR1 page directory=");LogHex(dev->GspBar1PageDirectory);
    LogStr(" BAR2=");LogHex(dev->GspBar2PageDirectory);LogStr("\n");
    VideoPortMoveMemory(&count,dev->RpcRxRecord+80+infoOffset,sizeof(count));
    if(!count||count>16) return FALSE;
    for(ULONG i=0;i<count;i++) {
        NVX_FB_REGION_535 region;
        VideoPortMoveMemory(&region,dev->RpcRxRecord+80+entriesOffset+i*sizeof(region),sizeof(region));
        if(region.base>region.limit||region.limit>=wpr->fbSize) return FALSE;
        LogStr("NVX [FB]: region=");LogHex(i);LogStr(" base=");LogHex(region.base);
        LogStr(" limit=");LogHex(region.limit);LogStr(" reserved=");LogHex(region.reserved);
        LogStr(" protected=");LogHex(region.protectedMemory);LogStr(" iso=");LogHex(region.iso);LogStr("\n");
        if(!freeLimit&&!region.reserved&&!region.protectedMemory&&region.compressed&&region.iso) {
            ULONG64 base=(region.base+0xffffULL)&~0xffffULL,limit=region.limit;
            if(base<wpr->gspFwWprEnd&&limit>=wpr->gspFwWprStart) {
                if(base<wpr->gspFwWprStart) limit=wpr->gspFwWprStart-1;
                else base=(wpr->gspFwWprEnd+0xffffULL)&~0xffffULL;
            }
            if(base<=limit&&limit-base>=0xffff) {freeBase=base;freeLimit=limit;}
        }
    }
    dev->GspFbRegionCount=count;dev->GspFbFreeBase=freeBase;dev->GspFbFreeLimit=freeLimit;
    dev->GspFbLayoutValid=TRUE;
    LogStr("NVX [FB]: available VRAM candidate base=");LogHex(freeBase);
    LogStr(" limit=");LogHex(freeLimit);LogStr("; discovery only, no VRAM writes.\n");
    return TRUE;
}

typedef struct { PNVX_DEVICE_EXTENSION dev; ULONG64 bytes; ULONG reads; } NVX_PRAMIN_CONTEXT;




/*
 * Initialize an isolated RM-managed XP x64 graphics channel alongside the
 * known-good CE path. The normal channel setup validates scheduling and a
 * semaphore completion, but does not submit a user draw or expose arbitrary
 * pushbuffer methods. The optional submission probe adds shader workloads.
 */
#if NVX_ENABLE_GR_CHANNEL_PROBE
#define NVX_FAULT_SHADOW_PAGE 0x1000U
#define NVX_FAULT_QUEUE_CAPACITY_OFFSET 0U
#define NVX_FAULT_QUEUE_MSGSIZE_OFFSET 24U
#define NVX_FAULT_QUEUE_GET_OFFSET 64U
#define NVX_FAULT_QUEUE_PUT_OFFSET 128U


static VOID NvxGspDumpFaultShadow(PNVX_DEVICE_EXTENSION dev)
{
    volatile UCHAR *base;
    volatile ULONG64 *q;
    ULONG64 get,put,capacity,count,idx;
    ULONG i;
    if(!dev||!dev->GspFaultQueueVirtual||!dev->GspFaultShadowVirtual||!dev->GspFaultQueueLength) return;
    base=(volatile UCHAR *)dev->GspFaultShadowVirtual;
    q=(volatile ULONG64 *)dev->GspFaultQueueVirtual;
    get=q[NVX_FAULT_QUEUE_GET_OFFSET/8];put=q[NVX_FAULT_QUEUE_PUT_OFFSET/8];
    capacity=q[NVX_FAULT_QUEUE_CAPACITY_OFFSET/8];__sync_synchronize();
    if(!capacity||capacity>0x100000||get>=capacity||put>=capacity) {
        LogStr("NVX [GR-FAULT]: invalid queue get=");LogHex(get);LogStr(" put=");LogHex(put);LogStr(" capacity=");LogHex(capacity);LogStr("\n");return;
    }
    count=(put+capacity-get)%capacity;
    LogStr("NVX [GR-FAULT]: queue get=");LogHex(get);LogStr(" put=");LogHex(put);LogStr(" pending=");LogHex(count);LogStr("\n");
    for(idx=0;idx<count&&idx<4;idx++) {
        ULONG64 slot=(get+idx)%capacity;
        volatile ULONG *packet=(volatile ULONG *)(base+slot*32);
        LogStr("NVX [GR-FAULT]: packet");LogHex(idx);
        for(i=0;i<8;i++){LogStr(" w");LogHex(i);LogStr("=");LogHex(packet[i]);}
        LogStr("\n");
    }
}



#else
#endif

/* The user ABI deliberately exposes a validated CLEAR_SURFACE operation,
 * not arbitrary methods on this shared privileged channel. The kernel builds
 * the C797 pushbuffer and owns the semaphore address. */
volatile ULONG NvxGrUserSubmitBusy=0;




#if NVX_ENABLE_GR_SUBMISSION_PROBE
static VOID NvxGspAppendUserTriangle(PNVX_DEVICE_EXTENSION dev,PUCHAR scratch,
                                    PULONG push,PULONG count,
                                    BOOLEAN uploadedVertices,
                                    BOOLEAN depthShader,
                                    BOOLEAN viewportTransform,
                                    ULONG vertexCount,
                                    ULONG targetWidth,ULONG targetHeight)
{
    static const ULONG vertices[18]={
        0,0,0,0,0,0x3f800000U,
        0,0x3f800000U,0,0x3f800000U,0,0x3f800000U,
        0x3f800000U,0,0x3f800000U,0,0,0x3f800000U
    };
    static const ULONG depthVertices[24]={
        0,0,0x3f000000U,0x3f800000U, 0x3f000000U,0x3f800000U,0,0x3f800000U,
        0,0x3f800000U,0x3f000000U,0x3f800000U, 0x3f000000U,0x3f800000U,0,0x3f800000U,
        0x3f800000U,0,0x3f000000U,0x3f800000U, 0x3f000000U,0x3f800000U,0,0x3f800000U
    };
    ULONG uniforms[8]={64,16,1,1,0,0,0,0};
    if(targetWidth>64U||targetHeight>16U) {
        uniforms[0]=1;
        uniforms[1]=1;
    }
    /* Keep depth VS code at a distinct GPU VA from the color VS. Scratch
       +0x1000 is otherwise unused and mapped by the same verified 64KB leaf. */
    ULONG64 shaderVa=dev->GspScratchGpuVa+(depthShader?0x1000:0x8000);
    ULONG64 resourceVa=dev->GspScratchGpuVa+0x8000;
    ULONG64 cbVa=resourceVa+0x600;
    /* +0xa000 is the RM-owned channel instance block. Keep submitted vertex
       data below the diagnostic readback area and the fence word. */
    ULONG64 vertexVa=dev->GspScratchGpuVa+0x6000;
    ULONG64 textureVa=resourceVa+0x900;
    ULONG64 bindlessVa=resourceVa+0xa00;
    ULONG64 textureDataVa=dev->GspScratchGpuVa+0x7000;
    PULONG cb=(PULONG)(scratch+0x8600);
    PULONG vertex=(PULONG)(scratch+0x6000);
    PULONG texture=(PULONG)(scratch+0x8900);
    PULONG bindless=(PULONG)(scratch+0x8a00);
    ULONG n=*count,i;

    VideoPortZeroMemory(scratch+(depthShader?0x1000:0x8000),0x1000);
    VideoPortMoveMemory(scratch+(depthShader?0x1000:0x8000),
                        (PVOID)NvxAmpereHeadSurfacePrograms,1408);
    VideoPortMoveMemory(cb,(PVOID)uniforms,sizeof(uniforms));
    if(uploadedVertices)
        VideoPortMoveMemory(vertex,scratch+0xb800,
                            depthShader?vertexCount*32U:vertexCount*24U);
    else if(depthShader)
        VideoPortMoveMemory(vertex,(PVOID)depthVertices,sizeof(depthVertices));
    else
        VideoPortMoveMemory(vertex,(PVOID)vertices,sizeof(vertices));
    if(depthShader) {
        LogStr("NVX [3D-DEPTH]: upload source XY=");
        LogHex(((PULONG)(scratch+0xb800))[0]);
        LogHex(((PULONG)(scratch+0xb800))[1]);
        LogStr(" generic XY=");
        LogHex(((PULONG)(scratch+0xb800))[4]);
        LogHex(((PULONG)(scratch+0xb800))[5]);
        LogStr("\n");
        /* Preserve the required POSITION_W declaration. Add POSITION_Z to
           the baseline XYW mask, yielding the valid XYZW mask 0xf000. */
        ((PULONG)(scratch+0x1000))[13]|=(1U<<14);
        LogStr("NVX [3D-DEPTH]: shader_va=");LogHex(shaderVa);
        LogStr(" SPH_OMAP_POSITION_XYZW=");
        LogHex(((PULONG)(scratch+0x1000))[13]);
        LogStr(" SPH_IMAP_ATTR0=");
        LogHex(((PULONG)(scratch+0x1000))[6]);LogStr("\n");
        /* The baseline shader already loads generic attribute 8.x/y into
           R8/R9 at +0x00. Emit that aligned pair to clip Z/W immediately
           before EXIT, keeping the original varying and position stores. */
        VideoPortMoveMemory(scratch+0x1220,scratch+0x1210,16);
        VideoPortMoveMemory(scratch+0x1210,scratch+0x1200,16);
        {
            PULONG storeZW=(PULONG)(scratch+0x1200);
            storeZW[0]=0xff007322U;storeZW[1]=0x00007808U;
            storeZW[2]=0x000004ffU;storeZW[3]=0x001fee00U;
        }
        LogStr("NVX [3D-DEPTH]: shader generic ALD64=");
        LogHex(((PULONG)(scratch+0x1000))[0]);
        LogHex(((PULONG)(scratch+0x1000))[1]);
        LogStr(" appended AST64 clip ZW from R8/R9");
        LogStr(" vertex XY=");LogHex(((PULONG)vertex)[0]);
        LogHex(((PULONG)vertex)[1]);LogStr(" generic XY=");
        LogHex(((PULONG)vertex)[4]);LogHex(((PULONG)vertex)[5]);
        LogStr(" vertex position ZW=");LogHex(((PULONG)vertex)[2]);
        LogHex(((PULONG)vertex)[3]);LogStr(" generic ZW=");
        LogHex(((PULONG)vertex)[4]);LogHex(((PULONG)vertex)[5]);
        LogStr(" clipZ_source=attribute8.x(R8)\n");
    }
    bindless[0]=0;bindless[1]=255;bindless[2]=255;
    bindless[3]=255;bindless[4]=255;bindless[5]=255;
    NvxGspBuildProbeTexture(texture,texture+8,textureDataVa);
    __sync_synchronize();

#define NVX_TRI_INCR(_m,_c) (push[n++]=(NVC56F_DMA_INCR_OPCODE_VALUE<<29)|((_c)<<16)|((_m)>>2))
    NVX_TRI_INCR(NVC797_SET_TEX_SAMPLER_POOL_A,3);
    push[n++]=(ULONG)(textureVa>>32);push[n++]=(ULONG)textureVa;push[n++]=0;
    NVX_TRI_INCR(NVC797_SET_TEX_HEADER_POOL_A,3);
    push[n++]=(ULONG)((textureVa+32)>>32);push[n++]=(ULONG)(textureVa+32);push[n++]=0;
    NVX_TRI_INCR(NVC797_SET_SAMPLER_BINDING,1);
    push[n++]=NVC797_SET_SAMPLER_BINDING_V_VIA_HEADER_BINDING;
    NVX_TRI_INCR(NVC797_SET_PIPELINE_SHADER(1),1);
    push[n++]=DRF_DEF(C797,_SET_PIPELINE_SHADER,_ENABLE,_TRUE)|
              DRF_DEF(C797,_SET_PIPELINE_SHADER,_TYPE,_VERTEX);
    NVX_TRI_INCR(NVC797_SET_PIPELINE_REGISTER_COUNT(1),2);
    push[n++]=15;push[n++]=0;
    NVX_TRI_INCR(NVC797_SET_PIPELINE_PROGRAM_ADDRESS_A(1),2);
    push[n++]=(ULONG)(shaderVa>>32);push[n++]=(ULONG)shaderVa;
    NVX_TRI_INCR(NVC797_SET_PIPELINE_SHADER(5),1);
    push[n++]=DRF_DEF(C797,_SET_PIPELINE_SHADER,_ENABLE,_TRUE)|
              DRF_DEF(C797,_SET_PIPELINE_SHADER,_TYPE,_PIXEL);
    NVX_TRI_INCR(NVC797_SET_PIPELINE_REGISTER_COUNT(5),2);
    push[n++]=13;push[n++]=4;
    NVX_TRI_INCR(NVC797_SET_PIPELINE_PROGRAM_ADDRESS_A(5),2);
    push[n++]=(ULONG)(shaderVa>>32);push[n++]=(ULONG)(shaderVa+0x300);
    NVX_TRI_INCR(NVC797_INVALIDATE_SHADER_CACHES,1);
    push[n++]=DRF_DEF(C797,_INVALIDATE_SHADER_CACHES,_INSTRUCTION,_TRUE)|
              DRF_DEF(C797,_INVALIDATE_SHADER_CACHES,_DATA,_TRUE)|
              DRF_DEF(C797,_INVALIDATE_SHADER_CACHES,_CONSTANT,_TRUE)|
              DRF_DEF(C797,_INVALIDATE_SHADER_CACHES,_FLUSH_DATA,_TRUE);
    NVX_TRI_INCR(NVC797_BIND_GROUP_CONSTANT_BUFFER(0),1);
    push[n++]=DRF_DEF(C797,_BIND_GROUP_CONSTANT_BUFFER,_VALID,_FALSE)|
              DRF_NUM(C797,_BIND_GROUP_CONSTANT_BUFFER,_SHADER_SLOT,1);
    NVX_TRI_INCR(NVC797_BIND_GROUP_CONSTANT_BUFFER(4),1);
    push[n++]=DRF_DEF(C797,_BIND_GROUP_CONSTANT_BUFFER,_VALID,_FALSE)|
              DRF_NUM(C797,_BIND_GROUP_CONSTANT_BUFFER,_SHADER_SLOT,1);
    NVX_TRI_INCR(NVC797_SET_CONSTANT_BUFFER_SELECTOR_A,3);
    push[n++]=256;push[n++]=(ULONG)(cbVa>>32);push[n++]=(ULONG)cbVa;
    NVX_TRI_INCR(NVC797_BIND_GROUP_CONSTANT_BUFFER(0),1);
    push[n++]=DRF_DEF(C797,_BIND_GROUP_CONSTANT_BUFFER,_VALID,_TRUE)|
              DRF_NUM(C797,_BIND_GROUP_CONSTANT_BUFFER,_SHADER_SLOT,3);
    NVX_TRI_INCR(NVC797_SET_CONSTANT_BUFFER_SELECTOR_A,3);
    push[n++]=256;push[n++]=(ULONG)(bindlessVa>>32);push[n++]=(ULONG)bindlessVa;
    NVX_TRI_INCR(NVC797_BIND_GROUP_CONSTANT_BUFFER(4),1);
    push[n++]=DRF_DEF(C797,_BIND_GROUP_CONSTANT_BUFFER,_VALID,_TRUE)|
              DRF_NUM(C797,_BIND_GROUP_CONSTANT_BUFFER,_SHADER_SLOT,4);
    NVX_TRI_INCR(NVC797_SET_DA_OUTPUT_ATTRIBUTE_SKIP_MASK_A(0),2);
    push[n++]=0xfffffff0U;push[n++]=0xfffffff0U;
    /* Initialize viewport state for every bounded draw. The channel's
       startup probe configures this once, but relying on that previous state
       made the standalone user operation sensitive to stale/default clips. */
    NVX_TRI_INCR(NVC797_SET_VIEWPORT_SCALE_OFFSET,1);
    /* Preserve-target Mesa batches supply clip-space XY. Fixed/client
       diagnostic draws keep the vendor shader's proven pixel-space path. */
    push[n++]=viewportTransform?
        NVC797_SET_VIEWPORT_SCALE_OFFSET_ENABLE_TRUE:
        NVC797_SET_VIEWPORT_SCALE_OFFSET_ENABLE_FALSE;
    if(viewportTransform) {
        NVX_TRI_INCR(NVC797_SET_VIEWPORT_SCALE_X(0),3);
        push[n++]=NvxGspFloatBits((float)targetWidth*0.5f);
        push[n++]=NvxGspFloatBits((float)targetHeight*0.5f);
        push[n++]=0x3f800000U; /* SCALE_Z = 1.0f */
        NVX_TRI_INCR(NVC797_SET_VIEWPORT_OFFSET_X(0),3);
        push[n++]=NvxGspFloatBits((float)targetWidth*0.5f);
        push[n++]=NvxGspFloatBits((float)targetHeight*0.5f);
        push[n++]=0;          /* OFFSET_Z = 0.0f */
        NVX_TRI_INCR(NVC797_SET_VIEWPORT_COORDINATE_SWIZZLE(0),1);
        push[n++]=0x6420U; /* X=POS_X, Y=POS_Y, Z=POS_Z, W=POS_W */
    }
    NVX_TRI_INCR(NVC797_SET_VIEWPORT_CLIP_CONTROL,1);
    push[n++]=NVC797_SET_VIEWPORT_CLIP_CONTROL_PIXEL_MIN_Z_CLAMP<<3|
              NVC797_SET_VIEWPORT_CLIP_CONTROL_PIXEL_MAX_Z_CLAMP<<4|
              NVC797_SET_VIEWPORT_CLIP_CONTROL_GEOMETRY_CLIP_WZERO_CLIP;
    NVX_TRI_INCR(NVC797_SET_VIEWPORT_Z_CLIP,1);
    push[n++]=NVC797_SET_VIEWPORT_Z_CLIP_RANGE_ZERO_TO_POSITIVE_W;
    for(i=0;i<16;i++) {
        NVX_TRI_INCR(NVC797_SET_VIEWPORT_CLIP_HORIZONTAL(i),4);
        push[n++]=(32768U<<16);push[n++]=(32768U<<16);
        push[n++]=0;push[n++]=0x3f800000U; /* MIN_Z=0.0f, MAX_Z=1.0f */
    }
    NVX_TRI_INCR(NVC797_SET_PROVOKING_VERTEX,1);
    push[n++]=NVC797_SET_PROVOKING_VERTEX_V_LAST;
    NVX_TRI_INCR(NVC797_SET_VERTEX_ATTRIBUTE_A(0),1);
    push[n++]=1U|((depthShader?1U:4U)<<21)|(7U<<27);
    NVX_TRI_INCR(NVC797_SET_VERTEX_ATTRIBUTE_A(8),1);
    push[n++]=1U|((depthShader?16U:8U)<<7)|(1U<<21)|(7U<<27);
    NVX_TRI_INCR(NVC797_SET_VERTEX_STREAM_A_FORMAT(1),3);
    push[n++]=DRF_NUM(C797,_SET_VERTEX_STREAM_A_FORMAT,_STRIDE,
                      depthShader?32:24)|
              DRF_DEF(C797,_SET_VERTEX_STREAM_A_FORMAT,_ENABLE,_TRUE);
    push[n++]=(ULONG)(vertexVa>>32);push[n++]=(ULONG)vertexVa;
    NVX_TRI_INCR(NVC797_SET_VERTEX_STREAM_SIZE_A(1),2);
    push[n++]=0;push[n++]=depthShader?vertexCount*32U:vertexCount*24U;
    NVX_TRI_INCR(NVC797_OGL_SET_CULL,1);push[n++]=NVC797_OGL_SET_CULL_ENABLE_FALSE;
    NVX_TRI_INCR(NVC797_BEGIN,1);push[n++]=NVC797_BEGIN_OP_TRIANGLES;
    NVX_TRI_INCR(NVC797_SET_VERTEX_ARRAY_START,2);
    push[n++]=0;push[n++]=vertexCount;
    NVX_TRI_INCR(NVC797_END,1);push[n++]=0;
#undef NVX_TRI_INCR
    *count=n;
}
#endif

static BOOLEAN NvxGspSubmitUserOperation(PVOID HwDeviceExtension,ULONG64 dstVa,
    ULONG64 depthVa,ULONG color,ULONG64 fenceValue,BOOLEAN drawTriangle,
    BOOLEAN preserveTarget,ULONG depthMode,ULONG depthFormat,
    ULONG depthPitchBytes,ULONG64 vertexVa,
    ULONG vertexCount,ULONG triangleColor,ULONG targetWidth,
    ULONG targetHeight,ULONG targetTileMode,
    ULONG *greenPixels,ULONG *whitePixels)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PUCHAR scratch;
    volatile ULONG *userd,*fence;
    volatile ULONG64 *fifo;
    PULONG push;
    ULONG n=0,i,put,wait;
    ULONG gpGetSnapshot,gpPutSnapshot;
    ULONG64 pushVa,fenceVa;
    if(greenPixels) *greenPixels=0;
    if(whitePixels) *whitePixels=0;
    if(!dev||!dev->GspInitialized||!dev->GspGraphicsChannelReady||
       !dev->GspGraphicsCommandVerified||dev->GspGraphicsChannelFaulted||
       dev->GspMmuFaultQueued||
       (drawTriangle&&(vertexCount<3U||vertexCount>NVX_3D_MAX_BATCH_VERTICES||
        vertexCount%3U))||
       !targetWidth||!targetHeight||targetWidth>NVX_3D_MAX_SURFACE_DIMENSION||
       targetHeight>NVX_3D_MAX_SURFACE_DIMENSION||
       (targetTileMode&~0x70U)||
       depthMode>5U||depthFormat>NVX_3D_ZT_FORMAT_ZF32||
       (depthMode&&depthPitchBytes&&
        ((depthPitchBytes&63U)||depthPitchBytes<targetWidth*4U))||
       (depthMode&&((depthVa&0xffffULL)||depthVa<dev->GspVramGpuVa||
        depthVa>=dev->GspVramGpuVa+dev->GspVramMapBytes))||
       (!drawTriangle&&vertexVa)||(vertexVa&3ULL)||
       !fenceValue||fenceValue>0xffffffffULL||
       (dstVa&0xffffULL)||!dev->GspDmaVirtual||!dev->GspGraphicsRunlistBase) {
        if(drawTriangle) LogStr("NVX [3D-TRI]: rejected by channel/state validation.\n");
        return FALSE;
    }
    /* The CE target prefill, uploaded vertex staging and GR draw share this
       scratch allocation. Hold the cross-engine lock across the whole
       operation so a concurrent copy/fill/upload cannot reuse those bytes. */
    for(wait=0;wait<20000;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10);
    }
    if(wait==20000) {
        if(drawTriangle) LogStr("NVX [3D-TRI]: shared scratch lock timeout.\n");
        return FALSE;
    }
    /* Keep the rasterizer diagnostic independent of C797 CLEAR_SURFACE,
       which is being tested separately. Seed the bounded target by CE-copying
       a complete coherent 4KB staging page, not with the unverified fill path. */
    if(drawTriangle&&!preserveTarget) {
        PUCHAR prefillScratch=(PUCHAR)dev->GspDmaVirtual+GSP_SCRATCH_OFFSET;
        volatile ULONG *prefillReadback=(volatile ULONG *)(prefillScratch+0xe000);
        ULONG whitePixels=0,rawWhiteWords=0;
        for(i=0;i<1024;i++) prefillReadback[i]=0xffffffffU;
        __sync_synchronize();
        if(!NvxGspSubmitCopy2DLocked(dev,dstVa,dev->GspScratchGpuVa+0xe000,
                               256,256,256,16)) {
            LogStr("NVX [3D-TRI]: CE target prefill copy failed.\n");
            __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
        }
        VideoPortZeroMemory((PVOID)prefillReadback,4096);
        if(!NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0xe000,
                               dstVa,256,256,256,16)) {
            LogStr("NVX [3D-TRI]: CE target prefill readback failed.\n");
            __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
        }
        for(i=0;i<1024;i++) {
            ULONG x=i%64U,y=i/64U;
            if(prefillReadback[i]==0xffffffffU) rawWhiteWords++;
            if(NvxGspReadBlockLinearPixel((volatile UCHAR *)prefillReadback,
                                           x,y,64)==0xffffffffU) whitePixels++;
        }
        LogStr("NVX [3D-TRI]: CE prefill raw_white_words=");LogHex(rawWhiteWords);
        LogStr(" logical_white_pixels=");LogHex(whitePixels);LogStr("/0x400\n");
    }
#if !NVX_ENABLE_GR_SUBMISSION_PROBE
    if(drawTriangle) {
        LogStr("NVX [3D-TRI]: submission probe is not built in.\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
    }
#endif
    scratch=(PUCHAR)dev->GspDmaVirtual+GSP_SCRATCH_OFFSET;
    if(drawTriangle&&vertexVa) {
        /* Accept only uploaded vertex bytes; all GR methods, shaders and
           semaphore addresses remain constructed by this kernel driver. */
        ULONG vertexBytes=depthMode?vertexCount*32U:vertexCount*24U;
        if(!NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0xb800,vertexVa,
                               vertexBytes,vertexBytes,vertexBytes,1)) {
            if(depthMode==5U) {
                LogStr("NVX [3D-DEPTH]: vertex CE copy failed.");
                LogStr(" src=");LogHex(vertexVa);LogStr(" bytes=");
                LogHex(vertexBytes);LogStr(" fence=");LogHex(fenceValue);LogStr("\n");
            }
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return FALSE;
        }
        __sync_synchronize();
        for(i=0;i<(depthMode?vertexCount*8U:vertexCount*6U);i++) {
            ULONG component=((volatile ULONG *)(scratch+0xb800))[i];
            ULONG componentInVertex=i%(depthMode?8U:6U);
            BOOLEAN positionXY=(componentInVertex<2U);
            /* Permit coordinates in [-1.0f, +1.0f] for positionXY (supporting
               both Mesa's divided clip coordinates and client normalized [0,1]
               coordinates); depth and generic attributes stay in [0.0f, 1.0f]. */
            if((positionXY &&
                !(component<=0x3f800000U ||
                  (component>=0x80000000U && component<=0xbf800000U))) ||
               (!positionXY&&component>0x3f800000U)) {
                LogStr("NVX [3D-TRI]: uploaded vertex component outside bounded range index=");
                LogHex(i);LogStr(" bits=");LogHex(component);LogStr(".\n");
                __sync_lock_release(&NvxGrUserSubmitBusy);
                return FALSE;
            }
        }
    }
    userd=(volatile ULONG *)(scratch+0xb400);
    fence=(volatile ULONG *)(scratch+0x5000);
    fifo=(volatile ULONG64 *)(scratch+0x9000);
    push=(PULONG)(scratch+0xf000);
    pushVa=dev->GspScratchGpuVa+0xf000;
    fenceVa=dev->GspScratchGpuVa+0x5000;
    fence[0]=0;fence[1]=0;fence[2]=0;fence[3]=0;
    fence[4]=0;fence[5]=0;fence[6]=0;fence[7]=0;
    fence[8]=0;fence[9]=0;fence[10]=0;fence[11]=0;
    fence[12]=0;fence[13]=0;fence[14]=0;fence[15]=0;
    __sync_synchronize();
#define NVX_GR_INCR(_m,_c) (push[n++]=(NVC56F_DMA_INCR_OPCODE_VALUE<<29)|((_c)<<16)|((_m)>>2))
#define NVX_GR_CHECKPOINT(_offset) do { \
    if(drawTriangle) { \
        NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4); \
        push[n++]=(ULONG)((fenceVa+(_offset))>>32); \
        push[n++]=(ULONG)(fenceVa+(_offset)); \
        push[n++]=(ULONG)fenceValue; \
        push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)| \
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)| \
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)| \
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD); \
    } \
} while(0)
    NVX_GR_INCR(NVC56F_SET_OBJECT,1);push[n++]=0xC797;
    NVX_GR_CHECKPOINT(40);
    NVX_GR_INCR(NVC797_SET_COLOR_TARGET_FORMAT(0),1);
    push[n++]=NVC797_SET_COLOR_TARGET_FORMAT_V_DISABLED;
    NVX_GR_CHECKPOINT(44);
    NVX_GR_INCR(NVC797_SET_ZT_SELECT,1);push[n++]=0;
    NVX_GR_CHECKPOINT(48);
    NVX_GR_INCR(NVC797_SET_POINT_CENTER_MODE,1);
    push[n++]=NVC797_SET_POINT_CENTER_MODE_V_OGL;
    NVX_GR_CHECKPOINT(52);
    NVX_GR_INCR(NVC797_SET_SAMPLER_BINDING,1);
    push[n++]=NVC797_SET_SAMPLER_BINDING_V_VIA_HEADER_BINDING;
    NVX_GR_CHECKPOINT(56);
    NVX_GR_INCR(NVC797_SET_VIEWPORT_SCALE_OFFSET,1);push[n++]=0;
    NVX_GR_CHECKPOINT(60);
    for(i=0;i<16;i++) {
        NVX_GR_INCR(NVC797_SET_VIEWPORT_CLIP_HORIZONTAL(i),2);
        push[n++]=(32768U<<16);push[n++]=(32768U<<16);
        if(i==7U&&drawTriangle) {
            NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
            push[n++]=(ULONG)((fenceVa+32)>>32);push[n++]=(ULONG)(fenceVa+32);
            push[n++]=(ULONG)fenceValue;
            push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
                      DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
                      DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
                      DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
        }
    }
    if(drawTriangle) {
        NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
        push[n++]=(ULONG)((fenceVa+28)>>32);push[n++]=(ULONG)(fenceVa+28);
        push[n++]=(ULONG)fenceValue;
        push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
    }
    NVX_GR_INCR(NVC797_SET_PROVOKING_VERTEX,1);
    push[n++]=NVC797_SET_PROVOKING_VERTEX_V_LAST;
    NVX_GR_INCR(NVC797_SET_SINGLE_ROP_CONTROL,1);push[n++]=1;
    NVX_GR_INCR(NVC797_SET_SINGLE_CT_WRITE_CONTROL,1);push[n++]=1;
    NVX_GR_INCR(NVC797_SET_BLEND(0),1);push[n++]=1;
    NVX_GR_INCR(NVC797_SET_BLEND_CONST_RED,4);
    push[n++]=0;push[n++]=0;push[n++]=0;push[n++]=0;
    NVX_GR_INCR(NVC797_SET_BLEND_SEPARATE_FOR_ALPHA,1);push[n++]=0;
    NVX_GR_INCR(NVC797_SET_BLEND_COLOR_OP,3);
    push[n++]=NVC797_SET_BLEND_COLOR_OP_V_OGL_FUNC_ADD;
    push[n++]=NVC797_SET_BLEND_COLOR_SOURCE_COEFF_V_OGL_ONE;
    push[n++]=NVC797_SET_BLEND_COLOR_DEST_COEFF_V_OGL_ZERO;
    NVX_GR_INCR(NVC797_SET_LINE_WIDTH_FLOAT,1);push[n++]=0x3f800000U;
    NVX_GR_INCR(NVC797_SET_LINE_MULTISAMPLE_OVERRIDE,1);push[n++]=0;
    if(drawTriangle) {
        NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
        push[n++]=(ULONG)((fenceVa+24)>>32);push[n++]=(ULONG)(fenceVa+24);
        push[n++]=(ULONG)fenceValue;
        push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
    }
    NVX_GR_INCR(NVC797_SET_WINDOW_ORIGIN,1);
    push[n++]=DRF_DEF(C797,_SET_WINDOW_ORIGIN,_MODE,_UPPER_LEFT)|
              DRF_DEF(C797,_SET_WINDOW_ORIGIN,_FLIP_Y,_TRUE);
    NVX_GR_INCR(NVC797_SET_ZCULL_BOUNDS,1);
    push[n++]=DRF_DEF(C797,_SET_ZCULL_BOUNDS,_Z_MIN_UNBOUNDED_ENABLE,_FALSE)|
              DRF_DEF(C797,_SET_ZCULL_BOUNDS,_Z_MAX_UNBOUNDED_ENABLE,_FALSE);
    if(depthMode) {
        NVX_GR_INCR(NVC797_SET_ZT_READ_ONLY,1);
        push[n++]=NVC797_SET_ZT_READ_ONLY_ENABLE_Z_FALSE|
                  NVC797_SET_ZT_READ_ONLY_ENABLE_STENCIL_FALSE;
        NVX_GR_INCR(NVC797_SET_DEPTH_BOUNDS_TEST,1);
        push[n++]=NVC797_SET_DEPTH_BOUNDS_TEST_ENABLE_FALSE;
        NVX_GR_INCR(NVC797_SET_ZCULL,1);
        /* The bounded probe has no Z-cull backing storage; keep the
           hierarchical Z engine disabled while ordinary Z testing runs. */
        push[n++]=DRF_DEF(C797,_SET_ZCULL,_Z_ENABLE,_FALSE)|
                  DRF_DEF(C797,_SET_ZCULL,_STENCIL_ENABLE,_FALSE);
        NVX_GR_INCR(NVC797_SET_ACTIVE_ZCULL_REGION,1);
        push[n++]=0x3f; /* NVK's no-zcull active-region sentinel. */
        NVX_GR_INCR(NVC797_SET_STENCIL_TEST,1);
        push[n++]=NVC797_SET_STENCIL_TEST_ENABLE_FALSE;
    }
    NVX_GR_INCR(NVC797_SET_SHADER_EXCEPTIONS,1);push[n++]=0;
    NVX_GR_INCR(NVC797_SET_GO_IDLE_TIMEOUT,1);push[n++]=0x800;
    NVX_GR_INCR(NVC797_SET_SPH_VERSION,2);
    push[n++]=(4U)|(4U<<16);push[n++]=(4U)|(4U<<16);
    /* Probe completion of common state separately from target binding. */
    if(drawTriangle) {
        NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
        push[n++]=(ULONG)((fenceVa+20)>>32);push[n++]=(ULONG)(fenceVa+20);
        push[n++]=(ULONG)fenceValue;
        push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
    }
    NVX_GR_INCR(NVC797_SET_CT_SELECT,1);push[n++]=1;
    NVX_GR_INCR(NVC797_SET_COLOR_TARGET_A(0),6);
    push[n++]=(ULONG)(dstVa>>32);push[n++]=(ULONG)dstVa;
    push[n++]=targetWidth;push[n++]=targetHeight;
    push[n++]=NVC797_SET_COLOR_TARGET_FORMAT_V_A8R8G8B8;
    push[n++]=targetTileMode;
    /* Separate a rejected color-target binding from later clipping/state. */
    if(drawTriangle) {
        NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
        push[n++]=(ULONG)((fenceVa+16)>>32);push[n++]=(ULONG)(fenceVa+16);
        push[n++]=(ULONG)fenceValue;
        push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
    }
    NVX_GR_INCR(NVC797_SET_SURFACE_CLIP_HORIZONTAL,2);
    push[n++]=(targetWidth<<16);push[n++]=(targetHeight<<16);
    /* Checkpoint after common state and color target binding, before zeta
       state is applied. */
    if(drawTriangle) {
        NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
        push[n++]=(ULONG)((fenceVa+12)>>32);push[n++]=(ULONG)(fenceVa+12);
        push[n++]=(ULONG)fenceValue;
        push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
    }
    if(depthMode) {
        NVX_GR_INCR(NVC797_SET_ZT_A,2);
        push[n++]=(ULONG)(depthVa>>32);push[n++]=(ULONG)depthVa;
        NVX_GR_INCR(NVC797_SET_ZT_FORMAT,1);
        push[n++]=depthFormat==NVX_3D_ZT_FORMAT_X8Z24?
                      NVC797_SET_ZT_FORMAT_V_X8Z24:
                  depthFormat==NVX_3D_ZT_FORMAT_S8Z24?
                      NVC797_SET_ZT_FORMAT_V_S8Z24:
                  depthFormat==NVX_3D_ZT_FORMAT_ZF32?
                      NVC797_SET_ZT_FORMAT_V_ZF32:
                      NVC797_SET_ZT_FORMAT_V_Z24S8;
        LogStr("NVX [3D-DEPTH]: bind format=");LogHex(push[n-1]);
        LogStr(" target=");LogHex(depthVa);
        LogStr(" PTE kind=");LogHex(depthFormat==NVX_3D_ZT_FORMAT_Z24S8?5U:
            depthFormat==NVX_3D_ZT_FORMAT_ZF32?6U:3U);
        LogStr(" zcull=disabled\n");
        /* NVK requires zeta tiling y_log2 == 0 on Maxwell and later. */
        NVX_GR_INCR(NVC797_SET_ZT_BLOCK_SIZE,1);push[n++]=0;
        {
            ULONG depthPitch=depthPitchBytes?depthPitchBytes:256U;
            ULONG depthRows=(targetHeight+7U)&~7U;
            NVX_GR_INCR(NVC797_SET_ZT_ARRAY_PITCH,1);
            push[n++]=(depthPitch*depthRows)/4U;
        }
        /* Match NVC0/NVK: bind address/format/tiling, select the target,
           then program its stride-based extent. */
        NVX_GR_INCR(NVC797_SET_ZT_SELECT,1);push[n++]=1;
        NVX_GR_INCR(NVC797_SET_ZT_SIZE_A,3);
        push[n++]=(depthPitchBytes?depthPitchBytes:256U)/4U;
        push[n++]=targetHeight;push[n++]=1;
        NVX_GR_INCR(NVC797_SET_ZT_LAYER,1);push[n++]=0;
        /* NVK explicitly disables sparse zeta addressing on Maxwell and
           later. Set the same state instead of relying on class defaults. */
        NVX_GR_INCR(NVC797_SET_ZT_SPARSE,1);
        push[n++]=NVC797_SET_ZT_SPARSE_ENABLE_FALSE;
        NVX_GR_INCR(NVC797_SET_Z_COMPRESSION,1);push[n++]=0;
        NVX_GR_INCR(NVC797_SET_STENCIL_COMPRESSION,1);
        push[n++]=NVC797_SET_STENCIL_COMPRESSION_ENABLE_FALSE;
        NVX_GR_INCR(NVC797_SET_DEPTH_TEST,1);
        push[n++]=depthMode>=3?
            NVC797_SET_DEPTH_TEST_ENABLE_TRUE:
            NVC797_SET_DEPTH_TEST_ENABLE_FALSE;
        NVX_GR_INCR(NVC797_SET_DEPTH_WRITE,1);
        push[n++]=depthMode>=5?
            NVC797_SET_DEPTH_WRITE_ENABLE_TRUE:
            NVC797_SET_DEPTH_WRITE_ENABLE_FALSE;
        NVX_GR_INCR(NVC797_SET_DEPTH_FUNC,1);
        push[n++]=NVC797_SET_DEPTH_FUNC_V_OGL_LESS;
    } else {
        NVX_GR_INCR(NVC797_SET_DEPTH_TEST,1);
        push[n++]=NVC797_SET_DEPTH_TEST_ENABLE_FALSE;
        NVX_GR_INCR(NVC797_SET_DEPTH_WRITE,1);
        push[n++]=NVC797_SET_DEPTH_WRITE_ENABLE_FALSE;
    }
    if(depthMode==1) {
        NVX_GR_INCR(NVC797_SET_Z_CLEAR_VALUE,1);push[n++]=0x3f800000U;
        NVX_GR_INCR(NVC797_SET_CLEAR_RECT_HORIZONTAL,2);
        push[n++]=(targetWidth<<16);push[n++]=(targetHeight<<16);
        NVX_GR_INCR(NVC797_CLEAR_SURFACE,1);
        push[n++]=NVC797_CLEAR_SURFACE_Z_ENABLE_TRUE;
    } else if(!drawTriangle) {
        NVX_GR_INCR(NVC797_SET_COLOR_CLEAR_VALUE(0),4);
        push[n++]=NvxUnorm8ToFloatBits((color>>16)&0xffU);
        push[n++]=NvxUnorm8ToFloatBits((color>>8)&0xffU);
        push[n++]=NvxUnorm8ToFloatBits(color&0xffU);
        push[n++]=NvxUnorm8ToFloatBits((color>>24)&0xffU);
        NVX_GR_INCR(NVC797_SET_CLEAR_RECT_HORIZONTAL,2);
        push[n++]=(targetWidth<<16);push[n++]=(targetHeight<<16);
        NVX_GR_INCR(NVC797_CLEAR_SURFACE,1);
        push[n++]=DRF_DEF(C797,_CLEAR_SURFACE,_R_ENABLE,_TRUE)|
                  DRF_DEF(C797,_CLEAR_SURFACE,_G_ENABLE,_TRUE)|
                  DRF_DEF(C797,_CLEAR_SURFACE,_B_ENABLE,_TRUE)|
                  DRF_DEF(C797,_CLEAR_SURFACE,_A_ENABLE,_TRUE);
    }
#if NVX_ENABLE_GR_SUBMISSION_PROBE
    if(drawTriangle) {
        /* The probe sampler is A8B8G8R8, while the public ABI's Color is
           packed AARRGGBB. Swap red/blue before writing the texel so the
           fragment shader observes the caller's logical RGBA color. */
        ((PULONG)(scratch+0x7000))[0]=
            (triangleColor&0xff00ff00U)|
            ((triangleColor&0x000000ffU)<<16)|
            ((triangleColor&0x00ff0000U)>>16);
        /* The diagnostic shader samples this one-texel resource at a stable
           GPU VA. Invalidate cached texel data after changing its color. */
        NVX_GR_INCR(NVC797_INVALIDATE_TEXTURE_DATA_CACHE,1);
        push[n++]=NVC797_INVALIDATE_TEXTURE_DATA_CACHE_LINES_ALL;
        /* Checkpoint after target/depth/shader resource state setup, before
           the vertex shader and rasterizer methods are appended. */
        NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
        push[n++]=(ULONG)((fenceVa+8)>>32);push[n++]=(ULONG)(fenceVa+8);
        push[n++]=(ULONG)fenceValue;
        push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
        NvxGspAppendUserTriangle(dev,scratch,push,&n,vertexVa!=0,
                                 depthMode!=0,
                                 depthMode!=0||preserveTarget,
                                 vertexCount,targetWidth,targetHeight);
    }
#endif
    /* Diagnostic checkpoint: mark completion of the draw before idle wait. */
    if(drawTriangle) {
        NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
        push[n++]=(ULONG)((fenceVa+4)>>32);push[n++]=(ULONG)(fenceVa+4);
        push[n++]=(ULONG)fenceValue;
        push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
                  DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
    }
    NVX_GR_INCR(NVC797_WAIT_FOR_IDLE,1);push[n++]=0;
    NVX_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
    push[n++]=(ULONG)(fenceVa>>32);push[n++]=(ULONG)fenceVa;
    push[n++]=(ULONG)fenceValue;
    push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
              DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
              DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
              DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
#undef NVX_GR_CHECKPOINT
#undef NVX_GR_INCR
    if(n>4096U) {
        __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
    }
    /* The RM channel was allocated with gpFifoEntries=512. USERD pointers
       must wrap at that allocation's entry count. */
    put=dev->GspGraphicsGPPut%512;
    fifo[put]=(pushVa&0xfffffffcULL)|(((pushVa>>32)&0xffULL)<<32)|((ULONG64)n<<42);
    __sync_synchronize();
    dev->GspGraphicsGPPut=(put+1)%512;
    userd[0x8c/4]=dev->GspGraphicsGPPut;
    __sync_synchronize();
    (void)nvx_openrm_kick(dev->Bar0MmioVirtual,dev->Bar0Length,dev->GspGraphicsRunlistBase,2U,dev->GspGraphicsSubmitToken);
    dev->Nvx3dLastFence=fenceValue;
    /* A valid GPGet is always an index in the RM-allocated graphics ring.
       Treat an out-of-range value as a channel fault immediately; waiting
       through the generic 10-second fence budget otherwise freezes WGL after
       the USERD state is already unusable. Keep a one-second bound for a
       valid but genuinely slow submission. */
    for(wait=0;wait<10000;wait++) {
        if(fence[0]==(ULONG)fenceValue) {
            __sync_synchronize();dev->Nvx3dCompletedFence=fenceValue;
            if(drawTriangle&&
               (fence[1]!=(ULONG)fenceValue||fence[2]!=(ULONG)fenceValue||
                fence[3]!=(ULONG)fenceValue||fence[4]!=(ULONG)fenceValue||
                fence[5]!=(ULONG)fenceValue||
                fence[7]!=(ULONG)fenceValue||fence[8]!=(ULONG)fenceValue||
                fence[10]!=(ULONG)fenceValue||
                fence[11]!=(ULONG)fenceValue||fence[12]!=(ULONG)fenceValue||
                fence[13]!=(ULONG)fenceValue||fence[14]!=(ULONG)fenceValue||
                fence[15]!=(ULONG)fenceValue)) {
                LogStr("NVX [3D-GR]: successful draw missed checkpoint(s) value=");
                LogHex(fenceValue);LogStr(" markers=");
                LogHex(fence[15]);LogStr(",");LogHex(fence[14]);
                LogStr(",");LogHex(fence[13]);LogStr(",");LogHex(fence[12]);
                LogStr(",");LogHex(fence[11]);LogStr(",");LogHex(fence[10]);
                LogStr(",");
                LogHex(fence[8]);
                LogStr(",");LogHex(fence[7]);
                LogStr(",");LogHex(fence[5]);LogStr(",");LogHex(fence[4]);
                LogStr(",");LogHex(fence[3]);LogStr(",");LogHex(fence[2]);
                LogStr(",");LogHex(fence[1]);LogStr("\n");
            }
            if(drawTriangle&&depthMode&&targetWidth==64U&&targetHeight==16U) {
                volatile ULONG *colorReadback=(volatile ULONG *)(scratch+0xe000);
                volatile ULONG *depthReadback=(volatile ULONG *)(scratch+0x6000);
                ULONG matching=0,white=0,depthWrite=0;
                ULONG rawOne=0,rawZero=0,rawQuarter=0,rawHalf=0;
                ULONG rawThreeQuarter=0;
                ULONG depthMin=0xffffffffU,depthMax=0,firstDepth=0;
                if(NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0xe000,
                                      dstVa,256,256,256,16)) {
                    for(i=0;i<NVX_3D_READBACK_PIXELS;i++) {
                        ULONG pixel=NvxGspReadBlockLinearPixel(
                            (volatile UCHAR *)colorReadback,i%64U,i/64U,64);
                        if((pixel&0x00ffffffU)==(triangleColor&0x00ffffffU))
                            matching++;
                        if(pixel==0xffffffffU) white++;
                    }
                }
                if(NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0x6000,
                                      depthVa,256,256,256,16)) {
                    for(i=0;i<NVX_3D_READBACK_PIXELS;i++) {
                        ULONG raw=depthReadback[i];
                        if(raw==0x3f800000U) rawOne++;
                        else if(raw==0) rawZero++;
                        else if(raw==0x3e800000U) rawQuarter++;
                        else if(raw==0x3f000000U) rawHalf++;
                        else if(raw==0x3f400000U) rawThreeQuarter++;
                    }
                    for(i=0;i<NVX_3D_READBACK_PIXELS;i++) {
                        ULONG value=NvxGspReadDepthBlockLinearPixel(
                            (volatile UCHAR *)depthReadback,i%64U,i/64U,64);
                        if(value!=0x3f800000U) {
                            if(!depthWrite) firstDepth=value;
                            if(value<depthMin) depthMin=value;
                            if(value>depthMax) depthMax=value;
                            depthWrite++;
                        }
                    }
                }
                LogStr("NVX [3D-DEPTH]: input_z=");
                LogHex(((volatile ULONG *)(scratch+0xb800))[2]);LogStr(",");
                LogHex(((volatile ULONG *)(scratch+0xb800))[10]);LogStr(",");
                LogHex(((volatile ULONG *)(scratch+0xb800))[18]);
                LogStr(" raw_words one=");LogHex(rawOne);
                LogStr(" zero=");LogHex(rawZero);
                LogStr(" quarter=");LogHex(rawQuarter);
                LogStr(" half=");LogHex(rawHalf);
                LogStr(" three_quarter=");LogHex(rawThreeQuarter);
                LogStr(" depth_first=");LogHex(firstDepth);
                LogStr(" depth_min=");LogHex(depthMin);
                LogStr(" depth_max=");LogHex(depthMax);LogStr("\n");
                LogStr("NVX [3D-DEPTH]: draw color=");LogHex(triangleColor);
                LogStr(" color_pixels=");LogHex(matching);
                LogStr(" white_pixels=");LogHex(white);
                LogStr(" changed_depth_pixels=");LogHex(depthWrite);
                LogStr(" center_color=");LogHex(NvxGspReadBlockLinearPixel(
                    (volatile UCHAR *)colorReadback,32,8,64));
                LogStr(" center_depth=");LogHex(NvxGspReadDepthBlockLinearPixel(
                    (volatile UCHAR *)depthReadback,32,8,64));LogStr("\n");
            }
            if(drawTriangle&&!preserveTarget) {
                volatile ULONG *readback=(volatile ULONG *)(scratch+0xe000);
                ULONG drawn=0,drawnNoAlpha=0,white=0,black=0,other=0;
                ULONG firstOther=0,firstOtherIndex=0xffffffffU;
                ULONG drawnMinX=64,drawnMinY=16,drawnMaxX=0,drawnMaxY=0;
                VideoPortZeroMemory((PVOID)readback,4096);
                if(!NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0xe000,
                                       dstVa,256,256,256,16)) {
                    LogStr("NVX [3D-TRI]: CE target readback submission failed.\n");
                    __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
                }
                for(i=0;i<1024;i++) {
                    ULONG x=i%64U,y=i/64U;
                    ULONG pixel=NvxGspReadBlockLinearPixel((volatile UCHAR *)readback,x,y,64);
                    if(pixel==triangleColor) drawn++;
                    if((pixel&0x00ffffffU)==(triangleColor&0x00ffffffU)&&
                       pixel!=triangleColor) {
                        drawnNoAlpha++;
                        if(x<drawnMinX) drawnMinX=x;
                        if(y<drawnMinY) drawnMinY=y;
                        if(x>drawnMaxX) drawnMaxX=x;
                        if(y>drawnMaxY) drawnMaxY=y;
                    }
                    if(pixel==0xffffffffU) white++;
                    if(pixel==0) black++;
                    if(pixel!=triangleColor&&
                       (pixel&0x00ffffffU)!=(triangleColor&0x00ffffffU)&&
                       pixel!=0xffffffffU&&pixel!=0) {
                        if(firstOtherIndex==0xffffffffU) {
                            firstOther=pixel;firstOtherIndex=i;
                        }
                        other++;
                    }
                }
                if(greenPixels) *greenPixels=drawn+drawnNoAlpha;
                if(whitePixels) *whitePixels=white;
                /* This head-surface fragment program writes RGB but leaves
                   alpha zero on this target format. Accept either observed
                   alpha encoding while still requiring a mixed full-target
                   triangle/background partition. */
                if(drawn+drawnNoAlpha<24||!white||
                   drawn+drawnNoAlpha+white!=1024) {
                    LogStr("NVX [3D-TRI]: pixel readback mismatch drawn=");LogHex(drawn);
                    LogStr(" drawn_no_alpha=");LogHex(drawnNoAlpha);
                    LogStr(" white=");LogHex(white);LogStr(" black=");LogHex(black);
                    LogStr(" other=");LogHex(other);
                    LogStr(" first_other=");LogHex(firstOther);
                    LogStr("@pixel");LogHex(firstOtherIndex);
                    LogStr(" first=");
                    LogHex(NvxGspReadBlockLinearPixel((volatile UCHAR *)readback,0,0,64));
                    LogStr(" mid=");LogHex(NvxGspReadBlockLinearPixel((volatile UCHAR *)readback,32,8,64));
                    LogStr(" last=");LogHex(NvxGspReadBlockLinearPixel((volatile UCHAR *)readback,63,15,64));
                    LogStr(" draw_bounds=");LogHex(drawnMinX);LogStr(",");
                    LogHex(drawnMinY);LogStr("-");LogHex(drawnMaxX);LogStr(",");
                    LogHex(drawnMaxY);
                    LogStr("\n");
                    __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
                }
                dev->GspGraphicsTriangleVerified=TRUE;
            }
            if(!drawTriangle&&whitePixels) {
                volatile ULONG *readback=(volatile ULONG *)(scratch+0xe000);
                ULONG matches=0,black=0,other=0,expected=color;
                if(targetWidth==64U&&targetHeight==16U) {
                    VideoPortZeroMemory((PVOID)readback,4096);
                    if(!NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0xe000,
                                           dstVa,256,256,256,16)) {
                        LogStr("NVX [3D-CLEAR]: CE target readback submission failed.\n");
                        __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
                    }
                    for(i=0;i<1024;i++) {
                        ULONG x=i%64U,y=i/64U;
                        ULONG pixel=NvxGspReadBlockLinearPixel(
                            (volatile UCHAR *)readback,x,y,64);
                        if(pixel==expected) matches++;
                        else if(pixel==0) black++;
                        else other++;
                    }
                    *whitePixels=matches;
                    LogStr("NVX [3D-CLEAR]: expected=");LogHex(expected);
                    LogStr(" matching_pixels=");LogHex(matches);
                    LogStr(" black=");LogHex(black);LogStr(" other=");LogHex(other);
                    LogStr(" samples=");
                    LogHex(NvxGspReadBlockLinearPixel(
                        (volatile UCHAR *)readback,0,0,64));
                    LogStr(",");LogHex(NvxGspReadBlockLinearPixel(
                        (volatile UCHAR *)readback,7,7,64));
                    LogStr(",");LogHex(NvxGspReadBlockLinearPixel(
                        (volatile UCHAR *)readback,8,0,64));
                    LogStr(",");LogHex(NvxGspReadBlockLinearPixel(
                        (volatile UCHAR *)readback,0,8,64));
                    LogStr(",");LogHex(NvxGspReadBlockLinearPixel(
                        (volatile UCHAR *)readback,63,15,64));
                    LogStr("\n");
                } else {
                    static const ULONG sampleXY[5][2]={{0,0},{1,0},{0,1},
                        {0xffffffffU,0xffffffffU},{0xfffffffeU,0xfffffffeU}};
                    for(i=0;i<5;i++) {
                        ULONG x=sampleXY[i][0],y=sampleXY[i][1];
                        ULONG offset,pixel;
                        if(i>=3) {
                            x=targetWidth>(i==3?1U:2U)?
                                targetWidth-(i==3?1U:2U):0;
                            y=targetHeight>(i==3?1U:2U)?
                                targetHeight-(i==3?1U:2U):0;
                        }
                        offset=NvxGspBlockLinearPixelOffsetEx(
                            x,y,targetWidth,targetTileMode);
                        VideoPortZeroMemory((PVOID)readback,4);
                        if(!NvxGspSubmitCopy2DLocked(dev,
                                dev->GspScratchGpuVa+0xe000,
                                dstVa+offset,4,4,4,1)) {
                            LogStr("NVX [3D-SURFACE]: sample readback failed.\n");
                            __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
                        }
                        pixel=readback[0];
                        if(pixel!=expected) {
                            LogStr("NVX [3D-SURFACE]: clear sample mismatch x=");
                            LogHex(x);LogStr(" y=");LogHex(y);
                            LogStr(" expected=");LogHex(expected);
                            LogStr(" actual=");LogHex(pixel);LogStr("\n");
                            __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
                        }
                        matches++;
                    }
                    *whitePixels=matches;
                    LogStr("NVX [3D-SURFACE]: C797 block-linear clear verified at five corners/edge samples; width=");
                    LogHex(targetWidth);LogStr(" height=");LogHex(targetHeight);
                    LogStr(" tileMode=");LogHex(targetTileMode);LogStr("\n");
                }
            }
            __sync_lock_release(&NvxGrUserSubmitBusy);return TRUE;
        }
        if(userd[0x88/4]>=512U) {
            LogStr("NVX [3D-GR]: invalid USERD GPGet during fence wait=");
            LogHex(userd[0x88/4]);LogStr(" GPPut=");
            LogHex(userd[0x8c/4]);LogStr("\n");
            break;
        }
        VideoPortStallExecution(100);
    }
    {
        volatile ULONG64 *grFifo=(volatile ULONG64 *)(scratch+0x9000);
        ULONG64 entry,entryPushVa;
        ULONG entryWords,entryIndex,submittedIndex;
        /* Capture the hardware-side PBDMA state while the channel is known to
           be stalled; USERD alone cannot distinguish a bad pointer from a
           command/method fault. This helper only reads BAR0 registers. */
        NvxGspLogPbdmaFault(dev);
        gpGetSnapshot=userd[0x88/4];
        gpPutSnapshot=userd[0x8c/4];
        LogStr("NVX [3D-GR]: semaphore timeout fence=");LogHex(fence[0]);
        LogStr(" bind_checkpoint=");LogHex(fence[10]);
        LogStr(" format_checkpoint=");LogHex(fence[11]);
        LogStr(" zselect_checkpoint=");LogHex(fence[12]);
        LogStr(" point_checkpoint=");LogHex(fence[13]);
        LogStr(" sampler_checkpoint=");LogHex(fence[14]);
        LogStr(" viewport_scale_checkpoint=");LogHex(fence[15]);
        LogStr(" viewport_mid_checkpoint=");LogHex(fence[8]);
        LogStr(" viewport_checkpoint=");LogHex(fence[7]);
        LogStr(" pretarget_checkpoint=");LogHex(fence[5]);
        LogStr(" target_checkpoint=");LogHex(fence[4]);
        LogStr(" color_checkpoint=");LogHex(fence[3]);
        LogStr(" state_checkpoint=");LogHex(fence[2]);
        LogStr(" draw_checkpoint=");LogHex(fence[1]);
        LogStr(" expected=");LogHex(fenceValue);LogStr(" GPGet=");LogHex(gpGetSnapshot);
        LogStr(" GPPut=");LogHex(gpPutSnapshot);LogStr("\n");
        entryIndex=gpGetSnapshot%512U;
        submittedIndex=(gpPutSnapshot+511U)%512U;
        entry=grFifo[entryIndex];
        entryPushVa=((entry&0xffffffffULL)&~3ULL)|(((entry>>32)&0xffULL)<<32);
        entryWords=(ULONG)((entry>>42)&0x3fffffULL);
        LogStr("NVX [3D-GR]: stalled GPFIFO index=");LogHex(entryIndex);
        LogStr(" entry=");LogHex(entry);LogStr(" pushVA=");LogHex(entryPushVa);
        LogStr(" words=");LogHex(entryWords);
        if(entryPushVa>=dev->GspScratchGpuVa&&
           entryPushVa+entryWords*4ULL<=dev->GspScratchGpuVa+GSP_SCRATCH_SIZE) {
            PULONG stuckPush=(PULONG)(scratch+(entryPushVa-dev->GspScratchGpuVa));
            LogStr(" firstMethods=");
            for(i=0;i<entryWords&&i<8;i++) {LogHex(stuckPush[i]);LogStr(" ");}
        }
        LogStr("\n");
        entry=grFifo[submittedIndex];
        entryPushVa=((entry&0xffffffffULL)&~3ULL)|(((entry>>32)&0xffULL)<<32);
        entryWords=(ULONG)((entry>>42)&0x3fffffULL);
        LogStr("NVX [3D-GR]: submitted GPFIFO index=");LogHex(submittedIndex);
        LogStr(" entry=");LogHex(entry);LogStr(" pushVA=");LogHex(entryPushVa);
        LogStr(" words=");LogHex(entryWords);
        if(entryPushVa>=dev->GspScratchGpuVa&&
           entryPushVa+entryWords*4ULL<=dev->GspScratchGpuVa+GSP_SCRATCH_SIZE&&
           entryWords>=16U) {
            PULONG stuckPush=(PULONG)(scratch+(entryPushVa-dev->GspScratchGpuVa));
            LogStr(" tailMethods=");
            for(i=entryWords-16U;i<entryWords;i++) {
                LogHex(stuckPush[i]);LogStr(" ");
            }
            LogStr("\nNVX [3D-GR]: pending pushbuffer=");
            for(i=0;i<entryWords;i++) {LogHex(stuckPush[i]);LogStr(" ");}
        }
        LogStr("\n");
        if(drawTriangle&&depthMode&&vertexCount<=NVX_3D_MAX_BATCH_VERTICES) {
            PULONG source=(PULONG)(scratch+0xb800);
            PULONG copied=(PULONG)(scratch+0x6000);
            LogStr("NVX [3D-GR]: depth vertices count=");LogHex(vertexCount);
            LogStr(" source=");
            for(i=0;i<vertexCount*8U;i++) {LogHex(source[i]);LogStr(" ");}
            LogStr(" copied=");
            for(i=0;i<vertexCount*8U;i++) {LogHex(copied[i]);LogStr(" ");}
            LogStr("\n");
        }
    }
    LogStr("NVX [3D-SUBMIT]: semaphore timeout draw=");LogHex(drawTriangle);
    LogStr(" preserve=");LogHex(preserveTarget);
    LogStr(" depthMode=");LogHex(depthMode);
    LogStr(" target=");LogHex(targetWidth);LogStr("x");LogHex(targetHeight);
    LogStr(" tileMode=");LogHex(targetTileMode);
    LogStr(" color=");LogHex(triangleColor);
    LogStr(" fence=");LogHex(fence[0]);LogStr(" expected=");LogHex(fenceValue);
    LogStr(" GPGet=");LogHex(userd[0x88/4]);
    LogStr(" GPPut=");LogHex(userd[0x8c/4]);LogStr("\n");
    if(depthMode) {
        LogStr("NVX [3D-DEPTH]: semaphore timeout depthMode=");LogHex(depthMode);
        LogStr(" fence=");LogHex(fence[0]);LogStr(" expected=");LogHex(fenceValue);
        LogStr(" GPGet=");LogHex(userd[0x88/4]);
        LogStr(" GPPut=");LogHex(userd[0x8c/4]);LogStr("\n");
    }
    dev->GspGraphicsChannelFaulted=TRUE;
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return FALSE;
}

static BOOLEAN NvxOpenRmSubmitUserClear(PNVX_DEVICE_EXTENSION dev,ULONG64 dstVa,
                                        ULONG color,ULONG64 fenceValue,
                                        ULONG *matchingPixels)
{
    PUCHAR base;
    PULONG push;
    volatile ULONG *userd,*fence,*doorbell;
    volatile ULONG64 *fifo;
    volatile UCHAR *readback;
    ULONG n=0,i,put,wait,matched=0;
    ULONG64 pushVa,fenceVa,readbackVa;
    if(matchingPixels) *matchingPixels=0;
    if(!dev||!dev->OpenRmLifecycleState||!dev->GspChannelHandle||
       !dev->GspGpfifoVirtual||!dev->GspGpfifoGpuVa||
       !dev->GspChannelUserdVirtual||!dev->GspUserdVirtual||
       !dev->GspSubmitToken||!dev->GspGraphicsClassId||
       !fenceValue||fenceValue>0xffffffffULL||(dstVa&0xffffULL)) {
        LogStr("NVX [RM-CLEAR]: precondition failed chan=");
        LogHex(dev?dev->GspChannelHandle:0);LogStr(" gpfifo=");
        LogHex(dev&&dev->GspGpfifoVirtual?1:0);LogStr(" gpfifoVa=");
        LogHex(dev?dev->GspGpfifoGpuVa:0);LogStr(" userd=");
        LogHex(dev&&dev->GspChannelUserdVirtual?1:0);LogStr(" um=");
        LogHex(dev&&dev->GspUserdVirtual?1:0);LogStr(" tok=");
        LogHex(dev?dev->GspSubmitToken:0);LogStr(" class=");
        LogHex(dev?dev->GspGraphicsClassId:0);LogStr(" dst=");
        LogHex(dstVa);LogStr(" fence=");LogHex(fenceValue);LogStr("\n");
        return FALSE;
    }
    for(wait=0;wait<20000;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10);
    }
    if(wait==20000) {
        LogStr("NVX [RM-CLEAR]: submit lock timed out.\n");
        return FALSE;
    }
    base=(PUCHAR)dev->GspGpfifoVirtual;
    push=(PULONG)(base+0x4000UL);
    fence=(volatile ULONG *)(base+0x4F00UL);
    readback=(volatile UCHAR *)(base+0xA000UL);
    pushVa=dev->GspGpfifoGpuVa+0x4000UL;
    fenceVa=dev->GspGpfifoGpuVa+0x4F00UL;
    readbackVa=dev->GspGpfifoGpuVa+0xA000UL;
    userd=(volatile ULONG *)dev->GspChannelUserdVirtual;
    fifo=(volatile ULONG64 *)dev->GspGpfifoVirtual;
    doorbell=(volatile ULONG *)((PUCHAR)dev->GspUserdVirtual+NVX_RM_USERMODE_DOORBELL_OFFSET);
    fence[0]=0;
    __sync_synchronize();
#define NVX_RM_GR_INCR(_m,_c) (push[n++]=(NVC56F_DMA_INCR_OPCODE_VALUE<<29)|((_c)<<16)|((_m)>>2))
    NVX_RM_GR_INCR(NVC56F_SET_OBJECT,1);push[n++]=dev->GspGraphicsClassId;
    NVX_RM_GR_INCR(NVC797_SET_CT_SELECT,1);push[n++]=1;
    NVX_RM_GR_INCR(NVC797_SET_COLOR_TARGET_A(0),6);
    push[n++]=(ULONG)(dstVa>>32);push[n++]=(ULONG)dstVa;
    push[n++]=64U;push[n++]=16U;
    push[n++]=NVC797_SET_COLOR_TARGET_FORMAT_V_A8R8G8B8;
    push[n++]=0U;
    NVX_RM_GR_INCR(NVC797_SET_SURFACE_CLIP_HORIZONTAL,2);
    push[n++]=(64U<<16);push[n++]=(16U<<16);
    NVX_RM_GR_INCR(NVC797_SET_ZT_SELECT,1);push[n++]=0;
    NVX_RM_GR_INCR(NVC797_SET_DEPTH_TEST,1);push[n++]=NVC797_SET_DEPTH_TEST_ENABLE_FALSE;
    NVX_RM_GR_INCR(NVC797_SET_DEPTH_WRITE,1);push[n++]=NVC797_SET_DEPTH_WRITE_ENABLE_FALSE;
    NVX_RM_GR_INCR(NVC797_SET_COLOR_CLEAR_VALUE(0),4);
    push[n++]=NvxUnorm8ToFloatBits((color>>16)&0xffU);
    push[n++]=NvxUnorm8ToFloatBits((color>>8)&0xffU);
    push[n++]=NvxUnorm8ToFloatBits(color&0xffU);
    push[n++]=NvxUnorm8ToFloatBits((color>>24)&0xffU);
    NVX_RM_GR_INCR(NVC797_SET_CLEAR_RECT_HORIZONTAL,2);
    push[n++]=(64U<<16);push[n++]=(16U<<16);
    NVX_RM_GR_INCR(NVC797_CLEAR_SURFACE,1);
    push[n++]=DRF_DEF(C797,_CLEAR_SURFACE,_R_ENABLE,_TRUE)|
              DRF_DEF(C797,_CLEAR_SURFACE,_G_ENABLE,_TRUE)|
              DRF_DEF(C797,_CLEAR_SURFACE,_B_ENABLE,_TRUE)|
              DRF_DEF(C797,_CLEAR_SURFACE,_A_ENABLE,_TRUE);
    NVX_RM_GR_INCR(NVC797_SET_REPORT_SEMAPHORE_A,4);
    push[n++]=(ULONG)(fenceVa>>32);push[n++]=(ULONG)fenceVa;
    push[n++]=(ULONG)fenceValue;
    push[n++]=DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_OPERATION,_RELEASE)|
              DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_RELEASE,_AFTER_ALL_PRECEEDING_WRITES_COMPLETE)|
              DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_PIPELINE_LOCATION,_ALL)|
              DRF_DEF(C797,_SET_REPORT_SEMAPHORE_D,_STRUCTURE_SIZE,_ONE_WORD);
#undef NVX_RM_GR_INCR
    put=dev->GspChannelPut%512U;
    fifo[put]=(pushVa&0xfffffffcULL)|(((pushVa>>32)&0xffULL)<<32)|((ULONG64)n<<42);
    __sync_synchronize();
    dev->GspChannelPut=(put+1U)%512U;
    userd[NVX_RM_USERD_GP_PUT_OFFSET/4]=dev->GspChannelPut;
    __sync_synchronize();
    *doorbell=dev->GspSubmitToken;
    NVX_DOORBELL_FLUSH(doorbell);
    __sync_synchronize();
    for(wait=0;wait<500000U;wait++) {
        if(fence[0]>=(ULONG)fenceValue) break;
        VideoPortStallExecution(10);
    }
    if(fence[0]<(ULONG)fenceValue) {
        LogStr("NVX [RM-CLEAR]: boot-channel clear fence timeout fence=");
        LogHex(fenceValue);LogStr(" observed=");LogHex(fence[0]);
        LogStr(" dst=");LogHex(dstVa);LogStr(" put=");
        LogHex(dev->GspChannelPut);LogStr(" gpGet=");
        LogHex(userd[NVX_RM_USERD_GP_GET_OFFSET/4]);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    dev->Nvx3dCompletedFence=fenceValue;
    VideoPortZeroMemory((PVOID)readback,4096);
    if(NvxGspSubmitCopy2DLocked(dev,readbackVa,dstVa,256,256,256,16)) {
        for(i=0;i<1024;i++) {
            ULONG x=i%64U,y=i/64U;
            if(NvxGspReadBlockLinearPixel(readback,x,y,64)==color) matched++;
        }
    }
    if(matchingPixels) *matchingPixels=matched;
    if(matched!=1024U) {
        LogStr("NVX [RM-CLEAR]: readback mismatch matched=");LogHex(matched);
        LogStr(" color=");LogHex(color);LogStr(" first=");
        LogHex(NvxGspReadBlockLinearPixel(readback,0,0,64));LogStr("\n");
    }
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return matched==1024U;
}

BOOLEAN NvxGspSubmitUserClear(PVOID HwDeviceExtension,ULONG64 dstVa,
                              ULONG color,ULONG64 fenceValue,
                              ULONG *matchingPixels)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    if(dev && dev->OpenRmLifecycleState)
        return NvxOpenRmSubmitUserClear(dev,dstVa,color,fenceValue,matchingPixels);
    return NvxGspSubmitUserOperation(HwDeviceExtension,dstVa,0,color,
                                     fenceValue,FALSE,FALSE,0,NVX_3D_ZT_FORMAT_Z24S8,
                                     0,0,0,0,64U,16U,0,NULL,matchingPixels);
}

BOOLEAN NvxGspSubmitUserColorTargetClear(PVOID HwDeviceExtension,
    ULONG64 dstVa,ULONG width,ULONG height,ULONG tileMode,ULONG color,
    ULONG64 fenceValue,ULONG *matchingSamples)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    NVX_3D_COLOR_SURFACE_LAYOUT layout;
    ULONG offset=0,wait;
    if(matchingSamples) *matchingSamples=0;
    if(!dev||!dstVa||(dstVa&0xffffULL)||!fenceValue||
       fenceValue>0xffffffffULL||
       !Nvx3dComputeColorSurfaceLayout(width,height,&layout)||
       layout.TileMode!=tileMode) return FALSE;

    /* A uniform pixel value is invariant under the target's block-linear
       swizzle. Fill the complete padded allocation through the verified CE
       path instead of invoking C797 CLEAR_SURFACE on every glClear. Besides
       avoiding repeated large rasterizer clears, this removes the five
       per-clear sample readbacks previously used to validate that method. */
    for(wait=0;wait<20000;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10);
    }
    if(wait==20000) return FALSE;
    while(offset<layout.Bytes) {
        ULONG chunk=layout.Bytes-offset;
        if(chunk>0x01000000U) chunk=0x01000000U;
        chunk&=~3U;
        if(!chunk||!NvxGspSubmitFillLocked(dev,dstVa+offset,color,chunk)) {
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return FALSE;
        }
        offset+=chunk;
    }
    dev->Nvx3dCompletedFence=fenceValue;
    __sync_synchronize();
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return TRUE;
}

/* Translate the narrowly validated Nouveau/NVC0 clear packet into the
   miniport-owned C797 command stream. The user packet is never submitted to
   the hardware GPFIFO. */
BOOLEAN NvxGspSubmitNvc0ColorTargetClear(PVOID HwDeviceExtension,
    ULONG64 dstVa,ULONG width,ULONG height,ULONG tileMode,ULONG color,
    ULONG64 fenceValue)
{
    NVX_3D_COLOR_SURFACE_LAYOUT layout;
    if(!Nvx3dComputeColorSurfaceLayout(width,height,&layout) ||
       layout.TileMode!=tileMode || layout.Bytes>NVX_3D_MAX_BUFFER_BYTES)
        return FALSE;
    return NvxGspSubmitUserOperation(HwDeviceExtension,dstVa,0,color,
        fenceValue,FALSE,FALSE,0,NVX_3D_ZT_FORMAT_Z24S8,0,0,0,0,
        width,height,tileMode,NULL,NULL);
}

/* Submit the one narrowly validated NVC0 clear packet directly. The caller
 * has already matched its target address/layout and exact 28-dword method
 * profile against an owned BO. The kernel adds SET_OBJECT, idle, and release
 * semaphore methods; no caller-supplied method outside that profile reaches
 * the channel. */
static BOOLEAN NvxGspSubmitClientGrStream(PVOID HwDeviceExtension,
    ULONG64 clientToken,const uint32_t *nvc0Dwords,ULONG dwordCount,
    ULONG64 fenceValue);

BOOLEAN NvxGspSubmitNvc0NativeClear(PVOID HwDeviceExtension,ULONG64 clientToken,
    const uint32_t *nvc0Dwords,ULONG64 fenceValue)
{
    return NvxGspSubmitClientGrStream(HwDeviceExtension,clientToken,
        nvc0Dwords,NVX_3D_NVC0_CLEAR_DWORDS,fenceValue);
}

/* Bounded CLEAR_SURFACE of a 64x16 A8R8G8B8 block-linear target on the
   requesting client's own OpenRM channel. The kernel boot channel lives in
   another VA space, so it cannot address a session client's buffer. */
BOOLEAN NvxGspSubmitClientUserClear(PVOID HwDeviceExtension,ULONG64 clientToken,
    ULONG64 dstVa,ULONG bytes,ULONG color,ULONG64 fenceValue)
{
    return NvxGspSubmitClientColorTargetClear(HwDeviceExtension,clientToken,
        dstVa,bytes,64U,16U,0U,color,fenceValue);
}

BOOLEAN NvxGspSubmitClientColorTargetClear(PVOID HwDeviceExtension,
    ULONG64 clientToken,ULONG64 dstVa,ULONG bytes,ULONG width,ULONG height,
    ULONG tileMode,ULONG color,ULONG64 fenceValue)
{
    /* Same validated 28-dword stream as the NVC0_CLEAR ABI test packet:
       a fresh client channel has no color-target state, so set MEMORY
       (one-GOB block linear), THIRD_DIMENSION and ARRAY_PITCH explicitly. */
    uint32_t d[NVX_3D_NVC0_CLEAR_DWORDS];
    if(!dstVa||(dstVa&0xffffULL)||bytes<0x1000U||!width||!height||
       width>0x4000U||height>0x4000U||tileMode>0x70U) return FALSE;
    d[0]=Nvx3dNvc0SeqHeader(0x0d80U,4U);
    d[1]=NvxUnorm8ToFloatBits((color>>16)&0xffU);
    d[2]=NvxUnorm8ToFloatBits((color>>8)&0xffU);
    d[3]=NvxUnorm8ToFloatBits(color&0xffU);
    d[4]=NvxUnorm8ToFloatBits((color>>24)&0xffU);
    d[5]=Nvx3dNvc0SeqHeader(0x0ff4U,2U);d[6]=width<<16;d[7]=height<<16;
    d[8]=Nvx3dNvc0SeqHeader(0x0d6cU,2U);d[9]=width<<16;d[10]=height<<16;
    d[11]=Nvx3dNvc0SeqHeader(0x10f8U,1U);d[12]=0x10U;
    d[13]=Nvx3dNvc0SeqHeader(0x121cU,1U);d[14]=1U;
    d[15]=Nvx3dNvc0SeqHeader(0x0800U,9U);
    d[16]=(uint32_t)(dstVa>>32);d[17]=(uint32_t)dstVa;
    d[18]=width;d[19]=height;
    d[20]=0xcfU;          /* A8R8G8B8 */
    d[21]=tileMode;       /* block-linear block dimensions */
    d[22]=1U;d[23]=bytes/4U;d[24]=0U;
    d[25]=Nvx3dNvc0ImmediateHeader(0x15d0U,0U);
    d[26]=Nvx3dNvc0NonIncHeader(0x19d0U,1U);
    d[27]=0x3cU;          /* CLEAR_SURFACE RGBA, target 0 */
    return NvxGspSubmitClientGrStream(HwDeviceExtension,clientToken,d,
                                      NVX_3D_NVC0_CLEAR_DWORDS,fenceValue);
}

ULONG NvxGspCountUserClearPixels(const volatile UCHAR *bytes,ULONG color)
{
    ULONG i,matched=0;
    if(!bytes) return 0;
    for(i=0;i<1024U;i++)
        if(NvxGspReadBlockLinearPixel(bytes,i%64U,i/64U,64)==color) matched++;
    return matched;
}

static BOOLEAN NvxGspSubmitClientGrStream(PVOID HwDeviceExtension,
    ULONG64 clientToken,const uint32_t *nvc0Dwords,ULONG dwordCount,
    ULONG64 fenceValue)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    NV906F_CTRL_GET_MMU_FAULT_INFO_PARAMS faultInfo={0};
    NVX_GR_CLIENT_CHANNEL *channel=NULL;
    PUCHAR scratch;
    volatile ULONG *userd,*fence;
    volatile ULONG64 *fifo;
    PULONG push;
    ULONG n=0,i,put,wait,fenceSlot,semaphoreMethod,semaphoreRelease;
    ULONG waitForIdleMethod;
    ULONG64 retiredSlotFence;
    ULONG64 pushVa,fenceVa;
    ULONG runlistBase,channelId,submitToken;
    ULONG *pPut;

    if(!dev||!nvc0Dwords||!fenceValue||fenceValue>0xffffffffULL) {
        LogStr("NVX [NVC0-CLEAR]: invalid request fence=");
        LogHex(fenceValue);LogStr("\n");
        return FALSE;
    }

    for(wait=0;wait<20000;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10);
    }
    if(wait==20000) {
        LogStr("NVX [NVC0-CLEAR]: submit lock timed out.\n");
        return FALSE;
    }

    /* OpenRM submits through the channel owned by the requesting client.
       Never borrow another application's channel for a diagnostic clear. */
    if(clientToken)
        channel=NvxGspFindClientChannel(dev,clientToken);
    if(!channel||!channel->Ready||channel->Faulted||
       (channel->OpenRmObjects&&(!channel->UsermodeMapping||!channel->SubmitToken||
        !channel->UserdOffset||!channel->GpfifoEntries||
        channel->GpfifoEntries>(NVX_GR_CLIENT_BACKING_BYTES-0x9000U)/8U))) {
        LogStr("NVX [NVC0-CLEAR]: refusing non-owned channel token=");
        LogHex(clientToken);
        LogStr(channel?" not-ready\n":" no-channel\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    /* Legacy direct-GSP state only gates the legacy channel model. OpenRM
       client channels submit through their own USERD/doorbell (as the batch
       path does), so the hosted lifecycle must not require GspDmaVirtual. */
    if(!channel->Virtual||!channel->GpuVa||
       (!channel->OpenRmObjects&&(!dev->GspInitialized||
        dev->GspGraphicsDeviceFaulted||dev->GspMmuFaultQueued||
        !dev->GspDmaVirtual))) {
        LogStr("NVX [NVC0-CLEAR]: channel unavailable openRm=");
        LogHex(channel->OpenRmObjects);LogStr(" gspInit=");
        LogHex(dev->GspInitialized);LogStr(" deviceFault=");
        LogHex(dev->GspGraphicsDeviceFaulted);LogStr(" mmuFault=");
        LogHex(dev->GspMmuFaultQueued);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }

    if(!NvxGspGetGraphicsSemaphoreRelease(channel->ObjectClasses[0],
            &semaphoreMethod,&semaphoreRelease) ||
       !NvxGspGetGraphicsWaitForIdle(channel->ObjectClasses[0],
            &waitForIdleMethod)) {
        LogStr("NVX [NVC0-CLEAR]: unsupported OpenRM graphics class=");
        LogHex(channel->ObjectClasses[0]);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }

    fenceSlot=(ULONG)(fenceValue%NVX_3D_FENCE_TRACK_SLOTS);
    if(dev->Nvx3dFenceSequence[fenceSlot]==fenceValue) {
        LogStr("NVX [NVC0-CLEAR]: duplicate fence value=");
        LogHex(fenceValue);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    retiredSlotFence=dev->Nvx3dFenceSequence[fenceSlot];
    if(retiredSlotFence &&
       (retiredSlotFence>=fenceValue ||
        !NvxGspWaitUserFence(dev,retiredSlotFence,5000U))) {
        LogStr("NVX [NVC0-CLEAR]: refusing fence-slot reuse slot=");
        LogHex(fenceSlot);LogStr(" previous=");LogHex(retiredSlotFence);
        LogStr(" next=");LogHex(fenceValue);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }

    scratch=(PUCHAR)channel->Virtual;
    userd=(volatile ULONG *)((channel->OpenRmObjects&&channel->UserdMapping)?
        channel->UserdMapping:
        (scratch+(channel->OpenRmObjects?channel->UserdOffset:
                  NVX_GR_CLIENT_USERD_OFFSET)));
    fence=(volatile ULONG *)(scratch+0x5000+fenceSlot*sizeof(ULONG));
    fifo=(volatile ULONG64 *)(scratch+0x9000);
    push=(PULONG)(scratch+0xf000);
    pushVa=channel->GpuVa+0xf000;
    fenceVa=channel->GpuVa+0x5000+fenceSlot*sizeof(ULONG);
    runlistBase=channel->RunlistBase;
    channelId=channel->HardwareChannelId;
    submitToken=channel->SubmitToken;
    pPut=&channel->Put;

    fence[0]=0;
    __sync_synchronize();

#define NVX_NATIVE_INCR(_m,_c) \
    (push[n++]=(NVC56F_DMA_INCR_OPCODE_VALUE<<29)|((_c)<<16)|((_m)>>2))
    NVX_NATIVE_INCR(NVC56F_SET_OBJECT,1);
    push[n++]=channel->ObjectClasses[0];
    if(dwordCount+16U>NVX_3D_MAX_PUSH_DWORDS) {
        LogStr("NVX [NVC0-CLEAR]: stream too large.\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    for(i=0;i<dwordCount;i++)
        push[n++]=nvc0Dwords[i];
    NVX_NATIVE_INCR(waitForIdleMethod,1);
    push[n++]=0;
    NVX_NATIVE_INCR(semaphoreMethod,4);
    push[n++]=(ULONG)((fenceVa>>32)&0xffffffffU);
    push[n++]=(ULONG)(fenceVa&0xffffffffU);
    push[n++]=(ULONG)fenceValue;
    push[n++]=semaphoreRelease;
#undef NVX_NATIVE_INCR

    if(n>NVX_3D_MAX_PUSH_DWORDS) {
        LogStr("NVX [NVC0-CLEAR]: push too large.\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    put=(*pPut)%(channel->OpenRmObjects?channel->GpfifoEntries:512U);
    fifo[put]=(pushVa&0xfffffffcULL)|(((pushVa>>32)&0xffULL)<<32)|
              ((ULONG64)n<<42);
    __sync_synchronize();
    *pPut=(put+1U)%(channel->OpenRmObjects?channel->GpfifoEntries:512U);
    dev->Nvx3dLastFence=fenceValue;
    if(channel) channel->LastFence=fenceValue;
    dev->Nvx3dFenceOwner[fenceSlot]=clientToken;
    __sync_synchronize();
    dev->Nvx3dFenceSequence[fenceSlot]=fenceValue;
    userd[0x8c/4]=*pPut;
    __sync_synchronize();
    if(channel->OpenRmObjects) {
        volatile ULONG *doorbell;
        if(!channel->UsermodeMapping || !submitToken ||
           NVX_RM_USERMODE_DOORBELL_OFFSET>
               NVX_RM_USERMODE_BYTES-sizeof(ULONG)) {
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return FALSE;
        }
        doorbell=(volatile ULONG *)((PUCHAR)channel->UsermodeMapping+
            NVX_RM_USERMODE_DOORBELL_OFFSET);
        *doorbell=submitToken;
        NVX_DOORBELL_FLUSH(doorbell);
        __sync_synchronize();
    } else {
        if(nvx_openrm_kick(dev->Bar0MmioVirtual,dev->Bar0Length,
                runlistBase,channelId,submitToken)!=NV_OK) {
            channel->Faulted=TRUE;
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return FALSE;
        }
    }

    for(wait=0;wait<10000;wait++) {
        if(fence[0]==(ULONG)fenceValue) {
            __sync_synchronize();
            dev->Nvx3dCompletedFence=fenceValue;
            if(channel) {
                channel->CompletedFence=fenceValue;
                channel->CompletedBatches++;
            }
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return TRUE;
        }
        if((channel&&channel->Faulted)||dev->GspGraphicsChannelFaulted||dev->GspMmuFaultQueued)
            break;
        VideoPortStallExecution(100);
    }
    LogStr("NVX [NVC0-NATIVE]: validated clear stream did not complete; fence=");
    LogHex(fenceValue);LogStr(" observed=");LogHex(fence[0]);LogStr("\n");
    /* RC type 31 has appeared on both the boot and client channels after this
       stream. Ask OpenRM for the channel's latched VA/type before another
       request or teardown can consume the evidence. */
    {
        ULONG faultChanHandle=channel?channel->Channel:dev->GspGraphicsChannelHandle;
        if(faultChanHandle&&
           NvxGspControl(dev,faultChanHandle,
                         NV906F_CTRL_CMD_GET_MMU_FAULT_INFO,
                         &faultInfo,sizeof(faultInfo))) {
            const NV906F_CTRL_GET_MMU_FAULT_INFO_PARAMS *reply=
                (const NV906F_CTRL_GET_MMU_FAULT_INFO_PARAMS *)(dev->RpcRxRecord+104);
            LogStr("NVX [GR-FAULT]: GET_MMU_FAULT_INFO addr=");
            LogHex(((ULONG64)reply->addrHi<<32)|reply->addrLo);
            LogStr(" type=");LogHex(reply->faultType);
            LogStr(" shaderVA0=");LogHex(reply->shaderProgramVA[0]);
            LogStr("\n");
            if((((ULONG64)reply->addrHi<<32)|reply->addrLo)==0x10009000ULL&&
               dev->GspDmaVirtual) {
                PULONG64 tables=(PULONG64)((PUCHAR)dev->GspDmaVirtual+
                                           GSP_PAGE_TABLES_OFFSET);
                ULONG64 expected=(dev->GspDmaPhysical.QuadPart+
                                  GSP_SCRATCH_OFFSET+0x9000ULL);
                LogStr("NVX [GR-FAULT]: GPFIFO mapping PDE=");
                LogHex(tables[1536+128*2+1]);
                LogStr(" PTE=");LogHex(tables[2048+9]);
                LogStr(" expectedPhys=");LogHex(expected);
                LogStr(" dmaPhys=");LogHex(dev->GspDmaPhysical.QuadPart);
                LogStr(" scratchObj=");LogHex(dev->GspScratchMemoryHandle);
                LogStr(" vaSpace=");LogHex(dev->GspVaSpaceHandle);
                LogStr("\n");
            }
        } else {
            LogStr("NVX [GR-FAULT]: GET_MMU_FAULT_INFO unavailable after native clear timeout.\n");
        }
    }
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return FALSE;
}

static BOOLEAN NvxGspFindNvc0Draw(const uint32_t *dwords,ULONG dwordCount,
    ULONG *primitive,ULONG *vertexStart,ULONG *vertexCount)
{
    ULONG cursor=0,found=0;
    if(!dwords||!primitive||!vertexStart||!vertexCount) return FALSE;
    *primitive=0xffffffffU;*vertexStart=0xffffffffU;*vertexCount=0;
    while(cursor<dwordCount) {
        ULONG header=dwords[cursor],type=header&0xe0000000U;
        ULONG count,method,subchannel,j;
        if(type==0x80000000U) { cursor++;continue; }
        if(type!=0x20000000U&&type!=0x60000000U&&type!=0xa0000000U)
            break;
        count=(header>>16)&0x1fffU;
        method=(header&0x1fffU)<<2;
        subchannel=(header>>13)&7U;
        if(!count||count>dwordCount-cursor-1U) break;
        if(subchannel==0U) {
            for(j=0;j<count;j++) {
                ULONG current=method;
                if(type==0x20000000U) current+=j*4U;
                else if(type==0xa0000000U&&j) current+=4U;
                if(current==0x1618U) {
                    *primitive=dwords[cursor+1U+j];found=1U;
                } else if(current==0x0d74U) {
                    *vertexStart=dwords[cursor+1U+j];
                } else if(current==0x0d78U) {
                    *vertexCount=dwords[cursor+1U+j];
                }
            }
        }
        cursor+=count+1U;
    }
    return found?TRUE:FALSE;
}

BOOLEAN NvxGspSubmitNvc0Batch(PVOID HwDeviceExtension,ULONG64 clientToken,
    const uint32_t *nvc0Dwords,ULONG dwordCount,
    const NVX_3D_ALLOC_BUFFER *allocations,ULONG allocationCount,
    PVOID pushVirtual,ULONG64 pushGpuVa,ULONG pushBytes,ULONG64 *completedFence)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PUCHAR scratch;
    NVX_GR_CLIENT_CHANNEL *channel;
    ULONG64 fenceValue;
    volatile ULONG *userd,*fence;
    volatile ULONG64 *fifo;
    PULONG push;
    ULONG put,wait,lockPolls,tailCount=5U,pushBytesNeeded,totalDwords;
    ULONG semaphoreMethod,semaphoreRelease;
    ULONG64 fenceVa,pushVa,fifoEntry,submitStartTsc,submitCycles,copyStartTsc;
    ULONG fenceSlot;
    ULONG64 retiredSlotFence;
    BOOLEAN openRm;
    if(!dev||!nvc0Dwords||!dwordCount||dwordCount>NVX_3D_MAX_PUSH_DWORDS||
       (!allocations&&allocationCount)||
       !pushVirtual||!pushGpuVa||!pushBytes||
       !completedFence||
       dwordCount>(0xffffffffU/sizeof(ULONG))-tailCount)
        return FALSE;
    pushBytesNeeded=(dwordCount+tailCount)*sizeof(ULONG);
    if(pushBytesNeeded>pushBytes) return FALSE;
    for(wait=0;wait<20000U;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10U);
    }
    lockPolls=wait;
    if(wait==20000U) {
        LogStr("NVX [NVC0-BATCH]: submit lock timed out.\n");
        return FALSE;
    }
    channel=NvxGspFindClientChannel(dev,clientToken);
    if(!channel||!channel->Virtual||!channel->GpuVa||
       !channel->Ready||channel->Faulted||
       (!channel->OpenRmObjects&&(!dev->GspInitialized||
        dev->GspGraphicsDeviceFaulted||dev->GspMmuFaultQueued||
        !dev->GspDmaVirtual))||
       (channel->OpenRmObjects&&(!channel->UsermodeMapping||
        !channel->SubmitToken||!channel->UserdOffset||
        channel->UserdOffset>NVX_GR_CLIENT_BACKING_BYTES-
            NVX_RM_USERD_GP_PUT_OFFSET-sizeof(ULONG)||
        !channel->GpfifoEntries||
        channel->GpfifoEntries>(NVX_GR_CLIENT_BACKING_BYTES-0x9000U)/8U))||
       dev->Nvx3dLastFence>=0xffffffffULL) {
        LogStr("NVX [NVC0-BATCH]: channel unavailable ready=");
        LogHex(channel?channel->Ready:0U);LogStr(" faulted=");
        LogHex(channel?channel->Faulted:0U);LogStr(" deviceFault=");
        LogHex(dev->GspGraphicsDeviceFaulted);LogStr(" mmuFault=");
        LogHex(dev->GspMmuFaultQueued);
        if(channel) {
            LogStr(" openRm=");LogHex(channel->OpenRmObjects);
            LogStr(" um=");LogHex(channel->UsermodeMapping?1U:0U);
            LogStr(" tok=");LogHex(channel->SubmitToken);
            LogStr(" uoff=");LogHex(channel->UserdOffset);
            LogStr(" ent=");LogHex(channel->GpfifoEntries);
        }
        LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
    }
    openRm=channel->OpenRmObjects;
    if(openRm&&!Nvx3dValidateNvc0BoundSubchannels(
            (const uint8_t *)nvc0Dwords,dwordCount,channel->ClassIds)) {
        LogStr("NVX [NVC0-BATCH]: OpenRM batch targets an unbound subchannel.\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    /* The OpenRM channel and engine objects are allocated in the process RM
     * client and bound by classEngineID. The caller's stream has already
     * passed packet framing, object-binding, BO ownership, direct-address,
     * and relocation validation in HwStartIO; the OpenRM path additionally
     * checks that each subchannel has a bound object above. Submit through
     * the RM-owned USERD/doorbell path below, matching the upstream channel
     * client model instead of the legacy direct-runlist kick. */
    if(!NvxGspGetGraphicsSemaphoreRelease(channel->ObjectClasses[0],
            &semaphoreMethod,&semaphoreRelease)) {
        LogStr("NVX [NVC0-BATCH]: unsupported graphics class for fence release: ");
        LogHex(channel->ObjectClasses[0]);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
    }
    channel->PerfSubmitLockPolls+=lockPolls;
    fenceValue=dev->Nvx3dLastFence+1U;
    fenceSlot=(ULONG)(fenceValue%NVX_3D_FENCE_TRACK_SLOTS);
    /* Each OpenRM channel has its own semaphore storage. Never clear and
       reuse this ring slot while the previous owner's write is still in
       flight: a late write could otherwise satisfy the new fence value or
       retire buffers belonging to the wrong client. The global submit lock
       serializes slot reservation, while the GPU can retire the older batch
       independently during this bounded wait. */
    retiredSlotFence=dev->Nvx3dFenceSequence[fenceSlot];
    if(retiredSlotFence && retiredSlotFence!=fenceValue) {
        ULONG64 prevOwner=dev->Nvx3dFenceOwner[fenceSlot];
        NVX_GR_CLIENT_CHANNEL *prevChannel=NvxGspFindClientChannel(dev,prevOwner);
        /* Each channel writes fences into its own semaphore page, so a record
         * owned by another client cannot be corrupted by this submit; only
         * a same-channel reuse needs the retirement wait. */
        BOOLEAN prevDead=!prevChannel||!prevChannel->Virtual||prevChannel->Faulted||
                         prevOwner!=clientToken;
        if(prevDead) {
            dev->Nvx3dFenceOwner[fenceSlot]=0;
            dev->Nvx3dFenceSequence[fenceSlot]=0;
        } else if(retiredSlotFence>=fenceValue ||
                  !NvxGspWaitUserFence(dev,retiredSlotFence,5000U)) {
            LogStr("NVX [NVC0-BATCH]: refusing fence-slot reuse before retirement slot=");
            LogHex(fenceSlot);LogStr(" previous=");LogHex(retiredSlotFence);
            LogStr(" prevOwner=");LogHex(prevOwner);
            LogStr(" next=");LogHex(fenceValue);
            LogStr(" nextOwner=");LogHex(clientToken);LogStr("\n");
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return FALSE;
        }
    }
    channel->LastFence=fenceValue;
    *completedFence=fenceValue;

    submitStartTsc=NvxGspReadTsc();
#if NVX_TRACE_HOTPATH || NVX_CAPTURE_NVC0_BATCHES
    NvxGspCaptureNvc0Batch(dev,channel,nvc0Dwords,dwordCount,allocations,
                           allocationCount,pushGpuVa,fenceValue);
#else
    if((!openRm&&dev->GspGraphicsDeviceFaulted) || channel->Faulted) {
        NvxGspCaptureNvc0Batch(dev,channel,(const ULONG *)nvc0Dwords,dwordCount,allocations,
                               allocationCount,pushGpuVa,fenceValue);
    }
#endif

    /* Preserve each new client's first submission once, so a later fence
       timeout can identify whether the initial state batch or follow-up draw
       stopped progressing without enabling hot-path tracing every frame. */
    if(fenceValue==1ULL && !dev->Nvx3dFullCaptureFence &&
       dwordCount<=NVX_3D_MAX_PUSH_DWORDS) {
        dev->Nvx3dFullCaptureClientToken=channel->ClientToken;
        dev->Nvx3dFullCaptureFence=fenceValue;
        dev->Nvx3dFullCaptureDwordCount=dwordCount;
        VideoPortMoveMemory(dev->Nvx3dFullCaptureDwords,
                            (PVOID)nvc0Dwords,dwordCount*sizeof(ULONG));
    }

    scratch=(PUCHAR)channel->Virtual;
    userd=(volatile ULONG *)((openRm&&channel->UserdMapping)?
                             channel->UserdMapping:
                             (scratch+(openRm?channel->UserdOffset:
                                       NVX_GR_CLIENT_USERD_OFFSET)));
    fence=(volatile ULONG *)(scratch+0x5000+fenceSlot*sizeof(ULONG));
    /* OpenRM client channels place the GPFIFO at gpuVa + 0x9000, as
       described in NV_CHANNEL_ALLOC_PARAMS and initialized by queue verify.
       The device boot channel uses the separate base-offset layout. */
    fifo=(volatile ULONG64 *)(scratch+0x9000);
    push=(PULONG)pushVirtual;
    pushVa=pushGpuVa;
    fenceVa=channel->GpuVa+0x5000+fenceSlot*sizeof(ULONG);
    VideoPortZeroMemory((PVOID)fence,sizeof(ULONG));
    copyStartTsc=NvxGspReadTsc();
    VideoPortMoveMemory(push,(PVOID)nvc0Dwords,
                        dwordCount*sizeof(ULONG));
    __sync_synchronize();
    channel->PerfPushCopyCycles+=NvxGspReadTsc()-copyStartTsc;
    if(fenceValue<=4ULL) {
        LogStr("NVX [NVC0-TRACE]: fence=");LogHex(fenceValue);
        LogStr(" dwords=");LogHex(dwordCount);
        LogStr(" w0=");LogHex(dwordCount>0?push[0]:0);
        LogStr(" w1=");LogHex(dwordCount>1?push[1]:0);
        LogStr(" w2=");LogHex(dwordCount>2?push[2]:0);
        LogStr(" w3=");LogHex(dwordCount>3?push[3]:0);
        LogStr("\n");
    }
    /* The release is the per-batch completion point. Like Nouveau's normal
       pushbuf path, queue it and let fence waits/BO retirement observe it. */
    push[dwordCount+0]=(NVC56F_DMA_INCR_OPCODE_VALUE<<29)|(4U<<16)|
            (semaphoreMethod>>2);
    push[dwordCount+1]=(ULONG)(fenceVa>>32);
    push[dwordCount+2]=(ULONG)fenceVa;
    push[dwordCount+3]=(ULONG)fenceValue;
    push[dwordCount+4]=semaphoreRelease;
    totalDwords=dwordCount+tailCount;
    if(fenceValue==2ULL) {
        ULONG i,start=dwordCount>64U?dwordCount-64U:0U;
        LogStr("NVX [NVC0-SUBMIT-DIAG]: fence=");LogHex(fenceValue);
        LogStr(" inputVA=");LogHex((ULONG64)(ULONG_PTR)nvc0Dwords);
        LogStr(" pushCPU=");LogHex((ULONG64)(ULONG_PTR)push);
        LogStr(" pushVA=");LogHex(pushVa);LogStr(" pushBytes=");
        LogHex(pushBytes);LogStr(" dwords=");LogHex(dwordCount);
        LogStr(" total=");LogHex(totalDwords);LogStr(" put=");
        LogHex(channel->Put);LogStr(" userdOffset=");LogHex(channel->UserdOffset);
        LogStr(" entries=");LogHex(channel->GpfifoEntries);LogStr(" slot=");
        LogHex(channel->Put%(openRm?channel->GpfifoEntries:512U));
        LogStr("\nNVX [NVC0-SUBMIT-DIAG-TAIL]:\n");
        for(i=start;i<dwordCount;i++) {
            if((i-start)%8U==0U) LogStr("  ");
            NvxGspLogCaptureDword(push[i]);
            if((i-start)%8U==7U||i+1U==dwordCount) LogStr("\n");
        }
        {
            static const ULONG windowStarts[2]={0x080U,0x140U};
            ULONG wi,wj;
            for(wi=0;wi<2U;wi++) {
                ULONG windowStart=windowStarts[wi];
                ULONG windowEnd=windowStart+0xC0U;
                if(windowStart>=dwordCount) continue;
                if(windowEnd>dwordCount) windowEnd=dwordCount;
                LogStr("NVX [NVC0-SUBMIT-DIAG-WINDOW]: startDword=");
                LogHex(windowStart);LogStr(" center=");
                LogHex(windowEnd);LogStr(" words=");
                for(wj=windowStart;wj<windowEnd;wj++) {
                    if(((wj-windowStart)&7U)==0U) LogStr("\n  ");
                    NvxGspLogCaptureDword(push[wj]);
                }
                LogStr("\n");
            }
        }
        LogStr("NVX [NVC0-SUBMIT-DIAG-TAIL-END]\n");
    }
    for(ULONG flushOff=0;flushOff<totalDwords*sizeof(ULONG);flushOff+=64U)
        __asm__ __volatile__("clflush %0" : : "m"(*((PUCHAR)pushVirtual+flushOff)) : "memory");
    __sync_synchronize();

    if(openRm) {
        /* Never overwrite a GPFIFO entry the GPU has not fetched yet. */
        ULONG entries=channel->GpfifoEntries,spins=0;
        for(;;) {
            ULONG gpGet=userd[NVX_RM_USERD_GP_GET_OFFSET/4]%entries;
#ifdef NVX_OPENRM_OS_WIN98
            if(spins==0U&&(fenceValue&63ULL)==1ULL) {
                LogStr("NVX [NVC0-RING]: fence=");LogHex(fenceValue);
                LogStr(" put=");LogHex(channel->Put);LogStr(" gpGet=");LogHex(gpGet);
                LogStr(" f1=");LogHex(((volatile ULONG *)scratch)[0x5004/4]);
                LogStr(" ch=");LogHex(channel->Channel);LogStr("\n");
            }
#endif
            if(((channel->Put+1U)%entries)!=gpGet) break;
            if(spins++>=3000U) {
                LogStr("NVX [NVC0-BATCH]: GPFIFO ring full put=");
                LogHex(channel->Put);LogStr(" get=");LogHex(gpGet);LogStr("\n");
                __sync_lock_release(&NvxGrUserSubmitBusy);
                return FALSE;
            }
            VideoPortStallExecution(100U);
        }
    }
    put=channel->Put%(openRm?channel->GpfifoEntries:512U);
    fifoEntry=(pushVa&0xfffffffcULL)|(((pushVa>>32)&0xffULL)<<32)|
              ((ULONG64)totalDwords<<42);
    fifo[put]=fifoEntry;
#ifdef NVX_OPENRM_OS_WIN98
    {
        static ULONG submitLogN=0;
        if(submitLogN++<24U) {
            LogStr("NVX [NVC0-SUBMIT-SLOT]: ch=");LogHex(channel->Channel);
            LogStr(" put=");LogHex(put);LogStr(" fence=");LogHex(fenceValue);
            LogStr(" dwords=");LogHex(totalDwords);LogStr(" pushVa=");LogHex(pushVa);
            LogStr(" fifo=");LogHex((ULONG64)(ULONG_PTR)fifo);
            LogStr(" userd=");LogHex((ULONG64)(ULONG_PTR)userd);LogStr("\n");
        }
    }
#endif
    __sync_synchronize();
    channel->Put=(put+1U)%(openRm?channel->GpfifoEntries:512U);
    dev->Nvx3dLastFence=fenceValue;
    userd[NVX_RM_USERD_GP_PUT_OFFSET/4]=channel->Put;
    __sync_synchronize();
    if(openRm) {
        volatile ULONG *doorbell=(volatile ULONG *)
            ((PUCHAR)channel->UsermodeMapping+
             NVX_RM_USERMODE_DOORBELL_OFFSET);
        *doorbell=channel->SubmitToken;
        NVX_DOORBELL_FLUSH(doorbell);
        __sync_synchronize();
    } else {
        (void)nvx_openrm_kick(dev->Bar0MmioVirtual,dev->Bar0Length,
            channel->RunlistBase,channel->HardwareChannelId,
            channel->SubmitToken);
    }
    submitCycles=NvxGspReadTsc()-submitStartTsc;
    channel->PerfSubmitCycles+=submitCycles;
    if(channel->PerfSubmitMaxCycles<submitCycles)
        channel->PerfSubmitMaxCycles=submitCycles;
    dev->Nvx3dFenceOwner[fenceSlot]=clientToken;
    __sync_synchronize();
    dev->Nvx3dFenceSequence[fenceSlot]=fenceValue;
    NvxGspRecordNvc0BatchTiming(channel,dwordCount,0,0);
    if(channel->DrawTraceCount<4U) {
        ULONG primitive,vertexStart,vertexCount;
        if(NvxGspFindNvc0Draw(nvc0Dwords,dwordCount,&primitive,
                              &vertexStart,&vertexCount)) {
            LogStr("NVX [NVC0-DRAW]: token=");LogHex(clientToken);
            LogStr(" channel=");LogHex(channel->Channel);
            LogStr(" queued index=");LogHex(channel->DrawTraceCount++);
            LogStr(" sourceVA=");LogHex(pushGpuVa);
            LogStr(" dwords=");LogHex(dwordCount);
            LogStr(" primitive=");LogHex(primitive);
            LogStr(" start=");LogHex(vertexStart);
            LogStr(" count=");LogHex(vertexCount);
            LogStr(" fence=");LogHex(fenceValue);LogStr("\n");
        }
    }
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return TRUE;

}

/* NVK-style raw submit (NVX_3D_FEATURE_NVK_EXEC, IOCTL_NVX_3D_NVK_EXEC).
 *
 * Unlike NvxGspSubmitNvc0Batch() the pushbuffers already live in the client's
 * own GPU VA space; nothing is copied, relocated or method-validated here.
 * Each entry becomes one GPFIFO entry. The miniport appends one kernel-owned
 * tail push (SET_OBJECT for subchannel 0 + the same per-batch semaphore
 * release the NVC0 path uses) so that fences reuse the existing owner/slot
 * tracking and NvxGspWaitUserFence().
 *
 * Contract with the client (NVK):
 *  - its pushbuffers must bind the 3D object on subchannel 0 using the
 *    class-engine ID from the channel lease (the miniport only rewrites
 *    SET_OBJECT for the validated NVC0 path), and
 *  - it must not rely on subchannel 0 staying bound to anything else after an
 *    exec, because the tail re-binds the 3D object there.
 *
 * Tail pushes live in the channel backing at NVX_NVK_TAIL_OFFSET, one 32-byte
 * slot per GPFIFO index, so a slot is never rewritten before the GPU has
 * fetched the GPFIFO entry that points at it (ring-full check below).
 *
 * TODO(hw): untested on hardware. Open points: (1) the 0xa000..0xe000 backing
 * range is unused on OpenRM client channels by inspection of
 * NvxGrOpenRmChannelBacking(), not by measurement; (2) PB prefetch behaviour
 * of the NO_PREFETCH flag (mapped to GP_ENTRY1_SYNC_WAIT as nouveau does);
 * (3) confirm the client channel's VA space is private to the RM client so
 * unvalidated pushes cannot reach other clients' memory. */
#define NVX_NVK_TAIL_OFFSET     0xa000U
#define NVX_NVK_TAIL_SLOT_BYTES 32U
#define NVX_NVK_TAIL_SLOTS      512U
#define NVX_NVK_TAIL_DWORDS     7U

BOOLEAN NvxGspSubmitNvkExec(PVOID HwDeviceExtension,ULONG64 clientToken,
    const NVX_3D_NVK_EXEC_ENTRY *entries,ULONG count,ULONG64 *completedFence)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    NVX_GR_CLIENT_CHANNEL *channel;
    ULONG64 fenceValue,fenceVa,tailVa;
    volatile ULONG *userd,*fence;
    volatile ULONG64 *fifo;
    volatile ULONG *doorbell;
    PULONG tail;
    PUCHAR scratch;
    ULONG wait,put,entriesTotal,tailSlot,fenceSlot,i,spins;
    ULONG64 retiredSlotFence;
    if(!dev||!clientToken||!entries||!count||!completedFence||
       !Nvx3dValidateNvkExecEntries(entries,count))
        return FALSE;
    for(wait=0;wait<20000U;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10U);
    }
    if(wait==20000U) {
        LogStr("NVX [NVK-EXEC]: submit lock timed out.\n");
        return FALSE;
    }
    channel=NvxGspFindClientChannel(dev,clientToken);
    if(!channel||!channel->Virtual||!channel->GpuVa||!channel->Ready||
       channel->Faulted||!channel->OpenRmObjects||!channel->UsermodeMapping||
       !channel->SubmitToken||!channel->UserdOffset||
       channel->UserdOffset>NVX_GR_CLIENT_BACKING_BYTES-
           NVX_RM_USERD_GP_PUT_OFFSET-sizeof(ULONG)||
       !channel->GpfifoEntries||channel->GpfifoEntries>NVX_NVK_TAIL_SLOTS||
       count+1U>=channel->GpfifoEntries||!channel->ClassIds[0]||
       dev->Nvx3dLastFence>=0xffffffffULL) {
        LogStr("NVX [NVK-EXEC]: channel unavailable ready=");
        LogHex(channel?channel->Ready:0U);LogStr(" faulted=");
        LogHex(channel?channel->Faulted:0U);LogStr(" openRm=");
        LogHex(channel?channel->OpenRmObjects:0U);LogStr(" entries=");
        LogHex(channel?channel->GpfifoEntries:0U);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);return FALSE;
    }
    fenceValue=dev->Nvx3dLastFence+1U;
    fenceSlot=(ULONG)(fenceValue%NVX_3D_FENCE_TRACK_SLOTS);
    /* Same fence-slot retirement rule as the NVC0 path: never recycle a slot
       whose previous semaphore write may still be in flight. */
    retiredSlotFence=dev->Nvx3dFenceSequence[fenceSlot];
    if(retiredSlotFence&&retiredSlotFence!=fenceValue) {
        ULONG64 prevOwner=dev->Nvx3dFenceOwner[fenceSlot];
        NVX_GR_CLIENT_CHANNEL *prevChannel=NvxGspFindClientChannel(dev,prevOwner);
        BOOLEAN prevDead=!prevChannel||!prevChannel->Virtual||
                         prevChannel->Faulted||prevOwner!=clientToken;
        if(prevDead) {
            dev->Nvx3dFenceOwner[fenceSlot]=0;
            dev->Nvx3dFenceSequence[fenceSlot]=0;
        } else if(retiredSlotFence>=fenceValue||
                  !NvxGspWaitUserFence(dev,retiredSlotFence,5000U)) {
            LogStr("NVX [NVK-EXEC]: refusing fence-slot reuse before retirement\n");
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return FALSE;
        }
    }
    scratch=(PUCHAR)channel->Virtual;
    userd=(volatile ULONG *)(channel->UserdMapping?channel->UserdMapping:
                             (scratch+channel->UserdOffset));
    fence=(volatile ULONG *)(scratch+0x5000+fenceSlot*sizeof(ULONG));
    fifo=(volatile ULONG64 *)(scratch+0x9000);
    fenceVa=channel->GpuVa+0x5000+fenceSlot*sizeof(ULONG);
    entriesTotal=channel->GpfifoEntries;
    /* The client entries plus the tail must fit without passing GP_GET. */
    for(spins=0;;spins++) {
        ULONG gpGet=userd[NVX_RM_USERD_GP_GET_OFFSET/4]%entriesTotal;
        ULONG freeSlots=(gpGet+entriesTotal-(channel->Put%entriesTotal)-1U)%
                        entriesTotal;
        if(freeSlots>=count+1U) break;
        if(spins>=3000U) {
            LogStr("NVX [NVK-EXEC]: GPFIFO ring full put=");
            LogHex(channel->Put);LogStr(" get=");LogHex(gpGet);LogStr("\n");
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return FALSE;
        }
        VideoPortStallExecution(100U);
    }
    put=channel->Put%entriesTotal;
    tailSlot=(put+count)%entriesTotal;
    tail=(PULONG)(scratch+NVX_NVK_TAIL_OFFSET+
                  tailSlot*NVX_NVK_TAIL_SLOT_BYTES);
    tailVa=channel->GpuVa+NVX_NVK_TAIL_OFFSET+
           (ULONG64)tailSlot*NVX_NVK_TAIL_SLOT_BYTES;
    VideoPortZeroMemory((PVOID)fence,sizeof(ULONG));
    /* Release the fence the way nouveau does on Linux: a host (channel)
     * semaphore with wait-for-idle, so copy and compute work is complete too,
     * not only the 3D pipeline. */
    tail[0]=(NVC56F_DMA_INCR_OPCODE_VALUE<<29)|(5U<<16)|(NVC56F_SEM_ADDR_LO>>2);
    tail[1]=(ULONG)fenceVa;
    tail[2]=(ULONG)(fenceVa>>32);
    tail[3]=(ULONG)fenceValue;
    tail[4]=0;
    tail[5]=DRF_DEF(C56F,_SEM_EXECUTE,_OPERATION,_RELEASE)|
            DRF_DEF(C56F,_SEM_EXECUTE,_RELEASE_WFI,_EN)|
            DRF_DEF(C56F,_SEM_EXECUTE,_PAYLOAD_SIZE,_32BIT);
    tail[6]=0;
    tail[7]=0;
    for(i=0;i<NVX_NVK_TAIL_SLOT_BYTES;i+=32U)
        __asm__ __volatile__("clflush %0" : : "m"(*((PUCHAR)tail+i)) : "memory");
    __sync_synchronize();
    for(i=0;i<count;i++)
        fifo[(put+i)%entriesTotal]=Nvx3dNvkGpEntry(entries[i].GpuVa,
            entries[i].Bytes/4U,
            (entries[i].Flags&NVX_3D_NVK_ENTRY_NO_PREFETCH)!=0);
    fifo[tailSlot]=Nvx3dNvkGpEntry(tailVa,NVX_NVK_TAIL_DWORDS,0);
    __sync_synchronize();
    channel->LastFence=fenceValue;
    *completedFence=fenceValue;
    channel->Put=(put+count+1U)%entriesTotal;
    dev->Nvx3dLastFence=fenceValue;
    userd[NVX_RM_USERD_GP_PUT_OFFSET/4]=channel->Put;
    __sync_synchronize();
    doorbell=(volatile ULONG *)((PUCHAR)channel->UsermodeMapping+
                                NVX_RM_USERMODE_DOORBELL_OFFSET);
    *doorbell=channel->SubmitToken;
    NVX_DOORBELL_FLUSH(doorbell);
    __sync_synchronize();
    dev->Nvx3dFenceOwner[fenceSlot]=clientToken;
    __sync_synchronize();
    dev->Nvx3dFenceSequence[fenceSlot]=fenceValue;
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return TRUE;
}

BOOLEAN NvxGspSubmitUserColorTargetTriangles(PVOID HwDeviceExtension,
    ULONG64 dstVa,ULONG width,ULONG height,ULONG tileMode,ULONG64 vertexVa,
    ULONG vertexCount,ULONG color,ULONG64 fenceValue,BOOLEAN verifyFullTarget)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PUCHAR scratch;
    volatile ULONG *readback;
    static const ULONG sampleXY[5][2]={{0,0},{1,0},{0,1},
        {0xffffffffU,0xffffffffU},{0xfffffffeU,0xfffffffeU}};
    ULONG i,offset,pixel;
    if(!vertexVa||vertexCount<3U||vertexCount>NVX_3D_MAX_BATCH_VERTICES||
       vertexCount%3U) return FALSE;
    if(!NvxGspSubmitUserOperation(HwDeviceExtension,dstVa,0,0,
        fenceValue,TRUE,TRUE,0,NVX_3D_ZT_FORMAT_Z24S8,0,vertexVa,
        vertexCount,color,width,height,tileMode,NULL,NULL)) return FALSE;
    if(!verifyFullTarget) return TRUE;
    if(!dev||!dev->GspDmaVirtual) return FALSE;
    scratch=(PUCHAR)dev->GspDmaVirtual+GSP_SCRATCH_OFFSET;
    readback=(volatile ULONG *)(scratch+0xe000);
    for(i=0;i<5;i++) {
        ULONG x=sampleXY[i][0],y=sampleXY[i][1];
        if(i>=3) {
            x=width>(i==3?1U:2U)?width-(i==3?1U:2U):0;
            y=height>(i==3?1U:2U)?height-(i==3?1U:2U):0;
        }
        offset=Nvx3dTuringColorPixelOffset(x,y,width,tileMode);
        VideoPortZeroMemory((PVOID)readback,4);
        if(!NvxGspSubmitCopy2D(dev,dev->GspScratchGpuVa+0xe000,
                               dstVa+offset,4,4,4,1)) {
            LogStr("NVX [3D-SURFACE-DRAW]: sample copy failed.\n");
            return FALSE;
        }
        pixel=readback[0];
        if((pixel&0x00ffffffU)!=(color&0x00ffffffU)) {
            LogStr("NVX [3D-SURFACE-DRAW]: pixel mismatch x=");LogHex(x);
            LogStr(" y=");LogHex(y);LogStr(" expected=");
            LogHex(color&0x00ffffffU);LogStr(" actual=");
            LogHex(pixel);LogStr("\n");
            return FALSE;
        }
    }
    LogStr("NVX [3D-SURFACE-DRAW]: Turing target pixel samples verified.\n");
    return TRUE;
}

BOOLEAN NvxGspSubmitUserColorTargetDepthClear(PVOID HwDeviceExtension,
    ULONG64 depthVa,ULONG bytes,ULONG64 fenceValue)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    ULONG offset=0;
    if(!dev||!depthVa||(depthVa&0xffffULL)||!bytes||(bytes&3U)||
       !fenceValue||fenceValue>0xffffffffULL) return FALSE;
    while(offset<bytes) {
        ULONG chunk=bytes-offset;
        if(chunk>0x01000000U) chunk=0x01000000U;
        chunk&=~3U;
        if(!chunk||!NvxGspSubmitFill(dev,depthVa+offset,0x3f800000U,chunk))
            return FALSE;
        offset+=chunk;
    }
    dev->Nvx3dCompletedFence=fenceValue;
    __sync_synchronize();
    return TRUE;
}

BOOLEAN NvxGspSubmitUserColorTargetDepthTriangles(PVOID HwDeviceExtension,
    ULONG64 dstVa,ULONG width,ULONG height,ULONG tileMode,ULONG64 depthVa,
    ULONG depthPitchBytes,ULONG64 vertexVa,ULONG vertexCount,ULONG color,
    ULONG depthMode,ULONG64 fenceValue)
{
    if(!vertexVa||vertexCount<3U||vertexCount>NVX_3D_MAX_BATCH_VERTICES||
       vertexCount%3U||!depthVa||!depthPitchBytes||
       (depthMode!=2U&&depthMode!=3U&&depthMode!=5U)) return FALSE;
    return NvxGspSubmitUserOperation(HwDeviceExtension,dstVa,depthVa,0,
        fenceValue,TRUE,TRUE,depthMode,NVX_3D_ZT_FORMAT_ZF32,depthPitchBytes,
        vertexVa,vertexCount,color,width,height,tileMode,NULL,NULL);
}

BOOLEAN NvxGspSubmitUserTriangle(PVOID HwDeviceExtension,ULONG64 dstVa,
                                 ULONG64 fenceValue,ULONG *greenPixels,
                                 ULONG *whitePixels)
{
    return NvxGspSubmitUserOperation(HwDeviceExtension,dstVa,0,0,fenceValue,
                                     TRUE,FALSE,0,NVX_3D_ZT_FORMAT_Z24S8,
                                     0,0,3U,0xff00ff00U,64U,16U,0,
                                     greenPixels,whitePixels);
}

BOOLEAN NvxGspSubmitUserTriangleBuffer(PVOID HwDeviceExtension,ULONG64 dstVa,
    ULONG64 depthVa,ULONG64 vertexVa,ULONG color,ULONG vertexCount,
    BOOLEAN preserveTarget,BOOLEAN depthTest,
    ULONG depthFormat,
    ULONG64 fenceValue,
    ULONG *drawPixels,
    ULONG *whitePixels)
{
    if(!vertexVa) return FALSE;
    return NvxGspSubmitUserOperation(HwDeviceExtension,dstVa,depthVa,0,fenceValue,
                                     TRUE,preserveTarget,depthTest?5:0,depthFormat,0,
                                     vertexVa,depthTest?3U:vertexCount,color,
                                     64U,16U,0,drawPixels,whitePixels);
}

BOOLEAN NvxGspSubmitUserDepthClear(PVOID HwDeviceExtension,ULONG64 depthVa,
                                   BOOLEAN zf32,ULONG64 fenceValue)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PUCHAR scratch;
    volatile ULONG *depthInit;
    volatile ULONG *depthReadback;
    ULONG wait,i,mismatches=0;
    if(!dev||!fenceValue||fenceValue>0xffffffffULL||(depthVa&0xffffULL)||
       !dev->GspDmaVirtual||!dev->GspCopyVerified||dev->GspChannelFaulted||
       dev->GspGraphicsChannelFaulted||dev->GspMmuFaultQueued) return FALSE;
    for(wait=0;wait<20000;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10);
    }
    if(wait==20000) return FALSE;
    scratch=(PUCHAR)dev->GspDmaVirtual+GSP_SCRATCH_OFFSET;
    depthInit=(volatile ULONG *)(scratch+0xe000);
    depthReadback=(volatile ULONG *)(scratch+0x6000);
    /* Stencil is disabled by the bounded probe, so initialize the complete
       64x16 zeta surface with CE rather than using the C797 clear method. */
    for(i=0;i<NVX_3D_READBACK_PIXELS;i++)
        depthInit[i]=zf32?0x3f800000U:0xffffffffU;
    __sync_synchronize();
    if(!NvxGspSubmitCopy2DLocked(dev,
            depthVa,
            dev->GspScratchGpuVa+0xe000,256,256,256,16)) {
        LogStr("NVX [3D-DEPTH]: clear upload CE copy failed.");
        LogStr(" depth=");LogHex(depthVa);LogStr(" fence=");LogHex(fenceValue);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    VideoPortZeroMemory((PVOID)depthReadback,4096);
    if(!NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0x6000,
            depthVa,256,256,256,16)) {
        LogStr("NVX [3D-DEPTH]: clear readback CE copy failed.");
        LogStr(" depth=");LogHex(depthVa);LogStr(" fence=");LogHex(fenceValue);LogStr("\n");
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    for(i=0;i<NVX_3D_READBACK_PIXELS;i++)
        if(depthReadback[i]!=(zf32?0x3f800000U:0xffffffffU)) mismatches++;
    LogStr("NVX [3D-DEPTH]: direct-page clear readback mismatches=");LogHex(mismatches);
    LogStr(" sample=");LogHex(depthReadback[0]);LogStr("\n");
    if(mismatches) {
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    __sync_synchronize();
    dev->Nvx3dCompletedFence=fenceValue;
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return TRUE;
}


BOOLEAN NvxGspReadUserSurface(PVOID HwDeviceExtension,ULONG64 srcVa,
                              PULONG output,ULONG outputPixels)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PUCHAR scratch;
    volatile ULONG *readback;
    ULONG wait,x,y;

    if(!dev||!output||outputPixels!=NVX_3D_READBACK_PIXELS||
       !dev->GspInitialized||!dev->GspGraphicsChannelReady||
       dev->GspGraphicsChannelFaulted||dev->GspMmuFaultQueued||
       !dev->GspDmaVirtual||!dev->GspScratchGpuVa||
       (srcVa&0xffffULL)) return FALSE;
    for(wait=0;wait<20000;wait++) {
        if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
        VideoPortStallExecution(10);
    }
    if(wait==20000) return FALSE;

    scratch=(PUCHAR)dev->GspDmaVirtual+GSP_SCRATCH_OFFSET;
    readback=(volatile ULONG *)(scratch+0xe000);
    VideoPortZeroMemory((PVOID)readback,NVX_3D_READBACK_BYTES);
    if(!NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0xe000,srcVa,
                           256,256,256,16)) {
        __sync_lock_release(&NvxGrUserSubmitBusy);
        return FALSE;
    }
    __sync_synchronize();
    for(y=0;y<NVX_3D_TRIANGLE_HEIGHT;y++) {
        for(x=0;x<NVX_3D_TRIANGLE_WIDTH;x++) {
            output[y*NVX_3D_TRIANGLE_WIDTH+x]=
                NvxGspReadBlockLinearPixel((volatile UCHAR *)readback,
                                            x,y,NVX_3D_TRIANGLE_WIDTH);
        }
    }
    __sync_lock_release(&NvxGrUserSubmitBusy);
    return TRUE;
}

static BOOLEAN NvxGspUserAllocationContains(PNVX_DEVICE_EXTENSION dev,
                                            ULONG64 gpuVa,ULONG bytes,
                                            BOOLEAN gartOnly)
{
    ULONG i;
    if(!dev||!gpuVa||!bytes||gpuVa>~0ULL-bytes) return FALSE;
    for(i=0;i<NVX_3D_USER_BUFFER_SLOTS;i++) {
        const NVX_3D_USER_BUFFER_ENTRY *entry=&dev->Nvx3dBuffers[i];
        BOOLEAN gart=(entry->Usage&NVX_3D_USAGE_GART_BUFFER)!=0;
        if(!entry->Id||!entry->Busy||(gartOnly&&!gart)||
           (gart&&(!entry->SystemVirtual||!entry->GartPageCount))||
           gpuVa<entry->GpuVa||entry->GpuVa>~0ULL-entry->Bytes||
           gpuVa+bytes>entry->GpuVa+entry->Bytes)
            continue;
        return TRUE;
    }
    return FALSE;
}

#define NVX_GSP_READ_SCRATCH_BYTES 0x1000U

/* Read one dword-aligned raw BO range through the CE. The 4 KiB staging
   window is private miniport DMA memory; caller pointers are never mapped
   into the GPU address space. Larger BO maps must be assembled in chunks. */
BOOLEAN NvxGspReadUserBuffer(PVOID HwDeviceExtension,ULONG64 srcVa,
                             PVOID output,ULONG bytes)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    PUCHAR scratch;
    ULONG wait;
    ULONG remaining, offset;

    if(!dev||!output||!bytes||bytes>NVX_3D_MAX_DOWNLOAD_BYTES||
       (bytes&3U)||(srcVa&3ULL)||
       !dev->GspInitialized||!dev->GspCopyVerified||
       dev->GspChannelFaulted||dev->GspMmuFaultQueued||
       !dev->GspDmaVirtual||!dev->GspScratchGpuVa)
        return FALSE;
    if(!NvxGspUserAllocationContains(dev,srcVa,bytes,FALSE))
        return FALSE;

    scratch=(PUCHAR)dev->GspDmaVirtual+GSP_SCRATCH_OFFSET+0xe000;
    remaining=bytes;
    offset=0;

    while(remaining>0) {
        ULONG chunk=(remaining>NVX_GSP_READ_SCRATCH_BYTES)?
                     NVX_GSP_READ_SCRATCH_BYTES:remaining;

        for(wait=0;wait<20000;wait++) {
            if(!__sync_lock_test_and_set(&NvxGrUserSubmitBusy,1)) break;
            VideoPortStallExecution(10);
        }
        if(wait==20000) return FALSE;

        VideoPortZeroMemory(scratch,NVX_GSP_READ_SCRATCH_BYTES);
        if(!NvxGspSubmitCopy2DLocked(dev,dev->GspScratchGpuVa+0xe000,
                                     srcVa+offset,chunk,chunk,chunk,1U)) {
            __sync_lock_release(&NvxGrUserSubmitBusy);
            return FALSE;
        }
        __sync_synchronize();
        VideoPortMoveMemory((PUCHAR)output+offset,scratch,chunk);
        __sync_lock_release(&NvxGrUserSubmitBusy);

        offset+=chunk;
        remaining-=chunk;
    }
    return TRUE;
}

BOOLEAN NvxGspWaitUserFence(PVOID HwDeviceExtension,ULONG64 fenceValue,
                            ULONG timeoutMs)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)HwDeviceExtension;
    NVX_GR_CLIENT_CHANNEL *ownerChannel=NULL;
    ULONG64 ownerToken=0;
    ULONG fenceSlot,waitPolls=0;
    ULONG elapsed=0;
#ifdef NVX_OPENRM_OS_WIN98
    /* Win98 cannot schedule while this ring-0 busy-wait runs; a stalled
     * fence otherwise freezes the whole OS for minutes. */
    if(timeoutMs>5000U) timeoutMs=5000U;
#endif
    if(!dev||!fenceValue||fenceValue>dev->Nvx3dLastFence||timeoutMs>30000)
        return FALSE;
    fenceSlot=(ULONG)(fenceValue%NVX_3D_FENCE_TRACK_SLOTS);
    if(dev->Nvx3dFenceSequence[fenceSlot]==fenceValue) {
        ownerToken=dev->Nvx3dFenceOwner[fenceSlot];
        ownerChannel=NvxGspFindClientChannel(dev,ownerToken);
        if(!ownerChannel) return FALSE;
        /* A torn-down OpenRM channel no longer executes its queued work and
         * its fence page may already be freed: its fences can never retire,
         * so let buffer teardown proceed instead of reading freed memory. */
        if(!ownerChannel->Virtual)
            return ownerChannel->Abandoned||
                   (!ownerChannel->OpenRmObjects&&!ownerChannel->Channel&&
                    !ownerChannel->Ready);
        if(timeoutMs) ownerChannel->PerfFenceWaitCalls++;
    } else {
        /* A device-wide completion maximum cannot prove this fence's
           channel completed. If its ownership record is gone or overwritten,
           fail closed instead of acknowledging another channel's work. */
        return FALSE;
    }
    /* Timeout zero is a completion query (e.g. CPU_PREP_NOWAIT).
       Check hardware fence directly once and return immediately without stalling. */
    if(!timeoutMs) {
        if(ownerChannel) {
            volatile ULONG *fence=(volatile ULONG *)
                ((PUCHAR)ownerChannel->Virtual+0x5000+
                 fenceSlot*sizeof(ULONG));
            if(fence[0]>=(ULONG)fenceValue) {
                __sync_synchronize();
                if(ownerChannel->CompletedFence<fenceValue) {
                    ownerChannel->CompletedFence=fenceValue;
                    ownerChannel->CompletedBatches++;
                }
                if(dev->Nvx3dCompletedFence<fenceValue)
                    dev->Nvx3dCompletedFence=fenceValue;
                return TRUE;
            }
        }
        /* Private channels complete independently. A newer fence retired on
         * another channel cannot satisfy this channel's completion query. */
        if(ownerChannel) return FALSE;
        return dev->Nvx3dCompletedFence>=fenceValue;
    }
    while(elapsed<=timeoutMs) {
        if(ownerChannel) {
            volatile ULONG *fence=(volatile ULONG *)
                ((PUCHAR)ownerChannel->Virtual+0x5000+
                 fenceSlot*sizeof(ULONG));
            if(fence[0]>=(ULONG)fenceValue) {
                __sync_synchronize();
                if(ownerChannel->CompletedFence<fenceValue) {
                    ownerChannel->CompletedFence=fenceValue;
                    ownerChannel->CompletedBatches++;
                }
                if(dev->Nvx3dCompletedFence<fenceValue)
                    dev->Nvx3dCompletedFence=fenceValue;
                return TRUE;
            }
            if(ownerChannel->Faulted) return FALSE;
        } else {
            for(ULONG i=0;i<NVX_3D_CLIENT_SESSION_SLOTS;i++) {
                NVX_GR_CLIENT_CHANNEL *c=&dev->Nvx3dClientSessions[i].Graphics;
                if(c->ClientToken&&c->Faulted&&c->LastFence==fenceValue)
                    return FALSE;
            }
            if(dev->Nvx3dCompletedFence>=fenceValue) return TRUE;
        }
        if((!ownerChannel||!ownerChannel->OpenRmObjects)&&
           (dev->GspGraphicsChannelFaulted||dev->GspMmuFaultQueued))
            return FALSE;
        if(elapsed>=timeoutMs) break;
        if(waitPolls<200) {
            /* Sub-millisecond spin: fast CPU pause spin to signal quick GPU completions without ACPI timer VM-exits */
            for (int p = 0; p < 100; p++) {
                __asm__ __volatile__("pause");
            }
        } else if(waitPolls<280) {
            /* Fast backoff: pause spin before falling back to full millisecond stalls */
            for (int p = 0; p < 500; p++) {
                __asm__ __volatile__("pause");
            }
        } else {
            VideoPortStallExecution(1000);
            elapsed++;
        }
        waitPolls++;
        if(ownerChannel) {
            ownerChannel->PerfFenceWaitPolls++;
            if(ownerChannel->PerfFenceWaitMaxPolls<waitPolls)
                ownerChannel->PerfFenceWaitMaxPolls=waitPolls;
        }
    }
    if(timeoutMs>=5000U&&ownerChannel&&!ownerChannel->Faulted) {
        NV906F_CTRL_GET_MMU_FAULT_INFO_PARAMS faultInfo={0};
        ownerChannel->Faulted=TRUE;
        LogStr("NVX [NVC0-FENCE]: completion timeout fence=");
        LogHex(fenceValue);LogStr(" channel=");LogHex(ownerChannel->Channel);
        LogStr(" observed=");
        LogHex(((volatile ULONG *)((PUCHAR)ownerChannel->Virtual+0x5000+
            fenceSlot*sizeof(ULONG)))[0]);
        if(ownerChannel->OpenRmObjects&&(ownerChannel->UserdMapping||ownerChannel->Virtual)) {
            volatile ULONG *u=(volatile ULONG *)(ownerChannel->UserdMapping?
                ownerChannel->UserdMapping:
                ((PUCHAR)ownerChannel->Virtual+ownerChannel->UserdOffset));
            LogStr(" gpGet=");LogHex(u[NVX_RM_USERD_GP_GET_OFFSET/4]);
            LogStr(" gpPut=");LogHex(ownerChannel->Put);
        }
        LogStr("\n");
        if(ownerChannel->OpenRmObjects) {
            NVB06F_CTRL_GET_CHANNEL_HW_STATE_PARAMS hwState={0};
            volatile ULONG *fences=(volatile ULONG *)((PUCHAR)ownerChannel->Virtual+0x5000);
#ifdef NVX_OPENRM_OS_WIN98
            {
                ULONG i,nz=0,firstNz=0xFFFFFFFFUL,lastNz=0,firstMatch=0xFFFFFFFFUL;
                for(i=0;i<NVX_3D_FENCE_TRACK_SLOTS;i++) {
                    if(fences[i]) {
                        nz++;if(firstNz==0xFFFFFFFFUL)firstNz=i;lastNz=i;
                        if(fences[i]==i&&firstMatch==0xFFFFFFFFUL)firstMatch=i;
                    }
                }
                LogStr("NVX [NVC0-FENCE-SCAN]: nonzero=");LogHex(nz);
                LogStr(" first=");LogHex(firstNz);LogStr(" last=");LogHex(lastNz);
                LogStr(" firstExact=");LogHex(firstMatch);
                LogStr(" lastFence=");LogHex(dev->Nvx3dLastFence);LogStr("\n");
            }
#endif
            LogStr("NVX [NVC0-FENCE-SLOTS]: f1=");LogHex(fences[1]);
            LogStr(" f2=");LogHex(fences[2]);
            LogStr(" f3=");LogHex(fences[3]);
            LogStr(" f4=");LogHex(fences[4]);
            LogStr(" f250=");LogHex(((volatile ULONG *)((PUCHAR)ownerChannel->Virtual+0x5F00U))[0]);
            LogStr(" f251=");LogHex(((volatile ULONG *)((PUCHAR)ownerChannel->Virtual+0x5F04U))[0]);LogStr("\n");
            if(ownerChannel->Channel &&
               nvx_openrm_core_control(dev,ownerChannel->Channel,
                   NVB06F_CTRL_CMD_GET_CHANNEL_HW_STATE,&hwState,sizeof(hwState))) {
                LogStr("NVX [NVC0-FENCE-HW]: state=");LogHex(hwState.state);LogStr("\n");
            }
            if(dev->Bar0MmioVirtual && dev->Bar0Length>=0x400760U) {
                PUCHAR bar0=(PUCHAR)dev->Bar0MmioVirtual;
                ULONG pi;
                ULONG activePbdma=0xffffffffU;
                ULONG64 activePbGet=0;
                volatile ULONG *activeUserd=(volatile ULONG *)
                    (ownerChannel->UserdMapping?ownerChannel->UserdMapping:
                     ((PUCHAR)ownerChannel->Virtual+ownerChannel->UserdOffset));
                ULONG activeGpGet=activeUserd[NVX_RM_USERD_GP_GET_OFFSET/4];
                LogStr("NVX [NVC0-FENCE-PGRAPH]: intr=");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x400100U)));
                LogStr(" exc=");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x400108U)));
                LogStr(" status=");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x400700U)));
                LogStr(" grfifo=");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x400724U)));
                LogStr(" trapAddr=");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x400750U)));
                LogStr(" trapData=");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x400754U)));
                LogStr(" mmuFault=");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x100E00U)));
                LogStr(" mmuAddr=");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x100E04U)));
                LogStr(":");
                LogHex(VideoPortReadRegisterUlong((PULONG)(bar0+0x100E08U)));
                LogStr("\n");
                for(pi=0;pi<6U;pi++) {
                    ULONG cfgOff=dev->GspGraphicsRunlistBase+
                                 NVX_GR_RUNLIST_PBDMA_CONFIG(pi);
                    ULONG cfg=cfgOff<=dev->Bar0Length-4U?
                        VideoPortReadRegisterUlong((PULONG)(bar0+cfgOff)):0;
                    ULONG pbdmaBase=NVX_PPBDMA_REG_BASE+pi*0x2000U;
                    ULONG pbdmaId=pi;
                    ULONG pbdmaBaseSource=0;
                    ULONG cfgBase=(cfg&NVX_GR_RUNLIST_PBDMA_CONFIG_VALID)?
                                  ((cfg>>10)&0xffffU)<<10:0;
                    ULONG cfgIntr=cfgBase+NVX_PPBDMA_INTR_0_REL;
                    if(cfgBase&&cfgIntr<=dev->Bar0Length-4U&&
                       (VideoPortReadRegisterUlong((PULONG)(bar0+cfgIntr))&0xffff0000U)
                            !=0xbadf0000U) {
                        pbdmaBase=cfgBase;
                        pbdmaId=cfg&0xffU;
                        pbdmaBaseSource=1U;
                    }
                    if(pbdmaBase>dev->Bar0Length-NVX_PPBDMA_PB_COUNT_REL-4U)
                        continue;
                    ULONG st=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_STATUS_REL));
                    ULONG i0=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_INTR_0_REL));
                    ULONG i1=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_INTR_1_REL));
                    ULONG gg=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_GP_GET_REL));
                    ULONG gp=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_GP_PUT_REL));
                    ULONG gb=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_GP_BASE_REL));
                    ULONG gbh=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_GP_BASE_HI_REL));
                    ULONG64 gpBaseVa=((ULONG64)(gbh&0xffU)<<32)|gb;
                    ULONG gf=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_GP_FETCH_REL));
                    ULONG pbf=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_PB_FETCH_REL));
                    ULONG pbfh=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_PB_FETCH_HI_REL));
                    ULONG pg=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_PB_GET_REL));
                    ULONG pgh=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_PB_GET_HI_REL));
                    ULONG pp=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_PB_PUT_REL));
                    ULONG pph=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_PB_PUT_HI_REL));
                    ULONG ph=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_PB_HEADER_REL));
                    ULONG pc=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_PB_COUNT_REL));
                    ULONG m0=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_METHOD0_REL));
                    ULONG d0=VideoPortReadRegisterUlong((PULONG)(bar0+pbdmaBase+NVX_PPBDMA_DATA0_REL));
                    if(gpBaseVa==ownerChannel->GpuVa+0x9000U) {
                        activePbdma=pbdmaId;
                        activePbGet=((ULONG64)(pgh&0xffU)<<32)|pg;
                    }
                    {
                        LogStr("NVX [NVC0-FENCE-PBDMA]: id=");LogHex(pbdmaId);
                        LogStr(" base=");LogHex(pbdmaBase);
                        LogStr(" baseSource=");LogHex(pbdmaBaseSource);
                        LogStr(" configBase=");LogHex(dev->GspGraphicsRunlistBase);
                        LogStr(" config=");LogHex(cfg);
                        LogStr(" st=");LogHex(st);LogStr(" i0=");LogHex(i0);LogStr(" i1=");LogHex(i1);
                        LogStr(" gg=");LogHex(gg);LogStr(" gp=");LogHex(gp);
                        LogStr(" gpBase=");LogHex(((ULONG64)gbh<<32)|gb);
                        LogStr(" gpFetch=");LogHex(gf);
                        LogStr(" pbFetch=");LogHex(((ULONG64)pbfh<<32)|pbf);
                        LogStr(" pg=");LogHex(pg);LogStr(" pp=");LogHex(pp);
                        LogStr(" pbGet=");LogHex(((ULONG64)pgh<<32)|pg);
                        LogStr(" pbPut=");LogHex(((ULONG64)pph<<32)|pp);
                        LogStr(" hdr=");LogHex(ph);LogStr(" pbCount=");LogHex(pc);
                        LogStr(" m0=");LogHex(m0);LogStr(" d0=");LogHex(d0);
                        LogStr("\n");
                    }
                }
                {
                    ULONG slot=(ownerChannel->Put+ownerChannel->GpfifoEntries-1U)%
                               ownerChannel->GpfifoEntries;
                    volatile ULONG64 *entries=(volatile ULONG64 *)
                        ((PUCHAR)ownerChannel->Virtual+0x9000U);
                    ULONG64 entry=entries[slot];
                    ULONG64 entryVa=(entry&0xfffffffcULL)|
                                    (((entry>>32)&0xffULL)<<32);
                    ULONG entryDwords=(ULONG)(entry>>42);
                    ULONG pushOffset=0,pushBytes=0;
                    ULONG64 pushBufferVa=0,pushId=0;
                    ULONG pushWindow[65];
                    BOOLEAN pushValid=FALSE;
                    ULONG first=0,last=0;
                    LogStr("NVX [NVC0-FENCE-GPFIFO]: channel=");
                    LogHex(ownerChannel->Channel);LogStr(" class=");
                    LogHex(ownerChannel->ObjectClasses[0]);LogStr(" classEngineId=");
                    LogHex(ownerChannel->ClassIds[0]);LogStr(" object=");
                    LogHex(ownerChannel->Objects[0]);LogStr(" slot=");LogHex(slot);
                    LogStr(" entry=");LogHex(entry);LogStr(" va=");LogHex(entryVa);
                    LogStr(" dwords=");LogHex((ULONG)(entry>>42));LogStr("\n");
                    LogStr("NVX [NVC0-FENCE-QUEUE]: backing=");
                    LogHex((ULONG64)(ULONG_PTR)ownerChannel->Virtual);
                    LogStr(" gpuVa=");LogHex(ownerChannel->GpuVa);
                    LogStr(" userdOffset=");LogHex(ownerChannel->UserdOffset);
                    LogStr(" fifoOffset=");LogHex((ULONG)(entryVa-ownerChannel->GpuVa));
                    LogStr(" userdMap=");
                    LogHex((ULONG64)(ULONG_PTR)ownerChannel->UserdMapping);
                    LogStr(" putCpu=");LogHex(ownerChannel->Put);LogStr("\n");
                    {
                        volatile ULONG *ud=(volatile ULONG *)((PUCHAR)
                            ownerChannel->Virtual+ownerChannel->UserdOffset);
                        volatile ULONG64 *ring=(volatile ULONG64 *)((PUCHAR)
                            ownerChannel->Virtual+0x9000);
                        LogStr("NVX [NVC0-FENCE-USERD]: cpu GP_GET=");
                        LogHex(ud[NVX_RM_USERD_GP_GET_OFFSET/4]);
                        LogStr(" GP_PUT=");LogHex(ud[NVX_RM_USERD_GP_PUT_OFFSET/4]);
                        LogStr(" ring[0]=");LogHex(ring[0]);
                        LogStr(" ring[1]=");LogHex(ring[1]);
                        LogStr(" ring[0x80]=");LogHex(ring[0x80]);
                        LogStr(" ring[0x81]=");LogHex(ring[0x81]);
                        LogStr(" ring[0x82]=");LogHex(ring[0x82]);
                        LogStr(" ring[0x17f]=");LogHex(ring[0x17f]);
                        LogStr(" ring[0x180]=");LogHex(ring[0x180]);
                        LogStr("\n");
#ifdef NVX_OPENRM_OS_WIN98
                        {
                            ULONG64 e0=ring[0]&0x000000FFFFFFFFFCULL;
                            ULONG cpuW[16],gpuW[16],i,same=1;
                            ULONG64 pid=0,pbv=0;ULONG pbb=0;
                            volatile ULONG *dst=(volatile ULONG *)
                                ((PUCHAR)dev->GspCeGpfifoVirtual+0x10F40UL);
                            RtlZeroMemory(cpuW,sizeof(cpuW));
                            for(i=0;i<16;i++) dst[i]=0xDEADBEEFUL;
                            if(Nvx3dCopyUserBufferGpuRange(dev,ownerChannel->ClientToken,
                                   e0,cpuW,sizeof(cpuW),&pid,&pbv,&pbb)&&
                               NvxGspSubmitCopy(dev,dev->GspCeGpfifoGpuVa+0x10F40UL,
                                   e0,sizeof(gpuW))) {
                                for(i=0;i<16;i++){gpuW[i]=dst[i];if(gpuW[i]!=cpuW[i])same=0;}
                                LogStr("NVX [NVC0-FENCE-GPUVIEW]: va=");LogHex(e0);
                                LogStr(" same=");LogHex(same);LogStr(" cpu0=");LogHex(cpuW[0]);
                                LogStr(" gpu0=");LogHex(gpuW[0]);LogStr(" cpu1=");LogHex(cpuW[1]);
                                LogStr(" gpu1=");LogHex(gpuW[1]);LogStr(" cpu3=");LogHex(cpuW[3]);
                                LogStr(" gpu3=");LogHex(gpuW[3]);LogStr("\n");
                            } else {
                                LogStr("NVX [NVC0-FENCE-GPUVIEW]: copy unavailable va=");
                                LogHex(e0);LogStr("\n");
                            }
                        }
#endif
                    }
                    if(activePbdma!=0xffffffffU) {
                        LogStr("NVX [NVC0-FENCE-PBDMA-ACTIVE]: id=");
                        LogHex(activePbdma);LogStr(" gpGet=");
                        LogHex(activeGpGet);LogStr(" gpPut=");
                        LogHex(ownerChannel->Put);LogStr(" pbGet=");
                        LogHex(activePbGet);LogStr("\n");
                    }
                    /* PB_GET is the current GPU VA. Resolve a bounded window
                     * around it directly through the BO registry; the ring
                     * entry can advance independently while another batch is
                     * submitted on the same client channel. */
                    if(activePbdma!=0xffffffffU&&activePbGet>=32U*sizeof(ULONG)) {
                        ULONG64 rangeVa=activePbGet-32U*sizeof(ULONG);
                        ULONG copyBytes=sizeof(pushWindow);
                        pushValid=Nvx3dCopyUserBufferGpuRange(dev,
                            ownerChannel->ClientToken,rangeVa,pushWindow,
                            copyBytes,&pushId,&pushBufferVa,&pushBytes);
                        if(pushValid) {
                            pushOffset=(ULONG)(rangeVa-pushBufferVa);
                            first=pushOffset/sizeof(ULONG);
                            last=first+65U;
                        }
                    }
                    LogStr("NVX [NVC0-FENCE-PUSH-BO]: id=");LogHex(pushId);
                    LogStr(" va=");LogHex(pushBufferVa);LogStr(" offset=");
                    LogHex(pushOffset);LogStr(" bytes=");LogHex(pushBytes);
                    LogStr(" valid=");LogHex(pushValid?1U:0U);
                    LogStr(" pbGet=");LogHex(activePbGet);
                    LogStr(" pbGetOffset=");LogHex((ULONG)(activePbGet-pushBufferVa));
                    LogStr("\n");
                    if(pushValid&&entryDwords>0U&&activePbdma!=0xffffffffU) {
                        ULONG outputIndex;
                        /* The snapshot begins at `first`; emit its exact range. */
                        LogStr("NVX [NVC0-FENCE-QUEUE-WORDS]: start=");
                        LogHex(first);LogStr(" end=");LogHex(last);LogStr(" data=");
                        for(outputIndex=0;outputIndex<last-first;outputIndex++) {
                            if((outputIndex&7U)==0U) LogStr("\n  ");
                            NvxGspLogCaptureDword(pushWindow[outputIndex]);
                        }
                        LogStr("\n");
                    }
                }
            }
            if(ownerChannel->Channel &&
               nvx_openrm_core_control(dev,ownerChannel->Channel,
                   NV906F_CTRL_CMD_GET_MMU_FAULT_INFO,&faultInfo,sizeof(faultInfo))) {
                ULONG64 faultVa=((ULONG64)faultInfo.addrHi<<32)|faultInfo.addrLo;
                LogStr("NVX [NVC0-FENCE-FAULT]: addr=");
                LogHex(faultVa);
                LogStr(" type=");LogHex(faultInfo.faultType);
                LogStr(" shaderVA0=");LogHex(faultInfo.shaderProgramVA[0]);
                LogStr(" shaderVA1=");LogHex(faultInfo.shaderProgramVA[1]);
                LogStr("\n");
            } else {
                LogStr("NVX [NVC0-FENCE]: OpenRM timeout; channel marked faulted; "
                       "GET_MMU_FAULT_INFO unavailable.\n");
            }
            NvxGspLogNvc0FaultCapture(dev,ownerChannel,0);
            return FALSE;
        }
        /* Capture the latched GPU fault before teardown or another control
           request can overwrite it. This matches the existing native-clear
           timeout diagnostic path and reports the address that caused the
           queue to stop, when RM still has the record available. */
        ULONG64 faultVa=0;
        if(ownerChannel->Channel&&
           NvxGspControl(dev,ownerChannel->Channel,
                         NV906F_CTRL_CMD_GET_MMU_FAULT_INFO,
                         &faultInfo,sizeof(faultInfo))) {
            const NV906F_CTRL_GET_MMU_FAULT_INFO_PARAMS *reply=
                (const NV906F_CTRL_GET_MMU_FAULT_INFO_PARAMS *)(dev->RpcRxRecord+104);
            faultVa=((ULONG64)reply->addrHi<<32)|reply->addrLo;
            LogStr("NVX [NVC0-FENCE-FAULT]: addr=");
            LogHex(faultVa);
            LogStr(" type=");LogHex(reply->faultType);
            LogStr(" shaderVA0=");LogHex(reply->shaderProgramVA[0]);
            LogStr(" shaderVA1=");LogHex(reply->shaderProgramVA[1]);
            LogStr("\n");
        } else {
            LogStr("NVX [NVC0-FENCE-FAULT]: GET_MMU_FAULT_INFO unavailable\n");
        }
        NvxGspLogNvc0FaultCapture(dev,ownerChannel,faultVa);
        NvxGspLogPbdmaFault(dev);
    }
    return FALSE;
}

/* Shared GSP service components. The XP OpenRM profile deliberately omits
   the handwritten SEC2/FWSEC/booter initialization implementation. */
#include "nvx_ce.c"
#include "nvx_disp_rpc.c"
#include "nvx_gr_clients.c"
