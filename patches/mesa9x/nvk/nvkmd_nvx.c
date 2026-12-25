/* NVX nvkmd backend (prototype).  See docs/NVK_ZINK_PORT.md.
 * SPDX-License-Identifier: MIT
 *
 * Mapping of nvkmd onto the existing NVX/OpenRM user ABI (nvx_winsys.h):
 *   alloc_mem   -> NvxWinsysOpenRmAllocMemory   (RM memory object)
 *   mem->map    -> NvxWinsysOpenRmMapMemory     (CPU linear mapping)
 *   alloc_va    -> util_vma_heap over one NV50_MEMORY_VIRTUAL object
 *   va->bind    -> NvxWinsysOpenRmMapMemoryDma  (fixed GPU VA = va + offset)
 *   va->unbind  -> NvxWinsysOpenRmUnmapMemoryDma
 *   ctx->exec   -> NvxWinsysNvkExec  (NEW escape, GPFIFO entries by VA)
 *   ctx->sync   -> NvxWinsysNvkWait  (NEW escape)
 * Binds are synchronous here (RM has no async VM_BIND), which is legal for
 * nvkmd: the bind ctx simply completes before returning.
 */
#include "nvkmd_nvx.h"
#include "nvk_debug.h"
#include "util/u_math.h"
#include "util/u_memory.h"
#include "util/os_misc.h"
#include "vk_log.h"
#include "vk_sync.h"
#include "vk_alloc.h"
#include "util/os_time.h"
#include "util/simple_mtx.h"

#include "nvx_winsys.h"
#include "nvx_winsys_win32.h"
#include "nvx_winsys_win9x.h"
#include "nvk_device_memory.h"

/* The VA space is shared with the miniport's own objects and with other
 * processes' clients, so NVK's heap is a range RM reserves for this device
 * (NV50_MEMORY_VIRTUAL) inside [4 GiB, 2^40): GPFIFO entries carry 40-bit
 * addresses and the miniport's NVK_EXEC rejects anything higher. */
#define NVKMD_NVX_HEAP_START ((uint64_t)1 << 32)
#define NVKMD_NVX_HEAP_END   ((uint64_t)1 << 40)
#define NVKMD_NVX_HEAP_SIZE  ((uint64_t)32 << 30)
#define NVKMD_NVX_PAGE       ((uint32_t)4096)

/* RM classes / flags used below (from OpenRM headers) */
#define NVX_RM_CLASS_MEMORY_LOCAL_USER 0x40
#define NVX_RM_CLASS_MEMORY_SYSTEM     0x3e

/* NV_MEMORY_ALLOCATION_PARAMS (nvos.h): NvU64 fields are NV_ALIGN_BYTES(8) on
 * every arch, so spell the alignment out for i386. */
struct nvx_rm_mem_alloc_params {
   uint32_t owner, type, flags, width, height;
   int32_t pitch;
   uint32_t attr, attr2, format, comprCovg, zcullCovg;
   uint64_t rangeLo __attribute__((aligned(8)));
   uint64_t rangeHi __attribute__((aligned(8)));
   uint64_t size __attribute__((aligned(8)));
   uint64_t alignment __attribute__((aligned(8)));
   uint64_t offset __attribute__((aligned(8)));
   uint64_t limit __attribute__((aligned(8)));
   uint64_t address __attribute__((aligned(8)));
   uint32_t ctagOffset, hVASpace, internalflags, tag;
};
_Static_assert(sizeof(struct nvx_rm_mem_alloc_params) == 120, "NV_MEMORY_ALLOCATION_PARAMS");
#define NVX_HEAP_OWNER_RM_CLIENT_GENERIC 0xDEAF000Cu
#define NVX_OS32_TYPE_IMAGE              0u
#define NVX_OS32_ALLOC_FLAGS_ALIGNMENT_FORCE 0x100u
#define NVX_OS32_ATTR_PAGE_SIZE_4KB      (1u << 23)
#define NVX_OS32_ATTR_LOCATION_VIDMEM    (0u << 25)
#define NVX_OS32_ATTR_LOCATION_PCI       (1u << 25)
#define NVX_OS32_ATTR_PHYS_NONCONTIG     (1u << 27)
#define NVX_OS32_ATTR_PHYS_ALLOW_NONCONTIG (3u << 27)
#define NVX_OS32_ATTR_COHERENCY_UNCACHED (0u << 29)
#define NVX_OS32_ATTR_COHERENCY_WC       (2u << 29)
#define NVX_OS32_ATTR_COHERENCY_CACHED   (1u << 29)
#define NVX_OS46_FLAGS_PAGE_SIZE_4KB     (1u << 8)
#define NVX_OS32_ALLOC_FLAGS_VIRTUAL     0x00080000u
#define NVX_OS32_ALLOC_FLAGS_USE_BEGIN_END 0x00020000u
#define NVX_RM_CLASS_NV50_MEMORY_VIRTUAL 0x50a0
#define NVX_OS46_FLAGS_PAGE_KIND_VIRTUAL (1u << 3)
#define NVX_OS32_TYPE_DEPTH              1u
#define NVX_OS32_ATTR_DEPTH_8            (1u << 0)
#define NVX_OS32_ATTR_FORMAT_BLOCK_LINEAR (2u << 16)
#define NVX_OS32_ATTR_Z_TYPE_FLOAT       (1u << 18)
#define NVX_OS32_ATTR_ZS_PACKING(v)      ((uint32_t)(v) << 19)

void nvx_nvk_log(const char *what, long a, long b);
static int nvx_nvk_log_enabled(void);

/* Transport profiler (only when diagnostics are enabled): wall time and call
 * counts of the NVK->miniport calls, dumped every ~2 s to C:\nvx_nvk_prof.log
 * as "window_ms exec sync fence map" (ms/calls each). */
enum { NVXP_EXEC, NVXP_SYNC, NVXP_FENCE, NVXP_MAP, NVXP_N };
static struct { unsigned long long ticks, calls; } nvx_prof[NVXP_N];
static unsigned long long nvx_prof_last, nvx_prof_freq;
static unsigned long long
nvx_qpc(void)
{
   LARGE_INTEGER t;
   QueryPerformanceCounter(&t);
   return (unsigned long long)t.QuadPart;
}
static unsigned long long
nvx_prof_begin(void)
{
   return nvx_nvk_log_enabled() ? nvx_qpc() : 0;
}
static void
nvx_prof_end(int k, unsigned long long t0)
{
   unsigned long long now;
   if (!t0)
      return;
   now = nvx_qpc();
   nvx_prof[k].ticks += now - t0;
   nvx_prof[k].calls++;
   if (!nvx_prof_freq) {
      LARGE_INTEGER f;
      QueryPerformanceFrequency(&f);
      nvx_prof_freq = (unsigned long long)f.QuadPart;
      nvx_prof_last = now;
   }
   if (nvx_prof_freq && now - nvx_prof_last >= 2 * nvx_prof_freq) {
      FILE *f = fopen("C:\\nvx_nvk_prof.log", "a");
      if (f) {
         fprintf(f, "win=%llums", (now - nvx_prof_last) * 1000 / nvx_prof_freq);
         for (int i = 0; i < NVXP_N; i++)
            fprintf(f, " %s=%llums/%llu",
                    i == 0 ? "exec" : i == 1 ? "sync" : i == 2 ? "fence" : "map",
                    nvx_prof[i].ticks * 1000 / nvx_prof_freq, nvx_prof[i].calls);
         fprintf(f, "\n");
         fclose(f);
      }
      memset(nvx_prof, 0, sizeof(nvx_prof));
      nvx_prof_last = now;
   }
}

static inline struct NVX_WINSYS_DEVICE *
ws(struct nvkmd_dev *d) { return nvkmd_nvx_dev(d)->ws; }

/* ------------------------------ memory -------------------------------- */

/* Debug: CPU-mapped memories by GPU VA, so the first submitted pushes can be
 * dumped to C:\nvx_push.bin and decoded on the host. */
#define NVX_MAPPED_TRACK 64
static struct { uint64_t va, size; uint64_t cpu; } nvx_mapped[NVX_MAPPED_TRACK];
static unsigned nvx_mapped_next;

static void
nvx_track_mapped(struct nvkmd_mem *_mem, uint64_t cpu)
{
   if (!_mem->va)
      return;
   unsigned i = nvx_mapped_next++ % NVX_MAPPED_TRACK;
   nvx_mapped[i].va = _mem->va->addr;
   nvx_mapped[i].size = _mem->size_B;
   nvx_mapped[i].cpu = cpu;
}

static void
nvx_dump_push(uint64_t va, uint32_t bytes)
{
   static unsigned s_dumps;
   if (s_dumps >= 12)
      return;
   for (unsigned i = 0; i < NVX_MAPPED_TRACK; i++) {
      if (!nvx_mapped[i].cpu || va < nvx_mapped[i].va ||
          va + bytes > nvx_mapped[i].va + nvx_mapped[i].size)
         continue;
      FILE *f = fopen("C:\\nvx_push.bin", s_dumps ? "ab" : "wb");
      if (!f)
         return;
      uint32_t hdr[4] = { 0x4855504eu /* NPUH */, (uint32_t)va, (uint32_t)(va >> 32), bytes };
      fwrite(hdr, sizeof(hdr), 1, f);
      fwrite((const void *)(uintptr_t)(nvx_mapped[i].cpu + (va - nvx_mapped[i].va)), 1, bytes, f);
      fclose(f);
      s_dumps++;
      return;
   }
   nvx_nvk_log("push dump: VA not CPU-mapped >>12", (long)(va >> 12), (long)bytes);
}


extern volatile uint32_t NvxWinsysLastRmAllocStatus, NvxWinsysLastRmAllocClass;

/* RM user mappings of VRAM/GART cost process address space, and a 32-bit
 * process has little of it (3DMark05 maps hundreds of upload buffers): a map
 * failure there is NV_ERR_OPERATING_SYSTEM from VideoPortMapMemory and Zink
 * then dereferences a NULL transfer. Mappings are kept after nvkmd unmaps
 * them (map/unmap through an escape is expensive) on an idle LRU; when a new
 * map fails, the idle mappings are released and the map is retried. */
static simple_mtx_t nvx_idle_mtx = SIMPLE_MTX_INITIALIZER;
static struct nvkmd_nvx_mem *nvx_idle_head, *nvx_idle_tail; /* head = oldest */

static void
nvx_idle_remove_locked(struct nvkmd_nvx_mem *mem)
{
   if (!mem->idle)
      return;
   if (mem->idle_prev) mem->idle_prev->idle_next = mem->idle_next;
   else nvx_idle_head = mem->idle_next;
   if (mem->idle_next) mem->idle_next->idle_prev = mem->idle_prev;
   else nvx_idle_tail = mem->idle_prev;
   mem->idle_prev = mem->idle_next = NULL;
   mem->idle = false;
}

static void
nvx_idle_add_locked(struct nvkmd_nvx_mem *mem)
{
   if (mem->idle)
      return;
   mem->idle_prev = nvx_idle_tail;
   mem->idle_next = NULL;
   if (nvx_idle_tail) nvx_idle_tail->idle_next = mem;
   else nvx_idle_head = mem;
   nvx_idle_tail = mem;
   mem->idle = true;
}

/* Release every idle mapping; returns how many were released. */
static unsigned
nvx_idle_reclaim(struct NVX_WINSYS_DEVICE *w)
{
   unsigned n = 0;
   simple_mtx_lock(&nvx_idle_mtx);
   while (nvx_idle_head) {
      struct nvkmd_nvx_mem *m = nvx_idle_head;
      nvx_idle_remove_locked(m);
      if (m->cpu_addr) {
         for (unsigned i = 0; i < NVX_MAPPED_TRACK; i++)
            if (nvx_mapped[i].cpu == m->cpu_addr)
               nvx_mapped[i].cpu = 0;
         NvxWinsysOpenRmUnmapMemory(w, m->rm_handle, m->cpu_addr, 0);
         m->cpu_addr = 0;
         n++;
      }
   }
   simple_mtx_unlock(&nvx_idle_mtx);
   return n;
}

static void
nvx_mem_free(struct nvkmd_mem *_mem)
{
   struct nvkmd_nvx_mem *mem = nvkmd_nvx_mem(_mem);
   struct NVX_WINSYS_DEVICE *w = ws(_mem->dev);
   simple_mtx_lock(&nvx_idle_mtx);
   nvx_idle_remove_locked(mem);
   simple_mtx_unlock(&nvx_idle_mtx);
   for (unsigned i = 0; i < NVX_MAPPED_TRACK; i++)
      if (mem->cpu_addr && nvx_mapped[i].cpu == mem->cpu_addr)
         nvx_mapped[i].cpu = 0;
   if (mem->cpu_addr)
      NvxWinsysOpenRmUnmapMemory(w, mem->rm_handle, mem->cpu_addr, 0);
   if (_mem->va)
      nvkmd_va_free(_mem->va);
   NvxWinsysOpenRmFreeObject(w, w->OpenRmDeviceHandle, mem->rm_handle);
   FREE(mem);
}

static VkResult
nvx_mem_map(struct nvkmd_mem *_mem, struct vk_object_base *log_obj,
            enum nvkmd_mem_map_flags flags, void *fixed_addr, void **map_out)
{
   struct nvkmd_nvx_mem *mem = nvkmd_nvx_mem(_mem);
   if (fixed_addr != NULL) /* has_map_fixed = false */
      return vk_error(log_obj, VK_ERROR_MEMORY_MAP_FAILED);
   simple_mtx_lock(&nvx_idle_mtx);
   nvx_idle_remove_locked(mem);
   simple_mtx_unlock(&nvx_idle_mtx);
   if (!mem->cpu_addr &&
       !NvxWinsysOpenRmMapMemory(ws(_mem->dev), mem->rm_handle, 0,
                                 _mem->size_B, 0, &mem->cpu_addr)) {
      unsigned freed = nvx_idle_reclaim(ws(_mem->dev));
      if (!freed ||
          !NvxWinsysOpenRmMapMemory(ws(_mem->dev), mem->rm_handle, 0,
                                    _mem->size_B, 0, &mem->cpu_addr)) {
         nvx_nvk_log("mem_map FAILED handle/size", (long)mem->rm_handle, (long)_mem->size_B);
         return vk_error(log_obj, VK_ERROR_MEMORY_MAP_FAILED);
      }
   }
   simple_mtx_lock(&nvx_idle_mtx);
   mem->active_maps++;
   simple_mtx_unlock(&nvx_idle_mtx);
   nvx_track_mapped(_mem, mem->cpu_addr);
   *map_out = (void *)(uintptr_t)mem->cpu_addr;
   return VK_SUCCESS;
}

static void
nvx_mem_unmap(struct nvkmd_mem *_mem, enum nvkmd_mem_map_flags flags, void *map)
{
   /* Keep the RM mapping (map/unmap churn is expensive through an escape) but
    * make it reclaimable when a later map runs out of address space. */
   struct nvkmd_nvx_mem *mem = nvkmd_nvx_mem(_mem);
   simple_mtx_lock(&nvx_idle_mtx);
   if (mem->active_maps)
      mem->active_maps--;
   if (mem->cpu_addr && !mem->active_maps)
      nvx_idle_add_locked(mem);
   simple_mtx_unlock(&nvx_idle_mtx);
}

static uint32_t
nvx_mem_log_handle(struct nvkmd_mem *_mem)
{ return nvkmd_nvx_mem(_mem)->rm_handle; }

const struct nvkmd_mem_ops nvkmd_nvx_mem_ops = {
   .free = nvx_mem_free,
   .map = nvx_mem_map,
   .unmap = nvx_mem_unmap,
   .log_handle = nvx_mem_log_handle,
};

static VkResult
nvx_alloc_mem(struct nvkmd_dev *dev, struct vk_object_base *log_obj,
              uint64_t size_B, uint64_t align_B, enum nvkmd_mem_flags flags,
              struct nvkmd_mem **mem_out)
{
   struct NVX_WINSYS_DEVICE *w = ws(dev);
   size_B = align64(size_B, MAX2(align_B, NVKMD_NVX_PAGE));

   struct nvkmd_nvx_mem *mem = CALLOC_STRUCT(nvkmd_nvx_mem);
   if (!mem)
      return vk_error(log_obj, VK_ERROR_OUT_OF_HOST_MEMORY);

   const bool sysmem = (flags & NVKMD_MEM_GART) && !(flags & NVKMD_MEM_VRAM);
   const uint64_t va_align_B = MAX2(align_B, NVKMD_NVX_PAGE);
   struct nvx_rm_mem_alloc_params ap;
   memset(&ap, 0, sizeof(ap));
   ap.owner = NVX_HEAP_OWNER_RM_CLIENT_GENERIC;
   ap.type = NVX_OS32_TYPE_IMAGE;
   ap.flags = NVX_OS32_ALLOC_FLAGS_ALIGNMENT_FORCE;
   ap.size = size_B;
   ap.alignment = va_align_B;
   /* CPU caching of the mapping: GART is snooped (cached) like nouveau's
    * TTM GART on x86, so readbacks (Zink's present, vkMapMemory reads) run
    * at cache speed instead of uncached WC reads; BAR-mapped VRAM is WC
    * instead of UC so CPU writes stream. NVX_NVK_LEGACY_CACHING=1 restores
    * WC GART / UC VRAM; a refused attribute also falls back to them. */
   static int legacy_caching = -1;
   if (legacy_caching < 0) {
      const char *e = getenv("NVX_NVK_LEGACY_CACHING");
      legacy_caching = e && e[0] == '1';
   }
   const uint32_t base_attr = sysmem
      ? NVX_OS32_ATTR_PAGE_SIZE_4KB | NVX_OS32_ATTR_LOCATION_PCI |
        NVX_OS32_ATTR_PHYS_NONCONTIG
      : NVX_OS32_ATTR_PAGE_SIZE_4KB | NVX_OS32_ATTR_LOCATION_VIDMEM |
        NVX_OS32_ATTR_PHYS_ALLOW_NONCONTIG;
   const uint32_t legacy_coh = sysmem ? NVX_OS32_ATTR_COHERENCY_WC
                                      : NVX_OS32_ATTR_COHERENCY_UNCACHED;
   const uint32_t fast_coh = sysmem ? NVX_OS32_ATTR_COHERENCY_CACHED
                                    : NVX_OS32_ATTR_COHERENCY_WC;
   ap.attr = base_attr | (legacy_caching ? legacy_coh : fast_coh);
   bool alloc_ok = NvxWinsysOpenRmAllocObject(w, w->OpenRmDeviceHandle,
          sysmem ? NVX_RM_CLASS_MEMORY_SYSTEM : NVX_RM_CLASS_MEMORY_LOCAL_USER,
          &ap, sizeof(ap), &mem->rm_handle) && ap.size >= size_B;
   if (!alloc_ok && !legacy_caching) {
      static unsigned s_fallback_logged;
      if (s_fallback_logged++ < 4)
         nvx_nvk_log("alloc_mem fast caching refused (FAILover to legacy) sys", sysmem, 0);
      if (mem->rm_handle)
         NvxWinsysOpenRmFreeObject(w, w->OpenRmDeviceHandle, mem->rm_handle);
      mem->rm_handle = 0;
      memset(&ap, 0, sizeof(ap));
      ap.owner = NVX_HEAP_OWNER_RM_CLIENT_GENERIC;
      ap.type = NVX_OS32_TYPE_IMAGE;
      ap.flags = NVX_OS32_ALLOC_FLAGS_ALIGNMENT_FORCE;
      ap.size = size_B;
      ap.alignment = va_align_B;
      ap.attr = base_attr | legacy_coh;
      alloc_ok = NvxWinsysOpenRmAllocObject(w, w->OpenRmDeviceHandle,
          sysmem ? NVX_RM_CLASS_MEMORY_SYSTEM : NVX_RM_CLASS_MEMORY_LOCAL_USER,
          &ap, sizeof(ap), &mem->rm_handle) && ap.size >= size_B;
   }
   if (!alloc_ok) {
      nvx_nvk_log("alloc_mem FAILED RM class/status", (long)NvxWinsysLastRmAllocClass,
                  (long)NvxWinsysLastRmAllocStatus);
      nvx_nvk_log(sysmem ? "alloc_mem FAILED sysmem kB" : "alloc_mem FAILED vram kB",
                  (long)(size_B >> 10), (long)mem->rm_handle);
      if (mem->rm_handle)
         NvxWinsysOpenRmFreeObject(w, w->OpenRmDeviceHandle, mem->rm_handle);
      FREE(mem);
      return vk_error(log_obj, VK_ERROR_OUT_OF_DEVICE_MEMORY);
   }

   nvkmd_mem_init(dev, &mem->base, &nvkmd_nvx_mem_ops, flags, size_B,
                  NVKMD_NVX_PAGE);

   VkResult result = nvkmd_dev_alloc_va(dev, log_obj, 0 /* va_flags */,
                                        0 /* pte_kind */, size_B, va_align_B,
                                        0 /* fixed_addr */, &mem->base.va);
   if (result == VK_SUCCESS) {
      result = nvkmd_va_bind_mem(mem->base.va, log_obj, 0, &mem->base, 0, size_B);
      if (result != VK_SUCCESS)
         nvkmd_va_free(mem->base.va);
   }
   if (result != VK_SUCCESS) {
      NvxWinsysOpenRmFreeObject(w, w->OpenRmDeviceHandle, mem->rm_handle);
      FREE(mem);
      return result;
   }
   static unsigned s_logged;
   if (s_logged++ < 48)
      nvx_nvk_log(sysmem ? "alloc_mem sysmem kB/va" : "alloc_mem vram kB/va",
                  (long)(size_B >> 10), (long)mem->base.va->addr);
   *mem_out = &mem->base;
   return VK_SUCCESS;
}

static VkResult
nvx_alloc_tiled_mem(struct nvkmd_dev *dev, struct vk_object_base *log_obj,
                    uint64_t size_B, uint64_t align_B, uint8_t pte_kind,
                    uint16_t tile_mode, enum nvkmd_mem_flags flags,
                    struct nvkmd_mem **mem_out)
{
   /* has_alloc_tiled = false: NVK then uses pte_kind at bind time only. */
   return vk_error(log_obj, VK_ERROR_FEATURE_NOT_PRESENT);
}

static VkResult
nvx_import_dma_buf(struct nvkmd_dev *dev, struct vk_object_base *log_obj,
                   int fd, struct nvkmd_mem **mem_out)
{
   return vk_error(log_obj, VK_ERROR_FEATURE_NOT_PRESENT);
}

/* -------------------------------- VA ---------------------------------- */

static VkResult nvx_va_unbind(struct nvkmd_va *_va, struct vk_object_base *log_obj,
                              uint64_t va_offset_B, uint64_t range_B);

static void
nvx_va_free(struct nvkmd_va *_va)
{
   struct nvkmd_nvx_dev *dev = nvkmd_nvx_dev(_va->dev);
   (void)nvx_va_unbind(_va, NULL, 0, _va->size_B);
   if (nvkmd_nvx_va(_va)->rm_virt) {
      NvxWinsysOpenRmFreeObject(dev->ws, dev->ws->OpenRmDeviceHandle,
                                nvkmd_nvx_va(_va)->rm_virt);
      FREE(nvkmd_nvx_va(_va));
      return;
   }
   simple_mtx_lock(&dev->heap_mutex);
   util_vma_heap_free(&dev->heap, _va->addr, _va->size_B);
   simple_mtx_unlock(&dev->heap_mutex);
   FREE(nvkmd_nvx_va(_va));
}

static VkResult
nvx_va_bind_mem(struct nvkmd_va *_va, struct vk_object_base *log_obj,
                uint64_t va_offset_B, struct nvkmd_mem *mem,
                uint64_t mem_offset_B, uint64_t range_B)
{
   struct nvkmd_nvx_va *va = nvkmd_nvx_va(_va);
   struct nvkmd_nvx_dev *dev = nvkmd_nvx_dev(_va->dev);
   struct nvkmd_nvx_bind *slot = NULL;
   for (unsigned i = 0; i < NVKMD_NVX_VA_MAX_BINDS && !slot; i++)
      if (!va->binds[i].mem_handle)
         slot = &va->binds[i];
   if (!slot) {
      nvx_nvk_log("va_bind: too many binds on one VA", (long)(_va->addr >> 12), 0);
      return vk_error(log_obj, VK_ERROR_OUT_OF_DEVICE_MEMORY);
   }
   const uint64_t gpu = _va->addr + va_offset_B;
   /* The VA range (NV50_MEMORY_VIRTUAL reserved by RM for this device) is client
    * managed: map at exactly the address NVK chose. */
   if (!NvxWinsysOpenRmMapMemoryDmaAt(dev->ws, nvkmd_nvx_mem(mem)->rm_handle,
                                      va->rm_virt ? va->rm_virt : dev->vaspace_handle,
                                      mem_offset_B, range_B,
                                      NVX_OS46_FLAGS_PAGE_SIZE_4KB |
                                      (va->rm_virt ? NVX_OS46_FLAGS_PAGE_KIND_VIRTUAL : 0),
                                      gpu)) {
      nvx_nvk_log("va_bind FAILED va>>12/range kB", (long)(gpu >> 12), (long)(range_B >> 10));
      return vk_error(log_obj, VK_ERROR_OUT_OF_DEVICE_MEMORY);
   }
   slot->va_offset_B = va_offset_B;
   slot->range_B = range_B;
   slot->mem_handle = nvkmd_nvx_mem(mem)->rm_handle;
   return VK_SUCCESS;
}

static VkResult
nvx_va_unbind(struct nvkmd_va *_va, struct vk_object_base *log_obj,
              uint64_t va_offset_B, uint64_t range_B)
{
   struct nvkmd_nvx_va *va = nvkmd_nvx_va(_va);
   struct nvkmd_nvx_dev *dev = nvkmd_nvx_dev(_va->dev);
   /* RM unmaps whole mappings; NVK unbinds what it bound. TODO: sparse VAs
    * must remap to the null page instead. */
   for (unsigned i = 0; i < NVKMD_NVX_VA_MAX_BINDS; i++) {
      struct nvkmd_nvx_bind *b = &va->binds[i];
      if (!b->mem_handle || b->va_offset_B < va_offset_B ||
          b->va_offset_B + b->range_B > va_offset_B + range_B)
         continue;
      if (!NvxWinsysOpenRmUnmapMemoryDma(dev->ws, b->mem_handle,
                                         va->rm_virt ? va->rm_virt : dev->vaspace_handle,
                                         _va->addr + b->va_offset_B, 0)) {
         nvx_nvk_log("va_unbind FAILED va>>12", (long)((_va->addr + b->va_offset_B) >> 12), 0);
         return log_obj ? vk_error(log_obj, VK_ERROR_DEVICE_LOST) : VK_ERROR_DEVICE_LOST;
      }
      b->mem_handle = 0;
   }
   return VK_SUCCESS;
}

const struct nvkmd_va_ops nvkmd_nvx_va_ops = {
   .free = nvx_va_free,
   .bind_mem = nvx_va_bind_mem,
   .unbind = nvx_va_unbind,
};

static VkResult
nvx_alloc_va(struct nvkmd_dev *_dev, struct vk_object_base *log_obj,
             enum nvkmd_va_flags flags, uint8_t pte_kind, uint64_t size_B,
             uint64_t align_B, uint64_t fixed_addr, struct nvkmd_va **va_out)
{
   struct nvkmd_nvx_dev *dev = nvkmd_nvx_dev(_dev);
   if (flags & (NVKMD_VA_ALLOC_FIXED | NVKMD_VA_REPLAY))
      return vk_error(log_obj, VK_ERROR_FEATURE_NOT_PRESENT); /* no BDA replay */

   struct nvkmd_nvx_va *va = CALLOC_STRUCT(nvkmd_nvx_va);
   if (!va)
      return vk_error(log_obj, VK_ERROR_OUT_OF_HOST_MEMORY);

   if (pte_kind && !(flags & NVKMD_VA_SPARSE)) {
      /* RM takes a mapping's PTE kind from the virtual object it is mapped
       * into (NVOS46 PAGE_KIND_VIRTUAL), one kind per object: give kinded
       * VAs (block-linear/depth images) their own NV50_MEMORY_VIRTUAL.  Type
       * and attrs follow the miniport's VRAM depth-BO path; the Turing+ kind
       * numbers are 1 Z16, 2 S8, 3 S8Z24, 4 ZF32_X24S8, 5 Z24S8, 6 generic. */
      uint32_t type = NVX_OS32_TYPE_DEPTH, zs = 0;
      switch (pte_kind) {
      case 1: zs = NVX_OS32_ATTR_ZS_PACKING(7); break;                          /* Z16 */
      case 2: zs = NVX_OS32_ATTR_ZS_PACKING(0) | NVX_OS32_ATTR_DEPTH_8; break;   /* S8 */
      case 3: zs = NVX_OS32_ATTR_ZS_PACKING(1); break;                          /* S8Z24 */
      case 4: zs = NVX_OS32_ATTR_Z_TYPE_FLOAT | NVX_OS32_ATTR_ZS_PACKING(5); break; /* ZF32_X24S8 */
      case 5: zs = NVX_OS32_ATTR_ZS_PACKING(0); break;                          /* Z24S8 */
      default: type = NVX_OS32_TYPE_IMAGE; break;                               /* generic */
      }
      struct nvx_rm_mem_alloc_params vp;
      memset(&vp, 0, sizeof(vp));
      vp.owner = NVX_HEAP_OWNER_RM_CLIENT_GENERIC;
      vp.type = type;
      vp.flags = NVX_OS32_ALLOC_FLAGS_VIRTUAL | NVX_OS32_ALLOC_FLAGS_ALIGNMENT_FORCE |
                 NVX_OS32_ALLOC_FLAGS_USE_BEGIN_END;
      vp.attr = NVX_OS32_ATTR_PAGE_SIZE_4KB | NVX_OS32_ATTR_LOCATION_VIDMEM |
                NVX_OS32_ATTR_FORMAT_BLOCK_LINEAR | zs;
      vp.format = pte_kind;
      vp.size = align64(size_B, NVKMD_NVX_PAGE);
      vp.alignment = MAX2(align_B, (uint64_t)NVKMD_NVX_PAGE);
      vp.rangeLo = NVKMD_NVX_HEAP_START;
      vp.rangeHi = NVKMD_NVX_HEAP_END - 1;
      vp.hVASpace = dev->ws->OpenRmVaSpaceHandle;
      if (!NvxWinsysOpenRmAllocObject(dev->ws, dev->ws->OpenRmDeviceHandle,
                                      NVX_RM_CLASS_NV50_MEMORY_VIRTUAL, &vp, sizeof(vp),
                                      &va->rm_virt) ||
          vp.size < size_B || !vp.offset || vp.offset + vp.size > NVKMD_NVX_HEAP_END ||
          (vp.offset & (MAX2(align_B, (uint64_t)NVKMD_NVX_PAGE) - 1))) {
         nvx_nvk_log("alloc_va: kinded VA FAILED kind/kB", pte_kind, (long)(size_B >> 10));
         nvx_nvk_log("alloc_va FAILED RM class/status", (long)NvxWinsysLastRmAllocClass,
                     (long)NvxWinsysLastRmAllocStatus);
         if (va->rm_virt)
            NvxWinsysOpenRmFreeObject(dev->ws, dev->ws->OpenRmDeviceHandle, va->rm_virt);
         FREE(va);
         return vk_error(log_obj, VK_ERROR_OUT_OF_DEVICE_MEMORY);
      }
      static unsigned s_kind_logged;
      if (s_kind_logged++ < 16)
         nvx_nvk_log("alloc_va: kind/va>>12", pte_kind, (long)(vp.offset >> 12));
      va->base.ops = &nvkmd_nvx_va_ops;
      va->base.dev = _dev;
      va->base.flags = flags;
      va->base.pte_kind = pte_kind;
      va->base.addr = vp.offset;
      va->base.size_B = size_B;
      *va_out = &va->base;
      return VK_SUCCESS;
   }

   simple_mtx_lock(&dev->heap_mutex);
   uint64_t addr = util_vma_heap_alloc(&dev->heap, size_B,
                                       MAX2(align_B, NVKMD_NVX_PAGE));
   simple_mtx_unlock(&dev->heap_mutex);
   if (!addr) {
      FREE(va);
      return vk_errorf(log_obj, VK_ERROR_OUT_OF_DEVICE_MEMORY, "VA exhausted");
   }
   va->base.ops = &nvkmd_nvx_va_ops;
   va->base.dev = _dev;
   va->base.flags = flags;
   va->base.pte_kind = pte_kind;
   va->base.addr = addr;
   va->base.size_B = size_B;
   *va_out = &va->base;
   return VK_SUCCESS;
}


/* ---------------------------- CPU sync type ----------------------------- */
/* Every submit here completes on the CPU before its signals are written
 * (nvx_ctx_signal host-waits the channel fence first), so a vk_sync is just a
 * value under a lock.  Binary syncs use 0/1.  Waits poll: XP/NT4/9x have no
 * condition variables, and a signal is always at most one fence wait away.
 * GPU_WAIT + WAIT_PENDING put the runtime in ASSISTED timeline mode
 * (threaded-on-demand submit), so a submit never blocks on a signal that has
 * not been submitted yet; "pending" equals "signalled" for this backend. */
/* vk_sync backed by the channel's GPU fence. A queue signal does not wait:
 * it records (value, fence) as pending, and the point is reached once the
 * miniport reports that fence retired (NVK_WAIT with timeout 0 is a query).
 * One GR channel per client, so fences retire in submission order. CPU
 * waits block in the kernel on the needed fence instead of sleep-polling
 * (Sleep(1) is 10-15 ms on XP). */
#define NVX_SYNC_MAX_PENDING 16
struct nvx_cpu_sync {
   struct vk_sync base;
   uint64_t value;
   uint32_t npend;
   uint64_t pend_value[NVX_SYNC_MAX_PENDING];
   uint64_t pend_fence[NVX_SYNC_MAX_PENDING];
   struct NVX_WINSYS_DEVICE *ws;
};

static simple_mtx_t nvx_sync_mtx = SIMPLE_MTX_INITIALIZER;

static bool
nvx_fence_retired(struct NVX_WINSYS_DEVICE *w, uint64_t fence, uint32_t timeout_ms)
{
   if (!w || !fence || fence <= w->CompletedFence)
      return true;
   {
      unsigned long long t0 = nvx_prof_begin();
      bool r = NvxWinsysNvkWait(w, 0, fence, timeout_ms) != 0;
      nvx_prof_end(NVXP_FENCE, t0);
      return r;
   }
}

/* Fold retired pending points into value. Caller holds nvx_sync_mtx. */
static void
nvx_sync_resolve_locked(struct nvx_cpu_sync *s)
{
   uint32_t k = 0;
   while (k < s->npend && nvx_fence_retired(s->ws, s->pend_fence[k], 0)) {
      if (s->pend_value[k] > s->value)
         s->value = s->pend_value[k];
      k++;
   }
   if (k) {
      memmove(s->pend_value, s->pend_value + k, (s->npend - k) * sizeof(uint64_t));
      memmove(s->pend_fence, s->pend_fence + k, (s->npend - k) * sizeof(uint64_t));
      s->npend -= k;
   }
}

static VkResult
nvx_sync_init(struct vk_device *d, struct vk_sync *s, uint64_t initial)
{
   struct nvx_cpu_sync *c = (struct nvx_cpu_sync *)s;
   c->value = initial;
   c->npend = 0;
   c->ws = NULL;
   return VK_SUCCESS;
}

static void nvx_sync_finish(struct vk_device *d, struct vk_sync *s) { }

static VkResult
nvx_sync_signal(struct vk_device *d, struct vk_sync *s, uint64_t value)
{
   struct nvx_cpu_sync *c = (struct nvx_cpu_sync *)s;
   simple_mtx_lock(&nvx_sync_mtx);
   c->value = (s->flags & VK_SYNC_IS_TIMELINE) ? value : 1;
   c->npend = 0;
   simple_mtx_unlock(&nvx_sync_mtx);
   return VK_SUCCESS;
}

/* Queue-side signal: completes when `fence` retires on the GPU. */
static void
nvx_sync_signal_at_fence(struct vk_sync *s, uint64_t value, uint64_t fence,
                         struct NVX_WINSYS_DEVICE *w)
{
   struct nvx_cpu_sync *c = (struct nvx_cpu_sync *)s;
   if (!(s->flags & VK_SYNC_IS_TIMELINE))
      value = 1;
   simple_mtx_lock(&nvx_sync_mtx);
   c->ws = w;
   nvx_sync_resolve_locked(c);
   if (c->npend == NVX_SYNC_MAX_PENDING) {
      /* Full: retire the oldest point by waiting for it (rare). */
      uint64_t f = c->pend_fence[0];
      simple_mtx_unlock(&nvx_sync_mtx);
      (void)nvx_fence_retired(w, f, 10000);
      simple_mtx_lock(&nvx_sync_mtx);
      nvx_sync_resolve_locked(c);
   }
   if (c->npend < NVX_SYNC_MAX_PENDING) {
      c->pend_value[c->npend] = value;
      c->pend_fence[c->npend] = fence;
      c->npend++;
   } else if (value > c->value) {
      c->value = value; /* unreachable fallback: never lose a signal */
   }
   simple_mtx_unlock(&nvx_sync_mtx);
}

static VkResult
nvx_sync_get_value(struct vk_device *d, struct vk_sync *s, uint64_t *value)
{
   struct nvx_cpu_sync *c = (struct nvx_cpu_sync *)s;
   simple_mtx_lock(&nvx_sync_mtx);
   nvx_sync_resolve_locked(c);
   *value = c->value;
   simple_mtx_unlock(&nvx_sync_mtx);
   return VK_SUCCESS;
}

static VkResult
nvx_sync_reset(struct vk_device *d, struct vk_sync *s)
{
   struct nvx_cpu_sync *c = (struct nvx_cpu_sync *)s;
   simple_mtx_lock(&nvx_sync_mtx);
   c->value = 0;
   c->npend = 0;
   simple_mtx_unlock(&nvx_sync_mtx);
   return VK_SUCCESS;
}

static VkResult
nvx_sync_move(struct vk_device *d, struct vk_sync *dst, struct vk_sync *src)
{
   struct nvx_cpu_sync *a = (struct nvx_cpu_sync *)dst;
   struct nvx_cpu_sync *b = (struct nvx_cpu_sync *)src;
   simple_mtx_lock(&nvx_sync_mtx);
   a->value = b->value;
   a->npend = b->npend;
   a->ws = b->ws;
   memcpy(a->pend_value, b->pend_value, sizeof(a->pend_value));
   memcpy(a->pend_fence, b->pend_fence, sizeof(a->pend_fence));
   b->value = 0;
   b->npend = 0;
   simple_mtx_unlock(&nvx_sync_mtx);
   return VK_SUCCESS;
}

/* Caller holds the lock and has resolved the sync. Returns true if done;
 * otherwise *need_fence is the earliest pending fence that would finish it
 * (0 if it still waits for a signal that has not been submitted). */
static bool
nvx_sync_done(const struct vk_sync_wait *w, uint64_t *need_fence)
{
   const struct nvx_cpu_sync *s = (const struct nvx_cpu_sync *)w->sync;
   const bool tl = (w->sync->flags & VK_SYNC_IS_TIMELINE) != 0;
   *need_fence = 0;
   if (tl ? s->value >= w->wait_value : s->value != 0)
      return true;
   for (uint32_t k = 0; k < s->npend; k++) {
      if (!tl || s->pend_value[k] >= w->wait_value) {
         *need_fence = s->pend_fence[k];
         break;
      }
   }
   return false;
}

static VkResult
nvx_sync_wait_many(struct vk_device *d, uint32_t n, const struct vk_sync_wait *waits,
                   enum vk_sync_wait_flags flags, uint64_t abs_timeout_ns)
{
   /* WAIT_PENDING: the point only has to be submitted, not completed. */
   const bool pending_only = (flags & VK_SYNC_WAIT_PENDING) != 0;
   for (unsigned spin = 0;; spin++) {
      uint32_t done = 0;
      uint64_t block_fence = 0;
      struct NVX_WINSYS_DEVICE *block_ws = NULL;
      simple_mtx_lock(&nvx_sync_mtx);
      for (uint32_t i = 0; i < n; i++) {
         struct nvx_cpu_sync *s = (struct nvx_cpu_sync *)waits[i].sync;
         uint64_t need;
         nvx_sync_resolve_locked(s);
         if (nvx_sync_done(&waits[i], &need) || (pending_only && need)) {
            done++;
         } else if (need && !block_fence) {
            block_fence = need;
            block_ws = s->ws;
         }
      }
      simple_mtx_unlock(&nvx_sync_mtx);
      if (done == n || (done && (flags & VK_SYNC_WAIT_ANY)))
         return VK_SUCCESS;
      const uint64_t now = os_time_get_nano();
      if (now >= abs_timeout_ns)
         return VK_TIMEOUT;
      if (block_fence) {
         /* Block in the miniport on the GPU fence (bounded by the timeout). */
         uint64_t left_ms = (abs_timeout_ns - now) / 1000000u;
         (void)nvx_fence_retired(block_ws, block_fence,
                                 (uint32_t)MIN2(MAX2(left_ms, 1u), 1000u));
         continue;
      }
      /* Waiting for a CPU signal or a not-yet-submitted point. */
      os_time_sleep(spin < 256 ? 0 : 1000);
   }
}

static VkResult
nvx_sync_wait(struct vk_device *d, struct vk_sync *s, uint64_t value,
              enum vk_sync_wait_flags flags, uint64_t abs_timeout_ns)
{
   const struct vk_sync_wait w = { .sync = s, .stage_mask = ~(VkPipelineStageFlags2)0,
                                   .wait_value = value };
   return nvx_sync_wait_many(d, 1, &w, flags, abs_timeout_ns);
}

static const struct vk_sync_type nvx_cpu_sync_type = {
   .size = sizeof(struct nvx_cpu_sync),
   .features = VK_SYNC_FEATURE_BINARY | VK_SYNC_FEATURE_TIMELINE |
               VK_SYNC_FEATURE_GPU_WAIT | VK_SYNC_FEATURE_GPU_MULTI_WAIT |
               VK_SYNC_FEATURE_CPU_WAIT | VK_SYNC_FEATURE_CPU_RESET |
               VK_SYNC_FEATURE_CPU_SIGNAL | VK_SYNC_FEATURE_WAIT_ANY |
               VK_SYNC_FEATURE_WAIT_PENDING,
   .init = nvx_sync_init, .finish = nvx_sync_finish, .signal = nvx_sync_signal,
   .get_value = nvx_sync_get_value, .reset = nvx_sync_reset, .move = nvx_sync_move,
   .wait = nvx_sync_wait, .wait_many = nvx_sync_wait_many,
};

/* ------------------------------ contexts ------------------------------ */

static void nvx_ctx_destroy(struct nvkmd_ctx *c) { FREE(nvkmd_nvx_ctx(c)); }

static VkResult
nvx_ctx_wait(struct nvkmd_ctx *c, struct vk_object_base *log_obj,
             uint32_t n, const struct vk_sync_wait *waits)
{
   /* Every exec ctx of this client submits on the same in-order GR channel,
    * so a point that is already submitted (pending on that channel's fence)
    * is ordered before anything this ctx submits next: only wait until it
    * is submitted. Bind ctxs (no channel; RM binds run synchronously on the
    * CPU) and foreign sync types still need full completion. */
   const bool in_order = nvkmd_nvx_ctx(c)->channel != 0;
   for (uint32_t i = 0; i < n; i++) {
      const bool ours = waits[i].sync->type == &nvx_cpu_sync_type;
      VkResult r = vk_sync_wait(log_obj->device, waits[i].sync,
                                waits[i].wait_value,
                                (in_order && ours) ? VK_SYNC_WAIT_PENDING
                                                   : VK_SYNC_WAIT_COMPLETE,
                                UINT64_MAX);
      if (r != VK_SUCCESS)
         return vk_error(log_obj, r);
   }
   return VK_SUCCESS;
}

static VkResult
nvx_ctx_exec(struct nvkmd_ctx *_c, struct vk_object_base *log_obj,
             uint32_t count, const struct nvkmd_ctx_exec *execs)
{
   struct nvkmd_nvx_ctx *c = nvkmd_nvx_ctx(_c);
   struct nvx_nvk_exec_entry e[64];
   if (count > ARRAY_SIZE(e))
      return vk_error(log_obj, VK_ERROR_OUT_OF_HOST_MEMORY); /* TODO chunk */
   for (uint32_t i = 0; i < count; i++)
      e[i] = (struct nvx_nvk_exec_entry) {
         .addr = execs[i].addr, .size_B = execs[i].size_B,
         .flags = (execs[i].incomplete ? 1 : 0) |
                  (execs[i].no_prefetch ? 2 : 0),
      };
   if (nvx_nvk_log_enabled()) {
      nvx_nvk_log("exec count/first_va", (long)count, count ? (long)e[0].addr : 0);
      for (uint32_t i = 0; i < count; i++)
         nvx_dump_push(e[i].addr, e[i].size_B);
   }
   unsigned long long nvxp_t0 = nvx_prof_begin();
   bool nvxp_ok = NvxWinsysNvkExec(ws(_c->dev), c->channel, count, e, &c->last_fence);
   nvx_prof_end(NVXP_EXEC, nvxp_t0);
   if (!nvxp_ok) {
      { extern int g_nvx_exec_why; extern uint32_t g_nvx_exec_dbg[8];
        nvx_nvk_log("exec FAILED why/channel", (long)g_nvx_exec_why, (long)c->channel);
        for (int k = 0; k < 6; k++) nvx_nvk_log("  dbg", k, (long)g_nvx_exec_dbg[k]); }
      return vk_error(log_obj, VK_ERROR_DEVICE_LOST);
   }
   return VK_SUCCESS;
}

static VkResult
nvx_ctx_bind(struct nvkmd_ctx *c, struct vk_object_base *log_obj,
             uint32_t count, const struct nvkmd_ctx_bind *binds)
{
   for (uint32_t i = 0; i < count; i++) {
      VkResult r = binds[i].op == NVKMD_BIND_OP_BIND
         ? nvx_va_bind_mem(binds[i].va, log_obj, binds[i].va_offset_B,
                           binds[i].mem, binds[i].mem_offset_B,
                           binds[i].range_B)
         : nvx_va_unbind(binds[i].va, log_obj, binds[i].va_offset_B,
                         binds[i].range_B);
      if (r != VK_SUCCESS)
         return r;
   }
   return VK_SUCCESS;
}

static VkResult
nvx_ctx_flush(struct nvkmd_ctx *c, struct vk_object_base *log_obj)
{ return VK_SUCCESS; /* exec already kicked GPPUT */ }

static VkResult
nvx_ctx_sync(struct nvkmd_ctx *_c, struct vk_object_base *log_obj)
{
   struct nvkmd_nvx_ctx *c = nvkmd_nvx_ctx(_c);
   unsigned long long nvxp_t0 = nvx_prof_begin();
   bool nvxp_ok = !c->last_fence ||
       NvxWinsysNvkWait(ws(_c->dev), c->channel, c->last_fence, 10000);
   nvx_prof_end(NVXP_SYNC, nvxp_t0);
   if (!nvxp_ok) {
      nvx_nvk_log("sync wait FAILED fence", (long)c->last_fence, 0);
      return vk_error(log_obj, VK_ERROR_DEVICE_LOST);
   }
   return VK_SUCCESS;
}

static VkResult
nvx_ctx_signal(struct nvkmd_ctx *c, struct vk_object_base *log_obj,
               uint32_t n, const struct vk_sync_signal *signals)
{
   /* No host wait: each signal completes when the last exec's fence
    * retires (nvx_sync_signal_at_fence). Nothing submitted yet -> now. */
   struct nvkmd_nvx_ctx *nc = nvkmd_nvx_ctx(c);
   for (uint32_t i = 0; i < n; i++) {
      if (signals[i].sync->type != &nvx_cpu_sync_type || !nc->last_fence) {
         VkResult r = vk_sync_signal(log_obj->device, signals[i].sync,
                                     signals[i].signal_value);
         if (r != VK_SUCCESS)
            return vk_error(log_obj, r);
         continue;
      }
      nvx_sync_signal_at_fence(signals[i].sync, signals[i].signal_value,
                               nc->last_fence, ws(c->dev));
   }
   return VK_SUCCESS;
}

const struct nvkmd_ctx_ops nvkmd_nvx_ctx_ops = {
   .destroy = nvx_ctx_destroy, .wait = nvx_ctx_wait, .exec = nvx_ctx_exec,
   .bind = nvx_ctx_bind, .signal = nvx_ctx_signal, .flush = nvx_ctx_flush,
   .sync = nvx_ctx_sync,
};

static VkResult
nvx_create_ctx(struct nvkmd_dev *dev, struct vk_object_base *log_obj,
               enum nvkmd_engines engines, struct nvkmd_ctx **ctx_out)
{
   struct nvkmd_nvx_ctx *c = CALLOC_STRUCT(nvkmd_nvx_ctx);
   if (!c)
      return vk_error(log_obj, VK_ERROR_OUT_OF_HOST_MEMORY);
   c->base.ops = &nvkmd_nvx_ctx_ops;
   c->base.dev = dev;
   /* One GR channel per client today (NvxWinsysOpenNouveauChannel); a bind-only
    * ctx needs no channel because RM binds are synchronous. */
   c->channel = (engines & NVKMD_ENGINE_BIND) ? 0 : ws(dev)->NouveauChannelHandle;
   *ctx_out = &c->base;
   return VK_SUCCESS;
}

/* ---------------------------- device / pdev ---------------------------- */

static void nvx_dev_destroy(struct nvkmd_dev *_d)
{
   struct nvkmd_nvx_dev *d = nvkmd_nvx_dev(_d);
   NvxWinsysOpenRmFreeObject(d->ws, d->ws->OpenRmDeviceHandle, d->vaspace_handle);
   util_vma_heap_finish(&d->heap);
   simple_mtx_destroy(&d->heap_mutex);
   FREE(d);
}

static uint64_t nvx_dev_ts(struct nvkmd_dev *d) { return 0; /* TODO GET_GPU_TIME ctrl */ }
static int nvx_dev_fd(struct nvkmd_dev *d) { return -1; }

const struct nvkmd_dev_ops nvkmd_nvx_dev_ops = {
   .destroy = nvx_dev_destroy, .get_gpu_timestamp = nvx_dev_ts,
   .get_drm_fd = nvx_dev_fd, .alloc_mem = nvx_alloc_mem,
   .alloc_tiled_mem = nvx_alloc_tiled_mem, .import_dma_buf = nvx_import_dma_buf,
   .alloc_va = nvx_alloc_va, .create_ctx = nvx_create_ctx,
};

static VkResult
nvx_create_dev(struct nvkmd_pdev *_pdev, struct vk_object_base *log_obj,
               struct nvkmd_dev **dev_out)
{
   struct nvkmd_nvx_pdev *pdev = nvkmd_nvx_pdev(_pdev);
   struct nvkmd_nvx_dev *dev = CALLOC_STRUCT(nvkmd_nvx_dev);
   if (!dev)
      return vk_error(log_obj, VK_ERROR_OUT_OF_HOST_MEMORY);
   dev->base.ops = &nvkmd_nvx_dev_ops;
   dev->base.pdev = _pdev;
   dev->base.va_start = NVKMD_NVX_HEAP_START;
   dev->base.va_end = NVKMD_NVX_HEAP_END;
   dev->ws = pdev->ws;
   list_inithead(&dev->base.mems);
   simple_mtx_init(&dev->base.mems_mutex, mtx_plain);
   simple_mtx_init(&dev->heap_mutex, mtx_plain);

   struct nvx_rm_mem_alloc_params vp;
   memset(&vp, 0, sizeof(vp));
   vp.owner = NVX_HEAP_OWNER_RM_CLIENT_GENERIC;
   vp.type = NVX_OS32_TYPE_IMAGE;
   vp.flags = NVX_OS32_ALLOC_FLAGS_VIRTUAL | NVX_OS32_ALLOC_FLAGS_ALIGNMENT_FORCE |
              NVX_OS32_ALLOC_FLAGS_USE_BEGIN_END;
   vp.attr = NVX_OS32_ATTR_PAGE_SIZE_4KB | NVX_OS32_ATTR_LOCATION_PCI |
             NVX_OS32_ATTR_PHYS_NONCONTIG;
   vp.size = NVKMD_NVX_HEAP_SIZE;
   vp.alignment = (uint64_t)2 << 20;
   vp.rangeLo = NVKMD_NVX_HEAP_START;
   vp.rangeHi = NVKMD_NVX_HEAP_END - 1;
   vp.hVASpace = dev->ws->OpenRmVaSpaceHandle;
   nvx_nvk_log("create_dev: reserve VA GiB", (long)(NVKMD_NVX_HEAP_SIZE >> 30), 0);
   if (!NvxWinsysOpenRmAllocObject(dev->ws, dev->ws->OpenRmDeviceHandle,
                                   NVX_RM_CLASS_NV50_MEMORY_VIRTUAL, &vp, sizeof(vp),
                                   &dev->vaspace_handle) ||
       vp.size < NVKMD_NVX_HEAP_SIZE || vp.offset < NVKMD_NVX_HEAP_START ||
       vp.offset + vp.size > NVKMD_NVX_HEAP_END) {
      nvx_nvk_log("create_dev: VA reservation FAILED off>>20/size>>20",
                  (long)(vp.offset >> 20), (long)(vp.size >> 20));
      if (dev->vaspace_handle)
         NvxWinsysOpenRmFreeObject(dev->ws, dev->ws->OpenRmDeviceHandle, dev->vaspace_handle);
      FREE(dev);
      return vk_error(log_obj, VK_ERROR_INITIALIZATION_FAILED);
   }
   dev->base.va_start = vp.offset;
   dev->base.va_end = vp.offset + vp.size;
   util_vma_heap_init(&dev->heap, vp.offset, vp.size);
   nvx_nvk_log("create_dev: VA range MiB start/size", (long)(vp.offset >> 20), (long)(vp.size >> 20));
   /* The GR channel NVK_EXEC submits on (one per client today). */
   if (!dev->ws->NouveauChannelHandle && !NvxWinsysOpenNouveauChannel(dev->ws)) {
      nvx_nvk_log("create_dev: channel FAILED", 0, 0);
      NvxWinsysOpenRmFreeObject(dev->ws, dev->ws->OpenRmDeviceHandle,
                                dev->vaspace_handle);
      FREE(dev);
      return vk_error(log_obj, VK_ERROR_INITIALIZATION_FAILED);
   }
   nvx_nvk_log("create_dev: channel", (long)dev->ws->NouveauChannelHandle, 0);
   *dev_out = &dev->base;
   return VK_SUCCESS;
}

/* ---------------------- device info from the NVX caps ---------------------- */

/* Chipset -> SM, same table as nouveau_ws_device.c (upstream's copy is static). */
static uint8_t
nvx_sm_for_chipset(uint16_t chipset)
{
   if (chipset >= 0x190) return 89;
   if (chipset >= 0x180) return 90;
   if (chipset == 0x17b) return 87;
   if (chipset >= 0x172) return 86;
   if (chipset >= 0x170) return 80;
   if (chipset >= 0x160) return 75;
   return 0; /* pre-Turing is not supported by this backend (needs GSP) */
}

static uint8_t
nvx_max_warps_per_mp(uint8_t sm)
{
   switch (sm) {
   case 75: return 32;
   case 86: case 87: case 89: return 48;
   default: return 64; /* 80, 90 */
   }
}

/* Class numbers per architecture (Turing/Ampere/Ada only: the GSP-only parts
 * OpenRM 535 supports).  3D comes from the miniport when it reports one. */
static void
nvx_fill_classes(struct nv_device_info *i, uint32_t graphics_class)
{
   i->cls_eng2d = 0x902d;  /* FERMI_TWOD_A */
   i->cls_m2mf = 0xa140;   /* KEPLER_INLINE_TO_MEMORY_B */
   if (i->chipset >= 0x190) {
      i->cls_eng3d = 0xc997;    /* ADA_A */
      i->cls_compute = 0xc9c0;  /* ADA_COMPUTE_A */
      i->cls_copy = 0xc7b5;     /* AMPERE_DMA_COPY_B */
   } else if (i->chipset >= 0x172) {
      i->cls_eng3d = 0xc797;    /* AMPERE_B (GA10x; GA100 is AMPERE_A) */
      i->cls_compute = 0xc7c0;  /* AMPERE_COMPUTE_B */
      i->cls_copy = 0xc7b5;     /* AMPERE_DMA_COPY_B */
   } else if (i->chipset >= 0x170) {
      i->cls_eng3d = 0xc697;    /* AMPERE_A (GA100) */
      i->cls_compute = 0xc6c0;  /* AMPERE_COMPUTE_A */
      i->cls_copy = 0xc6b5;     /* AMPERE_DMA_COPY_A */
   } else {
      i->cls_eng3d = 0xc597;    /* TURING_A */
      i->cls_compute = 0xc5c0;  /* TURING_COMPUTE_A */
      i->cls_copy = 0xc5b5;     /* TURING_DMA_COPY_A */
   }
   if (graphics_class)
      i->cls_eng3d = (uint16_t)graphics_class;
}

static VkResult
nvx_fill_dev_info(struct nv_device_info *info,
                  const struct NVX_WINSYS_DEVICE *ws_dev)
{
   const NVX_WINSYS_DEVICE *w = ws_dev;
   const uint16_t chipset = (uint16_t)w->caps.Chipset;
   const uint32_t gpc = w->OpenRmGraphUnits & 0xffu;
   const uint32_t tpc = w->OpenRmGraphUnits >> 8;

   if (!w->OpenRmReady || !nvx_sm_for_chipset(chipset) || !gpc || !tpc ||
       !w->caps.VramApertureBytes)
      return VK_ERROR_INCOMPATIBLE_DRIVER;

   memset(info, 0, sizeof(*info));
   info->type = NV_DEVICE_TYPE_DIS;
   info->device_id = (uint16_t)w->caps.DeviceId;
   info->chipset = chipset;
   snprintf(info->chipset_name, sizeof(info->chipset_name), "NV%X", chipset);
   /* TODO: marketing name (sChipsReleased) once that table is linked in. */
   snprintf(info->device_name, sizeof(info->device_name),
            "NVIDIA GPU %04X (NVX)", info->device_id);

   if (w->caps.PciLocation & 0x80000000u) {
      const uint32_t slot = (w->caps.PciLocation >> 8) & 0xffu;
      info->pci.bus = (uint8_t)(w->caps.PciLocation & 0xffu);
      info->pci.dev = (uint8_t)(slot & 0x1fu);
      info->pci.func = (uint8_t)(slot >> 5);
   }

   info->sm = nvx_sm_for_chipset(chipset);
   info->gpc_count = (uint8_t)gpc;
   info->tpc_count = (uint16_t)tpc;
   info->mp_per_tpc = 2; /* Volta and newer */
   info->max_warps_per_mp = nvx_max_warps_per_mp(info->sm);
   nvx_fill_classes(info, w->caps.GraphicsClass);
   info->vram_size_B = w->caps.VramApertureBytes;
   /* The RM BAR1 window is not guaranteed to cover VRAM: claim a conservative
    * 256 MiB so NVK keeps a separate BAR-visible heap. */
   info->bar_size_B = MIN2(info->vram_size_B, (uint64_t)256 << 20);
   return VK_SUCCESS;
}

/* ------------------------------- transport ------------------------------- */

#include <stdio.h>
/* Diagnostics for pdev bring-up: C:\nvx_nvk.log (the serial pump does not reach DWM-hosted processes). */
void nvx_nvk_log(const char *what, long a, long b);
/* Diagnostics are opt-in (NVX_NVK_LOG=1 or C:\\nvx_nvk_log.txt exists): a
 * per-submit fopen/fclose cost more than the GPU work of a small frame.
 * Lines containing "FAIL" are always written. */
static int
nvx_nvk_log_enabled(void)
{
   static int enabled = -1;
   if (enabled < 0) {
      const char *e = getenv("NVX_NVK_LOG");
      FILE *f;
      enabled = e && e[0] == '1';
      if (!enabled && (f = fopen("C:\\nvx_nvk_log.txt", "r"))) {
         enabled = 1;
         fclose(f);
      }
   }
   return enabled;
}
void
nvx_nvk_log(const char *what, long a, long b)
{
   if (!nvx_nvk_log_enabled() && !strstr(what, "FAIL"))
      return;
   FILE *f = fopen("C:\\nvx_nvk.log", "a");
   if (!f)
      return;
   fprintf(f, "%s %ld 0x%lx\n", what, a, b);
   fclose(f);
}

/* A host (the WDDM UMD, which talks D3DKMTEscape, not ExtEscape) can hand NVK
 * its escape transport before the Vulkan instance is created. Without it the
 * display-DC transport is used. */
static NVX_WINSYS_ESCAPE g_ext_escape;
static void *g_ext_opaque;

__declspec(dllexport) void nvx_nvk_set_transport(NVX_WINSYS_ESCAPE escape, void *opaque);
__declspec(dllexport) void
nvx_nvk_set_transport(NVX_WINSYS_ESCAPE escape, void *opaque)
{
   g_ext_escape = escape;
   g_ext_opaque = opaque;
}

static struct NVX_WINSYS_DEVICE *
nvx_open_transport(void)
{
   struct NVX_WINSYS_DEVICE *w = CALLOC_STRUCT(NVX_WINSYS_DEVICE);
   if (!w)
      return NULL;
   if (g_ext_escape) {
      if (!NvxWinsysInit(w, g_ext_escape, g_ext_opaque)) {
         nvx_nvk_log("NvxWinsysInit failed stage/esc", (long)w->InitFailure, (long)w->InitFailureEscapeResult);
         FREE(w);
         return NULL;
      }
      return w;
   }
   /* Win9x: the 16-bit display driver carries no NVX escapes; talk to the
    * NVX VxD over DIOC, as the Win98 ICD does (nvx_winsys_win9x.c). */
   if (GetVersion() & 0x80000000U) {
      if (!NvxWinsysInitWin9xVxd(w)) {
         nvx_nvk_log("Win9x VxD transport failed stage/esc",
                     (long)w->InitFailure, (long)w->InitFailureEscapeResult);
         FREE(w);
         return NULL;
      }
      return w;
   }
   /* A screen DC maps to the primary monitor (NvxWinsysInitHdc opens a DC on
    * that monitor's device); GetDC(NULL) itself is the virtual-screen DC, which
    * is not valid for adapter escapes on multi-head WDDM setups. */
   HDC screen = GetDC(NULL);
   int ok = NvxWinsysInitHdc(w, screen);
   if (screen)
      ReleaseDC(NULL, screen);
   if (!ok) {
      nvx_nvk_log("InitHdc failed stage/esc", (long)w->InitFailure, (long)w->InitFailureEscapeResult);
      nvx_nvk_log("InitHdc failed out size/op", (long)w->InitFailureOutputSize, (long)w->InitFailureOutputOperation);
      FREE(w);
      return NULL;
   }
   return w;
}

static void
nvx_close_transport(struct NVX_WINSYS_DEVICE *w)
{
   NvxWinsysCloseNouveauChannel(w);
   NvxWinsysCloseOpenRmClient(w);
   NvxWinsysCloseClient(w);
   if (w->release_transport)
      w->release_transport(w->opaque);
   FREE(w);
}

static void
nvx_pdev_destroy(struct nvkmd_pdev *p)
{
   struct nvkmd_nvx_pdev *pdev = nvkmd_nvx_pdev(p);
   nvx_close_transport(pdev->ws);
   FREE(pdev);
}

static uint64_t nvx_pdev_vram_used(struct nvkmd_pdev *p) { return 0; }
static int nvx_pdev_primary_fd(struct nvkmd_pdev *p) { return -1; }

const struct nvkmd_pdev_ops nvkmd_nvx_pdev_ops = {
   .destroy = nvx_pdev_destroy, .get_vram_used = nvx_pdev_vram_used,
   .get_drm_primary_fd = nvx_pdev_primary_fd, .create_dev = nvx_create_dev,
};

VkResult
nvkmd_nvx_try_create_pdev(struct vk_object_base *log_obj,
                          enum nvk_debug debug_flags,
                          struct nvkmd_pdev **pdev_out)
{
   struct nvkmd_nvx_pdev *pdev = CALLOC_STRUCT(nvkmd_nvx_pdev);
   if (!pdev)
      return vk_error(log_obj, VK_ERROR_OUT_OF_HOST_MEMORY);

   nvx_nvk_log("try_create_pdev: ext transport set", g_ext_escape != NULL, 0);
   pdev->ws = nvx_open_transport();
   if (!pdev->ws) {
      nvx_nvk_log("open_transport failed", 0, 0);
      /* No NVX adapter behind the display (e.g. Wine, VBE, other vendor). */
      FREE(pdev);
      return VK_ERROR_INCOMPATIBLE_DRIVER;
   }
   /* NVK needs the NVC0-style batch caps (channel + NVK_EXEC) to submit. */
   nvx_nvk_log("caps features/gfxclass", (long)pdev->ws->caps.Features, (long)pdev->ws->caps.GraphicsClass);
   if (!(pdev->ws->caps.Features & NVX_3D_FEATURE_NVK_EXEC)) {
      nvx_nvk_log("NVK_EXEC feature missing", 0, 0);
      nvx_close_transport(pdev->ws);
      FREE(pdev);
      return VK_ERROR_INCOMPATIBLE_DRIVER;
   }

   pdev->base.ops = &nvkmd_nvx_pdev_ops;
   pdev->base.debug_flags = debug_flags;
   VkResult result = nvx_fill_dev_info(&pdev->base.dev_info, pdev->ws);
   if (result != VK_SUCCESS) {
      nvx_nvk_log("fill_dev_info failed", (long)result, 0);
      nvx_close_transport(pdev->ws);
      FREE(pdev);
      return result;
   }
   /* NVK's context init SET_OBJECTs every class on its subchannel (3D 0,
    * compute 1, I2M 2, 2D 3, copy 4); RM only runs classes allocated in the
    * channel, so take them from the miniport's channel lease instead of a
    * chipset table (a wrong class stalls the PBDMA silently). */
   if (!pdev->ws->NouveauChannelHandle && !NvxWinsysOpenNouveauChannel(pdev->ws)) {
      nvx_nvk_log("pdev: channel open FAILED", 0, 0);
      nvx_close_transport(pdev->ws);
      FREE(pdev);
      return VK_ERROR_INCOMPATIBLE_DRIVER;
   }
   {
      struct nv_device_info *di = &pdev->base.dev_info;
      const NVX_3D_NVC0_OBJECT_BINDING *b = pdev->ws->NouveauObjectBindings;
      if (b[0].UserClass) di->cls_eng3d = (uint16_t)b[0].UserClass;
      if (b[1].UserClass) di->cls_compute = (uint16_t)b[1].UserClass;
      if (b[2].UserClass) di->cls_m2mf = (uint16_t)b[2].UserClass;
      if (b[3].UserClass) di->cls_eng2d = (uint16_t)b[3].UserClass;
      if (b[4].UserClass) di->cls_copy = (uint16_t)b[4].UserClass;
      nvx_nvk_log("pdev classes 3d/compute", di->cls_eng3d, di->cls_compute);
      nvx_nvk_log("pdev classes m2mf/copy", di->cls_m2mf, di->cls_copy);
      nvx_nvk_log("pdev classes 2d", di->cls_eng2d, 0);
   }
   pdev->base.kmd_info = (struct nvkmd_info) {
      .has_dma_buf = false, .has_get_vram_used = false,
      .has_alloc_tiled = false, .has_map_fixed = false, .has_overmap = false,
   };
   pdev->base.bind_align_B = NVKMD_NVX_PAGE;
   pdev->sync_types[0] = &nvx_cpu_sync_type; /* TODO: GPU semaphore on the channel fence */
   pdev->sync_types[1] = NULL;
   pdev->base.sync_types = pdev->sync_types;
   *pdev_out = &pdev->base;
   return VK_SUCCESS;
}

/* ------------------------- GPU present import -------------------------- */

/* Zero-copy present for the WGL ICD: register a VkDeviceMemory (a linear
 * staging buffer Zink filled on the GPU) with the miniport as a GART BO of
 * this NVK session, so the ICD's PRESENT_BATCH copies it to scanout with the
 * copy engine. Returns the BufferId and the session token the present must
 * carry. The memory must stay alive until nvx_nvk_present_release(). */
__declspec(dllexport) int nvx_nvk_present_import(uint64_t vk_memory,
                                                 uint64_t *buffer_id,
                                                 uint64_t *client_token);
__declspec(dllexport) int
nvx_nvk_present_import(uint64_t vk_memory, uint64_t *buffer_id,
                       uint64_t *client_token)
{
   VK_FROM_HANDLE(nvk_device_memory, m, (VkDeviceMemory)(uintptr_t)vk_memory);
   if (buffer_id) *buffer_id = 0;
   if (client_token) *client_token = 0;
   if (!m || !m->mem || !buffer_id || !client_token)
      return 0;
   struct nvkmd_nvx_mem *mem = nvkmd_nvx_mem(m->mem);
   struct NVX_WINSYS_DEVICE *w = ws(m->mem->dev);
   if (!w || !mem->rm_handle ||
       !NvxWinsysImportRm(w, mem->rm_handle, m->mem->size_B,
                          m->mem->va ? m->mem->va->addr : 0, buffer_id)) {
      nvx_nvk_log("present import FAILED rm/size", mem ? (long)mem->rm_handle : 0,
                  (long)(m->mem->size_B >> 10));
      return 0;
   }
   *client_token = w->ClientToken;
   return 1;
}

__declspec(dllexport) void nvx_nvk_present_release(uint64_t vk_memory,
                                                   uint64_t buffer_id);
__declspec(dllexport) void
nvx_nvk_present_release(uint64_t vk_memory, uint64_t buffer_id)
{
   VK_FROM_HANDLE(nvk_device_memory, m, (VkDeviceMemory)(uintptr_t)vk_memory);
   if (m && m->mem && buffer_id)
      (void)NvxWinsysFreeBuffer(ws(m->mem->dev), buffer_id);
}
