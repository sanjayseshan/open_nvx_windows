#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "nvx_winsys.h"
#include "nvx_nouveau_bo.h"
#include "nvx_nouveau_device.h"
#include "nvx_nouveau_pushbuf.h"
#include "nvx_nouveau_screen.h"

#define MOCK_MAX_BUFFERS 8U

struct mock_buffer {
   uint64_t id;
   uint64_t gpu_va;
   uint64_t client_token;
   uint64_t allocation_token;
   uint32_t bytes;
   uint32_t usage;
   uint32_t width;
   uint32_t height;
   uint32_t pitch_bytes;
   uint32_t tile_mode;
   uint8_t *storage;
};

struct mock_state {
   uint64_t client_token;
   uint64_t next_buffer;
   uint64_t freed_buffer;
   uint64_t waited_fence;
   uint32_t waited_timeout;
   uint64_t submitted_fence;
   uint32_t upload_count;
   uint32_t upload_bytes;
   uint32_t download_count;
   uint32_t download_bytes;
   uint32_t event_count;
   uint32_t events[256];
   int fail_wait;
   int fail_spans;
   uint32_t span_escapes;
   uint32_t rmapi_share_calls;
   uint32_t rmapi_duplicate_calls;
   uint32_t rmapi_calls;
   uint32_t client_open_calls;
   int openrm_caps;
   int fail_rmapi;
   uint32_t nvk_exec_calls;
   uint32_t nvk_wait_calls;
   uint32_t nvk_last_count;
   uint64_t nvk_last_va[2];
   uint32_t nvk_last_flags[2];
   int fail_nvk_exec;
   struct mock_buffer buffers[MOCK_MAX_BUFFERS];
};

enum mock_event {
   MOCK_EVENT_ALLOC = 1,
   MOCK_EVENT_UPLOAD,
   MOCK_EVENT_DOWNLOAD,
   MOCK_EVENT_FREE,
   MOCK_EVENT_WAIT,
   MOCK_EVENT_VALIDATE,
   MOCK_EVENT_SUBMIT
};

static void
record_event(struct mock_state *mock, uint32_t event)
{
   assert(mock->event_count < sizeof(mock->events) / sizeof(mock->events[0]));
   mock->events[mock->event_count++] = event;
}

static struct mock_buffer *
find_buffer(struct mock_state *mock, uint64_t id)
{
   uint32_t i;
   for (i = 0; i < MOCK_MAX_BUFFERS; i++) {
      if (mock->buffers[i].id == id)
         return &mock->buffers[i];
   }
   return NULL;
}

static int
mock_escape(void *opaque, uint32_t escape, uint32_t input_bytes,
            const void *input, uint32_t output_bytes, void *output)
{
   struct mock_state *mock = opaque;

   switch (escape) {
   case NVX_ESCAPE_OPENRM_RMAPI: {
      const NVX_OPENRM_RMAPI_REQUEST *request = input;
      NVX_OPENRM_RMAPI_REQUEST *reply = output;
      mock->rmapi_calls++;
      if (mock->fail_rmapi)
         return 0;
      assert(input_bytes == sizeof(*request));
      assert(output_bytes == sizeof(*reply));
      assert(request->Size == sizeof(*request));
      assert(request->Operation == NVX_OPENRM_RMAPI_SHARE_SCANOUT ||
             request->Operation == NVX_OPENRM_RMAPI_DUP_OBJECT);
      *reply = *request;
      if (request->Operation == NVX_OPENRM_RMAPI_SHARE_SCANOUT) {
         NVX_OPENRM_SHARE_SCANOUT share;
         assert(request->ApiBytes == sizeof(share));
         memcpy(&share, request->Api, sizeof(share));
         assert(share.ClientToken == mock->client_token);
         assert(share.Slot == 1U && share.Reserved == 0U);
         share.SourceClient = 0xE2000000U;
         share.SourceMemory = 0xE2000002U;
         share.Bytes = 0x00800000U;
         memcpy(reply->Api, &share, sizeof(share));
         mock->rmapi_share_calls++;
      } else {
         uint32_t *duplicate = (uint32_t *)reply->Api;
         assert(request->ApiBytes == 28U);
         assert(duplicate[0] == 0x123U);
         assert(duplicate[1] == 0x124U);
         assert((duplicate[2] & 0xff000000U) == 0xE8000000U);
         assert(duplicate[3] == 0xE2000000U);
         assert(duplicate[4] == 0xE2000002U);
         duplicate[6] = 0;
         mock->rmapi_duplicate_calls++;
      }
      return 1;
   }
   case NVX_ESCAPE_3D_CLIENT_OPEN: {
      NVX_3D_CLIENT_SESSION *session = output;
      mock->client_open_calls++;
      assert(input_bytes == sizeof(*session) && output_bytes == sizeof(*session));
      *session = *(const NVX_3D_CLIENT_SESSION *)input;
      assert(Nvx3dValidateClientSession(session, NVX_3D_CLIENT_OPEN));
      session->ClientToken = mock->client_token = 0x123400000077ULL;
      return 1;
   }
   case NVX_ESCAPE_3D_CLIENT_CLOSE: {
      const NVX_3D_CLIENT_SESSION *session = input;
      assert(input_bytes == sizeof(*session) && output_bytes == 0);
      assert(Nvx3dValidateClientSession(session, NVX_3D_CLIENT_CLOSE));
      assert(session->ClientToken == mock->client_token);
      mock->client_token = 0;
      return 1;
   }
   case NVX_ESCAPE_3D_CHANNEL_LEASE: {
      NVX_3D_CHANNEL_LEASE *result = output;
      assert(input_bytes == sizeof(*result) && output_bytes == sizeof(*result));
      *result = *(const NVX_3D_CHANNEL_LEASE *)input;
      assert(Nvx3dValidateChannelLease(result, result->Operation));
      if (result->Operation == NVX_3D_CHANNEL_OPEN) {
         result->ChannelHandle = 0xc56f0002U;
         result->GraphicsObjectHandle = 0xc6970001U;
         result->ComputeObjectHandle = 0xc6970013U;
         result->GraphicsClassEngineId = 0x10U;
         result->ComputeClassEngineId = 0x50U;
         result->M2mfClassEngineId = 0x20U;
         result->CopyClassEngineId = 0x30U;
         result->TwoDClassEngineId = 0x40U;
         result->GraphicsClassId = 0xc697U;
         result->ComputeClassId = 0xc6c0U;
         result->M2mfClassId = 0x9039U;
         result->TwoDClassId = 0x902dU;
         result->CopyClassId = 0xc6b5U;
         result->UserdOffset = 0x1000U;
         result->UserdAperture = 0U;
         result->UserdAttribute = 0U;
         result->GpfifoEntries = 512U;
      }
      return 1;
   }
   case NVX_ESCAPE_3D_QUERY_CAPS: {
      NVX_3D_QUERY_CAPS *caps = output;
      assert(input_bytes == 0 && input == NULL);
      assert(output_bytes >= sizeof(*caps));
      caps->Features = NVX_3D_FEATURE_USER_ALLOC | NVX_3D_FEATURE_UPLOAD |
                       NVX_3D_FEATURE_DOWNLOAD | NVX_3D_FEATURE_GR_CHANNEL |
                       NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT |
                       NVX_3D_FEATURE_NVC0_BATCH_SUBMIT;
      if (mock->openrm_caps)
         caps->Features |= NVX_3D_FEATURE_OPENRM_CLIENT;
      caps->GraphicsClass = 0xc797;
      caps->MaxPushDwords = NVX_3D_MAX_PUSH_DWORDS;
      caps->PageBytes = NVX_3D_PAGE_BYTES;
      caps->MaxBufferBytes = NVX_3D_MAX_BUFFER_BYTES;
      caps->Chipset = 0x170;
      caps->DeviceId = 0x2484;
      caps->VramApertureBytes = NVX_3D_MAX_BUFFER_BYTES;
      caps->GartBytes = 0;
      return 1;
   }
   case NVX_ESCAPE_3D_ALLOC: {
      NVX_3D_ALLOC_BUFFER *request = (NVX_3D_ALLOC_BUFFER *)input;
      NVX_3D_ALLOC_BUFFER *result = output;
      struct mock_buffer *buffer = NULL;
      uint32_t i;
      assert(input_bytes == sizeof(*request));
      assert(output_bytes >= sizeof(*result));
      for (i = 0; i < MOCK_MAX_BUFFERS; i++) {
         struct mock_buffer *existing = &mock->buffers[i];
         if (existing->id && existing->client_token == request->ClientToken &&
             existing->allocation_token == request->AllocationToken) {
            if (existing->bytes != request->Bytes ||
                existing->usage != request->Usage ||
                existing->width != request->Width ||
                existing->height != request->Height ||
                existing->pitch_bytes != request->PitchBytes ||
                existing->tile_mode != request->TileMode)
               return 0;
            *result = *request;
            result->BufferId = existing->id;
            result->GpuVa = existing->gpu_va;
            return 1;
         }
         if (!mock->buffers[i].id) {
            buffer = &mock->buffers[i];
            break;
         }
      }
      assert(buffer != NULL);
      *result = *request;
      result->BufferId = ++mock->next_buffer;
      result->GpuVa = 0x24000000ULL + result->BufferId * 0x100000ULL;
      buffer->id = result->BufferId;
      buffer->gpu_va = result->GpuVa;
      buffer->client_token = result->ClientToken;
      buffer->allocation_token = result->AllocationToken;
      buffer->bytes = request->Bytes;
      buffer->usage = request->Usage;
      buffer->width = request->Width;
      buffer->height = request->Height;
      buffer->pitch_bytes = request->PitchBytes;
      buffer->tile_mode = request->TileMode;
      buffer->storage = calloc(1, buffer->bytes);
      assert(buffer->storage != NULL);
      record_event(mock, MOCK_EVENT_ALLOC);
      return 1;
   }
   case NVX_ESCAPE_3D_MAP_BUFFER: {
      const NVX_3D_MAP_BUFFER *request = input;
      NVX_3D_MAP_BUFFER *result = output;
      struct mock_buffer *buffer = find_buffer(mock, request->BufferId);
      assert(input_bytes == sizeof(*request) && output_bytes == sizeof(*result));
      assert(buffer && (buffer->usage & NVX_3D_USAGE_GART_BUFFER));
      *result = *request;
      result->UserVirtualAddress = (uint64_t)(uintptr_t)buffer->storage;
      return 1;
   }
   case NVX_ESCAPE_3D_UPLOAD_SPANS: {
      const NVX_3D_UPLOAD_SPANS *r=input;
      struct mock_buffer *buffer=find_buffer(mock,r->BufferId);
      uint32_t i,cursor=0;
      assert(buffer && !output_bytes && !output);
      assert(Nvx3dValidateUploadSpans(r,input_bytes,buffer->bytes));
      mock->span_escapes++;
      if(mock->fail_spans) return 0;
      for(i=0;i<r->Count;i++) {
         memcpy(buffer->storage+r->Spans[i].Offset,
                (const uint8_t *)(r+1)+cursor,r->Spans[i].Bytes);
         cursor+=r->Spans[i].Bytes;
      }
      mock->upload_bytes+=cursor;
      mock->upload_count++;
      record_event(mock,MOCK_EVENT_UPLOAD);
      return 1;
   }
   case NVX_ESCAPE_3D_UPLOAD: {
      const NVX_3D_UPLOAD_BUFFER *upload = input;
      struct mock_buffer *buffer = find_buffer(mock, upload->BufferId);
      uint32_t i;
      assert(output_bytes == 0 && output == NULL);
      assert(input_bytes == sizeof(*upload) + upload->Bytes);
      assert(buffer != NULL);
      assert(Nvx3dValidateUpload(upload, input_bytes,
                                buffer->bytes));
      for (i = 0; i < sizeof(upload->Reserved) /
                      sizeof(upload->Reserved[0]); i++)
         assert(upload->Reserved[i] == 0);
      memcpy(buffer->storage + upload->Offset,
             (const uint8_t *)input + sizeof(*upload), upload->Bytes);
      mock->upload_count++;
      mock->upload_bytes += upload->Bytes;
      record_event(mock, MOCK_EVENT_UPLOAD);
      return 1;
   }
   case NVX_ESCAPE_3D_DOWNLOAD: {
      const NVX_3D_DOWNLOAD_BUFFER *download = input;
      struct mock_buffer *buffer = find_buffer(mock, download->BufferId);
      assert(input_bytes == sizeof(*download));
      assert(output && output_bytes == download->Bytes);
      assert(buffer != NULL);
      assert(Nvx3dValidateDownload(download, input_bytes, output_bytes,
                                  buffer->bytes));
      memcpy(output, buffer->storage + download->Offset, download->Bytes);
      mock->download_count++;
      mock->download_bytes += download->Bytes;
      record_event(mock, MOCK_EVENT_DOWNLOAD);
      return 1;
   }
   case NVX_ESCAPE_3D_FREE: {
      const NVX_3D_FREE_BUFFER *request = input;
      struct mock_buffer *buffer = find_buffer(mock, request->BufferId);
      assert(input_bytes == sizeof(*request));
      assert(output_bytes == 0 && output == NULL);
      assert(Nvx3dValidateFree(request));
      assert(buffer != NULL);
      mock->freed_buffer = request->BufferId;
      record_event(mock, MOCK_EVENT_FREE);
      free(buffer->storage);
      memset(buffer, 0, sizeof(*buffer));
      return 1;
   }
   case NVX_ESCAPE_3D_WAIT: {
      const NVX_3D_WAIT_FENCE *request = input;
      NVX_3D_WAIT_FENCE *result = output;
      assert(input_bytes == sizeof(*request));
      assert(output_bytes >= sizeof(*result));
      result->Size = sizeof(*result);
      result->Version = NVX_3D_ABI_VERSION;
      result->FenceValue = request->FenceValue;
      result->Status = mock->fail_wait ? NVX_3D_STATUS_INVALID_PARAMETER :
                                        NVX_3D_STATUS_SUCCESS;
      mock->waited_fence = request->FenceValue;
      mock->waited_timeout = request->TimeoutMs;
      record_event(mock, MOCK_EVENT_WAIT);
      return !mock->fail_wait;
   }
   case NVX_ESCAPE_3D_VALIDATE_BATCH: {
      NVX_3D_BATCH_HEADER header;
      NVX_3D_ALLOC_BUFFER allocations[MOCK_MAX_BUFFERS];
      uint32_t allocation_count = 0;
      uint32_t i;
      assert(input && output_bytes == 0 && output == NULL);
      assert(input_bytes >= sizeof(header));
      memcpy(&header, input, sizeof(header));
      for (i = 0; i < MOCK_MAX_BUFFERS; i++) {
         struct mock_buffer *buffer = &mock->buffers[i];
         NVX_3D_ALLOC_BUFFER *allocation;
         if (!buffer->id || buffer->client_token != header.ClientToken)
            continue;
         allocation = &allocations[allocation_count++];
         memset(allocation, 0, sizeof(*allocation));
         allocation->Size = sizeof(*allocation);
         allocation->Version = NVX_3D_ABI_VERSION;
         allocation->Bytes = buffer->bytes;
         allocation->BufferId = buffer->id;
         allocation->GpuVa = buffer->gpu_va;
         allocation->ClientToken = buffer->client_token;
      }
      record_event(mock, MOCK_EVENT_VALIDATE);
      return Nvx3dValidateNvc0Batch(input, input_bytes, allocations,
                                    allocation_count, header.ClientToken);
   }
   case NVX_ESCAPE_3D_SUBMIT_BATCH: {
      NVX_3D_BATCH_HEADER header;
      NVX_3D_ALLOC_BUFFER allocations[MOCK_MAX_BUFFERS];
      NVX_3D_BATCH_RESULT *result=output;
      uint32_t allocation_count=0,i;
      assert(input&&input_bytes>=sizeof(header));
      assert(output&&output_bytes==sizeof(*result));
      memcpy(&header,input,sizeof(header));
      for(i=0;i<MOCK_MAX_BUFFERS;i++) {
         struct mock_buffer *buffer=&mock->buffers[i];
         NVX_3D_ALLOC_BUFFER *allocation;
         if(!buffer->id||buffer->client_token!=header.ClientToken) continue;
         allocation=&allocations[allocation_count++];
         memset(allocation,0,sizeof(*allocation));
         allocation->BufferId=buffer->id;
         allocation->GpuVa=buffer->gpu_va;
         allocation->Bytes=buffer->bytes;
         allocation->ClientToken=buffer->client_token;
      }
      assert(Nvx3dValidateNvc0Batch(input,input_bytes,allocations,
                                   allocation_count,header.ClientToken));
      memset(result,0,sizeof(*result));
      result->Size=sizeof(*result);
      result->Version=NVX_3D_ABI_VERSION;
      result->FenceValue=++mock->submitted_fence;
      record_event(mock,MOCK_EVENT_SUBMIT);
      return 1;
   }
   case NVX_ESCAPE_3D_NVC0_NATIVE_CLEAR: {
      const NVX_3D_NVC0_CLEAR *request = input;
      NVX_3D_NVC0_CLEAR *result = output;
      struct mock_buffer *buffer = find_buffer(mock, request->BufferId);
      NVX_3D_COLOR_SURFACE_LAYOUT layout;
      uint32_t color;
      assert(input_bytes == sizeof(*request));
      assert(output_bytes == sizeof(*result));
      assert(buffer && buffer->client_token);
      assert(buffer->usage & NVX_3D_USAGE_COLOR_TARGET);
      assert(Nvx3dComputeColorSurfaceLayout(buffer->width, buffer->height,
                                            &layout));
      assert(layout.Bytes <= buffer->bytes);
      assert(Nvx3dValidateNvc0Clear(request, input_bytes,
                                   buffer->client_token, buffer->gpu_va,
                                   buffer->bytes, buffer->width,
                                   buffer->height, buffer->pitch_bytes,
                                   buffer->tile_mode, &color));
      *result = *request;
      result->FenceValue = ++mock->submitted_fence;
      record_event(mock, MOCK_EVENT_SUBMIT);
      return 1;
   }
   case NVX_ESCAPE_3D_NVK_EXEC: {
      NVX_3D_NVK_EXEC header;
      const NVX_3D_NVK_EXEC_ENTRY *entries;
      NVX_3D_NVK_EXEC_RESULT *result = output;
      uint32_t expected;
      assert(input && input_bytes >= sizeof(header));
      assert(output && output_bytes == sizeof(*result));
      memcpy(&header, input, sizeof(header));
      assert(Nvx3dNvkExecRequiredBytes(&header, &expected));
      assert(expected == input_bytes);
      assert(header.ClientToken == mock->client_token);
      entries = (const NVX_3D_NVK_EXEC_ENTRY *)((const uint8_t *)input +
                                                 sizeof(header));
      assert(Nvx3dValidateNvkExecEntries(entries, header.Count));
      mock->nvk_exec_calls++;
      mock->nvk_last_count = header.Count;
      mock->nvk_last_va[0] = entries[0].GpuVa;
      mock->nvk_last_flags[0] = entries[0].Flags;
      if (header.Count > 1) {
         mock->nvk_last_va[1] = entries[1].GpuVa;
         mock->nvk_last_flags[1] = entries[1].Flags;
      }
      if (mock->fail_nvk_exec)
         return 0;
      memset(result, 0, sizeof(*result));
      result->Size = sizeof(*result);
      result->Version = NVX_3D_ABI_VERSION;
      result->FenceValue = ++mock->submitted_fence;
      return 1;
   }
   case NVX_ESCAPE_3D_NVK_WAIT: {
      const NVX_3D_NVK_WAIT *request = input;
      NVX_3D_NVK_WAIT *result = output;
      assert(input_bytes == sizeof(*request));
      assert(output_bytes >= sizeof(*result));
      assert(Nvx3dValidateNvkWait(request));
      assert(request->ClientToken == mock->client_token);
      mock->nvk_wait_calls++;
      *result = *request;
      result->Status = mock->fail_wait ? NVX_3D_STATUS_INVALID_PARAMETER :
                                        NVX_3D_STATUS_SUCCESS;
      return !mock->fail_wait;
   }
   default:
      assert(!"unexpected escape");
      return 0;
   }
}

int
main(void)
{
   NVX_WINSYS_DEVICE device;
   NVX_NOUVEAU_DEVICE nouveau_device;
   NVX_NOUVEAU_SCREEN nouveau_screen;
   struct mock_state mock = {0};
   NVX_3D_ALLOC_BUFFER request = {0}, result;
   uint8_t *data;
   const uint32_t bytes = NVX_3D_MAX_UPLOAD_BYTES * 2U + 8192U;

   /* OpenRM can advertise USER_ALLOC and UPLOAD too. Its explicit backend bit
    * must still route initialization through RMAPI, never the legacy client.
    */
   {
      NVX_WINSYS_DEVICE openrm_device;
      struct mock_state openrm_mock = { .openrm_caps = 1, .fail_rmapi = 1 };
      assert(!NvxWinsysInit(&openrm_device, mock_escape, &openrm_mock));
      assert(openrm_mock.rmapi_calls == 1U);
      assert(openrm_mock.client_open_calls == 0U);
   }

   assert(NvxWinsysInit(&device, mock_escape, &mock));
   assert(device.ClientToken == mock.client_token);
   assert(device.caps.GraphicsClass == 0xc797);
   {
      NVX_WINSYS_DEVICE share_device = {0};
      uint32_t memory = 0;
      uint64_t shared_bytes = 0;
      share_device.escape = mock_escape;
      share_device.opaque = &mock;
      share_device.ClientToken = device.ClientToken;
      share_device.OpenRmClientHandle = 0x123U;
      share_device.OpenRmDeviceHandle = 0x124U;
      share_device.OpenRmReady = 1U;
      assert(NvxWinsysOpenRmShareScanout(&share_device, 1U,
                                         &memory, &shared_bytes));
      assert((memory & 0xff000000U) == 0xE8000000U);
      assert(shared_bytes == 0x00800000U);
      assert(mock.rmapi_share_calls == 1U);
      assert(mock.rmapi_duplicate_calls == 1U);
   }
   {
      uint32_t bytes = (uint32_t)(sizeof(NVX_3D_BATCH_HEADER) +
          4U * sizeof(uint32_t));
      uint8_t batch[sizeof(NVX_3D_BATCH_HEADER) +
          4U * sizeof(uint32_t)] = {0};
      NVX_3D_BATCH_HEADER header = {0};
      uint64_t fence = 0;
      header.Size = sizeof(header);
      header.Version = NVX_3D_ABI_VERSION;
      header.DwordCount = 4U;
      header.ClientToken = device.ClientToken;
      memcpy(batch, &header, sizeof(header));
      device.caps.Features &= ~NVX_3D_FEATURE_NVC0_BATCH_SUBMIT;
      assert(!NvxWinsysSubmitBatch(&device, batch, bytes, bytes, &fence));
      assert(mock.event_count == 0U);
      device.caps.Features |= NVX_3D_FEATURE_NVC0_BATCH_SUBMIT;
      header.ClientToken = device.ClientToken;
      memcpy(batch, &header, sizeof(header));
      assert(!NvxWinsysSubmitBatch(&device, batch, bytes, bytes, &fence));
      assert(mock.event_count == 0U);
      device.caps.Features |= NVX_3D_FEATURE_NVC0_BATCH_SUBMIT;
   }
   device.caps.Features &= ~NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT;
   assert(NvxWinsysOpenNouveauChannel(&device));
   assert(device.NouveauChannelHandle == 0xc56f0002U &&
          device.NouveauGraphicsObjectHandle == 0xc6970001U &&
          device.NouveauObjectBindingCount == 5U &&
          device.NouveauObjectBindings[0].ClassEngineId == 0x10U &&
          device.NouveauObjectBindings[1].ClassEngineId == 0x50U &&
          device.NouveauObjectBindings[2].ClassEngineId == 0x20U &&
          device.NouveauObjectBindings[3].ClassEngineId == 0x40U &&
          device.NouveauObjectBindings[4].ClassEngineId == 0x30U &&
          device.NouveauComputeObjectHandle == 0xc6970013U);
   assert(NvxWinsysCloseNouveauChannel(&device));
   assert(!device.NouveauChannelHandle &&
          !device.NouveauGraphicsObjectHandle &&
          !device.NouveauComputeObjectHandle);
   device.caps.Features |= NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT;
   assert(NvxNouveauDeviceInitFromWinsys(&nouveau_device, &device));
   assert(NvxNouveauScreenInit(&nouveau_screen, &nouveau_device,
                               0x123400000077ULL));
   assert(nouveau_screen.initialized &&
          nouveau_screen.graphics_class == 0xc797 &&
          nouveau_screen.pushbuf.device == &nouveau_device.winsys &&
          nouveau_screen.pushbuf.client_token == 0x123400000077ULL);
   {
      NVX_NOUVEAU_SCREEN rejected_screen = {0};
      assert(!NvxNouveauScreenInit(&rejected_screen, &nouveau_device,
                                   0x123400000078ULL));
      assert(!rejected_screen.initialized);
   }
   NvxNouveauScreenDestroy(&nouveau_screen);
   assert(!nouveau_screen.initialized);
   assert(nouveau_device.chipset == 0x170 &&
          nouveau_device.class_3d == 0xc797 &&
          nouveau_device.device_id == 0x2484 &&
          nouveau_device.vram_aperture_bytes == NVX_3D_MAX_BUFFER_BYTES &&
          nouveau_device.gart_size == 0);
   {
      NVX_WINSYS_DEVICE unsupported = device;
      unsupported.caps.DeviceId = 0x2487;
      unsupported.caps.Chipset = 0x180;
      unsupported.caps.GraphicsClass = 0xc997; /* Ada is deferred for 3D. */
      assert(!NvxNouveauDeviceInitFromWinsys(&nouveau_device, &unsupported));
      unsupported = device;
      unsupported.caps.Chipset = 0x180;
      unsupported.caps.GraphicsClass = 0xc997;
      assert(!NvxNouveauDeviceInitFromWinsys(&nouveau_device, &unsupported));
      unsupported = device;
      unsupported.caps.Features &= ~NVX_3D_FEATURE_DOWNLOAD;
      assert(!NvxNouveauDeviceInitFromWinsys(&nouveau_device, &unsupported));
   }

   request.Size = sizeof(request);
   request.Version = NVX_3D_ABI_VERSION;
   request.Usage = 1;
   request.Bytes = bytes;
   request.ClientToken = device.ClientToken;
   assert(NvxWinsysAllocBuffer(&device, &request, &result));
   assert(result.BufferId == 1 && result.GpuVa != 0);

   data = malloc(bytes);
   assert(data != NULL);
   memset(data, 0x5a, bytes);
   assert(NvxWinsysUploadBuffer(&device, result.BufferId, result.Bytes,
                                0, data, bytes));
   assert(mock.upload_count == 3 && mock.upload_bytes == bytes);
   {
      uint8_t *downloaded = malloc(bytes);
      assert(downloaded != NULL);
      memset(downloaded, 0, bytes);
      assert(NvxWinsysDownloadBuffer(&device, result.BufferId, result.Bytes,
                                     0, downloaded, bytes));
      assert(memcmp(data, downloaded, bytes) == 0);
      assert(mock.download_count ==
             (bytes + NVX_3D_MAX_DOWNLOAD_BYTES - 1U) /
             NVX_3D_MAX_DOWNLOAD_BYTES);
      assert(mock.download_bytes == bytes);
      assert(!NvxWinsysDownloadBuffer(&device, result.BufferId, result.Bytes,
                                     result.Bytes - 4, downloaded, 8));
      assert(!NvxWinsysDownloadBuffer(&device, result.BufferId, result.Bytes,
                                     2, downloaded, 4));
      free(downloaded);
   }
   assert(!NvxWinsysUploadBuffer(&device, result.BufferId, result.Bytes,
                                 result.Bytes - 4, data, 8));
   assert(!NvxWinsysUploadBuffer(&device, result.BufferId, result.Bytes,
                                 2, data, 4));
   free(data);

   assert(NvxWinsysWaitFence(&device, 42, 1000));
   assert(mock.waited_fence == 42);
   assert(device.CompletedFence == 42);
   /* Fast-path: fence <= CompletedFence returns immediately without kernel escape */
   assert(NvxWinsysWaitFence(&device, 42, 0));
   assert(mock.waited_timeout == 1000);
   /* Waiting on higher fence triggers escape */
   assert(NvxWinsysWaitFence(&device, 43, 0));
   assert(mock.waited_fence == 43);
   assert(mock.waited_timeout == 0);
   mock.fail_wait = 1;
   assert(!NvxWinsysWaitFence(&device, 44, 0));
   assert(mock.waited_fence == 44);
   assert(mock.waited_timeout == 0);
   mock.fail_wait = 0;
   assert(NvxWinsysFreeBuffer(&device, result.BufferId));
   assert(mock.freed_buffer == result.BufferId);

   {
      NVX_3D_ALLOC_BUFFER second;
      assert(NvxWinsysAllocBuffer(&device, &request, &second));
      assert(second.BufferId != result.BufferId &&
             second.ClientToken == result.ClientToken &&
             second.AllocationToken != result.AllocationToken);
      assert(NvxWinsysFreeBuffer(&device, second.BufferId));
   }

   {
      NVX_WINSYS_DEVICE clone = device;
      NVX_3D_ALLOC_BUFFER original_result, clone_result;
      NVX_3D_ALLOC_BUFFER original_request = request;
      NVX_3D_ALLOC_BUFFER clone_request = request;
      original_request.Bytes = 4096;
      original_request.ClientToken = device.ClientToken;
      clone_request.Bytes = 8192;
      clone_request.ClientToken = clone.ClientToken;
      assert(NvxWinsysAllocBuffer(&device, &original_request,
                                  &original_result));
      assert(NvxWinsysAllocBuffer(&clone, &clone_request, &clone_result));
      assert(original_result.AllocationToken != clone_result.AllocationToken);
      assert(original_result.Bytes == 4096 && clone_result.Bytes == 8192);
      assert(NvxWinsysFreeBuffer(&device, original_result.BufferId));
      assert(NvxWinsysFreeBuffer(&clone, clone_result.BufferId));
   }

   request.Bytes--;
   request.ClientToken++;
   assert(!NvxWinsysAllocBuffer(&device, &request, &result));

   {
      NVX_3D_ALLOC_BUFFER description = {0};
      NVX_NOUVEAU_BO bo;
      NVX_NOUVEAU_RELOCATION relocation;
      uint8_t *mapped;
      uint64_t gpu_va;
      uint32_t command_dwords[3] = { 0x20010000U, 0, 0x00000000U };

      description.Usage = 1;
      description.Bytes = 4096;
      assert(NvxNouveauBoCreate(&device, &description,
                                device.ClientToken, &bo));
      assert(bo.allocation.BufferId == 5 && bo.references == 1);
      {
         NVX_NOUVEAU_BO rejected;
         assert(!NvxNouveauBoCreate(&device, &description,
                                    device.ClientToken + 1U, &rejected));
         assert(!rejected.references);
      }
      assert(NvxNouveauBoMarkUsed(&bo, 77));
      assert(!NvxNouveauBoMarkUsed(&bo, 76));
      assert(NvxNouveauBoGetAddress(&bo, 16, 64,
                                   NVX_NOUVEAU_BO_READ, &gpu_va));
      assert(gpu_va == bo.allocation.GpuVa + 16);
      assert(NvxNouveauBoGetAddress(&bo, bo.allocation.Bytes - 4, 4,
                                   NVX_NOUVEAU_BO_WRITE, &gpu_va));
      assert(gpu_va == bo.allocation.GpuVa + bo.allocation.Bytes - 4);
      memset(&relocation, 0xFF, sizeof(relocation));
      assert(NvxNouveauBoBuildRelocation(&bo, command_dwords, 3, 1,
                                        128, 256, NVX_NOUVEAU_BO_READ |
                                        NVX_NOUVEAU_BO_WRITE, &relocation));
      assert(relocation.CommandWord == 1 &&
             relocation.Access == (NVX_NOUVEAU_BO_READ |
                                   NVX_NOUVEAU_BO_WRITE) &&
             relocation.BufferId == bo.allocation.BufferId &&
             relocation.BufferOffset == 128 && relocation.Bytes == 256 &&
             relocation.Reserved[0] == 0 && relocation.Reserved[1] == 0);
      assert(Nvx3dValidateRelocation(&relocation, 3, &bo.allocation));
      assert(!Nvx3dValidateRelocation(&relocation, 1, &bo.allocation));
      relocation.Reserved[0] = 1;
      assert(!Nvx3dValidateRelocation(&relocation, 3, &bo.allocation));
      assert(!NvxNouveauBoBuildRelocation(&bo, command_dwords, 3, 3,
                                         128, 256, NVX_NOUVEAU_BO_READ,
                                         &relocation));
      assert(relocation.BufferId == 0 && relocation.Bytes == 0);
      assert(!NvxNouveauBoBuildRelocation(&bo, command_dwords, 3, 1,
                                         bo.allocation.Bytes - 3, 8,
                                         NVX_NOUVEAU_BO_READ, &relocation));
      assert(relocation.BufferId == 0);
      gpu_va = UINT64_MAX;
      assert(!NvxNouveauBoGetAddress(&bo, bo.allocation.Bytes - 3, 4,
                                    NVX_NOUVEAU_BO_READ, &gpu_va));
      assert(gpu_va == 0);
      assert(!NvxNouveauBoGetAddress(&bo, 0, 0, NVX_NOUVEAU_BO_READ,
                                    &gpu_va));
      assert(!NvxNouveauBoGetAddress(&bo, 0, 4, 0, &gpu_va));
      {
         NVX_NOUVEAU_BO invalid = bo;
         invalid.allocation.GpuVa = UINT64_MAX - 7;
         assert(!NvxNouveauBoGetAddress(&invalid, 4, 8,
                                       NVX_NOUVEAU_BO_READ, &gpu_va));
         assert(gpu_va == 0);
      }

      {
         NVX_NOUVEAU_PUSHBUF push;
         uint32_t packet[6];
         packet[0] = Nvx3dNvc0SeqHeader(0x0100U, 2U);
         packet[1] = 0;
         packet[2] = 0;
         packet[3] = Nvx3dNvc0ImmediateHeader(0x0104U, 1U);
         packet[4] = Nvx3dNvc0NonIncHeader(0x0108U, 1U);
         packet[5] = 0;
         assert(NvxNouveauPushbufInit(&push, &device,
                                      bo.allocation.ClientToken));
         assert(NvxNouveauPushbufAppend(&push, packet, 6));
         assert(NvxNouveauPushbufRelocate(&push, &bo, 1, 128, 4,
                                          NVX_NOUVEAU_BO_READ));
         assert(NvxNouveauPushbufRelocate(&push, &bo, 5, 256, 4,
                                          NVX_NOUVEAU_BO_WRITE));
         mock.event_count = 0;
         assert(NvxNouveauPushbufValidate(&push));
         assert(mock.event_count == 1 &&
                mock.events[0] == MOCK_EVENT_VALIDATE);
         push.dwords[0] = 0;
         assert(!NvxNouveauPushbufValidate(&push));
         assert(!NvxNouveauPushbufAppend(&push, packet,
                                          NVX_3D_MAX_PUSH_DWORDS));
         NvxNouveauPushbufReset(&push);
         assert(push.dword_count == 0 && push.relocation_count == 0);
         NvxNouveauPushbufDestroy(&push);
      }

      mock.event_count = 0;
      mock.fail_wait = 1;
      assert(NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_READ) == NULL);
      assert(mock.event_count == 1 && mock.events[0] == MOCK_EVENT_WAIT);
      mock.fail_wait = 0;

      mapped = NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_READ);
      assert(mapped && mock.waited_fence == 77);
      assert(mock.event_count >= 3 &&
             mock.events[1] == MOCK_EVENT_WAIT &&
             mock.events[2] == MOCK_EVENT_DOWNLOAD);
      assert(mock.download_bytes == bytes + 4096);
      assert(NvxNouveauBoUnmap(&bo));

      mapped = NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_READ |
                                    NVX_NOUVEAU_BO_WRITE);
      assert(mapped);
      mapped[0] = 0xA5;
      assert(NvxNouveauBoUnmap(&bo));
      assert(find_buffer(&mock, bo.allocation.BufferId)->storage[0] == 0xA5);
      assert(mock.upload_bytes == bytes + 4);

      mapped = NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_WRITE);
      assert(mapped && mapped[0] == 0xA5 && mapped[1] == 0);
      mapped[1] = 0x5A;
      assert(NvxNouveauBoUnmap(&bo));
      assert(find_buffer(&mock, bo.allocation.BufferId)->storage[0] == 0xA5 &&
             find_buffer(&mock, bo.allocation.BufferId)->storage[1] == 0x5A);
      assert(mock.download_bytes == bytes + 12288);
      assert(mock.upload_bytes == bytes + 8);

      mapped = NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_WRITE);
      assert(mapped);
      mapped[2] = 0x3C;
      mock.event_count = 0;
      assert(NvxNouveauBoFlush(&bo));
      /* bo->last_fence was 77, which was already completed in the earlier wait,
       * so NvxWinsysWaitFence hits the fast-path without generating a kernel WAIT event. */
      assert(mock.event_count == 1 && mock.events[0] == MOCK_EVENT_UPLOAD);
      assert(find_buffer(&mock, bo.allocation.BufferId)->storage[2] == 0x3C);
      assert(bo.map_count == 1 && bo.shadow == mapped);
      /* Simulate a render-target write by the GPU while Mesa keeps its CPU
       * shadow mapped. A later read-prep must wait and refresh that shadow. */
      find_buffer(&mock, bo.allocation.BufferId)->storage[0] = 0xD7;
      assert(NvxNouveauBoMarkUsed(&bo, 78));
      mock.event_count = 0;
      assert(NvxNouveauBoRefreshRead(&bo));
      assert(mapped[0] == 0xD7 && mock.waited_fence == 78);
      assert(mock.event_count == 2 &&
             mock.events[0] == MOCK_EVENT_WAIT &&
             mock.events[1] == MOCK_EVENT_DOWNLOAD);
      assert(NvxNouveauBoUnmap(&bo));
      mapped = NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_READ);
      assert(mapped);
      find_buffer(&mock, bo.allocation.BufferId)->storage[1] = 0xE9;
      assert(NvxNouveauBoMarkUsed(&bo, 79));
      mock.event_count = 0;
      assert(NvxNouveauBoRefreshReadIfStale(&bo));
      assert(mapped[1] == 0xE9 && mock.waited_fence == 79);
      assert(mock.event_count == 2 &&
             mock.events[0] == MOCK_EVENT_WAIT &&
             mock.events[1] == MOCK_EVENT_DOWNLOAD);
      assert(NvxNouveauBoUnmap(&bo));
      mapped = NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_WRITE);
      assert(mapped);
      mapped[2] = 0xA4;
      assert(NvxNouveauBoFlush(&bo));
      assert(find_buffer(&mock, bo.allocation.BufferId)->storage[2] == 0xA4);
      assert(NvxNouveauBoUnmap(&bo));
      assert(NvxNouveauBoFlush(&bo));

      /* Upstream BO_MAP(access=0) arrives as READ in the XP adapter, but
       * still permits writes. Publish those changes without replacing GPU
       * words elsewhere in the same mapped BO. */
      mapped = NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_READ);
      assert(mapped);
      {
         uint32_t before = mock.upload_bytes;
         struct mock_buffer *backing = find_buffer(&mock, bo.allocation.BufferId);
         mapped[64] = 0xB6;
         backing->storage[128] = 0xC7;
         assert(NvxNouveauBoMarkUsed(&bo, 80));
         assert(NvxNouveauBoFlush(&bo));
         assert(backing->storage[64] == 0xB6);
         assert(backing->storage[128] == 0xC7);
         assert(mock.upload_bytes == before + 4);
         assert(NvxNouveauBoFlush(&bo));
         assert(mock.upload_bytes == before + 4);
         assert(bo.shadow_fence < bo.last_fence);
         assert(NvxNouveauBoRefreshRead(&bo));
         assert(mapped[128] == 0xC7);
         /* Refresh must merge GPU words without dropping pending CPU data. */
         mapped[192] = 0xD8;
         backing->storage[256] = 0xE9;
         assert(NvxNouveauBoMarkUsed(&bo, 81));
         assert(NvxNouveauBoRefreshRead(&bo));
         assert(mapped[192] == 0xD8 && mapped[256] == 0xE9);
         assert(NvxNouveauBoFlush(&bo));
         assert(backing->storage[192] == 0xD8 && backing->storage[256] == 0xE9);
         assert(NvxNouveauBoMarkUsed(&bo, 82));
      }
      assert(NvxNouveauBoUnmap(&bo));

      NvxNouveauBoReference(&bo);
      assert(bo.references == 2);
      assert(NvxNouveauBoDestroy(&bo));
      assert(bo.references == 1 && mock.freed_buffer == 4);
      mock.event_count = 0;
      mock.fail_wait = 1;
      assert(!NvxNouveauBoDestroy(&bo));
      assert(bo.references == 1 && mock.freed_buffer == 4);
      assert(mock.event_count == 1 && mock.events[0] == MOCK_EVENT_WAIT);
      mock.fail_wait = 0;
      mock.event_count = 0;
      assert(NvxNouveauBoDestroy(&bo));
      assert(mock.freed_buffer == 5);
      assert(mock.event_count == 2 &&
             mock.events[0] == MOCK_EVENT_WAIT &&
             mock.events[1] == MOCK_EVENT_FREE);
   }

   {
      NVX_3D_ALLOC_BUFFER description = {0};
      NVX_NOUVEAU_BO first, second;
      uint8_t *mapped;
      struct mock_buffer *first_storage, *second_storage;
      uint32_t downloads_before;

      description.Usage = 1;
      description.Bytes = 4096;
      assert(NvxNouveauBoCreate(&device, &description,
                                device.ClientToken, &first));
      description.Bytes = 8192;
      assert(NvxNouveauBoCreate(&device, &description,
                                device.ClientToken, &second));
      assert(first.allocation.BufferId != second.allocation.BufferId);
      assert(first.allocation.GpuVa != second.allocation.GpuVa);

      downloads_before = mock.download_count;
      /* Undefined initial GPU storage must become the same zero image as
       * the newly mapped shadow, including CPU stores of zero. */
      find_buffer(&mock, first.allocation.BufferId)->storage[8] = 0xA5;
      mapped = NvxNouveauBoMap(&first, NVX_NOUVEAU_BO_WRITE);
      assert(mapped && mapped[0] == 0 && mapped[1] == 0);
      assert(mock.download_count == downloads_before);
      mapped[0] = 0x31;
      assert(NvxNouveauBoUnmap(&first));
      assert(find_buffer(&mock, first.allocation.BufferId)->storage[8] == 0);
      assert(mock.download_count == downloads_before);
      mapped = NvxNouveauBoMap(&second, NVX_NOUVEAU_BO_WRITE);
      assert(mapped && mapped[0] == 0);
      assert(mock.download_count == downloads_before);
      mapped[0] = 0x72;
      assert(NvxNouveauBoUnmap(&second));

      first_storage = find_buffer(&mock, first.allocation.BufferId);
      second_storage = find_buffer(&mock, second.allocation.BufferId);
      assert(first_storage && second_storage);
      assert(first_storage->storage[0] == 0x31);
      assert(second_storage->storage[0] == 0x72);
      assert(first_storage->bytes == 4096 && second_storage->bytes == 8192);

      assert(NvxNouveauBoMarkUsed(&first, 83));
      assert(NvxNouveauBoMarkUsed(&second, 84));
      mock.event_count = 0;
      assert(NvxNouveauBoDestroy(&first));
      assert(mock.event_count == 2 &&
             mock.events[0] == MOCK_EVENT_WAIT &&
             mock.events[1] == MOCK_EVENT_FREE);
      assert(find_buffer(&mock, second.allocation.BufferId) != NULL);
      mock.event_count = 0;
      assert(NvxNouveauBoDestroy(&second));
      assert(mock.event_count == 2 &&
             mock.events[0] == MOCK_EVENT_WAIT &&
             mock.events[1] == MOCK_EVENT_FREE);
   }

   {
      NVX_3D_ALLOC_BUFFER description = {0};
      NVX_3D_COLOR_SURFACE_LAYOUT layout;
      NVX_NOUVEAU_BO target;
      uint64_t submitted_fence = 0;
      uint32_t d[ NVX_3D_NVC0_CLEAR_DWORDS ] = {0};
      uint32_t color_bits[4] = {0x3f000000U, 0x3e800000U,
                                0x3f800000U, 0x3f800000U};
      uint32_t i;

      assert(Nvx3dComputeColorSurfaceLayout(64, 16, &layout));
      description.Usage = NVX_3D_USAGE_COLOR_TARGET;
      description.Bytes = layout.Bytes;
      description.Width = layout.Width;
      description.Height = layout.Height;
      description.PitchBytes = layout.PitchBytes;
      description.TileMode = layout.TileMode;
      assert(NvxNouveauScreenInit(&nouveau_screen, &nouveau_device,
                                  device.ClientToken));
      assert(NvxNouveauScreenAllocBuffer(&nouveau_screen, &description,
                                         &target));
      {
         uint8_t *mapped = NvxNouveauScreenMapBuffer(
            &nouveau_screen, &target, NVX_NOUVEAU_BO_WRITE);
         assert(mapped);
         mapped[0] = 0x5c;
         assert(NvxNouveauScreenUnmapBuffer(&nouveau_screen, &target));
      }
      d[0] = Nvx3dNvc0SeqHeader(0x0d80U, 4U);
      for (i = 0; i < 4; i++) d[1 + i] = color_bits[i];
      d[5] = Nvx3dNvc0SeqHeader(0x0ff4U, 2U);
      d[6] = layout.Width << 16; d[7] = layout.Height << 16;
      d[8] = Nvx3dNvc0SeqHeader(0x0d6cU, 2U);
      d[9] = layout.Width << 16; d[10] = layout.Height << 16;
      d[11] = Nvx3dNvc0SeqHeader(0x10f8U, 1U); d[12] = 0x10U;
      d[13] = Nvx3dNvc0SeqHeader(0x121cU, 1U); d[14] = 1U;
      d[15] = Nvx3dNvc0SeqHeader(0x0800U, 9U);
      d[16] = (uint32_t)(target.allocation.GpuVa >> 32);
      d[17] = (uint32_t)target.allocation.GpuVa;
      d[18] = layout.Width; d[19] = layout.Height;
      d[20] = 0xcfU; d[21] = layout.TileMode; d[22] = 1U;
      d[23] = layout.Bytes / 4U;
      d[25] = Nvx3dNvc0ImmediateHeader(0x15d0U, 0U);
      d[26] = Nvx3dNvc0NonIncHeader(0x19d0U, 1U); d[27] = 0x3cU;
      mock.event_count = 0;
      assert(NvxNouveauScreenSubmitNvc0Clear(&nouveau_screen, &target, d,
                                             NVX_3D_NVC0_CLEAR_DWORDS,
                                             &submitted_fence));
      assert(submitted_fence == mock.submitted_fence);
      assert(target.last_fence == mock.submitted_fence);
      assert(mock.event_count == 2 &&
             mock.events[0] == MOCK_EVENT_VALIDATE &&
             mock.events[1] == MOCK_EVENT_SUBMIT);
      d[0] = 0;
      mock.event_count = 0;
      assert(!NvxNouveauScreenSubmitNvc0Clear(&nouveau_screen, &target, d,
                                              NVX_3D_NVC0_CLEAR_DWORDS,
                                              &submitted_fence));
      assert(submitted_fence == 0);
      assert(mock.event_count == 1 &&
             mock.events[0] == MOCK_EVENT_VALIDATE);
      /* Free before destroying screen state so the resource still has a
       * live session and device through its final fence wait. */
      assert(NvxNouveauScreenFreeBuffer(&nouveau_screen, &target));
      NvxNouveauScreenDestroy(&nouveau_screen);
   }

   /* A directly mapped GART BO has no shadow baseline. CPU_PREP/read maps
    * must wait for GPU writes without attempting a shadow download. */
   {
      NVX_3D_ALLOC_BUFFER description = {0};
      NVX_NOUVEAU_BO bo;
      struct mock_buffer *gpu;
      uint8_t *mapped;
      uint32_t downloads = mock.download_count;
      uint32_t features = device.caps.Features;
      device.caps.Features |= NVX_3D_FEATURE_DIRECT_MAP;
      description.Usage = NVX_3D_USAGE_GART_BUFFER;
      description.Bytes = 4096;
      assert(NvxNouveauBoCreate(&device, &description, device.ClientToken, &bo));
      gpu = find_buffer(&mock, bo.allocation.BufferId);
      mapped = NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_WRITE);
      assert(mapped == gpu->storage && bo.direct_mapped && !bo.shadow_base);
      assert(NvxNouveauBoMarkUsed(&bo, 100));
      gpu->storage[128] = 0xa5;
      mock.fail_wait = 1;
      assert(!NvxNouveauBoRefreshRead(&bo));
      assert(bo.shadow_fence != 100);
      mock.fail_wait = 0;
      assert(NvxNouveauBoRefreshRead(&bo));
      assert(bo.shadow_fence == 100 && mapped[128] == 0xa5);
      assert(NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_READ) == mapped);
      assert(NvxNouveauBoUnmap(&bo));
      assert(NvxNouveauBoUnmap(&bo));
      assert(NvxNouveauBoMap(&bo, NVX_NOUVEAU_BO_READ) == mapped);
      assert(mock.download_count == downloads && !bo.shadow_base);
      assert(NvxNouveauBoUnmap(&bo));
      assert(NvxNouveauBoDestroy(&bo));
      device.caps.Features = features;
   }

   /* Sparse CPU writes must use one escape without clobbering bytes written
    * by the GPU between them; a rejected packet must remain dirty. */
   {
      NVX_3D_ALLOC_BUFFER description={0};
      NVX_NOUVEAU_BO bo;
      struct mock_buffer *gpu;
      uint8_t *mapped;
      uint32_t previous;
      device.caps.Features|=NVX_3D_FEATURE_UPLOAD_SPANS;
      description.Usage=NVX_3D_USAGE_GART_BUFFER;description.Bytes=131072;
      assert(NvxNouveauBoCreate(&device,&description,device.ClientToken,&bo));
      mapped=NvxNouveauBoMap(&bo,NVX_NOUVEAU_BO_WRITE);
      assert(mapped);
      /* Publish initial contents before simulating independent GPU writes. */
      assert(NvxNouveauBoFlush(&bo));
      gpu=find_buffer(&mock,bo.allocation.BufferId);assert(gpu);
      gpu->storage[128]=0xab;
      mapped[0]=0x12;mapped[4092]=0x34;
      previous=mock.span_escapes;
      assert(NvxNouveauBoFlush(&bo));
      assert(mock.span_escapes==previous+1);
      assert(gpu->storage[0]==0x12 && gpu->storage[4092]==0x34);
      assert(gpu->storage[128]==0xab);
      previous=mock.span_escapes;
      assert(NvxNouveauBoFlush(&bo));
      assert(mock.span_escapes==previous);
      mapped[4]=0x56;mock.fail_spans=1;
      assert(!NvxNouveauBoFlush(&bo));
      assert(bo.shadow_base[4]!=0x56 && gpu->storage[4]!=0x56);
      mock.fail_spans=0;
      assert(NvxNouveauBoFlush(&bo));
      assert(gpu->storage[4]==0x56);
      /* More than 64 disjoint writes and >60 KiB exercise packet splitting. */
      for(previous=0;previous<200;previous++) mapped[previous*8]=0x78;
      assert(NvxNouveauBoFlush(&bo));
      for(previous=0;previous<200;previous++)
         assert(gpu->storage[previous*8]==0x78);
      memset(mapped+8192,0x9a,122880);
      assert(NvxNouveauBoFlush(&bo));
      assert(gpu->storage[131071]==0x9a);
      assert(NvxNouveauBoUnmap(&bo));
      assert(NvxNouveauBoDestroy(&bo));
      device.caps.Features&=~NVX_3D_FEATURE_UPLOAD_SPANS;
   }

   /* The OpenRM NVC0 profile uses the generic, capability-gated batch route.
    * Each referenced BO receives the completion fence before callers can
    * retire it. The feature remains absent in real OpenRM caps until the
    * kernel method allowlist and submit gate are complete. */
   {
      NVX_NOUVEAU_SCREEN batch_screen={0};
      NVX_3D_ALLOC_BUFFER description={0};
      NVX_NOUVEAU_BO target;
      uint32_t packet=Nvx3dNvc0ImmediateHeader(0x0100U,0U);
      uint64_t fence=0;
      nouveau_device.winsys.caps.Features&=
         ~NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT;
      nouveau_device.winsys.caps.Features|=
         NVX_3D_FEATURE_NVC0_BATCH_SUBMIT;
      assert(NvxWinsysOpenNouveauChannel(&nouveau_device.winsys));
      assert(NvxNouveauScreenInit(&batch_screen,&nouveau_device,
                                  device.ClientToken));
      description.Usage=NVX_3D_USAGE_GART_BUFFER;
      description.Bytes=4096U;
      assert(NvxNouveauScreenAllocBuffer(&batch_screen,&description,&target));
      assert(NvxNouveauPushbufAppend(&batch_screen.pushbuf,&packet,1U));
      /* This synthetic method has no BO address field, so retain a referenced
       * allocation to exercise fence retirement independently of relocation. */
      assert(NvxNouveauPushbufReference(&batch_screen.pushbuf,&target,
                                        NVX_NOUVEAU_BO_WRITE));
      assert(NvxNouveauPushbufSubmitBatch(&batch_screen.pushbuf,&fence));
      assert(fence&&target.last_fence==fence);
      assert(NvxWinsysWaitFence(&nouveau_device.winsys,fence,100U));
      assert(NvxNouveauScreenFreeBuffer(&batch_screen,&target));
      NvxNouveauScreenDestroy(&batch_screen);
      assert(NvxWinsysCloseNouveauChannel(&nouveau_device.winsys));
      nouveau_device.winsys.caps.Features|=
         NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT;
   }

   /* NVK_EXEC / NVK_WAIT user-mode marshaling. */
   {
      struct nvx_nvk_exec_entry entries[2] = {
         { 0x100000ULL, 64U, 0U },
         { 0x200004ULL, 8U, 2U },
      };
      uint64_t fence = 0, fence2 = 0;
      uint32_t features = device.caps.Features;
      uint64_t saved_completed = device.CompletedFence;

      mock.nvk_exec_calls = mock.nvk_wait_calls = 0;
      /* Gated on the capability bit: nothing reaches the transport. */
      device.caps.Features &= ~NVX_3D_FEATURE_NVK_EXEC;
      assert(!NvxWinsysNvkExec(&device, 0, 1, entries, &fence));
      assert(!NvxWinsysNvkWait(&device, 0, 1, 10));
      assert(mock.nvk_exec_calls == 0U && mock.nvk_wait_calls == 0U);
      device.caps.Features |= NVX_3D_FEATURE_NVK_EXEC;

      /* Bad arguments are rejected locally. */
      assert(!NvxWinsysNvkExec(&device, 0, 0, entries, &fence));
      assert(!NvxWinsysNvkExec(&device, 0, NVX_3D_NVK_MAX_ENTRIES + 1U,
                               entries, &fence));
      assert(!NvxWinsysNvkExec(&device, 0, 1, NULL, &fence));
      assert(!NvxWinsysNvkExec(&device, 0, 1, entries, NULL));
      entries[0].addr = 0x102;          /* misaligned */
      assert(!NvxWinsysNvkExec(&device, 0, 1, entries, &fence));
      entries[0].addr = NVX_3D_NVK_VA_LIMIT; /* beyond GPFIFO VA range */
      assert(!NvxWinsysNvkExec(&device, 0, 1, entries, &fence));
      entries[0].addr = 0x100000ULL;
      entries[0].flags = 4U;            /* unknown flag */
      assert(!NvxWinsysNvkExec(&device, 0, 1, entries, &fence));
      entries[0].flags = 0U;
      assert(!NvxWinsysNvkWait(&device, 0, 0, 10));
      assert(!NvxWinsysNvkWait(&device, 0, 1, 30001U));
      assert(mock.nvk_exec_calls == 0U && mock.nvk_wait_calls == 0U);

      /* An incomplete push may not be the last entry of an exec. */
      entries[0].flags = 1U;
      assert(!NvxWinsysNvkExec(&device, 0, 1, entries, &fence));
      assert(mock.nvk_exec_calls == 0U);

      /* Marshaling: all entries and flags arrive intact, fence is returned. */
      assert(NvxWinsysNvkExec(&device, 0, 2, entries, &fence));
      assert(fence != 0 && mock.nvk_exec_calls == 1U);
      assert(mock.nvk_last_count == 2U);
      assert(mock.nvk_last_va[0] == 0x100000ULL &&
             mock.nvk_last_va[1] == 0x200004ULL);
      assert(mock.nvk_last_flags[0] == 1U && mock.nvk_last_flags[1] == 2U);
      entries[0].flags = 0U;
      assert(NvxWinsysNvkExec(&device, 0, 1, entries, &fence2));
      assert(fence2 == fence + 1U);

      /* Transport failure leaves *fence_out zero. */
      mock.fail_nvk_exec = 1;
      fence = 99;
      assert(!NvxWinsysNvkExec(&device, 0, 1, entries, &fence));
      assert(fence == 0);
      mock.fail_nvk_exec = 0;

      /* Wait: reaches the kernel for an unretired fence, then is cached. */
      device.CompletedFence = 0;
      assert(NvxWinsysNvkWait(&device, 0, fence2, 100));
      assert(mock.nvk_wait_calls == 1U && device.CompletedFence == fence2);
      assert(NvxWinsysNvkWait(&device, 0, fence2, 100));
      assert(NvxWinsysNvkWait(&device, 0, fence2 - 1U, 100));
      assert(mock.nvk_wait_calls == 1U);
      mock.fail_wait = 1;
      assert(!NvxWinsysNvkWait(&device, 0, fence2 + 5U, 100));
      assert(device.CompletedFence == fence2);
      mock.fail_wait = 0;

      device.CompletedFence = saved_completed;
      device.caps.Features = features;
   }

   assert(NvxWinsysCloseClient(&device));
   assert(device.ClientToken == 0 && mock.client_token == 0);
   {
      uint32_t i;
      for (i = 0; i < MOCK_MAX_BUFFERS; i++)
         free(mock.buffers[i].storage);
   }

   return 0;
}
