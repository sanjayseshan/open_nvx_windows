#include "nvx_winsys.h"

/* Fence values exposed by the NVX ABI are 32-bit. Reserve UINT64_MAX as a
 * local marker for a staging BO whose submission failed ambiguously: the
 * kernel may have queued it before a later fence wait timed out. */
#define NVX_WINSYS_FENCE_QUARANTINED UINT64_MAX
#include "nvx_nouveau_bo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(NVX_XP_WIN32_SHIMS) && defined(NVX_ENABLE_PERF_PROFILE)
extern uint64_t nvx_wgl_present_timer(void);
extern uint32_t nvx_wgl_present_elapsed_us(uint64_t start);
extern void NvxWglRecordNouveauWinsysProfile(uint32_t total_us,
                                             uint32_t ring_wait_us,
                                             uint32_t escape_us);
extern void NvxWglRecordNouveauFenceWaitProfile(uint32_t timeout_ms,
                                                uint32_t elapsed_us,
                                                uint32_t completed,
                                                uint32_t cached);
#define NVX_PROFILE_TIMER() nvx_wgl_present_timer()
#define NVX_PROFILE_ELAPSED(start) nvx_wgl_present_elapsed_us(start)
#define NVX_RECORD_WINSYS_PROFILE(total, wait, escape) \
   NvxWglRecordNouveauWinsysProfile(total, wait, escape)
#define NVX_RECORD_FENCE_WAIT(timeout, elapsed, completed, cached) \
   NvxWglRecordNouveauFenceWaitProfile(timeout, elapsed, completed, cached)
#else
#define NVX_PROFILE_TIMER() 0U
#define NVX_PROFILE_ELAPSED(start) ((void)(start), 0U)
#define NVX_RECORD_WINSYS_PROFILE(total, wait, escape) \
   ((void)(total), (void)(wait), (void)(escape))
#define NVX_RECORD_FENCE_WAIT(timeout, elapsed, completed, cached) \
   ((void)(timeout), (void)(elapsed), (void)(completed), (void)(cached))
#endif

/* NVX_WINSYS_DEVICE values are copied into the xf86drm registry and the
 * WGL Nouveau adapter. The kernel scopes AllocationToken by ClientToken, so
 * a counter stored in each copy can collide for different BO requests. */
static volatile uint32_t nvx_global_allocation_token;
static volatile uint32_t nvx_openrm_duplicate_handle;

#if defined(NVX_XP_WIN32_SHIMS) && \
    (defined(_WIN32) || defined(_WIN64))
void NvxWglRecordNouveauPushbufItem(uint32_t kind, uint32_t index,
                                   uint32_t a, uint32_t b, uint32_t c,
                                   uint32_t d, uint32_t e, uint32_t f);
static volatile uint32_t nvx_alloc_failure_trace_count;
static void
nvx_winsys_trace_alloc_failure(uint32_t stage,
                               const NVX_3D_ALLOC_BUFFER *request,
                               const NVX_3D_ALLOC_BUFFER *output)
{
   if (__sync_add_and_fetch(&nvx_alloc_failure_trace_count, 1U) > 32U)
      return;
   NvxWglRecordNouveauPushbufItem(24U, stage,
      request ? request->Usage : 0U,
      request ? request->Bytes : 0U,
      request ? request->Alignment : 0U,
      output ? output->BufferId : 0U,
      output ? (uint32_t)output->GpuVa : 0U,
      output ? output->Version : 0U);
}
#endif

static int
nvx_winsys_ready(const NVX_WINSYS_DEVICE *device)
{
   return device && device->escape && device->opaque;
}

typedef struct NVX_OPENRM_NVO21 {
   uint32_t hRoot, hObjectParent, hObjectNew;
   int32_t hClass;
   uint64_t pAllocParms;
   uint32_t paramsSize;
   int32_t status;
} NVX_OPENRM_NVO21;

typedef struct NVX_OPENRM_NVO00 {
   uint32_t hRoot, hObjectParent, hObjectOld;
   int32_t status;
} NVX_OPENRM_NVO00;

typedef struct NVX_OPENRM_NVO55 {
   uint32_t hClient, hParent, hObject;
   uint32_t hClientSrc, hObjectSrc, flags, status;
} NVX_OPENRM_NVO55;

typedef struct NVX_OPENRM_NVO02 {
   uint32_t hRoot, hObjectParent, hObjectNew;
   int32_t hClass;
   uint32_t flags;
   uint64_t pMemory;
   uint64_t limit;
   int32_t status;
} NVX_OPENRM_NVO02;

typedef struct __attribute__((aligned(8))) NVX_OPENRM_NVO46 {
   uint32_t hClient, hDevice, hDma, hMemory;
   uint64_t offset, length;
   int32_t flags;
   uint64_t dmaOffset;
   int32_t status;
} NVX_OPENRM_NVO46;

typedef struct __attribute__((aligned(8))) NVX_OPENRM_NVO47 {
   uint32_t hClient, hDevice, hDma, hMemory;
   int32_t flags;
   uint64_t dmaOffset;
   int32_t status;
} NVX_OPENRM_NVO47;

typedef struct __attribute__((aligned(8))) NVX_OPENRM_NVO33 {
   uint32_t hClient, hDevice, hMemory;
   uint64_t offset, length, linearAddress;
   uint32_t status, flags;
} NVX_OPENRM_NVO33;

typedef struct __attribute__((aligned(8))) NVX_OPENRM_NVO34 {
   uint32_t hClient, hDevice, hMemory;
   uint64_t linearAddress;
   uint32_t status, flags;
} NVX_OPENRM_NVO34;

typedef struct NVX_OPENRM_NVO54 {
   uint32_t hClient, hObject;
   int32_t cmd;
   uint32_t flags;
   uint64_t params;
   uint32_t paramsSize;
   int32_t status;
} NVX_OPENRM_NVO54;

typedef struct __attribute__((aligned(8))) NVX_OPENRM_DEVICE_ALLOC {
   uint32_t deviceId, hClientShare, hTargetClient, hTargetDevice, flags;
   uint32_t alignmentPad;
   uint64_t vaSpaceSize, vaStartInternal, vaLimitInternal;
   int32_t vaMode;
} NVX_OPENRM_DEVICE_ALLOC;

/* NV_VASPACE_ALLOCATION_PARAMETERS from OpenRM 535 nvos.h. */
typedef struct __attribute__((aligned(8))) NVX_OPENRM_VASPACE_ALLOC {
   uint32_t index;
   int32_t flags;
   uint64_t vaSize;
   uint64_t vaStartInternal;
   uint64_t vaLimitInternal;
   uint32_t bigPageSize;
   uint32_t reserved;
   uint64_t vaBase;
} NVX_OPENRM_VASPACE_ALLOC;

typedef struct NVX_OPENRM_GR_QUERY {
   uint16_t queryType;
   uint8_t reserved[2];
   uint32_t status;
   union {
      struct { uint32_t gpcCount; } gpcCount;
      struct { uint32_t gpcId, tpcMask; } tpcMask;
      uint8_t padding[12];
   } data;
} NVX_OPENRM_GR_QUERY;

#define NVX_OPENRM_GR_MAX_QUERIES 96U
#define NVX_OPENRM_GR_QUERY_GPC_COUNT 1U
#define NVX_OPENRM_GR_QUERY_TPC_MASK 3U
#define NVX_OPENRM_CTRL_GR_FS_INFO 0x20803801U
#define NVX_OPENRM_CTRL_FB_GET_INFO 0x20801301U
#define NVX_OPENRM_FB_RAM_SIZE 7U

typedef struct NVX_OPENRM_GR_INFO {
   uint16_t numQueries;
   uint8_t reserved[6];
   NVX_OPENRM_GR_QUERY queries[NVX_OPENRM_GR_MAX_QUERIES];
} NVX_OPENRM_GR_INFO;

typedef struct NVX_OPENRM_FB_INFO {
   uint32_t index, data;
} NVX_OPENRM_FB_INFO;

typedef struct NVX_OPENRM_FB_INFO_PARAMS {
   uint32_t count, alignmentPad;
   uint64_t list;
} NVX_OPENRM_FB_INFO_PARAMS;

_Static_assert(sizeof(NVX_OPENRM_NVO21) == 32, "NVOS21 wire size");
_Static_assert(sizeof(NVX_OPENRM_NVO00) == 16, "NVOS00 wire size");
_Static_assert(sizeof(NVX_OPENRM_NVO02) == 48, "NVOS02 wire size");
_Static_assert(sizeof(NVX_OPENRM_NVO46) == 56, "NVOS46 wire size");
_Static_assert(sizeof(NVX_OPENRM_NVO47) == 40, "NVOS47 wire size");
_Static_assert(sizeof(NVX_OPENRM_NVO33) == 48, "NVOS33 wire size");
_Static_assert(sizeof(NVX_OPENRM_NVO34) == 32, "NVOS34 wire size");
_Static_assert(sizeof(NVX_OPENRM_NVO54) == 32, "NVOS54 wire size");
_Static_assert(sizeof(NVX_OPENRM_NVO55) == 28, "NVOS55 wire size");
_Static_assert(sizeof(NVX_OPENRM_DEVICE_ALLOC) == 56,
               "NV0080 allocation wire size");
_Static_assert(sizeof(NVX_OPENRM_VASPACE_ALLOC) == 48,
               "NV_VASPACE allocation wire size");
_Static_assert(sizeof(NVX_OPENRM_GR_QUERY) == 20,
               "OpenRM GR query wire size");
_Static_assert(sizeof(NVX_OPENRM_GR_INFO) == 1928,
               "OpenRM GR info wire size");

static int
nvx_winsys_rmapi(NVX_WINSYS_DEVICE *device, uint32_t operation,
                 void *api, uint32_t api_bytes)
{
   NVX_OPENRM_RMAPI_REQUEST input, output;
   int result;

   if (!nvx_winsys_ready(device) || !api ||
       api_bytes > sizeof(input.Api)) {
      if (device && operation == NVX_OPENRM_RMAPI_BIND_CLIENT)
         device->InitFailureEscapeResult = -2;
      return 0;
   }
   memset(&input, 0, sizeof(input));
   input.Size = sizeof(input);
   input.Operation = operation;
   input.ApiBytes = api_bytes;
   memcpy(input.Api, api, api_bytes);
   memset(&output, 0, sizeof(output));
   result = device->escape(device->opaque, NVX_ESCAPE_OPENRM_RMAPI,
                           sizeof(input), &input, sizeof(output), &output);
   if (result <= 0 || output.Size != sizeof(output) ||
       output.Operation != operation || output.ApiBytes != api_bytes ||
       output.Reserved) {
      if (operation == NVX_OPENRM_RMAPI_BIND_CLIENT) {
         device->InitFailureEscapeResult = result;
         device->InitFailureOutputSize = output.Size;
         device->InitFailureOutputOperation = output.Operation;
         device->InitFailureOutputApiBytes = output.ApiBytes;
         device->InitFailureOutputReserved = output.Reserved;
      }
      return 0;
   }
   memcpy(api, output.Api, api_bytes);
   return 1;
}

/* Status of the last failed RM allocation (NVK logs it on VA/memory failures). */
volatile uint32_t NvxWinsysLastRmAllocStatus;
volatile uint32_t NvxWinsysLastRmAllocClass;

static int
nvx_winsys_rm_alloc(NVX_WINSYS_DEVICE *device, uint32_t root,
                    uint32_t parent, uint32_t class_id,
                    void *parameters, uint32_t parameter_bytes,
                    uint32_t *handle)
{
   NVX_OPENRM_NVO21 api;
   if (!handle || parameter_bytes > 0xffffffffU ||
       (parameter_bytes && !parameters))
      return 0;
   memset(&api, 0, sizeof(api));
   api.hRoot = root;
   api.hObjectParent = parent;
   api.hClass = (int32_t)class_id;
   api.pAllocParms = (uint64_t)(uintptr_t)parameters;
   api.paramsSize = parameter_bytes;
   if (!nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_ALLOC,
                         &api, sizeof(api)) || api.status != 0 ||
       !api.hObjectNew) {
      NvxWinsysLastRmAllocClass = class_id;
      NvxWinsysLastRmAllocStatus = api.status ? api.status : 0xFFFFFFF0u;
      return 0;
   }
   *handle = api.hObjectNew;
   return 1;
}

static int
nvx_winsys_rm_free(NVX_WINSYS_DEVICE *device, uint32_t root,
                   uint32_t parent, uint32_t object)
{
   NVX_OPENRM_NVO00 api;
   if (!root || !object)
      return 0;
   memset(&api, 0, sizeof(api));
   api.hRoot = root;
   api.hObjectParent = parent;
   api.hObjectOld = object;
   return nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_FREE,
                           &api, sizeof(api)) && api.status == 0;
}

int
NvxWinsysOpenRmAllocMemory(NVX_WINSYS_DEVICE *device, uint32_t parent,
                           uint32_t class_id, uint32_t flags,
                           uint64_t bytes,
                           uint32_t *handle, uint64_t *address,
                           uint64_t *actual_limit)
{
   NVX_OPENRM_NVO02 api;

   if (handle)
      *handle = 0;
   if (address)
      *address = 0;
   if (actual_limit)
      *actual_limit = 0;
   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !parent || !class_id || !handle || !address || !actual_limit ||
       !bytes || bytes == UINT64_MAX)
      return 0;

   memset(&api, 0, sizeof(api));
   api.hRoot = device->OpenRmClientHandle;
   api.hObjectParent = parent;
   api.hClass = (int32_t)class_id;
   api.flags = flags;
   /* NVOS02 pMemory is an output CPU mapping; limit is the requested byte
    * count minus one. RM allocation parameters are derived from flags/class. */
   api.pMemory = 0;
   api.limit = bytes - 1U;
   if (!nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_ALLOC_MEMORY,
                         &api, sizeof(api)) || api.status != 0 ||
       !api.hObjectNew)
      return 0;
   if (api.limit < bytes - 1U) {
      (void)nvx_winsys_rm_free(device, device->OpenRmClientHandle,
                               parent, api.hObjectNew);
      return 0;
   }

   *handle = api.hObjectNew;
   *address = api.pMemory;
   *actual_limit = api.limit;
   return 1;
}

int
NvxWinsysOpenRmAllocVirtual(NVX_WINSYS_DEVICE *device, uint64_t bytes,
                            uint32_t *handle, uint64_t *actual_limit)
{
   struct __attribute__((aligned(8))) {
      uint64_t offset;
      uint64_t limit;
      uint32_t va_space;
      uint32_t reserved;
   } params;

   if (handle)
      *handle = 0;
   if (actual_limit)
      *actual_limit = 0;
   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !device->OpenRmDeviceHandle || !device->OpenRmVaSpaceHandle ||
       !bytes || bytes == UINT64_MAX || !handle || !actual_limit)
      return 0;

   memset(&params, 0, sizeof(params));
   params.limit = bytes - 1U;
   params.va_space = device->OpenRmVaSpaceHandle;
   if (!nvx_winsys_rm_alloc(device, device->OpenRmClientHandle,
                            device->OpenRmDeviceHandle, 0x70U,
                            &params, sizeof(params), handle) ||
       params.limit < bytes - 1U) {
      if (*handle) {
         (void)nvx_winsys_rm_free(device, device->OpenRmClientHandle,
                                  device->OpenRmDeviceHandle, *handle);
         *handle = 0;
      }
      return 0;
   }
   *actual_limit = params.limit;
   return 1;
}

int
NvxWinsysOpenRmMapMemory(NVX_WINSYS_DEVICE *device, uint32_t memory,
                         uint64_t offset, uint64_t length, uint32_t flags,
                         uint64_t *linear_address)
{
   NVX_OPENRM_NVO33 api;
   if (linear_address)
      *linear_address = 0;
   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !device->OpenRmDeviceHandle || !memory || !length ||
       offset > UINT64_MAX - length || !linear_address)
      return 0;

   memset(&api, 0, sizeof(api));
   api.hClient = device->OpenRmClientHandle;
   api.hDevice = device->OpenRmDeviceHandle;
   api.hMemory = memory;
   api.offset = offset;
   api.length = length;
   api.flags = flags;
   if (!nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_MAP_MEMORY,
                         &api, sizeof(api)) || api.status != 0 ||
       !api.linearAddress)
      return 0;
   *linear_address = api.linearAddress;
   return 1;
}

int
NvxWinsysOpenRmUnmapMemory(NVX_WINSYS_DEVICE *device, uint32_t memory,
                           uint64_t linear_address, uint32_t flags)
{
   NVX_OPENRM_NVO34 api;
   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !device->OpenRmDeviceHandle || !memory || !linear_address)
      return 0;

   memset(&api, 0, sizeof(api));
   api.hClient = device->OpenRmClientHandle;
   api.hDevice = device->OpenRmDeviceHandle;
   api.hMemory = memory;
   api.linearAddress = linear_address;
   api.flags = flags;
   return nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_UNMAP_MEMORY,
                           &api, sizeof(api)) && api.status == 0;
}

int
NvxWinsysOpenRmMapMemoryDma(NVX_WINSYS_DEVICE *device, uint32_t object,
                            uint32_t dma_object, uint64_t offset,
                            uint64_t length, uint32_t flags,
                            uint64_t *gpu_address)
{
   NVX_OPENRM_NVO46 api;

   if (gpu_address)
      *gpu_address = 0;
   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !device->OpenRmDeviceHandle || !object || !dma_object || !length ||
       !gpu_address || offset > UINT64_MAX - length)
      return 0;

   memset(&api, 0, sizeof(api));
   api.hClient = device->OpenRmClientHandle;
   api.hDevice = device->OpenRmDeviceHandle;
   api.hDma = dma_object;
   api.hMemory = object;
   api.offset = offset;
   api.length = length;
   api.flags = (int32_t)flags;
   if (!nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_MAP_MEMORY_DMA,
                         &api, sizeof(api)) || api.status != 0 ||
       api.dmaOffset > UINT64_MAX - length)
      return 0;

   *gpu_address = api.dmaOffset;
   return 1;
}

int
NvxWinsysOpenRmAllocObject(NVX_WINSYS_DEVICE *device, uint32_t parent,
                           uint32_t class_id, void *parameters,
                           uint32_t parameter_bytes, uint32_t *handle)
{
   if (handle)
      *handle = 0;
   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !parent || !class_id || !handle)
      return 0;
   return nvx_winsys_rm_alloc(device, device->OpenRmClientHandle, parent,
                              class_id, parameters, parameter_bytes, handle);
}

int
NvxWinsysOpenRmMapMemoryDmaAt(NVX_WINSYS_DEVICE *device, uint32_t object,
                              uint32_t dma_object, uint64_t offset,
                              uint64_t length, uint32_t flags,
                              uint64_t gpu_address)
{
   NVX_OPENRM_NVO46 api;

   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !device->OpenRmDeviceHandle || !object || !dma_object || !length ||
       offset > UINT64_MAX - length || gpu_address > UINT64_MAX - length)
      return 0;

   memset(&api, 0, sizeof(api));
   api.hClient = device->OpenRmClientHandle;
   api.hDevice = device->OpenRmDeviceHandle;
   api.hDma = dma_object;
   api.hMemory = object;
   api.offset = offset;
   api.length = length;
   api.flags = (int32_t)(flags | (1U << 15)); /* NVOS46_FLAGS_DMA_OFFSET_FIXED_TRUE */
   api.dmaOffset = gpu_address;
   return nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_MAP_MEMORY_DMA,
                           &api, sizeof(api)) && api.status == 0 &&
          api.dmaOffset == gpu_address;
}

int
NvxWinsysOpenRmUnmapMemoryDma(NVX_WINSYS_DEVICE *device, uint32_t object,
                              uint32_t dma_object, uint64_t gpu_address,
                              uint32_t flags)
{
   NVX_OPENRM_NVO47 api;

   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !device->OpenRmDeviceHandle || !object || !dma_object)
      return 0;

   memset(&api, 0, sizeof(api));
   api.hClient = device->OpenRmClientHandle;
   api.hDevice = device->OpenRmDeviceHandle;
   api.hDma = dma_object;
   api.hMemory = object;
   api.flags = (int32_t)flags;
   api.dmaOffset = gpu_address;
   return nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_UNMAP_MEMORY_DMA,
                           &api, sizeof(api)) && api.status == 0;
}

int
NvxWinsysOpenRmFreeObject(NVX_WINSYS_DEVICE *device, uint32_t parent,
                          uint32_t object)
{
   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !parent || !object)
      return 0;
   return nvx_winsys_rm_free(device, device->OpenRmClientHandle,
                             parent, object);
}

int
NvxWinsysOpenRmShareScanout(NVX_WINSYS_DEVICE *device, uint32_t slot,
                            uint32_t *memory, uint64_t *bytes)
{
   NVX_OPENRM_SHARE_SCANOUT share;
   NVX_OPENRM_NVO55 duplicate;
   uint32_t handle;

   if (memory)
      *memory = 0;
   if (bytes)
      *bytes = 0;
   if (!device || !device->OpenRmReady || !device->OpenRmClientHandle ||
       !device->OpenRmDeviceHandle || !device->ClientToken ||
       slot >= 2U || !memory || !bytes)
      return 0;

   memset(&share, 0, sizeof(share));
   share.ClientToken = device->ClientToken;
   share.Slot = slot;
   if (!nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_SHARE_SCANOUT,
                         &share, sizeof(share)) ||
       !share.SourceClient || !share.SourceMemory || !share.Bytes)
      return 0;

   handle = 0xE8000000U |
      (__sync_add_and_fetch(&nvx_openrm_duplicate_handle, 1U) & 0x00ffffffU);
   if (handle == 0xE8000000U)
      handle++;
   memset(&duplicate, 0, sizeof(duplicate));
   duplicate.hClient = device->OpenRmClientHandle;
   duplicate.hParent = device->OpenRmDeviceHandle;
   duplicate.hObject = handle;
   duplicate.hClientSrc = share.SourceClient;
   duplicate.hObjectSrc = share.SourceMemory;
   if (!nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_DUP_OBJECT,
                         &duplicate, sizeof(duplicate)) || duplicate.status)
      return 0;

   *memory = handle;
   *bytes = share.Bytes;
   return 1;
}

static int
nvx_winsys_rm_control(NVX_WINSYS_DEVICE *device, uint32_t root,
                      uint32_t object, uint32_t command,
                      void *parameters, uint32_t parameter_bytes)
{
   NVX_OPENRM_NVO54 api;
   memset(&api, 0, sizeof(api));
   api.hClient = root;
   api.hObject = object;
   api.cmd = (int32_t)command;
   api.params = (uint64_t)(uintptr_t)parameters;
   api.paramsSize = parameter_bytes;
   return nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_CONTROL,
                           &api, sizeof(api)) && api.status == 0;
}

int
NvxWinsysCloseOpenRmClient(NVX_WINSYS_DEVICE *device)
{
   if (!nvx_winsys_ready(device))
      return 0;
   if (device->OpenRmSubdeviceHandle) {
      if (!nvx_winsys_rm_free(device, device->OpenRmClientHandle,
                              device->OpenRmDeviceHandle,
                              device->OpenRmSubdeviceHandle))
         return 0;
      device->OpenRmSubdeviceHandle = 0;
   }
   if (device->OpenRmDeviceHandle) {
      if (device->OpenRmVaSpaceHandle) {
         if (!nvx_winsys_rm_free(device, device->OpenRmClientHandle,
                                 device->OpenRmDeviceHandle,
                                 device->OpenRmVaSpaceHandle))
            return 0;
         device->OpenRmVaSpaceHandle = 0;
      }
      if (!nvx_winsys_rm_free(device, device->OpenRmClientHandle,
                              device->OpenRmClientHandle,
                              device->OpenRmDeviceHandle))
         return 0;
      device->OpenRmDeviceHandle = 0;
   }
   if (device->OpenRmClientHandle) {
      if (!nvx_winsys_rm_free(device, device->OpenRmClientHandle, 0,
                              device->OpenRmClientHandle))
         return 0;
      device->OpenRmClientHandle = 0;
   }
   device->OpenRmReady = 0;
   device->OpenRmGraphUnits = 0;
   return 1;
}

static int
nvx_winsys_openrm_topology(NVX_WINSYS_DEVICE *device)
{
   NVX_OPENRM_GR_INFO info;
   NVX_OPENRM_FB_INFO fb_info[2];
   NVX_OPENRM_FB_INFO_PARAMS fb_params;
   NVX_OPENRM_NVO54 api;
   uint32_t gpc_count, tpc_count = 0, i;
   uint64_t ram_bytes;

   memset(&info, 0, sizeof(info));
   info.numQueries = 1;
   info.queries[0].queryType = NVX_OPENRM_GR_QUERY_GPC_COUNT;
   if (!nvx_winsys_rm_control(device, device->OpenRmClientHandle,
                              device->OpenRmSubdeviceHandle,
                              NVX_OPENRM_CTRL_GR_FS_INFO,
                              &info, sizeof(info)) ||
       info.queries[0].status != 0)
      return 0;
   gpc_count = info.queries[0].data.gpcCount.gpcCount;
   if (!gpc_count || gpc_count >= NVX_OPENRM_GR_MAX_QUERIES)
      return 0;

   memset(&info, 0, sizeof(info));
   info.numQueries = (uint16_t)(gpc_count + 1U);
   info.queries[0].queryType = NVX_OPENRM_GR_QUERY_GPC_COUNT;
   for (i = 0; i < gpc_count; i++) {
      info.queries[i + 1U].queryType = NVX_OPENRM_GR_QUERY_TPC_MASK;
      info.queries[i + 1U].data.tpcMask.gpcId = i;
   }
   if (!nvx_winsys_rm_control(device, device->OpenRmClientHandle,
                              device->OpenRmSubdeviceHandle,
                              NVX_OPENRM_CTRL_GR_FS_INFO,
                              &info, sizeof(info)) ||
       info.queries[0].status != 0 ||
       info.queries[0].data.gpcCount.gpcCount != gpc_count)
      return 0;
   for (i = 0; i < gpc_count; i++) {
      uint32_t mask, bits = 0;
      if (info.queries[i + 1U].status != 0 ||
          info.queries[i + 1U].data.tpcMask.gpcId != i)
         return 0;
      mask = info.queries[i + 1U].data.tpcMask.tpcMask;
      while (mask) {
         bits += mask & 1U;
         mask >>= 1;
      }
      tpc_count += bits;
   }
   if (!tpc_count || tpc_count > 0x00ffffffU || gpc_count > 0xffU)
      return 0;
   device->OpenRmGraphUnits = gpc_count | (tpc_count << 8);

   fb_info[0].index = 7U; /* NV2080_CTRL_FB_INFO_INDEX_RAM_SIZE, in KiB. */
   fb_info[0].data = 0;
   fb_info[1].index = 5U; /* NV2080_CTRL_FB_INFO_INDEX_BAR1_SIZE, in bytes. */
   fb_info[1].data = 0;
   fb_params.count = 2;
   fb_params.alignmentPad = 0;
   fb_params.list = (uint64_t)(uintptr_t)fb_info;
   memset(&api, 0, sizeof(api));
   api.hClient = device->OpenRmClientHandle;
   api.hObject = device->OpenRmSubdeviceHandle;
   api.cmd = (int32_t)NVX_OPENRM_CTRL_FB_GET_INFO;
   api.params = (uint64_t)(uintptr_t)&fb_params;
   api.paramsSize = sizeof(fb_params);
   if (!nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_CONTROL,
                         &api, sizeof(api)) || api.status != 0)
      return 0;
   ram_bytes = (uint64_t)fb_info[0].data << 10;
   if (!ram_bytes)
      return 0;
   device->caps.VramApertureBytes = ram_bytes;
   return 1;
}

static int
nvx_winsys_openrm_graphics_class(NVX_WINSYS_DEVICE *device)
{
   /* Ada 3D is intentionally deferred. RM's per-device list distinguishes
    * Ampere A, Ampere B, and Turing classes without a chipset range guess. */
   static const uint32_t candidates[] = { 0x0000c797U, 0x0000c597U,
                                          0x0000c697U };
   NVX_OPENRM_GPU_CLASSLIST_V2 params;
   uint32_t i, j;

   if (!device || !device->OpenRmClientHandle ||
       !device->OpenRmDeviceHandle)
      return 0;
   memset(&params, 0, sizeof(params));
   if (!nvx_winsys_rm_control(device, device->OpenRmClientHandle,
                              device->OpenRmDeviceHandle,
                              NVX_OPENRM_CTRL_GPU_GET_CLASSLIST_V2,
                              &params, sizeof(params)) ||
       !params.NumClasses ||
       params.NumClasses > NVX_OPENRM_GPU_CLASSLIST_MAX_SIZE)
      return 0;

   for (i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
      for (j = 0; j < params.NumClasses; j++) {
         if (params.ClassList[j] == candidates[i]) {
            device->caps.GraphicsClass = candidates[i];
            return 1;
         }
      }
   }
   return 0;
}

static int
nvx_winsys_openrm_client(NVX_WINSYS_DEVICE *device)
{
   NVX_OPENRM_DEVICE_ALLOC device_parameters;
   NVX_OPENRM_VASPACE_ALLOC vaspace_parameters;
   uint32_t subdevice_parameters = 0;

   if (!nvx_winsys_rm_alloc(device, 0, 0, 0, NULL, 0,
                            &device->OpenRmClientHandle)) {
      device->InitFailure = NVX_WINSYS_INIT_RM_CLIENT;
      goto fail;
   }
   memset(&device_parameters, 0, sizeof(device_parameters));
   if (!nvx_winsys_rm_alloc(device, device->OpenRmClientHandle,
                            device->OpenRmClientHandle, 0x80U,
                            &device_parameters, sizeof(device_parameters),
                            &device->OpenRmDeviceHandle)) {
      device->InitFailure = NVX_WINSYS_INIT_RM_DEVICE;
      goto fail;
   }
   memset(&vaspace_parameters, 0, sizeof(vaspace_parameters));
   /* Acquire OpenRM's device VA space; RM remains the page-table owner. */
   vaspace_parameters.index = 0x03U; /* GPU_DEVICE */
   /* Match the adapter's OpenRM VA-space contract. Without this, RM tries to
    * create/manage page tables for a second GPU_DEVICE VA space in the user
    * client and returns NV_ERR_NO_MEMORY during WGL initialization. */
   vaspace_parameters.flags = 0x00000008U; /* IS_EXTERNALLY_OWNED */
   if (!nvx_winsys_rm_alloc(device, device->OpenRmClientHandle,
                            device->OpenRmDeviceHandle, 0x90f1U,
                            &vaspace_parameters, sizeof(vaspace_parameters),
                            &device->OpenRmVaSpaceHandle)) {
      device->InitFailure = NVX_WINSYS_INIT_RM_VASPACE;
      goto fail;
   }
   if (!nvx_winsys_rm_alloc(device, device->OpenRmClientHandle,
                            device->OpenRmDeviceHandle, 0x2080U,
                            &subdevice_parameters,
                            sizeof(subdevice_parameters),
                            &device->OpenRmSubdeviceHandle)) {
      device->InitFailure = NVX_WINSYS_INIT_RM_SUBDEVICE;
      goto fail;
   }
   if (!nvx_winsys_openrm_graphics_class(device)) {
      device->InitFailure = NVX_WINSYS_INIT_RM_GRAPHICS_CLASS;
      goto fail;
   }
   if (!nvx_winsys_openrm_topology(device)) {
      device->InitFailure = NVX_WINSYS_INIT_RM_TOPOLOGY;
      goto fail;
   }
   device->OpenRmReady = 1;
   return 1;

fail:
   {
      uint32_t failure = device->InitFailure;
   (void)NvxWinsysCloseOpenRmClient(device);
      device->InitFailure = failure;
   }
   return 0;
}

static int
nvx_winsys_openrm_bind_session(NVX_WINSYS_DEVICE *device)
{
   NVX_3D_CLIENT_SESSION session;
   NVX_OPENRM_BIND_CLIENT bind;

   memset(&session, 0, sizeof(session));
   session.Size = sizeof(session);
   session.Version = NVX_3D_ABI_VERSION;
   session.Operation = NVX_3D_CLIENT_OPEN;
   if (!device->escape(device->opaque, NVX_ESCAPE_3D_CLIENT_OPEN,
                       sizeof(session), &session, sizeof(session), &session) ||
       !Nvx3dValidateClientSession(&session, NVX_3D_CLIENT_OPEN) ||
       !session.ClientToken) {
      device->InitFailure = NVX_WINSYS_INIT_RM_SESSION_OPEN;
      return 0;
   }

   memset(&bind, 0, sizeof(bind));
   bind.ClientToken = session.ClientToken;
   bind.ClientHandle = device->OpenRmClientHandle;
   bind.DeviceHandle = device->OpenRmDeviceHandle;
   bind.SubdeviceHandle = device->OpenRmSubdeviceHandle;
   bind.VaSpaceHandle = device->OpenRmVaSpaceHandle;
   if (!nvx_winsys_rmapi(device, NVX_OPENRM_RMAPI_BIND_CLIENT,
                         &bind, sizeof(bind))) {
      device->InitFailure = NVX_WINSYS_INIT_RM_SESSION_BIND;
      session.Operation = NVX_3D_CLIENT_CLOSE;
      (void)device->escape(device->opaque, NVX_ESCAPE_3D_CLIENT_CLOSE,
                           sizeof(session), &session, 0, NULL);
      return 0;
   }
   device->ClientToken = session.ClientToken;
   return 1;
}

int
NvxWinsysInit(NVX_WINSYS_DEVICE *device, NVX_WINSYS_ESCAPE escape,
              void *opaque)
{
   if (!device)
      return 0;

   memset(device, 0, sizeof(*device));
   if (!escape || !opaque) {
      device->InitFailure = NVX_WINSYS_INIT_BAD_ARGUMENT;
      return 0;
   }
   device->escape = escape;
   device->opaque = opaque;
   device->caps.Size = sizeof(device->caps);
   device->caps.Version = NVX_3D_ABI_VERSION;
   if (!escape(opaque, NVX_ESCAPE_3D_QUERY_CAPS, 0, NULL,
               sizeof(device->caps), &device->caps)) {
      device->InitFailure = NVX_WINSYS_INIT_QUERY_CAPS_CALL;
      return 0;
   }
   if (device->caps.Size != sizeof(device->caps) ||
       device->caps.Version != NVX_3D_ABI_VERSION) {
      device->InitFailure = NVX_WINSYS_INIT_QUERY_CAPS_ABI;
      return 0;
   }
   /* OpenRM and the legacy GSP client expose overlapping allocation/upload
    * capabilities. Select OpenRM by its explicit backend bit, before testing
    * those shared capability bits; otherwise the OpenRM path is mistaken for
    * the legacy client and the Nouveau device is rejected without RM handles.
    */
   if (device->caps.Features & NVX_3D_FEATURE_OPENRM_CLIENT) {
      if (!nvx_winsys_openrm_client(device)) {
         return 0;
      }
      if (!nvx_winsys_openrm_bind_session(device)) {
         (void)NvxWinsysCloseOpenRmClient(device);
         return 0;
      }
      return 1;
   }
   if (!(device->caps.Features & NVX_3D_FEATURE_USER_ALLOC) ||
       !(device->caps.Features & NVX_3D_FEATURE_UPLOAD)) {
      device->InitFailure = NVX_WINSYS_INIT_LEGACY_CAPS;
      return 0;
   }
   {
      NVX_3D_CLIENT_SESSION session;
      memset(&session, 0, sizeof(session));
      session.Size = sizeof(session);
      session.Version = NVX_3D_ABI_VERSION;
      session.Operation = NVX_3D_CLIENT_OPEN;
      if (!escape(opaque, NVX_ESCAPE_3D_CLIENT_OPEN, sizeof(session),
                  &session, sizeof(session), &session) ||
          !Nvx3dValidateClientSession(&session, NVX_3D_CLIENT_OPEN) ||
          !session.ClientToken) {
         device->InitFailure = NVX_WINSYS_INIT_LEGACY_CAPS;
         return 0;
      }
      device->ClientToken = session.ClientToken;
   }
   return 1;
}

int
NvxWinsysEscape(NVX_WINSYS_DEVICE *device, uint32_t escape,
                uint32_t input_bytes, const void *input,
                uint32_t output_bytes, void *output)
{
   if (!nvx_winsys_ready(device) || (input_bytes && !input) ||
       (output_bytes && !output))
      return 0;
   return device->escape(device->opaque, escape, input_bytes, input,
                         output_bytes, output);
}

int
NvxWinsysOpenNouveauChannel(NVX_WINSYS_DEVICE *device)
{
   NVX_3D_CHANNEL_LEASE request, result;
   if (!nvx_winsys_ready(device) || !device->ClientToken ||
       (!(device->caps.Features & NVX_3D_FEATURE_GR_CHANNEL) &&
        !(device->caps.Features & NVX_3D_FEATURE_OPENRM_CLIENT)))
      return 0;
   if (device->NouveauChannelHandle && device->NouveauGraphicsObjectHandle &&
       device->NouveauComputeObjectHandle)
      return 1;
   memset(&request, 0, sizeof(request));
   request.Size = sizeof(request);
   request.Version = NVX_3D_ABI_VERSION;
   request.Operation = NVX_3D_CHANNEL_OPEN;
   request.ClientToken = device->ClientToken;
   memset(&result, 0, sizeof(result));
   if (!Nvx3dValidateChannelLease(&request, NVX_3D_CHANNEL_OPEN) ||
       !device->escape(device->opaque, NVX_ESCAPE_3D_CHANNEL_LEASE,
                       sizeof(request), &request, sizeof(result), &result) ||
       result.Size != sizeof(result) ||
       result.Version != NVX_3D_ABI_VERSION ||
       result.Operation != NVX_3D_CHANNEL_OPEN || result.Reserved ||
       result.ClientToken != device->ClientToken ||
       !result.ChannelHandle || !result.GraphicsObjectHandle ||
       !result.ComputeObjectHandle || !result.GraphicsClassEngineId ||
       !result.GraphicsClassId || !result.ComputeClassId ||
       !result.M2mfClassId || !result.TwoDClassId || !result.CopyClassId ||
       !result.UserdOffset || !result.GpfifoEntries ||
       result.UserdAperture > 1U || result.UserdAttribute > 2U ||
       !result.ComputeClassEngineId || !result.M2mfClassEngineId ||
       !result.CopyClassEngineId || !result.TwoDClassEngineId)
      return 0;
   device->NouveauChannelHandle = result.ChannelHandle;
   device->NouveauGraphicsObjectHandle = result.GraphicsObjectHandle;
   device->NouveauComputeObjectHandle = result.ComputeObjectHandle;
   device->NouveauUserdOffset = result.UserdOffset;
   device->NouveauUserdAperture = result.UserdAperture;
   device->NouveauUserdAttribute = result.UserdAttribute;
   device->NouveauGpfifoEntries = result.GpfifoEntries;
   device->NouveauObjectBindings[0].Subchannel = 0U;
   device->NouveauObjectBindings[0].UserClass = result.GraphicsClassId;
   device->NouveauObjectBindings[0].ClassEngineId =
      result.GraphicsClassEngineId;
   device->NouveauObjectBindings[1].Subchannel = 1U;
   device->NouveauObjectBindings[1].UserClass = result.ComputeClassId;
   device->NouveauObjectBindings[1].ClassEngineId =
      result.ComputeClassEngineId;
   device->NouveauObjectBindings[2].Subchannel = 2U;
   device->NouveauObjectBindings[2].UserClass = result.M2mfClassId;
   device->NouveauObjectBindings[2].ClassEngineId =
      result.M2mfClassEngineId;
   device->NouveauObjectBindings[3].Subchannel = 3U;
   device->NouveauObjectBindings[3].UserClass = result.TwoDClassId;
   device->NouveauObjectBindings[3].ClassEngineId =
      result.TwoDClassEngineId;
   device->NouveauObjectBindings[4].Subchannel = 4U;
   device->NouveauObjectBindings[4].UserClass = result.CopyClassId;
   device->NouveauObjectBindings[4].ClassEngineId =
      result.CopyClassEngineId;
   device->NouveauObjectBindingCount = 5U;
   return 1;
}

int
NvxWinsysCloseNouveauChannel(NVX_WINSYS_DEVICE *device)
{
   NVX_3D_CHANNEL_LEASE request, result;
   uint32_t i;
   int had_channel;
   if (!nvx_winsys_ready(device) || !device->ClientToken)
      return 0;
   had_channel = device->NouveauChannelHandle ||
                 device->NouveauGraphicsObjectHandle ||
                 device->NouveauComputeObjectHandle;
   if (had_channel) {
      if (!device->NouveauChannelHandle ||
          !device->NouveauGraphicsObjectHandle ||
          !device->NouveauComputeObjectHandle)
         return 0;
      memset(&request, 0, sizeof(request));
      request.Size = sizeof(request);
      request.Version = NVX_3D_ABI_VERSION;
      request.Operation = NVX_3D_CHANNEL_CLOSE;
      request.ClientToken = device->ClientToken;
      request.ChannelHandle = device->NouveauChannelHandle;
      request.GraphicsObjectHandle = device->NouveauGraphicsObjectHandle;
      request.ComputeObjectHandle = device->NouveauComputeObjectHandle;
      request.GraphicsClassEngineId =
         device->NouveauObjectBindings[0].ClassEngineId;
      request.ComputeClassEngineId =
         device->NouveauObjectBindings[1].ClassEngineId;
      request.M2mfClassEngineId =
         device->NouveauObjectBindings[2].ClassEngineId;
      request.TwoDClassEngineId =
         device->NouveauObjectBindings[3].ClassEngineId;
      request.CopyClassEngineId =
         device->NouveauObjectBindings[4].ClassEngineId;
      request.GraphicsClassId =
         device->NouveauObjectBindings[0].UserClass;
      request.ComputeClassId =
         device->NouveauObjectBindings[1].UserClass;
      request.M2mfClassId =
         device->NouveauObjectBindings[2].UserClass;
      request.TwoDClassId =
         device->NouveauObjectBindings[3].UserClass;
      request.CopyClassId =
         device->NouveauObjectBindings[4].UserClass;
      request.UserdOffset = device->NouveauUserdOffset;
      request.UserdAperture = device->NouveauUserdAperture;
      request.UserdAttribute = device->NouveauUserdAttribute;
      request.GpfifoEntries = device->NouveauGpfifoEntries;
      memset(&result, 0, sizeof(result));
      if (!device->escape(device->opaque, NVX_ESCAPE_3D_CHANNEL_LEASE,
                          sizeof(request), &request, sizeof(result), &result) ||
          result.Size != sizeof(result) ||
          result.Version != NVX_3D_ABI_VERSION ||
          result.Operation != NVX_3D_CHANNEL_CLOSE || result.Reserved ||
          result.ClientToken != device->ClientToken ||
          result.ChannelHandle != device->NouveauChannelHandle ||
          result.GraphicsObjectHandle != device->NouveauGraphicsObjectHandle ||
          result.ComputeObjectHandle != device->NouveauComputeObjectHandle ||
          result.GraphicsClassEngineId != request.GraphicsClassEngineId ||
          result.ComputeClassEngineId != request.ComputeClassEngineId ||
          result.M2mfClassEngineId != request.M2mfClassEngineId ||
          result.CopyClassEngineId != request.CopyClassEngineId ||
          result.TwoDClassEngineId != request.TwoDClassEngineId ||
          result.GraphicsClassId != request.GraphicsClassId ||
          result.ComputeClassId != request.ComputeClassId ||
          result.M2mfClassId != request.M2mfClassId ||
          result.TwoDClassId != request.TwoDClassId ||
          result.CopyClassId != request.CopyClassId ||
          result.UserdOffset != request.UserdOffset ||
          result.UserdAperture != request.UserdAperture ||
          result.UserdAttribute != request.UserdAttribute ||
          result.GpfifoEntries != request.GpfifoEntries)
         return 0;
      device->NouveauChannelHandle = 0;
      device->NouveauGraphicsObjectHandle = 0;
      device->NouveauComputeObjectHandle = 0;
      device->NouveauUserdOffset = 0;
      device->NouveauUserdAperture = 0;
      device->NouveauUserdAttribute = 0;
      device->NouveauGpfifoEntries = 0;
      memset(device->NouveauObjectBindings, 0,
             sizeof(device->NouveauObjectBindings));
      device->NouveauObjectBindingCount = 0;
   }
   for (i = 0; i < NVX_WINSYS_BATCH_PUSH_SLOTS; i++) {
      if (device->NouveauBatchPushBuffer[i].BufferId) {
         /* Closing the channel retires its in-flight BO pins. If the channel
          * was already closed, wait before freeing its last submitted slot. */
         if (!had_channel &&
             (device->NouveauBatchLastFence[i] ==
                 NVX_WINSYS_FENCE_QUARANTINED ||
              (device->NouveauBatchLastFence[i] &&
               !NvxWinsysWaitFence(device,
                                   device->NouveauBatchLastFence[i],
                                   5000U))))
            return 0;
         if (!NvxWinsysFreeBuffer(device,
                                  device->NouveauBatchPushBuffer[i].BufferId))
            return 0;
         memset(&device->NouveauBatchPushBuffer[i], 0,
                sizeof(device->NouveauBatchPushBuffer[i]));
      }
      device->NouveauBatchLastFence[i] = 0;
   }
   device->NouveauBatchPushIndex = 0;
   return 1;
}

int
NvxWinsysCloseClient(NVX_WINSYS_DEVICE *device)
{
   NVX_3D_CLIENT_SESSION session;
   int ok = 1;
   if (!nvx_winsys_ready(device) ||
       (!device->ClientToken && !device->OpenRmClientHandle))
      return 0;
   if (device->ClientToken) {
      NvxNouveauBoPoolFlush(device);
      if (!NvxWinsysCloseNouveauChannel(device))
         return 0;
      memset(&session, 0, sizeof(session));
      session.Size = sizeof(session);
      session.Version = NVX_3D_ABI_VERSION;
      session.Operation = NVX_3D_CLIENT_CLOSE;
      session.ClientToken = device->ClientToken;
      ok = device->escape(device->opaque, NVX_ESCAPE_3D_CLIENT_CLOSE,
                          sizeof(session), &session, 0, NULL);
   }
   if (ok) {
      device->ClientToken = 0;
      /* The Win98 miniport frees the session's RM client together with the
       * session; a failed free here means it is already gone. */
      if (device->OpenRmClientHandle &&
          !NvxWinsysCloseOpenRmClient(device))
         device->OpenRmClientHandle = 0;
      if (device->release_transport) {
         device->release_transport(device->opaque);
         device->release_transport = NULL;
         device->opaque = NULL;
      }
   }
   return ok;
}

uint64_t
NvxWinsysNextRequestToken(NVX_WINSYS_DEVICE *device)
{
   if (!device || !device->ClientToken)
      return 0;
   if (++device->NextRequestToken == 0)
      ++device->NextRequestToken;
   return device->NextRequestToken;
}

int
NvxWinsysAllocBuffer(NVX_WINSYS_DEVICE *device,
                     const NVX_3D_ALLOC_BUFFER *request,
                     NVX_3D_ALLOC_BUFFER *result)
{
   NVX_3D_ALLOC_BUFFER input;
   NVX_3D_ALLOC_BUFFER output;

   if (!nvx_winsys_ready(device) || !request || !result ||
       !device->ClientToken || request->ClientToken != device->ClientToken ||
       !Nvx3dValidateAlloc(request) || !device->ClientToken) {
#if defined(NVX_XP_WIN32_SHIMS) && \
    (defined(_WIN32) || defined(_WIN64))
      nvx_winsys_trace_alloc_failure(3U, request, NULL);
#endif
      return 0;
   }

   input = *request;
   input.ClientToken = device->ClientToken;
   if (!input.Alignment)
      input.Alignment = NVX_3D_PAGE_BYTES;
   input.AllocationToken = __sync_add_and_fetch(&nvx_global_allocation_token, 1U);
   if (!input.AllocationToken)
      input.AllocationToken = __sync_add_and_fetch(&nvx_global_allocation_token, 1U);
   device->NextAllocationToken = input.AllocationToken;
   memset(&output, 0, sizeof(output));
   if (!device->escape(device->opaque, NVX_ESCAPE_3D_ALLOC,
                       sizeof(input), &input, sizeof(output), &output)) {
#if defined(NVX_XP_WIN32_SHIMS) && \
    (defined(_WIN32) || defined(_WIN64))
      nvx_winsys_trace_alloc_failure(4U, &input, &output);
#endif
      return 0;
   }
   if (output.Size != sizeof(output) ||
       output.Version != NVX_3D_ABI_VERSION ||
       output.BufferId == 0 || output.GpuVa == 0 ||
       output.Bytes != request->Bytes || output.Usage != request->Usage ||
       output.Width != request->Width || output.Height != request->Height ||
       output.PitchBytes != request->PitchBytes ||
       output.TileMode != request->TileMode ||
       output.MemoryKind != request->MemoryKind ||
       output.Alignment != input.Alignment ||
       output.ClientToken != input.ClientToken ||
       output.AllocationToken != input.AllocationToken) {
#if defined(NVX_XP_WIN32_SHIMS) && \
    (defined(_WIN32) || defined(_WIN64))
      nvx_winsys_trace_alloc_failure(5U, &input, &output);
#endif
      return 0;
   }

   *result = output;
   return 1;
}

int
NvxWinsysFreeBuffer(NVX_WINSYS_DEVICE *device, uint64_t buffer_id)
{
   NVX_3D_FREE_BUFFER request;

   if (!nvx_winsys_ready(device) || !buffer_id)
      return 0;
   memset(&request, 0, sizeof(request));
   request.Size = sizeof(request);
   request.Version = NVX_3D_ABI_VERSION;
   request.BufferId = buffer_id;
   request.ClientToken = device->ClientToken;
   if (!Nvx3dValidateFree(&request))
      return 0;
   return device->escape(device->opaque, NVX_ESCAPE_3D_FREE,
                         sizeof(request), &request, 0, NULL);
}

void *
NvxWinsysMapBuffer(NVX_WINSYS_DEVICE *device, uint64_t buffer_id)
{
   NVX_3D_MAP_BUFFER request;
   NVX_3D_MAP_BUFFER result;

   if (!nvx_winsys_ready(device) || !buffer_id)
      return NULL;
   if (!(device->caps.Features & NVX_3D_FEATURE_DIRECT_MAP))
      return NULL;

   memset(&request, 0, sizeof(request));
   request.Size = sizeof(request);
   request.Version = NVX_3D_ABI_VERSION;
   request.BufferId = buffer_id;
   request.ClientToken = device->ClientToken;
   memset(&result, 0, sizeof(result));

   if (!device->escape(device->opaque, NVX_ESCAPE_3D_MAP_BUFFER,
                       sizeof(request), &request,
                       sizeof(result), &result))
      return NULL;

   if (result.Size != sizeof(result) || result.Version != NVX_3D_ABI_VERSION ||
       result.BufferId != buffer_id || !result.UserVirtualAddress)
      return NULL;

   return (void *)(uintptr_t)result.UserVirtualAddress;
}

int
NvxWinsysUploadBuffer(NVX_WINSYS_DEVICE *device, uint64_t buffer_id,
                      uint32_t allocated_bytes, uint32_t offset,
                      const void *data, uint32_t bytes)
{
   NVX_3D_UPLOAD_BUFFER *request;
   uint32_t remaining = bytes;
   uint32_t current_offset = offset;
   uint32_t capacity;
   const uint8_t *source = (const uint8_t *)data;
   int ok = 0;

   if (!nvx_winsys_ready(device) || !buffer_id || !data || !bytes ||
       (offset & 3U) || (bytes & 3U) || offset > allocated_bytes ||
       bytes > allocated_bytes - offset)
      return 0;

   capacity = bytes < NVX_3D_MAX_UPLOAD_BYTES ?
      bytes : NVX_3D_MAX_UPLOAD_BYTES;
   request = (NVX_3D_UPLOAD_BUFFER *)malloc(sizeof(*request) + capacity);
   if (!request)
      return 0;

   while (remaining) {
      uint32_t chunk = remaining;
      uint32_t input_bytes;
      if (chunk > NVX_3D_MAX_UPLOAD_BYTES)
         chunk = NVX_3D_MAX_UPLOAD_BYTES;
      chunk &= ~3U;
      if (!chunk)
         goto done;

      memset(request, 0, sizeof(*request));
      request->Size = sizeof(*request);
      request->Version = NVX_3D_ABI_VERSION;
      request->BufferId = buffer_id;
      request->ClientToken = device->ClientToken;
      request->Offset = current_offset;
      request->Bytes = chunk;
      memcpy((uint8_t *)request + sizeof(*request), source, chunk);
      input_bytes = sizeof(*request) + chunk;
      if (!Nvx3dValidateUpload(request, input_bytes, allocated_bytes) ||
          !device->escape(device->opaque, NVX_ESCAPE_3D_UPLOAD,
                          input_bytes, request, 0, NULL))
         goto done;
      current_offset += chunk;
      source += chunk;
      remaining -= chunk;
   }
   ok = 1;

done:
   free(request);
   return ok;
}

int
NvxWinsysUploadSpans(NVX_WINSYS_DEVICE *device,
                     const NVX_3D_UPLOAD_SPANS *request,
                     uint32_t allocated_bytes)
{
   uint32_t i, cursor=0;
   uint32_t bytes;
   const uint8_t *data;
   if (!nvx_winsys_ready(device) || !request ||
       request->ClientToken != device->ClientToken)
      return 0;
   bytes = sizeof(*request) + request->DataBytes;
   if (!Nvx3dValidateUploadSpans(request, bytes, allocated_bytes))
      return 0;
   if (device->caps.Features & NVX_3D_FEATURE_UPLOAD_SPANS)
      return device->escape(device->opaque, NVX_ESCAPE_3D_UPLOAD_SPANS,
                            bytes, request, 0, NULL);
   /* Preserve operation with miniports that predate the additive feature. */
   data = (const uint8_t *)(request + 1);
   for (i=0; i<request->Count; i++) {
      if (!NvxWinsysUploadBuffer(device, request->BufferId, allocated_bytes,
                                  request->Spans[i].Offset, data+cursor,
                                  request->Spans[i].Bytes))
         return 0;
      cursor += request->Spans[i].Bytes;
   }
   return 1;
}

int
NvxWinsysDownloadBuffer(NVX_WINSYS_DEVICE *device, uint64_t buffer_id,
                        uint32_t allocated_bytes, uint32_t offset,
                        void *data, uint32_t bytes)
{
   NVX_3D_DOWNLOAD_BUFFER request;
   uint8_t *destination = (uint8_t *)data;
   uint32_t remaining = bytes;
   uint32_t current_offset = offset;

   if (!nvx_winsys_ready(device) ||
       !(device->caps.Features & NVX_3D_FEATURE_DOWNLOAD) ||
       !buffer_id || !data || !bytes || (offset & 3U) || (bytes & 3U) ||
       offset > allocated_bytes || bytes > allocated_bytes - offset)
      return 0;

   while (remaining) {
      uint32_t chunk = remaining;
      if (chunk > NVX_3D_MAX_DOWNLOAD_BYTES)
         chunk = NVX_3D_MAX_DOWNLOAD_BYTES;
      chunk &= ~3U;
      if (!chunk)
         return 0;

      memset(&request, 0, sizeof(request));
      request.Size = sizeof(request);
      request.Version = NVX_3D_ABI_VERSION;
      request.BufferId = buffer_id;
      request.ClientToken = device->ClientToken;
      request.Offset = current_offset;
      request.Bytes = chunk;
      if (!Nvx3dValidateDownload(&request, sizeof(request), chunk,
                                 allocated_bytes) ||
          !device->escape(device->opaque, NVX_ESCAPE_3D_DOWNLOAD,
                          sizeof(request), &request, chunk, destination))
         return 0;
      current_offset += chunk;
      destination += chunk;
      remaining -= chunk;
   }
   return 1;
}

int
NvxWinsysWaitFence(NVX_WINSYS_DEVICE *device, uint64_t fence_value,
                   uint32_t timeout_ms)
{
   NVX_3D_WAIT_FENCE request;
   NVX_3D_WAIT_FENCE result;
   uint64_t profile_start = NVX_PROFILE_TIMER();
   int completed;

   if (!nvx_winsys_ready(device) || !fence_value || timeout_ms > 30000U)
      return 0;
   if (fence_value <= device->CompletedFence) {
      NVX_RECORD_FENCE_WAIT(timeout_ms,
         NVX_PROFILE_ELAPSED(profile_start), 1U, 1U);
      return 1;
   }
   memset(&request, 0, sizeof(request));
   request.Size = sizeof(request);
   request.Version = NVX_3D_ABI_VERSION;
   request.FenceValue = fence_value;
   request.TimeoutMs = timeout_ms;
   memset(&result, 0, sizeof(result));
   completed = device->escape(device->opaque, NVX_ESCAPE_3D_WAIT,
                      sizeof(request), &request, sizeof(result), &result) &&
       result.Size == sizeof(result) &&
       result.Version == NVX_3D_ABI_VERSION &&
       result.Status == NVX_3D_STATUS_SUCCESS &&
       result.FenceValue == fence_value;
   NVX_RECORD_FENCE_WAIT(timeout_ms,
      NVX_PROFILE_ELAPSED(profile_start), (uint32_t)completed, 0U);
   if (completed) {
      if (fence_value > device->CompletedFence)
         device->CompletedFence = fence_value;
      return 1;
   }
   return 0;
}

int
NvxWinsysValidateBatch(NVX_WINSYS_DEVICE *device,
                       const void *batch, uint32_t batch_bytes)
{
   NVX_3D_BATCH_HEADER header;
   uint32_t required_bytes;

   if (!nvx_winsys_ready(device) || !batch ||
       batch_bytes < sizeof(header) ||
       batch_bytes > NVX_3D_MAX_BATCH_BYTES)
      return 0;

   memcpy(&header, batch, sizeof(header));
   if (!Nvx3dBatchRequiredBytes(&header, &required_bytes) ||
       required_bytes != batch_bytes)
      return 0;

   /* The kernel copies and validates this batch. This escape does not submit
    * commands and must not be treated as a pushbuffer kick. */
   return device->escape(device->opaque, NVX_ESCAPE_3D_VALIDATE_BATCH,
                         batch_bytes, batch, 0, NULL);
}

int
NvxWinsysSubmitBatch(NVX_WINSYS_DEVICE *device,
                     void *batch, uint32_t batch_bytes,
                     uint32_t batch_capacity,
                     uint64_t *fence_value)
{
   NVX_3D_BATCH_HEADER header;
   NVX_3D_BATCH_RESULT result;
   NVX_3D_ALLOC_BUFFER allocation, allocation_result;
   NVX_3D_BUFFER_REFERENCE push_reference;
   uint64_t required_bytes, references_bytes, dwords_bytes, relocations_bytes;
   uint64_t profile_start, ring_wait_start = 0, escape_start;
   uint32_t required;
   uint32_t ring_wait_us = 0, escape_us = 0;
   int escape_ok;

   profile_start = NVX_PROFILE_TIMER();

   if (fence_value)
      *fence_value = 0;
   if (!fence_value || !nvx_winsys_ready(device) || !batch ||
       !(device->caps.Features & NVX_3D_FEATURE_NVC0_BATCH_SUBMIT) ||
       !device->NouveauChannelHandle ||
       batch_bytes < sizeof(header) || batch_bytes > NVX_3D_MAX_BATCH_BYTES) {
      fprintf(stderr, "[NVX_WINSYS] SubmitBatch precheck fail ready=%d feat=0x%x ch=0x%x bytes=%u\n",
              nvx_winsys_ready(device), device ? device->caps.Features : 0U,
              device ? device->NouveauChannelHandle : 0U, batch_bytes);
      return 0;
   }
   uint32_t slot_idx = device->NouveauBatchPushIndex %
                       NVX_WINSYS_BATCH_PUSH_SLOTS;
   if (!device->NouveauBatchPushBuffer[slot_idx].BufferId) {
      memset(&allocation, 0, sizeof(allocation));
      allocation.Size = sizeof(allocation);
      allocation.Version = NVX_3D_ABI_VERSION;
      allocation.Usage = NVX_3D_USAGE_GART_BUFFER;
      allocation.Bytes = 68U * 1024U;
      allocation.ClientToken = device->ClientToken;
      if (!NvxWinsysAllocBuffer(device, &allocation, &allocation_result))
         return 0;
      device->NouveauBatchPushBuffer[slot_idx] = allocation_result;
   } else if (device->NouveauBatchLastFence[slot_idx] ==
              NVX_WINSYS_FENCE_QUARANTINED) {
      /* The submit ioctl failed after it may have made this BO visible to the
       * GPU. Keep it allocated and never overwrite/recycle it this session. */
      return 0;
   } else if (device->NouveauBatchLastFence[slot_idx]) {
      if (!NvxWinsysWaitFence(device,
                              device->NouveauBatchLastFence[slot_idx],
                              0U)) {
         ring_wait_start = NVX_PROFILE_TIMER();
         if (!NvxWinsysWaitFence(device,
                                 device->NouveauBatchLastFence[slot_idx],
                                 5000U)) {
            /* Never overwrite a pushbuffer BO while the GPU may still be reading
             * it. A timed-out prior submission must stop this submission path. */
            return 0;
         }
         ring_wait_us = NVX_PROFILE_ELAPSED(ring_wait_start);
      }
   }
   memcpy(&header, batch, sizeof(header));
   if (header.BufferReferenceCount >= NVX_3D_MAX_BATCH_BUFFERS ||
       !Nvx3dBatchRequiredBytes(&header, &required) || required != batch_bytes)
      return 0;
   references_bytes=(uint64_t)header.BufferReferenceCount*
                    sizeof(NVX_3D_BUFFER_REFERENCE);
   dwords_bytes=(uint64_t)header.DwordCount*sizeof(uint32_t);
   relocations_bytes=(uint64_t)header.RelocationCount*sizeof(NVX_3D_RELOCATION);
   required_bytes=(uint64_t)batch_bytes+sizeof(push_reference);
   if (required_bytes > NVX_3D_MAX_BATCH_BYTES || required_bytes > UINT32_MAX ||
       required_bytes > batch_capacity)
      return 0;

   /* The caller owns a reusable max-size translation buffer. Insert the
    * staging BO reference in that buffer instead of allocating and copying
    * the entire batch for every kick. memmove handles the overlapping source
    * and destination ranges. */
   memmove((uint8_t *)batch + sizeof(header) + references_bytes +
              sizeof(push_reference),
           (uint8_t *)batch + sizeof(header) + references_bytes,
           (size_t)(dwords_bytes + relocations_bytes));
   header.BufferReferenceCount++;
   push_reference.BufferId=device->NouveauBatchPushBuffer[slot_idx].BufferId;
   push_reference.Access=NVX_3D_RELOC_WRITE;
   push_reference.Reserved=0;
   memcpy((uint8_t *)batch + sizeof(header) + references_bytes,
          &push_reference, sizeof(push_reference));
   memcpy(batch, &header, sizeof(header));
   memset(&result, 0, sizeof(result));
   escape_start = NVX_PROFILE_TIMER();
   escape_ok = device->escape(device->opaque, NVX_ESCAPE_3D_SUBMIT_BATCH,
                              (uint32_t)required_bytes, batch,
                              sizeof(result), &result);
   escape_us = NVX_PROFILE_ELAPSED(escape_start);
   if (!escape_ok ||
       result.Size != sizeof(result) || result.Version != NVX_3D_ABI_VERSION ||
       !result.FenceValue) {
      fprintf(stderr, "[NVX_WINSYS] SubmitBatch escape fail ok=%d size=%u ver=%u fence=%llu\n",
              escape_ok, result.Size, result.Version, (unsigned long long)result.FenceValue);
      device->NouveauBatchLastFence[slot_idx] =
         NVX_WINSYS_FENCE_QUARANTINED;
      device->NouveauBatchPushIndex = (slot_idx + 1U) %
                                      NVX_WINSYS_BATCH_PUSH_SLOTS;
      return 0;
   }
   device->NouveauBatchLastFence[slot_idx] = result.FenceValue;
   device->NouveauBatchPushIndex = (slot_idx + 1U) %
                                  NVX_WINSYS_BATCH_PUSH_SLOTS;
   if (result.CompletedFence > device->CompletedFence)
      device->CompletedFence = result.CompletedFence;
   *fence_value = result.FenceValue;
   NVX_RECORD_WINSYS_PROFILE(NVX_PROFILE_ELAPSED(profile_start),
                             ring_wait_us, escape_us);
   return 1;
}
int g_nvx_exec_why;
uint32_t g_nvx_exec_dbg[8];


int
NvxWinsysNvkExec(NVX_WINSYS_DEVICE *device, uint32_t channel, uint32_t count,
                 const struct nvx_nvk_exec_entry *entries,
                 uint64_t *fence_out)
{
   uint8_t request[sizeof(NVX_3D_NVK_EXEC) +
                   NVX_3D_NVK_MAX_ENTRIES * sizeof(NVX_3D_NVK_EXEC_ENTRY)];
   NVX_3D_NVK_EXEC header;
   NVX_3D_NVK_EXEC_ENTRY wire[NVX_3D_NVK_MAX_ENTRIES];
   NVX_3D_NVK_EXEC_RESULT result;
   uint32_t i, request_bytes;

   (void)channel; /* one channel per client token in the miniport */
   if (fence_out)
      *fence_out = 0;
   if (!nvx_winsys_ready(device) || !entries || !fence_out || !count ||
       count > NVX_3D_NVK_MAX_ENTRIES || !device->ClientToken ||
       !(device->caps.Features & NVX_3D_FEATURE_NVK_EXEC))
      return (g_nvx_exec_why = 1, 0);
   for (i = 0; i < count; i++) {
      wire[i].GpuVa = entries[i].addr;
      wire[i].Bytes = entries[i].size_B;
      wire[i].Flags = entries[i].flags;
   }
   if (!Nvx3dValidateNvkExecEntries(wire, count))
      return (g_nvx_exec_why = 2, 0);

   memset(&header, 0, sizeof(header));
   header.Size = sizeof(header);
   header.Version = NVX_3D_ABI_VERSION;
   header.ClientToken = device->ClientToken;
   header.Count = count;
   if (!Nvx3dNvkExecRequiredBytes(&header, &request_bytes) ||
       request_bytes > sizeof(request))
      return (g_nvx_exec_why = 3, 0);
   memcpy(request, &header, sizeof(header));
   memcpy(request + sizeof(header), wire, count * sizeof(wire[0]));

   memset(&result, 0, sizeof(result));
   {
      int esc_ok = device->escape(device->opaque, NVX_ESCAPE_3D_NVK_EXEC,
                       request_bytes, request, sizeof(result), &result);
      if (!esc_ok || result.Size != sizeof(result) ||
          result.Version != NVX_3D_ABI_VERSION || !result.FenceValue) {
         g_nvx_exec_dbg[0] = esc_ok; g_nvx_exec_dbg[1] = result.Size;
         g_nvx_exec_dbg[2] = result.Version; g_nvx_exec_dbg[3] = (uint32_t)result.FenceValue;
         g_nvx_exec_dbg[4] = request_bytes; g_nvx_exec_dbg[5] = count;
         return (g_nvx_exec_why = 4, 0);
      }
   }
   if (result.CompletedFence > device->CompletedFence)
      device->CompletedFence = result.CompletedFence;
   *fence_out = result.FenceValue;
   return 1;
}

int
NvxWinsysNvkWait(NVX_WINSYS_DEVICE *device, uint32_t channel, uint64_t fence,
                 uint32_t timeout_ms)
{
   NVX_3D_NVK_WAIT request;
   NVX_3D_NVK_WAIT result;

   (void)channel;
   if (!nvx_winsys_ready(device) || !fence || timeout_ms > 30000U ||
       !device->ClientToken ||
       !(device->caps.Features & NVX_3D_FEATURE_NVK_EXEC))
      return 0;
   /* Fences from one channel retire in order; reuse the shared cache. */
   if (fence <= device->CompletedFence)
      return 1;
   memset(&request, 0, sizeof(request));
   request.Size = sizeof(request);
   request.Version = NVX_3D_ABI_VERSION;
   request.ClientToken = device->ClientToken;
   request.FenceValue = fence;
   request.TimeoutMs = timeout_ms;
   memset(&result, 0, sizeof(result));
   if (!device->escape(device->opaque, NVX_ESCAPE_3D_NVK_WAIT,
                       sizeof(request), &request, sizeof(result), &result) ||
       result.Size != sizeof(result) ||
       result.Version != NVX_3D_ABI_VERSION ||
       result.Status != NVX_3D_STATUS_SUCCESS ||
       result.FenceValue != fence)
      return 0;
   if (fence > device->CompletedFence)
      device->CompletedFence = fence;
   return 1;
}

int
NvxWinsysImportRm(NVX_WINSYS_DEVICE *device, uint32_t rm_memory,
                  uint64_t bytes, uint64_t gpu_va, uint64_t *buffer_id)
{
   NVX_3D_IMPORT_RM request;
   NVX_3D_IMPORT_RM result;

   if (buffer_id)
      *buffer_id = 0;
   if (!nvx_winsys_ready(device) || !buffer_id || !device->ClientToken)
      return 0;
   memset(&request, 0, sizeof(request));
   request.Size = sizeof(request);
   request.Version = NVX_3D_ABI_VERSION;
   request.ClientToken = device->ClientToken;
   request.RmMemory = rm_memory;
   request.Bytes = bytes;
   request.GpuVa = gpu_va;
   if (!Nvx3dValidateImportRm(&request))
      return 0;
   memset(&result, 0, sizeof(result));
   if (!device->escape(device->opaque, NVX_ESCAPE_3D_IMPORT_RM,
                       sizeof(request), &request, sizeof(result), &result) ||
       result.Size != sizeof(result) || !result.BufferId)
      return 0;
   *buffer_id = result.BufferId;
   return 1;
}
