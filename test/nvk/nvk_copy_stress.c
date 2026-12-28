/* GPU/CPU memory coherency stress for the NVK-on-NVX ICD, without Zink or WineD3D.
 * Four submissions in flight; each copies a numbered pattern
 * sysmem -> VRAM -> sysmem and verifies it after its fence.  Buffers are freed
 * and reallocated in random sizes so allocation, GPU VA bind and CPU map are
 * exercised as hard as copying.
 *   i686-w64-mingw32-gcc -O2 -march=i486 -I<mesa>/include nvk_copy_stress.c -o stress.exe
 * Usage: stress.exe [seconds] [path\to\nvx_nvk.dll]
 * Each word is (generation << 20 | word index), so a bad value shows whether it
 * is stale (old generation) or from the wrong place (wrong index). */
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <vulkan/vulkan.h>

#define SLOTS 4

static FILE *logf_;
static void logline(const char *fmt, ...)
{
   va_list ap;
   va_start(ap, fmt);
   vfprintf(logf_, fmt, ap);
   va_end(ap);
   fputc('\n', logf_);
   fflush(logf_);
}

typedef PFN_vkVoidFunction (VKAPI_PTR *PFN_gipa)(VkInstance, const char *);
static PFN_gipa gipa;
static VkInstance inst;
static VkDevice dev;
static VkPhysicalDeviceMemoryProperties mp;

#define IFN(n) PFN_##n n = (PFN_##n)gipa(inst, #n)
#define DFN(n) static PFN_##n n##_
DFN(vkAllocateMemory); DFN(vkFreeMemory); DFN(vkMapMemory); DFN(vkCreateBuffer);
DFN(vkDestroyBuffer); DFN(vkGetBufferMemoryRequirements); DFN(vkBindBufferMemory);
DFN(vkCreateCommandPool); DFN(vkAllocateCommandBuffers); DFN(vkBeginCommandBuffer);
DFN(vkEndCommandBuffer); DFN(vkCmdCopyBuffer); DFN(vkCmdPipelineBarrier);
DFN(vkQueueSubmit); DFN(vkCreateFence); DFN(vkWaitForFences); DFN(vkResetFences);
DFN(vkGetDeviceQueue);

#define CHECK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { \
   logline("FAIL %s -> %d (line %d)", #x, (int)r_, __LINE__); exit(2); } } while (0)

struct buf { VkBuffer b; VkDeviceMemory m; uint32_t *map; };

static int memtype(uint32_t bits, VkMemoryPropertyFlags want, VkMemoryPropertyFlags avoid)
{
   for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
      VkMemoryPropertyFlags f = mp.memoryTypes[i].propertyFlags;
      if ((bits & (1u << i)) && (f & want) == want && !(f & avoid))
         return (int)i;
   }
   logline("FAIL no memory type bits=%x want=%x", bits, want);
   exit(2);
}

static void make_buf(struct buf *x, VkDeviceSize size, int host)
{
   VkBufferCreateInfo bi = { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
   bi.size = size;
   bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
   CHECK(vkCreateBuffer_(dev, &bi, NULL, &x->b));
   VkMemoryRequirements req;
   vkGetBufferMemoryRequirements_(dev, x->b, &req);
   VkMemoryAllocateInfo ai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
   ai.allocationSize = req.size;
   ai.memoryTypeIndex = host
      ? memtype(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
      : memtype(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
   CHECK(vkAllocateMemory_(dev, &ai, NULL, &x->m));
   CHECK(vkBindBufferMemory_(dev, x->b, x->m, 0));
   x->map = NULL;
   if (host)
      CHECK(vkMapMemory_(dev, x->m, 0, VK_WHOLE_SIZE, 0, (void **)&x->map));
}

static void free_buf(struct buf *x)
{
   vkDestroyBuffer_(dev, x->b, NULL);
   vkFreeMemory_(dev, x->m, NULL);
}

static void barrier(VkCommandBuffer cb, VkPipelineStageFlags dst_stage, VkAccessFlags dst)
{
   VkMemoryBarrier b = { VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL,
                         VK_ACCESS_TRANSFER_WRITE_BIT, dst };
   vkCmdPipelineBarrier_(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, dst_stage, 0, 1, &b,
                         0, NULL, 0, NULL);
}

int main(int argc, char **argv)
{
   const unsigned seconds = argc > 1 ? (unsigned)atoi(argv[1]) : 90;
   const char *path = argc > 2 ? argv[2] : "C:\\WINDOWS\\SYSTEM\\nvx_nvk.dll";
   logf_ = fopen("C:\\nvx_stress.log", "a");
   if (!logf_)
      logf_ = stdout;
   logline("start seconds=%u dll=%s", seconds, path);

   HMODULE m = LoadLibraryA(path);
   if (!m) { logline("FAIL LoadLibrary err=%lu", GetLastError()); return 1; }
   gipa = (PFN_gipa)GetProcAddress(m, "vk_icdGetInstanceProcAddr");
   if (!gipa) { logline("FAIL no vk_icdGetInstanceProcAddr"); return 1; }
   typedef VkResult (VKAPI_PTR *PFN_negotiate)(uint32_t *);
   PFN_negotiate neg = (PFN_negotiate)gipa(NULL, "vk_icdNegotiateLoaderICDInterfaceVersion");
   uint32_t ver = 5;
   if (neg)
      neg(&ver);

   PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
   VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
   app.apiVersion = VK_API_VERSION_1_1;
   VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
   ci.pApplicationInfo = &app;
   CHECK(create(&ci, NULL, &inst));

   IFN(vkEnumeratePhysicalDevices);
   IFN(vkGetPhysicalDeviceMemoryProperties);
   IFN(vkCreateDevice);
   IFN(vkGetDeviceProcAddr);
   VkPhysicalDevice pd;
   uint32_t n = 1;
   VkResult r = vkEnumeratePhysicalDevices(inst, &n, &pd);
   if ((r != VK_SUCCESS && r != VK_INCOMPLETE) || !n) { logline("FAIL no device r=%d", r); return 1; }
   vkGetPhysicalDeviceMemoryProperties(pd, &mp);
   for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
      logline("memtype %u flags=%x heap=%u", i, mp.memoryTypes[i].propertyFlags,
              mp.memoryTypes[i].heapIndex);

   float prio = 1.0f;
   VkDeviceQueueCreateInfo qi = { VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
   qi.queueCount = 1;
   qi.pQueuePriorities = &prio;
   VkDeviceCreateInfo di = { VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
   di.queueCreateInfoCount = 1;
   di.pQueueCreateInfos = &qi;
   CHECK(vkCreateDevice(pd, &di, NULL, &dev));

#define GET(n) n##_ = (PFN_##n)vkGetDeviceProcAddr(dev, #n); \
   if (!n##_) { logline("FAIL missing " #n); return 1; }
   GET(vkAllocateMemory) GET(vkFreeMemory) GET(vkMapMemory) GET(vkCreateBuffer)
   GET(vkDestroyBuffer) GET(vkGetBufferMemoryRequirements) GET(vkBindBufferMemory)
   GET(vkCreateCommandPool) GET(vkAllocateCommandBuffers) GET(vkBeginCommandBuffer)
   GET(vkEndCommandBuffer) GET(vkCmdCopyBuffer) GET(vkCmdPipelineBarrier)
   GET(vkQueueSubmit) GET(vkCreateFence) GET(vkWaitForFences) GET(vkResetFences)
   GET(vkGetDeviceQueue)

   VkQueue queue;
   vkGetDeviceQueue_(dev, 0, 0, &queue);
   VkCommandPoolCreateInfo pci = { VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
   pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
   VkCommandPool pool;
   CHECK(vkCreateCommandPool_(dev, &pci, NULL, &pool));

   struct slot {
      struct buf src, vram, dst;
      VkCommandBuffer cb;
      VkFence fence;
      uint32_t words, gen, busy;
   } s[SLOTS] = { 0 };
   for (int i = 0; i < SLOTS; i++) {
      VkCommandBufferAllocateInfo cai = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
      cai.commandPool = pool;
      cai.commandBufferCount = 1;
      CHECK(vkAllocateCommandBuffers_(dev, &cai, &s[i].cb));
      VkFenceCreateInfo fi = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
      CHECK(vkCreateFence_(dev, &fi, NULL, &s[i].fence));
   }

   const DWORD start = GetTickCount();
   DWORD report = start;
   unsigned iter = 0, bad_iters = 0, allocs = 0;
   srand(1);
   for (;; iter++) {
      struct slot *x = &s[iter % SLOTS];
      if (x->busy) {
         CHECK(vkWaitForFences_(dev, 1, &x->fence, VK_TRUE, 10000000000ull));
         CHECK(vkResetFences_(dev, 1, &x->fence));
         x->busy = 0;
         uint32_t bad = 0, first = 0, got = 0;
         for (uint32_t w = 0; w < x->words; w++) {
            const uint32_t v = ((volatile uint32_t *)x->dst.map)[w];
            if (v != ((x->gen & 0xfff) << 20 | w)) {
               if (!bad++) { first = w; got = v; }
            }
         }
         if (bad) {
            /* Read again: tells a late write from a wrong one. */
            const uint32_t again = ((volatile uint32_t *)x->dst.map)[first];
            const uint32_t src = x->src.map[first];
            if (bad_iters++ < 40)
               logline("BAD iter=%u gen=%u words=%u bad=%u first=%u got=%08x again=%08x src=%08x",
                       iter, x->gen & 0xfff, x->words, bad, first, got, again, src);
         }
      }
      if (GetTickCount() - start >= seconds * 1000u)
         break;
      if (!x->words || rand() % 3 == 0) {
         if (x->words) { free_buf(&x->src); free_buf(&x->vram); free_buf(&x->dst); }
         /* 4 KB .. 2 MB, as Zink's buffers. */
         const uint32_t bytes = 4096u << (rand() % 10);
         x->words = bytes / 4;
         make_buf(&x->src, bytes, 1);
         make_buf(&x->vram, bytes, 0);
         make_buf(&x->dst, bytes, 1);
         allocs++;
      }
      x->gen = iter + 1;
      for (uint32_t w = 0; w < x->words; w++) {
         x->src.map[w] = (x->gen & 0xfff) << 20 | w;
         x->dst.map[w] = 0xdeadbeefu;
      }
      VkCommandBufferBeginInfo bi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
      CHECK(vkBeginCommandBuffer_(x->cb, &bi));
      VkBufferCopy region = { 0, 0, (VkDeviceSize)x->words * 4 };
      vkCmdCopyBuffer_(x->cb, x->src.b, x->vram.b, 1, &region);
      barrier(x->cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      vkCmdCopyBuffer_(x->cb, x->vram.b, x->dst.b, 1, &region);
      barrier(x->cb, VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT);
      CHECK(vkEndCommandBuffer_(x->cb));
      VkSubmitInfo si = { VK_STRUCTURE_TYPE_SUBMIT_INFO };
      si.commandBufferCount = 1;
      si.pCommandBuffers = &x->cb;
      CHECK(vkQueueSubmit_(queue, 1, &si, x->fence));
      x->busy = 1;
      if (GetTickCount() - report >= 10000) {
         report = GetTickCount();
         logline("progress iter=%u allocs=%u bad_iters=%u", iter, allocs, bad_iters);
      }
   }
   logline("done iter=%u allocs=%u bad_iters=%u %s", iter, allocs, bad_iters,
           bad_iters ? "CORRUPT" : "CLEAN");
   return bad_iters ? 3 : 0;
}
