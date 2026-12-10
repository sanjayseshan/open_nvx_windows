#include "wddm_shim_abi.h"

/*
 * WDDM-to-Gallium-Nine winsys shim.
 * Routes Nine/Mesa BO allocation, lock/unlock, command submission, and present
 * through D3DDDI_DEVICECALLBACKS (pfnAllocateCb, pfnLockCb, pfnRenderCb, pfnPresentCb).
 */

int32_t nvx_wddm_winsys_alloc(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, void *pAllocData)
{
    if (!cb || !cb->pfnAllocateCb)
        return (int32_t)0x80004001L; /* E_NOTIMPL */
    typedef int32_t (__stdcall *PFN_ALLOC)(HANDLE, void *);
    return ((PFN_ALLOC)cb->pfnAllocateCb)(hRtDevice, pAllocData);
}

int32_t nvx_wddm_winsys_lock(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, void *pLockData)
{
    if (!cb || !cb->pfnLockCb)
        return (int32_t)0x80004001L;
    typedef int32_t (__stdcall *PFN_LOCK)(HANDLE, void *);
    return ((PFN_LOCK)cb->pfnLockCb)(hRtDevice, pLockData);
}

int32_t nvx_wddm_winsys_unlock(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, const void *pUnlockData)
{
    if (!cb || !cb->pfnUnlockCb)
        return (int32_t)0x80004001L;
    typedef int32_t (__stdcall *PFN_UNLOCK)(HANDLE, const void *);
    return ((PFN_UNLOCK)cb->pfnUnlockCb)(hRtDevice, pUnlockData);
}

int32_t nvx_wddm_winsys_submit(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, void *pRenderData)
{
    if (!cb || !cb->pfnRenderCb)
        return (int32_t)0x80004001L;
    typedef int32_t (__stdcall *PFN_RENDER)(HANDLE, void *);
    return ((PFN_RENDER)cb->pfnRenderCb)(hRtDevice, pRenderData);
}

int32_t nvx_wddm_winsys_present(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, const void *pPresentData)
{
    if (!cb || !cb->pfnPresentCb)
        return (int32_t)0x80004001L;
    typedef int32_t (__stdcall *PFN_PRESENT)(HANDLE, const void *);
    return ((PFN_PRESENT)cb->pfnPresentCb)(hRtDevice, pPresentData);
}
