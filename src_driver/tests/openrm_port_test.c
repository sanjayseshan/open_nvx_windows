#include "miniport.h"
#include "openrm_xp/nvport/nvport.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* The fork traces portMemInitialize through the miniport serial log. */
void LogStr(const char *s);
void LogStr(const char *s) { (void)s; }

static PVOID lastOwner;
static PVOID lastFreedOwner;
static VP_POOL_TYPE lastPool;
static UCHAR lastIrql;
static UCHAR currentIrql;

/* These XP-only services are outside the allocation/synchronization surface
 * exercised here. Fail closed if a test accidentally starts depending on
 * them instead of pretending the operation succeeded. */
void *osMapKernelSpace(uint64_t address, uint64_t bytes,
                       uint32_t mode, uint32_t protection)
{
    (void)address;
    (void)bytes;
    (void)mode;
    (void)protection;
    return NULL;
}

void osUnmapKernelSpace(void *address, uint64_t bytes)
{
    (void)address;
    (void)bytes;
}

HANDLE NTAPI PsGetCurrentThreadId(VOID)
{
    return NULL;
}

void *NvxNtRwLockCreate(void) { return NULL; }
void NvxNtRwLockDestroy(void *lock) { (void)lock; }
int NvxNtRwLockAcquire(void *lock, int exclusive, int wait)
{
    (void)lock;
    (void)exclusive;
    (void)wait;
    return 0;
}
void NvxNtRwLockRelease(void *lock) { (void)lock; }
unsigned char NvxNtDisablePreemption(void) { return 0; }
void NvxNtRestorePreemption(unsigned char irql) { (void)irql; }

UCHAR NTAPI KeGetCurrentIrql(VOID)
{
    return currentIrql;
}

UCHAR NTAPI VideoPortGetCurrentIrql(VOID)
{
    return currentIrql;
}

VOID NTAPI KeInitializeMutex(PVOID object, ULONG level)
{
    (void)level;
    memset(object, 0, 1);
}

LONG NTAPI KeWaitForSingleObject(PVOID object, ULONG reason, CHAR mode,
                                 UCHAR alertable, PLARGE_INTEGER timeout)
{
    (void)object;
    (void)reason;
    (void)mode;
    (void)alertable;
    (void)timeout;
    return 0;
}

LONG NTAPI KeReleaseMutex(PVOID object, UCHAR wait)
{
    (void)object;
    (void)wait;
    return 0;
}

VOID NTAPI KeInitializeSemaphore(PVOID object, LONG count, LONG limit)
{
    (void)object;
    (void)count;
    (void)limit;
}

LONG NTAPI KeReleaseSemaphore(PVOID object, LONG increment, LONG adjustment,
                              UCHAR wait)
{
    (void)object;
    (void)increment;
    (void)adjustment;
    (void)wait;
    return 0;
}

PVOID VideoPortAllocatePool(PVOID owner, VP_POOL_TYPE pool, SIZE_T bytes,
                            ULONG tag)
{
    (void)tag;
    lastOwner = owner;
    lastPool = pool;
    return malloc(bytes);
}

VOID VideoPortFreePool(PVOID owner, PVOID pointer)
{
    lastFreedOwner = owner;
    free(pointer);
}

PVOID InterlockedExchangePointer(PVOID volatile *target, PVOID value)
{
    PVOID old = *target;
    *target = value;
    return old;
}

PVOID InterlockedCompareExchangePointer(PVOID volatile *target, PVOID value,
                                        PVOID compare)
{
    PVOID old = *target;
    if (old == compare)
        *target = value;
    return old;
}

VP_STATUS VideoPortCreateSpinLock(PVOID owner, PVOID *lock)
{
    assert(owner != NULL);
    *lock = malloc(1);
    return *lock ? NO_ERROR : 1;
}

VP_STATUS VideoPortDeleteSpinLock(PVOID owner, PVOID lock)
{
    assert(owner != NULL && lock != NULL);
    free(lock);
    return NO_ERROR;
}

VOID VideoPortAcquireSpinLock(PVOID owner, PVOID lock, PUCHAR oldIrql)
{
    assert(owner != NULL && lock != NULL);
    *oldIrql = 2;
    lastIrql = *oldIrql;
}

VOID VideoPortReleaseSpinLock(PVOID owner, PVOID lock, UCHAR oldIrql)
{
    assert(owner != NULL && lock != NULL && oldIrql == lastIrql);
}

VOID VideoPortDebugPrint(VIDEO_DEBUG_LEVEL level, const CHAR *format, ...)
{
    (void)level;
    (void)format;
}

VOID NTAPI DbgBreakPoint(VOID)
{
    assert(!"unexpected NvPort breakpoint in test");
}

int main(void)
{
    int owner;
    NvU8 *memory;

    assert(nvx_rm_alloc(16) == NULL);
    nvx_rm_port_bind(&owner);
    portMemInitialize();
    assert(portMemExSafeForPagedAlloc());
    assert(portMemExSafeForNonPagedAlloc());
    assert(portSyncExSafeToSleep());
    assert(portSyncExSafeToWake());
    currentIrql = 2;
    assert(!portMemExSafeForPagedAlloc());
    assert(portMemExSafeForNonPagedAlloc());
    assert(!portSyncExSafeToSleep());
    assert(portSyncExSafeToWake());
    currentIrql = 3;
    assert(!portMemExSafeForNonPagedAlloc());
    assert(!portSyncExSafeToWake());
    currentIrql = 0;
    memory = (NvU8 *)nvx_rm_alloc(32);
    assert(memory != NULL);
    assert(((uintptr_t)memory & 7U) == 0);
    assert(lastOwner == &owner && lastPool == VpNonPagedPool);
    assert(nvx_rm_set(memory, 0xa5, 32) == memory);
    for (unsigned i = 0; i < 32; ++i)
        assert(memory[i] == 0xa5);
    nvx_rm_free(memory);
    assert(lastFreedOwner == &owner);

    memory = (NvU8 *)portMemAllocPaged(64);
    assert(memory != NULL && lastPool == VpPagedPool);
    portMemFree(memory);
    assert(lastFreedOwner == &owner);

    {
        PORT_MEM_ALLOCATOR *allocator = portMemAllocatorCreatePaged();
        assert(allocator != NULL);
        memory = (NvU8 *)PORT_ALLOC(allocator, 48);
        assert(memory != NULL && lastPool == VpPagedPool);
        PORT_FREE(allocator, memory);
        portMemAllocatorRelease(allocator);
    }
    memory = (NvU8 *)PORT_ALLOC(portMemAllocatorGetGlobalNonPaged(), 24);
    assert(memory != NULL && lastPool == VpNonPagedPool);
    PORT_FREE(portMemAllocatorGetGlobalNonPaged(), memory);
    {
        void *arena = malloc(4096);
        PORT_MEM_ALLOCATOR *arenaAllocator;
        assert(arena != NULL);
        arenaAllocator = portMemAllocatorCreateOnExistingBlock(arena, 4096);
        assert(arenaAllocator != NULL);
        memory = (NvU8 *)PORT_ALLOC(arenaAllocator, 32);
        assert(memory != NULL);
        PORT_FREE(arenaAllocator, memory);
        portMemAllocatorRelease(arenaAllocator);
        free(arena);
    }

    {
        PORT_SPINLOCK *stackLock = malloc((size_t)portSyncSpinlockSize);
        PORT_SPINLOCK *allocatedLock;
        assert(stackLock != NULL);
        assert(portSyncSpinlockInitialize(stackLock) == NV_OK);
        portSyncSpinlockAcquire(stackLock);
        portSyncSpinlockRelease(stackLock);
        portSyncSpinlockDestroy(stackLock);
        free(stackLock);
        allocatedLock = portSyncSpinlockCreate(
            portMemAllocatorGetGlobalNonPaged());
        assert(allocatedLock != NULL);
        portSyncSpinlockAcquire(allocatedLock);
        portSyncSpinlockRelease(allocatedLock);
        portSyncSpinlockDestroy(allocatedLock);
    }

    {
        PORT_MUTEX *mutex = portSyncMutexCreate(
            portMemAllocatorGetGlobalNonPaged());
        PORT_SEMAPHORE *semaphore = portSyncSemaphoreCreate(
            portMemAllocatorGetGlobalNonPaged(), 2);
        assert(mutex != NULL && semaphore != NULL);
        portSyncMutexAcquire(mutex);
        assert(portSyncMutexAcquireConditional(mutex));
        portSyncMutexRelease(mutex);
        portSyncMutexDestroy(mutex);
        portSyncSemaphoreAcquire(semaphore);
        assert(portSyncSemaphoreAcquireConditional(semaphore));
        portSyncSemaphoreRelease(semaphore);
        portSyncSemaphoreDestroy(semaphore);
    }

    assert(nvx_rm_alloc((NvLength)-1) == NULL);
    nvx_rm_port_unbind(&owner);
    assert(nvx_rm_alloc(8) == NULL);
    nvx_rm_port_bind(&owner);
    portMemShutdown(NV_TRUE);
    nvx_rm_port_unbind(&owner);
    return 0;
}
