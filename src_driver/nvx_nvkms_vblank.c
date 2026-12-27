/*
 * Forward NVKMS' real per-head vblank callback (NV9010_VBLANK_CALLBACK, registered through nvApiHeadRegisterVBlankCallback) to the WDDM
 * display miniport, which turns it into DXGK_INTERRUPT_CRTC_VSYNC. Compiled with the NVKMS objects (compile_nvkms_manifest.sh); nothing
 * references it outside the WDDM hosted build, so --gc-sections drops it elsewhere. Uses only the upstream NVKMS API; no RM changes.
 */
#include <nvkms-types.h>
#include <nvkms-modeset.h>
#include <nvkms-rmapi.h>
#include <ctrl/ctrl2080/ctrl2080fb.h>
#include <nvkms-utils.h>
#include <nvos.h>
#include <class/cl0040.h> /* NV01_MEMORY_LOCAL_USER */

extern void nvx_nvkms_lock_enter(void);
extern void nvx_nvkms_lock_leave(void);

#define NVX_VBLANK_HEADS 2
static NVVBlankCallbackPtr g_NvxVblankCb[NVX_VBLANK_HEADS];
void (*nvx_wddm_vblank_hook)(unsigned head);

static void NvxVblankProc(NVDispEvoRec *pDispEvo, NVVBlankCallbackPtr pCb)
{
    (void)pDispEvo;
    if (nvx_wddm_vblank_hook && pCb && pCb->apiHead < NVX_VBLANK_HEADS)
        nvx_wddm_vblank_hook(pCb->apiHead);
}

/* Returns 1 when a real vblank callback is registered for the (active) head, -1 when RM rejected it. */
int nvx_nvkms_vblank_register(unsigned head)
{
    NVDevEvoPtr pDevEvo;
    int ok;
    if (head >= NVX_VBLANK_HEADS) return 0;
    nvx_nvkms_lock_enter();
    if (!g_NvxVblankCb[head]) {
        FOR_ALL_EVO_DEVS(pDevEvo) {
            NVDispEvoPtr pDispEvo;
            NvU32 i;
            FOR_ALL_EVO_DISPLAYS(pDispEvo, i, pDevEvo) {
                if (head < pDevEvo->numApiHeads && nvApiHeadIsActive(pDispEvo, head)) {
                    g_NvxVblankCb[head] = nvApiHeadRegisterVBlankCallback(pDispEvo, head, NvxVblankProc, NULL, 1);
                    break;
                }
            }
            if (g_NvxVblankCb[head]) break;
        }
    }
    ok = g_NvxVblankCb[head] != NULL;
    if (ok) {   /* NVKMS hands back a callback record even when RM rejected NV9010_VBLANK_CALLBACK; its handle tells. */
        FOR_ALL_EVO_DEVS(pDevEvo) {
            NVDispEvoPtr pDispEvo;
            NvU32 i;
            FOR_ALL_EVO_DISPLAYS(pDispEvo, i, pDevEvo) {
                if (head < pDevEvo->numApiHeads && nvApiHeadIsActive(pDispEvo, head) &&
                    pDispEvo->apiHeadState[head].rmVBlankCallbackHandle == 0) {
                    nvApiHeadUnregisterVBlankCallback(pDispEvo, g_NvxVblankCb[head]);
                    g_NvxVblankCb[head] = NULL;
                    ok = -1;
                }
                break;
            }
            break;
        }
    }
    nvx_nvkms_lock_leave();
    return ok;
}

/* Real framebuffer size from RM through NVKMS' own kernel RM client (NV2080_CTRL_CMD_FB_GET_INFO_V2): out[0]=RAM_SIZE KiB, out[1]=TOTAL_RAM_SIZE KiB,
 * out[2]=USABLE_RAM_SIZE KiB, out[3]=BAR1_SIZE (RM units, logged raw). Returns 1 on success. */
int nvx_nvkms_query_fb(unsigned long long out[4])
{
    static NV2080_CTRL_FB_GET_INFO_V2_PARAMS p;
    NVDevEvoPtr pDevEvo;
    int ok = 0;
    nvx_nvkms_lock_enter();
    FOR_ALL_EVO_DEVS(pDevEvo) {
        NVDispEvoPtr pDispEvo;
        NvU32 i;
        FOR_ALL_EVO_DISPLAYS(pDispEvo, i, pDevEvo) {
            NvU32 ret;
            NvU32 sd = pDispEvo->displayOwner;
            nvkms_memset(&p, 0, sizeof(p));
            p.fbInfoListSize = 4;
            p.fbInfoList[0].index = NV2080_CTRL_FB_INFO_INDEX_RAM_SIZE;
            p.fbInfoList[1].index = NV2080_CTRL_FB_INFO_INDEX_TOTAL_RAM_SIZE;
            p.fbInfoList[2].index = NV2080_CTRL_FB_INFO_INDEX_USABLE_RAM_SIZE;
            p.fbInfoList[3].index = NV2080_CTRL_FB_INFO_INDEX_BAR1_SIZE;
            ret = nvRmApiControl(nvEvoGlobal.clientHandle, pDevEvo->pSubDevices[sd]->handle,
                                 NV2080_CTRL_CMD_FB_GET_INFO_V2, &p, sizeof(p));
            if (ret == NVOS_STATUS_SUCCESS) {
                out[0] = p.fbInfoList[0].data; out[1] = p.fbInfoList[1].data;
                out[2] = p.fbInfoList[2].data; out[3] = p.fbInfoList[3].data;
                ok = 1;
            }
            break;
        }
        break;
    }
    nvx_nvkms_lock_leave();
    return ok;
}

/* Allocate `bytes` of real video memory through NVKMS' kernel RM client and map it for the CPU through BAR1 (same recipe as nvkms-lut.c /
 * nvkms-rm.c). Returns the RM memory handle (0 on failure); *pVa receives the kernel mapping. */
unsigned nvx_nvkms_alloc_vram(unsigned long long bytes, void **pVa)
{
    NV_MEMORY_ALLOCATION_PARAMS m = { };
    NVDevEvoPtr pDevEvo;
    unsigned handle = 0;
    nvx_nvkms_lock_enter();
    FOR_ALL_EVO_DEVS(pDevEvo) {
        NvU32 ret;
        void *va = NULL;
        handle = nvGenerateUnixRmHandle(&pDevEvo->handleAllocator);
        if (!handle) break;
        m.owner = NVKMS_RM_HEAP_ID;
        m.type = NVOS32_TYPE_IMAGE;
        m.size = bytes;
        m.attr = FLD_SET_DRF(OS32, _ATTR, _LOCATION, _VIDMEM, 0);
        m.attr2 = FLD_SET_DRF(OS32, _ATTR2, _GPU_CACHEABLE, _DEFAULT, 0);
        m.flags = NVOS32_ALLOC_FLAGS_ALIGNMENT_FORCE;
        m.alignment = 0x10000;
        ret = nvRmApiAlloc(nvEvoGlobal.clientHandle, pDevEvo->deviceHandle, handle, NV01_MEMORY_LOCAL_USER, &m);
        if (ret != NVOS_STATUS_SUCCESS) { nvFreeUnixRmHandle(&pDevEvo->handleAllocator, handle); handle = 0; break; }
        ret = nvRmApiMapMemory(nvEvoGlobal.clientHandle, pDevEvo->deviceHandle, handle, 0, bytes, &va, 0);
        if (ret != NVOS_STATUS_SUCCESS || !va) {
            nvRmApiFree(nvEvoGlobal.clientHandle, pDevEvo->deviceHandle, handle);
            nvFreeUnixRmHandle(&pDevEvo->handleAllocator, handle); handle = 0; break;
        }
        *pVa = va;
        break;
    }
    nvx_nvkms_lock_leave();
    return handle;
}

void nvx_nvkms_free_vram(unsigned handle, void *va)
{
    NVDevEvoPtr pDevEvo;
    if (!handle) return;
    nvx_nvkms_lock_enter();
    FOR_ALL_EVO_DEVS(pDevEvo) {
        nvRmApiUnmapMemory(nvEvoGlobal.clientHandle, pDevEvo->deviceHandle, handle, va, 0);
        nvRmApiFree(nvEvoGlobal.clientHandle, pDevEvo->deviceHandle, handle);
        nvFreeUnixRmHandle(&pDevEvo->handleAllocator, handle);
        break;
    }
    nvx_nvkms_lock_leave();
}

/* WDDM memory segment in real video memory (VirtualBox-style "VRAM segment": the primary is scanned out in place from its segment
 * offset). One RM allocation with the NVKMS scanout contract (nvkms-kapi.c: PRIMARY, pitch, contiguous, vidmem, GPU-uncached, 4 KiB
 * EVO alignment), owned by NVKMS' kernel RM client and mapped for the CPU through BAR1. *pClient receives that RM client so the
 * miniport can register display surfaces on it. Returns the RM memory handle, 0 on failure. */
unsigned nvx_nvkms_alloc_segment_vram(unsigned long long bytes, void **pVa, unsigned *pClient)
{
    NV_MEMORY_ALLOCATION_PARAMS m = { };
    NVDevEvoPtr pDevEvo;
    unsigned handle = 0;
    nvx_nvkms_lock_enter();
    FOR_ALL_EVO_DEVS(pDevEvo) {
        NvU32 ret;
        void *va = NULL;
        handle = nvGenerateUnixRmHandle(&pDevEvo->handleAllocator);
        if (!handle) break;
        m.owner = NVKMS_RM_HEAP_ID;
        m.type = NVOS32_TYPE_PRIMARY;
        m.size = bytes;
        m.attr = DRF_DEF(OS32, _ATTR, _FORMAT, _PITCH) | DRF_DEF(OS32, _ATTR, _LOCATION, _VIDMEM) |
                 DRF_DEF(OS32, _ATTR, _PHYSICALITY, _CONTIGUOUS);
        m.attr2 = DRF_DEF(OS32, _ATTR2, _GPU_CACHEABLE, _NO);
        m.flags = NVOS32_ALLOC_FLAGS_ALIGNMENT_FORCE | NVOS32_ALLOC_FLAGS_FORCE_MEM_GROWS_UP;
        m.alignment = 0x1000;
        ret = nvRmApiAlloc(nvEvoGlobal.clientHandle, pDevEvo->deviceHandle, handle, NV01_MEMORY_LOCAL_USER, &m);
        if (ret != NVOS_STATUS_SUCCESS) { nvFreeUnixRmHandle(&pDevEvo->handleAllocator, handle); handle = 0; break; }
        ret = nvRmApiMapMemory(nvEvoGlobal.clientHandle, pDevEvo->deviceHandle, handle, 0, bytes, &va, 0);
        if (ret != NVOS_STATUS_SUCCESS || !va) {
            nvRmApiFree(nvEvoGlobal.clientHandle, pDevEvo->deviceHandle, handle);
            nvFreeUnixRmHandle(&pDevEvo->handleAllocator, handle); handle = 0; break;
        }
        *pVa = va;
        *pClient = nvEvoGlobal.clientHandle;
        break;
    }
    nvx_nvkms_lock_leave();
    return handle;
}
