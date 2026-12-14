#include "wddm_shim_abi.h"

/*
 * Minimal WDDM 1.0 D3D9Ex User-Mode Driver (UMD) shim.
 * Bridges D3DDDI_ADAPTERFUNCS / D3DDDI_DEVICEFUNCS to Gallium Nine / Mesa.
 */

#ifndef S_OK
#define S_OK ((int32_t)0L)
#endif

#ifndef E_NOTIMPL
#define E_NOTIMPL ((int32_t)0x80004001L)
#endif

#ifndef E_INVALIDARG
#define E_INVALIDARG ((int32_t)0x80070057L)
#endif

static int32_t __stdcall NvxUmdGetCaps(HANDLE hAdapter, const void *pData)
{
    (void)hAdapter;
    (void)pData;
    return S_OK;
}

typedef struct _NVX_UMD_DEVICE {
    HANDLE hAdapter;
    HANDLE hRtDevice;
    const D3DDDI_DEVICECALLBACKS *pCallbacks;
} NVX_UMD_DEVICE;

static NVX_UMD_DEVICE g_NvxUmdDevice;

extern int32_t nvx_wddm_winsys_alloc(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, void *pAllocData);
extern int32_t nvx_wddm_winsys_lock(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, void *pLockData);
extern int32_t nvx_wddm_winsys_unlock(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, const void *pUnlockData);
extern int32_t nvx_wddm_winsys_present(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, const void *pPresentData);
extern int32_t nvx_wddm_winsys_submit(HANDLE hRtDevice, const D3DDDI_DEVICECALLBACKS *cb, void *pRenderData);

static int32_t __stdcall NvxUmdCreateResource(HANDLE hDevice, void *pResource)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnAllocateCb)
        return nvx_wddm_winsys_alloc(dev->hRtDevice, dev->pCallbacks, pResource);
    return S_OK;
}

static int32_t __stdcall NvxUmdOpenResource(HANDLE hDevice, void *pResource)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnAllocateCb)
        return nvx_wddm_winsys_alloc(dev->hRtDevice, dev->pCallbacks, pResource);
    return S_OK;
}

static int32_t __stdcall NvxUmdDestroyResource(HANDLE hDevice, HANDLE hResource)
{
    (void)hDevice;
    (void)hResource;
    return S_OK;
}

static int32_t __stdcall NvxUmdLock(HANDLE hDevice, void *pData)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnLockCb)
        return nvx_wddm_winsys_lock(dev->hRtDevice, dev->pCallbacks, pData);
    return S_OK;
}

static int32_t __stdcall NvxUmdUnlock(HANDLE hDevice, const void *pData)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnUnlockCb)
        return nvx_wddm_winsys_unlock(dev->hRtDevice, dev->pCallbacks, pData);
    return S_OK;
}

static int32_t __stdcall NvxUmdPresent(HANDLE hDevice, const void *pData)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnPresentCb)
        return nvx_wddm_winsys_present(dev->hRtDevice, dev->pCallbacks, pData);
    return S_OK;
}

static int32_t __stdcall NvxUmdBlt(HANDLE hDevice, const void *pData)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnRenderCb)
        return nvx_wddm_winsys_submit(dev->hRtDevice, dev->pCallbacks, (void *)pData);
    return S_OK;
}

static int32_t __stdcall NvxUmdColorFill(HANDLE hDevice, const void *pData)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnRenderCb)
        return nvx_wddm_winsys_submit(dev->hRtDevice, dev->pCallbacks, (void *)pData);
    return S_OK;
}

static int32_t __stdcall NvxUmdSetRenderTarget(HANDLE hDevice, const void *pData)
{
    (void)hDevice;
    (void)pData;
    return S_OK;
}

static int32_t __stdcall NvxUmdDrawPrimitive(HANDLE hDevice, const void *pData, const void *pFlagUM)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    (void)pFlagUM;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnRenderCb)
        return nvx_wddm_winsys_submit(dev->hRtDevice, dev->pCallbacks, (void *)pData);
    return S_OK;
}

static int32_t __stdcall NvxUmdDrawIndexedPrimitive(HANDLE hDevice, const void *pData)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnRenderCb)
        return nvx_wddm_winsys_submit(dev->hRtDevice, dev->pCallbacks, (void *)pData);
    return S_OK;
}

static int32_t __stdcall NvxUmdFlush(HANDLE hDevice)
{
    NVX_UMD_DEVICE *dev = (NVX_UMD_DEVICE *)hDevice;
    if (dev && dev->pCallbacks && dev->pCallbacks->pfnRenderCb)
        return nvx_wddm_winsys_submit(dev->hRtDevice, dev->pCallbacks, NULL);
    return S_OK;
}

static int32_t __stdcall NvxUmdDestroyDevice(HANDLE hDevice)
{
    (void)hDevice;
    return S_OK;
}

static int32_t __stdcall NvxUmdCreateDevice(HANDLE hAdapter, D3DDDIARG_CREATEDEVICE *pCreateData)
{
    (void)hAdapter;
    if (!pCreateData || !pCreateData->pDeviceFuncs)
        return E_INVALIDARG;

    D3DDDI_DEVICEFUNCS *df = pCreateData->pDeviceFuncs;
    df->pfnCreateResource = (void *)NvxUmdCreateResource;
    df->pfnOpenResource = (void *)NvxUmdOpenResource;
    df->pfnDestroyResource = (void *)NvxUmdDestroyResource;
    df->pfnLock = (void *)NvxUmdLock;
    df->pfnUnlock = (void *)NvxUmdUnlock;
    df->pfnPresent = (void *)NvxUmdPresent;
    df->pfnBlt = (void *)NvxUmdBlt;
    df->pfnColorFill = (void *)NvxUmdColorFill;
    df->pfnSetRenderTarget = (void *)NvxUmdSetRenderTarget;
    df->pfnDrawPrimitive = (void *)NvxUmdDrawPrimitive;
    df->pfnDrawIndexedPrimitive = (void *)NvxUmdDrawIndexedPrimitive;
    df->pfnFlush = (void *)NvxUmdFlush;
    df->pfnDestroyDevice = (void *)NvxUmdDestroyDevice;

    g_NvxUmdDevice.hAdapter = hAdapter;
    g_NvxUmdDevice.hRtDevice = pCreateData->hDevice;
    g_NvxUmdDevice.pCallbacks = (const D3DDDI_DEVICECALLBACKS *)pCreateData->pCallbacks;

    pCreateData->hDevice = (HANDLE)&g_NvxUmdDevice;
    return S_OK;
}

static int32_t __stdcall NvxUmdCloseAdapter(HANDLE hAdapter)
{
    (void)hAdapter;
    return S_OK;
}

__declspec(dllexport) int32_t __stdcall OpenAdapter(D3DDDIARG_OPENADAPTER *pOpenAdapter)
{
    if (!pOpenAdapter || !pOpenAdapter->pAdapterFuncs)
        return E_INVALIDARG;

    D3DDDI_ADAPTERFUNCS *funcs = (D3DDDI_ADAPTERFUNCS *)pOpenAdapter->pAdapterFuncs;
    funcs->pfnGetCaps = (void *)NvxUmdGetCaps;
    funcs->pfnCreateDevice = (void *)NvxUmdCreateDevice;
    funcs->pfnCloseAdapter = (void *)NvxUmdCloseAdapter;

    pOpenAdapter->hAdapter = (HANDLE)1;
    pOpenAdapter->DriverVersion = 0x00090000; /* D3D9Ex / WDDM 1.0 */
    return S_OK;
}
