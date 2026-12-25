#ifndef NVX_WINSYS_H
#define NVX_WINSYS_H

#include <stdint.h>

#include "../../../src_driver/nvx_3d_abi.h"
#include "../../../src_driver/include/nvx_openrm_rmapi_abi.h"

#define NVX_WINSYS_BATCH_PUSH_SLOTS 2048U

typedef int (*NVX_WINSYS_ESCAPE)(void *opaque, uint32_t escape,
                                 uint32_t input_bytes, const void *input,
                                 uint32_t output_bytes, void *output);

typedef struct NVX_WINSYS_DEVICE {
   NVX_WINSYS_ESCAPE escape;
   void *opaque;
   void (*release_transport)(void *opaque);
   NVX_3D_QUERY_CAPS caps;
   uint64_t ClientToken;
   uint32_t OpenRmClientHandle;
   uint32_t OpenRmDeviceHandle;
   uint32_t OpenRmSubdeviceHandle;
   uint32_t OpenRmVaSpaceHandle;
   uint32_t OpenRmGraphUnits;
   uint32_t OpenRmReady;
   uint64_t NextAllocationToken;
   uint64_t NextRequestToken;
   uint32_t NouveauChannelHandle;
   uint32_t NouveauGraphicsObjectHandle;
   uint32_t NouveauComputeObjectHandle;
   uint32_t NouveauUserdOffset;
   uint32_t NouveauUserdAperture;
   uint32_t NouveauUserdAttribute;
   uint32_t NouveauGpfifoEntries;
   NVX_3D_ALLOC_BUFFER NouveauBatchPushBuffer[NVX_WINSYS_BATCH_PUSH_SLOTS];
   uint64_t NouveauBatchLastFence[NVX_WINSYS_BATCH_PUSH_SLOTS];
   uint32_t NouveauBatchPushIndex;
   NVX_3D_NVC0_OBJECT_BINDING NouveauObjectBindings[5];
   uint32_t NouveauObjectBindingCount;
   uint64_t CompletedFence;
   uint32_t InitFailure;
   int32_t InitFailureEscapeResult;
   uint32_t InitFailureOutputSize;
   uint32_t InitFailureOutputOperation;
   uint32_t InitFailureOutputApiBytes;
   uint32_t InitFailureOutputReserved;
} NVX_WINSYS_DEVICE;

enum {
   NVX_WINSYS_INIT_OK = 0,
   NVX_WINSYS_INIT_BAD_ARGUMENT = 1,
   NVX_WINSYS_INIT_QUERY_CAPS_CALL = 2,
   NVX_WINSYS_INIT_QUERY_CAPS_ABI = 3,
   NVX_WINSYS_INIT_RM_CLIENT = 10,
   NVX_WINSYS_INIT_RM_DEVICE = 11,
   NVX_WINSYS_INIT_RM_VASPACE = 12,
   NVX_WINSYS_INIT_RM_SUBDEVICE = 13,
   NVX_WINSYS_INIT_RM_GRAPHICS_CLASS = 14,
   NVX_WINSYS_INIT_RM_TOPOLOGY = 15,
   NVX_WINSYS_INIT_RM_SESSION_OPEN = 20,
   NVX_WINSYS_INIT_RM_SESSION_BIND = 21,
   NVX_WINSYS_INIT_LEGACY_CAPS = 30,
   NVX_WINSYS_INIT_HDC_MISSING = 40,
   NVX_WINSYS_INIT_HDC_MONITOR = 41,
   NVX_WINSYS_INIT_HDC_CREATE = 42
};

int NvxWinsysInit(NVX_WINSYS_DEVICE *device, NVX_WINSYS_ESCAPE escape,
                  void *opaque);
int NvxWinsysEscape(NVX_WINSYS_DEVICE *device, uint32_t escape,
                    uint32_t input_bytes, const void *input,
                    uint32_t output_bytes, void *output);
int NvxWinsysCloseClient(NVX_WINSYS_DEVICE *device);
int NvxWinsysCloseOpenRmClient(NVX_WINSYS_DEVICE *device);
int NvxWinsysOpenRmAllocMemory(NVX_WINSYS_DEVICE *device, uint32_t parent,
                               uint32_t class_id, uint32_t flags,
                               uint64_t bytes,
                               uint32_t *handle, uint64_t *address,
                               uint64_t *actual_limit);
int NvxWinsysOpenRmAllocVirtual(NVX_WINSYS_DEVICE *device, uint64_t bytes,
                                uint32_t *handle, uint64_t *actual_limit);
int NvxWinsysOpenRmMapMemory(NVX_WINSYS_DEVICE *device, uint32_t memory,
                             uint64_t offset, uint64_t length, uint32_t flags,
                             uint64_t *linear_address);
int NvxWinsysOpenRmUnmapMemory(NVX_WINSYS_DEVICE *device, uint32_t memory,
                               uint64_t linear_address, uint32_t flags);
int NvxWinsysOpenRmMapMemoryDma(NVX_WINSYS_DEVICE *device, uint32_t object,
                                uint32_t dma_object, uint64_t offset,
                                uint64_t length, uint32_t flags,
                                uint64_t *gpu_address);
/* RmAlloc (NVOS21) of any class under the client, with class parameters. */
int NvxWinsysOpenRmAllocObject(NVX_WINSYS_DEVICE *device, uint32_t parent,
                               uint32_t class_id, void *parameters,
                               uint32_t parameter_bytes, uint32_t *handle);
/* MapMemoryDma at a caller-chosen GPU VA (DMA_OFFSET_FIXED added to flags). */
int NvxWinsysOpenRmMapMemoryDmaAt(NVX_WINSYS_DEVICE *device, uint32_t object,
                                  uint32_t dma_object, uint64_t offset,
                                  uint64_t length, uint32_t flags,
                                  uint64_t gpu_address);
int NvxWinsysOpenRmUnmapMemoryDma(NVX_WINSYS_DEVICE *device, uint32_t object,
                                  uint32_t dma_object, uint64_t gpu_address,
                                  uint32_t flags);
int NvxWinsysOpenRmFreeObject(NVX_WINSYS_DEVICE *device, uint32_t parent,
                              uint32_t object);
int NvxWinsysOpenRmShareScanout(NVX_WINSYS_DEVICE *device, uint32_t slot,
                                uint32_t *memory, uint64_t *bytes);
int NvxWinsysOpenNouveauChannel(NVX_WINSYS_DEVICE *device);
int NvxWinsysCloseNouveauChannel(NVX_WINSYS_DEVICE *device);
uint64_t NvxWinsysNextRequestToken(NVX_WINSYS_DEVICE *device);
int NvxWinsysAllocBuffer(NVX_WINSYS_DEVICE *device,
                         const NVX_3D_ALLOC_BUFFER *request,
                         NVX_3D_ALLOC_BUFFER *result);
int NvxWinsysFreeBuffer(NVX_WINSYS_DEVICE *device, uint64_t buffer_id);
void *NvxWinsysMapBuffer(NVX_WINSYS_DEVICE *device, uint64_t buffer_id);
int NvxWinsysUploadBuffer(NVX_WINSYS_DEVICE *device, uint64_t buffer_id,
                          uint32_t allocated_bytes, uint32_t offset,
                          const void *data, uint32_t bytes);
/* Upload one packed set of disjoint dirty spans in a single escape. */
int NvxWinsysUploadSpans(NVX_WINSYS_DEVICE *device,
                         const NVX_3D_UPLOAD_SPANS *request,
                         uint32_t allocated_bytes);
int NvxWinsysDownloadBuffer(NVX_WINSYS_DEVICE *device, uint64_t buffer_id,
                            uint32_t allocated_bytes, uint32_t offset,
                            void *data, uint32_t bytes);
int NvxWinsysWaitFence(NVX_WINSYS_DEVICE *device, uint64_t fence_value,
                       uint32_t timeout_ms);
int NvxWinsysValidateBatch(NVX_WINSYS_DEVICE *device,
                           const void *batch, uint32_t batch_bytes);
int NvxWinsysSubmitBatch(NVX_WINSYS_DEVICE *device,
                         void *batch, uint32_t batch_bytes,
                         uint32_t batch_capacity,
                         uint64_t *fence_value);

/* NVK-style raw submit (NVX_3D_FEATURE_NVK_EXEC): pushbuffer segments already
 * live in the client's GPU VA space. `addr`/`size_B`/`flags` mirror NVK's
 * struct nvkmd_ctx_exec (flags: bit0 incomplete, bit1 no_prefetch). All
 * entries are appended to the client's channel in one kernel call, which
 * returns a fence value usable with NvxWinsysNvkWait(). `channel` is accepted
 * for the nvkmd ctx API but unused: the miniport owns one channel per client
 * token. Returns 1 on success. */
struct nvx_nvk_exec_entry {
   uint64_t addr;
   uint32_t size_B;
   uint32_t flags;
};

int NvxWinsysNvkExec(NVX_WINSYS_DEVICE *device, uint32_t channel,
                     uint32_t count, const struct nvx_nvk_exec_entry *entries,
                     uint64_t *fence_out);
int NvxWinsysNvkWait(NVX_WINSYS_DEVICE *device, uint32_t channel,
                     uint64_t fence, uint32_t timeout_ms);
/* Register an RM memory object of this session as a linear GART BO (see
 * NVX_ESCAPE_3D_IMPORT_RM); free it with NvxWinsysFreeBuffer(). */
int NvxWinsysImportRm(NVX_WINSYS_DEVICE *device, uint32_t rm_memory,
                      uint64_t bytes, uint64_t gpu_va, uint64_t *buffer_id);

#endif
