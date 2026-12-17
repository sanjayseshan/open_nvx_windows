/*
 * nvx_openrm_shim.c - Hardware Abstraction Layer shim mapping VideoPort / VMM
 * primitives to NVIDIA OpenRM conventions.
 *
 * Implements unified register access, timing, memory manipulation, and
 * OpenRM MsgQ remote notification hooks for Windows XP/2000 and Win98.
 */

#include "miniport.h"
#include "nvx_openrm_shim.h"
#include "nvx_gsp.h"

#if defined(NVX_OPENRM_HOSTED)
/* Host tests provide a VideoPort mock, so the GSP test can exercise the same
 * common-buffer allocation path without pretending the other OS services
 * exist. */
static void *nvx_host_alloc_dma(void *context,void *dmaAdapter,NvU32 bytes,
                                NvU64 *physical,NvBool cached)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)context;
    PHYSICAL_ADDRESS address;
    PVOID result;
    if(!dev||!bytes||!physical) return NULL;
    if(!dmaAdapter) dmaAdapter=dev->DmaAdapter;
    if(!dmaAdapter) return NULL;
    result=VideoPortAllocateCommonBuffer(context,dmaAdapter,bytes,&address,
                                         cached,NULL);
    *physical=result?(NvU64)address.QuadPart:0;
    return result;
}

static void nvx_host_free_dma(void *context,void *dmaAdapter,NvU32 bytes,
                              void *virtualAddress,NvU64 physical,
                              NvBool cached)
{
    PHYSICAL_ADDRESS address;
    (void)dmaAdapter;
    if(!context||!virtualAddress||!bytes) return;
    address.QuadPart=physical;
    VideoPortFreeCommonBuffer(context,bytes,virtualAddress,address,cached);
}

NV_STATUS nvx_openrm_get_os_services(NVX_OPENRM_OS_SERVICES *services,
                                     NvU32 bytes,void *deviceExtension)
{
    (void)services;
    (void)bytes;
    (void)deviceExtension;
    return NVX_OPENRM_OS_NOT_SUPPORTED;
}
void nvx_openrm_init_os_services(NVX_OPENRM_OS_SERVICES *services,
                                 void *deviceExtension)
{
    (void)deviceExtension;
    if (services)
        VideoPortZeroMemory(services, sizeof(*services));
    if (services) {
        services->Size=sizeof(*services);
        services->Version=NVX_OPENRM_OS_ABI_VERSION;
        services->AllocateDma=nvx_host_alloc_dma;
        services->FreeDma=nvx_host_free_dma;
    }
}
#else
/* The XP miniport calls the native VideoPort exports. The Win98 VxD links
 * these same calls to videoprt_shim.c, which translates them to VMM services.
 * This is the Linux/OpenRM -> VideoPort -> NT/VMM compatibility boundary. */
static NvU32 nvx_os_read_pci(void *context,NvU32 offset,void *buffer,NvU32 bytes)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)context;
    if(!dev||!buffer||offset>256U||bytes>256U-offset) return 0;
#if defined(NVX_NT31)
    return NvxNt31ReadPciConfig(dev->PciBusNumber,dev->PciSlot,buffer,
                                offset,bytes);
#else
    return VideoPortGetBusData(dev,PCIConfiguration,dev->PciSlot,buffer,
                               offset,bytes);
#endif
}

static NvU32 nvx_os_write_pci(void *context,NvU32 offset,const void *buffer,
                             NvU32 bytes)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)context;
    if(!dev||!buffer||offset>256U||bytes>256U-offset) return 0;
#if defined(NVX_NT31)
    return NvxNt31WritePciConfig(dev->PciBusNumber,dev->PciSlot,
                                 (PVOID)buffer,offset,bytes);
#else
    return VideoPortSetBusData(dev,PCIConfiguration,dev->PciSlot,
                               (PVOID)buffer,offset,bytes);
#endif
}

static void *nvx_os_get_bar(void *context,NvU32 bar,NvU32 *bytes)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)context;
    if(bytes) *bytes=0;
    if(!dev||bar!=0) return NULL;
    /* The existing XP discovery path maps BAR0 before RM initialization. */
    if(bytes) *bytes=dev->Bar0Length;
    return dev->Bar0MmioVirtual;
}

static void *nvx_os_map_physical(void *context,NvU64 physical,NvU32 bytes,
                                 NvU32 mappingFlags)
{
    PHYSICAL_ADDRESS address;
    ULONG length=bytes;
    ULONG inIoSpace=mappingFlags;
    PVOID virtualAddress=NULL;
    if(!context||!physical||!bytes||
       (mappingFlags&~(VIDEO_MEMORY_SPACE_P6CACHE))||
       physical>(NvU64)~(NvU64)0-bytes)
        return NULL;
#if defined(__VXDKERNEL__)
    /* The Win98 VMM mapping shim currently accepts only 32-bit physical BARs. */
    if(physical>0xffffffffULL) return NULL;
#endif
    address.QuadPart=(LONGLONG)physical;
    if(VideoPortMapMemory(context,address,&length,&inIoSpace,&virtualAddress)
       !=NO_ERROR)
        return NULL;
    if(length<bytes) {
        VideoPortUnmapMemory(context,virtualAddress,NULL);
        return NULL;
    }
    return virtualAddress;
}

static NvBool nvx_os_unmap_physical(void *context,void *virtualAddress)
{
    return context&&virtualAddress&&
        VideoPortUnmapMemory(context,virtualAddress,NULL)==NO_ERROR;
}

static void *nvx_os_alloc(void *context,NvU32 bytes,NvU32 tag)
{
    if(!context||!bytes) return NULL;
    return VideoPortAllocatePool(context,VpNonPagedPool,bytes,tag);
}

static void nvx_os_free(void *context,void *memory)
{
    if(context&&memory) VideoPortFreePool(context,memory);
}

static void *nvx_os_alloc_dma(void *context,void *dmaAdapter,NvU32 bytes,
                              NvU64 *physical,NvBool cached)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)context;
    PHYSICAL_ADDRESS address;
    PVOID result;
    if(!dev||!bytes||!physical) return NULL;
    if(!dmaAdapter) dmaAdapter=dev->DmaAdapter;
    if(!dmaAdapter) return NULL;
    result=VideoPortAllocateCommonBuffer(context,dmaAdapter,bytes,&address,
                                         cached,NULL);
    if(result) *physical=(NvU64)address.QuadPart;
    else *physical=0;
    return result;
}

static void nvx_os_free_dma(void *context,void *dmaAdapter,NvU32 bytes,
                            void *virtualAddress,NvU64 physical,NvBool cached)
{
    PNVX_DEVICE_EXTENSION dev=(PNVX_DEVICE_EXTENSION)context;
    PHYSICAL_ADDRESS address;
    if(!dmaAdapter&&dev) dmaAdapter=dev->DmaAdapter;
    (void)dmaAdapter; /* VideoPortFreeCommonBuffer keys on the device extension. */
    if(!context||!virtualAddress||!bytes) return;
    address.QuadPart=(LONGLONG)physical;
    VideoPortFreeCommonBuffer(context,bytes,virtualAddress,address,cached);
}

NV_STATUS nvx_openrm_get_os_services(NVX_OPENRM_OS_SERVICES *services,
                                     NvU32 bytes,void *deviceExtension)
{
    if(!services||bytes<sizeof(*services)||!deviceExtension)
        return NVX_OPENRM_OS_NOT_SUPPORTED;
    services->Size=sizeof(*services);
    services->Version=NVX_OPENRM_OS_ABI_VERSION;
    services->ReadPciConfig=nvx_os_read_pci;
    services->WritePciConfig=nvx_os_write_pci;
    services->GetMappedBar=nvx_os_get_bar;
    services->MapPhysicalMemory=nvx_os_map_physical;
    services->UnmapPhysicalMemory=nvx_os_unmap_physical;
    services->AllocateNonPaged=nvx_os_alloc;
    services->FreeNonPaged=nvx_os_free;
    services->AllocateDma=nvx_os_alloc_dma;
    services->FreeDma=nvx_os_free_dma;
    services->DelayMicroseconds=nvx_stall_us;
    services->ReadTimestamp=NULL; /* TSC frequency is not calibrated yet. */
    return NV_OK;
}

void nvx_openrm_init_os_services(NVX_OPENRM_OS_SERVICES *services,
                                 void *deviceExtension)
{
    if (!services)
        return;
    VideoPortZeroMemory(services, sizeof(*services));
    (void)nvx_openrm_get_os_services(services, sizeof(*services),
                                     deviceExtension);
}
#endif

NvU32 nvx_reg_read32(const void *base, NvU32 offset)
{
    if (!base) return 0xFFFFFFFFU;
    return VideoPortReadRegisterUlong((PULONG)((const UCHAR *)base + offset));
}

void nvx_reg_write32(void *base, NvU32 offset, NvU32 val)
{
    if (!base) return;
    VideoPortWriteRegisterUlong((PULONG)((UCHAR *)base + offset), val);
}

NvU8 nvx_reg_read08(const void *base, NvU32 offset)
{
    if (!base) return 0xFFU;
    return VideoPortReadRegisterUchar((PUCHAR)((const UCHAR *)base + offset));
}

void nvx_reg_write08(void *base, NvU32 offset, NvU8 val)
{
    if (!base) return;
    VideoPortWriteRegisterUchar((PUCHAR)((UCHAR *)base + offset), val);
}

void nvx_stall_us(NvU32 microseconds)
{
    VideoPortStallExecution(microseconds);
}

void nvx_delay_ms(NvU32 milliseconds)
{
    NvU32 i;
    for (i = 0; i < milliseconds; i++) {
        VideoPortStallExecution(1000);
    }
}

void nvx_mem_copy(void *dst, const void *src, NvLength bytes)
{
    if (!dst || !src || !bytes) return;
    VideoPortMoveMemory(dst, (PVOID)src, (ULONG)bytes);
}

void nvx_mem_zero(void *dst, NvLength bytes)
{
    if (!dst || !bytes) return;
    VideoPortZeroMemory(dst, (ULONG)bytes);
}

int nvx_msgq_notify_remote(int isRead, void *pArg)
{
    if (isRead == FCN_FLAG_NOTIFY_MSG_WRITE && pArg != NULL) {
        PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)pArg;
        if (dev->Bar0MmioVirtual != NULL) {
            VideoPortWriteRegisterUlong((PULONG)((PUCHAR)dev->Bar0MmioVirtual + 0x110c00), 0);
        }
    }
    return 0;
}

NvBool nvx_falcon_wait_idle(const void *bar0, NvU32 falconBase, NvU32 timeoutUs)
{
    NvU32 elapsed = 0;
    if (!bar0) return NV_FALSE;

    while (elapsed < timeoutUs) {
        /* NV_PFALCON_FALCON_DMACTL (0x10c) bit 1 (DMEM scrubbing) and bit 2 (IMEM scrubbing) */
        NvU32 dmactl = nvx_reg_read32(bar0, falconBase + 0x10c);
        if ((dmactl & 0x6) == 0) {
            return NV_TRUE;
        }
        nvx_stall_us(10);
        elapsed += 10;
    }
    return NV_FALSE;
}

/* kernel_channel.c::_kchannelSendChannelAllocRpc fixes USERD page/index to
 * the host-reserved ChID. kernel_fifo_ga100.c::kfifoGenerateWorkSubmitToken
 * encodes runlist and ChID with these published hardware fields. */
#include <alloc/alloc_channel.h>
#include <swref/published/ampere/ga100/dev_ctrl.h>
NvBool nvx_openrm_channel_identity(NvU32 channelId,NvU32 runlistId,
                                  NvU32 *allocationFlags,NvU32 *submitToken)
{
    if(!allocationFlags||!submitToken||channelId>=4096U||runlistId>=128U)
        return NV_FALSE;
    *allocationFlags=0x20U|
        DRF_DEF(OS04,_FLAGS,_CHANNEL_USERD_INDEX_PAGE_FIXED,_TRUE)|
        DRF_NUM(OS04,_FLAGS,_CHANNEL_USERD_INDEX_PAGE_VALUE,channelId/8U)|
        DRF_NUM(OS04,_FLAGS,_CHANNEL_USERD_INDEX_VALUE,channelId%8U);
    return nvx_openrm_work_submit_token(channelId,runlistId,submitToken)==NV_OK;
}

/* Descriptor construction follows kchannelAllocMem_GM107 and
 * _kchannelSendChannelAllocRpc. The backing allocation stays XP-owned.
 * Crucially RAMFC is a 512-byte subdescriptor at offset ZERO of RAMIN. */
#include <swref/published/maxwell/gm107/dev_ram.h>
#include <kernel/os/nv_memory_type.h>
NvBool nvx_openrm_channel_memory(NV_CHANNEL_ALLOC_PARAMS *p,NvU64 instance,
    NvU64 userd,NvU64 methods,NvU64 notifier)
{
    NV_MEMORY_DESC_PARAMS *d[5];
    NvU64 base[5]={instance,instance,userd,methods,notifier};
    NvU64 size[5]={NV_RAMIN_ALLOC_SIZE,DRF_SIZE(NV_RAMIN_RAMFC)/8,0x200,0x2000,0x1000};
    if(!p||(instance&(NV_RAMIN_ALLOC_SIZE-1U))||(userd&0x1ffU)||
       (methods&0xfffU)||(notifier&0xfffU)) return NV_FALSE;
    for(unsigned i=0;i<5;i++) if(!base[i]||base[i]>~(NvU64)0-size[i]) return NV_FALSE;
    if(userd<instance+NV_RAMIN_ALLOC_SIZE&&instance<userd+0x200U) return NV_FALSE;
    if(methods<instance+NV_RAMIN_ALLOC_SIZE&&instance<methods+0x2000U) return NV_FALSE;
    if(notifier<instance+NV_RAMIN_ALLOC_SIZE&&instance<notifier+0x1000U) return NV_FALSE;
    if(userd<methods+0x2000U&&methods<userd+0x200U) return NV_FALSE;
    if(userd<notifier+0x1000U&&notifier<userd+0x200U) return NV_FALSE;
    if(methods<notifier+0x1000U&&notifier<methods+0x2000U) return NV_FALSE;
    d[0]=&p->instanceMem;d[1]=&p->ramfcMem;d[2]=&p->userdMem;
    d[3]=&p->mthdbufMem;d[4]=&p->errorNotifierMem;
    for(unsigned i=0;i<5;i++) {
        d[i]->base=base[i];d[i]->size=size[i];
        d[i]->addressSpace=1; /* ADDR_SYSMEM */
        d[i]->cacheAttrib=NV_MEMORY_CACHED; /* VideoPort common buffer is coherent. */
    }
    return NV_TRUE;
}
