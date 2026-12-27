/*
 * VideoPort NvPort memory backend for the XP OpenRM port.
 * Keep allocations associated with the creating adapter: VideoPort pool
 * routines require its device extension at both allocation and free time.
 */
#include "miniport.h"
#include "nvx_mdl.h"
#include "openrm_xp/nvport/nvport.h"
#include <kernel/os/nv_memory_type.h>
#include <os-interface.h>
#include <nvport/cpu.h>

/* NvPort intentionally leaves 64-bit atomic operations out of line on x86.
 * GCC's cmpxchg8b-backed primitives provide the required XP-safe operations.
 * 620 nvport maps them to C11 <stdatomic.h> macros when available
 * (NVPORT_HAS_C11_ATOMICS); only the legacy header needs these. */
#if !NVCPU_IS_64_BITS && !NVPORT_HAS_C11_ATOMICS
NvU64 portAtomicExAddU64(volatile NvU64 *value, NvU64 addend)
{
    return __sync_add_and_fetch(value, addend);
}

NvBool portAtomicExCompareAndSwapU64(volatile NvU64 *value,
                                     NvU64 newValue, NvU64 oldValue)
{
    return __sync_bool_compare_and_swap(value, oldValue, newValue);
}

NvU64 portAtomicExIncrementU64(volatile NvU64 *value)
{
    return __sync_add_and_fetch(value, 1);
}

NvU64 portAtomicExDecrementU64(volatile NvU64 *value)
{
    return __sync_sub_and_fetch(value, 1);
}
#endif

#if defined(__i386__)
/* With x87/SSE code generation off, GCC calls these for 64-bit atomic loads
 * and stores. Use cmpxchg8b, as Linux does, so ring 0 never touches the
 * interrupted program's FPU registers. */
unsigned long long NvxAtomicLoad8(const volatile void *p, int order)
    __asm__("___atomic_load_8");
void NvxAtomicStore8(volatile void *p, unsigned long long v, int order)
    __asm__("___atomic_store_8");

unsigned long long NvxAtomicLoad8(const volatile void *p, int order)
{
    (void)order;
    return __sync_val_compare_and_swap((volatile unsigned long long *)p,
                                       0ULL, 0ULL);
}

void NvxAtomicStore8(volatile void *p, unsigned long long v, int order)
{
    volatile unsigned long long *q = (volatile unsigned long long *)p;
    unsigned long long old = *q, seen;
    (void)order;
    while ((seen = __sync_val_compare_and_swap(q, old, v)) != old)
        old = seen;
}

unsigned char NvxAtomicCompareExchange8(volatile void *p, void *expected,
    unsigned long long desired, int success, int failure)
    __asm__("___atomic_compare_exchange_8");
unsigned char NvxAtomicCompareExchange8(volatile void *p, void *expected,
    unsigned long long desired, int success, int failure)
{
    unsigned long long want = *(unsigned long long *)expected, seen;
    (void)success; (void)failure;
    seen = __sync_val_compare_and_swap((volatile unsigned long long *)p,
                                       want, desired);
    if (seen == want) return 1;
    *(unsigned long long *)expected = seen;
    return 0;
}

#define NVX_ATOMIC_RMW8(fn, sym, expr)                                       \
unsigned long long fn(volatile void *p, unsigned long long v, int order)     \
    __asm__(sym);                                                            \
unsigned long long fn(volatile void *p, unsigned long long v, int order)     \
{                                                                            \
    volatile unsigned long long *q = (volatile unsigned long long *)p;       \
    unsigned long long old = *q, seen;                                       \
    (void)order;                                                             \
    while ((seen = __sync_val_compare_and_swap(q, old, (expr))) != old)      \
        old = seen;                                                          \
    return old;                                                              \
}
NVX_ATOMIC_RMW8(NvxAtomicExchange8, "___atomic_exchange_8", v)
NVX_ATOMIC_RMW8(NvxAtomicFetchAdd8, "___atomic_fetch_add_8", old + v)
NVX_ATOMIC_RMW8(NvxAtomicFetchSub8, "___atomic_fetch_sub_8", old - v)
NVX_ATOMIC_RMW8(NvxAtomicFetchAnd8, "___atomic_fetch_and_8", old & v)
NVX_ATOMIC_RMW8(NvxAtomicFetchOr8, "___atomic_fetch_or_8", old | v)
#undef NVX_ATOMIC_RMW8
#endif

/* Same public NvPort wrapper layout used by the upstream Windows/Unix OS
 * backends. The XP backend only replaces the underlying native resource. */
struct PORT_RWLOCK {
    void *rwlock;
    PORT_MEM_ALLOCATOR *pAllocator;
};
static PVOID volatile g_nvxRmPoolOwner;
void *nvx_rm_set(void *pointer, NvU8 value, NvLength bytes);
VOID LogStr(const char *s);
VOID LogHex(unsigned long long value);

extern UCHAR NTAPI VideoPortGetCurrentIrql(VOID);
extern HANDLE NTAPI PsGetCurrentThreadId(VOID);
extern VP_STATUS NTAPI VideoPortCreateSpinLock(PVOID, PVOID *);
extern VP_STATUS NTAPI VideoPortDeleteSpinLock(PVOID, PVOID);
extern VOID NTAPI VideoPortAcquireSpinLock(PVOID, PVOID, PUCHAR);
extern VOID NTAPI VideoPortReleaseSpinLock(PVOID, PVOID, UCHAR);

NvLength portSyncRwLockSize;

#if !defined(NVX_OPENRM_HOSTED)
/* Windows NvPort marks CPUID as an OS-supplied extension, but this XP port
 * does not link NVIDIA's closed Windows NvPort object. Implement the same
 * architectural instruction locally for OpenRM's CPU feature discovery. */
NV_STATUS portCpuExCpuId(NvU32 *info, NvU32 functionId,
                         NvU32 subfunctionId)
{
    NvU32 eax, ebx, ecx, edx;
    if (!info)
        return NV_ERR_INVALID_ARGUMENT;
#if defined(__i386__) || defined(__x86_64__)
    __asm__ __volatile__("cpuid"
        : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx)
        : "a"(functionId), "c"(subfunctionId));
    info[0] = eax;
    info[1] = ebx;
    info[2] = ecx;
    info[3] = edx;
    return NV_OK;
#else
    (void)functionId;
    (void)subfunctionId;
    return NV_ERR_NOT_SUPPORTED;
#endif
}

NvU32 NV_API_CALL os_string_length(const char *string)
{
    const char *end = string;
    if (!string)
        return 0;
    while (*end)
        ++end;
    return (NvU32)(end - string);
}

char *NV_API_CALL os_string_copy(char *destination, const char *source)
{
    char *result = destination;
    if (!destination || !source)
        return NULL;
    while ((*destination++ = *source++) != '\0')
        ;
    return result;
}

NvS32 NV_API_CALL os_string_compare(const char *left, const char *right)
{
    if (!left || !right)
        return left == right ? 0 : (left ? 1 : -1);
    while (*left && *left == *right) {
        ++left;
        ++right;
    }
    return (NvS32)(NvU8)*left - (NvS32)(NvU8)*right;
}

NvU32 NV_API_CALL os_strtoul(const char *string, char **endPointer,
                             NvU32 base)
{
    const char *cursor = string;
    NvU32 value = 0, digit;
    NvBool negative = NV_FALSE;
    NvBool any = NV_FALSE;

    if (endPointer)
        *endPointer = (char *)string;
    if (!string)
        return 0;
    while (*cursor == ' ' || (*cursor >= '\t' && *cursor <= '\r'))
        ++cursor;
    if (*cursor == '+' || *cursor == '-') {
        negative = *cursor == '-';
        ++cursor;
    }
    if (base == 0) {
        if (cursor[0] == '0' && (cursor[1] == 'x' || cursor[1] == 'X')) {
            base = 16;
            cursor += 2;
        } else {
            base = cursor[0] == '0' ? 8 : 10;
        }
    } else if (base == 16 && cursor[0] == '0' &&
               (cursor[1] == 'x' || cursor[1] == 'X')) {
        cursor += 2;
    }
    if (base < 2 || base > 36)
        return 0;
    for (;;) {
        char ch = *cursor;
        if (ch >= '0' && ch <= '9')
            digit = (NvU32)(ch - '0');
        else if (ch >= 'a' && ch <= 'z')
            digit = (NvU32)(ch - 'a') + 10U;
        else if (ch >= 'A' && ch <= 'Z')
            digit = (NvU32)(ch - 'A') + 10U;
        else
            break;
        if (digit >= base)
            break;
        any = NV_TRUE;
        if (value > (0xffffffffU - digit) / base)
            value = 0xffffffffU;
        else if (value != 0xffffffffU)
            value = value * base + digit;
        ++cursor;
    }
    if (endPointer)
        *endPointer = (char *)(any ? cursor : string);
    return negative ? 0U - value : value;
}
#endif

/* Minimal lower-level Unix OS interface used by upstream osinit.c. Route
 * allocation and MMIO through the existing VideoPort-backed adapter. */
extern void *osMapKernelSpace(NvU64, NvU64, NvU32, NvU32);
extern void osUnmapKernelSpace(void *, NvU64);

NvU64 os_page_size = 4096U;
NvU64 os_max_page_size = 4096U;
NvU64 os_page_mask = ~4095ULL;
NvU8 os_page_shift = 12U;

NV_STATUS os_alloc_mem(void **pointer, NvU64 bytes)
{
    if (!pointer || !bytes || bytes > (NvU64)(NvLength)-1)
        return NV_ERR_INVALID_ARGUMENT;
    *pointer = nvx_rm_alloc((NvLength)bytes);
    return *pointer ? NV_OK : NV_ERR_NO_MEMORY;
}

void os_free_mem(void *pointer)
{
    nvx_rm_free(pointer);
}

void *os_mem_set(void *pointer, NvU8 value, NvU32 bytes)
{
    return nvx_rm_set(pointer, value, bytes);
}

void *os_map_kernel_space(NvU64 address, NvU64 bytes, NvU32 mode)
{
    if (bytes > (NvU64)(NvLength)-1)
        return NULL;
    return osMapKernelSpace(address, bytes, mode,
                            NV_PROTECT_READ_WRITE);
}

void os_unmap_kernel_space(void *address, NvU64 bytes)
{
    osUnmapKernelSpace(address, bytes);
}

NvU64 os_get_num_phys_pages(void)
{
    /* Match the upstream sentinel: physical memory size is unknown, so RM
     * skips setting the optional system-memory-size property. */
    return ~(NvU64)0;
}

/* This translation unit exports NvPort's canonical entrypoints. Other RM
 * units may use the local macro aliases to preserve existing project hooks. */
#undef portMemAllocNonPaged
#undef portMemFree
#undef portMemSet

#define NVX_RM_POOL_TAG 0x4f56584eUL
#define NVX_RM_ALLOC_MAGIC 0x4e565850UL
#define NVX_RM_POOL_PAGED 0x00000001UL

typedef union _NVX_RM_ALLOC_HEADER {
    struct {
        PVOID Owner;
        NvU32 Magic;
        NvU32 PoolType;
    } Fields;
    NvU64 Alignment;
} NVX_RM_ALLOC_HEADER;

struct PORT_SPINLOCK {
    PVOID Lock;
    PVOID Owner;
    UCHAR OldIrql;
    UCHAR Created;
    PORT_MEM_ALLOCATOR *Allocator;
};
NvLength portSyncSpinlockSize = sizeof(struct PORT_SPINLOCK);

typedef union _NVX_RM_DISPATCHER_STORAGE {
    NvU64 Alignment;
    NvU8 Bytes[128];
} NVX_RM_DISPATCHER_STORAGE;

struct PORT_MUTEX {
    NVX_RM_DISPATCHER_STORAGE Object;
    PORT_MEM_ALLOCATOR *Allocator;
    NvBool Created;
};
struct PORT_SEMAPHORE {
    NVX_RM_DISPATCHER_STORAGE Object;
    PORT_MEM_ALLOCATOR *Allocator;
    NvBool Created;
};
NvLength portSyncMutexSize = sizeof(struct PORT_MUTEX);
NvLength portSyncSemaphoreSize = sizeof(struct PORT_SEMAPHORE);

#if !defined(__VXDKERNEL__)
extern VP_STATUS NTAPI VideoPortCreateSpinLock(PVOID, PVOID *);
extern VP_STATUS NTAPI VideoPortDeleteSpinLock(PVOID, PVOID);
extern VOID NTAPI VideoPortAcquireSpinLock(PVOID, PVOID, PUCHAR);
extern VOID NTAPI VideoPortReleaseSpinLock(PVOID, PVOID, UCHAR);
extern UCHAR NTAPI VideoPortGetCurrentIrql(VOID);
extern VOID NTAPI KeInitializeMutex(PVOID, ULONG);
extern LONG NTAPI KeReleaseMutex(PVOID, UCHAR);
extern VOID NTAPI KeInitializeSemaphore(PVOID, LONG, LONG);
extern LONG NTAPI KeReleaseSemaphore(PVOID, LONG, LONG, UCHAR);
extern LONG NTAPI KeWaitForSingleObject(PVOID, ULONG, CHAR, UCHAR,
                                        PLARGE_INTEGER);
#endif

#if defined(NVX_OPENRM_OS_WIN98)
typedef struct NVX_WIN98_PORT_SYNC {
    PVOID Owner;
    PVOID Event;
    volatile LONG Count;
    LONG Maximum;
} NVX_WIN98_PORT_SYNC;

extern VP_STATUS NTAPI VideoPortCreateEvent(PVOID, ULONG, PVOID, PVOID *);
extern VP_STATUS NTAPI VideoPortDeleteEvent(PVOID, PVOID);
extern LONG NTAPI VideoPortSetEvent(PVOID, PVOID);
extern VOID NTAPI VideoPortClearEvent(PVOID, PVOID);
extern VP_STATUS NTAPI VideoPortWaitForSingleObject(PVOID, PVOID,
                                                     PLARGE_INTEGER);
extern VOID NTAPI VideoPortStallExecution(ULONG);
extern VOID NTAPI _NvxVmmBeginCriticalSection(VOID);
extern VOID NTAPI _NvxVmmEndCriticalSection(VOID);
extern HANDLE NTAPI PsGetCurrentProcessId(VOID);

static NVX_WIN98_PORT_SYNC *nvx_win98_sync_object(void *storage)
{
    return (NVX_WIN98_PORT_SYNC *)storage;
}

static NV_STATUS nvx_win98_sync_initialize(void *storage, LONG initial,
                                           LONG maximum)
{
    NVX_WIN98_PORT_SYNC *sync = nvx_win98_sync_object(storage);
    PVOID owner = InterlockedCompareExchangePointer(&g_nvxRmPoolOwner,
                                                     NULL, NULL);
    if (!sync || !owner || maximum <= 0 || initial < 0 || initial > maximum)
        return NV_ERR_INVALID_ARGUMENT;
    nvx_rm_set(sync, 0, sizeof(*sync));
    sync->Owner = owner;
    sync->Maximum = maximum;
    sync->Count = initial;
    if (VideoPortCreateEvent(owner, 1U, NULL, &sync->Event) != NO_ERROR ||
        !sync->Event) {
        nvx_rm_set(sync, 0, sizeof(*sync));
        return NV_ERR_OPERATING_SYSTEM;
    }
    if (initial && VideoPortSetEvent(owner, sync->Event) != NO_ERROR) {
        (void)VideoPortDeleteEvent(owner, sync->Event);
        nvx_rm_set(sync, 0, sizeof(*sync));
        return NV_ERR_OPERATING_SYSTEM;
    }
    return NV_OK;
}

static void nvx_win98_sync_destroy(void *storage)
{
    NVX_WIN98_PORT_SYNC *sync = nvx_win98_sync_object(storage);
    if (sync && sync->Owner && sync->Event)
        (void)VideoPortDeleteEvent(sync->Owner, sync->Event);
    if (sync)
        nvx_rm_set(sync, 0, sizeof(*sync));
}

static NvBool nvx_win98_sync_try_acquire(NVX_WIN98_PORT_SYNC *sync)
{
    LONG count;
    if (!sync || !sync->Event)
        return NV_FALSE;
    for (;;) {
        count = __sync_val_compare_and_swap(&sync->Count, 0, 0);
        if (count <= 0)
            return NV_FALSE;
        if (__sync_bool_compare_and_swap(&sync->Count, count, count - 1)) {
            if (count > 1)
                (void)VideoPortSetEvent(sync->Owner, sync->Event);
            else
                VideoPortClearEvent(sync->Owner, sync->Event);
            return NV_TRUE;
        }
    }
}

static void nvx_win98_sync_acquire(NVX_WIN98_PORT_SYNC *sync)
{
    while (!nvx_win98_sync_try_acquire(sync)) {
        if (!sync || !sync->Event ||
            VideoPortWaitForSingleObject(sync->Owner, sync->Event, NULL) !=
                NO_ERROR) {
            nvx_rm_assert(__FILE__, __LINE__);
            return;
        }
    }
}

static NvBool nvx_win98_sync_release(NVX_WIN98_PORT_SYNC *sync,
                                     LONG increment)
{
    LONG count;
    if (!sync || !sync->Event || increment <= 0)
        return NV_FALSE;
    for (;;) {
        count = __sync_val_compare_and_swap(&sync->Count, 0, 0);
        if (count > sync->Maximum - increment)
            return NV_FALSE;
        if (__sync_bool_compare_and_swap(&sync->Count, count,
                                         count + increment)) {
            if (count == 0 &&
                VideoPortSetEvent(sync->Owner, sync->Event) != NO_ERROR)
                return NV_FALSE;
            return NV_TRUE;
        }
    }
}

NvBool portMemExSafeForPagedAlloc(void)
{
    return VideoPortGetCurrentIrql() == 0 ? NV_TRUE : NV_FALSE;
}
NvBool portMemExSafeForNonPagedAlloc(void)
{
    return VideoPortGetCurrentIrql() <= 2 ? NV_TRUE : NV_FALSE;
}
NvBool portSyncExSafeToSleep(void)
{
    return VideoPortGetCurrentIrql() == 0 ? NV_TRUE : NV_FALSE;
}
NvBool portSyncExSafeToWake(void)
{
    return VideoPortGetCurrentIrql() <= 2 ? NV_TRUE : NV_FALSE;
}

NV_STATUS portSyncMutexInitialize(PORT_MUTEX *mutex)
{
    if (!mutex)
        return NV_ERR_INVALID_POINTER;
    nvx_rm_set(mutex, 0, sizeof(*mutex));
    return nvx_win98_sync_initialize(&mutex->Object, 1, 1);
}
PORT_MUTEX *portSyncMutexCreate(PORT_MEM_ALLOCATOR *allocator)
{
    PORT_MUTEX *mutex;
    if (!allocator)
        return NULL;
    mutex = (PORT_MUTEX *)PORT_ALLOC(allocator, sizeof(*mutex));
    if (!mutex)
        return NULL;
    if (portSyncMutexInitialize(mutex) != NV_OK) {
        PORT_FREE(allocator, mutex);
        return NULL;
    }
    mutex->Allocator = allocator;
    mutex->Created = NV_TRUE;
    return mutex;
}
void portSyncMutexDestroy(PORT_MUTEX *mutex)
{
    PORT_MEM_ALLOCATOR *allocator;
    if (!mutex)
        return;
    allocator = mutex->Created ? mutex->Allocator : NULL;
    nvx_win98_sync_destroy(&mutex->Object);
    if (allocator)
        PORT_FREE(allocator, mutex);
}
void portSyncMutexAcquire(PORT_MUTEX *mutex)
{
    if (!mutex)
        nvx_rm_assert(__FILE__, __LINE__);
    else
        nvx_win98_sync_acquire(nvx_win98_sync_object(&mutex->Object));
}
NvBool portSyncMutexAcquireConditional(PORT_MUTEX *mutex)
{
    return mutex ? nvx_win98_sync_try_acquire(
        nvx_win98_sync_object(&mutex->Object)) : NV_FALSE;
}
void portSyncMutexRelease(PORT_MUTEX *mutex)
{
    if (!mutex || !nvx_win98_sync_release(
            nvx_win98_sync_object(&mutex->Object), 1))
        nvx_rm_assert(__FILE__, __LINE__);
}

NV_STATUS portSyncSemaphoreInitialize(PORT_SEMAPHORE *semaphore,
                                       NvU32 startValue)
{
    if (!semaphore || startValue > 0x7fffffffU)
        return NV_ERR_INVALID_ARGUMENT;
    nvx_rm_set(semaphore, 0, sizeof(*semaphore));
    return nvx_win98_sync_initialize(&semaphore->Object,
                                     (LONG)startValue, 0x7fffffffL);
}
PORT_SEMAPHORE *portSyncSemaphoreCreate(PORT_MEM_ALLOCATOR *allocator,
                                        NvU32 startValue)
{
    PORT_SEMAPHORE *semaphore;
    if (!allocator)
        return NULL;
    semaphore = (PORT_SEMAPHORE *)PORT_ALLOC(allocator, sizeof(*semaphore));
    if (!semaphore)
        return NULL;
    if (portSyncSemaphoreInitialize(semaphore, startValue) != NV_OK) {
        PORT_FREE(allocator, semaphore);
        return NULL;
    }
    semaphore->Allocator = allocator;
    semaphore->Created = NV_TRUE;
    return semaphore;
}
void portSyncSemaphoreDestroy(PORT_SEMAPHORE *semaphore)
{
    PORT_MEM_ALLOCATOR *allocator;
    if (!semaphore)
        return;
    allocator = semaphore->Created ? semaphore->Allocator : NULL;
    nvx_win98_sync_destroy(&semaphore->Object);
    if (allocator)
        PORT_FREE(allocator, semaphore);
}
void portSyncSemaphoreAcquire(PORT_SEMAPHORE *semaphore)
{
    if (!semaphore)
        nvx_rm_assert(__FILE__, __LINE__);
    else
        nvx_win98_sync_acquire(nvx_win98_sync_object(&semaphore->Object));
}
NvBool portSyncSemaphoreAcquireConditional(PORT_SEMAPHORE *semaphore)
{
    return semaphore ? nvx_win98_sync_try_acquire(
        nvx_win98_sync_object(&semaphore->Object)) : NV_FALSE;
}
void portSyncSemaphoreRelease(PORT_SEMAPHORE *semaphore)
{
    if (!semaphore || !nvx_win98_sync_release(
            nvx_win98_sync_object(&semaphore->Object), 1))
        nvx_rm_assert(__FILE__, __LINE__);
}

NV_STATUS portSyncRwLockInitialize(PORT_RWLOCK *lock)
{
    if (!lock)
        return NV_ERR_INVALID_POINTER;
    lock->pAllocator = NULL;
    lock->rwlock = portSyncMutexCreate(portMemAllocatorGetGlobalNonPaged());
    return lock->rwlock ? NV_OK : NV_ERR_NO_MEMORY;
}
PORT_RWLOCK *portSyncRwLockCreate(PORT_MEM_ALLOCATOR *allocator)
{
    PORT_RWLOCK *lock;
    if (!allocator)
        return NULL;
    lock = (PORT_RWLOCK *)PORT_ALLOC(allocator, sizeof(*lock));
    if (!lock)
        return NULL;
    if (portSyncRwLockInitialize(lock) != NV_OK) {
        PORT_FREE(allocator, lock);
        return NULL;
    }
    lock->pAllocator = allocator;
    return lock;
}
void portSyncRwLockDestroy(PORT_RWLOCK *lock)
{
    PORT_MEM_ALLOCATOR *allocator;
    if (!lock)
        return;
    allocator = lock->pAllocator;
    portSyncMutexDestroy((PORT_MUTEX *)lock->rwlock);
    lock->rwlock = NULL;
    if (allocator)
        PORT_FREE(allocator, lock);
}
void portSyncRwLockAcquireRead(PORT_RWLOCK *lock)
{ if (lock) portSyncMutexAcquire((PORT_MUTEX *)lock->rwlock); }
NvBool portSyncRwLockAcquireReadConditional(PORT_RWLOCK *lock)
{ return lock ? portSyncMutexAcquireConditional((PORT_MUTEX *)lock->rwlock) : NV_FALSE; }
void portSyncRwLockAcquireWrite(PORT_RWLOCK *lock)
{ if (lock) portSyncMutexAcquire((PORT_MUTEX *)lock->rwlock); }
NvBool portSyncRwLockAcquireWriteConditional(PORT_RWLOCK *lock)
{ return lock ? portSyncMutexAcquireConditional((PORT_MUTEX *)lock->rwlock) : NV_FALSE; }
void portSyncRwLockReleaseRead(PORT_RWLOCK *lock)
{ if (lock) portSyncMutexRelease((PORT_MUTEX *)lock->rwlock); }
void portSyncRwLockReleaseWrite(PORT_RWLOCK *lock)
{ if (lock) portSyncMutexRelease((PORT_MUTEX *)lock->rwlock); }

NvU64 portThreadGetCurrentThreadId(void)
{
    return (NvU64)(NvUPtr)PsGetCurrentProcessId();
}
NvU64 portSyncExDisablePreemption(void)
{
    _NvxVmmBeginCriticalSection();
    return 1;
}
void portSyncExRestorePreemption(NvU64 state)
{
    if (state)
        _NvxVmmEndCriticalSection();
}
#endif

void nvx_rm_port_bind(void *deviceExtension)
{
    if (deviceExtension)
        InterlockedExchangePointer(&g_nvxRmPoolOwner, deviceExtension);
}

void nvx_rm_port_unbind(void *deviceExtension)
{
    if (deviceExtension)
        InterlockedCompareExchangePointer(&g_nvxRmPoolOwner, NULL,
                                          deviceExtension);
}

void *nvx_rm_port_get_owner(void)
{
    return InterlockedCompareExchangePointer(&g_nvxRmPoolOwner, NULL, NULL);
}

static void *nvx_rm_alloc_type(NvLength bytes, VP_POOL_TYPE poolType,
                               NvU32 savedPoolType)
{
    PVOID owner;
    NVX_RM_ALLOC_HEADER *header;
    SIZE_T total;

    if (!bytes || bytes > (NvLength)(SIZE_T)-1 - sizeof(*header))
        return NULL;
    owner = InterlockedCompareExchangePointer(&g_nvxRmPoolOwner, NULL, NULL);
    if (!owner)
        return NULL;
    total = (SIZE_T)bytes + sizeof(*header);
#if defined(NVX_NT31)
    LogStr("NVX [NT31-POOL-RAW]: allocate begin bytes=");
    LogHex((ULONG)total);
    LogStr(" owner=");
    LogHex((ULONG)(NvUPtr)owner);
    LogStr("\n");
#endif
    header = (NVX_RM_ALLOC_HEADER *)VideoPortAllocatePool(
        owner, poolType, total, NVX_RM_POOL_TAG);
#if defined(NVX_NT31)
    LogStr("NVX [NT31-POOL-RAW]: allocate returned=");
    LogHex((ULONG)(NvUPtr)header);
    LogStr("\n");
#endif
    if (!header)
        return NULL;
    header->Fields.Owner = owner;
    header->Fields.Magic = NVX_RM_ALLOC_MAGIC;
    header->Fields.PoolType = savedPoolType;
    return header + 1;
}

void *nvx_rm_alloc(NvLength bytes)
{
    return nvx_rm_alloc_type(bytes, VpNonPagedPool, 0);
}

void *_portMemAllocNonPagedUntracked(NvLength bytes)
{
    return nvx_rm_alloc(bytes);
}

void *_portMemAllocPagedUntracked(NvLength bytes)
{
    return nvx_rm_alloc_type(bytes, VpPagedPool, NVX_RM_POOL_PAGED);
}

void nvx_rm_free(void *pointer)
{
    NVX_RM_ALLOC_HEADER *header;
    PVOID owner;

    if (!pointer)
        return;
    header = (NVX_RM_ALLOC_HEADER *)pointer - 1;
    if (header->Fields.Magic != NVX_RM_ALLOC_MAGIC)
        return;
    owner = header->Fields.Owner;
    header->Fields.Magic = 0;
    header->Fields.Owner = NULL;
    if (owner)
        VideoPortFreePool(owner, header);
}

void _portMemFreeUntracked(void *pointer)
{
    nvx_rm_free(pointer);
}

#if !defined(__VXDKERNEL__)
NvBool portMemExSafeForPagedAlloc(void)
{
    return VideoPortGetCurrentIrql() <= 1 ? NV_TRUE : NV_FALSE; /* APC_LEVEL */
}

NvBool portMemExSafeForNonPagedAlloc(void)
{
    return VideoPortGetCurrentIrql() <= 2 ? NV_TRUE : NV_FALSE; /* DISPATCH_LEVEL */
}

NvBool portSyncExSafeToSleep(void)
{
    return VideoPortGetCurrentIrql() <= 1 ? NV_TRUE : NV_FALSE; /* APC_LEVEL */
}

NvBool portSyncExSafeToWake(void)
{
    return VideoPortGetCurrentIrql() <= 2 ? NV_TRUE : NV_FALSE; /* DISPATCH_LEVEL */
}

NV_STATUS portSyncMutexInitialize(PORT_MUTEX *mutex)
{
    if (!mutex)
        return NV_ERR_INVALID_POINTER;
    nvx_rm_set(mutex, 0, sizeof(*mutex));
    KeInitializeMutex(&mutex->Object, 0);
    return NV_OK;
}

PORT_MUTEX *portSyncMutexCreate(PORT_MEM_ALLOCATOR *allocator)
{
    PORT_MUTEX *mutex;
    if (!allocator)
        return NULL;
    mutex = (PORT_MUTEX *)PORT_ALLOC(allocator, sizeof(*mutex));
    if (!mutex)
        return NULL;
    if (portSyncMutexInitialize(mutex) != NV_OK) {
        PORT_FREE(allocator, mutex);
        return NULL;
    }
    mutex->Allocator = allocator;
    mutex->Created = NV_TRUE;
    return mutex;
}

void portSyncMutexDestroy(PORT_MUTEX *mutex)
{
    PORT_MEM_ALLOCATOR *allocator;
    if (!mutex)
        return;
    allocator = mutex->Created ? mutex->Allocator : NULL;
    nvx_rm_set(mutex, 0, sizeof(*mutex));
    if (allocator)
        PORT_FREE(allocator, mutex);
}

void portSyncMutexAcquire(PORT_MUTEX *mutex)
{
    LONG status;
    if (!mutex) {
        nvx_rm_assert(__FILE__, __LINE__);
        return;
    }
    status = KeWaitForSingleObject(&mutex->Object, 0, 0, FALSE, NULL);
    if (status != 0)
        nvx_rm_assert(__FILE__, __LINE__);
}

NvBool portSyncMutexAcquireConditional(PORT_MUTEX *mutex)
{
    LARGE_INTEGER immediate;
    if (!mutex)
        return NV_FALSE;
    immediate.QuadPart = 0;
    return KeWaitForSingleObject(&mutex->Object, 0, 0, FALSE, &immediate) == 0 ?
        NV_TRUE : NV_FALSE;
}

void portSyncMutexRelease(PORT_MUTEX *mutex)
{
    if (!mutex || KeReleaseMutex(&mutex->Object, FALSE) < 0)
        nvx_rm_assert(__FILE__, __LINE__);
}

NV_STATUS portSyncSemaphoreInitialize(PORT_SEMAPHORE *semaphore,
                                       NvU32 startValue)
{
    if (!semaphore)
        return NV_ERR_INVALID_POINTER;
    if (startValue > 0x7fffffffU)
        return NV_ERR_INVALID_ARGUMENT;
    nvx_rm_set(semaphore, 0, sizeof(*semaphore));
    KeInitializeSemaphore(&semaphore->Object, (LONG)startValue, 0x7fffffffL);
    return NV_OK;
}

PORT_SEMAPHORE *portSyncSemaphoreCreate(PORT_MEM_ALLOCATOR *allocator,
                                        NvU32 startValue)
{
    PORT_SEMAPHORE *semaphore;
    if (!allocator)
        return NULL;
    semaphore = (PORT_SEMAPHORE *)PORT_ALLOC(allocator, sizeof(*semaphore));
    if (!semaphore)
        return NULL;
    if (portSyncSemaphoreInitialize(semaphore, startValue) != NV_OK) {
        PORT_FREE(allocator, semaphore);
        return NULL;
    }
    semaphore->Allocator = allocator;
    semaphore->Created = NV_TRUE;
    return semaphore;
}

void portSyncSemaphoreDestroy(PORT_SEMAPHORE *semaphore)
{
    PORT_MEM_ALLOCATOR *allocator;
    if (!semaphore)
        return;
    allocator = semaphore->Created ? semaphore->Allocator : NULL;
    nvx_rm_set(semaphore, 0, sizeof(*semaphore));
    if (allocator)
        PORT_FREE(allocator, semaphore);
}

void portSyncSemaphoreAcquire(PORT_SEMAPHORE *semaphore)
{
    if (!semaphore ||
        KeWaitForSingleObject(&semaphore->Object, 0, 0, FALSE, NULL) != 0)
        nvx_rm_assert(__FILE__, __LINE__);
}

NvBool portSyncSemaphoreAcquireConditional(PORT_SEMAPHORE *semaphore)
{
    LARGE_INTEGER immediate;
    if (!semaphore)
        return NV_FALSE;
    immediate.QuadPart = 0;
    return KeWaitForSingleObject(&semaphore->Object, 0, 0, FALSE,
                                 &immediate) == 0 ? NV_TRUE : NV_FALSE;
}

void portSyncSemaphoreRelease(PORT_SEMAPHORE *semaphore)
{
    if (!semaphore ||
        KeReleaseSemaphore(&semaphore->Object, 0, 1, FALSE) < 0)
        nvx_rm_assert(__FILE__, __LINE__);
}
#endif

#if defined(__VXDKERNEL__) && !defined(NVX_OPENRM_USE_UPSTREAM_MEMTRACK)
/* The experimental VxD path does not link NvPort memory_tracking.c. These
 * legacy container entrypoints retain its prior direct-pool behavior. */
void *portMemAllocNonPaged(NvLength bytes)
{
    return nvx_rm_alloc(bytes);
}

void portMemFree(void *pointer)
{
    nvx_rm_free(pointer);
}
#endif

void *nvx_rm_set(void *pointer, NvU8 value, NvLength bytes)
{
    volatile NvU8 *out = (volatile NvU8 *)pointer;
    NvLength i;
    if (!out)
        return NULL;
    for (i = 0; i < bytes; ++i)
        out[i] = value;
    return pointer;
}

void *portMemSet(void *pointer, NvU8 value, NvLength bytes)
{
    return nvx_rm_set(pointer, value, bytes);
}

void portSyncInitialize(void)
{
    portSyncRwLockSize = sizeof(PORT_RWLOCK);
}

void portSyncShutdown(void)
{
}

/* The native NT backend is built only for XP. Win98 has its own VMM backend. */
#if !defined(__VXDKERNEL__)
NV_STATUS portSyncRwLockInitialize(PORT_RWLOCK *lock)
{
    if (!lock)
        return NV_ERR_INVALID_POINTER;
    lock->pAllocator = NULL;
    lock->rwlock = NvxNtRwLockCreate();
    return lock->rwlock ? NV_OK : NV_ERR_NO_MEMORY;
}

PORT_RWLOCK *portSyncRwLockCreate(PORT_MEM_ALLOCATOR *allocator)
{
    PORT_RWLOCK *lock;
    if (!allocator)
        return NULL;
    lock = PORT_ALLOC(allocator, sizeof(*lock));
    if (!lock)
        return NULL;
    if (portSyncRwLockInitialize(lock) != NV_OK) {
        PORT_FREE(allocator, lock);
        return NULL;
    }
    lock->pAllocator = allocator;
    return lock;
}

void portSyncRwLockDestroy(PORT_RWLOCK *lock)
{
    PORT_MEM_ALLOCATOR *allocator;
    if (!lock)
        return;
    allocator = lock->pAllocator;
    NvxNtRwLockDestroy(lock->rwlock);
    lock->rwlock = NULL;
    if (allocator)
        PORT_FREE(allocator, lock);
}

void portSyncRwLockAcquireRead(PORT_RWLOCK *lock)
{
    if (!lock || !NvxNtRwLockAcquire(lock->rwlock, 0, 1))
        nvx_rm_assert(__FILE__, __LINE__);
}

NvBool portSyncRwLockAcquireReadConditional(PORT_RWLOCK *lock)
{
    return lock && NvxNtRwLockAcquire(lock->rwlock, 0, 0);
}

void portSyncRwLockAcquireWrite(PORT_RWLOCK *lock)
{
    if (!lock || !NvxNtRwLockAcquire(lock->rwlock, 1, 1))
        nvx_rm_assert(__FILE__, __LINE__);
}

NvBool portSyncRwLockAcquireWriteConditional(PORT_RWLOCK *lock)
{
    return lock && NvxNtRwLockAcquire(lock->rwlock, 1, 0);
}

void portSyncRwLockReleaseRead(PORT_RWLOCK *lock)
{
    NvxNtRwLockRelease(lock->rwlock);
}

void portSyncRwLockReleaseWrite(PORT_RWLOCK *lock)
{
    NvxNtRwLockRelease(lock->rwlock);
}

NvU64 portThreadGetCurrentThreadId(void)
{
    return (NvU64)(NvUPtr)PsGetCurrentThreadId();
}

NvU64 portSyncExDisablePreemption(void)
{
    return NvxNtDisablePreemption();
}

void portSyncExRestorePreemption(NvU64 state)
{
    NvxNtRestorePreemption((unsigned char)state);
}

#endif

NV_STATUS portSyncSpinlockInitialize(PORT_SPINLOCK *spinlock)
{
    if (!spinlock)
        return NV_ERR_INVALID_POINTER;
#if defined(__VXDKERNEL__) && !defined(NVX_OPENRM_OS_WIN98)
    nvx_rm_assert(__FILE__, __LINE__);
    return NV_ERR_NOT_SUPPORTED;
#else
    nvx_rm_set(spinlock, 0, sizeof(*spinlock));
    spinlock->Owner = InterlockedCompareExchangePointer(&g_nvxRmPoolOwner,
                                                        NULL, NULL);
    if (!spinlock->Owner || VideoPortCreateSpinLock(spinlock->Owner,
                                                   &spinlock->Lock) != NO_ERROR) {
        nvx_rm_set(spinlock, 0, sizeof(*spinlock));
        return NV_ERR_OPERATING_SYSTEM;
    }
    return NV_OK;
#endif
}

PORT_SPINLOCK *portSyncSpinlockCreate(PORT_MEM_ALLOCATOR *allocator)
{
    PORT_SPINLOCK *spinlock;
    if (!allocator)
        return NULL;
#if defined(NVX_NT31)
    LogStr("NVX [NT31-SPIN]: allocation begin.\n");
#endif
    spinlock = (PORT_SPINLOCK *)PORT_ALLOC(allocator, sizeof(*spinlock));
#if defined(NVX_NT31)
    LogStr("NVX [NT31-SPIN]: allocation returned.\n");
#endif
    if (!spinlock)
        return NULL;
#if defined(NVX_NT31)
    LogStr("NVX [NT31-SPIN]: initialize begin.\n");
#endif
    if (portSyncSpinlockInitialize(spinlock) != NV_OK) {
#if defined(NVX_NT31)
        LogStr("NVX [NT31-SPIN]: initialize failed.\n");
#endif
        PORT_FREE(allocator, spinlock);
        return NULL;
    }
#if defined(NVX_NT31)
    LogStr("NVX [NT31-SPIN]: initialize returned.\n");
#endif
    spinlock->Created = 1;
    spinlock->Allocator = allocator;
    return spinlock;
}

void portSyncSpinlockDestroy(PORT_SPINLOCK *spinlock)
{
    PORT_MEM_ALLOCATOR *allocator;
    if (!spinlock)
        return;
    allocator = spinlock->Created ? spinlock->Allocator : NULL;
#if !defined(__VXDKERNEL__) || defined(NVX_OPENRM_OS_WIN98)
    if (spinlock->Lock && spinlock->Owner)
        VideoPortDeleteSpinLock(spinlock->Owner, spinlock->Lock);
#endif
    nvx_rm_set(spinlock, 0, sizeof(*spinlock));
    if (allocator)
        PORT_FREE(allocator, spinlock);
}

void portSyncSpinlockAcquire(PORT_SPINLOCK *spinlock)
{
    if (!spinlock) {
        nvx_rm_assert(__FILE__, __LINE__);
        return;
    }
#if defined(__VXDKERNEL__) && !defined(NVX_OPENRM_OS_WIN98)
    nvx_rm_assert(__FILE__, __LINE__);
#else
    {
        VideoPortAcquireSpinLock(spinlock->Owner, spinlock->Lock,
                                 &spinlock->OldIrql);
    }
#endif
}

void portSyncSpinlockRelease(PORT_SPINLOCK *spinlock)
{
    if (!spinlock) {
        nvx_rm_assert(__FILE__, __LINE__);
        return;
    }
#if defined(__VXDKERNEL__) && !defined(NVX_OPENRM_OS_WIN98)
    nvx_rm_assert(__FILE__, __LINE__);
#else
    VideoPortReleaseSpinLock(spinlock->Owner, spinlock->Lock,
                             spinlock->OldIrql);
#endif
}

void nvx_rm_assert(const char *file, unsigned line)
{
    VideoPortDebugPrint(Error, "NVX OpenRM assertion: %s:%u\n",
                        file ? file : "?", line);
}

/* The XP display miniport has no platform-neutral IMC BAR descriptor service.
 * NvPort currently leaves the init state false, so shutdown never calls this;
 * keep the unsupported boundary explicit if another caller requests it. */
NV_STATUS portCpuExFreeImcBarDesc(PORT_CPU_BAR_DESC *descriptor)
{
    (void)descriptor;
    return NV_ERR_NOT_SUPPORTED;
}

#if !defined(NVX_OPENRM_HOSTED) && !defined(__VXDKERNEL__)
/* Linux OS-interface entrypoints reuse the XP NvPort implementation. */
NV_STATUS NV_API_CALL os_alloc_mutex(void **mutex)
{
    if (!mutex)
        return NV_ERR_INVALID_ARGUMENT;
    *mutex = portSyncMutexCreate(portMemAllocatorGetGlobalNonPaged());
    return *mutex ? NV_OK : NV_ERR_NO_MEMORY;
}
void NV_API_CALL os_free_mutex(void *mutex)
{
    portSyncMutexDestroy(mutex);
}
NV_STATUS NV_API_CALL os_acquire_mutex(void *mutex)
{
    if (!mutex || !portSyncExSafeToSleep())
        return NV_ERR_INVALID_STATE;
    return KeWaitForSingleObject(&((PORT_MUTEX *)mutex)->Object, 0, 0,
                                 FALSE, NULL) == 0 ? NV_OK : NV_ERR_OPERATING_SYSTEM;
}
NV_STATUS NV_API_CALL os_cond_acquire_mutex(void *mutex)
{
    return portSyncMutexAcquireConditional(mutex) ? NV_OK : NV_ERR_TIMEOUT;
}
void NV_API_CALL os_release_mutex(void *mutex)
{
    portSyncMutexRelease(mutex);
}
void *NV_API_CALL os_alloc_semaphore(NvU32 count)
{
    return portSyncSemaphoreCreate(portMemAllocatorGetGlobalNonPaged(), count);
}
void NV_API_CALL os_free_semaphore(void *semaphore)
{
    portSyncSemaphoreDestroy(semaphore);
}
NV_STATUS NV_API_CALL os_acquire_semaphore(void *semaphore)
{
    if (!semaphore || !portSyncExSafeToSleep())
        return NV_ERR_INVALID_STATE;
    return KeWaitForSingleObject(&((PORT_SEMAPHORE *)semaphore)->Object,
                                 0, 0, FALSE, NULL) == 0 ?
           NV_OK : NV_ERR_OPERATING_SYSTEM;
}
NV_STATUS NV_API_CALL os_cond_acquire_semaphore(void *semaphore)
{
    return portSyncSemaphoreAcquireConditional(semaphore) ? NV_OK : NV_ERR_TIMEOUT;
}
NV_STATUS NV_API_CALL os_release_semaphore(void *semaphore)
{
    if (!semaphore)
        return NV_ERR_INVALID_ARGUMENT;
    return KeReleaseSemaphore(&((PORT_SEMAPHORE *)semaphore)->Object,
                              0, 1, FALSE) >= 0 ? NV_OK : NV_ERR_OPERATING_SYSTEM;
}
void *NV_API_CALL os_alloc_rwlock(void) { return NvxNtRwLockCreate(); }
void NV_API_CALL os_free_rwlock(void *lock) { NvxNtRwLockDestroy(lock); }
NV_STATUS NV_API_CALL os_acquire_rwlock_read(void *lock)
{ return NvxNtRwLockAcquire(lock, 0, 1) ? NV_OK : NV_ERR_INVALID_STATE; }
NV_STATUS NV_API_CALL os_acquire_rwlock_write(void *lock)
{ return NvxNtRwLockAcquire(lock, 1, 1) ? NV_OK : NV_ERR_INVALID_STATE; }
NV_STATUS NV_API_CALL os_cond_acquire_rwlock_read(void *lock)
{ return NvxNtRwLockAcquire(lock, 0, 0) ? NV_OK : NV_ERR_TIMEOUT; }
NV_STATUS NV_API_CALL os_cond_acquire_rwlock_write(void *lock)
{ return NvxNtRwLockAcquire(lock, 1, 0) ? NV_OK : NV_ERR_TIMEOUT; }
void NV_API_CALL os_release_rwlock_read(void *lock) { NvxNtRwLockRelease(lock); }
void NV_API_CALL os_release_rwlock_write(void *lock) { NvxNtRwLockRelease(lock); }
NV_STATUS NV_API_CALL os_get_current_thread(NvU64 *thread)
{
    if (!thread)
        return NV_ERR_INVALID_ARGUMENT;
    *thread = portThreadGetCurrentThreadId();
    return NV_OK;
}
NvBool NV_API_CALL os_semaphore_may_sleep(void) { return portSyncExSafeToSleep(); }
#endif

#if defined(NVX_OPENRM_OS_WIN98)
NV_STATUS NV_API_CALL os_get_current_thread(NvU64 *thread)
{
    if (!thread)
        return NV_ERR_INVALID_ARGUMENT;
    *thread = portThreadGetCurrentThreadId();
    return NV_OK;
}
#endif

#if !defined(NVX_OPENRM_HOSTED)
extern int __cdecl _vsnprintf(char *, size_t, const char *, va_list);
NvS32 NV_API_CALL os_vsnprintf(char *buffer, NvU32 bytes,
                               const char *format, va_list args)
{
    int result;
    if (!buffer || !bytes || !format)
        return -1;
    result = _vsnprintf(buffer, bytes, format, args);
    buffer[bytes - 1] = 0;
    return result;
}
NvS32 NV_API_CALL os_snprintf(char *buffer, NvU32 bytes,
                              const char *format, ...)
{
    va_list args;
    NvS32 result;
    va_start(args, format);
    result = os_vsnprintf(buffer, bytes, format, args);
    va_end(args);
    return result;
}
int NV_API_CALL nv_printf(NvU32 level, const char *format, ...)
{
    char buffer[768];
    va_list args;
    int result;
    va_start(args, format);
    result = os_vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    VideoPortDebugPrint(level >= NV_DBG_WARNINGS ? 0 : 1, "%s", buffer);
    return result;
}
#endif

#if !defined(NVX_OPENRM_HOSTED)
void NvxPortDbgPrintString(const char *str, NvLength length)
{
    if (str && length)
        VideoPortDebugPrint(Info, "%.*s", (int)length, str);
}

void NvxPortDbgPrintf(int level, const char *format, ...)
{
    char buffer[768];
    va_list args;

    if (!format)
        return;
    va_start(args, format);
    (void)os_vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    VideoPortDebugPrint((VIDEO_DEBUG_LEVEL)level, "%s", buffer);
}

void NvxPortDbgDeviceVPrintf(void *device, int level, const char *format,
                             va_list args)
{
    char buffer[768];

    (void)device;
    if (!format)
        return;
    (void)os_vsnprintf(buffer, sizeof(buffer), format, args);
    VideoPortDebugPrint(level >= PORT_LOG_LEVEL_WARNING ? 0 : 1, "%s", buffer);
    if (g_NvxGspLogToSerial)
        LogStr(buffer);
}

/* 620 nvport additions. Interrupt context follows the upstream Unix
 * backend (util_unix_kernel_os.c: os_is_isr). The thread-priority pair is
 * only used by rmapiDxgkrnlNudge's PDB_PROP_SYS_DXGKRNL_NUDGE_BUG_5785851_WAR,
 * which NVX never sets; keep it side-effect free and import-neutral. */
NvBool portUtilIsInterruptContext(void)
{
    return os_is_isr();
}
NvU64 portThreadExGetPriority(NvU64 threadId)
{
    (void)threadId;
    return 0;
}
void portThreadExSetPriority(NvU64 threadId, NvU64 priority)
{
    (void)threadId;
    (void)priority;
}
#else /* NVX_OPENRM_HOSTED: host unit tests, libc formatting */
#include <stdio.h>
void NvxPortDbgPrintString(const char *str, NvLength length)
{
    if (str && length)
        (void)fwrite(str, 1, (size_t)length, stderr);
}
void NvxPortDbgPrintf(int level, const char *format, ...)
{
    va_list args;
    (void)level;
    if (!format)
        return;
    va_start(args, format);
    (void)vfprintf(stderr, format, args);
    va_end(args);
}
void NvxPortDbgDeviceVPrintf(void *device, int level, const char *format,
                             va_list args)
{
    (void)device;
    (void)level;
    if (format)
        (void)vfprintf(stderr, format, args);
}
#endif /* !NVX_OPENRM_HOSTED */
