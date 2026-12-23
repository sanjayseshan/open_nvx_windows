#include "../driver.h"
#include "nvx_xp_ddi_abi.h"
#include <ddrawi.h>
#include <d3dhal.h>

#define NVX_XP_D3D9_BINDING_COUNT 32U

typedef struct _NVX_XP_D3D9_PROCESS_BINDING {
    DWORD ProcessId;
    DHPDEV Device;
} NVX_XP_D3D9_PROCESS_BINDING;

static HANDLE g_NvxXpD3d9BindingSemaphore;
static HANDLE g_NvxXpD3d9BrokerStateSemaphore;
static HANDLE g_NvxXpD3d9BrokerWaitSemaphore;
static PEVENT g_NvxXpD3d9BrokerEvent;
static DWORD g_NvxXpD3d9WorkerProcessId;
static DHPDEV g_NvxXpD3d9WorkerDevice;
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
static volatile LONG g_NvxXpD3d9NextContextId;
#endif
static NVX_XP_D3D9_PROCESS_BINDING
    g_NvxXpD3d9Bindings[NVX_XP_D3D9_BINDING_COUNT];

BOOL
NvxXpD3d9Initialize(VOID)
{
    if (!g_NvxXpD3d9BindingSemaphore)
        g_NvxXpD3d9BindingSemaphore = EngCreateSemaphore();
    if (!g_NvxXpD3d9BrokerStateSemaphore)
        g_NvxXpD3d9BrokerStateSemaphore = EngCreateSemaphore();
    if (!g_NvxXpD3d9BrokerWaitSemaphore)
        g_NvxXpD3d9BrokerWaitSemaphore = EngCreateSemaphore();
    if (!g_NvxXpD3d9BrokerEvent)
        (void)EngCreateEvent(&g_NvxXpD3d9BrokerEvent);
    if (!g_NvxXpD3d9BindingSemaphore ||
        !g_NvxXpD3d9BrokerStateSemaphore ||
        !g_NvxXpD3d9BrokerWaitSemaphore || !g_NvxXpD3d9BrokerEvent) {
        if (g_NvxXpD3d9BindingSemaphore)
            EngDeleteSemaphore(g_NvxXpD3d9BindingSemaphore);
        if (g_NvxXpD3d9BrokerStateSemaphore)
            EngDeleteSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
        if (g_NvxXpD3d9BrokerWaitSemaphore)
            EngDeleteSemaphore(g_NvxXpD3d9BrokerWaitSemaphore);
        if (g_NvxXpD3d9BrokerEvent)
            EngDeleteEvent(g_NvxXpD3d9BrokerEvent);
        g_NvxXpD3d9BindingSemaphore = NULL;
        g_NvxXpD3d9BrokerStateSemaphore = NULL;
        g_NvxXpD3d9BrokerWaitSemaphore = NULL;
        g_NvxXpD3d9BrokerEvent = NULL;
        return FALSE;
    }
    return TRUE;
}

VOID
NvxXpD3d9Shutdown(VOID)
{
    HANDLE semaphore = g_NvxXpD3d9BindingSemaphore;
    HANDLE brokerStateSemaphore = g_NvxXpD3d9BrokerStateSemaphore;
    HANDLE brokerWaitSemaphore = g_NvxXpD3d9BrokerWaitSemaphore;
    PEVENT brokerEvent = g_NvxXpD3d9BrokerEvent;
    g_NvxXpD3d9BindingSemaphore = NULL;
    g_NvxXpD3d9BrokerStateSemaphore = NULL;
    g_NvxXpD3d9BrokerWaitSemaphore = NULL;
    g_NvxXpD3d9BrokerEvent = NULL;
    if (semaphore)
        EngDeleteSemaphore(semaphore);
    if (brokerStateSemaphore)
        EngDeleteSemaphore(brokerStateSemaphore);
    if (brokerWaitSemaphore)
        EngDeleteSemaphore(brokerWaitSemaphore);
    if (brokerEvent)
        EngDeleteEvent(brokerEvent);
    g_NvxXpD3d9WorkerProcessId = 0;
    g_NvxXpD3d9WorkerDevice = NULL;
    ZeroMemory(g_NvxXpD3d9Bindings, sizeof(g_NvxXpD3d9Bindings));
}

BOOL
NvxXpD3d9RegisterWorker(DWORD processId, DHPDEV dhpdev)
{
    BOOL changed;
    if (!processId || !dhpdev || !g_NvxXpD3d9BrokerStateSemaphore)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    /* The miniport accepted this registration first, so it has already
     * enforced its one-worker rule and reaped any dead prior worker. */
    changed = g_NvxXpD3d9WorkerProcessId != processId ||
        g_NvxXpD3d9WorkerDevice != dhpdev;
    if (changed && g_NvxXpD3d9BrokerEvent)
        (void)EngSetEvent(g_NvxXpD3d9BrokerEvent);
    g_NvxXpD3d9WorkerProcessId = processId;
    g_NvxXpD3d9WorkerDevice = dhpdev;
    EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    return TRUE;
}

BOOL
NvxXpD3d9SignalWorker(DWORD processId, DHPDEV dhpdev)
{
    BOOL ok;
    if (!processId || !dhpdev || !g_NvxXpD3d9BrokerStateSemaphore ||
        !g_NvxXpD3d9BrokerEvent)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    ok = g_NvxXpD3d9WorkerProcessId == processId &&
        g_NvxXpD3d9WorkerDevice == dhpdev;
    if (ok)
        (void)EngSetEvent(g_NvxXpD3d9BrokerEvent);
    EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    return ok;
}

VOID
NvxXpD3d9UnregisterWorker(DWORD processId, DHPDEV dhpdev)
{
    if (!processId || !dhpdev || !g_NvxXpD3d9BrokerStateSemaphore)
        return;
    EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    if (g_NvxXpD3d9WorkerProcessId == processId &&
        g_NvxXpD3d9WorkerDevice == dhpdev) {
        g_NvxXpD3d9WorkerProcessId = 0;
        g_NvxXpD3d9WorkerDevice = NULL;
        if (g_NvxXpD3d9BrokerEvent)
            (void)EngSetEvent(g_NvxXpD3d9BrokerEvent);
    }
    EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
}

BOOL
NvxXpD3d9BeginBrokerWait(VOID)
{
    if (!g_NvxXpD3d9BrokerWaitSemaphore || !g_NvxXpD3d9BrokerEvent)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BrokerWaitSemaphore);
    EngClearEvent(g_NvxXpD3d9BrokerEvent);
    return TRUE;
}

BOOL
NvxXpD3d9WaitBrokerEvent(ULONG timeoutMs)
{
    LARGE_INTEGER timeout;
    if (!g_NvxXpD3d9BrokerEvent)
        return FALSE;
    timeout.QuadPart = -((LONGLONG)timeoutMs * 10000LL);
    return EngWaitForSingleObject(g_NvxXpD3d9BrokerEvent, &timeout);
}

VOID
NvxXpD3d9EndBrokerWait(VOID)
{
    if (g_NvxXpD3d9BrokerWaitSemaphore)
        EngReleaseSemaphore(g_NvxXpD3d9BrokerWaitSemaphore);
}

static BOOL
NvxXpD3d9WorkerReady(DHPDEV dhpdev)
{
    BOOL ready;
    if (!dhpdev || !g_NvxXpD3d9BrokerStateSemaphore)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    ready = g_NvxXpD3d9WorkerProcessId != 0 &&
        g_NvxXpD3d9WorkerDevice == dhpdev;
    EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    return ready;
}

#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
static DWORD WINAPI
NvxXpD3d9ContextCreate(LPD3DHAL_CONTEXTCREATEDATA data)
{
    LPDDRAWI_DDRAWSURFACE_LCL surface;
    LPDDRAWI_DDRAWSURFACE_GBL global;
    NVX_XPDM_D3D9_BROKER_CREATE_CONTEXT request;
    NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
    DWORD contextId, format;
    DHPDEV dhpdev;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    data->dwhContext = 0;
    surface = data->lpDDSLcl;
    if (!surface || !surface->lpGbl || !surface->lpSurfMore)
        return DDHAL_DRIVER_HANDLED;
    global = surface->lpGbl;
    if (!global->wWidth || !global->wHeight ||
        global->wWidth > 8192U || global->wHeight > 8192U ||
        global->lPitch <= 0 || !surface->lpSurfMore->dwSurfaceHandle)
        return DDHAL_DRIVER_HANDLED;
    if (global->ddpfSurface.dwRGBBitCount == 32 &&
        global->ddpfSurface.dwRBitMask == 0x00ff0000U &&
        global->ddpfSurface.dwGBitMask == 0x0000ff00U &&
        global->ddpfSurface.dwBBitMask == 0x000000ffU)
        format = 22U; /* D3DFMT_X8R8G8B8 */
    else if (global->ddpfSurface.dwRGBBitCount == 16 &&
        global->ddpfSurface.dwRBitMask == 0x0000f800U &&
        global->ddpfSurface.dwGBitMask == 0x000007e0U &&
        global->ddpfSurface.dwBBitMask == 0x0000001fU)
        format = 23U; /* D3DFMT_R5G6B5 */
    else {
        data->ddrval = DDERR_UNSUPPORTED;
        return DDHAL_DRIVER_HANDLED;
    }

    dhpdev = NvxXpD3d9LookupProcess((DWORD)(ULONG_PTR)EngGetCurrentProcessId());
    if (!dhpdev)
        return DDHAL_DRIVER_HANDLED;
    contextId = (DWORD)InterlockedIncrement(&g_NvxXpD3d9NextContextId);
    if (!contextId)
        contextId = (DWORD)InterlockedIncrement(&g_NvxXpD3d9NextContextId);
    ZeroMemory(&request, sizeof(request));
    request.Width = global->wWidth;
    request.Height = global->wHeight;
    request.Format = format;
    request.TargetToken = surface->lpSurfMore->dwSurfaceHandle;
    if (!NvxXpD3d9BrokerRoundTrip(dhpdev,
            NVX_XPDM_D3D9_OP_CREATE_CONTEXT, contextId,
            request.TargetToken, request.Width, request.Height,
            (DWORD)global->lPitch, request.Format, 0,
            &request, sizeof(request), &completion, NULL, 0) ||
        completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
        data->ddrval = DDERR_GENERIC;
        return DDHAL_DRIVER_HANDLED;
    }
    data->dwhContext = (ULONG_PTR)contextId;
    data->ddrval = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}

static DWORD WINAPI
NvxXpD3d9ContextDestroy(LPD3DHAL_CONTEXTDESTROYDATA data)
{
    NVX_XPDM_D3D9_BROKER_ACK_RESULT completion;
    DWORD contextId;
    DHPDEV dhpdev;

    if (!data)
        return DDHAL_DRIVER_NOTHANDLED;
    data->ddrval = DDERR_INVALIDPARAMS;
    contextId = (DWORD)data->dwhContext;
    if (!contextId || (ULONG_PTR)contextId != data->dwhContext)
        return DDHAL_DRIVER_HANDLED;
    dhpdev = NvxXpD3d9LookupProcess((DWORD)(ULONG_PTR)EngGetCurrentProcessId());
    if (!dhpdev)
        return DDHAL_DRIVER_HANDLED;
    if (!NvxXpD3d9BrokerRoundTrip(dhpdev,
            NVX_XPDM_D3D9_OP_DESTROY_CONTEXT, contextId,
            0, 0, 0, 0, 0, 0, NULL, 0, &completion, NULL, 0) ||
        completion.Status != NVX_XPDM_D3D9_STATUS_OK) {
        data->ddrval = DDERR_INVALIDOBJECT;
        return DDHAL_DRIVER_HANDLED;
    }
    data->ddrval = DD_OK;
    return DDHAL_DRIVER_HANDLED;
}
#endif

/* Synchronous kernel D3DHAL-to-user Mesa transaction. This is the transport
 * primitive callback implementations use; worker availability and every
 * result field are checked before returning to the runtime. */
BOOL
NvxXpD3d9BrokerRoundTrip(
    DHPDEV dhpdev,
    DWORD operation,
    DWORD contextId,
    DWORD targetToken,
    DWORD width,
    DWORD height,
    DWORD pitchBytes,
    DWORD format,
    DWORD flags,
    const VOID *payload,
    DWORD payloadBytes,
    NVX_XPDM_D3D9_BROKER_ACK_RESULT *completion,
    VOID *resultPayload,
    DWORD resultCapacity)
{
    PPDEV ppdev = (PPDEV)dhpdev;
    NVX_XPDM_D3D9_BROKER_SUBMIT *request;
    NVX_XPDM_D3D9_BROKER_SUBMIT_RESULT submitted;
    NVX_XPDM_D3D9_BROKER_ACK ack;
    NVX_XPDM_D3D9_BROKER_ACK_RESULT result;
    ULONG inputBytes, returned, attempt;
    PVOID input = NULL;
    PVOID ackBuffer = NULL;
    BOOL complete = FALSE;

    if (!ppdev || !ppdev->hDriver || !completion ||
        payloadBytes > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES ||
        (payloadBytes && !payload) ||
        resultCapacity > NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES ||
        (resultCapacity && !resultPayload) ||
        !NvxXpD3d9WorkerReady(dhpdev) ||
        !NvxXpD3d9BeginBrokerWait())
        return FALSE;

    ZeroMemory(completion, sizeof(*completion));
    inputBytes = sizeof(*request) + payloadBytes;
    input = EngAllocMem(FL_ZERO_MEMORY, inputBytes, ALLOC_TAG);
    ackBuffer = EngAllocMem(FL_ZERO_MEMORY,
        sizeof(NVX_XPDM_D3D9_BROKER_ACK_RESULT) +
        NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES, ALLOC_TAG);
    if (!input || !ackBuffer)
        goto done;
    request = (NVX_XPDM_D3D9_BROKER_SUBMIT *)input;
    request->Size = sizeof(*request);
    request->Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    request->Operation = operation;
    request->ContextId = contextId;
    request->TargetToken = targetToken;
    request->Width = width;
    request->Height = height;
    request->PitchBytes = pitchBytes;
    request->Format = format;
    request->Flags = flags;
    request->PayloadBytes = payloadBytes;
    if (payloadBytes)
        CopyMemory((BYTE *)(request + 1), payload, payloadBytes);

    ZeroMemory(&submitted, sizeof(submitted));
    returned = 0;
    if (EngDeviceIoControl(ppdev->hDriver,
            IOCTL_NVX_XPDM_D3D9_BROKER_SUBMIT,
            input, inputBytes, &submitted, sizeof(submitted), &returned) ||
        returned != sizeof(submitted) ||
        submitted.Size != sizeof(submitted) ||
        submitted.Version != NVX_XPDM_D3D9_BROKER_IOCTL_VERSION ||
        !submitted.Sequence || submitted.Reserved)
        goto done;

    ZeroMemory(&ack, sizeof(ack));
    ack.Size = sizeof(ack);
    ack.Version = NVX_XPDM_D3D9_BROKER_IOCTL_VERSION;
    ack.Sequence = submitted.Sequence;
    for (attempt = 0; attempt < 300U; ++attempt) {
        returned = 0;
        ZeroMemory(ackBuffer, sizeof(result) +
            NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES);
        if (EngDeviceIoControl(ppdev->hDriver,
                IOCTL_NVX_XPDM_D3D9_BROKER_ACK,
                &ack, sizeof(ack), ackBuffer,
                sizeof(result) + NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES,
                &returned)) {
            returned = 0;
        }
        CopyMemory(&result, ackBuffer, sizeof(result));
        if (returned == sizeof(result) + result.ResultBytes &&
            result.Size == sizeof(result) &&
            result.Version == NVX_XPDM_D3D9_BROKER_IOCTL_VERSION &&
            result.Sequence == submitted.Sequence &&
            result.Status > NVX_XPDM_D3D9_STATUS_PENDING &&
            result.Status <= NVX_XPDM_D3D9_STATUS_CANCELLED &&
            result.ResultBytes <= NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES) {
            *completion = result;
            if (result.ResultBytes <= resultCapacity) {
                if (result.ResultBytes)
                    CopyMemory(resultPayload,
                        (BYTE *)ackBuffer + sizeof(result),
                        result.ResultBytes);
                complete = TRUE;
            }
            break;
        }

        if (!NvxXpD3d9WorkerReady(dhpdev))
            break;

        /* A worker-registration wake may be stale. Clear it, then recheck
         * completion before sleeping so the final signal cannot be lost. */
        EngClearEvent(g_NvxXpD3d9BrokerEvent);
        returned = 0;
        ZeroMemory(ackBuffer, sizeof(result) +
            NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES);
        if (EngDeviceIoControl(ppdev->hDriver,
                IOCTL_NVX_XPDM_D3D9_BROKER_ACK,
                &ack, sizeof(ack), ackBuffer,
                sizeof(result) + NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES,
                &returned)) {
            returned = 0;
        }
        CopyMemory(&result, ackBuffer, sizeof(result));
        if (returned == sizeof(result) + result.ResultBytes &&
            result.Size == sizeof(result) &&
            result.Version == NVX_XPDM_D3D9_BROKER_IOCTL_VERSION &&
            result.Sequence == submitted.Sequence &&
            result.Status > NVX_XPDM_D3D9_STATUS_PENDING &&
            result.Status <= NVX_XPDM_D3D9_STATUS_CANCELLED &&
            result.ResultBytes <= NVX_XPDM_D3D9_BROKER_PAYLOAD_BYTES) {
            *completion = result;
            if (result.ResultBytes <= resultCapacity) {
                if (result.ResultBytes)
                    CopyMemory(resultPayload,
                        (BYTE *)ackBuffer + sizeof(result),
                        result.ResultBytes);
                complete = TRUE;
            }
            break;
        }
        (void)NvxXpD3d9WaitBrokerEvent(100U);
    }

done:
    if (input)
        EngFreeMem(input);
    if (ackBuffer)
        EngFreeMem(ackBuffer);
    NvxXpD3d9EndBrokerWait();
    return complete;
}

BOOL
NvxXpD3d9BindProcess(DWORD processId, DHPDEV dhpdev)
{
    ULONG i, empty = NVX_XP_D3D9_BINDING_COUNT;
    if (!processId || !dhpdev || !g_NvxXpD3d9BindingSemaphore)
        return FALSE;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_BINDING_COUNT; ++i) {
        if (g_NvxXpD3d9Bindings[i].ProcessId == processId) {
            BOOL matches = g_NvxXpD3d9Bindings[i].Device == dhpdev;
            EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
            return matches;
        }
        if (!g_NvxXpD3d9Bindings[i].ProcessId &&
            empty == NVX_XP_D3D9_BINDING_COUNT)
            empty = i;
    }
    if (empty < NVX_XP_D3D9_BINDING_COUNT) {
        g_NvxXpD3d9Bindings[empty].Device = dhpdev;
        g_NvxXpD3d9Bindings[empty].ProcessId = processId;
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return empty < NVX_XP_D3D9_BINDING_COUNT;
}

DHPDEV
NvxXpD3d9LookupProcess(DWORD processId)
{
    ULONG i;
    DHPDEV result = NULL;
    if (!processId || !g_NvxXpD3d9BindingSemaphore)
        return NULL;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_BINDING_COUNT; ++i) {
        if (g_NvxXpD3d9Bindings[i].ProcessId == processId) {
            result = g_NvxXpD3d9Bindings[i].Device;
            break;
        }
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    return result;
}

VOID
NvxXpD3d9UnbindPdev(DHPDEV dhpdev)
{
    ULONG i;
    if (!dhpdev || !g_NvxXpD3d9BindingSemaphore)
        return;
    EngAcquireSemaphore(g_NvxXpD3d9BindingSemaphore);
    for (i = 0; i < NVX_XP_D3D9_BINDING_COUNT; ++i) {
        if (g_NvxXpD3d9Bindings[i].Device == dhpdev)
            ZeroMemory(&g_NvxXpD3d9Bindings[i],
                       sizeof(g_NvxXpD3d9Bindings[i]));
    }
    EngReleaseSemaphore(g_NvxXpD3d9BindingSemaphore);
    if (g_NvxXpD3d9BrokerStateSemaphore) {
        EngAcquireSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
        if (g_NvxXpD3d9WorkerDevice == dhpdev) {
            g_NvxXpD3d9WorkerProcessId = 0;
            g_NvxXpD3d9WorkerDevice = NULL;
            if (g_NvxXpD3d9BrokerEvent)
                (void)EngSetEvent(g_NvxXpD3d9BrokerEvent);
        }
        EngReleaseSemaphore(g_NvxXpD3d9BrokerStateSemaphore);
    }
}

static DWORD WINAPI
NvxXpGetDriverInfo(NVX_XP_DD_GETDRIVERINFODATA *data)
{
    DWORD required = 0;
    DWORD processId;
    BOOL isD3dCallbacks;
    union {
        D3DHAL_CALLBACKS base;
        D3DHAL_CALLBACKS3 v3;
    } callbacks;

    if (!data || data->dwSize < sizeof(*data))
        return NVX_XP_DDHAL_DRIVER_NOTHANDLED;
    isD3dCallbacks =
        IsEqualGUID(&data->guidInfo, &NVX_XP_GUID_D3D_CALLBACKS) ||
        IsEqualGUID(&data->guidInfo, &NVX_XP_GUID_D3D_CALLBACKS3);
    data->dwActualSize = 0;
    data->ddRVal = DDERR_CURRENTLYNOTAVAIL;
    if (!isD3dCallbacks)
        return NVX_XP_DDHAL_DRIVER_NOTHANDLED;

    processId = (DWORD)(ULONG_PTR)EngGetCurrentProcessId();
    if (!data->dhpdev ||
        !NvxXpD3d9BindProcess(processId, data->dhpdev))
        return NVX_XP_DDHAL_DRIVER_HANDLED;

    if (IsEqualGUID(&data->guidInfo, &NVX_XP_GUID_D3D_CALLBACKS)) {
        ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.base.dwSize = sizeof(callbacks.base);
#if defined(NVX_ENABLE_EXPERIMENTAL_XP_D3D9_DDI) && !defined(NVX_DDI_NT4)
        callbacks.base.ContextCreate = NvxXpD3d9ContextCreate;
        callbacks.base.ContextDestroy = NvxXpD3d9ContextDestroy;
#endif
        required = sizeof(callbacks.base);
    } else if (IsEqualGUID(&data->guidInfo, &NVX_XP_GUID_D3D_CALLBACKS3)) {
        ZeroMemory(&callbacks, sizeof(callbacks));
        callbacks.v3.dwSize = sizeof(callbacks.v3);
        required = sizeof(callbacks.v3);
    }

    data->dwActualSize = required;
    if (!data->lpvData || data->dwExpectedSize < required) {
        data->ddRVal = DDERR_MOREDATA;
        return NVX_XP_DDHAL_DRIVER_HANDLED;
    }
    CopyMemory(data->lpvData, &callbacks, required);
    data->ddRVal = DD_OK;
    return NVX_XP_DDHAL_DRIVER_HANDLED;
}

BOOL APIENTRY
DrvGetDirectDrawInfo(DHPDEV dhpdev, DD_HALINFO *opaqueHalInfo,
                     DWORD *numHeaps, VIDEOMEMORY *heaps,
                     DWORD *numFourCC, DWORD *fourCC)
{
    DD_HALINFO *halInfo = opaqueHalInfo;
    PPDEV ppdev = (PPDEV)dhpdev;
    (void)heaps;
    (void)fourCC;
    if (!halInfo || !numHeaps || !numFourCC)
        return FALSE;

    *numHeaps = 0;
    *numFourCC = 0;
    halInfo->dwSize = sizeof(*halInfo);
    halInfo->vmiData.dwDisplayWidth = ppdev ? ppdev->ScreenWidth : 0;
    halInfo->vmiData.dwDisplayHeight = ppdev ? ppdev->ScreenHeight : 0;
    halInfo->vmiData.lDisplayPitch = ppdev ? (LONG)ppdev->ScreenDelta : 0;
    halInfo->vmiData.ddpfDisplay.dwSize = sizeof(DDPIXELFORMAT);
    halInfo->vmiData.ddpfDisplay.dwFlags = DDPF_RGB;
    halInfo->vmiData.ddpfDisplay.dwRGBBitCount = ppdev ? ppdev->BitsPerPixel : 0;
    halInfo->vmiData.ddpfDisplay.dwRBitMask = ppdev ? ppdev->RedMask : 0;
    halInfo->vmiData.ddpfDisplay.dwGBitMask = ppdev ? ppdev->GreenMask : 0;
    halInfo->vmiData.ddpfDisplay.dwBBitMask = ppdev ? ppdev->BlueMask : 0;
    halInfo->ddCaps.dwSize = sizeof(halInfo->ddCaps);
    halInfo->GetDriverInfo = NvxXpGetDriverInfo;
    halInfo->dwFlags |= NVX_XP_DDHALINFO_GETDRIVERINFOSET;
    halInfo->lpD3DGlobalDriverData = NULL;
    halInfo->lpD3DHALCallbacks = NULL;
    halInfo->lpD3DBufCallbacks = NULL;
    return TRUE;
}

typedef struct _NVX_DD_CALLBACKS_HEADER {
    DWORD dwSize;
    DWORD dwFlags;
} NVX_DD_CALLBACKS_HEADER;

/* DD_CALLBACKS in the W2K/XP display DDK ends with MapMemory. The GDI
   callback slot types are pointers, so the private layout is pointer-width
   stable without importing the complete conflicting ddrawint.h. */
typedef struct _NVX_XP_DD_CALLBACKS {
    DWORD dwSize;
    DWORD dwFlags;
    PVOID DestroyDriver;
    PVOID CreateSurface;
    PVOID SetColorKey;
    PVOID SetMode;
    PVOID WaitForVerticalBlank;
    PVOID CanCreateSurface;
    PVOID CreatePalette;
    PVOID GetScanLine;
    PVOID MapMemory;
} NVX_XP_DD_CALLBACKS;

BOOL APIENTRY
DrvEnableDirectDraw(DHPDEV dhpdev, DD_CALLBACKS *callbacks,
                    DD_SURFACECALLBACKS *surfaceCallbacks,
                    DD_PALETTECALLBACKS *paletteCallbacks)
{
    /* All XP DirectDraw callback tables begin with dwSize/dwFlags. Set their
       sizes and leave flags clear: this prototype has no DirectDraw surface
       acceleration callbacks yet. */
    (void)dhpdev;
    if (callbacks) {
        NVX_DD_CALLBACKS_HEADER *header = (NVX_DD_CALLBACKS_HEADER *)callbacks;
        header->dwSize = sizeof(NVX_XP_DD_CALLBACKS);
        header->dwFlags = 0;
    }
    if (surfaceCallbacks) {
        NVX_DD_CALLBACKS_HEADER *header =
            (NVX_DD_CALLBACKS_HEADER *)surfaceCallbacks;
        header->dwSize = sizeof(DDHAL_DDSURFACECALLBACKS);
        header->dwFlags = 0;
    }
    if (paletteCallbacks) {
        NVX_DD_CALLBACKS_HEADER *header =
            (NVX_DD_CALLBACKS_HEADER *)paletteCallbacks;
        header->dwSize = sizeof(DDHAL_DDPALETTECALLBACKS);
        header->dwFlags = 0;
    }
    return TRUE;
}

VOID APIENTRY
DrvDisableDirectDraw(DHPDEV dhpdev)
{
    (void)dhpdev;
}
