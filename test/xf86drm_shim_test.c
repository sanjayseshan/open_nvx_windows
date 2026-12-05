#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "xf86drm.h"
#include "../src_driver/nvx_gr_context.h"
#include "drm-uapi/nouveau_drm.h"
#include "nvif/class.h"
#include "nvif/cl0080.h"
#include "nvif/ioctl.h"

struct mock_buffer {
   uint64_t id;
   uint32_t bytes;
   uint8_t *data;
};

static struct mock_buffer buffers[8];
static uint64_t next_buffer_id = 1;
static uint64_t next_gpu_va = 0x10000000ULL;
static uint64_t next_gart_va = 0x11a00000ULL;
static int mock_client_close_succeeds = 1;
static int mock_vram_alloc_fails;

static struct mock_buffer *
find_buffer(uint64_t id)
{
   unsigned i;
   for (i = 0; i < sizeof(buffers) / sizeof(buffers[0]); i++)
      if (buffers[i].id == id)
         return &buffers[i];
   return NULL;
}

static int
mock_escape(void *opaque, uint32_t escape, uint32_t input_bytes,
            const void *input, uint32_t output_bytes, void *output)
{
   (void)opaque;
   if (escape == NVX_ESCAPE_3D_CHANNEL_LEASE &&
       input_bytes == sizeof(NVX_3D_CHANNEL_LEASE) &&
       output_bytes == sizeof(NVX_3D_CHANNEL_LEASE)) {
      const NVX_3D_CHANNEL_LEASE *request = input;
      NVX_3D_CHANNEL_LEASE *result = output;
      if (!Nvx3dValidateChannelLease(request, request->Operation))
         return 0;
      *result = *request;
      if (request->Operation == NVX_3D_CHANNEL_OPEN) {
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
   if (escape == NVX_ESCAPE_3D_CLIENT_CLOSE &&
       input_bytes == sizeof(NVX_3D_CLIENT_SESSION) && output_bytes == 0)
      return mock_client_close_succeeds;
   if (escape == NVX_ESCAPE_3D_ALLOC &&
       input_bytes == sizeof(NVX_3D_ALLOC_BUFFER) &&
       output_bytes == sizeof(NVX_3D_ALLOC_BUFFER)) {
      const NVX_3D_ALLOC_BUFFER *request = input;
      NVX_3D_ALLOC_BUFFER *result = output;
      struct mock_buffer *buffer = NULL;
      unsigned i;
      for (i = 0; i < sizeof(buffers) / sizeof(buffers[0]); i++) {
         if (!buffers[i].id) {
            buffer = &buffers[i];
            break;
         }
      }
      if (!buffer || !request || request->Bytes == 0)
         return 0;
      if (!(request->Usage & NVX_3D_USAGE_GART_BUFFER) &&
          (mock_vram_alloc_fails ||
           request->Bytes > 64U * 1024U * 1024U))
         return 0;
      buffer->data = calloc(1, request->Bytes);
      if (!buffer->data)
         return 0;
      buffer->id = next_buffer_id++;
      buffer->bytes = request->Bytes;
      *result = *request;
      result->BufferId = buffer->id;
      if (request->Usage & NVX_3D_USAGE_GART_BUFFER) {
         uint64_t align = request->Alignment;
         if (align < 0x10000U)
            align = 0x10000U;
         next_gart_va = (next_gart_va + align - 1U) & ~(align - 1U);
         result->GpuVa = next_gart_va;
         next_gart_va += ((uint64_t)request->Bytes +
                          NVX_GART_SLICE_BYTES - 1U) &
                         ~((uint64_t)NVX_GART_SLICE_BYTES - 1U);
      } else {
         uint64_t align = request->Alignment ? request->Alignment : 0x1000U;
         next_gpu_va = (next_gpu_va + align - 1U) & ~(align - 1U);
         result->GpuVa = next_gpu_va;
         next_gpu_va += request->Bytes;
      }
      return 1;
   }
   if (escape == NVX_ESCAPE_3D_FREE &&
       input_bytes == sizeof(NVX_3D_FREE_BUFFER)) {
      const NVX_3D_FREE_BUFFER *request = input;
      struct mock_buffer *buffer = find_buffer(request->BufferId);
      if (!buffer)
         return 0;
      free(buffer->data);
      memset(buffer, 0, sizeof(*buffer));
      return 1;
   }
   if (escape == NVX_ESCAPE_3D_UPLOAD && input_bytes >=
       sizeof(NVX_3D_UPLOAD_BUFFER)) {
      const NVX_3D_UPLOAD_BUFFER *request = input;
      struct mock_buffer *buffer = find_buffer(request->BufferId);
      uint32_t payload = input_bytes - sizeof(*request);
      if (!buffer || request->Bytes != payload ||
          request->Offset > buffer->bytes ||
          payload > buffer->bytes - request->Offset)
         return 0;
      memcpy(buffer->data + request->Offset,
             (const uint8_t *)input + sizeof(*request), payload);
      return 1;
   }
   if (escape == NVX_ESCAPE_3D_DOWNLOAD &&
       input_bytes == sizeof(NVX_3D_DOWNLOAD_BUFFER)) {
      const NVX_3D_DOWNLOAD_BUFFER *request = input;
      struct mock_buffer *buffer = find_buffer(request->BufferId);
      if (!buffer || request->Bytes != output_bytes ||
          request->Offset > buffer->bytes ||
          output_bytes > buffer->bytes - request->Offset)
         return 0;
      memcpy(output, buffer->data + request->Offset, output_bytes);
      return 1;
   }
   if (escape == NVX_ESCAPE_3D_WAIT &&
       input_bytes == sizeof(NVX_3D_WAIT_FENCE) &&
       output_bytes == sizeof(NVX_3D_WAIT_FENCE)) {
      const NVX_3D_WAIT_FENCE *request = input;
      NVX_3D_WAIT_FENCE *result = output;
      *result = *request;
      result->Status = NVX_3D_STATUS_SUCCESS;
      return 1;
   }
   return 0;
}

int
main(void)
{
   drmDevicePtr device = NULL;
   uint32_t handle = 123;
   int prime_fd = 123;
   NVX_WINSYS_DEVICE winsys;
   int fd;

   assert(drmGetVersion(1) == NULL);
   assert(errno == ENODEV);
   assert(drmGetDevice2(1, 0, &device) == -1);
   assert(errno == ENODEV && device == NULL);
   assert(drmCommandWriteRead(1, 0, NULL, 0) == -1);
   assert(errno == ENOSYS);
   assert(drmCommandWrite(1, 0, NULL, 0) == -1);
   assert(errno == ENOSYS);
   assert(drmIoctl(1, 0, NULL) == -1);
   assert(errno == ENOSYS);
   assert(drmCloseBufferHandle(1, 1) == -1);
   assert(errno == ENOENT);
   assert(drmPrimeFDToHandle(1, 1, &handle) == -1);
   assert(errno == ENOSYS && handle == 0);
   assert(drmPrimeHandleToFD(1, 1, 0, &prime_fd) == -1);
   assert(errno == ENOSYS && prime_fd == -1);
   drmFreeDevice(&device);
   assert(device == NULL);

   memset(&winsys, 0, sizeof(winsys));
   winsys.escape = mock_escape;
   winsys.opaque = &winsys;
   winsys.ClientToken = 0x123400000001ULL;
   winsys.caps.Version = NVX_3D_ABI_VERSION;
   winsys.caps.Size = sizeof(winsys.caps);
   winsys.caps.GraphicsClass = 0xc797U;
   winsys.caps.Features = NVX_3D_FEATURE_GR_CHANNEL |
                          NVX_3D_FEATURE_USER_ALLOC |
                          NVX_3D_FEATURE_UPLOAD |
                            NVX_3D_FEATURE_DOWNLOAD |
                            NVX_3D_FEATURE_NVC0_M2MF_OBJECT |
                            NVX_3D_FEATURE_NVC0_COPY_OBJECT |
                            NVX_3D_FEATURE_NVC0_2D_OBJECT |
                          NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT;
   winsys.caps.DeviceId = 0x2204U;
   winsys.caps.Chipset = 0x170U;
   winsys.caps.VramApertureBytes = 64U * 1024U * 1024U;
   winsys.caps.GartBytes =
      (uint64_t)NVX_GART_SLICE_COUNT * NVX_GART_SLICE_BYTES;
   winsys.caps.MaxBufferBytes = NVX_3D_MAX_BUFFER_BYTES;
   assert(NvxXf86DrmRegisterDevice(&winsys) == -1);
   winsys.caps.PciLocation = Nvx3dPackPciLocation(0x2aU, 0xabU);
   fd = NvxXf86DrmRegisterDevice(&winsys);
   assert(fd > 0 && NvxXf86DrmIsRegistered(fd));

   {
      struct drm_nouveau_gem_new create = {0};
      struct drm_nouveau_gem_info info = {0};
      struct drm_nouveau_gem_cpu_prep prep = {0};
      struct drm_nouveau_gem_cpu_fini fini = {0};
      uint32_t *map;
      create.info.size = 4096;
      create.info.domain = NOUVEAU_GEM_DOMAIN_GART;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == 0);
      assert(create.info.handle != 0);
      assert(create.info.domain == (NOUVEAU_GEM_DOMAIN_GART |
                                    NOUVEAU_GEM_DOMAIN_MAPPABLE));
      info.handle = create.info.handle;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_INFO, &info,
                                 sizeof(info)) == 0);
      assert(info.domain == create.info.domain && info.size == 4096);
      map = NvxXf86DrmMapBuffer(fd, create.info.handle,
                                NVX_XF86DRM_MAP_READ |
                                NVX_XF86DRM_MAP_WRITE);
      assert(map != NULL);
      map[0] = 0x89abcdefU;
      assert(NvxXf86DrmUnmapBuffer(fd, create.info.handle) == 0);
      assert(drmCloseBufferHandle(fd, create.info.handle) == 0);

      memset(&create, 0, sizeof(create));
      create.info.domain = NOUVEAU_GEM_DOMAIN_VRAM;
      create.info.size = 4096;
      create.align = 3U;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == -1);
      create.align = 0;
      create.info.tile_mode = 0x40U;
      create.info.domain = NOUVEAU_GEM_DOMAIN_VRAM;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == 0);
      assert(create.info.handle != 0 && create.info.tile_mode == 0x40U);
      assert(drmCloseBufferHandle(fd, create.info.handle) == 0);

      create.info.handle = 0;
      create.info.domain = NOUVEAU_GEM_DOMAIN_GART;
      create.info.tile_mode = 0x80U;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == -1);
      create.info.tile_mode = 0;
      create.info.domain = NOUVEAU_GEM_DOMAIN_VRAM;
      create.info.tile_flags = 0x10000U;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == -1);
      create.info.tile_flags = 0xfe00U;
      create.info.tile_mode = 0x40U;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == 0);
      assert(create.info.handle != 0 &&
             (create.info.tile_flags & NOUVEAU_GEM_TILE_LAYOUT_MASK) == 0xfe00U);
      assert(drmCloseBufferHandle(fd, create.info.handle) == 0);
      create.info.handle = 0;
      create.info.tile_flags = 0;
      create.info.tile_mode = 0;
      create.info.domain = NOUVEAU_GEM_DOMAIN_GART;
      create.align = 0x20000U;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == 0);
      assert(create.info.handle != 0 &&
             (create.info.offset & (create.align - 1U)) == 0);
      assert(create.info.domain == (NOUVEAU_GEM_DOMAIN_GART |
                                    NOUVEAU_GEM_DOMAIN_MAPPABLE));
      assert(drmCloseBufferHandle(fd, create.info.handle) == 0);
      /* Mesa requests both domains and NONCONTIG for linear fence BOs. If
       * VRAM placement fails, that flag must not suppress GART fallback. */
      memset(&create, 0, sizeof(create));
      create.info.size = 512U * 1024U;
      create.info.domain = NOUVEAU_GEM_DOMAIN_VRAM |
                           NOUVEAU_GEM_DOMAIN_GART;
      create.info.tile_flags = NOUVEAU_GEM_TILE_NONCONTIG;
      create.align = 512U * 1024U;
      mock_vram_alloc_fails = 1;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == 0);
      mock_vram_alloc_fails = 0;
      assert(create.info.handle != 0);
      assert(create.info.domain == (NOUVEAU_GEM_DOMAIN_GART |
                                    NOUVEAU_GEM_DOMAIN_MAPPABLE));
      assert((create.info.offset & (create.align - 1U)) == 0);
      assert(drmCloseBufferHandle(fd, create.info.handle) == 0);
      memset(&create, 0, sizeof(create));
      create.info.size = 4096;
      create.info.domain = NOUVEAU_GEM_DOMAIN_VRAM |
                           NOUVEAU_GEM_DOMAIN_GART;
      create.align = 0x20000U;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == 0);
      assert(create.info.handle != 0 && create.info.offset >= 0x10000000ULL);
      assert((create.info.offset & 0x1ffffU) == 0);
      assert(create.info.domain & NOUVEAU_GEM_DOMAIN_MAPPABLE);
      info.handle = create.info.handle;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_INFO, &info,
                                 sizeof(info)) == 0);
      assert(info.size == 4096 && info.offset == create.info.offset);
      map = NvxXf86DrmMapBuffer(fd, create.info.handle,
                                NVX_XF86DRM_MAP_READ |
                                NVX_XF86DRM_MAP_WRITE);
      assert(map != NULL && map[0] == 0);
      map[0] = 0x12345678U;
      assert(NvxXf86DrmFlushBuffer(fd, create.info.handle) == 0);
      assert(buffers[0].data[0] == 0x78U);
      assert(NvxXf86DrmUnmapBuffer(fd, create.info.handle) == 0);
      map = NvxXf86DrmMapBuffer(fd, create.info.handle,
                                NVX_XF86DRM_MAP_READ);
      assert(map != NULL && map[0] == 0x12345678U);
      assert(NvxXf86DrmUnmapBuffer(fd, create.info.handle) == 0);
      prep.handle = create.info.handle;
      prep.flags = NOUVEAU_GEM_CPU_PREP_NOWAIT;
      assert(drmCommandWrite(fd, DRM_NOUVEAU_GEM_CPU_PREP, &prep,
                             sizeof(prep)) == 0);
      assert(NvxXf86DrmFlushBuffer(fd, create.info.handle) == 0);
      fini.handle = create.info.handle;
      assert(drmCommandWrite(fd, DRM_NOUVEAU_GEM_CPU_FINI, &fini,
                             sizeof(fini)) == 0);
      assert(drmCommandWrite(fd, DRM_NOUVEAU_GEM_CPU_FINI, &fini,
                             sizeof(fini) - 1U) == -1);
      assert(errno == ENOSYS);
      assert(drmCloseBufferHandle(fd, create.info.handle) == 0);
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_INFO, &info,
                                 sizeof(info)) == -1);
      assert(errno == ENOENT);
   }

   {
      struct drm_nouveau_gem_new create = {0};
      create.info.size = 8192;
      create.info.domain = NOUVEAU_GEM_DOMAIN_VRAM;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == 0);
   }

   {
      struct drm_nouveau_gem_new create = {0};
      create.info.size = 0x04080000U;
      create.info.domain = NOUVEAU_GEM_DOMAIN_VRAM;
      create.align = 0x20000U;
      /* A 64 KiB-aligned hole is not necessarily aligned for TLS (128 KiB).
       * Do not let the mock's larger default alignment hide lost requests. */
      next_gart_va = 0x12a10000ULL;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_NEW, &create,
                                 sizeof(create)) == 0);
      assert(create.info.domain == (NOUVEAU_GEM_DOMAIN_GART |
                                    NOUVEAU_GEM_DOMAIN_MAPPABLE));
      assert((create.info.offset & (create.align - 1U)) == 0);
      assert(drmCloseBufferHandle(fd, create.info.handle) == 0);
   }

   {
      drmVersionPtr version = drmGetVersion(fd);
      assert(version && version->version_major == 0 &&
             version->version_minor == 0 && version->version_patchlevel == 0 &&
             version->name_len == 3 && strcmp(version->name, "nvx") == 0);
      drmFreeVersion(version);
   }
   assert(drmGetDevice2(fd, 0, &device) == 0);
   assert(device && device->bustype == DRM_BUS_PCI);
   assert(device->businfo.pci->domain == 0 &&
          device->businfo.pci->bus == 0x2aU &&
          device->businfo.pci->dev == 0x0bU &&
          device->businfo.pci->func == 0x05U);
   assert(device->deviceinfo.pci->vendor_id == 0x10deU &&
          device->deviceinfo.pci->device_id == 0x2204U);
   drmFreeDevice(&device);

   {
      struct drm_nouveau_getparam getparam = {
         .param = NOUVEAU_GETPARAM_FB_SIZE,
         .value = 0
      };
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GETPARAM, &getparam,
                                 sizeof(getparam)) == 0);
      assert(getparam.value ==
             winsys.caps.VramApertureBytes);
      getparam.param = NOUVEAU_GETPARAM_EXEC_PUSH_MAX;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GETPARAM, &getparam,
                                 sizeof(getparam)) == 0);
      assert(getparam.value == NOUVEAU_GEM_MAX_PUSH);
      getparam.param = NOUVEAU_GETPARAM_GRAPH_UNITS;
      getparam.param = 0xffffffffU;
      errno = 0;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GETPARAM, &getparam,
                                 sizeof(getparam)) == -1);
      assert(errno == ENOSYS);
      getparam.param = NOUVEAU_GETPARAM_GRAPH_UNITS;
      errno = 0;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GETPARAM, &getparam,
                                 sizeof(getparam)) == -1);
      assert(errno == ENOSYS); /* Legacy channel lacks RM topology data. */
   }

   {
      struct {
         struct nvif_ioctl_v0 ioctl;
         struct nvif_ioctl_new_v0 create;
         struct nv_device_v0 device;
      } create = {0};
      struct {
         struct nvif_ioctl_v0 ioctl;
         struct nvif_ioctl_mthd_v0 method;
         struct nv_device_info_v0 info;
      } query = {0};

      create.ioctl.type = NVIF_IOCTL_V0_NEW;
      create.create.route = NVIF_IOCTL_V0_ROUTE_NVIF;
      create.create.oclass = NV_DEVICE;
      create.device.device = ~0ULL;
      assert(drmCommandWrite(fd, DRM_NOUVEAU_NVIF, &create,
                             sizeof(create)) == 0);

      query.ioctl.type = NVIF_IOCTL_V0_MTHD;
      query.method.method = NV_DEVICE_V0_INFO;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_NVIF, &query,
                                 sizeof(query)) == 0);
      assert(query.info.platform == NV_DEVICE_INFO_V0_PCIE);
      assert(query.info.chipset == 0x170U);
      assert(query.info.ram_size == winsys.caps.VramApertureBytes);
      assert(strcmp(query.info.chip, "NV0170") == 0);
   }

   {
      struct drm_nouveau_channel_alloc channel = {0};
      struct drm_nouveau_gem_pushbuf pushbuf = {0};
      NVX_XF86DRM_STATUS status;
      uint32_t previous_unsupported;
      channel.fb_ctxdma_handle = 0xffffffffU;
      channel.tt_ctxdma_handle = NOUVEAU_FIFO_ENGINE_GR;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_CHANNEL_ALLOC, &channel,
                                 sizeof(channel)) == 0);
      assert((uint32_t)channel.channel == 0xc56f0002U);
      assert(channel.pushbuf_domains ==
             (NOUVEAU_GEM_DOMAIN_VRAM | NOUVEAU_GEM_DOMAIN_GART));
      assert(channel.notifier_handle == 0);

      {
         struct {
            struct nvif_ioctl_v0 ioctl;
            struct nvif_ioctl_sclass_v0 sclass;
            struct nvif_ioctl_sclass_oclass_v0 classes[16];
         } query = {0};
         query.ioctl.type = NVIF_IOCTL_V0_SCLASS;
         query.ioctl.route = NVIF_IOCTL_V0_ROUTE_HIDDEN;
         query.ioctl.token = channel.channel;
         query.sclass.count = 16;
         assert(drmCommandWriteRead(fd, DRM_NOUVEAU_NVIF, &query,
                                    sizeof(query)) == 0);
         assert(query.sclass.count == 5);
         assert(query.classes[0].oclass == 0xa140);
         assert(query.classes[1].oclass == 0xc7b5);
         assert(query.classes[2].oclass == 0x902d);
         assert(query.classes[3].oclass == 0xc7c0);
         assert(query.classes[4].oclass == 0xc797);
      }
      {
         struct {
            struct nvif_ioctl_v0 ioctl;
            struct nvif_ioctl_new_v0 create;
         } create = {0};
         struct nvif_ioctl_v0 destroy = {0};

         create.ioctl.route = NVIF_IOCTL_V0_ROUTE_HIDDEN;
         create.ioctl.token = channel.channel;
         create.ioctl.type = NVIF_IOCTL_V0_NEW;
         create.create.handle = 0xbeef323fU;
         create.create.object = 0x12345678U;
         create.create.oclass = 0xa140;
         create.create.route = NVIF_IOCTL_V0_ROUTE_NVIF;
         assert(drmCommandWrite(fd, DRM_NOUVEAU_NVIF, &create,
                                sizeof(create)) == 0);

         destroy.version = 0;
         destroy.type = NVIF_IOCTL_V0_DEL;
         destroy.object = create.create.object;
         assert(drmCommandWrite(fd, DRM_NOUVEAU_NVIF, &destroy,
                                sizeof(destroy)) == 0);
      }

      pushbuf.channel = (uint32_t)channel.channel;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_PUSHBUF, &pushbuf,
                                 sizeof(pushbuf)) == 0);
      assert(pushbuf.suffix0 == 0 && pushbuf.suffix1 == 0);
      assert(pushbuf.vram_available == winsys.caps.VramApertureBytes);
      assert(pushbuf.gart_available == winsys.caps.GartBytes);

      memset(&status, 0, sizeof(status));
      NvxXf86DrmGetStatus(&status);
      previous_unsupported = status.UnsupportedCount;
      pushbuf.nr_push = 1;
      assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_PUSHBUF, &pushbuf,
                                 sizeof(pushbuf)) == -1);
      assert(errno == ENOSYS);
      NvxXf86DrmGetStatus(&status);
      assert(status.UnsupportedCount == previous_unsupported + 1U);
      assert(status.LastUnsupportedKind ==
             NVX_XF86DRM_UNSUPPORTED_WRITE_READ);
      assert(status.LastUnsupportedOperation == DRM_NOUVEAU_GEM_PUSHBUF);
      {
         struct drm_nouveau_gem_pushbuf_bo invalid_bo = {
            .handle = 0xdeadU,
            .read_domains = NOUVEAU_GEM_DOMAIN_GART,
         };
         struct drm_nouveau_gem_pushbuf_push invalid_push = {
            .bo_index = 0,
            .offset = 0,
            .length = sizeof(uint32_t),
         };
         pushbuf.nr_buffers = 1;
         pushbuf.buffers = (uint64_t)(uintptr_t)&invalid_bo;
         pushbuf.push = (uint64_t)(uintptr_t)&invalid_push;
#if defined(_WIN32) || defined(_WIN64)
         assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_PUSHBUF, &pushbuf,
                                    sizeof(pushbuf)) == -1);
         assert(errno == EIO);
#else
         assert(drmCommandWriteRead(fd, DRM_NOUVEAU_GEM_PUSHBUF, &pushbuf,
                                    sizeof(pushbuf)) == -1);
         assert(errno == ENOSYS);
#endif
      }
      {
         struct drm_nouveau_channel_free channel_free = {
            .channel = channel.channel
         };
         assert(drmCommandWrite(fd, DRM_NOUVEAU_CHANNEL_FREE, &channel_free,
                                sizeof(channel_free)) == 0);
      }
   }

   mock_client_close_succeeds = 0;
   assert(!NvxXf86DrmUnregisterDevice(fd));
   assert(NvxXf86DrmIsRegistered(fd));
   mock_client_close_succeeds = 1;
   assert(NvxXf86DrmUnregisterDevice(fd));
   assert(!NvxXf86DrmIsRegistered(fd));
   assert(find_buffer(2) == NULL);
   assert(drmGetVersion(fd) == NULL && errno == ENODEV);
   return 0;
}
