/*
 * NVX XP XDDM Display Driver
 *
 * OpenGL Pipeline: DDI pixel format negotiation and swap buffer synchronization.
 */

#include "driver.h"
#include "opengl_icd.h"

#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
static volatile LONG g_NvxXpD3d9EscapeTraceCount;

static VOID
NvxXpD3d9EscapeTrace(ULONG stage, ULONG value0, ULONG value1, ULONG value2)
{
    if (InterlockedIncrement(&g_NvxXpD3d9EscapeTraceCount) <= 48)
        NvxDispLogEvent(stage, value0, value1, value2);
}
#endif

#if NVX_DISP_PROFILE_ESCAPE
/* Low-rate profiling for the DDI-to-miniport boundary. Aggregate every
 * batch escape so slow calls do not bias a periodic sample. */
static volatile LONG g_NvxEscapeCalls;
static volatile LONG g_NvxBatchEscapeSamples;
static volatile LONG g_NvxBatchEscapeValidateCycles;
static volatile LONG g_NvxBatchEscapeEngCycles;
static volatile LONG g_NvxBatchEscapeEngMin = 0x7fffffff;
static volatile LONG g_NvxBatchEscapeEngMax;
static volatile LONG g_NvxBatchEscapeQpcTicks;
static volatile LONG g_NvxBatchEscapeQpcSamples;
static volatile LONG g_NvxQpcFrequencyLogged;
static volatile LONG g_NvxWaitEscapeSamples;
static volatile LONG g_NvxWaitEscapeValidateCycles;
static volatile LONG g_NvxWaitEscapeEngCycles;
static volatile LONG g_NvxWaitEscapeEngMin = 0x7fffffff;
static volatile LONG g_NvxWaitEscapeEngMax;

static VOID
NvxDispUpdateMin(volatile LONG *target, ULONG value)
{
    LONG oldValue=InterlockedCompareExchange(target,0,0);
    while(value<(ULONG)oldValue) {
        LONG seen=InterlockedCompareExchange(target,(LONG)value,oldValue);
        if(seen==oldValue) break;
        oldValue=seen;
    }
}

static VOID
NvxDispUpdateMax(volatile LONG *target, ULONG value)
{
    LONG oldValue=InterlockedCompareExchange(target,0,0);
    while(value>(ULONG)oldValue) {
        LONG seen=InterlockedCompareExchange(target,(LONG)value,oldValue);
        if(seen==oldValue) break;
        oldValue=seen;
    }
}

static __inline ULONG
NvxDispReadTscLow(VOID)
{
    ULONG low, high;
    __asm__ __volatile__("rdtsc" : "=a"(low), "=d"(high));
    (void)high;
    return low;
}
#endif

/* Remember where the OpenGL ICD last presented (union of consecutive copies),
   so a later GDI repaint of that area can tell the window is gone. */
static VOID
NvxNoteGlPresent(PPDEV ppdev,const NVX_3D_PRESENT_COPY *c)
{
    LONGLONG now=NvxNow100ns();
    RECTL r;
    if(!c||!c->Width||!c->Height) return;
    r.left=(LONG)c->DestinationX; r.top=(LONG)c->DestinationY;
    r.right=r.left+(LONG)c->Width; r.bottom=r.top+(LONG)c->Height;
    if(ppdev->GlSwapValid&&(now-ppdev->GlSwapTime)<NVX_GL_IDLE_100NS) {
        RECTL *g=&ppdev->GlSwapRect;
        if(r.left<g->left) g->left=r.left;
        if(r.top<g->top) g->top=r.top;
        if(r.right>g->right) g->right=r.right;
        if(r.bottom>g->bottom) g->bottom=r.bottom;
    } else {
        ppdev->GlSwapRect=r;
    }
    ppdev->GlSwapValid=TRUE;
    ppdev->GlTouched=FALSE;
    ppdev->GlSwapTime=now;
}

ULONG APIENTRY
DrvEscape(SURFOBJ *pso,ULONG iEsc,ULONG cjIn,PVOID pvIn,
          ULONG cjOut,PVOID pvOut)
{
    PPDEV ppdev;
    ULONG returned=0,code=0,status;
    BOOLEAN registerBrokerWorker=FALSE;
    BOOLEAN unregisterBrokerWorker=FALSE;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    BOOLEAN traceD3d9Escape=
        iEsc==NVX_ESCAPE_3D_CLIENT_OPEN ||
        iEsc==NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN;
    if(traceD3d9Escape)
        NvxXpD3d9EscapeTrace(0xD308UL,iEsc,cjIn,cjOut);
#endif
#if NVX_DISP_PROFILE_ESCAPE
    BOOLEAN profileSample=FALSE,profileWait=FALSE;
    BOOLEAN profileQpcSample=FALSE;
    ULONG profileEntryTsc=0,profileEngStartTsc=0;
    LONGLONG profileQpcStart=0;
    ULONG escapeCall=(ULONG)InterlockedIncrement(&g_NvxEscapeCalls);

    if((escapeCall&0x3fffUL)==0)
        NvxDispLogEvent(0x45534351UL,iEsc,escapeCall,0);

    if(iEsc==NVX_ESCAPE_3D_SUBMIT_BATCH) {
        profileSample=TRUE;
        profileQpcSample=(escapeCall&0x3ffUL)==0;
        profileEntryTsc=NvxDispReadTscLow();
    } else if(iEsc==NVX_ESCAPE_3D_WAIT) {
        profileWait=TRUE;
        profileEntryTsc=NvxDispReadTscLow();
    }
#endif

    /* Windows 2000/XP OpenGL32 discovers an ICD through these legacy
       DrvEscape queries. The ICD is selected by the `nvxdisp` registry key. */
    if(iEsc==QUERYESCSUPPORT) {
        ULONG requested;
        if(!pvIn||cjIn<sizeof(requested)) {
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
            NvxDispLogEvent(0xD30AUL,0,cjIn,0);
#endif
            return 0;
        }
        memcpy(&requested,pvIn,sizeof(requested));
        returned=requested==OPENGL_GETINFO ||
            requested==NVX_ESCAPE_3D_QUERY_CAPS ||
            requested==NVX_ESCAPE_3D_ALLOC ||
            requested==NVX_ESCAPE_3D_SUBMIT ||
            requested==NVX_ESCAPE_3D_WAIT ||
            requested==NVX_ESCAPE_3D_FREE ||
            requested==NVX_ESCAPE_3D_UPLOAD ||
            requested==NVX_ESCAPE_3D_DOWNLOAD ||
            requested==NVX_ESCAPE_3D_READBACK ||
            requested==NVX_ESCAPE_3D_NVC0_CLEAR ||
            requested==NVX_ESCAPE_3D_NVC0_NATIVE_CLEAR ||
            requested==NVX_ESCAPE_3D_VALIDATE_BATCH ||
            requested==NVX_ESCAPE_3D_SUBMIT_BATCH ||
            requested==NVX_ESCAPE_3D_PRESENT_COPY ||
            requested==NVX_ESCAPE_3D_PRESENT_BATCH ||
            requested==NVX_ESCAPE_3D_MAP_BUFFER ||
            requested==NVX_ESCAPE_3D_UPLOAD_SPANS ||
            requested==NVX_ESCAPE_3D_CLIENT_OPEN ||
            requested==NVX_ESCAPE_3D_CLIENT_CLOSE ||
            requested==NVX_ESCAPE_3D_CHANNEL_LEASE ||
            requested==NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN ||
            requested==NVX_ESCAPE_XPDM_D3D9_BROKER_CLOSE ||
            requested==NVX_ESCAPE_XPDM_D3D9_BROKER_REGISTER ||
            requested==NVX_ESCAPE_XPDM_D3D9_BROKER_SUBMIT ||
            requested==NVX_ESCAPE_XPDM_D3D9_BROKER_SIGNAL ||
            requested==NVX_ESCAPE_XPDM_D3D9_BROKER_ACK ||
            requested==NVX_ESCAPE_3D_NVK_EXEC ||
            requested==NVX_ESCAPE_3D_NVK_WAIT ||
            requested==NVX_ESCAPE_3D_IMPORT_RM ||
            requested==NVX_ESCAPE_OPENRM_RMAPI;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
        if(requested==NVX_ESCAPE_3D_CLIENT_OPEN ||
           requested==NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN)
            NvxDispLogEvent(0xD30AUL,requested,returned,cjIn);
#endif
        return returned;
    }
    if(iEsc==OPENGL_GETINFO) {
        ULONG subEscape;
        if(!pvIn||cjIn<sizeof(subEscape)||!pvOut||
           !pso||!pso->dhpdev) return 0;
        memcpy(&subEscape,pvIn,sizeof(subEscape));
        returned=NvxBuildOpenGlDriverInfo(subEscape,pvOut,cjOut);
        return returned;
    }

    if(!pso||!pso->dhpdev) return 0;
    ppdev=(PPDEV)pso->dhpdev;
    if(!ppdev->hDriver) return 0;
    switch(iEsc) {
    case NVX_ESCAPE_XPDM_D3D9_BROKER_OPEN:
        if(cjIn!=sizeof(NVX_XPDM_D3D9_BROKER_OPEN)||!pvIn||
           cjOut<sizeof(NVX_XPDM_D3D9_BROKER_OPEN)||!pvOut) return 0;
        code=IOCTL_NVX_XPDM_D3D9_BROKER_OPEN;break;
    case NVX_ESCAPE_XPDM_D3D9_BROKER_CLOSE:
        if(cjIn!=sizeof(NVX_XPDM_D3D9_BROKER_CLOSE)||!pvIn||cjOut||pvOut)
            return 0;
        unregisterBrokerWorker=TRUE;
        code=IOCTL_NVX_XPDM_D3D9_BROKER_CLOSE;break;
    case NVX_ESCAPE_XPDM_D3D9_BROKER_REGISTER:
        if(cjIn!=sizeof(NVX_XPDM_D3D9_BROKER_REGISTER)||!pvIn||cjOut||pvOut)
            return 0;
        registerBrokerWorker=TRUE;
        code=IOCTL_NVX_XPDM_D3D9_BROKER_REGISTER;break;
    case NVX_ESCAPE_XPDM_D3D9_BROKER_SIGNAL: {
        NVX_XPDM_D3D9_BROKER_SIGNAL signal;
        if(cjIn!=sizeof(signal)||!pvIn||cjOut||pvOut) return 0;
        memcpy(&signal,pvIn,sizeof(signal));
        if(signal.Size!=sizeof(signal)||
           signal.Version!=NVX_XPDM_D3D9_BROKER_IOCTL_VERSION||
           !signal.Sequence||signal.Reserved) return 0;
        return NvxXpD3d9SignalWorker(
            NvxDispCurrentProcessId(),pso->dhpdev)?1:0;
    }
    case NVX_ESCAPE_XPDM_D3D9_BROKER_SUBMIT: {
        NVX_XPDM_D3D9_BROKER_SUBMIT request;
        if(!pvIn||cjIn<sizeof(request)||
           cjIn>NVX_XPDM_D3D9_BROKER_IOCTL_SUBMIT_MAX_BYTES||
           cjOut<sizeof(NVX_XPDM_D3D9_BROKER_SUBMIT_RESULT)||!pvOut)
            return 0;
        memcpy(&request,pvIn,sizeof(request));
        if(!NvxXpdmD3d9BrokerSubmitValid(&request,cjIn)) return 0;
        code=IOCTL_NVX_XPDM_D3D9_BROKER_SUBMIT;break;
    }
    case NVX_ESCAPE_XPDM_D3D9_BROKER_ACK: {
        NVX_XPDM_D3D9_BROKER_ACK request;
        if(cjIn!=sizeof(request)||!pvIn||
           cjOut<sizeof(NVX_XPDM_D3D9_BROKER_ACK_RESULT)||!pvOut)
            return 0;
        memcpy(&request,pvIn,sizeof(request));
        if(!NvxXpdmD3d9BrokerAckValid(&request)) return 0;
        code=IOCTL_NVX_XPDM_D3D9_BROKER_ACK;break;
    }
    case NVX_ESCAPE_3D_CLIENT_OPEN:
        if(cjIn!=sizeof(NVX_3D_CLIENT_SESSION)||!pvIn||
           cjOut<sizeof(NVX_3D_CLIENT_SESSION)||!pvOut) return 0;
        code=IOCTL_NVX_3D_CLIENT_OPEN;break;
    case NVX_ESCAPE_3D_CLIENT_CLOSE:
        if(cjIn!=sizeof(NVX_3D_CLIENT_SESSION)||!pvIn||cjOut) return 0;
        code=IOCTL_NVX_3D_CLIENT_CLOSE;break;
    case NVX_ESCAPE_3D_CHANNEL_LEASE: {
        NVX_3D_CHANNEL_LEASE lease;
        if(cjIn!=sizeof(lease)||!pvIn||cjOut<sizeof(lease)||!pvOut)
            return 0;
        memcpy(&lease,pvIn,sizeof(lease));
        if(!Nvx3dValidateChannelLease(&lease,lease.Operation)) return 0;
        code=IOCTL_NVX_3D_CHANNEL_LEASE;break;
    }
    case NVX_ESCAPE_3D_QUERY_CAPS:
        if(cjIn||cjOut<sizeof(NVX_3D_QUERY_CAPS)||!pvOut) return 0;
        code=IOCTL_NVX_3D_QUERY_CAPS;break;
    case NVX_ESCAPE_3D_ALLOC:
        if(cjIn!=sizeof(NVX_3D_ALLOC_BUFFER)||!pvIn||
           cjOut<sizeof(NVX_3D_ALLOC_BUFFER)||!pvOut) return 0;
        code=IOCTL_NVX_3D_ALLOC_BUFFER;break;
    case NVX_ESCAPE_3D_SUBMIT:
        if(cjIn!=sizeof(NVX_3D_SUBMIT)||!pvIn||
           cjOut<sizeof(NVX_3D_SUBMIT)||!pvOut) return 0;
        code=IOCTL_NVX_3D_SUBMIT;break;
    case NVX_ESCAPE_3D_WAIT:
        if(cjIn!=sizeof(NVX_3D_WAIT_FENCE)||!pvIn||
           cjOut<sizeof(NVX_3D_WAIT_FENCE)||!pvOut) return 0;
        code=IOCTL_NVX_3D_WAIT_FENCE;break;
    case NVX_ESCAPE_3D_FREE:
        if(cjIn!=sizeof(NVX_3D_FREE_BUFFER)||!pvIn||cjOut) return 0;
        code=IOCTL_NVX_3D_FREE_BUFFER;break;
    case NVX_ESCAPE_3D_UPLOAD: {
        NVX_3D_UPLOAD_BUFFER upload;
        if(!pvIn||cjIn<sizeof(upload)||cjOut) return 0;
        memcpy(&upload,pvIn,sizeof(upload));
        if(upload.Size!=sizeof(upload)||
           upload.Version!=NVX_3D_ABI_VERSION||!upload.BufferId||
           !upload.Bytes||upload.Bytes>NVX_3D_MAX_UPLOAD_BYTES||
           cjIn!=sizeof(upload)+upload.Bytes) return 0;
        code=IOCTL_NVX_3D_UPLOAD_BUFFER;break;
    }
    case NVX_ESCAPE_3D_DOWNLOAD: {
        NVX_3D_DOWNLOAD_BUFFER download;
        if(!pvIn||cjIn!=sizeof(download)||!pvOut||
           cjOut<sizeof(uint32_t)) return 0;
        memcpy(&download,pvIn,sizeof(download));
        if(download.Size!=sizeof(download)||
           download.Version!=NVX_3D_ABI_VERSION||!download.BufferId||
           !download.Bytes||download.Bytes>NVX_3D_MAX_DOWNLOAD_BYTES||
           cjOut<download.Bytes) return 0;
        code=IOCTL_NVX_3D_DOWNLOAD_BUFFER;break;
    }
    case NVX_ESCAPE_3D_READBACK:
        if(cjIn!=sizeof(NVX_3D_READBACK)||!pvIn||!pvOut||
           cjOut<NVX_3D_READBACK_BYTES) return 0;
        code=IOCTL_NVX_3D_READBACK_BUFFER;break;
    case NVX_ESCAPE_3D_NVC0_CLEAR:
        if(cjIn!=sizeof(NVX_3D_NVC0_CLEAR)||!pvIn||!pvOut||
           cjOut<sizeof(NVX_3D_NVC0_CLEAR)) return 0;
        code=IOCTL_NVX_3D_NVC0_CLEAR;break;
    case NVX_ESCAPE_3D_NVC0_NATIVE_CLEAR:
        if(cjIn!=sizeof(NVX_3D_NVC0_CLEAR)||!pvIn||!pvOut||
           cjOut<sizeof(NVX_3D_NVC0_CLEAR)) return 0;
        code=IOCTL_NVX_3D_NVC0_NATIVE_CLEAR;break;
    case NVX_ESCAPE_3D_VALIDATE_BATCH: {
        NVX_3D_BATCH_HEADER header;
        uint32_t expectedBytes;
        if(!pvIn||cjIn<sizeof(header)||cjOut||pvOut) return 0;
        memcpy(&header,pvIn,sizeof(header));
        if(!Nvx3dBatchRequiredBytes(&header,&expectedBytes)||
           expectedBytes!=cjIn) return 0;
        code=IOCTL_NVX_3D_VALIDATE_BATCH;break;
    }
    case NVX_ESCAPE_3D_SUBMIT_BATCH: {
        NVX_3D_BATCH_HEADER header;
        uint32_t expectedBytes;
        if(!pvIn||cjIn<sizeof(header)||!pvOut||
           cjOut<sizeof(NVX_3D_BATCH_RESULT)) return 0;
        memcpy(&header,pvIn,sizeof(header));
        if(!Nvx3dBatchRequiredBytes(&header,&expectedBytes)||
           expectedBytes!=cjIn) return 0;
        code=IOCTL_NVX_3D_SUBMIT_BATCH;break;
    }
    case NVX_ESCAPE_3D_UPLOAD_SPANS:
        if(!pvIn||cjIn<sizeof(NVX_3D_UPLOAD_SPANS)||
           cjIn>sizeof(NVX_3D_UPLOAD_SPANS)+NVX_3D_MAX_UPLOAD_BYTES||cjOut||pvOut)
            return 0;
        code=IOCTL_NVX_3D_UPLOAD_SPANS;break;
    case NVX_ESCAPE_3D_PRESENT_BATCH:
        if(!pvIn||cjIn!=sizeof(NVX_3D_PRESENT_BATCH)||cjOut||pvOut) return 0;
        {
            const NVX_3D_PRESENT_BATCH *pb=(const NVX_3D_PRESENT_BATCH *)pvIn;
            ULONG ci;
            for(ci=0;ci<pb->Count&&ci<NVX_3D_MAX_COPY_RECTS;ci++)
                NvxNoteGlPresent(ppdev,&pb->Copies[ci]);
        }
        code=IOCTL_NVX_3D_PRESENT_BATCH;break;
    case NVX_ESCAPE_3D_PRESENT_COPY:
        if(cjIn!=sizeof(NVX_3D_PRESENT_COPY)||!pvIn||cjOut||pvOut)
            return 0;
        NvxNoteGlPresent(ppdev,(const NVX_3D_PRESENT_COPY *)pvIn);
        code=IOCTL_NVX_3D_PRESENT_COPY;break;
    case NVX_ESCAPE_3D_MAP_BUFFER:
        if(cjIn!=sizeof(NVX_3D_MAP_BUFFER)||!pvIn||
           cjOut<sizeof(NVX_3D_MAP_BUFFER)||!pvOut) return 0;
        code=IOCTL_NVX_3D_MAP_BUFFER;break;
    case NVX_ESCAPE_3D_NVK_EXEC: {
        NVX_3D_NVK_EXEC header;
        uint32_t expectedBytes;
        if(!pvIn||cjIn<sizeof(header)||!pvOut||
           cjOut<sizeof(NVX_3D_NVK_EXEC_RESULT)) return 0;
        memcpy(&header,pvIn,sizeof(header));
        if(!Nvx3dNvkExecRequiredBytes(&header,&expectedBytes)||
           expectedBytes!=cjIn) return 0;
        code=IOCTL_NVX_3D_NVK_EXEC;break;
    }
    case NVX_ESCAPE_3D_NVK_WAIT:
        if(cjIn!=sizeof(NVX_3D_NVK_WAIT)||!pvIn||
           cjOut<sizeof(NVX_3D_NVK_WAIT)||!pvOut) return 0;
        code=IOCTL_NVX_3D_NVK_WAIT;break;
    case NVX_ESCAPE_3D_IMPORT_RM:
        if(cjIn!=sizeof(NVX_3D_IMPORT_RM)||!pvIn||
           cjOut<sizeof(NVX_3D_IMPORT_RM)||!pvOut) return 0;
        code=IOCTL_NVX_3D_IMPORT_RM;break;
    case NVX_ESCAPE_OPENRM_RMAPI: {
        NVX_OPENRM_RMAPI_REQUEST request;
        if(cjIn!=sizeof(request)||cjOut<sizeof(request)||!pvIn||!pvOut)
            return 0;
        memcpy(&request,pvIn,sizeof(request));
        if(request.Size!=sizeof(request)||request.Reserved||
           request.ApiBytes>sizeof(request.Api)||
           request.Operation<NVX_OPENRM_RMAPI_ALLOC||
           request.Operation>NVX_OPENRM_RMAPI_SHARE_SCANOUT)
            return 0;
        code=IOCTL_NVX_OPENRM_RMAPI;break;
    }
    default:
        return 0;
    }
#if NVX_DISP_PROFILE_ESCAPE
    if(profileQpcSample) {
        if(InterlockedCompareExchange(&g_NvxQpcFrequencyLogged,1,0)==0) {
            LONGLONG frequency=0;
            EngQueryPerformanceFrequency(&frequency);
            NvxDispLogEvent(0x45534346UL,(ULONG)frequency,
                            (ULONG)((ULONGLONG)frequency>>32),escapeCall);
        }
        EngQueryPerformanceCounter(&profileQpcStart);
    }
    if(profileSample||profileWait) {
        profileEngStartTsc=NvxDispReadTscLow();
        if(profileSample)
            InterlockedExchangeAdd(&g_NvxBatchEscapeValidateCycles,
                                   profileEngStartTsc-profileEntryTsc);
        else
            InterlockedExchangeAdd(&g_NvxWaitEscapeValidateCycles,
                                   profileEngStartTsc-profileEntryTsc);
    }
#endif
    status=EngDeviceIoControl(ppdev->hDriver,code,pvIn,cjIn,pvOut,cjOut,
                              &returned);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
    if(traceD3d9Escape)
        NvxXpD3d9EscapeTrace(0xD309UL,code,status,returned);
#endif
    if(!status&&registerBrokerWorker&&
       !NvxXpD3d9RegisterWorker(NvxDispCurrentProcessId(),
                                pso->dhpdev))
        return 0;
    if(!status&&unregisterBrokerWorker)
        NvxXpD3d9UnregisterWorker(
            NvxDispCurrentProcessId(),pso->dhpdev);
#if NVX_DISP_PROFILE_ESCAPE
    if(profileSample||profileWait) {
        ULONG engCycles=NvxDispReadTscLow()-profileEngStartTsc;
        if(profileQpcSample) {
            LONGLONG qpcEnd=0;
            EngQueryPerformanceCounter(&qpcEnd);
            if(qpcEnd>profileQpcStart &&
               qpcEnd-profileQpcStart<0x7fffffffLL) {
                InterlockedExchangeAdd(&g_NvxBatchEscapeQpcTicks,
                    (LONG)(qpcEnd-profileQpcStart));
                InterlockedIncrement(&g_NvxBatchEscapeQpcSamples);
            }
        }
        volatile LONG *samplesCounter=profileSample?
            &g_NvxBatchEscapeSamples:&g_NvxWaitEscapeSamples;
        volatile LONG *validateCounter=profileSample?
            &g_NvxBatchEscapeValidateCycles:&g_NvxWaitEscapeValidateCycles;
        volatile LONG *engCounter=profileSample?
            &g_NvxBatchEscapeEngCycles:&g_NvxWaitEscapeEngCycles;
        volatile LONG *minCounter=profileSample?
            &g_NvxBatchEscapeEngMin:&g_NvxWaitEscapeEngMin;
        volatile LONG *maxCounter=profileSample?
            &g_NvxBatchEscapeEngMax:&g_NvxWaitEscapeEngMax;
        ULONG samples=(ULONG)InterlockedIncrement(samplesCounter);
        InterlockedExchangeAdd(engCounter,engCycles>>8);
        NvxDispUpdateMin(minCounter,engCycles);
        NvxDispUpdateMax(maxCounter,engCycles);
        if((samples&0x3fffUL)==0) {
            ULONG validateCycles=(ULONG)InterlockedExchange(validateCounter,0);
            ULONG scaledEngCycles=(ULONG)InterlockedExchange(engCounter,0);
            ULONG minCycles=(ULONG)InterlockedCompareExchange(minCounter,0,0);
            ULONG maxCycles=(ULONG)InterlockedCompareExchange(maxCounter,0,0);
            if(profileSample) {
                NvxDispLogEvent(0x45534350UL,validateCycles,scaledEngCycles,
                                0x4000UL);
                NvxDispLogEvent(0x4553434dUL,minCycles,maxCycles,samples);
                NvxDispLogEvent(0x45534348UL,
                    (ULONG)InterlockedExchange(&g_NvxBatchEscapeQpcTicks,0),
                    (ULONG)InterlockedExchange(&g_NvxBatchEscapeQpcSamples,0),
                    samples);
            } else {
                NvxDispLogEvent(0x45534357UL,validateCycles,scaledEngCycles,
                                0x4000UL);
                NvxDispLogEvent(0x45534377UL,minCycles,maxCycles,samples);
            }
        }
    }
#endif
    if(status) return 0;
    return returned?returned:1;
}

#define NVX_DRIVER_PIXEL_FORMATS 64

/*
 * DrvDescribePixelFormat:
 * Enumerates supported OpenGL pixel formats for the GDI/OpenGL ICD subsystem.
 */
LONG APIENTRY
DrvDescribePixelFormat(
    DHPDEV dhpdev,
    LONG iPixelFormat,
    ULONG cjDesc,
    PPIXELFORMATDESCRIPTOR ppfd)
{
    PPDEV ppdev = (PPDEV)dhpdev;
    if (!ppdev) return 0;

    /* Query total number of supported formats */
    if (!ppfd || cjDesc == 0) {
        return NVX_DRIVER_PIXEL_FORMATS;
    }

    if (iPixelFormat < 1 || iPixelFormat > NVX_DRIVER_PIXEL_FORMATS) {
        return 0;
    }

    if (cjDesc < sizeof(PIXELFORMATDESCRIPTOR)) {
        return 0;
    }

    memset(ppfd, 0, sizeof(PIXELFORMATDESCRIPTOR));
    ppfd->nSize = sizeof(PIXELFORMATDESCRIPTOR);
    ppfd->nVersion = 1;
    ppfd->iPixelType = PFD_TYPE_RGBA;
    ppfd->cColorBits = 32;
    ppfd->cRedBits = 8;
    ppfd->cRedShift = 16;
    ppfd->cGreenBits = 8;
    ppfd->cGreenShift = 8;
    ppfd->cBlueBits = 8;
    ppfd->cBlueShift = 0;
    ppfd->cAlphaBits = 8;
    ppfd->cAlphaShift = 24;
    ppfd->cAccumBits = 0;
    ppfd->cDepthBits = 24;
    ppfd->cStencilBits = 8;
    ppfd->cAuxBuffers = 0;
    ppfd->iLayerType = PFD_MAIN_PLANE;

    if (iPixelFormat % 2 == 1) {
        /* ICD-backed double-buffered format; presentation copies the back
           surface into the scanout surface. Note: Do NOT set PFD_SWAP_COPY or
           PFD_NEED_PALETTE which causes Windows GDI to classify as generic. */
        ppfd->dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL |
                        PFD_DOUBLEBUFFER;
    } else {
        /* Single-buffered OpenGL format */
        ppfd->dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL;
    }

    return NVX_DRIVER_PIXEL_FORMATS;
}

/*
 * DrvSetPixelFormat:
 * Confirms pixel format selection on the surface.
 */
/* Per-window state for tracking where a GL window has been. */
typedef struct _NVX_GLWND {
    RECTL last;
} NVX_GLWND;

/* GDI reports changes to a window that has a pixel format. The window's pixels
   live only in VRAM, so when it is destroyed or moved the area it occupied has
   to be rewritten from the GDI shadow; record it here and let the next upload
   do the work (this runs under GDI locks and must stay cheap). */
static VOID APIENTRY
NvxGlWndChange(WNDOBJ *pwo, FLONG fl)
{
    NVX_GLWND *w;
    PPDEV ppdev;

    if (!pwo) return;
    ppdev = pwo->psoOwner ? (PPDEV)pwo->psoOwner->dhpdev : NULL;
    w = (NVX_GLWND *)pwo->pvConsumer;
    if (fl & WOC_DELETE) {
        if (w) {
            if (ppdev) NvxMarkRegionDirty(ppdev, &w->last);
            EngFreeMem(w);
            WNDOBJ_vSetConsumer(pwo, NULL);
        }
        return;
    }
    if (fl & (WOC_RGN_CLIENT | WOC_RGN_CLIENT_DELTA | WOC_CHANGED)) {
        if (!w) {
            w = (NVX_GLWND *)EngAllocMem(FL_ZERO_MEMORY, sizeof(*w), ALLOC_TAG);
            if (!w) return;
            w->last = pwo->rclClient;
            WNDOBJ_vSetConsumer(pwo, w);
            return;
        }
        if (w->last.left != pwo->rclClient.left ||
            w->last.top != pwo->rclClient.top ||
            w->last.right != pwo->rclClient.right ||
            w->last.bottom != pwo->rclClient.bottom) {
            if (ppdev) NvxMarkRegionDirty(ppdev, &w->last);
            w->last = pwo->rclClient;
        }
    }
}

BOOL APIENTRY
DrvSetPixelFormat(
    SURFOBJ *pso,
    LONG iPixelFormat,
    HWND hwnd)
{
    if (iPixelFormat < 1 || iPixelFormat > NVX_DRIVER_PIXEL_FORMATS)
        return FALSE;
    /* Tracking is best effort: GL works without it, only stale pixels after
       the window goes away would remain. */
    if (pso && hwnd)
        (void)EngCreateWnd(pso, hwnd, NvxGlWndChange,
                           WO_RGN_CLIENT_DELTA | WO_RGN_CLIENT, (int)iPixelFormat);
    return TRUE;
}

/*
 * DrvSwapBuffers:
 * Swaps / presents back-buffer contents directly to the physical scanout surface.
 */
BOOL APIENTRY
DrvSwapBuffers(
    SURFOBJ *pso,
    WNDOBJ *pwo)
{
    PPDEV ppdev;
    RECTL rcl;

    if (!pso || !pso->dhpdev)
        return FALSE;
    ppdev = (PPDEV)pso->dhpdev;

    if (pwo) {
        rcl = pwo->rclClient;
    } else {
        rcl.left = 0;
        rcl.top = 0;
        rcl.right = ppdev->ScreenWidth;
        rcl.bottom = ppdev->ScreenHeight;
    }

    if (rcl.left < 0) rcl.left = 0;
    if (rcl.top < 0) rcl.top = 0;
    if (rcl.right > (LONG)ppdev->ScreenWidth) rcl.right = (LONG)ppdev->ScreenWidth;
    if (rcl.bottom > (LONG)ppdev->ScreenHeight) rcl.bottom = (LONG)ppdev->ScreenHeight;
    if (rcl.left >= rcl.right || rcl.top >= rcl.bottom)
        return TRUE;

    ppdev->GlSwapRect = rcl;
    ppdev->GlSwapValid = TRUE;
    ppdev->GlTouched = FALSE;
    ppdev->GlSwapTime = NvxNow100ns();
    return NvxUploadSurfaceRect(ppdev, pso, &rcl, NVX_UPLOAD_KIND_BITBLT);
}
