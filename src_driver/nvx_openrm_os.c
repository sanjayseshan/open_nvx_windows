/* XP OS object policy for the OpenRM 535 NVOC core. */
/* Scattered-page fallback when the contiguous DMA common buffer fails
 * (fragmented Win9x pool). Off by default: A/B-ing it against a Win98
 * 3DMark03 hang/crash. */
#ifndef NVX_SCATTER_FALLBACK
#define NVX_SCATTER_FALLBACK 0
#endif
#include "miniport.h"
#include "nvx_gsp.h"

extern HANDLE NTAPI PsGetCurrentProcessId(VOID);
#include "nvx_mdl.h"
#include "openrm_xp/os/os.h"
#include <core/system.h>
#include <core/thread_state.h>
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#include <gpu/gpu.h>
#include <gpu/gpu_access.h>
#include <gpu/mem_mgr/mem_desc.h>
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif
#include <os/os.h>
#include <kernel/os/nv_memory_type.h>
#include <nv.h>
#include <nv-priv.h>
#include <nv-reg.h>
#include <nv_ref.h>
#include <g_chipset_nvoc.h>
#include <g_event_nvoc.h>
#include <os-interface.h>
#include <nvrm_registry.h>

extern UCHAR NTAPI VideoPortGetCurrentIrql(VOID);
extern VP_STATUS NTAPI VideoPortCreateSpinLock(PVOID, PVOID *);
extern VP_STATUS NTAPI VideoPortDeleteSpinLock(PVOID, PVOID);
extern VOID NTAPI VideoPortAcquireSpinLock(PVOID, PVOID, PUCHAR);
extern VOID NTAPI VideoPortReleaseSpinLock(PVOID, PVOID, UCHAR);
extern VP_STATUS NTAPI VideoPortCreateEvent(PVOID, ULONG, PVOID, PVOID *);
extern VP_STATUS NTAPI VideoPortDeleteEvent(PVOID, PVOID);
extern LONG NTAPI VideoPortSetEvent(PVOID, PVOID);
extern VOID NTAPI VideoPortClearEvent(PVOID, PVOID);
extern VP_STATUS NTAPI VideoPortWaitForSingleObject(PVOID, PVOID,
                                                     PLARGE_INTEGER);
typedef struct _NVX_XP_WORK_QUEUE_ITEM {
    LIST_ENTRY List;
    VOID (NTAPI *WorkerRoutine)(PVOID);
    PVOID Parameter;
} NVX_XP_WORK_QUEUE_ITEM;

extern VOID NTAPI ExQueueWorkItem(NVX_XP_WORK_QUEUE_ITEM *, ULONG);
#define NVX_XP_DELAYED_WORK_QUEUE 1U

static nv_state_t g_nvxOpenRmControlState;

#define NVX_OPENRM_WORK_QUEUE_MAGIC 0x5152584eUL
#define NVX_OPENRM_WORK_ITEM_MAGIC  0x5752584eUL

typedef struct _NVX_OPENRM_WORK_QUEUE {
    PVOID Lock;
    PVOID Drained;
    PVOID Owner;
    LONG Pending;
    NvU32 Magic;
    NvBool Stopping;
    NvBool Dynamic;
} NVX_OPENRM_WORK_QUEUE;

typedef struct _NVX_OPENRM_QUEUED_WORK_ITEM {
    NVX_XP_WORK_QUEUE_ITEM WorkItem;
    NVX_OPENRM_WORK_QUEUE *Queue;
    PVOID Owner;
    void *RmWorkItem;
    NvU32 Magic;
} NVX_OPENRM_QUEUED_WORK_ITEM;

static NVX_OPENRM_WORK_QUEUE g_nvxOpenRmSystemWorkQueue;
static volatile LONG g_nvxOpenRmSystemWorkQueueReady;

static NvBool nvx_openrm_work_queue_initialize(NVX_OPENRM_WORK_QUEUE *queue,
                                               PVOID owner, NvBool dynamic)
{
    VP_STATUS status;

    VideoPortZeroMemory(queue, sizeof(*queue));
    status = VideoPortCreateSpinLock(owner, &queue->Lock);
    if (status != NO_ERROR || !queue->Lock)
        return NV_FALSE;
    status = VideoPortCreateEvent(owner, 1U, NULL, &queue->Drained);
    if (status != NO_ERROR || !queue->Drained) {
        (void)VideoPortDeleteSpinLock(owner, queue->Lock);
        VideoPortZeroMemory(queue, sizeof(*queue));
        return NV_FALSE;
    }
    (void)VideoPortSetEvent(owner, queue->Drained);
    queue->Owner = owner;
    queue->Dynamic = dynamic;
    queue->Magic = NVX_OPENRM_WORK_QUEUE_MAGIC;
    return NV_TRUE;
}

static void NTAPI nvx_openrm_work_item_worker(PVOID context)
{
    NVX_OPENRM_QUEUED_WORK_ITEM *work =
        (NVX_OPENRM_QUEUED_WORK_ITEM *)context;
    NVX_OPENRM_WORK_QUEUE *queue;

    if (!work || work->Magic != NVX_OPENRM_WORK_ITEM_MAGIC)
        return;
    queue = work->Queue;
    rm_execute_work_item(NULL, work->RmWorkItem);
    work->Magic = 0;
    VideoPortFreePool(work->Owner, work);

    if (queue && queue->Magic == NVX_OPENRM_WORK_QUEUE_MAGIC) {
        UCHAR oldIrql;
        VideoPortAcquireSpinLock(queue->Owner, queue->Lock, &oldIrql);
        if (queue->Pending > 0 && --queue->Pending == 0)
            (void)VideoPortSetEvent(queue->Owner, queue->Drained);
        VideoPortReleaseSpinLock(queue->Owner, queue->Lock, oldIrql);
    }
}

static void nvx_openrm_work_queue_cancel_reservation(
    NVX_OPENRM_WORK_QUEUE *queue)
{
    UCHAR oldIrql;

    if (!queue || queue->Magic != NVX_OPENRM_WORK_QUEUE_MAGIC)
        return;
    VideoPortAcquireSpinLock(queue->Owner, queue->Lock, &oldIrql);
    if (queue->Pending > 0 && --queue->Pending == 0)
        (void)VideoPortSetEvent(queue->Owner, queue->Drained);
    VideoPortReleaseSpinLock(queue->Owner, queue->Lock, oldIrql);
}

static NvBool nvx_openrm_work_queue_flush(NVX_OPENRM_WORK_QUEUE *queue)
{
    if (!queue || queue->Magic != NVX_OPENRM_WORK_QUEUE_MAGIC ||
        VideoPortGetCurrentIrql() != 0)
        return NV_FALSE;
    for (;;) {
        UCHAR oldIrql;
        NvBool drained;
        VP_STATUS status;

        /* Drained is a synchronization event, so a successful wait consumes
         * its signal. In particular, don't wait on it again when Pending is
         * already zero: shutdown calls flush after control-state teardown has
         * commonly consumed the worker's one transition-to-zero signal. */
        VideoPortAcquireSpinLock(queue->Owner, queue->Lock, &oldIrql);
        drained = queue->Pending == 0;
        VideoPortReleaseSpinLock(queue->Owner, queue->Lock, oldIrql);
        if (drained) {
            LogStr("NVX [OPENRM-WORK]: flush complete pending=0\n");
            return NV_TRUE;
        }

        LogStr("NVX [OPENRM-WORK]: flush waiting pending=");
        LogHex((NvU32)queue->Pending);
        LogStr(" event=");LogHex((NvU32)(NvUPtr)queue->Drained);
        LogStr("\n");
        status = VideoPortWaitForSingleObject(
            queue->Owner, queue->Drained, NULL);
        LogStr("NVX [OPENRM-WORK]: flush wait returned status=");
        LogHex((NvU32)status);LogStr(" pending=");
        LogHex((NvU32)queue->Pending);LogStr("\n");
        if (status != NO_ERROR)
            return NV_FALSE;
    }
}

static void nvx_openrm_work_queue_shutdown(NVX_OPENRM_WORK_QUEUE *queue)
{
    UCHAR oldIrql;

    if (!queue || queue->Magic != NVX_OPENRM_WORK_QUEUE_MAGIC ||
        VideoPortGetCurrentIrql() != 0)
        return;
    VideoPortAcquireSpinLock(queue->Owner, queue->Lock, &oldIrql);
    queue->Stopping = NV_TRUE;
    VideoPortReleaseSpinLock(queue->Owner, queue->Lock, oldIrql);
    if (!nvx_openrm_work_queue_flush(queue))
        return;
    VideoPortAcquireSpinLock(queue->Owner, queue->Lock, &oldIrql);
    queue->Magic = 0;
    VideoPortReleaseSpinLock(queue->Owner, queue->Lock, oldIrql);
    (void)VideoPortDeleteEvent(queue->Owner, queue->Drained);
    (void)VideoPortDeleteSpinLock(queue->Owner, queue->Lock);
    queue->Drained = NULL;
    queue->Lock = NULL;
}

void *nvx_openrm_work_queue_create(PVOID owner)
{
    NVX_OPENRM_WORK_QUEUE *queue;

    if (!owner)
        return NULL;
    queue = (NVX_OPENRM_WORK_QUEUE *)VideoPortAllocatePool(
        owner, VpNonPagedPool, sizeof(*queue), NVX_OPENRM_WORK_QUEUE_MAGIC);
    if (!queue)
        return NULL;
    if (!nvx_openrm_work_queue_initialize(queue, owner, NV_TRUE)) {
        VideoPortFreePool(owner, queue);
        return NULL;
    }
    return queue;
}

void nvx_openrm_work_queue_destroy(PVOID owner, void *queueHandle)
{
    NVX_OPENRM_WORK_QUEUE *queue = (NVX_OPENRM_WORK_QUEUE *)queueHandle;

    if (!owner || !queue || queue->Owner != owner || !queue->Dynamic)
        return;
    nvx_openrm_work_queue_shutdown(queue);
    if (!queue->Magic)
        VideoPortFreePool(owner, queue);
}

static NvBool nvx_openrm_system_work_queue_initialize(PVOID owner)
{
    LONG previous;

    for (;;) {
        previous = InterlockedCompareExchange(
            &g_nvxOpenRmSystemWorkQueueReady, 1, 0);
        if (previous == 0) {
            if (!nvx_openrm_work_queue_initialize(
                    &g_nvxOpenRmSystemWorkQueue, owner, NV_FALSE)) {
                InterlockedExchange(&g_nvxOpenRmSystemWorkQueueReady, 0);
                return NV_FALSE;
            }
            InterlockedExchange(&g_nvxOpenRmSystemWorkQueueReady, 2);
            return NV_TRUE;
        }
        if (previous == 2)
            return g_nvxOpenRmSystemWorkQueue.Magic ==
                   NVX_OPENRM_WORK_QUEUE_MAGIC;
        VideoPortStallExecution(1);
    }
}

static void nvx_openrm_system_work_queue_shutdown(void)
{
    if (InterlockedCompareExchange(&g_nvxOpenRmSystemWorkQueueReady, 3, 2)
        == 2) {
        nvx_openrm_work_queue_shutdown(&g_nvxOpenRmSystemWorkQueue);
        InterlockedExchange(&g_nvxOpenRmSystemWorkQueueReady, 0);
    }
}

NV_STATUS NV_API_CALL os_queue_work_item(struct os_work_queue *queueHandle,
                                         void *rmWorkItem)
{
    NVX_OPENRM_WORK_QUEUE *queue = queueHandle ?
        (NVX_OPENRM_WORK_QUEUE *)queueHandle : &g_nvxOpenRmSystemWorkQueue;
    NVX_OPENRM_QUEUED_WORK_ITEM *work;
    PVOID owner;
    UCHAR oldIrql;

    if (!rmWorkItem || queue->Magic != NVX_OPENRM_WORK_QUEUE_MAGIC ||
        VideoPortGetCurrentIrql() > 2U)
        return NV_ERR_INVALID_ARGUMENT;
    owner = queue->Owner ? queue->Owner : nvx_rm_port_get_owner();
    if (!owner)
        return NV_ERR_INVALID_STATE;
    VideoPortAcquireSpinLock(queue->Owner, queue->Lock, &oldIrql);
    if (queue->Stopping || queue->Magic != NVX_OPENRM_WORK_QUEUE_MAGIC) {
        VideoPortReleaseSpinLock(queue->Owner, queue->Lock, oldIrql);
        return NV_ERR_INVALID_STATE;
    }
    if (queue->Pending++ == 0)
        VideoPortClearEvent(queue->Owner, queue->Drained);
    VideoPortReleaseSpinLock(queue->Owner, queue->Lock, oldIrql);

    work = (NVX_OPENRM_QUEUED_WORK_ITEM *)VideoPortAllocatePool(
        owner, VpNonPagedPool, sizeof(*work), NVX_OPENRM_WORK_ITEM_MAGIC);
    if (!work) {
        nvx_openrm_work_queue_cancel_reservation(queue);
        return NV_ERR_NO_MEMORY;
    }
    VideoPortZeroMemory(work, sizeof(*work));
    work->Queue = queue;
    work->Owner = owner;
    work->RmWorkItem = rmWorkItem;
    work->Magic = NVX_OPENRM_WORK_ITEM_MAGIC;

    work->WorkItem.List.Flink = NULL;
    work->WorkItem.List.Blink = NULL;
    work->WorkItem.WorkerRoutine = nvx_openrm_work_item_worker;
    work->WorkItem.Parameter = work;
    ExQueueWorkItem(&work->WorkItem, NVX_XP_DELAYED_WORK_QUEUE);
    return NV_OK;
}

static volatile LONG g_nvxOpenRmUnloadFlushOngoing;

NV_STATUS NV_API_CALL os_flush_work_queue(struct os_work_queue *queueHandle,
                                          NvBool isUnload)
{
    NVX_OPENRM_WORK_QUEUE *queue = queueHandle ?
        (NVX_OPENRM_WORK_QUEUE *)queueHandle : &g_nvxOpenRmSystemWorkQueue;
    NvBool flushed;

    /* 620: os_is_queue_flush_ongoing() reports an unload flush to work items
     * so they can skip work that would touch a GPU being torn down. */
    g_nvxOpenRmUnloadFlushOngoing = isUnload ? 1 : 0;
    flushed = nvx_openrm_work_queue_flush(queue);
    g_nvxOpenRmUnloadFlushOngoing = 0;
    return flushed ? NV_OK : NV_ERR_INVALID_STATE;
}

NvBool NV_API_CALL os_is_queue_flush_ongoing(struct os_work_queue *queueHandle)
{
    (void)queueHandle;
    return g_nvxOpenRmUnloadFlushOngoing ? NV_TRUE : NV_FALSE;
}

/* XP driver settings are read and written through VideoPort registry
 * services, not Linux module-parameter variables. Unknown parsed options are
 * forwarded by RM to the per-adapter registry callbacks. */
nv_parm_t nv_parms[] = { { NULL, NULL } };

/* The Linux kernel interface keeps one control-device nv_state_t apart from
 * the per-GPU states. Use the same upstream structure for XP's global event
 * registry; the lock is an NvPort resource owned by the normal global RM
 * allocator and follows the driver's first/last adapter lifecycle. */
NvBool nvx_openrm_control_state_init(void)
{
    PVOID owner = nvx_rm_port_get_owner();

    if (!owner || !nvx_openrm_system_work_queue_initialize(owner))
        return NV_FALSE;
    if (g_nvxOpenRmControlState.event_spinlock)
        return NV_TRUE;
    VideoPortZeroMemory(&g_nvxOpenRmControlState,
                        sizeof(g_nvxOpenRmControlState));
    g_nvxOpenRmControlState.event_spinlock =
        portSyncSpinlockCreate(portMemAllocatorGetGlobalNonPaged());
    if (!g_nvxOpenRmControlState.event_spinlock) {
        nvx_openrm_system_work_queue_shutdown();
        return NV_FALSE;
    }
    return NV_TRUE;
}

void nvx_openrm_control_state_destroy(void)
{
    void *eventLock = g_nvxOpenRmControlState.event_spinlock;

    LogStr("NVX [OPENRM-CONTROL]: destroy begin ready=");
    LogHex((NvU32)g_nvxOpenRmSystemWorkQueueReady);
    LogStr(" pending=");
    LogHex((NvU32)g_nvxOpenRmSystemWorkQueue.Pending);
    LogStr(" eventLock=");
    LogHex((NvU32)(NvUPtr)eventLock);
    LogStr(" eventList=");
    LogHex((NvU32)(NvUPtr)g_nvxOpenRmControlState.event_list);
    LogStr("\n");
    LogStr("NVX [OPENRM-CONTROL]: system work queue flush begin.\n");
    (void)nvx_openrm_work_queue_flush(&g_nvxOpenRmSystemWorkQueue);
    LogStr("NVX [OPENRM-CONTROL]: system work queue flush complete.\n");
    LogStr("NVX [OPENRM-CONTROL]: system work queue shutdown begin.\n");
    nvx_openrm_system_work_queue_shutdown();
    LogStr("NVX [OPENRM-CONTROL]: system work queue shutdown complete.\n");
    if (!eventLock)
        return;
    /* The RM global shutdown must have retired every client event first. */
    if (g_nvxOpenRmControlState.event_list) {
        VideoPortDebugPrint(0,
            "NVX: OpenRM control events remain at global shutdown\n");
        return;
    }
    g_nvxOpenRmControlState.event_spinlock = NULL;
    LogStr("NVX [OPENRM-CONTROL]: event spinlock destroy begin.\n");
    portSyncSpinlockDestroy(eventLock);
    LogStr("NVX [OPENRM-CONTROL]: event spinlock destroy complete.\n");
    VideoPortZeroMemory(&g_nvxOpenRmControlState,
                        sizeof(g_nvxOpenRmControlState));
    LogStr("NVX [OPENRM-CONTROL]: destroy complete.\n");
}

nv_state_t *NV_API_CALL nv_get_ctl_state(void)
{
    return &g_nvxOpenRmControlState;
}

/* XP's current XDDM control ABI has no RM user-event registration handle.
 * Existing GSP clients use their fence/wait IOCTL path instead. Keep OpenRM's
 * optional Unix-fd notification path inert until a Windows event ABI exists. */
void NV_API_CALL nv_post_event(nv_event_t *event, NvHandle hEvent,
                               NvU32 notifyIndex, NvU32 info32,
                               NvU16 info16, NvBool dataValid)
{
    static volatile LONG reportedUnsupported;
    (void)event;
    (void)hEvent;
    (void)notifyIndex;
    (void)info32;
    (void)info16;
    (void)dataValid;
    if (InterlockedCompareExchange(&reportedUnsupported, 1, 0) == 0)
        VideoPortDebugPrint(0,
            "NVX: OpenRM Unix-fd event delivery is unavailable on XP\n");
}

/* OpenRM's Unix PCI user-map wrapper calls these adapters for RM clients.
 * Reuse the miniport's existing VideoPort user mapping contract and keep the
 * mapping handle tied to the process that created it. */
typedef struct NVX_OPENRM_USER_MAP {
    PVOID Owner;
    PVOID Process;
    PVOID Base;
    NvU64 Bytes;
    NvU32 Magic;
} NVX_OPENRM_USER_MAP;

#define NVX_OPENRM_USER_MAP_MAGIC 0x4d55584eUL

#define NVX_OPENRM_PAGE_SHIFT 12U
#define NVX_OPENRM_PAGE_SIZE (1ULL << NVX_OPENRM_PAGE_SHIFT)
#define NVX_OPENRM_PAGE_MASK (NVX_OPENRM_PAGE_SIZE - 1ULL)

static PNVX_DEVICE_EXTENSION nvx_rm_extension_from_os_info(
    OS_GPU_INFO *osGpuInfo);
static PNVX_DEVICE_EXTENSION nvx_rm_extension_from_gpu(OBJGPU *gpu);

/* VideoPortMapMemory offers uncached and write-combined video mappings.
 * OpenRM's cached request is conservatively served uncached to avoid creating
 * a stale cache alias for BAR-backed framebuffer memory. */
static NvBool nvx_rm_video_mapping_flags(NvU32 mode, NvU32 *flags)
{
    if (!flags)
        return NV_FALSE;
    switch (mode) {
    case NV_MEMORY_CACHED:
    case NV_MEMORY_UNCACHED:
        *flags = 0;
        return NV_TRUE;
    case NV_MEMORY_WRITECOMBINED:
        *flags = VIDEO_MEMORY_SPACE_P6CACHE;
        return NV_TRUE;
    default:
        return NV_FALSE;
    }
}

static NvBool nvx_rm_map_range(NvU64 physicalAddress, NvU64 bytes,
                               NvU64 *pageAddress, NvU32 *pageBytes,
                               NvU32 *offset)
{
    NvU64 alignedAddress, span;
    if (!bytes || !pageAddress || !pageBytes || !offset ||
        physicalAddress > ~(NvU64)0 - bytes)
        return NV_FALSE;
    *offset = (NvU32)(physicalAddress & NVX_OPENRM_PAGE_MASK);
    alignedAddress = physicalAddress & ~NVX_OPENRM_PAGE_MASK;
    span = bytes + *offset;
    if (span > ~(NvU64)0 - NVX_OPENRM_PAGE_MASK)
        return NV_FALSE;
    span = (span + NVX_OPENRM_PAGE_MASK) & ~NVX_OPENRM_PAGE_MASK;
    if (span > 0xffffffffULL || alignedAddress > ~(NvU64)0 - span)
        return NV_FALSE;
    *pageAddress = alignedAddress;
    *pageBytes = (NvU32)span;
    return NV_TRUE;
}

static NvBool nvx_rm_valid_protection(NvU32 protect)
{
    return protect == NV_PROTECT_READABLE ||
           protect == NV_PROTECT_WRITEABLE ||
           protect == NV_PROTECT_READ_WRITE;
}

extern PVOID NTAPI IoGetCurrentProcess(VOID);
extern LONG_PTR __fastcall ObfReferenceObject(PVOID object);
extern LONG_PTR __fastcall ObfDereferenceObject(PVOID object);
/* Keep the OS adapter independent of the full DDK header set. KAPC_STATE is
 * opaque to the port; 128 aligned bytes cover the XP x86/x64 native layout. */
extern VOID NTAPI KeStackAttachProcess(PVOID process, PVOID apcState);
extern VOID NTAPI KeUnstackDetachProcess(PVOID apcState);
#ifndef NVX_OPENRM_OS_WIN98
extern LONG NTAPI PsGetProcessExitStatus(PVOID process);
#endif
/* A terminated process has no address space to attach to; attaching bugchecks
 * (INVALID_PROCESS_ATTACH_ATTEMPT). Its user mappings are already gone. */
static NvBool nvx_openrm_process_exited(PVOID process)
{
#ifdef NVX_OPENRM_OS_WIN98
    /* Win98 has no process exit status export; its VxD closes a process's
     * clients from DIOC_CLOSEHANDLE while the process still exists. */
    (void)process;
    return NV_FALSE;
#else
    return process && PsGetProcessExitStatus(process) != (LONG)0x103;
#endif
}

/* Live ring-3 mappings (diagnostics: a 32-bit process can run out of VA). */
static volatile LONG g_NvxUserMapLiveCount;
static volatile LONG g_NvxUserMapLiveBytes;
static volatile LONG g_NvxUserMapFailLogged;

void *NV_API_CALL os_map_user_space(NvU64 physicalAddress, NvU64 bytes,
                                    NvU32 mode, NvU32 protect, void **data)
{
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    NVX_OPENRM_USER_MAP *mapping;
    PHYSICAL_ADDRESS physical;
    PVOID userAddress = (PVOID)(LONG_PTR)-1;
    PVOID process;
    ULONG mappedBytes, inIoSpace;
    NvU32 mappingFlags, offset, mapBytes32;
    NvU64 pageAddress;

    if (data)
        *data = NULL;
    if (!owner || !data || !nvx_rm_valid_protection(protect) ||
        !nvx_rm_video_mapping_flags(mode, &mappingFlags) ||
        !nvx_rm_map_range(physicalAddress, bytes, &pageAddress,
                          &mapBytes32, &offset))
        return NULL;
    mappedBytes = (ULONG)mapBytes32;

    mapping = (NVX_OPENRM_USER_MAP *)VideoPortAllocatePool(
        owner, VpNonPagedPool, sizeof(*mapping), NVX_OPENRM_USER_MAP_MAGIC);
    if (!mapping)
        return NULL;
    VideoPortZeroMemory(mapping, sizeof(*mapping));

    physical.QuadPart = (LONGLONG)pageAddress;
    inIoSpace = VIDEO_MEMORY_SPACE_MEMORY | VIDEO_MEMORY_SPACE_USER_MODE |
                mappingFlags;
    {
    LONG vpRc = (LONG)VideoPortMapMemory(owner, physical, &mappedBytes, &inIoSpace,
                                         &userAddress);
    if (vpRc != NO_ERROR || !userAddress ||
        userAddress == (PVOID)(LONG_PTR)-1 || mappedBytes <
            (ULONG)(bytes + offset)) {
        if (g_NvxUserMapFailLogged < 32) {
            g_NvxUserMapFailLogged++;
            LogStr("NVX [MAP-USER]: VideoPortMapMemory failed rc=");
            LogHex((ULONG)vpRc);LogStr(" phys=");LogHex(pageAddress);
            LogStr(" bytes=");LogHex(bytes);LogStr(" mapped=");
            LogHex(mappedBytes);LogStr(" va=");
            LogHex((ULONG_PTR)userAddress);LogStr(" live=");
            LogHex((ULONG)g_NvxUserMapLiveCount);LogStr(" liveBytes=");
            LogHex((ULONG)g_NvxUserMapLiveBytes);LogStr("\n");
        }
        if (userAddress && userAddress != (PVOID)(LONG_PTR)-1)
            (void)VideoPortUnmapMemory(owner, userAddress, NULL);
        VideoPortFreePool(owner, mapping);
        return NULL;
    }
    }

    process = IoGetCurrentProcess();
    if (!process) {
        (void)VideoPortUnmapMemory(owner, userAddress, NULL);
        VideoPortFreePool(owner, mapping);
        return NULL;
    }
    (void)ObfReferenceObject(process);
    mapping->Owner = owner;
    mapping->Process = process;
    mapping->Base = userAddress;
    mapping->Bytes = mapBytes32;
    mapping->Magic = NVX_OPENRM_USER_MAP_MAGIC;
    InterlockedIncrement(&g_NvxUserMapLiveCount);
    InterlockedExchangeAdd(&g_NvxUserMapLiveBytes, (LONG)mapBytes32);
    *data = mapping;
    return (PUCHAR)userAddress + offset;
}

void NV_API_CALL os_unmap_user_space(void *address, NvU64 bytes, void *data)
{
    NVX_OPENRM_USER_MAP *mapping = (NVX_OPENRM_USER_MAP *)data;
    union {
        NvU64 alignment;
        NvU8 bytes[128];
    } apcState;
    NvBool attached = NV_FALSE;
    NvU64 offset, mappedBytes;
    PVOID base;

    if (!mapping || mapping->Magic != NVX_OPENRM_USER_MAP_MAGIC ||
        !address || !bytes || !mapping->Owner || !mapping->Process)
        return;
    offset = (NvU64)(NvUPtr)address & NVX_OPENRM_PAGE_MASK;
    if (bytes > ~(NvU64)0 - offset ||
        bytes + offset > ~(NvU64)0 - NVX_OPENRM_PAGE_MASK)
        return;
    mappedBytes = (bytes + offset + NVX_OPENRM_PAGE_MASK) &
                  ~NVX_OPENRM_PAGE_MASK;
    base = (PVOID)((NvUPtr)address & ~(NvUPtr)NVX_OPENRM_PAGE_MASK);
    if (mapping->Base != base || mapping->Bytes != mappedBytes)
        return;

    if (IoGetCurrentProcess() != mapping->Process) {
        if (!nvx_openrm_process_exited(mapping->Process)) {
            KeStackAttachProcess(mapping->Process, &apcState);
            attached = NV_TRUE;
        } else {
            goto mapping_done; /* address space already destroyed */
        }
    }
    (void)VideoPortUnmapMemory(mapping->Owner, base, NULL);
    if (attached)
        KeUnstackDetachProcess(&apcState);
mapping_done:

    InterlockedDecrement(&g_NvxUserMapLiveCount);
    InterlockedExchangeAdd(&g_NvxUserMapLiveBytes, -(LONG)mapping->Bytes);
    mapping->Magic = 0;
    (void)ObfDereferenceObject(mapping->Process);
    VideoPortFreePool(mapping->Owner, mapping);
}

NV_STATUS osMapPciMemoryUser(OS_GPU_INFO *osGpuInfo, RmPhysAddr busAddress,
                             NvU64 length, NvU32 protect,
                             NvP64 *virtualAddress, NvP64 *priv,
                             NvU32 modeFlag)
{
    PVOID mapping = NULL;
    PVOID address;
    if (virtualAddress)
        *virtualAddress = NvP64_NULL;
    if (priv)
        *priv = NvP64_NULL;
    if (!virtualAddress || !priv ||
        !nvx_rm_extension_from_os_info(osGpuInfo))
        return NV_ERR_INVALID_STATE;
    address = os_map_user_space((NvU64)busAddress, length, modeFlag, protect,
                                &mapping);
    if (!address)
    return nvx_rm_valid_protection(protect) ?
               NV_ERR_OPERATING_SYSTEM : NV_ERR_NOT_SUPPORTED;
    *virtualAddress = NV_PTR_TO_NvP64(address);
    *priv = NV_PTR_TO_NvP64(mapping);
    return NV_OK;
}

/* OpenRM 620 BAR1 user mappings arrive as a MemoryArea. Only single-range
 * areas are supported (what a contiguous BAR1 aperture mapping produces). */
NV_STATUS osMapPciMemoryAreaUser(OS_GPU_INFO *osGpuInfo, MemoryArea memArea,
                                 NvU32 protect, NvU32 modeFlag,
                                 NvP64 *virtualAddress, NvP64 *priv)
{
    if (virtualAddress)
        *virtualAddress = NvP64_NULL;
    if (priv)
        *priv = NvP64_NULL;
    {
        static volatile LONG areaTrace;
        if (__sync_fetch_and_add(&areaTrace, 1) < 8) {
            LogStr("NVX [OPENRM-MAP-AREA]: ranges=");LogHex(memArea.numRanges);
            if (memArea.pRanges && memArea.numRanges) {
                LogStr(" start=");LogHex(memArea.pRanges[0].start);
                LogStr(" size=");LogHex(memArea.pRanges[0].size);
            }
            LogStr(" protect=");LogHex(protect);LogStr(" mode=");LogHex(modeFlag);
            LogStr("\n");
        }
    }
    if (memArea.numRanges != 1 || !memArea.pRanges)
        return NV_ERR_NOT_SUPPORTED;
    {
        NV_STATUS st = osMapPciMemoryUser(osGpuInfo, memArea.pRanges[0].start,
                              memArea.pRanges[0].size, protect,
                              virtualAddress, priv, modeFlag);
        static volatile LONG areaFail;
        if (st != NV_OK && __sync_fetch_and_add(&areaFail, 1) < 8) {
            LogStr("NVX [OPENRM-MAP-AREA]: user map status=");LogHex(st);LogStr("\n");
        }
        return st;
    }
}

void osUnmapPciMemoryUser(OS_GPU_INFO *osGpuInfo, NvP64 virtualAddress,
                          NvU64 length, NvP64 priv)
{
    if (nvx_rm_extension_from_os_info(osGpuInfo))
        os_unmap_user_space(NvP64_VALUE(virtualAddress), length,
                            NvP64_VALUE(priv));
}

NV_STATUS osMapPciMemoryKernelOld(OBJGPU *gpu, RmPhysAddr busAddress,
                                  NvU64 length, NvU32 protect,
                                  void **virtualAddress, NvU32 modeFlag)
{
    if (virtualAddress)
        *virtualAddress = NULL;
    if (!virtualAddress || !nvx_rm_extension_from_gpu(gpu))
        return NV_ERR_INVALID_STATE;
    if (!nvx_rm_valid_protection(protect))
        return NV_ERR_NOT_SUPPORTED;
    *virtualAddress = os_map_kernel_space((NvU64)busAddress, length,
                                          modeFlag);
    return *virtualAddress ? NV_OK : NV_ERR_OPERATING_SYSTEM;
}

void osUnmapPciMemoryKernelOld(OBJGPU *gpu, void *virtualAddress)
{
    if (nvx_rm_extension_from_gpu(gpu))
        os_unmap_kernel_space(virtualAddress, 0);
}

NV_STATUS osMapPciMemoryKernel64(OBJGPU *gpu, RmPhysAddr busAddress,
                                 NvU64 length, NvU32 protect,
                                 NvP64 *virtualAddress, NvU32 modeFlag)
{
    void *address = NULL;
    NV_STATUS status;
    if (virtualAddress)
        *virtualAddress = NvP64_NULL;
    if (!virtualAddress)
        return NV_ERR_INVALID_ARGUMENT;
    status = osMapPciMemoryKernelOld(gpu, busAddress, length, protect,
                                    &address, modeFlag);
    if (status == NV_OK)
        *virtualAddress = NV_PTR_TO_NvP64(address);
    return status;
}

void osUnmapPciMemoryKernel64(OBJGPU *gpu, NvP64 virtualAddress)
{
    osUnmapPciMemoryKernelOld(gpu, NvP64_VALUE(virtualAddress));
}

/* Match OpenRM's Unix process-attach contract. PCI user mappings retain their
 * originating XP process in NVX_OPENRM_USER_MAP and attach explicitly during
 * unmap, so this RMAPI bookkeeping hook does not need a second process handle. */
NV_STATUS osAttachToProcess(void **processInfo, NvU32 processId)
{
    (void)processId;
    if (!processInfo)
        return NV_ERR_INVALID_ARGUMENT;
    *processInfo = NULL;
    return NV_OK;
}

void osDetachFromProcess(void *processInfo)
{
    (void)processInfo;
}

NV_STATUS osUserHandleToKernelPtr(NvU32 client, NvP64 handle,
                                  NvP64 *kernelHandle)
{
    (void)client;
    (void)handle;
    if (!kernelHandle)
        return NV_ERR_INVALID_ARGUMENT;
    *kernelHandle = NvP64_NULL;
    /* XP RMAPI has no registered user OS-event handle service yet. */
    return NV_ERR_NOT_SUPPORTED;
}

void osFlushCpuWriteCombineBuffer(void)
{
    /* Drain x86/x64 write-combined stores before handing data to the GPU. */
    __sync_synchronize();
}

/* XP miniport ownership does not expose ACPI interpreter callbacks. Keep the
 * optional platform/display ACPI controls disabled with upstream error status. */
NV_STATUS osCallACPI_DSM(OBJGPU *gpu, ACPI_DSM_FUNCTION function,
                         NvU32 subfunction, NvU32 *inOut, NvU16 *size)
{
    (void)gpu;
    (void)function;
    (void)subfunction;
    (void)inOut;
    (void)size;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osCallACPI_DOD(OBJGPU *gpu, NvU32 *output, NvU32 *size)
{
    (void)gpu;
    (void)output;
    (void)size;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osCallACPI_DDC(OBJGPU *gpu, NvU32 acpiId, NvU8 *output,
                         NvU32 *size, NvBool multiBlock)
{
    (void)gpu;
    (void)acpiId;
    (void)output;
    (void)size;
    (void)multiBlock;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osCallACPI_NVHG_ROM(OBJGPU *gpu, NvU32 *input, NvU32 *output)
{
    (void)gpu;
    (void)input;
    (void)output;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osCallACPI_MXDS(OBJGPU *gpu, NvU32 acpiId, NvU32 *inOut)
{
    (void)gpu;
    (void)acpiId;
    (void)inOut;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osCallACPI_MXDM(OBJGPU *gpu, NvU32 acpiId, NvU32 *inOut)
{
    (void)gpu;
    (void)acpiId;
    (void)inOut;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osGetAcpiRsdpFromUefi(NvU32 *rsdpAddress)
{
    if (rsdpAddress)
        *rsdpAddress = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NvBool osNumaOnliningEnabled(OS_GPU_INFO *osGpuInfo)
{
    (void)osGpuInfo;
    return NV_FALSE;
}

NV_STATUS osGetFbNumaInfo(OBJGPU *gpu, NvU64 *physicalAddress,
                          NvU64 *physicalSize, NvU64 *reservedAddress,
                          NvS32 *nodeId)
{
    (void)gpu;
    if (physicalAddress)
        *physicalAddress = 0;
    if (physicalSize)
        *physicalSize = 0;
    if (reservedAddress)
        *reservedAddress = 0;
    if (nodeId)
        *nodeId = -1;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osGetEgmInfo(OBJGPU *gpu, NvU64 *physicalAddress, NvU64 *bytes,
                       NvS32 *nodeId)
{
    (void)gpu;
    if (physicalAddress)
        *physicalAddress = 0;
    if (bytes)
        *bytes = 0;
    if (nodeId)
        *nodeId = -1;
    return NV_ERR_NOT_SUPPORTED;
}

void osGetNumaMemoryUsage(NvS32 numaId, NvU64 *freeBytes, NvU64 *totalBytes)
{
    (void)numaId;
    if (freeBytes)
        *freeBytes = 0;
    if (totalBytes)
        *totalBytes = 0;
}

NV_STATUS osNumaMemblockSize(NvU64 *bytes)
{
    if (bytes)
        *bytes = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osNumaAddGpuMemory(OS_GPU_INFO *osGpuInfo, NvU64 offset,
                             NvU64 bytes, NvU32 *nodeId)
{
    (void)osGpuInfo;
    (void)offset;
    (void)bytes;
    if (nodeId)
        *nodeId = 0;
    return NV_ERR_NOT_SUPPORTED;
}

void osNumaRemoveGpuMemory(OS_GPU_INFO *osGpuInfo, NvU64 offset,
                           NvU64 bytes, NvU32 nodeId)
{
    (void)osGpuInfo;
    (void)offset;
    (void)bytes;
    (void)nodeId;
}

NV_STATUS osAllocPagesNode(NvS32 nodeId, NvLength bytes, NvU32 flags,
                           NvU64 *physicalAddresses)
{
    (void)nodeId;
    (void)bytes;
    (void)flags;
    if (physicalAddresses)
        *physicalAddresses = 0;
    return NV_ERR_NOT_SUPPORTED;
}

void osAllocAcquirePage(NvU64 pageAddress, NvU32 flags)
{
    (void)pageAddress;
    (void)flags;
}

void osAllocReleasePage(NvU64 pageAddress, NvU32 flags)
{
    (void)pageAddress;
    (void)flags;
}

NvU32 osGetPageRefcount(NvU64 pageAddress)
{
    (void)pageAddress;
    /* Conservatively keep pages ineligible for Linux NUMA page reuse. */
    return 1;
}

NvU32 osCountTailPages(NvU64 pageAddress)
{
    (void)pageAddress;
    return 0;
}

void osWaitForIbmnpuRsync(nv_state_t *nv)
{
    (void)nv;
    /* No IBM NPU participates in XP; retain the required CPU ordering fence. */
    __sync_synchronize();
}

NvBool osTestPcieExtendedConfigAccess(void *handle, NvU32 offset)
{
    (void)handle;
    (void)offset;
    return NV_FALSE;
}

/* OpenRM 535's Unix backend leaves the legacy RM semaphore unallocated and
 * relies on its basic lock model. Preserve that contract; XP's OSAPI lock and
 * NvPort synchronization primitives protect the actual shared objects. */
NV_STATUS osAcquireRmSema(void *sema)
{
    (void)sema;
    return NV_OK;
}

NV_STATUS osCondAcquireRmSema(void *sema)
{
    (void)sema;
    return NV_OK;
}

void osReleaseRmSema(void *sema, OBJGPU *gpu)
{
    (void)sema;
    (void)gpu;
}

/* Preserve upstream kernel-callback event delivery for OpenRM's engines.
 * RM client OS-event handles have no XP control ABI yet, so those explicitly
 * report unsupported instead of being mistaken for delivered notifications. */
NV_STATUS osNotifyEvent(OBJGPU *gpu, PEVENTNOTIFICATION notification,
                        NvU32 method, NvU32 data, NV_STATUS status,
                        NvBool isUserOsEvent)
{
    (void)isUserOsEvent;
    if (!gpu || !notification)
        return NV_ERR_INVALID_ARGUMENT;
    if (notification->NotifyType == NV01_EVENT_KERNEL_CALLBACK) {
        void (*callback)(void *) =
            (void (*)(void *))NvP64_VALUE(notification->Data);
        if (!callback)
            return NV_ERR_INVALID_ARGUMENT;
        callback((void *)NV_GET_NV_STATE(gpu));
        return NV_OK;
    }
    if (notification->NotifyType == NV01_EVENT_KERNEL_CALLBACK_EX) {
        NVOS10_EVENT_KERNEL_CALLBACK_EX *callback =
            (NVOS10_EVENT_KERNEL_CALLBACK_EX *)
                NvP64_VALUE(notification->Data);
        if (!callback || !callback->func)
            return NV_ERR_INVALID_ARGUMENT;
        callback->func(callback->arg, NULL, notification->hEvent,
                       data, (NvU32)status);
        (void)method;
        return NV_OK;
    }
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS osEventNotificationWithInfo(OBJGPU *gpu,
                                      PEVENTNOTIFICATION notifications,
                                      NvU32 notifyIndex, NvU32 info32,
                                      NvU16 info16, void *eventData,
                                      NvU32 eventDataSize)
{
    PEVENTNOTIFICATION notification;
    NV_STATUS result = NV_OK;
    if (!gpu)
        return NV_ERR_INVALID_ARGUMENT;
    for (notification = notifications; notification;
         notification = notification->Next) {
        if (notifyIndex != OS_EVENT_NOTIFICATION_INDEX_ALL &&
            notification->NotifyIndex != notifyIndex)
            continue;
        if (notification->NotifyType == NV01_EVENT_KERNEL_CALLBACK) {
            void (*callback)(void *) =
                (void (*)(void *))NvP64_VALUE(notification->Data);
            if (!callback)
                return NV_ERR_INVALID_ARGUMENT;
            callback((void *)NV_GET_NV_STATE(gpu));
        } else if (notification->NotifyType ==
                   NV01_EVENT_KERNEL_CALLBACK_EX) {
            NVOS10_EVENT_KERNEL_CALLBACK_EX *callback =
                (NVOS10_EVENT_KERNEL_CALLBACK_EX *)
                    NvP64_VALUE(notification->Data);
            if (!callback || !callback->func)
                return NV_ERR_INVALID_ARGUMENT;
            callback->func(callback->arg, eventData, notification->hEvent,
                           0, NV_OK);
        } else {
            result = NV_ERR_NOT_SUPPORTED;
        }
    }
    (void)info32;
    (void)info16;
    (void)eventDataSize;
    return result;
}

NV_STATUS osEventNotification(OBJGPU *gpu,
                              PEVENTNOTIFICATION notifications,
                              NvU32 notifyIndex, void *eventData,
                              NvU32 eventDataSize)
{
    return osEventNotificationWithInfo(gpu, notifications, notifyIndex,
                                       0, 0, eventData, eventDataSize);
}

/* XP has no Linux capability filesystem. The RM profile disables MIG and
 * fabric management, so leave the capability root absent (the upstream GPU
 * registration path treats that as an optional facility) and fail any direct
 * capability operation closed. These are OS-contract shims, not RM features.
 */
nv_cap_t *nvidia_caps_root = NULL;

nv_cap_t *NV_API_CALL os_nv_cap_init(const char *path)
{
    (void)path;
    return NULL;
}

nv_cap_t *NV_API_CALL os_nv_cap_create_dir_entry(nv_cap_t *parent,
                                                  const char *name, int mode)
{
    (void)parent;
    (void)name;
    (void)mode;
    return NULL;
}

nv_cap_t *NV_API_CALL os_nv_cap_create_file_entry(nv_cap_t *parent,
                                                   const char *name, int mode)
{
    (void)parent;
    (void)name;
    (void)mode;
    return NULL;
}

void NV_API_CALL os_nv_cap_destroy_entry(nv_cap_t *entry)
{
    (void)entry;
}

int NV_API_CALL os_nv_cap_validate_and_dup_fd(const nv_cap_t *entry, int fd)
{
    (void)entry;
    (void)fd;
    return -1;
}

void NV_API_CALL os_nv_cap_close_fd(int fd)
{
    (void)fd;
}

NV_STATUS NV_API_CALL nv_acquire_fabric_mgmt_cap(int fd, int *dupedFd)
{
    (void)fd;
    if (dupedFd)
        *dupedFd = -1;
    return NV_ERR_NOT_SUPPORTED;
}

/* osRmCapRegisterGpu reads the minor before checking the absent root. The
 * number is never consumed by XP; no Linux device-node identity exists here.
 */
NvU32 NV_API_CALL nv_get_dev_minor(nv_state_t *nv)
{
    (void)nv;
    return 0;
}

/* XP does not provide NVIDIA's Linux GPU-memory NUMA onlining or EGM
 * interfaces. Report the feature as unavailable so RM keeps framebuffer
 * memory under its normal ownership and does not enter the Linux NUMA path.
 */
NV_STATUS NV_API_CALL nv_get_device_memory_config(
    nv_state_t *nv, NvU64 *base, NvU64 *size, NvU64 *reservedBase,
    NvU64 *reservedSize, NvU32 *flags, NvS32 *nodeId)
{
    (void)nv;
    (void)base;
    (void)size;
    (void)reservedBase;
    (void)reservedSize;
    (void)flags;
    if (nodeId)
        *nodeId = NV0000_CTRL_NO_NUMA_NODE;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL nv_get_egm_info(nv_state_t *nv, NvU64 *base,
                                       NvU64 *size, NvS32 *nodeId)
{
    (void)nv;
    (void)base;
    (void)size;
    (void)nodeId;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL os_numa_memblock_size(NvU64 *memblockSize)
{
    if (memblockSize)
        *memblockSize = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL os_get_numa_node_memory_usage(
    NvS32 nodeId, NvU64 *totalBytes, NvU64 *freeBytes)
{
    (void)nodeId;
    if (totalBytes)
        *totalBytes = 0;
    if (freeBytes)
        *freeBytes = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL os_numa_add_gpu_memory(void *gpuHandle, NvU64 offset,
                                              NvU64 size, NvU32 *nodeId)
{
    (void)gpuHandle;
    (void)offset;
    (void)size;
    (void)nodeId;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL os_numa_remove_gpu_memory(void *gpuHandle, NvU64 offset,
                                                 NvU64 size, NvU32 nodeId)
{
    (void)gpuHandle;
    (void)offset;
    (void)size;
    (void)nodeId;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL os_alloc_pages_node(NvS32 nodeId, NvU32 size,
                                           NvU32 flags, NvU64 *physicalAddress)
{
    (void)nodeId;
    (void)size;
    (void)flags;
    if (physicalAddress)
        *physicalAddress = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL os_get_page(NvU64 address)
{
    (void)address;
    NV_ASSERT(!"XP cannot reference a Linux NUMA-allocated page");
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL os_put_page(NvU64 address)
{
    (void)address;
    NV_ASSERT(!"XP cannot release a Linux NUMA-allocated page");
    return NV_ERR_NOT_SUPPORTED;
}

NvU32 NV_API_CALL os_get_page_refcount(NvU64 address)
{
    (void)address;
    NV_ASSERT(!"XP has no Linux NUMA page refcount");
    /* Refuse page reuse if an accidentally enabled NUMA path asks. */
    return NV_U32_MAX;
}

NvU32 NV_API_CALL os_count_tail_pages(NvU64 address)
{
    (void)address;
    NV_ASSERT(!"XP has no Linux compound-page metadata");
    return 1;
}

NV_STATUS NV_API_CALL os_offline_page_at_address(NvU64 address)
{
    (void)address;
    return NV_ERR_NOT_SUPPORTED;
}

NvBool os_dma_buf_enabled = NV_FALSE;
/* 620 os-interface.h globals read by the Unix osInitSystemStaticConfig and
 * friends. XP has no confidential computing, TDISP or IMEX channels. */
NvBool os_cc_enabled = NV_FALSE;
NvBool os_cc_sev_snp_enabled = NV_FALSE;
NvBool os_cc_sme_enabled = NV_FALSE;
NvBool os_cc_snp_vtom_enabled = NV_FALSE;
NvBool os_cc_tdx_enabled = NV_FALSE;
NvBool os_tdisp_enabled = NV_FALSE;
NvBool os_imex_channel_is_supported = NV_FALSE;

/* Linux clips the x86 emulator's standard VGA/ROM windows against its global
 * iomem_resource tree. XP has no equivalent resource tree in the miniport
 * contract. Keep RM's fixed firmware windows; os_map_kernel_space maps them
 * through VideoPortMapMemory and fails adapter initialization if unavailable.
 */
void NV_API_CALL nv_get_updated_emu_seg(NvU32 *start, NvU32 *end)
{
    if (!start || !end || *start >= *end)
        return;
}

/* These Linux facilities have no XP contract and are outside the requested
 * local-GPU init/2D/3D path. Peer/NVSwitch code must see them as unavailable.
 */
NvBool NV_API_CALL os_is_nvswitch_present(void)
{
    return NV_FALSE;
}

NV_STATUS NV_API_CALL nv_get_ibmnpu_relaxed_ordering_mode(
    nv_state_t *nv, NvBool *mode)
{
    (void)nv;
    if (mode)
        *mode = NV_FALSE;
    return NV_ERR_NOT_SUPPORTED;
}

void NV_API_CALL nv_wait_for_ibmnpu_rsync(nv_state_t *nv)
{
    (void)nv;
    NV_ASSERT(!"IBM NPU rsync is unavailable on XP");
}

NV_STATUS NV_API_CALL os_enable_pci_req_atomics(
    void *gpuHandle, enum os_pci_req_atomics_type type)
{
    (void)gpuHandle;
    (void)type;
    return NV_ERR_NOT_SUPPORTED;
}

extern VP_STATUS NTAPI VideoPortCreateEvent(PVOID, ULONG, PVOID, PVOID *);
extern VP_STATUS NTAPI VideoPortDeleteEvent(PVOID, PVOID);
extern LONG NTAPI VideoPortSetEvent(PVOID, PVOID);
extern VP_STATUS NTAPI VideoPortWaitForSingleObject(PVOID, PVOID,
                                                     PLARGE_INTEGER);
extern UCHAR NTAPI VideoPortGetCurrentIrql(VOID);

/* OpenRM's Unix wait queue is a Linux completion. Use a VideoPort notification
 * event so wake-all and persistent-signaled semantics match complete_all(). */
struct os_wait_queue {
    PVOID Owner;
    PVOID Event;
};

#define NVX_OPENRM_WAIT_QUEUE_TAG 0x71574d4eUL

NV_STATUS NV_API_CALL os_alloc_wait_queue(os_wait_queue **waitQueue)
{
    PVOID owner;
    os_wait_queue *queue;
    VP_STATUS status;

    if (!waitQueue)
        return NV_ERR_INVALID_ARGUMENT;
    *waitQueue = NULL;
    owner = nvx_rm_port_get_owner();
    if (!owner)
        return NV_ERR_OPERATING_SYSTEM;

    queue = (os_wait_queue *)VideoPortAllocatePool(
        owner, VpNonPagedPool, sizeof(*queue), NVX_OPENRM_WAIT_QUEUE_TAG);
    if (!queue)
        return NV_ERR_NO_MEMORY;
    VideoPortZeroMemory(queue, sizeof(*queue));
    queue->Owner = owner;

    /* VideoPort event type 1 is a notification event: all waiters wake and
     * the event remains signaled, matching Linux complete_all(). */
    status = VideoPortCreateEvent(owner, 1U, NULL, &queue->Event);
    if (status != NO_ERROR || !queue->Event) {
        VideoPortFreePool(owner, queue);
        return NV_ERR_OPERATING_SYSTEM;
    }

    *waitQueue = queue;
    return NV_OK;
}

void NV_API_CALL os_free_wait_queue(os_wait_queue *queue)
{
    if (!queue)
        return;
    if (queue->Event)
        (void)VideoPortDeleteEvent(queue->Owner, queue->Event);
    VideoPortFreePool(queue->Owner, queue);
}

void NV_API_CALL os_wait_uninterruptible(os_wait_queue *queue)
{
    if (!queue || !queue->Event || VideoPortGetCurrentIrql() != 0) {
        NV_ASSERT(queue != NULL && queue->Event != NULL &&
                  VideoPortGetCurrentIrql() == 0);
        return;
    }
    (void)VideoPortWaitForSingleObject(queue->Owner, queue->Event, NULL);
}

void NV_API_CALL os_wait_interruptible(os_wait_queue *queue)
{
    /* XP miniport waits have no Linux signal-interruption contract. */
    os_wait_uninterruptible(queue);
}

void NV_API_CALL os_wake_up(os_wait_queue *queue)
{
    if (queue && queue->Event)
        (void)VideoPortSetEvent(queue->Owner, queue->Event);
}

/* XP has no ACPI OS service in this miniport port. Keep optional upstream
 * ACPI paths explicit and fail closed; core GPU init must treat these as
 * unavailable, while normal PCI display and power management continue. */
void NV_API_CALL nv_acpi_methods_init(NvU32 *handlesPresent)
{
    if (handlesPresent)
        *handlesPresent = 0;
}

void NV_API_CALL nv_acpi_methods_uninit(void)
{
}

NV_STATUS NV_API_CALL nv_acpi_dsm_method(
    nv_state_t *nv, NvU8 *guid, NvU32 revision, NvBool nvpcf,
    NvU32 subFunction, void *input, NvU16 inputSize, NvU32 *outStatus,
    void *output, NvU16 *outputSize)
{
    (void)nv; (void)guid; (void)revision; (void)nvpcf;
    (void)subFunction; (void)input; (void)inputSize; (void)output;
    if (outStatus) *outStatus = 0;
    if (outputSize) *outputSize = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL nv_acpi_ddc_method(
    nv_state_t *nv, void *edid, NvU32 *size, NvBool multiBlock)
{
    (void)nv; (void)edid; (void)multiBlock;
    if (size) *size = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL nv_acpi_dod_method(nv_state_t *nv, NvU32 *output,
                                          NvU32 *size)
{
    (void)nv; (void)output;
    if (size) *size = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL nv_acpi_rom_method(nv_state_t *nv, NvU32 *input,
                                          NvU32 *output)
{
    (void)nv; (void)input; (void)output;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL nv_acpi_get_powersource(NvU32 *plugged)
{
    if (plugged) *plugged = 0;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL nv_acpi_mux_method(nv_state_t *nv, NvU32 *inOut,
                                          NvU32 muxId, const char *method)
{
    (void)nv; (void)inOut; (void)muxId; (void)method;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS NV_API_CALL os_get_acpi_rsdp_from_uefi(NvU32 *rsdpAddress)
{
    if (rsdpAddress) *rsdpAddress = 0;
    return NV_ERR_NOT_SUPPORTED;
}

extern VOID NTAPI VideoPortQuerySystemTime(PLARGE_INTEGER systemTime);
extern LONGLONG NTAPI VideoPortQueryPerformanceCounter(
    PVOID deviceExtension, PLONGLONG performanceFrequency);
extern VP_STATUS NTAPI VideoPortCreateEvent(PVOID, ULONG, PVOID, PVOID *);
extern VP_STATUS NTAPI VideoPortDeleteEvent(PVOID, PVOID);
extern LONG NTAPI VideoPortSetEvent(PVOID, PVOID);
extern VP_STATUS NTAPI VideoPortWaitForSingleObject(PVOID, PVOID,
                                                     PLARGE_INTEGER);
extern UCHAR NTAPI VideoPortGetCurrentIrql(VOID);
#if defined(NVX_OPENRM_OS_WIN98)
extern CHAR KeNumberProcessors;
extern BOOLEAN KdDebuggerEnabled;
#else
__declspec(dllimport) extern CHAR KeNumberProcessors;
__declspec(dllimport) extern BOOLEAN KdDebuggerEnabled;
#endif
extern VOID NTAPI KeBugCheckEx(ULONG, ULONG_PTR, ULONG_PTR, ULONG_PTR,
                               ULONG_PTR);
extern VP_STATUS NTAPI VideoPortMapMemory(PVOID, PHYSICAL_ADDRESS, PULONG,
                                          PULONG, PVOID *);
extern VP_STATUS NTAPI VideoPortUnmapMemory(PVOID, PVOID, HANDLE);
extern NV_STATUS nvx_openrm_register_supported_hals(void);
extern VP_STATUS NTAPI VideoPortGetRegistryParameters(
    PVOID, PWSTR, UCHAR,
    VP_STATUS (NTAPI *)(PVOID, PVOID, PWSTR, PVOID, ULONG), PVOID);
extern VP_STATUS NTAPI VideoPortSetRegistryParameters(PVOID, PWSTR,
                                                       PVOID, ULONG);

#define NVX_RM_PAGE_BACKING_MAGIC 0x524d5047UL
#define NVX_RM_PAGE_SHIFT 12U
#define NVX_RM_PAGE_SIZE (1UL << NVX_RM_PAGE_SHIFT)
#define NVX_RM_LARGE_GSP_IMAGE_MIN_PAGES 0x1000ULL
/* WDM MEMORY_CACHING_TYPE values from the XP DDK. */
#define NVX_WDM_CACHE_NONCACHED 0U
#define NVX_WDM_CACHE_CACHED 1U
#define NVX_WDM_CACHE_WRITECOMBINED 2U
typedef struct _NVX_RM_PAGE_BACKING {
    ULONG Magic;
    PVOID Owner;
    PVOID Mdl;
    PVOID ContiguousVirtual;
    NvU64 DmaLogicalAddress;
    NvU64 Bytes;
    NvU32 BackingBytes;
    NvU32 PageCount;
    NvU32 CacheAttrib;
    ULONG WdmCacheType;
    NvBool Contiguous;
    NvBool DmaMapped;
    NvBool DmaCommonBuffer;
} NVX_RM_PAGE_BACKING;

/* User MDL aliases belong to the process in which the map was created.
 * Reuse OpenRM's VideoPort mapping ownership rule: keep a referenced process
 * and unmap in that address space even if RM teardown arrives elsewhere. */
typedef struct _NVX_RM_USER_MDL_MAP {
    PVOID Owner;
    PVOID Process;
    PVOID Base;
    PVOID Mdl;
    NvBool Contiguous;
    NvU32 Magic;
} NVX_RM_USER_MDL_MAP;

#define NVX_RM_USER_MDL_MAP_MAGIC 0x4d55524eUL

extern PVOID NTAPI IoGetCurrentProcess(VOID);
extern LONG_PTR __fastcall ObfReferenceObject(PVOID object);
extern LONG_PTR __fastcall ObfDereferenceObject(PVOID object);
extern VOID NTAPI KeStackAttachProcess(PVOID process, PVOID apcState);
extern VOID NTAPI KeUnstackDetachProcess(PVOID apcState);

static NvBool nvx_rm_cache_type(NvU32 cacheAttrib, ULONG *wdmCacheType)
{
    if (!wdmCacheType)
        return NV_FALSE;
    switch (cacheAttrib) {
    case NV_MEMORY_CACHED:
        *wdmCacheType = NVX_WDM_CACHE_CACHED;
        return NV_TRUE;
    case NV_MEMORY_UNCACHED:
        *wdmCacheType = NVX_WDM_CACHE_NONCACHED;
        return NV_TRUE;
    case NV_MEMORY_WRITECOMBINED:
        *wdmCacheType = NVX_WDM_CACHE_WRITECOMBINED;
        return NV_TRUE;
    default:
        return NV_FALSE;
    }
}

static NVX_RM_PAGE_BACKING *nvx_rm_page_backing(MEMORY_DESCRIPTOR *memDesc)
{
    NVX_RM_PAGE_BACKING *backing;
    if (!memDesc)
        return NULL;
    backing = (NVX_RM_PAGE_BACKING *)memdescGetMemData(memDesc);
    if (!backing || backing->Magic != NVX_RM_PAGE_BACKING_MAGIC ||
        backing->Owner != nvx_rm_port_get_owner())
        return NULL;
    return backing;
}

static NvBool nvx_rm_mapping_contains(const DEVICE_MAPPING *mapping,
                                      NvU32 offset, NvU32 width)
{
    return mapping && mapping->gpuNvAddr && width &&
           offset <= mapping->gpuNvLength &&
           width <= mapping->gpuNvLength - offset;
}

/* OpenRM's OS_GPU_INFO is nv_state_t. Its os_state is the existing XP
 * miniport extension; keep that ownership bridge explicit at every RM call. */
static PNVX_DEVICE_EXTENSION nvx_rm_extension_from_os_info(
    OS_GPU_INFO *osGpuInfo)
{
    nv_state_t *nv = (nv_state_t *)osGpuInfo;
    PVOID owner = nvx_rm_port_get_owner();
    if (!nv || !owner || nv->os_state != owner)
        return NULL;
    return (PNVX_DEVICE_EXTENSION)nv->os_state;
}

static PNVX_DEVICE_EXTENSION nvx_rm_extension_from_gpu(OBJGPU *gpu)
{
    return gpu ? nvx_rm_extension_from_os_info(gpu->pOsGpuInfo) : NULL;
}

NvU8 osDevReadReg008(OBJGPU *gpu, DEVICE_MAPPING *mapping, NvU32 offset)
{
    (void)gpu;
    if (!nvx_rm_mapping_contains(mapping, offset, 1U))
        return 0;
    return VideoPortReadRegisterUchar((PUCHAR)mapping->gpuNvAddr + offset);
}

NvU16 osDevReadReg016(OBJGPU *gpu, DEVICE_MAPPING *mapping, NvU32 offset)
{
    NvU16 value;
    (void)gpu;
    if (!nvx_rm_mapping_contains(mapping, offset, 2U))
        return 0;
    value = VideoPortReadRegisterUchar((PUCHAR)mapping->gpuNvAddr + offset);
    value |= (NvU16)VideoPortReadRegisterUchar(
        (PUCHAR)mapping->gpuNvAddr + offset + 1U) << 8;
    return value;
}

NvU32 osDevReadReg032(OBJGPU *gpu, DEVICE_MAPPING *mapping, NvU32 offset)
{
    (void)gpu;
    if (!nvx_rm_mapping_contains(mapping, offset, 4U) || (offset & 3U))
        return 0;
    return VideoPortReadRegisterUlong(
        (PULONG)((PUCHAR)mapping->gpuNvAddr + offset));
}

void osDevWriteReg008(OBJGPU *gpu, DEVICE_MAPPING *mapping, NvU32 offset,
                      NvV8 value)
{
    (void)gpu;
    if (nvx_rm_mapping_contains(mapping, offset, 1U))
        VideoPortWriteRegisterUchar((PUCHAR)mapping->gpuNvAddr + offset,
                                    (UCHAR)value);
}

void osDevWriteReg016(OBJGPU *gpu, DEVICE_MAPPING *mapping, NvU32 offset,
                      NvV16 value)
{
    NvU16 bits = (NvU16)value;
    (void)gpu;
    if (!nvx_rm_mapping_contains(mapping, offset, 2U))
        return;
    VideoPortWriteRegisterUchar((PUCHAR)mapping->gpuNvAddr + offset,
                                (UCHAR)bits);
    VideoPortWriteRegisterUchar((PUCHAR)mapping->gpuNvAddr + offset + 1U,
                                (UCHAR)(bits >> 8));
}

void osDevWriteReg032(OBJGPU *gpu, DEVICE_MAPPING *mapping, NvU32 offset,
                      NvV32 value)
{
    (void)gpu;
    if (!nvx_rm_mapping_contains(mapping, offset, 4U) || (offset & 3U))
        return;
    VideoPortWriteRegisterUlong((PULONG)((PUCHAR)mapping->gpuNvAddr + offset),
                                value);
}

NvBool osIsGpuAccessible(OBJGPU *gpu)
{
    PNVX_DEVICE_EXTENSION adapter = nvx_rm_extension_from_gpu(gpu);
    if (!adapter)
        return NV_FALSE;
    if (!adapter->Bar0MmioVirtual || adapter->Bar0Length < sizeof(ULONG))
        return NV_FALSE;
    return VideoPortReadRegisterUlong((PULONG)adapter->Bar0MmioVirtual) !=
           0xffffffffU ? NV_TRUE : NV_FALSE;
}

NV_STATUS osDelayUs(NvU32 microseconds)
{
    LARGE_INTEGER timeout;
    PVOID event = NULL;
    PVOID owner;
    VP_STATUS status;
    NvU64 timeout100ns;

    if (microseconds == 0)
        return NV_OK;
    if (microseconds <= 100U) {
        VideoPortStallExecution(microseconds);
        return NV_OK;
    }
    if (VideoPortGetCurrentIrql() != 0) {
        /* Match Linux udelay fallback for short waits when sleeping is illegal. */
        if (microseconds <= 1000U) {
            NvU32 remaining = microseconds;
            while (remaining > 0U) {
                NvU32 chunk = remaining > 50U ? 50U : remaining;
                VideoPortStallExecution(chunk);
                remaining -= chunk;
            }
            return NV_OK;
        }
        return NV_ERR_INVALID_STATE;
    }
    owner = nvx_rm_port_get_owner();
    if (!owner)
        return NV_ERR_OPERATING_SYSTEM;

    /* VideoPort's SYNCHRONIZATION_EVENT flag is zero. */
    status = VideoPortCreateEvent(owner, 0, NULL, &event);
    if (status != NO_ERROR || !event)
        return NV_ERR_OPERATING_SYSTEM;

    timeout100ns = (NvU64)microseconds * 10ULL;
    timeout.QuadPart = -(LONGLONG)timeout100ns;
    status = VideoPortWaitForSingleObject(owner, event, &timeout);
    (void)VideoPortDeleteEvent(owner, event);
    return status == (VP_STATUS)STATUS_TIMEOUT || status == NO_ERROR ?
           NV_OK : NV_ERR_OPERATING_SYSTEM;
}

NV_STATUS osDelay(NvU32 milliseconds)
{
    NvU64 microseconds = (NvU64)milliseconds * 1000ULL;
    while (microseconds) {
        NvU32 delay = microseconds > 0xffffffffULL ? 0xffffffffU :
                      (NvU32)microseconds;
        NV_STATUS status = osDelayUs(delay);
        if (status != NV_OK)
            return status;
        microseconds -= delay;
    }
    return NV_OK;
}

NV_STATUS osDelayNs(NvU32 nanoseconds)
{
    NvU32 microseconds;
    if (nanoseconds == 0)
        return NV_OK;
    microseconds = nanoseconds / 1000U +
                   ((nanoseconds % 1000U) != 0U ? 1U : 0U);
    return osDelayUs(microseconds);
}

static NvU64 nvx_rm_mul_div_u64(NvU64 value, NvU64 num, NvU64 den)
{
    /* Overflow-safe (value * num) / den for 32-bit and 64-bit XP builds. */
    NvU64 q = value / den;
    NvU64 r = value % den;
    NvU64 res = q * num;
    if (r <= (~(NvU64)0) / num) {
        res += (r * num) / den;
    } else {
        /* Fallback: shift both r and den down until r * num fits in 64 bits. */
        NvU64 rScaled = r;
        NvU64 dScaled = den;
        while (dScaled > 1ULL && rScaled > (~(NvU64)0) / num) {
            rScaled >>= 1;
            dScaled >>= 1;
        }
        res += dScaled ? (rScaled * num) / dScaled : 0ULL;
    }
    return res;
}

static volatile NvU64 g_nvxRmLastMonotonicNs;
static volatile NvU64 g_nvxRmMonotonicFreq;
static volatile LONG g_nvxRmQpcFallbackActive;

/* Diagnostic: report raw counter steps that look like a clock problem.
 * Reads from different CPUs may differ slightly; only large steps are logged,
 * and at most 16 per boot. */
static volatile NvU64 g_nvxRmRawLastNs;
static volatile LONG g_nvxRmClockStepLogs;

static void nvx_rm_log_clock_step(NvU64 rawNs, NvU64 hz)
{
    NvU64 prev = g_nvxRmRawLastNs;
    NvU64 delta;
    NvU32 cpu;

    g_nvxRmRawLastNs = rawNs;
    if (prev == 0 || g_nvxRmClockStepLogs >= 16)
        return;
    if (rawNs >= prev) {
        delta = rawNs - prev;
        if (delta < 50000000ULL)            /* 50 ms forward */
            return;
    } else {
        delta = prev - rawNs;
        if (delta < 1000000ULL)             /* 1 ms backward */
            return;
    }
    if (__sync_add_and_fetch(&g_nvxRmClockStepLogs, 1) > 16)
        return;
    cpu = osGetCurrentProcessorNumber();
    LogStr(rawNs >= prev ? "NVX [OPENRM-TIME]: counter step forward ns=" :
                           "NVX [OPENRM-TIME]: counter step backward ns=");
    LogHex(delta);
    LogStr(" cpu=");
    LogHex(cpu);
    LogStr(" hz=");
    LogHex(hz);
    LogStr("\n");
}

static NvU64 nvx_rm_clamp_monotonic_ns(NvU64 candidate)
{
    for (;;) {
        NvU64 prev = g_nvxRmLastMonotonicNs;
        if (candidate <= prev)
            return prev;
        if (__sync_bool_compare_and_swap(&g_nvxRmLastMonotonicNs,
                                          prev, candidate))
            return candidate;
    }
}

static NV_STATUS nvx_rm_query_monotonic_ns(NvU64 *nanoseconds,
                                            NvU64 *frequencyOut)
{
    static volatile LONG qpcInfoLogged;
    static volatile LONG qpcFallbackLogged;
    PVOID owner = nvx_rm_port_get_owner();
    LONGLONG frequency = 0;
    LONGLONG counter;
    LARGE_INTEGER systemTime;
    NvU64 ticks, hz, ns;

    if (nanoseconds)
        *nanoseconds = 0;
    if (frequencyOut)
        *frequencyOut = 0;
    if (!owner || !nanoseconds)
        return NV_ERR_OPERATING_SYSTEM;
    counter = VideoPortQueryPerformanceCounter(owner, &frequency);
    if (counter >= 0 && frequency > 0) {
        ticks = (NvU64)counter;
        hz = (NvU64)frequency;
        ns = nvx_rm_mul_div_u64(ticks, 1000000000ULL, hz);
        nvx_rm_log_clock_step(ns, hz);
        g_nvxRmMonotonicFreq = hz;
        g_nvxRmQpcFallbackActive = 0;
        if (__sync_lock_test_and_set(&qpcInfoLogged, 1) == 0) {
            LogStr("NVX [OPENRM-TIME]: monotonic source=QPC freq=");
            LogHex(hz);
            LogStr("\n");
        }
        *nanoseconds = nvx_rm_clamp_monotonic_ns(ns);
        if (frequencyOut)
            *frequencyOut = hz;
        return NV_OK;
    }

    g_nvxRmMonotonicFreq = 10000000ULL;
    g_nvxRmQpcFallbackActive = 1;
    if (__sync_lock_test_and_set(&qpcFallbackLogged, 1) == 0) {
        LogStr("NVX [OPENRM-TIME]: QPC unavailable; using system-time fallback.\n");
    }
    VideoPortQuerySystemTime(&systemTime);
    if (systemTime.QuadPart < 0)
        return NV_ERR_OPERATING_SYSTEM;
    ns = (NvU64)systemTime.QuadPart * 100ULL;
    *nanoseconds = nvx_rm_clamp_monotonic_ns(ns);
    if (frequencyOut)
        *frequencyOut = 10000000ULL;
    return NV_OK;
}

void nvx_openrm_get_time_diag(NvU64 *freqOut, NvU32 *fallbackOut)
{
    if (freqOut)
        *freqOut = g_nvxRmMonotonicFreq;
    if (fallbackOut)
        *fallbackOut = g_nvxRmQpcFallbackActive ? 1U : 0U;
}

NV_STATUS osGetCurrentTick(NvU64 *timeInNs)
{
    return nvx_rm_query_monotonic_ns(timeInNs, NULL);
}

NV_STATUS osGetPerformanceCounter(NvU64 *timeInNs)
{
    return nvx_rm_query_monotonic_ns(timeInNs, NULL);
}

NvU64 osGetTickResolution(void)
{
    PVOID owner = nvx_rm_port_get_owner();
    LONGLONG frequency = 0;
    NvU64 hz;
    if (!owner || VideoPortQueryPerformanceCounter(owner, &frequency) < 0 ||
        frequency <= 0)
        return 0;
    hz = (NvU64)frequency;
    return 1000000000ULL / hz +
           ((1000000000ULL % hz) != 0 ? 1ULL : 0ULL);
}

NvU64 osGetTimestamp(void)
{
    PVOID owner = nvx_rm_port_get_owner();
    if (!owner)
        return 0;
    return (NvU64)VideoPortQueryPerformanceCounter(owner, NULL);
}

NvU64 osGetTimestampFreq(void)
{
    PVOID owner = nvx_rm_port_get_owner();
    LONGLONG frequency = 0;
    if (!owner || VideoPortQueryPerformanceCounter(owner, &frequency) < 0 ||
        frequency <= 0)
        return 0;
    return (NvU64)frequency;
}

/* XP x86 and x64 expose the standard 4 KiB system page size to kernel drivers. */
NvU64 osGetPageSize(void)
{
    return 4096ULL;
}

NvU8 osGetPageShift(void)
{
    return 12U;
}

/* XP's kernel DDK implements KeGetCurrentProcessorNumber with these KPCR
 * fields; keeping the read inline avoids adding a private ntoskrnl import. */
NvU32 osGetCurrentProcessorNumber(void)
{
    NvU32 processor = 0;
#if defined(NVX_OPENRM_OS_WIN98)
    /* The XP KPCR offsets below are not valid in a Win9x VxD. Win98's
     * VxD execution model is uniprocessor; the OpenRM TLS ISR counter and
     * per-CPU state therefore use slot zero. */
    return 0;
#elif defined(__x86_64__) || defined(_M_AMD64)
    /* Define the entire NvU32 output. A partial AX/AL write with an '=r'
     * operand lets GCC discard the initializer and return stale upper bits,
     * which RM then uses to index its per-CPU interrupt-state tables. */
    __asm__ __volatile__("movzwl %%gs:0x184, %0" : "=r"(processor));
#elif defined(__i386__) || defined(_M_IX86)
    __asm__ __volatile__("movzbl %%fs:0x51, %0" : "=r"(processor));
#endif
    return processor;
}

NvU32 osGetCpuCount(void)
{
    return KeNumberProcessors > 0 ? (NvU32)KeNumberProcessors : 1U;
}

NV_STATUS osCreateNanoTimer(OS_GPU_INFO *osGpuInfo, void *timerEvent,
                            void **timer)
{
    if (!osGpuInfo || !timer)
        return NV_ERR_INVALID_ARGUMENT;
    *timer = NULL;
    nv_create_nano_timer((nv_state_t *)osGpuInfo, timerEvent,
                         (nv_nano_timer_t **)timer);
    return *timer ? NV_OK : NV_ERR_NO_MEMORY;
}

NV_STATUS osStartNanoTimer(OS_GPU_INFO *osGpuInfo, void *timer,
                           NvU64 timeNs)
{
    if (!osGpuInfo || !timer)
        return NV_ERR_INVALID_ARGUMENT;
    nv_start_nano_timer((nv_state_t *)osGpuInfo,
                        (nv_nano_timer_t *)timer, timeNs);
    return NV_OK;
}

NV_STATUS osCancelNanoTimer(OS_GPU_INFO *osGpuInfo, void *timer)
{
    if (!osGpuInfo || !timer)
        return NV_ERR_INVALID_ARGUMENT;
    nv_cancel_nano_timer((nv_state_t *)osGpuInfo,
                         (nv_nano_timer_t *)timer);
    return NV_OK;
}

NV_STATUS osDestroyNanoTimer(OS_GPU_INFO *osGpuInfo, void *timer)
{
    if (!osGpuInfo || !timer)
        return NV_ERR_INVALID_ARGUMENT;
    nv_destroy_nano_timer((nv_state_t *)osGpuInfo,
                          (nv_nano_timer_t *)timer);
    return NV_OK;
}

/* XP may wait on kernel synchronization objects through APC_LEVEL. */
NvBool osIsRaisedIRQL(void)
{
    return VideoPortGetCurrentIrql() > 1U ? NV_TRUE : NV_FALSE;
}

/* Device ISRs run above DISPATCH_LEVEL; DPC-level work is not an ISR. */
NvBool osIsISR(void)
{
    return VideoPortGetCurrentIrql() > 2U ? NV_TRUE : NV_FALSE;
}

NvBool osDbgBreakpointEnabled(void)
{
    return KdDebuggerEnabled ? NV_TRUE : NV_FALSE;
}

void osBugCheck(NvU32 bugCode)
{
    LogStr("NVX [OPENRM-BUGCHECK]: osBugCheck code=");
    LogHex((unsigned long long)bugCode);
    LogStr(" caller=");
    LogHex((unsigned long long)(ULONG_PTR)__builtin_return_address(0));
    LogStr("\n");
    KeBugCheckEx((ULONG)bugCode, 0, 0, 0, 0);
}

void osAssertFailed(void)
{
    LogStr("NVX [OPENRM-ASSERT]: osAssertFailed caller=");
    LogHex((unsigned long long)(ULONG_PTR)__builtin_return_address(0));
    LogStr("\n");
    VideoPortDebugPrint(Error, "OpenRM assertion failed.\n");
}

/* Keep the existing BAR0 mapping for register accesses. Other OpenRM PCI
 * mappings reuse the VideoPort physical-map service with its cache flags. */
void *osMapKernelSpace(RmPhysAddr start, NvU64 size, NvU32 mode, NvU32 protect)
{
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    NVX_OPENRM_OS_SERVICES *services;
    NvU64 barStart, offset, pageAddress;
    NvU32 mapFlags, mappedBytes, pageOffset;
    PVOID mappedBase;

    if (!owner || !size || start > ~(NvU64)0 - (size - 1) ||
        protect != NV_PROTECT_READ_WRITE ||
        !nvx_rm_video_mapping_flags(mode, &mapFlags))
        return NULL;

    barStart = (NvU64)owner->PhysicalBar0.QuadPart;
    if (owner->Bar0MmioVirtual && start >= barStart) {
        offset = start - barStart;
        if (offset <= owner->Bar0Length &&
            size <= owner->Bar0Length - offset)
            return (PUCHAR)owner->Bar0MmioVirtual + (ULONG)offset;
    }

    if (!nvx_rm_map_range((NvU64)start, size, &pageAddress,
                          &mappedBytes, &pageOffset))
        return NULL;
    services = &owner->OpenRmOsServices;
    if (services->Size < sizeof(*services) ||
        services->Version != NVX_OPENRM_OS_ABI_VERSION ||
        !services->MapPhysicalMemory)
        return NULL;
    mappedBase = services->MapPhysicalMemory(
        owner, pageAddress, mappedBytes,
        VIDEO_MEMORY_SPACE_MEMORY | mapFlags);
    return mappedBase ? (PUCHAR)mappedBase + pageOffset : NULL;
}

void osUnmapKernelSpace(void *address, NvU64 size)
{
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    NVX_OPENRM_OS_SERVICES *services;
    NvUPtr virtualBase, requestedAddress;
    PVOID pageBase;
    (void)size;
    if (!owner || !address)
        return;
    virtualBase = (NvUPtr)owner->Bar0MmioVirtual;
    requestedAddress = (NvUPtr)address;
    if (owner->Bar0MmioVirtual && requestedAddress >= virtualBase &&
        requestedAddress - virtualBase < owner->Bar0Length)
        return;
    services = &owner->OpenRmOsServices;
    if (services->Size < sizeof(*services) ||
        services->Version != NVX_OPENRM_OS_ABI_VERSION ||
        !services->UnmapPhysicalMemory)
        return;
    pageBase = (PVOID)(requestedAddress & ~(NvUPtr)NVX_OPENRM_PAGE_MASK);
    (void)services->UnmapPhysicalMemory(owner, pageBase);
}

NV_STATUS osMapGPU(OBJGPU *gpu, RS_PRIV_LEVEL privilege, NvU64 offset,
                   NvU64 length, NvU32 protect, NvP64 *address, NvP64 *priv)
{
    NvU64 end;

    if (address)
        *address = NvP64_NULL;
    if (priv)
        *priv = NvP64_NULL;
    if (!gpu || !address || !length || !nvx_rm_valid_protection(protect) ||
        offset > ~(NvU64)0 - length)
        return NV_ERR_INVALID_ARGUMENT;
    end = offset + length;

    if (privilege >= RS_PRIV_LEVEL_KERNEL) {
        NvUPtr base;
        if (!gpu->deviceMappings[0].gpuNvAddr ||
            end > gpu->deviceMappings[0].gpuNvLength ||
            end - 1 > ~(NvUPtr)0 -
                (NvUPtr)gpu->deviceMappings[0].gpuNvAddr)
            return NV_ERR_INVALID_LIMIT;
        base = (NvUPtr)gpu->deviceMappings[0].gpuNvAddr;
        *address = NV_PTR_TO_NvP64((void *)(base + (NvUPtr)offset));
        return NV_OK;
    }

    {
        PVOID owner = nvx_rm_port_get_owner();
        PVOID mappedAddress;

        if (!owner || nvx_rm_extension_from_gpu(gpu) != owner ||
            length > 0xffffffffULL ||
            gpu->busInfo.gpuPhysAddr > ~(NvU64)0 - (end - 1))
            return NV_ERR_INVALID_LIMIT;
        {
            PVOID mapping = NULL;
            if (!priv)
                return NV_ERR_INVALID_ARGUMENT;
            if (end > gpu->deviceMappings[0].gpuNvLength)
                return NV_ERR_INVALID_LIMIT;
            mappedAddress = os_map_user_space(
                gpu->busInfo.gpuPhysAddr + offset, length, 0, protect,
                &mapping);
            if (!mappedAddress)
                return NV_ERR_OPERATING_SYSTEM;
            *address = NV_PTR_TO_NvP64(mappedAddress);
            *priv = NV_PTR_TO_NvP64(mapping);
            return NV_OK;
        }
        if (!mappedAddress)
            return NV_ERR_OPERATING_SYSTEM;
        *address = NV_PTR_TO_NvP64(mappedAddress);
        return NV_OK;
    }
}

void osUnmapGPU(OS_GPU_INFO *osGpuInfo, RS_PRIV_LEVEL privilege,
                NvP64 address, NvU64 length, NvP64 priv)
{
    PVOID owner = nvx_rm_port_get_owner();
    if (privilege < RS_PRIV_LEVEL_KERNEL && owner &&
        nvx_rm_extension_from_os_info(osGpuInfo) == owner &&
        address != NvP64_NULL) {
        if (priv != NvP64_NULL)
            os_unmap_user_space(NvP64_VALUE(address), length,
                                NvP64_VALUE(priv));
    }
}

void osSpinLoop(void)
{
#if defined(__i386__) || defined(__x86_64__)
    __asm__ __volatile__("pause" ::: "memory");
#else
    __asm__ __volatile__("" ::: "memory");
#endif
}

static NvU32 nvx_rm_read_pci(PNVX_DEVICE_EXTENSION adapter, NvU32 offset,
                             void *buffer, NvU32 bytes)
{
    NVX_OPENRM_OS_SERVICES *services;
    if (!adapter || !buffer || offset > 256U || bytes > 256U - offset)
        return 0;
    services = &adapter->OpenRmOsServices;
    if (services->Size < sizeof(*services) ||
        services->Version != NVX_OPENRM_OS_ABI_VERSION ||
        !services->ReadPciConfig)
        return 0;
    return services->ReadPciConfig(adapter, offset, buffer, bytes);
}

static NvU32 nvx_rm_write_pci(PNVX_DEVICE_EXTENSION adapter, NvU32 offset,
                              const void *buffer, NvU32 bytes)
{
    NVX_OPENRM_OS_SERVICES *services;
    if (!adapter || !buffer || offset > 256U || bytes > 256U - offset)
        return 0;
    services = &adapter->OpenRmOsServices;
    if (services->Size < sizeof(*services) ||
        services->Version != NVX_OPENRM_OS_ABI_VERSION ||
        !services->WritePciConfig)
        return 0;
    return services->WritePciConfig(adapter, offset, buffer, bytes);
}

/* Port of OpenRM Unix osInitMapping(): retain its PCI setup and x86 core
 * logic initialization while using the PCI and state ownership already
 * provided by the XDDM miniport. */
NV_STATUS osInitMapping(OBJGPU *gpu)
{
    PNVX_DEVICE_EXTENSION owner = nvx_rm_extension_from_gpu(gpu);
    nv_state_t *nv;
    nv_priv_t *priv;
    OBJSYS *sys;
    OBJCL *cl;
    NV_STATUS status;

    if (!owner || !gpu->pOsGpuInfo)
        return NV_ERR_INVALID_STATE;
    nv = (nv_state_t *)gpu->pOsGpuInfo;
    priv = NV_GET_NV_PRIV(nv);
    if (!priv)
        return NV_ERR_INVALID_STATE;

    /* Match OpenRM 535 osInitMapping(): disable a ROM BAR left enabled by
     * firmware and set the PCI latency timer to 248 clocks. */
    if (nvx_rm_write_pci(owner, NV_CONFIG_PCI_NV_12, &(NvU32){0},
                         sizeof(NvU32)) != sizeof(NvU32))
        return NV_ERR_OPERATING_SYSTEM;
    {
        NvU32 latency = DRF_DEF(_CONFIG, _PCI_NV_3, _LATENCY_TIMER,
                                _248_CLOCKS);
        if (nvx_rm_write_pci(owner, NV_CONFIG_PCI_NV_3, &latency,
                             sizeof(latency)) != sizeof(latency))
            return NV_ERR_OPERATING_SYSTEM;
    }

    sys = SYS_GET_INSTANCE();
    cl = sys ? SYS_GET_CL(sys) : NULL;
    if (cl) {
        status = clInit(gpu, cl);
        if (status != NV_OK)
            return status;
    }
    priv->flags |= NV_INIT_FLAG_CORE_LOGIC;
#if defined(NVCPU_X86) || defined(NVCPU_X86_64)
    {
        OBJOS *os = sys ? SYS_GET_OS(sys) : NULL;
        if (os)
            (void)os; /* 620 removed PDB_PROP_OS_PAT_UNSUPPORTED (no PAT query). */
    }
#endif
    return NV_OK;
}

void *osPciInitHandle(NvU32 domain, NvU8 bus, NvU8 slot, NvU8 function,
                      NvU16 *vendor, NvU16 *device)
{
    PNVX_DEVICE_EXTENSION adapter =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    NvU32 configId = 0;
    NvU32 encodedSlot;

    if (vendor)
        *vendor = 0xffffU;
    if (device)
        *device = 0xffffU;
    if (!adapter || domain != 0 || bus != (NvU8)adapter->PciBusNumber)
        return NULL;

    encodedSlot = adapter->PciSlot;
    if ((encodedSlot & 0x1fU) != slot ||
        ((encodedSlot >> 5) & 0x07U) != function)
        return NULL;
    if (nvx_rm_read_pci(adapter, 0, &configId, sizeof(configId)) !=
        sizeof(configId))
        return NULL;

    if (vendor)
        *vendor = (NvU16)(configId & 0xffffU);
    if (device)
        *device = (NvU16)(configId >> 16);
    return adapter;
}

NvU8 osPciReadByte(void *handle, NvU32 offset)
{
    NvU8 value = 0xffU;
    PNVX_DEVICE_EXTENSION adapter = (PNVX_DEVICE_EXTENSION)handle;
    if (!adapter || offset >= 256U ||
        nvx_rm_read_pci(adapter, offset, &value, sizeof(value)) !=
            sizeof(value))
        return 0xffU;
    return value;
}

NvU16 osPciReadWord(void *handle, NvU32 offset)
{
    NvU16 value = 0xffffU;
    PNVX_DEVICE_EXTENSION adapter = (PNVX_DEVICE_EXTENSION)handle;
    if (!adapter || offset > 254U ||
        nvx_rm_read_pci(adapter, offset, &value, sizeof(value)) !=
            sizeof(value))
        return 0xffffU;
    return value;
}

NvU32 osPciReadDword(void *handle, NvU32 offset)
{
    NvU32 value = 0xffffffffU;
    PNVX_DEVICE_EXTENSION adapter = (PNVX_DEVICE_EXTENSION)handle;
    if (!adapter || offset > 252U ||
        nvx_rm_read_pci(adapter, offset, &value, sizeof(value)) !=
            sizeof(value))
        return 0xffffffffU;
    return value;
}

void osPciWriteByte(void *handle, NvU32 offset, NvU8 value)
{
    PNVX_DEVICE_EXTENSION adapter = (PNVX_DEVICE_EXTENSION)handle;
    if (adapter && offset < 256U)
        (void)nvx_rm_write_pci(adapter, offset, &value, sizeof(value));
}

void osPciWriteWord(void *handle, NvU32 offset, NvU16 value)
{
    PNVX_DEVICE_EXTENSION adapter = (PNVX_DEVICE_EXTENSION)handle;
    if (adapter && offset <= 254U)
        (void)nvx_rm_write_pci(adapter, offset, &value, sizeof(value));
}

void osPciWriteDword(void *handle, NvU32 offset, NvU32 value)
{
    PNVX_DEVICE_EXTENSION adapter = (PNVX_DEVICE_EXTENSION)handle;
    if (adapter && offset <= 252U)
        (void)nvx_rm_write_pci(adapter, offset, &value, sizeof(value));
}

/* Linux-facing PCI calls share the exact VideoPort transactions used above. */
void *NV_API_CALL os_pci_init_handle(NvU32 domain, NvU8 bus, NvU8 slot,
                                     NvU8 function, NvU16 *vendor, NvU16 *device)
{
    return osPciInitHandle(domain, bus, slot, function, vendor, device);
}


NV_STATUS osAllocPagesInternal(MEMORY_DESCRIPTOR *memDesc)
{
    PVOID owner = nvx_rm_port_get_owner();
    NVX_RM_PAGE_BACKING *backing;
    RmPhysAddr *pteArray;
    ULONG_PTR *pfns;
    NvU64 bytes64, maxAddress;
    NvU32 i;
    ULONG wdmCacheType;
    NvBool contiguous;
    NvBool largeGspImage;
    NvBool contiguousFallback = NV_FALSE;
    NvBool reservedImageBacking = NV_FALSE;
    NvBool uncachedBacking = NV_FALSE;

    /* OpenRM 620 no longer fills PageCount before osAllocPages (the Linux
     * allocator derives the count from the aligned Size); do the same. */
    if (memDesc && memDesc->PageCount == 0 && memDesc->Size != 0) {
        NvU64 rmPages = (memDesc->Size + (NVX_RM_PAGE_SIZE - 1ULL)) /
                        NVX_RM_PAGE_SIZE;
        if (rmPages <= 0xffffffffULL / NVX_RM_PAGE_SIZE)
            memDesc->PageCount = rmPages;
    }

#if defined(NVX_SYSMEM_ALWAYS_COHERENT)
    /* Reapply the override for descriptors that became sysmem after create. */
    if (memDesc)
        memdescSetCpuCacheAttrib(memDesc, memdescGetCpuCacheAttrib(memDesc));
#endif

    if (!memDesc || !owner || memDesc->PageCount == 0 ||
        memDesc->PageCount > 0xffffffffULL / NVX_RM_PAGE_SIZE ||
        memDesc->Alignment > NVX_RM_PAGE_SIZE ||
        memdescGetAddressSpace(memDesc) != ADDR_SYSMEM ||
        memdescGetFlag(memDesc, MEMDESC_FLAGS_GUEST_ALLOCATED) ||
        !nvx_rm_cache_type(memdescGetCpuCacheAttrib(memDesc),
                           &wdmCacheType)) {
        LogStr("NVX [OPENRM-DMA]: osAllocPagesInternal NOT_SUPPORTED owner=");
        LogHex((NvU32)(ULONG_PTR)owner);
        LogStr(" pages=");
        LogHex((NvU32)(memDesc ? memDesc->PageCount : 0));
        LogStr(" align=");
        LogHex((NvU32)(memDesc ? memDesc->Alignment : 0));
        LogStr(" as=");
        LogHex(memDesc ? (NvU32)memdescGetAddressSpace(memDesc) : 0);
        LogStr(" guest=");
        LogHex(memDesc ? (NvU32)memdescGetFlag(memDesc, MEMDESC_FLAGS_GUEST_ALLOCATED) : 0);
        LogStr(" cache=");
        LogHex(memDesc ? (NvU32)memdescGetCpuCacheAttrib(memDesc) : 0);
        LogStr("\n");
        return NV_ERR_NOT_SUPPORTED;
    }
    if (!memDesc->pGpu || nvx_rm_extension_from_gpu(memDesc->pGpu) != owner)
        return NV_ERR_INVALID_STATE;

    bytes64 = memDesc->PageCount * NVX_RM_PAGE_SIZE;
    contiguous = memdescGetContiguity(memDesc, AT_CPU);
    largeGspImage =
        memdescGetFlag(memDesc, MEMDESC_FLAGS_KERNEL_MODE) &&
        memDesc->PageCount >= NVX_RM_LARGE_GSP_IMAGE_MIN_PAGES;
    if (memdescGetFlag(memDesc, MEMDESC_FLAGS_ALLOC_32BIT_ADDRESSABLE)) {
        maxAddress = 0xffffffffULL;
    } else {
        NvU32 addressBits =
            ((PNVX_DEVICE_EXTENSION)owner)->OpenRmDmaAddressBits;
        if (addressBits == 0)
            addressBits = 32;
        maxAddress = addressBits >= 63 ? 0x7fffffffffffffffULL :
                     ((1ULL << addressBits) - 1ULL);
    }
    memdescSetMemData(memDesc, NULL, NULL);

    backing = (NVX_RM_PAGE_BACKING *)VideoPortAllocatePool(
        owner, VpNonPagedPool, sizeof(*backing), 0x47504d52UL);
    if (!backing)
        return NV_ERR_NO_MEMORY;
    VideoPortZeroMemory(backing, sizeof(*backing));

    /* OpenRM clears ALLOC_IN_UNPROTECTED_MEMORY before calling the OS page
     * allocator on ordinary systems. Identify the large kernel GSP firmware
     * image by its size, alongside contiguous allocations and the RPC list,
     * and give those DMA-visible buffers adapter-generated addresses. */
    if (contiguous ||
        memdescGetFlag(memDesc,
                       MEMDESC_FLAGS_ALLOC_IN_UNPROTECTED_MEMORY) ||
        (memdescGetFlag(memDesc, MEMDESC_FLAGS_KERNEL_MODE) &&
         (memDesc->PageCount == 0x81ULL || largeGspImage))) {
        PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)owner;
        NvBool dmaBacking = NV_FALSE;
        if (largeGspImage && dev->OpenRmGspImageReserveMdl &&
            bytes64 <= dev->OpenRmGspImageReserveBytes) {
            backing->Mdl = dev->OpenRmGspImageReserveMdl;
            backing->ContiguousVirtual =
                dev->OpenRmGspImageReserveVirtual;
            backing->DmaLogicalAddress =
                dev->OpenRmGspImageReserveDmaAddress;
            pfns = (ULONG_PTR *)dev->OpenRmGspImageReservePfns;
            backing->DmaCommonBuffer =
                dev->OpenRmGspImageReserveDmaCommon;
            backing->BackingBytes = dev->OpenRmGspImageReserveBytes;
            contiguousFallback = !backing->DmaCommonBuffer;
            reservedImageBacking = NV_TRUE;
            dev->OpenRmGspImageReserveMdl = NULL;
            dev->OpenRmGspImageReserveVirtual = NULL;
            dev->OpenRmGspImageReservePfns = NULL;
            dev->OpenRmGspImageReserveBytes = 0;
            dev->OpenRmGspImageReserveDmaAddress = 0;
            dev->OpenRmGspImageReserveDmaCommon = NV_FALSE;
        } else {
#if !defined(NVX_OPENRM_HOSTED) && !NVX_SCATTER_FALLBACK
            /* x86/x64 HALs ignore CacheEnabled=FALSE and return write-back
             * common buffers, but RM has the GPU access uncached and
             * write-combined sysmem without snooping. The CPU then reads its
             * own stale lines on platforms that honor no-snoop. Allocate the
             * requested cache type, as Linux does. These HALs do not
             * translate bus addresses, so the PFN is the DMA address. */
            if (wdmCacheType != NVX_WDM_CACHE_CACHED && !largeGspImage &&
                NvxMdlAllocateRmBacking((ULONG)bytes64, maxAddress, NV_TRUE,
                                        wdmCacheType, &backing->Mdl,
                                        &backing->ContiguousVirtual,
                                        (void **)&pfns)) {
                VideoPortZeroMemory(backing->ContiguousVirtual,
                                    (ULONG)bytes64);
                backing->BackingBytes = (NvU32)bytes64;
                contiguousFallback = NV_TRUE;
                uncachedBacking = NV_TRUE;
            } else
#endif
            dmaBacking = dev->DmaAdapter &&
                NvxMdlAllocateRmDmaBacking(owner, dev->DmaAdapter,
                    (ULONG)bytes64, wdmCacheType, &backing->Mdl,
                    &backing->ContiguousVirtual,
                    &backing->DmaLogicalAddress, (void **)&pfns);
        }
        if (reservedImageBacking || uncachedBacking) {
            /* The early reservation is already owned by this descriptor. */
        } else if (dmaBacking) {
            backing->DmaCommonBuffer = NV_TRUE;
            backing->BackingBytes = (NvU32)bytes64;
        } else if (largeGspImage) {
            /* XP's VideoPort DMA adapter can reject a firmware image-sized
             * common buffer. The GSP loader consumes this image as one
             * physical range, so try the XP contiguous allocator below the
             * adapter's 32-bit DMA limit. */
            NvU64 fallbackMaxAddress = maxAddress < 0xffffffffULL ?
                                       maxAddress : 0xffffffffULL;
            if (NvxMdlAllocateRmBacking((ULONG)bytes64, fallbackMaxAddress,
                                        NV_TRUE, wdmCacheType, &backing->Mdl,
                                        &backing->ContiguousVirtual,
                                        (void **)&pfns)) {
                contiguousFallback = NV_TRUE;
                backing->BackingBytes = (NvU32)bytes64;
                LogStr("NVX [OPENRM-DMA]: GSP image common buffer unavailable; using contiguous 32-bit backing bytes=");
                LogHex(bytes64);
                LogStr(" firstPA=");
                LogHex(((NvU64)pfns[0]) << NVX_RM_PAGE_SHIFT);
                LogStr("\n");
            } else if (!contiguous &&
                       NvxMdlAllocateRmBacking((ULONG)bytes64, maxAddress,
                                               NV_FALSE, wdmCacheType,
                                               &backing->Mdl,
                                               &backing->ContiguousVirtual,
                                               (void **)&pfns)) {
                /* Small guests (NT 4.0) have no physical run this long. The
                 * descriptor does not ask for contiguity: GSP walks the image
                 * through radix3, as on Linux. */
                backing->BackingBytes = (NvU32)bytes64;
                LogStr("NVX [OPENRM-DMA]: GSP image using scattered backing bytes=");
                LogHex(bytes64);
                LogStr("\n");
            } else {
                LogStr("NVX [OPENRM-DMA]: GSP image common buffer and contiguous fallback failed bytes=");
                LogHex(bytes64);
                LogStr("\n");
                VideoPortFreePool(owner, backing);
                return NV_ERR_NO_MEMORY;
            }
        } else if (NVX_SCATTER_FALLBACK && !contiguous &&
                   NvxMdlAllocateRmBacking((ULONG)bytes64, maxAddress,
                                           NV_FALSE, wdmCacheType,
                                           &backing->Mdl,
                                           &backing->ContiguousVirtual,
                                           (void **)&pfns)) {
            /* The request does not need physical contiguity (the GPU maps it
             * through its own page tables). The contiguous common buffer is
             * only a preference: on a fragmented pool (Win9x, small guests)
             * it fails for multi-MB buffers, which made every NVK sysmem BO
             * and the zero-copy present staging buffer fail. Scatter it. */
            backing->BackingBytes = (NvU32)bytes64;
        } else {
            LogStr("NVX [OPENRM-DMA]: page allocation failed bytes="); LogHex(bytes64);
            LogStr(" contiguous="); LogHex(contiguous); LogStr(" scatter="); LogHex(NVX_SCATTER_FALLBACK);
            LogStr("\n");
            VideoPortFreePool(owner, backing);
            return NV_ERR_NO_MEMORY;
        }
    } else if (!NvxMdlAllocateRmBacking((ULONG)bytes64, maxAddress,
                                        contiguous, wdmCacheType,
                                        &backing->Mdl,
                                        &backing->ContiguousVirtual,
                                        (void **)&pfns)) {
        LogStr("NVX [OPENRM-DMA]: MDL page allocation failed bytes="); LogHex(bytes64);
        LogStr(" contiguous="); LogHex(contiguous);
        LogStr(" maxAddress="); LogHex(maxAddress);
        LogStr("\n");
        VideoPortFreePool(owner, backing);
        return NV_ERR_NO_MEMORY;
    } else {
        backing->BackingBytes = (NvU32)bytes64;
    }

    if (backing->DmaCommonBuffer &&
        (backing->DmaLogicalAddress > maxAddress ||
         bytes64 - 1ULL > maxAddress - backing->DmaLogicalAddress)) {
        NvxMdlFreeRmDmaBacking(owner,
            ((PNVX_DEVICE_EXTENSION)owner)->DmaAdapter, backing->Mdl,
            backing->ContiguousVirtual, backing->BackingBytes,
            backing->DmaLogicalAddress, wdmCacheType);
        VideoPortFreePool(owner, backing);
        return NV_ERR_INVALID_LIMIT;
    }

    /* Common buffers are write-back whatever was asked for. Describe them as
     * cached so RM has the GPU snoop them instead of reading/writing behind
     * the CPU cache. */
    if (backing->DmaCommonBuffer && wdmCacheType != NVX_WDM_CACHE_CACHED) {
        static NvU32 logged;
        memdescSetCpuCacheAttrib(memDesc, NV_MEMORY_CACHED);
        wdmCacheType = NVX_WDM_CACHE_CACHED;
        if (logged < 16U) {
            ++logged;
            LogStr("NVX [OPENRM-DMA]: no uncached memory; using cached+snooped bytes=");
            LogHex(bytes64);
            LogStr("\n");
        }
    }

    backing->Owner = owner;
    backing->Bytes = bytes64;
    backing->PageCount = (NvU32)memDesc->PageCount;
    backing->CacheAttrib = memdescGetCpuCacheAttrib(memDesc);
    backing->WdmCacheType = backing->DmaCommonBuffer &&
                            wdmCacheType == NVX_WDM_CACHE_WRITECOMBINED ?
                            NVX_WDM_CACHE_NONCACHED : wdmCacheType;
    backing->Contiguous = contiguous || contiguousFallback;
    backing->Magic = NVX_RM_PAGE_BACKING_MAGIC;

    pteArray = memdescGetPteArray(memDesc, AT_CPU);
    if (!pteArray) {
        if (backing->DmaCommonBuffer)
            NvxMdlFreeRmDmaBacking(backing->Owner,
                ((PNVX_DEVICE_EXTENSION)backing->Owner)->DmaAdapter,
                backing->Mdl, backing->ContiguousVirtual,
                backing->BackingBytes, backing->DmaLogicalAddress,
                backing->WdmCacheType);
        else
            NvxMdlFreeRmBacking(backing->Mdl, backing->ContiguousVirtual,
                                backing->BackingBytes, backing->Contiguous,
                                backing->WdmCacheType);
        backing->Magic = 0;
        VideoPortFreePool(owner, backing);
        return NV_ERR_INVALID_STATE;
    }
    if (contiguous) {
        pteArray[0] = backing->DmaCommonBuffer ?
            backing->DmaLogicalAddress :
            (((NvU64)pfns[0]) << NVX_RM_PAGE_SHIFT);
    } else if (backing->DmaCommonBuffer) {
        for (i = 0; i < backing->PageCount; ++i)
            pteArray[i] = backing->DmaLogicalAddress +
                          ((NvU64)i << NVX_RM_PAGE_SHIFT);
    } else if (contiguousFallback) {
        for (i = 0; i < backing->PageCount; ++i)
            pteArray[i] = ((NvU64)pfns[i]) << NVX_RM_PAGE_SHIFT;
    } else {
        for (i = 0; i < backing->PageCount; ++i)
            pteArray[i] = ((NvU64)pfns[i]) << NVX_RM_PAGE_SHIFT;
    }
    /* Keep the display channel's actual DMA page and CPU cache contract
     * visible in runtime logs. The one-page NISO EVO objects are too small
     * for the normal large-allocation diagnostic above, but include the
     * pushbuffer and completion notifier whose addresses NVKMS programs into
     * C67D methods. */
    if (memdescGetFlag(memDesc, MEMDESC_FLAGS_MEMORY_TYPE_DISPLAY_NISO)) {
        LogStr("NVX [OPENRM-NISO]: allocated bytes=");
        LogHex(bytes64);
        LogStr(" pages=");LogHex(backing->PageCount);
        LogStr(" cpuCache=");LogHex(backing->CacheAttrib);
        LogStr(" wdmCache=");LogHex(backing->WdmCacheType);
        LogStr(" contiguous=");LogHex(backing->Contiguous);
        LogStr(" commonBuffer=");LogHex(backing->DmaCommonBuffer);
        LogStr(" firstDMA=");LogHex(pteArray[0]);
        LogStr(" lastDMA=");LogHex(pteArray[backing->PageCount - 1U]);
        LogStr("\n");
    }
    if (NVX_TRACE_ALLOCATIONS && (memdescGetFlag(memDesc,
                       MEMDESC_FLAGS_ALLOC_IN_UNPROTECTED_MEMORY) ||
        memDesc->PageCount > 100U)) {
        NvU32 last = backing->PageCount - 1U;
        LogStr("NVX [OPENRM-DMA]: unprotected allocation bytes=");
        LogHex(bytes64);
        LogStr(" pages=");
        LogHex(backing->PageCount);
        LogStr(" cacheAttrib=");
        LogHex(backing->CacheAttrib);
        LogStr(" wdmCache=");
        LogHex(backing->WdmCacheType);
        LogStr(" contiguous=");
        LogHex(contiguous);
        LogStr(" adapterBacked=");
        LogHex(backing->DmaCommonBuffer);
        LogStr(" firstPA=");
        LogHex(pteArray[0]);
        LogStr(" secondPA=");
        LogHex(backing->PageCount > 1U ? pteArray[1] : pteArray[0]);
        LogStr(" lastPA=");
        LogHex(pteArray[last]);
        LogStr("\n");
    }
    memdescSetMemData(memDesc, backing, NULL);
    return NV_OK;
}

void osFreePagesInternal(MEMORY_DESCRIPTOR *memDesc)
{
    NVX_RM_PAGE_BACKING *backing = nvx_rm_page_backing(memDesc);
    if (!backing)
        return;
    memdescSetMemData(memDesc, NULL, NULL);
    if (backing->DmaCommonBuffer)
        NvxMdlFreeRmDmaBacking(backing->Owner,
            ((PNVX_DEVICE_EXTENSION)backing->Owner)->DmaAdapter,
            backing->Mdl, backing->ContiguousVirtual,
            backing->BackingBytes, backing->DmaLogicalAddress,
            backing->WdmCacheType);
    else
        NvxMdlFreeRmBacking(backing->Mdl, backing->ContiguousVirtual,
                            backing->BackingBytes, backing->Contiguous,
                            backing->WdmCacheType);
    backing->Magic = 0;
    VideoPortFreePool(backing->Owner, backing);
}

NV_STATUS osGetNumMemoryPages(MEMORY_DESCRIPTOR *memDesc, NvU32 *numPages)
{
    NVX_RM_PAGE_BACKING *backing = nvx_rm_page_backing(memDesc);
    if (!backing || !numPages)
        return NV_ERR_INVALID_STATE;
    *numPages = backing->PageCount;
    return NV_OK;
}

NV_STATUS osGetMemoryPages(MEMORY_DESCRIPTOR *memDesc, void *pages,
                           NvU32 *numPages)
{
    NVX_RM_PAGE_BACKING *backing = nvx_rm_page_backing(memDesc);
    RmPhysAddr *pteArray;
    NvU32 count, i;
    if (!backing || !numPages || (!pages && *numPages))
        return NV_ERR_INVALID_ARGUMENT;
    count = *numPages < backing->PageCount ? *numPages : backing->PageCount;
    pteArray = memdescGetPteArray(memDesc, AT_CPU);
    if (!pteArray)
        return NV_ERR_INVALID_STATE;
    for (i = 0; i < count; ++i)
        ((RmPhysAddr *)pages)[i] = pteArray[backing->Contiguous ? 0 : i] +
                                  (backing->Contiguous ?
                                   ((NvU64)i << NVX_RM_PAGE_SHIFT) : 0);
    *numPages = count;
    return NV_OK;
}

/* A miniport IOCTL can be executing in a user RM client's process while it
 * calls Nv04MapMemoryKernel on that client's system-memory object. RM then
 * classifies the OS mapping as user-space from the client privilege, even
 * though the driver itself needs a mapping it can read from any process
 * (channel fences, present sampling). Scope this exception to the synchronous
 * miniport call; ordinary user mappings still use the per-process mapper.
 * The priv token is the sentinel for a borrowed mapping, or the alias address
 * with bit 0 set when unmap has to release it. */
#define NVX_OPENRM_KERNEL_MAP_PRIV_SENTINEL ((NvP64)0x4b4d584eUL)
static volatile LONG g_nvx_openrm_kernel_map_override_state;
static volatile ULONG g_nvx_openrm_kernel_map_override_pid;
static volatile NvU64 g_nvx_openrm_kernel_map_override_length;

BOOLEAN NvxOpenRmBeginKernelMapOverride(ULONG64 length)
{
    ULONG pid = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
    if (!pid || !length ||
        !__sync_bool_compare_and_swap(
            &g_nvx_openrm_kernel_map_override_state, 0, -1))
        return FALSE;
    g_nvx_openrm_kernel_map_override_pid = pid;
    g_nvx_openrm_kernel_map_override_length = length;
    __sync_synchronize();
    __sync_lock_test_and_set(&g_nvx_openrm_kernel_map_override_state, 1);
    return TRUE;
}

VOID NvxOpenRmEndKernelMapOverride(VOID)
{
    ULONG pid = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
    if (g_nvx_openrm_kernel_map_override_state == 1 &&
        g_nvx_openrm_kernel_map_override_pid == pid) {
        __sync_lock_test_and_set(&g_nvx_openrm_kernel_map_override_state, 0);
        g_nvx_openrm_kernel_map_override_pid = 0;
        g_nvx_openrm_kernel_map_override_length = 0;
    }
}

static NvBool nvx_openrm_kernel_map_override_matches(
    const NVX_RM_PAGE_BACKING *backing, NvU64 offset, NvU64 length)
{
    ULONG pid = (ULONG)(ULONG_PTR)PsGetCurrentProcessId();
    __sync_synchronize();
    return backing && g_nvx_openrm_kernel_map_override_state == 1 &&
        pid && pid == g_nvx_openrm_kernel_map_override_pid &&
        length == g_nvx_openrm_kernel_map_override_length &&
        offset <= backing->Bytes && length <= backing->Bytes - offset;
}

NV_STATUS osMapSystemMemory(MEMORY_DESCRIPTOR *memDesc, NvU64 offset,
                            NvU64 length, NvBool kernel, NvU32 protect,
                            NvP64 *address, NvP64 *priv)
{
    static volatile LONG mapTraceCount;
    NVX_RM_PAGE_BACKING *backing = nvx_rm_page_backing(memDesc);
    PVOID mapped;
    /* OpenRM 620 maps kernel views through memdescCreateSubMem() descriptors
     * (virtmemMapDma kernel mapping). Only the root descriptor carries the
     * OS page backing; resolve it and rebase the offset. */
    if (!backing && memDesc) {
        NvU64 rootOffset = 0;
        MEMORY_DESCRIPTOR *root = memdescGetRootMemDesc(memDesc, &rootOffset);
        if (root && root != memDesc) {
            backing = nvx_rm_page_backing(root);
            if (backing)
                offset += rootOffset;
        }
    }
    if (address)
        *address = NvP64_NULL;
    if (priv)
        *priv = NvP64_NULL;
    if (__sync_fetch_and_add(&mapTraceCount, 1) < 32) {
        LogStr("NVX [OPENRM-MAP-SYS]: request desc=");LogHex((ULONG64)(ULONG_PTR)memDesc);
        LogStr(" backing=");LogHex((ULONG64)(ULONG_PTR)backing);
        LogStr(" offset=");LogHex(offset);LogStr(" length=");LogHex(length);
        LogStr(" kernel=");LogHex(kernel);LogStr(" protect=");LogHex(protect);
        if (backing) {
            LogStr(" bytes=");LogHex(backing->Bytes);
            LogStr(" mdl=");LogHex((ULONG64)(ULONG_PTR)backing->Mdl);
            LogStr(" cpuVa=");LogHex((ULONG64)(ULONG_PTR)backing->ContiguousVirtual);
            LogStr(" contiguous=");LogHex(backing->Contiguous);
            LogStr(" common=");LogHex(backing->DmaCommonBuffer);
        }
        LogStr("\n");
    }
    if (!backing || !address || !priv || !length ||
        (protect & ~NV_PROTECT_READ_WRITE) ||
        !(protect & NV_PROTECT_READ_WRITE) ||
        offset > backing->Bytes || length > backing->Bytes - offset)
        return NV_ERR_INVALID_ARGUMENT;

    /* VideoPort common buffers already have a stable kernel mapping, even
     * when the RM descriptor requested non-contiguous pages. Reuse that
     * mapping instead of creating a second MDL alias for the same DMA pages. */
    if (kernel && (backing->Contiguous || backing->DmaCommonBuffer)) {
        *address = NV_PTR_TO_NvP64((PUCHAR)backing->ContiguousVirtual +
                                   (SIZE_T)offset);
        if (memdescGetFlag(memDesc,
                           MEMDESC_FLAGS_MEMORY_TYPE_DISPLAY_NISO)) {
            LogStr("NVX [OPENRM-NISO]: kernel alias existing cpuVA=");
            LogHex((NvU64)(NvUPtr)NvP64_VALUE(*address));
            LogStr(" offset=");LogHex(offset);LogStr("\n");
        }
        return NV_OK;
    }
    if (!kernel && nvx_openrm_kernel_map_override_matches(backing,
                                                          offset, length)) {
        if (backing->Contiguous || backing->DmaCommonBuffer) {
            *address = NV_PTR_TO_NvP64((PUCHAR)backing->ContiguousVirtual +
                                       (SIZE_T)offset);
            *priv = NVX_OPENRM_KERNEL_MAP_PRIV_SENTINEL;
            return NV_OK;
        }
        mapped = NvxMdlMapRmBacking(backing->Mdl, 0, backing->WdmCacheType);
        if (!mapped) {
            LogStr("NVX [OPENRM-MAP-SYS]: scoped kernel alias unavailable\n");
            return NV_ERR_NO_MEMORY;
        }
        *address = NV_PTR_TO_NvP64((PUCHAR)mapped + (SIZE_T)offset);
        *priv = NV_PTR_TO_NvP64((ULONG_PTR)mapped | 1U);
        return NV_OK;
    }
    if (!kernel) {
        NVX_RM_USER_MDL_MAP *record;
        PVOID process = IoGetCurrentProcess();
        if (!process)
            return NV_ERR_INVALID_STATE;
        record = (NVX_RM_USER_MDL_MAP *)VideoPortAllocatePool(
            backing->Owner, VpNonPagedPool, sizeof(*record),
            NVX_RM_USER_MDL_MAP_MAGIC);
        if (!record) {
            LogStr("NVX [OPENRM-MAP-SYS]: user map record alloc failed owner=");
            LogHex((ULONG64)(ULONG_PTR)backing->Owner);LogStr("\n");
            return NV_ERR_NO_MEMORY;
        }
        VideoPortZeroMemory(record, sizeof(*record));
        mapped = NvxMdlMapRmBacking(backing->Mdl, 1,
                                    backing->WdmCacheType);
        if (!mapped) {
            LogStr("NVX [OPENRM-MAP-SYS]: user MDL map failed mdl=");
            LogHex((ULONG64)(ULONG_PTR)backing->Mdl);LogStr(" bytes=");
            LogHex(backing->Bytes);LogStr("\n");
            VideoPortFreePool(backing->Owner, record);
            return NV_ERR_NO_MEMORY;
        }
        record->Owner = backing->Owner;
        record->Process = process;
        record->Base = mapped;
        record->Mdl = backing->Mdl;
        record->Contiguous = backing->Contiguous;
        record->Magic = NVX_RM_USER_MDL_MAP_MAGIC;
        (void)ObfReferenceObject(process);
        *address = NV_PTR_TO_NvP64((PUCHAR)mapped + (SIZE_T)offset);
        *priv = NV_PTR_TO_NvP64(record);
        return NV_OK;
    }
    mapped = NvxMdlMapRmBacking(backing->Mdl, 0,
                                backing->WdmCacheType);
    if (!mapped) {
        LogStr("NVX [OPENRM-MAP-SYS]: kernel backing map failed\n");
        return NV_ERR_NO_MEMORY;
    }
    if (mapTraceCount <= 32) {
        LogStr("NVX [OPENRM-MAP-SYS]: mapped kernel VA=");
        LogHex((ULONG64)(ULONG_PTR)mapped);LogStr("\n");
    }
    *address = NV_PTR_TO_NvP64((PUCHAR)mapped + (SIZE_T)offset);
    *priv = NV_PTR_TO_NvP64(mapped);
    if (memdescGetFlag(memDesc,
                       MEMDESC_FLAGS_MEMORY_TYPE_DISPLAY_NISO)) {
        LogStr("NVX [OPENRM-NISO]: kernel alias mapped cpuVA=");
        LogHex((NvU64)(NvUPtr)NvP64_VALUE(*address));
        LogStr(" base=");LogHex((NvU64)(NvUPtr)mapped);
        LogStr(" offset=");LogHex(offset);
        LogStr(" cache=");LogHex(backing->WdmCacheType);
        LogStr("\n");
    }
    return NV_OK;
}

void osUnmapSystemMemory(MEMORY_DESCRIPTOR *memDesc, NvBool kernel,
                        NvP64 address, NvP64 priv)
{
    NVX_RM_PAGE_BACKING *backing = nvx_rm_page_backing(memDesc);
    PVOID mapped = NvP64_VALUE(priv);
    (void)address;
    if (!kernel && priv == NVX_OPENRM_KERNEL_MAP_PRIV_SENTINEL)
        return;
    if (!kernel && ((ULONG_PTR)mapped & 1U)) {
        if (!backing && memDesc) {
            NvU64 rootOffset = 0;
            MEMORY_DESCRIPTOR *root =
                memdescGetRootMemDesc(memDesc, &rootOffset);
            if (root && root != memDesc)
                backing = nvx_rm_page_backing(root);
        }
        if (backing)
            NvxMdlUnmapRmBacking(backing->Mdl,
                                 (PVOID)((ULONG_PTR)mapped & ~(ULONG_PTR)1U),
                                 0, backing->Contiguous);
        return;
    }
    if (backing && mapped && kernel) {
        NvxMdlUnmapRmBacking(backing->Mdl, mapped, 0,
                             backing->Contiguous);
    } else if (mapped) {
        NVX_RM_USER_MDL_MAP *record = (NVX_RM_USER_MDL_MAP *)mapped;
        if (record->Magic == NVX_RM_USER_MDL_MAP_MAGIC && record->Owner &&
            record->Process && record->Base && record->Mdl) {
            UCHAR apcState[128] __attribute__((aligned(8)));
            NvBool attached = IoGetCurrentProcess() != record->Process;
            NvBool exited = attached &&
                            nvx_openrm_process_exited(record->Process);
            if (attached && !exited)
                KeStackAttachProcess(record->Process, apcState);
            if (!exited)
                NvxMdlUnmapRmBacking(record->Mdl, record->Base, 1,
                                     record->Contiguous);
            if (attached && !exited)
                KeUnstackDetachProcess(apcState);
            record->Magic = 0;
            (void)ObfDereferenceObject(record->Process);
            VideoPortFreePool(record->Owner, record);
        }
    }
}

NV_STATUS osDmaMapPages(OS_GPU_INFO *osGpuInfo,
                       MEMORY_DESCRIPTOR *memDesc)
{
    NVX_RM_PAGE_BACKING *backing = nvx_rm_page_backing(memDesc);
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    RmPhysAddr *pteArray;
    NvU64 lastAddress;
    NvU32 i, count, addressBits;

    if (!backing || !owner ||
        nvx_rm_extension_from_os_info(osGpuInfo) != owner)
        return NV_ERR_INVALID_STATE;
    if (backing->DmaMapped)
        return NV_OK;
    pteArray = memdescGetPteArray(memDesc, AT_CPU);
    if (!pteArray)
        return NV_ERR_INVALID_STATE;

    addressBits = owner->OpenRmDmaAddressBits;
    if (addressBits == 0)
        addressBits = 32;
    if (addressBits > 63)
        addressBits = 63;
    lastAddress = addressBits == 63 ? 0x7fffffffffffffffULL :
                  ((1ULL << addressBits) - 1ULL);
    /* Every common-buffer allocation is physically contiguous and already
     * has an adapter-translated DMA address, regardless of the descriptor's
     * original contiguity request. */
    count = (backing->Contiguous || backing->DmaCommonBuffer) ?
            1U : backing->PageCount;
    for (i = 0; i < count; ++i) {
        NvU64 address = pteArray[i];
        NvBool contiguousDma = backing->Contiguous || backing->DmaCommonBuffer;
        NvU64 bytes = contiguousDma ? backing->Bytes :
                      NVX_RM_PAGE_SIZE;
        if ((address & (NVX_RM_PAGE_SIZE - 1U)) ||
            address > lastAddress || bytes - 1ULL > lastAddress - address)
            return NV_ERR_INVALID_LIMIT;
    }

    /* Common-buffer allocations already carry adapter-translated device
       addresses in the PTE array. WC backing still uses the PFN-only path,
       which relies on the same identity-DMA platform contract as NVC0. */
    backing->DmaMapped = NV_TRUE;
    return NV_OK;
}

NV_STATUS osDmaUnmapPages(OS_GPU_INFO *osGpuInfo,
                          MEMORY_DESCRIPTOR *memDesc)
{
    NVX_RM_PAGE_BACKING *backing = nvx_rm_page_backing(memDesc);
    if (!backing || !nvx_rm_extension_from_os_info(osGpuInfo))
        return NV_ERR_INVALID_STATE;
    backing->DmaMapped = NV_FALSE;
    return NV_OK;
}

void osDmaSetAddressSize(OS_GPU_INFO *osGpuInfo, NvU32 bits)
{
    PNVX_DEVICE_EXTENSION owner =
        (PNVX_DEVICE_EXTENSION)nvx_rm_port_get_owner();
    if (!owner || nvx_rm_extension_from_os_info(osGpuInfo) != owner)
        return;
    if (bits < 32)
        bits = 32;
    if (bits > 63)
        bits = 63;
    owner->OpenRmDmaAddressBits = bits;
}

/* Upstream Unix os.c has internal callers that would otherwise enter its
 * Linux page and DMA backends. Route those calls back to the same XP adapters
 * used by OpenRM's public OS hooks. */
NV_STATUS NV_API_CALL nvx_xp_os_get_num_memory_pages(
    MEMORY_DESCRIPTOR *memDesc, NvU32 *numPages)
{ return osGetNumMemoryPages(memDesc, numPages); }

NV_STATUS NV_API_CALL nvx_xp_os_get_memory_pages(
    MEMORY_DESCRIPTOR *memDesc, void *pages, NvU32 *numPages)
{ return osGetMemoryPages(memDesc, pages, numPages); }

NV_STATUS NV_API_CALL nvx_xp_os_map_system_memory(
    MEMORY_DESCRIPTOR *memDesc, NvU64 offset, NvU64 length, NvBool kernel,
    NvU32 protect, NvP64 *address, NvP64 *priv)
{ return osMapSystemMemory(memDesc, offset, length, kernel, protect, address, priv); }

void NV_API_CALL nvx_xp_os_unmap_system_memory(
    MEMORY_DESCRIPTOR *memDesc, NvBool kernel,
    NvP64 address, NvP64 priv)
{ osUnmapSystemMemory(memDesc, kernel, address, priv); }

NV_STATUS NV_API_CALL nvx_xp_os_dma_map_pages(
    OS_GPU_INFO *osGpuInfo, MEMORY_DESCRIPTOR *memDesc)
{ return osDmaMapPages(osGpuInfo, memDesc); }

NV_STATUS NV_API_CALL nvx_xp_os_dma_unmap_pages(
    OS_GPU_INFO *osGpuInfo, MEMORY_DESCRIPTOR *memDesc)
{ return osDmaUnmapPages(osGpuInfo, memDesc); }

void NV_API_CALL nvx_xp_os_dma_set_address_size(
    OS_GPU_INFO *osGpuInfo, NvU32 bits)
{ osDmaSetAddressSize(osGpuInfo, bits); }

NV_STATUS NV_API_CALL nvx_xp_os_alloc_pages_internal(
    MEMORY_DESCRIPTOR *memDesc)
{ return osAllocPagesInternal(memDesc); }

void NV_API_CALL nvx_xp_os_free_pages_internal(MEMORY_DESCRIPTOR *memDesc)
{ osFreePagesInternal(memDesc); }

/* The working XP GART path uses identity PCI bus addresses. These callbacks
 * tell upstream osinit.c to use that same domain and allocation width. */
NvBool NV_API_CALL nv_requires_dma_remap(nv_state_t *nv)
{
    (void)nv;
    return NV_FALSE;
}

NvU64 NV_API_CALL nv_get_dma_start_address(nv_state_t *nv)
{
    (void)nv;
    return 0;
}

void NV_API_CALL nv_set_dma_address_size(nv_state_t *nv, NvU32 bits)
{
    osDmaSetAddressSize((OS_GPU_INFO *)nv, bits);
}


typedef struct _NVX_REGISTRY_READ {
    NvU8 *Buffer;
    NvU32 Capacity;
    NvU32 Length;
    NvBool String;
} NVX_REGISTRY_READ;

static NvBool nvx_registry_name_to_wide(const char *name, WCHAR *wide,
                                         NvU32 capacity)
{
    NvU32 i;
    if (!name || !wide || !capacity)
        return NV_FALSE;
    for (i = 0; name[i] && i + 1 < capacity; ++i) {
        NvU8 byte = (NvU8)name[i];
        if (byte < 0x20 || byte > 0x7e)
            return NV_FALSE;
        wide[i] = (WCHAR)byte;
    }
    if (name[i] != '\0')
        return NV_FALSE;
    wide[i] = 0;
    return NV_TRUE;
}

static VP_STATUS NTAPI nvx_registry_capture(PVOID extension, PVOID context,
                                             PWSTR valueName, PVOID data,
                                             ULONG bytes)
{
    NVX_REGISTRY_READ *read = (NVX_REGISTRY_READ *)context;
    const WCHAR *wide;
    NvU32 count, i;
    (void)extension;
    (void)valueName;
    if (!read || (!data && bytes))
        return ERROR_INVALID_PARAMETER;

    if (!read->String) {
        NvU32 i;
        if (bytes != sizeof(NvU32) || read->Capacity < sizeof(NvU32))
            return ERROR_INVALID_PARAMETER;
        for (i = 0; i < sizeof(NvU32); ++i)
            read->Buffer[i] = ((const NvU8 *)data)[i];
        read->Length = sizeof(NvU32);
        return NO_ERROR;
    }

    if ((bytes & 1U) != 0)
        return ERROR_INVALID_PARAMETER;
    wide = (const WCHAR *)data;
    count = bytes / sizeof(WCHAR);
    for (i = 0; i < count && wide[i]; ++i) {
        if (i + 1 >= read->Capacity)
            return ERROR_INSUFFICIENT_BUFFER;
        if (wide[i] > 0x7f)
            return ERROR_INVALID_PARAMETER;
        read->Buffer[i] = (NvU8)wide[i];
    }
    if (i >= read->Capacity)
        return ERROR_INSUFFICIENT_BUFFER;
    read->Buffer[i] = 0;
    read->Length = i + 1;
    return NO_ERROR;
}

NV_STATUS osReadRegistryDwordBase(OBJGPU *pGpu, const char *name, NvU32 *value)
{
    WCHAR wideName[128];
    NVX_REGISTRY_READ read;
    PVOID owner = nvx_rm_port_get_owner();
    VP_STATUS status;
    (void)pGpu;
    if (!value || !nvx_registry_name_to_wide(name, wideName, 128))
        return NV_ERR_INVALID_ARGUMENT;
    if (!owner)
        return NV_ERR_OPERATING_SYSTEM;
    read.Buffer = (NvU8 *)value;
    read.Capacity = sizeof(*value);
    read.Length = 0;
    read.String = NV_FALSE;
    status = VideoPortGetRegistryParameters(owner, wideName, FALSE,
                                             nvx_registry_capture, &read);
    if (status == NO_ERROR && read.Length == sizeof(*value))
        return NV_OK;
    return NV_ERR_GENERIC;
}

NV_STATUS osReadRegistryStringBase(OBJGPU *pGpu, const char *name,
                                    NvU8 *value, NvU32 *bytes)
{
    WCHAR wideName[128];
    NVX_REGISTRY_READ read;
    PVOID owner = nvx_rm_port_get_owner();
    VP_STATUS status;
    NvU32 capacity;
    if (!bytes || (!value && *bytes) ||
        !nvx_registry_name_to_wide(name, wideName, 128))
        return NV_ERR_INVALID_ARGUMENT;
    if (!owner)
        return NV_ERR_OPERATING_SYSTEM;
    capacity = *bytes;
    read.Buffer = value;
    read.Capacity = capacity;
    read.Length = 0;
    read.String = NV_TRUE;
    status = VideoPortGetRegistryParameters(owner, wideName, FALSE,
                                             nvx_registry_capture, &read);
    *bytes = read.Length;
    (void)pGpu;
    return status == NO_ERROR ? NV_OK :
           status == ERROR_INSUFFICIENT_BUFFER ? NV_ERR_BUFFER_TOO_SMALL :
           NV_ERR_GENERIC;
}

NV_STATUS osWriteRegistryDword(OBJGPU *pGpu, const char *name, NvU32 value)
{
    WCHAR wideName[128];
    PVOID owner = nvx_rm_port_get_owner();
    (void)pGpu;
    if (!nvx_registry_name_to_wide(name, wideName, 128))
        return NV_ERR_INVALID_ARGUMENT;
    if (!owner)
        return NV_ERR_OPERATING_SYSTEM;
    return VideoPortSetRegistryParameters(owner, wideName, &value,
                                           sizeof(value)) == NO_ERROR ?
           NV_OK : NV_ERR_GENERIC;
}

/*
 * constructObjOS() is shared OpenRM code. Unix supplies this hook from
 * osunix.c; XP must supply its own implementation rather than importing the
 * Unix OS layer. Keep this limited to policy that is valid for an XDDM
 * miniport. OS callbacks that need NT services must be added explicitly as
 * those services are ported.
 */
/* 620: osNv_cpuid/osNv_rdcr4 are plain functions (fork nv_cpuid.c,
 * nv_rdcr.c), no longer OBJOS hooks. */

void osInitObjOS(OBJOS *pOS)
{
    LogStr("NVX [OPENRM-INIT]: osInitObjOS entered.\n");
    if (!pOS)
        return;

    /*
     * Match the conservative Windows RM defaults: do not enable on-demand
     * vblank handling or cached ACPI mappings through the Unix policy. The
     * properties below are common OS policy consumed by shared RM code.
     */
    pOS->setProperty(pOS, PDB_PROP_OS_CACHED_MEMORY_MAPPINGS_FOR_ACPI_TABLE,
                     NV_FALSE);
    pOS->setProperty(pOS, PDB_PROP_OS_LIMIT_GPU_RESET, NV_TRUE);
}

/*
 * OpenRM calls this after constructing the system child objects and before
 * allocating RMAPI state. This mirrors the lifecycle-critical parts of
 * OpenRM 535's Unix osRmInitRm while leaving OS registry reads to the direct
 * VideoPort-backed osReadRegistryDwordBase implementation below.
 */
NV_STATUS osRmInitRm(void)
{
    OBJSYS *pSys = SYS_GET_INSTANCE();
    NvU32 initializeSystemMemory = 0;
    NV_STATUS status;
    extern NV_STATUS RmInitRegistry(void);

    LogStr("NVX [OPENRM-INIT]: osRmInitRm entered.\n");
    if (!pSys)
        return NV_ERR_INVALID_STATE;

    /* Upstream Unix osRmInitRm initializes the RM registry before RM APIs
     * can package registry entries for the GSP. This XP lifecycle override
     * replaces that function, so preserve its registry initialization here. */
    status = RmInitRegistry();
    if (status != NV_OK) {
        LogStr("NVX [OPENRM-INIT]: RmInitRegistry failed status=");
        LogHex(status);
        LogStr("\n");
        return status;
    }
    LogStr("NVX [OPENRM-INIT]: RmInitRegistry returned success.\n");

    LogStr("NVX [OPENRM-INIT]: HAL registration begin.\n");
    status = nvx_openrm_register_supported_hals();
    if (status != NV_OK)
        return status;
    LogStr("NVX [OPENRM-INIT]: HAL registration complete.\n");

    if (osReadRegistryDword(NULL,
                            NV_REG_INITIALIZE_SYSTEM_MEMORY_ALLOCATIONS,
                            &initializeSystemMemory) != NV_OK ||
        initializeSystemMemory != 0) {
        pSys->setProperty(pSys,
                          PDB_PROP_SYS_INITIALIZE_SYSTEM_MEMORY_ALLOCATIONS,
                          NV_TRUE);
    }
    threadStateInitSetupFlags(THREAD_STATE_SETUP_FLAGS_ENABLED |
                              THREAD_STATE_SETUP_FLAGS_TIMEOUT_ENABLED |
                              THREAD_STATE_SETUP_FLAGS_SLI_LOGIC_ENABLED |
                              THREAD_STATE_SETUP_FLAGS_DO_NOT_INCLUDE_SLEEP_TIME_ENABLED);
    LogStr("NVX [OPENRM-INIT]: osRmInitRm complete.\n");
    return NV_OK;
}

/* OpenRM receives nv_state_t; os_state links it to this miniport extension. */
NV_STATUS osAttachGpu(OBJGPU *pGpu, void *pOsGpuInfo)
{
    PNVX_DEVICE_EXTENSION owner = nvx_rm_extension_from_os_info(
        (OS_GPU_INFO *)pOsGpuInfo);
    if (!pGpu || !owner)
        return NV_ERR_INVALID_ARGUMENT;
    pGpu->pOsGpuInfo = (OS_GPU_INFO *)pOsGpuInfo;
    /* Upstream RmInitAdapter retrieves pGpu through nv_priv_t after attach. */
    if (!NV_GET_NV_PRIV((nv_state_t *)pOsGpuInfo))
        return NV_ERR_INVALID_STATE;
    ((nv_priv_t *)NV_GET_NV_PRIV((nv_state_t *)pOsGpuInfo))->pGpu = pGpu;
    return NV_OK;
}

/*
 * OpenRM's shared OBJSYS constructor requests a timestamp before calling
 * osRmInitRm. Windows kernel time is expressed in 100 ns units since 1601;
 * the RM callback contract expects Unix seconds and microseconds.
 */
NV_STATUS osGetCurrentTime(NvU32 *seconds, NvU32 *microseconds)
{
    LARGE_INTEGER systemTime;
    NvU64 unixTime100ns;
    const NvU64 unixEpoch100ns = 116444736000000000ULL;

    LogStr("NVX [OPENRM-INIT]: osGetCurrentTime entered.\n");
    if (!seconds || !microseconds)
        return NV_ERR_INVALID_ARGUMENT;

    VideoPortQuerySystemTime(&systemTime);
    if (systemTime.QuadPart < (LONGLONG)unixEpoch100ns) {
        *seconds = 0;
        *microseconds = 0;
        return NV_OK;
    }

    unixTime100ns = (NvU64)systemTime.QuadPart - unixEpoch100ns;
    *seconds = (NvU32)(unixTime100ns / 10000000ULL);
    *microseconds = (NvU32)((unixTime100ns % 10000000ULL) / 10ULL);
    return NV_OK;
}

/* XP is a hardware execution environment; it is not OpenRM's simulator. */
NvU32 osGetSimulationMode(void)
{
    return NV_SIM_MODE_HARDWARE;
}

/*
 * OpenRM 535's public OS_TYPE values describe Linux, FreeBSD, SunOS, and
 * VMware, but not Windows. Leave osType at the neutral value rather than
 * misreporting XP as one of those systems. These capabilities are unavailable
 * through the XDDM miniport boundary and therefore remain disabled.
 */
volatile int g_NvxGspLogToSerial = 0;

void NvxOpenRmSerialLog(const char *fmt, ...)
{
    if (!fmt)
        return;
    if (fmt[0] == '%' && fmt[1] == 's' && fmt[2] == '\0') {
        va_list ap;
        const char *s;
        va_start(ap, fmt);
        s = va_arg(ap, const char *);
        va_end(ap);
        if (s)
            LogStr(s);
    } else {
        char line[256];
        va_list ap;
        va_start(ap, fmt);
        os_vsnprintf(line, sizeof(line), fmt, ap);
        va_end(ap);
        LogStr(line);
    }
}

void osInitSystemStaticConfig(SYS_STATIC_CONFIG *config)
{
    LogStr("NVX [OPENRM-INIT]: osInitSystemStaticConfig entered.\n");
    if (!config)
        return;
    config->bIsNotebook = NV_FALSE;
    config->initialSliFlags = 0;
    /* 620 dropped osType; every confidential-compute mode stays off. */
    config->bOsCCEnabled = NV_FALSE;
    config->bOsCCSevSnpEnabled = NV_FALSE;
    config->bOsCCSmeEnabled = NV_FALSE;
    config->bOsCCSnpVtomEnabled = NV_FALSE;
    config->bOsCCTdxEnabled = NV_FALSE;
}


NV_STATUS NV_API_CALL os_pci_read_byte(void *handle, NvU32 offset, NvU8 *value)
{
    if (!handle || !value || offset > 256U - 1U)
        return NV_ERR_INVALID_ARGUMENT;
    return nvx_rm_read_pci(handle, offset, value, sizeof(*value)) == sizeof(*value) ?
           NV_OK : NV_ERR_OPERATING_SYSTEM;
}

NV_STATUS NV_API_CALL os_pci_write_byte(void *handle, NvU32 offset, NvU8 value)
{
    if (!handle || offset > 256U - 1U)
        return NV_ERR_INVALID_ARGUMENT;
    return nvx_rm_write_pci(handle, offset, &value, sizeof(value)) == sizeof(value) ?
           NV_OK : NV_ERR_OPERATING_SYSTEM;
}

NV_STATUS NV_API_CALL os_pci_read_word(void *handle, NvU32 offset, NvU16 *value)
{
    if (!handle || !value || offset > 256U - 2U)
        return NV_ERR_INVALID_ARGUMENT;
    return nvx_rm_read_pci(handle, offset, value, sizeof(*value)) == sizeof(*value) ?
           NV_OK : NV_ERR_OPERATING_SYSTEM;
}

NV_STATUS NV_API_CALL os_pci_write_word(void *handle, NvU32 offset, NvU16 value)
{
    if (!handle || offset > 256U - 2U)
        return NV_ERR_INVALID_ARGUMENT;
    return nvx_rm_write_pci(handle, offset, &value, sizeof(value)) == sizeof(value) ?
           NV_OK : NV_ERR_OPERATING_SYSTEM;
}

NV_STATUS NV_API_CALL os_pci_read_dword(void *handle, NvU32 offset, NvU32 *value)
{
    if (!handle || !value || offset > 256U - 4U)
        return NV_ERR_INVALID_ARGUMENT;
    return nvx_rm_read_pci(handle, offset, value, sizeof(*value)) == sizeof(*value) ?
           NV_OK : NV_ERR_OPERATING_SYSTEM;
}

NV_STATUS NV_API_CALL os_pci_write_dword(void *handle, NvU32 offset, NvU32 value)
{
    if (!handle || offset > 256U - 4U)
        return NV_ERR_INVALID_ARGUMENT;
    return nvx_rm_write_pci(handle, offset, &value, sizeof(value)) == sizeof(value) ?
           NV_OK : NV_ERR_OPERATING_SYSTEM;
}


void *NV_API_CALL os_mem_copy(void *to, const void *from, NvU32 bytes)
{
    VideoPortMoveMemory(to, (PVOID)from, bytes);
    return to;
}
NV_STATUS NV_API_CALL os_schedule(void)
{
    if (osIsRaisedIRQL())
        return NV_ERR_ILLEGAL_ACTION;
    return osDelay(1);
}

/* XP has no RM-controlled runtime-PM transition: the display miniport keeps
 * the adapter active for the bound device lifetime. Preserve upstream's
 * reference contract while making that fixed-power policy explicit. */
NV_STATUS NV_API_CALL os_ref_dynamic_power(nv_state_t *nv,
                                            nv_dynamic_power_mode_t mode)
{
    (void)mode;
    return nv ? NV_OK : NV_ERR_INVALID_ARGUMENT;
}

void NV_API_CALL os_unref_dynamic_power(nv_state_t *nv,
                                         nv_dynamic_power_mode_t mode)
{
    (void)nv;
    (void)mode;
}

/* The upstream Unix RM body retains a few lower-case os-interface calls.
 * Route those through the XP services already used by the public RM hooks,
 * keeping time units and CPU identity consistent across both layers. */
NvU64 NV_API_CALL os_get_monotonic_time_ns(void)
{
    NvU64 nanoseconds = 0;
    return osGetCurrentTick(&nanoseconds) == NV_OK ? nanoseconds : 0;
}

NvU64 NV_API_CALL os_get_monotonic_time_ns_hr(void)
{
    NvU64 nanoseconds = 0;
    return osGetPerformanceCounter(&nanoseconds) == NV_OK ? nanoseconds : 0;
}

NvU64 NV_API_CALL os_get_monotonic_tick_resolution_ns(void)
{
    return osGetTickResolution();
}

NV_STATUS NV_API_CALL os_get_system_time(NvU32 *seconds,
                                          NvU32 *microseconds)
{
    return osGetCurrentTime(seconds, microseconds);
}

/* NvPort time module (620 enables it: CPER, FSP and tmrGetCurrentTime use
 * it). Same arithmetic as upstream time_unix_kernel_os.c over the XP clocks
 * above; time_generic.c supplies the wall-time conversions. */
NvU64 portTimeGetMicroseconds(void)
{
    NvU32 sec = 0, usec = 0;
    if (os_get_system_time(&sec, &usec) != NV_OK)
        return 0;
    return (NvU64)sec * 1000000ULL + usec;
}

NvU32 portTimeGetSeconds(void)
{
    return (NvU32)(portTimeGetMicroseconds() / 1000000ULL);
}

NvU64 portTimeGetMilliseconds(void)
{
    return portTimeGetMicroseconds() / 1000ULL;
}

NvU64 portTimeGetNanoseconds(void)
{
    return portTimeGetMicroseconds() * 1000ULL;
}

NvU64 portTimeGetUptimeNanoseconds(void)
{
    return os_get_monotonic_time_ns();
}

NvU64 portTimeGetUptimeMicroseconds(void)
{
    return portTimeGetUptimeNanoseconds() / 1000ULL;
}

NvU64 portTimeGetUptimeNanosecondsHighPrecision(void)
{
    return os_get_monotonic_time_ns_hr();
}

NvU64 portTimeGetUptimeResolution(void)
{
    return os_get_monotonic_tick_resolution_ns();
}

NV_STATUS NV_API_CALL os_delay(NvU32 milliseconds)
{
    return osDelay(milliseconds);
}

NV_STATUS NV_API_CALL os_delay_us(NvU32 microseconds)
{
    return osDelayUs(microseconds);
}

NvU32 NV_API_CALL os_get_cpu_count(void)
{
    return osGetCpuCount();
}

NvU32 NV_API_CALL os_get_cpu_number(void)
{
    return osGetCurrentProcessorNumber();
}

NvBool NV_API_CALL os_is_isr(void)
{
    return osIsISR();
}

extern NV_STATUS RmWriteRegistryDword(nv_state_t *, const char *, NvU32);

NV_STATUS NV_API_CALL os_registry_init(void)
{
    NvU32 enableGpuFirmware = NV_REG_ENABLE_GPU_FIRMWARE_DEFAULT_VALUE;
    NV_STATUS status;

    if (!nvx_rm_port_get_owner())
        return NV_ERR_INVALID_STATE;

    /* Linux os_registry_init seeds the RM registry with nv_parms defaults.
     * XP has no module-parameter table, so seed the firmware policy that GSP
     * must receive; honor a device-level XP registry override when present. */
    (void)osReadRegistryDwordBase(NULL, NV_REG_STR_ENABLE_GPU_FIRMWARE,
                                  &enableGpuFirmware);
    status = RmWriteRegistryDword(NULL, NV_REG_STR_ENABLE_GPU_FIRMWARE,
                                  enableGpuFirmware);
    return status;
}

/* OpenRM's Unix registry may update its own debug verbosity, but XP logging
 * is controlled by VideoPort and the driver Debug setting. */
void NV_API_CALL os_dbg_set_level(NvU32 level)
{
    (void)level;
}

NvBool NV_API_CALL nvx_xp_os_is_gpu_accessible(OBJGPU *gpu)
{
    return osIsGpuAccessible(gpu);
}

void NV_API_CALL nvx_xp_os_bug_check(NvU32 bugCode)
{
    osBugCheck(bugCode);
}

extern BOOLEAN NTAPI PsGetVersion(PULONG majorVersion,
                                  PULONG minorVersion,
                                  PULONG buildNumber,
                                  PVOID servicePackVersion);
#if defined(NVX_OPENRM_OS_WIN98)
extern PVOID MmHighestUserAddress;
#elif !defined(NVX_NT31)
extern PVOID __declspec(dllimport) MmHighestUserAddress;
#endif
NvU32 NV_API_CALL os_get_current_process(void)
{
    return (NvU32)(ULONG_PTR)PsGetCurrentProcessId();
}

/* Windows has no Unix effective UID. Give RM clients a process-scoped
 * identity instead: same-process resource sharing still works, while clients
 * in different processes do not gain Unix-style shared-UID access. */
NV_STATUS NV_API_CALL os_get_euid(NvU32 *identity)
{
    NvU32 processId;

    if (!identity)
        return NV_ERR_INVALID_ARGUMENT;
    processId = os_get_current_process();
    if (!processId)
        return NV_ERR_OPERATING_SYSTEM;
    *identity = processId;
    return NV_OK;
}

/* User RMAPI clients stay unprivileged until the Windows request path can
 * provide a verified caller token. This is a fail-closed authorization rule. */
NvBool NV_API_CALL os_is_administrator(void)
{
    return NV_FALSE;
}

/* XP does not permit OpenRM clients to override the scheduler's priority. */
NvBool NV_API_CALL os_allow_priority_override(void)
{
    return NV_FALSE;
}

/* This name is diagnostic metadata only. The XDDM miniport currently has no
 * caller-process image-name contract, so identify it honestly as unknown. */
void NV_API_CALL os_get_current_process_name(char *name, NvU32 length)
{
    static const char unknown[] = "<unknown>";
    NvU32 i;

    if (!name || length == 0)
        return;
    for (i = 0; i + 1 < length && i < sizeof(unknown) - 1; ++i)
        name[i] = unknown[i];
    name[i] = '\0';
}

/* RM reports CPU frequency as optional system metadata. XP's HAL interface
 * does not expose a stable CPU-frequency value, so zero means unknown. */
NvU64 NV_API_CALL os_get_cpu_frequency(void)
{
    return 0;
}

/* Random IDs are used only by disabled SPDM/fabric services in this profile. */
NV_STATUS NV_API_CALL os_get_random_bytes(NvU8 *bytes, NvU16 length)
{
    if (!bytes || length == 0)
        return NV_ERR_INVALID_ARGUMENT;
    return NV_ERR_NOT_SUPPORTED;
}

/* XP does not expose a supported stack-walk service to this miniport. */
void NV_API_CALL os_dump_stack(void)
{
    VideoPortDebugPrint(0, "NVX: OpenRM stack dump unavailable on XP\n");
}

/* OpenRM's version query feeds OS metadata and compatibility decisions. XP
 * exposes the NT version through PsGetVersion; the boolean return only marks a
 * checked kernel build and is not a query failure. */
NV_STATUS NV_API_CALL os_get_version_info(os_version_info *version)
{
    ULONG majorVersion = 0;
    ULONG minorVersion = 0;
    ULONG buildNumber = 0;

    if (!version)
        return NV_ERR_INVALID_ARGUMENT;

    portMemSet(version, 0, sizeof(*version));
#if defined(NVX_NT31)
    majorVersion = 3;
    minorVersion = 1;
    buildNumber = 0;
#else
    (void)PsGetVersion(&majorVersion, &minorVersion, &buildNumber, NULL);
#endif
    version->os_major_version = majorVersion;
    version->os_minor_version = minorVersion;
    version->os_build_number = buildNumber;
    return NV_OK;
}

NvU64 NV_API_CALL os_get_max_user_va(void)
{
#if defined(NVX_NT31)
    return 0x7FFEFFFFULL;
#else
    return (NvU64)(ULONG_PTR)MmHighestUserAddress;
#endif
}

typedef struct NVX_OPENRM_PID_INFO {
    PVOID process;
    NvU32 process_id;
} NVX_OPENRM_PID_INFO;

extern void *nvx_rm_alloc(NvLength bytes);
extern void nvx_rm_free(void *pointer);
extern PVOID NTAPI IoGetCurrentProcess(VOID);
extern LONG_PTR __fastcall ObfReferenceObject(PVOID object);
extern LONG_PTR __fastcall ObfDereferenceObject(PVOID object);

void *NV_API_CALL os_get_pid_info(void)
{
    NVX_OPENRM_PID_INFO *info = nvx_rm_alloc(sizeof(*info));

    if (!info)
        return NULL;
    info->process = IoGetCurrentProcess();
    info->process_id = os_get_current_process();
    (void)ObfReferenceObject(info->process);
    return info;
}

/* Upper-case OS entry points used by OpenRM core. Keep their semantics on
 * XP tied to the process/thread and timer adapters above rather than the
 * Linux implementations that normally supply these wrappers. */
NvU32 osGetCurrentProcess(void)
{
    return os_get_current_process();
}

NvBool osIsAdministrator(void)
{
    /* The XP RMAPI bridge exposes only the restricted user root. */
    return NV_FALSE;
}

NvBool osAllowPriorityOverride(void)
{
    return NV_FALSE;
}

void osGetCurrentProcessName(char *name, NvU32 length)
{
    os_get_current_process_name(name, length);
}

NV_STATUS osGetCurrentThread(OS_THREAD_HANDLE *thread)
{
    if (!thread)
        return NV_ERR_INVALID_ARGUMENT;
    return os_get_current_thread(thread);
}

void osGetTimeoutParams(OBJGPU *gpu, NvU32 *timeoutUs, NvU32 *scale,
                        NvU32 *flags)
{
    if (!gpu || !timeoutUs || !scale || !flags)
        return;
    *timeoutUs = gpuGetMode(gpu) == NV_GPU_MODE_COMPUTE_MODE ?
                 30000000U : 4000000U;
    *scale = 1;
    *flags = GPU_TIMEOUT_FLAGS_OSTIMER;
}

NvU64 osGetMaxUserVa(void)
{
    return os_get_max_user_va();
}

/* 620: osApiLockAcquireConfigureFlags is a macro in g_os_nvoc.h. */

void osModifyGpuSwStatePersistence(OS_GPU_INFO *osGpuInfo, NvBool enable)
{
    nv_state_t *nv = (nv_state_t *)osGpuInfo;
    if (!nv)
        return;
    if (enable)
        nv->flags |= NV_FLAG_PERSISTENT_SW_STATE;
    else
        nv->flags &= ~NV_FLAG_PERSISTENT_SW_STATE;
}

typedef struct NVX_OPENRM_SECURITY_TOKEN {
    NvU32 euid;
    NvU32 pid;
} NVX_OPENRM_SECURITY_TOKEN;

void *osGetSecurityToken(void)
{
    NVX_OPENRM_SECURITY_TOKEN *token =
        (NVX_OPENRM_SECURITY_TOKEN *)nvx_rm_alloc(sizeof(*token));
    if (!token)
        return NULL;
    token->pid = os_get_current_process();
    token->euid = token->pid; /* Scope RM sharing to the creating process. */
    return token;
}

void *osGetCurrentUidToken(void)
{
    NvU32 *token = (NvU32 *)nvx_rm_alloc(sizeof(*token));
    if (token)
        *token = os_get_current_process();
    return token;
}

NV_STATUS osValidateClientTokens(void *clientToken, void *currentToken)
{
    NVX_OPENRM_SECURITY_TOKEN *client =
        (NVX_OPENRM_SECURITY_TOKEN *)clientToken;
    NVX_OPENRM_SECURITY_TOKEN *current =
        (NVX_OPENRM_SECURITY_TOKEN *)currentToken;
    if (!client || !current)
        return NV_ERR_INVALID_POINTER;
    return client->pid == current->pid && client->euid == current->euid ?
           NV_OK : NV_ERR_INVALID_CLIENT;
}

NvBool osUidTokensEqual(void *token1, void *token2)
{
    return token1 && token2 && *(NvU32 *)token1 == *(NvU32 *)token2;
}

void osAllocatedRmClient(void *osInfo)
{
    /* XP has no per-file Linux cleanup flag; RM owns the client lifecycle. */
    (void)osInfo;
}

void *osGetPidInfo(void)
{
    return os_get_pid_info();
}

void osPutPidInfo(void *pidInfo)
{
    os_put_pid_info(pidInfo);
}

NV_STATUS osFindNsPid(void *pidInfo, NvU32 *nsPid)
{
    return os_find_ns_pid(pidInfo, nsPid);
}

void NV_API_CALL os_put_pid_info(void *pid_info)
{
    NVX_OPENRM_PID_INFO *info = pid_info;

    if (!info)
        return;
    (void)ObfDereferenceObject(info->process);
    nvx_rm_free(info);
}

NV_STATUS NV_API_CALL os_find_ns_pid(void *pid_info, NvU32 *ns_pid)
{
    NVX_OPENRM_PID_INFO *info = pid_info;

    if (!info || !ns_pid)
        return NV_ERR_INVALID_ARGUMENT;
    if (!info->process_id)
        return NV_ERR_OBJECT_NOT_FOUND;
    *ns_pid = info->process_id;
    return NV_OK;
}

/* These callbacks are no-ops in the upstream Linux implementation on x86;
 * coherent CPU/GPU cache maintenance exists only for PPC64LE/AArch64 paths. */
void NV_API_CALL nv_flush_coherent_cpu_cache_range(nv_state_t *nv,
                                                    NvU64 cpu_virtual,
                                                    NvU64 size)
{
    (void)nv;
    (void)cpu_virtual;
    (void)size;
}

/* UVM is disabled in the XP feature profile. Upstream's nv_schedule_uvm_isr
 * also compiles to an empty function when NV_UVM_ENABLE is not defined. */
void NV_API_CALL nv_schedule_uvm_isr(nv_state_t *nv)
{
    (void)nv;
}

NV_STATUS NV_API_CALL nv_log_error(nv_state_t *nv, NvU32 error_number,
                                   const char *format, va_list args)
{
    char message[512];

    (void)nv;
    if (!format)
        return NV_ERR_INVALID_ARGUMENT;
    os_vsnprintf(message, sizeof(message), format, args);
    nv_printf(NV_DBG_WARNINGS, "NVRM error %u: %s\n", error_number, message);
    return NV_OK;
}

NvU8 NV_API_CALL os_io_read_byte(NvU32 port)
{
    NvU8 value;
    __asm__ __volatile__("inb %w1, %0" : "=a"(value) : "Nd"((NvU16)port));
    return value;
}
NvU16 NV_API_CALL os_io_read_word(NvU32 port)
{
    NvU16 value;
    __asm__ __volatile__("inw %w1, %0" : "=a"(value) : "Nd"((NvU16)port));
    return value;
}
NvU32 NV_API_CALL os_io_read_dword(NvU32 port)
{
    NvU32 value;
    __asm__ __volatile__("inl %w1, %0" : "=a"(value) : "Nd"((NvU16)port));
    return value;
}
void NV_API_CALL os_io_write_byte(NvU32 port, NvU8 value)
{
    __asm__ __volatile__("outb %0, %w1" :: "a"(value), "Nd"((NvU16)port));
}
void NV_API_CALL os_io_write_word(NvU32 port, NvU16 value)
{
    __asm__ __volatile__("outw %0, %w1" :: "a"(value), "Nd"((NvU16)port));
}
void NV_API_CALL os_io_write_dword(NvU32 port, NvU32 value)
{
    __asm__ __volatile__("outl %0, %w1" :: "a"(value), "Nd"((NvU16)port));
}

/*
 * OpenRM 620 OS callbacks with no Windows counterpart.
 *
 * 620's os.c/osinit.c/osapi.c call these unconditionally. Tegra SoC display,
 * BPMP clocks, DCE IPC, IMP, I2C adapters owned by the Linux kernel, IOMMU
 * SVA, IMEX channels, cgroups, TDISP/CXL, vGPU/VFIO and the UVM P2P hooks do
 * not exist in the legacy Windows hosts, so each one reports "not supported"
 * (or the Linux default for a plain dGPU) instead of inventing data.
 */
NV_STATUS NV_API_CALL os_get_is_openrm(NvBool *bOpenRm)
{
    if (bOpenRm == NULL)
        return NV_ERR_INVALID_ARGUMENT;
    *bOpenRm = NV_TRUE;
    return NV_OK;
}
/* Same answer as os_is_administrator(): no capability model here. */
NvBool NV_API_CALL os_check_access(RsAccessRight accessRight)
{ (void)accessRight; return os_is_administrator(); }
/* One namespace: every caller is in the "init" namespace. */
NvBool NV_API_CALL os_is_init_ns(void) { return NV_TRUE; }
/* Neither a kernel worker nor an exiting process from RM's point of view. */
NvU32 NV_API_CALL os_get_current_process_flags(void) { return 0; }
void *NV_API_CALL os_cgroup_for_pid(int pid, void *pidInfo, int impl)
{ (void)pid; (void)pidInfo; (void)impl; return NULL; }
NvU64 NV_API_CALL os_get_reclaimable_memory_usage(void) { return 0; }
void NV_API_CALL os_disable_console_access(void) { }
void NV_API_CALL os_enable_console_access(void) { }
NvBool NV_API_CALL os_is_bif_reset_supported(void *pOsGpuInfo)
{ (void)pOsGpuInfo; return NV_FALSE; }
NvBool NV_API_CALL os_supports_kernel_suspend_notifiers(void)
{ return NV_FALSE; }
NvBool NV_API_CALL os_is_tdisp_tdi_run_state(void *nv_state)
{ (void)nv_state; return NV_FALSE; }
void *NV_API_CALL os_map_device_paddr_range_protected(NvU64 start, NvU64 size)
{ (void)start; (void)size; return NULL; }
NV_STATUS NV_API_CALL os_read_device_certificate(void *nv_state,
    NvU8 *pBuffer, NvU32 *pBufferSize)
{ (void)nv_state; (void)pBuffer; (void)pBufferSize; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL os_read_device_cert_digests(void *nv_state,
    const NvU8 *pCertChain, NvU32 certChainSize, NvU8 *pTsmDigest,
    NvU8 *pLocalDigest, NvU32 *pDigestSize)
{
    (void)nv_state; (void)pCertChain; (void)certChainSize;
    (void)pTsmDigest; (void)pLocalDigest; (void)pDigestSize;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS NV_API_CALL os_get_tegra_platform(NvU32 *mode)
{ (void)mode; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL os_tegra_igpu_perf_boost(void *nv, NvBool enable,
                                               NvU32 duration, int boost)
{ (void)nv; (void)enable; (void)duration; (void)boost; return NV_ERR_NOT_SUPPORTED; }
NvS32 NV_API_CALL os_imex_channel_count(void) { return 0; }
NvS32 NV_API_CALL os_imex_channel_get(NvU64 descriptor)
{ (void)descriptor; return -1; }
NV_STATUS NV_API_CALL os_iommu_sva_bind(void *arg, void **handle, NvU32 *pasid)
{ (void)arg; (void)handle; (void)pasid; return NV_ERR_NOT_SUPPORTED; }
void NV_API_CALL os_iommu_sva_unbind(void *handle) { (void)handle; }

nv_alloc_mapping_list_node_t **NV_API_CALL nv_acquire_file_va(
    nv_file_private_t *nvfp, NvBool bWrite)
{ (void)nvfp; (void)bWrite; return NULL; }
void NV_API_CALL nv_release_file_va(nv_file_private_t *nvfp, NvBool bWrite)
{ (void)nvfp; (void)bWrite; }
NV_STATUS NV_API_CALL nv_bpmp_send_mrq(nv_state_t *nv, NvU32 mrq,
    const void *request, NvU32 requestSize, void *response,
    NvU32 responseSize, NvS32 *ret, NvS32 *apiRet)
{
    (void)nv; (void)mrq; (void)request; (void)requestSize; (void)response;
    (void)responseSize; (void)ret; (void)apiRet;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS NV_API_CALL nv_enable_clk(nv_state_t *nv, TEGRASOC_WHICH_CLK clk)
{ (void)nv; (void)clk; return NV_ERR_NOT_SUPPORTED; }
void NV_API_CALL nv_disable_clk(nv_state_t *nv, TEGRASOC_WHICH_CLK clk)
{ (void)nv; (void)clk; }
NV_STATUS NV_API_CALL nv_get_max_freq(nv_state_t *nv, TEGRASOC_WHICH_CLK clk,
                                      NvU32 *freq)
{ (void)nv; (void)clk; (void)freq; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_set_freq(nv_state_t *nv, TEGRASOC_WHICH_CLK clk,
                                  NvU32 freq)
{ (void)nv; (void)clk; (void)freq; return NV_ERR_NOT_SUPPORTED; }
void NV_API_CALL nv_get_disp_smmu_stream_ids(nv_state_t *nv,
    NvU32 *dispIsoStreamId, NvU32 *dispNisoStreamId)
{
    (void)nv;
    if (dispIsoStreamId) *dispIsoStreamId = 0;
    if (dispNisoStreamId) *dispNisoStreamId = 0;
}
NV_STATUS NV_API_CALL nv_dma_init_sysmem_window_for_fabric_access(
    nv_state_t *nv, NvU64 size, NvU64 *base, NvU64 *limit, NvBool *coherent)
{ (void)nv; (void)size; (void)base; (void)limit; (void)coherent; return NV_ERR_NOT_SUPPORTED; }
void NV_API_CALL nv_dma_destroy_sysmem_window_for_fabric_access(
    nv_state_t *nv, NvU64 base, NvU64 size)
{ (void)nv; (void)base; (void)size; }
NV_STATUS NV_API_CALL nv_emit_tracepoint_gpu_op_event(nv_state_t *nv,
    const nv_gpu_op_event_t *op_event)
{ (void)nv; (void)op_event; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_get_carveout_info(NvU64 *base, NvU64 *size)
{ (void)base; (void)size; return NV_ERR_NOT_SUPPORTED; }
/* Only SoC display interrupts have a type; a PCIe dGPU never asks. */
nv_soc_irq_type_t NV_API_CALL nv_get_current_irq_type(nv_state_t *nv)
{ (void)nv; return NV_SOC_IRQ_INVALID_TYPE; }
NV_STATUS NV_API_CALL nv_get_current_irq_priv_data(nv_state_t *nv,
                                                   NvU32 *priv)
{ (void)nv; (void)priv; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_get_num_dpaux_instances(nv_state_t *nv,
                                                 NvU32 *num_instances)
{ (void)nv; if (num_instances) *num_instances = 0; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_get_syncpoint_aperture(NvU32 syncpointId,
    NvU64 *physAddr, NvU64 *limit, NvU32 *offset)
{ (void)syncpointId; (void)physAddr; (void)limit; (void)offset; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_get_tegra_brightness_level(nv_state_t *nv,
                                                    NvU32 *level)
{ (void)nv; (void)level; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_set_tegra_brightness_level(nv_state_t *nv,
                                                    NvU32 level)
{ (void)nv; (void)level; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_i2c_transfer(nv_state_t *nv, NvU32 physicalPort,
    NvU8 address, nv_i2c_msg_t *messages, int num_messages)
{
    (void)nv; (void)physicalPort; (void)address; (void)messages;
    (void)num_messages;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS NV_API_CALL nv_i2c_bus_status(nv_state_t *nv, NvU32 port,
                                        NvS32 *scl, NvS32 *sda)
{ (void)nv; (void)port; (void)scl; (void)sda; return NV_ERR_NOT_SUPPORTED; }
void NV_API_CALL nv_i2c_unregister_clients(nv_state_t *nv) { (void)nv; }
NV_STATUS NV_API_CALL nv_imp_enable_disable_rfl(nv_state_t *nv, NvBool bEnable)
{ (void)nv; (void)bEnable; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_imp_get_import_data(TEGRA_IMP_IMPORT_DATA *data)
{ (void)data; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_imp_get_uefi_data(nv_state_t *nv,
    NvU32 *iso_bw_kbps, NvU32 *floor_bw_kbps)
{ (void)nv; (void)iso_bw_kbps; (void)floor_bw_kbps; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_imp_icc_set_bw(nv_state_t *nv, NvU32 avg_bw_kbps,
                                        NvU32 floor_bw_kbps)
{ (void)nv; (void)avg_bw_kbps; (void)floor_bw_kbps; return NV_ERR_NOT_SUPPORTED; }
void NV_API_CALL nv_pci_cxl_set_caching(nv_state_t *nv, NvBool enable)
{ (void)nv; (void)enable; }
/* No PCIe DVSEC PDI read; RmGetGpuUuid then reports failure as on Linux
 * without the capability. */
NV_STATUS NV_API_CALL nv_pci_read_gpu_pdi_from_dvsec(nv_state_t *nv,
                                                     NvU64 *pdi)
{ (void)nv; (void)pdi; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_schedule_uvm_drain_p2p(NvU8 *pUuid)
{ (void)pUuid; return NV_ERR_NOT_SUPPORTED; }
void NV_API_CALL nv_schedule_uvm_resume_p2p(NvU8 *pUuid) { (void)pUuid; }
NV_STATUS NV_API_CALL nv_tegra_dce_client_ipc_send_recv(NvU32 clientId,
    void *msg, NvU32 msgLength)
{ (void)clientId; (void)msg; (void)msgLength; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_tegra_dce_register_ipc_client(NvU32 interfaceType,
    void *usrCtx, nvTegraDceClientIpcCallback callback, NvU32 *handle)
{ (void)interfaceType; (void)usrCtx; (void)callback; (void)handle; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS NV_API_CALL nv_tegra_dce_unregister_ipc_client(NvU32 clientId)
{ (void)clientId; return NV_ERR_NOT_SUPPORTED; }
NvU32 NV_API_CALL nv_tegra_get_rm_interface_type(NvU32 clientIdType)
{ (void)clientIdType; return 0; }

/* os-hypervisor.c (excluded with the hypervisor module) equivalents. */
NvBool osIsGridSupported(OBJGPU *pGpu) { (void)pGpu; return NV_FALSE; }
NvU32 osGetGridCspSupport(void) { return 0; }
NvBool osReadAdminProfilingRegkey(OBJGPU *pGpu, NvU32 *pData32)
{
    return osReadRegistryDword(pGpu, NV_REG_STR_RM_PROFILING_ADMIN_ONLY,
                               pData32) == NV_OK;
}
NV_STATUS osIsVgpuVfioPresent(void) { return NV_ERR_NOT_SUPPORTED; }
NV_STATUS osIsVfioPciCorePresent(void) { return NV_ERR_NOT_SUPPORTED; }
NV_STATUS osIsVgpuDeviceVmPresent(void) { return NV_ERR_NOT_SUPPORTED; }
void osWakeRemoveVgpu(NvU32 gpuId, NvU32 returnStatus)
{ (void)gpuId; (void)returnStatus; }
/* escape.c (Linux ioctl validation) is not built: no RM escape device. */
NV_STATUS RmValidateIoctl(NvU32 cmd, NvU32 size)
{ (void)cmd; (void)size; return NV_ERR_NOT_SUPPORTED; }
