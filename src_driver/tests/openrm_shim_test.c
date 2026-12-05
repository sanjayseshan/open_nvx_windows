#include "host_videoport.h"
#include "nvx_openrm_shim.h"
#include "nvx_gsp.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Host-only container allocation. Production links NvPort memory_tracking. */
void *portMemAllocNonPaged(NvLength bytes) { return malloc((size_t)bytes); }
void *portMemAllocPaged(NvLength bytes) { return malloc((size_t)bytes); }
void portMemFree(void *memory) { free(memory); }

static PULONG invalidateRegister;
static int holdInvalidate;

ULONG VideoPortReadRegisterUlong(PULONG p)
{
    return *p;
}

VOID VideoPortWriteRegisterUlong(PULONG p, ULONG v)
{
    *p = (p==invalidateRegister&&!holdInvalidate) ? v&~0x80000000U : v;
}

UCHAR VideoPortReadRegisterUchar(PUCHAR p)
{
    return *p;
}

VOID VideoPortWriteRegisterUchar(PUCHAR p, UCHAR v)
{
    *p = v;
}

VOID VideoPortMoveMemory(PVOID d, PVOID s, ULONG l)
{
    memmove(d, s, l);
}

VOID VideoPortZeroMemory(PVOID d, ULONG l)
{
    memset(d, 0, l);
}

VOID VideoPortStallExecution(ULONG us)
{
    (void)us;
}

PVOID VideoPortAllocateCommonBuffer(PVOID extension,PVOID adapter,ULONG bytes,
                                    PPHYSICAL_ADDRESS physical,BOOLEAN cached,
                                    PVOID reserved)
{
    (void)extension;
    (void)reserved;
    assert(adapter==(PVOID)1 && !cached);
    physical->QuadPart=0x12345000;
    return malloc(bytes);
}

VOID VideoPortFreeCommonBuffer(PVOID extension,ULONG bytes,PVOID buffer,
                               PHYSICAL_ADDRESS physical,BOOLEAN cached)
{
    (void)extension;
    (void)bytes;
    (void)physical;
    assert(!cached);
    free(buffer);
}

static void test_openrm_dma_services(void)
{
    NVX_DEVICE_EXTENSION owner={0};
    NVX_OPENRM_OS_SERVICES services;
    NvU64 physical=0;
    void *buffer;

    owner.DmaAdapter=(PVOID)1;
    nvx_openrm_init_os_services(&services,&owner);
    assert(services.Size==sizeof(services));
    assert(services.Version==NVX_OPENRM_OS_ABI_VERSION);
    assert(services.AllocateDma && services.FreeDma);
    buffer=services.AllocateDma(&owner,NULL,4096,&physical,NV_FALSE);
    assert(buffer && physical==0x12345000);
    services.FreeDma(&owner,NULL,4096,buffer,physical,NV_FALSE);
}

static void test_register_access(void)
{
    uint32_t fake_bar0[1024];
    memset(fake_bar0, 0, sizeof(fake_bar0));

    GPU_REG_WR32(fake_bar0, 0x100, 0x12345678);
    assert(GPU_REG_RD32(fake_bar0, 0x100) == 0x12345678);

    GPU_REG_WR08(fake_bar0, 0x200, 0xAB);
    assert(GPU_REG_RD08(fake_bar0, 0x200) == 0xAB);

    /* Null base safety */
    assert(GPU_REG_RD32(NULL, 0x100) == 0xFFFFFFFFU);
    assert(GPU_REG_RD08(NULL, 0x100) == 0xFFU);
    GPU_REG_WR32(NULL, 0x100, 0x42);
    GPU_REG_WR08(NULL, 0x100, 0x42);
}

static void test_memory_ops(void)
{
    char src[32] = "OpenRM Unified Hardware HAL";
    char dst[32];
    memset(dst, 0, sizeof(dst));

    nvx_mem_copy(dst, src, strlen(src) + 1);
    assert(strcmp(dst, src) == 0);

    nvx_mem_zero(dst, sizeof(dst));
    for (size_t i = 0; i < sizeof(dst); i++) {
        assert(dst[i] == 0);
    }
}

static void test_msgq_notification(void)
{
    NVX_DEVICE_EXTENSION dev;
    uint32_t fake_bar0[0x111000 / 4];
    memset(&dev, 0, sizeof(dev));
    memset(fake_bar0, 0, sizeof(fake_bar0));

    dev.Bar0MmioVirtual = fake_bar0;

    /* Read notify should be no-op */
    assert(nvx_msgq_notify_remote(FCN_FLAG_NOTIFY_MSG_READ, &dev) == 0);

    /* Write notify should ring doorbell at 0x110c00 */
    assert(nvx_msgq_notify_remote(FCN_FLAG_NOTIFY_MSG_WRITE, &dev) == 0);
    assert(fake_bar0[0x110c00 / 4] == 0);
}


static void test_openrm_channel_memory(void)
{
    NV_CHANNEL_ALLOC_PARAMS channel={0};
    assert(nvx_openrm_channel_memory(&channel,0x100000,0x200000,0x300000,0x400000));
    assert(channel.instanceMem.base==0x100000 && channel.instanceMem.size==0x1000);
    assert(channel.ramfcMem.base==0x100000 && channel.ramfcMem.size==0x200);
    assert(channel.userdMem.base==0x200000 && channel.userdMem.size==0x200);
    assert(channel.mthdbufMem.base==0x300000 && channel.mthdbufMem.size==0x2000);
    assert(channel.errorNotifierMem.base==0x400000 && channel.errorNotifierMem.size==0x1000);
    assert(channel.instanceMem.cacheAttrib==0 && channel.userdMem.cacheAttrib==0);
    assert(channel.ramfcMem.cacheAttrib==0 && channel.errorNotifierMem.cacheAttrib==0);
    assert(!nvx_openrm_channel_memory(&channel,0x100000,0x100100,0x300000,0x400000));
}

static void test_openrm_kick_order(void)
{
    static uint32_t fake_bar0[0x30100/4];
    memset(fake_bar0,0,sizeof(fake_bar0));
    assert(nvx_openrm_kick(fake_bar0,sizeof(fake_bar0),0x500,9,0x70009)==NV_OK);
    assert(fake_bar0[0x30090/4]==0x70009);
    assert(fake_bar0[(0x500+0x90)/4]==9);
    assert(nvx_openrm_kick(fake_bar0,0x30090,0x500,9,0x70009)!=NV_OK);
}

static void test_falcon_idle(void)
{
    uint32_t fake_bar0[0x200 / 4];
    memset(fake_bar0, 0, sizeof(fake_bar0));

    /* Idle condition: dmactl scrubbing bits 0x6 are clear */
    fake_bar0[0x10c / 4] = 0x0;
    assert(nvx_falcon_wait_idle(fake_bar0, 0, 100) == NV_TRUE);

    /* Busy condition: bit 1 set (scrubbing in progress) */
    fake_bar0[0x10c / 4] = 0x2;
    assert(nvx_falcon_wait_idle(fake_bar0, 0, 50) == NV_FALSE);
}

static void test_external_invalidate(void)
{
    static NvU32 bar[0xbc0000/4];
    invalidateRegister=&bar[0xb830b0/4];
    assert(nvx_openrm_invalidate_external(bar,sizeof(bar),0x12345000)==NV_OK);
    assert(bar[0xb830a0/4]==0x123452U);
    assert(bar[0xb830a4/4]==0);
    assert(bar[0xb830b0/4]==0x100c1U);
    holdInvalidate=1;
    assert(nvx_openrm_invalidate_external(bar,sizeof(bar),0x23456000)==NV_ERR_TIMEOUT);
    bar[0xb830b0/4]=0;
    holdInvalidate=0;
    assert(nvx_openrm_invalidate_external(bar,sizeof(bar),0x23456000)==NV_OK);
    assert(bar[0xb830a0/4]==0x234562U);
    assert(nvx_openrm_invalidate_external(bar,sizeof(bar),0x23456001)==NV_ERR_INVALID_ARGUMENT);
    invalidateRegister=NULL;
}

int main(void)
{
    NvU32 flags=0,token=0;
    assert(nvx_openrm_channel_identity(3,0,&flags,&token));
    assert(flags==0x00200320U && token==3U);
    assert(nvx_openrm_channel_identity(8,5,&flags,&token));
    assert(flags==0x00201020U && token==0x00050008U);
    assert(nvx_openrm_channel_identity(34,0,&flags,&token));
    assert(flags==0x00204220U && token==34U);
    assert(!nvx_openrm_channel_identity(4096,0,&flags,&token));
    assert(!nvx_openrm_channel_identity(3,128,&flags,&token));
    assert(!nvx_openrm_channel_identity(3,0,NULL,&token));

    test_external_invalidate();
    test_register_access();
    test_memory_ops();
    test_msgq_notification();
    test_falcon_idle();
    test_openrm_channel_memory();
    test_openrm_kick_order();
    test_openrm_dma_services();
    printf("OpenRM HAL shim tests passed: MMIO, descriptor layout/cache, kick order, MsgQ and Falcon idle.\n");
    return 0;
}
