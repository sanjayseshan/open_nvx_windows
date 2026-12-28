#ifndef NVX_MDL_H
#define NVX_MDL_H

/* Opaque MDL backing helpers. The implementation includes the WDM DDK
 * separately because miniport.h intentionally exposes a curated VideoPort
 * surface and conflicts with the full WDM header. */
/* failureStage is zero on success; nonzero values identify the allocator's
 * failed step and are emitted by the miniport's allocation diagnostic. */
int NvxMdlAllocateGartBacking(unsigned long bytes, void **mdl,
                              void **systemVirtual, void **pfnArray,
                              unsigned long *failureStage);
void NvxMdlFreeGartBacking(void *mdl, void *systemVirtual);
/* OpenRM system-memory backing. cacheType is a WDM MEMORY_CACHING_TYPE.
 * Returned handles are opaque: large already-mapped backing uses a private
 * PFN vector, not an MDL. It supports kernel access through the original
 * mapping; NvxMdlMapRmBacking rejects user aliases for this backing. */
int NvxMdlAllocateRmBacking(unsigned long bytes, unsigned long long maxAddress,
                            int contiguous, unsigned long cacheType,
                            void **mdl, void **contiguousVirtual,
                            void **pfnArray);
int NvxMdlAllocateRmDmaBacking(void *owner, void *dmaAdapter,
                               unsigned long bytes, unsigned long cacheType,
                               void **mdl, void **commonVirtual,
                               unsigned long long *logicalAddress,
                               void **pfnArray);
void NvxMdlFreeRmDmaBacking(void *owner, void *dmaAdapter, void *mdl,
                            void *commonVirtual, unsigned long bytes,
                            unsigned long long logicalAddress,
                            unsigned long cacheType);
void NvxMdlFreeRmBacking(void *mdl, void *contiguousVirtual,
                         unsigned long bytes, int contiguous,
                         unsigned long cacheType);
void *NvxMdlMapRmBacking(void *mdl, int userMode,
                         unsigned long cacheType);
void NvxMdlUnmapRmBacking(void *mdl, void *address, int userMode,
                          int contiguous);
void *NvxMdlMapUser(void *mdl);
void NvxMdlUnmapUser(void *mdl, void *userVirtual);
void *NvxMdlMapKernelRangeUser(void *kernelVa, unsigned long bytes,
                               void **mdlOut);
void NvxMdlReleaseKernelRangeUser(void *mdl, void *userVirtual);
void NvxMdlAbandonKernelRangeUser(void *mdl, void *userVirtual);
void NvxMdlInstallExitTracking(void);
int NvxMdlProcessHasExited(void *process);
#if defined(_M_ARM) || defined(_M_ARM64) || defined(_ARM_) || defined(_ARM64_)
void NvxMdlFlushGartBacking(void *mdl, int deviceWrites);
#else
/* KeFlushIoBuffers is a no-op for the driver's supported x86/x64 targets.
 * Inline that fact so the per-submit BO loop does not make one empty call per
 * reference. */
static __inline void NvxMdlFlushGartBacking(void *mdl, int deviceWrites)
{
    (void)mdl;
    (void)deviceWrites;
}
#endif

/* Native synchronization kept beside the WDM-backed allocation boundary. */
void *NvxNtRwLockCreate(void);
void NvxNtRwLockDestroy(void *lock);
int NvxNtRwLockAcquire(void *lock, int exclusive, int wait);
void NvxNtRwLockRelease(void *lock);
unsigned char NvxNtDisablePreemption(void);
void NvxNtRestorePreemption(unsigned char irql);

#if defined(__i386__) && !defined(NVX_OPENRM_OS_WIN98)
int NvxNoteHomeStack(unsigned long esp);
void NvxForgetHomeStack(int slot);
#endif

#endif
