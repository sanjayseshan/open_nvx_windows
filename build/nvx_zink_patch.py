#!/usr/bin/env python3
"""Zink loader patch for legacy Windows (usage: nvx_zink_patch.py <mesa-src>).
There is no Vulkan loader on 98/NT4/XP, so Zink talks to the NVK ICD directly:
  -DNVX_STATIC_NVK        NVK is linked into the same image (build_nvk_win.sh)
  -DNVX_NVK_DLL=\"x.dll\"   NVK lives in its own DLL (nvx_nvk.dll) that exports
                          vk_icdGetInstanceProcAddr; a missing DLL makes
                          zink_create_screen fail so callers fall back to nvc0.
Neither define: stock behaviour (vulkan-1.dll)."""
import sys
from pathlib import Path
root = Path(sys.argv[1])
# WGL: NVX's Zink has no Vulkan WSI (no VK_KHR_win32_surface on 98/NT4/XP), so
# stw must not build kopper drawables for it; plain render targets are presented
# by wgl_present's CPU readback + GDI blit instead.
# Win9x: CreateThread fails when lpThreadId is NULL, and msvcrt's _beginthreadex
# passes its thrdaddr through. Zink's queues (cache_get_thread, flush queue)
# are the first util_queue users in the ICD; without this zink_create_screen
# fails at util_queue_init on Windows 98.
# Nine (WDDM UMD builds): NineDevice9_ctor leaves the dummy sampler view
# template uninitialized; a garbage is_tex2d_from_buf bit sends Zink into
# rebind_buffer_as_image() -> resource_get_handle(), a NULL Win32-handle
# export call on NVK (the mesa9x Nine build gets the same fix as patch 0014).
d9 = root / 'src/gallium/frontends/nine/device9.c'
if d9.exists():
    s = d9.read_text()
    old = ('        memset(&tmplt, 0, sizeof(tmplt));\n'
           '        memset(&samp, 0, sizeof(samp));\n')
    if old in s:
        d9.write_text(s.replace(old,
            '        memset(&tmplt, 0, sizeof(tmplt));\n'
            '        memset(&templ, 0, sizeof(templ));\n'
            '        memset(&samp, 0, sizeof(samp));\n', 1))
# Zink tracks PIPE_BIND_SHARED (exportable) resources in bs->dmabuf_exports to
# hand them to other processes with sync-file semaphores; that path is
# Linux-only and on Windows submit_queue() indexes an empty semaphore array
# (NULL read: Gallium Nine's swapchain buffers are PIPE_BIND_SHARED). NVX
# presents through its own GPU copy, so never queue dma-buf exports.
zs = root / 'src/gallium/drivers/zink/zink_synchronization.cpp'
if zs.exists():
    s = zs.read_text()
    old = '   } else if (res->obj->exportable) {\n'
    if old in s and 'nvx: no dma-buf' not in s:
        zs.write_text(s.replace(old,
            '   } else if (res->obj->exportable\n'
            '#ifdef _WIN32\n'
            '              && false /* nvx: no dma-buf/sync-file exports on Windows */\n'
            '#endif\n'
            '              ) {\n', 1))
tw = root / 'src/c11/impl/threads_win32.c'
if tw.exists():
    s = tw.read_text()
    old = '    handle = _beginthreadex(NULL, 0, impl_thrd_routine, pack, CREATE_SUSPENDED, NULL);\n'
    if old in s:
        tw.write_text(s.replace(old,
            '    unsigned nvx_tid; /* Win9x rejects a NULL thread id pointer */\n'
            '    handle = _beginthreadex(NULL, 0, impl_thrd_routine, pack, CREATE_SUSPENDED, &nvx_tid);\n', 1))
# Win9x: msvcrt runs a DLL's atexit handlers inside DLL_PROCESS_DETACH, under
# the process lock. u_queue's handler joins every queue thread; on Win9x those
# threads cannot finish exiting while that lock is held, so the process never
# exits (wglgears renders its 10 s, then hangs until the test runner kills it).
# The process is terminating anyway: skip the join there.
uq = root / 'src/util/u_queue.c'
if uq.exists():
    s = uq.read_text()
    old = 'atexit_handler(void)\n{\n   struct util_queue *iter;\n\n'
    if old in s and 'nvx_win9x' not in s:
        s = s.replace(old,
            'atexit_handler(void)\n{\n   struct util_queue *iter;\n\n'
            '#ifdef _WIN32\n'
            '   { /* nvx_win9x: no thread joins at Win9x process exit */\n'
            '      extern __declspec(dllimport) unsigned long __stdcall GetVersion(void);\n'
            '      if (GetVersion() & 0x80000000UL)\n'
            '         return;\n'
            '   }\n'
            '#endif\n', 1)
        uq.write_text(s)
sd = root / 'src/gallium/frontends/wgl/stw_device.c'
if sd.exists():
    st = sd.read_text()
    old = '   stw_dev->zink = !memcmp(screen->get_name(screen), "zink", 4);\n'
    if old in st and 'NVX_NVK_DLL' not in st:
        sd.write_text(st.replace(old,
            '#if defined(NVX_NVK_DLL) || defined(NVX_STATIC_NVK)\n'
            '   stw_dev->zink = false; /* NVX: no kopper/WSI; presented by readback */\n'
            '#else\n' + old + '#endif\n', 1))

# Zero-copy Zink present: Zink copies the back buffer into a linear staging
# buffer on the GPU; NVK imports that VkDeviceMemory into the miniport
# (NVX_ESCAPE_3D_IMPORT_RM) and the bridge's PRESENT_BATCH copies it to scanout
# with the copy engine. Any failure falls through to the CPU readback below.
ZINK_PRESENT = r"""
#include "util/u_inlines.h"
#include "util/os_time.h"
extern bool nvx_zink_resource_vkmem(struct pipe_resource *pres, uint64_t *mem,
                                    uint64_t *offset);
extern int nvx_wgl_present_gpu_buffer(HDC hdc, uint64_t buffer_id,
                                      uint64_t client_token, uint32_t stride,
                                      uint32_t width, uint32_t height);
typedef int (*nvx_nvk_import_fn)(uint64_t, uint64_t *, uint64_t *);
typedef void (*nvx_nvk_release_fn)(uint64_t, uint64_t);

#define NVX_ZP_SLOTS 2
static struct {
   struct pipe_resource *buf;
   uint64_t mem, id, token;
} nvx_zp[NVX_ZP_SLOTS];
static struct pipe_screen *nvx_zp_screen;
static unsigned nvx_zp_w, nvx_zp_h, nvx_zp_next;
static int nvx_zp_failures;
static nvx_nvk_import_fn nvx_zp_import;
static nvx_nvk_release_fn nvx_zp_release;

static void
nvx_zp_drop(void)
{
   for (unsigned i = 0; i < NVX_ZP_SLOTS; i++) {
      if (nvx_zp[i].id && nvx_zp_release)
         nvx_zp_release(nvx_zp[i].mem, nvx_zp[i].id);
      if (nvx_zp[i].buf)
         pipe_resource_reference(&nvx_zp[i].buf, NULL);
      memset(&nvx_zp[i], 0, sizeof(nvx_zp[i]));
   }
   nvx_zp_screen = NULL;
   nvx_zp_w = nvx_zp_h = 0;
}

static bool
nvx_zink_present_gpu(struct pipe_screen *screen, struct pipe_context *ctx,
                     struct pipe_resource *res, HDC hDC)
{
   struct pipe_fence_handle *fence = NULL;
   struct pipe_box box;
   uint64_t mem = 0, offset = 1;
   unsigned slot;
   bool ok = false;

   if (nvx_zp_failures >= 8 || getenv("NVX_ZINK_READBACK_PRESENT"))
      return false;
   if (!screen || !ctx || !res || !hDC || !ctx->resource_copy_region ||
       !ctx->flush || !screen->fence_finish || res->target != PIPE_TEXTURE_2D ||
       (res->format != PIPE_FORMAT_B8G8R8A8_UNORM &&
        res->format != PIPE_FORMAT_B8G8R8X8_UNORM) ||
       res->nr_samples > 1 || !res->width0 || !res->height0 ||
       res->width0 > 4096 || res->height0 > 4096)
      return false;
   if (!nvx_zp_import) {
      HMODULE nvk = GetModuleHandleA("nvx_nvk.dll");
      if (nvk) {
         nvx_zp_import = (nvx_nvk_import_fn)GetProcAddress(nvk, "nvx_nvk_present_import");
         nvx_zp_release = (nvx_nvk_release_fn)GetProcAddress(nvk, "nvx_nvk_present_release");
      }
      if (!nvx_zp_import || !nvx_zp_release) {
         nvx_zp_failures = 8;
         nvx_present_trace("Zink GPU present: nvx_nvk.dll exports missing");
         return false;
      }
   }
   if (InterlockedCompareExchange(&nvx_present_busy, 1, 0) != 0)
      return false;
   if (nvx_zp_screen != screen || nvx_zp_w != res->width0 || nvx_zp_h != res->height0)
      nvx_zp_drop();
   slot = nvx_zp_next;
   if (!nvx_zp[slot].buf) {
      /* >= 2 MiB keeps the buffer out of Zink's slabs: a dedicated
       * VkDeviceMemory at offset 0 that the miniport can import whole. */
      unsigned bytes = res->width0 * 4u * res->height0;
      struct pipe_resource templ;
      if (bytes < (4u << 20))
         bytes = 4u << 20;
      memset(&templ, 0, sizeof(templ));
      templ.target = PIPE_BUFFER;
      templ.format = PIPE_FORMAT_R8_UNORM;
      templ.width0 = bytes;
      templ.height0 = templ.depth0 = templ.array_size = 1;
      templ.usage = PIPE_USAGE_STAGING;
      templ.bind = PIPE_BIND_LINEAR;
      nvx_zp[slot].buf = screen->resource_create(screen, &templ);
      if (!nvx_zp[slot].buf ||
          !nvx_zink_resource_vkmem(nvx_zp[slot].buf, &mem, &offset) || offset ||
          !nvx_zp_import(mem, &nvx_zp[slot].id, &nvx_zp[slot].token)) {
         char m[128];
         wsprintfA(m, "Zink GPU present: staging import failed buf=%p off=%lu",
                   (void *)nvx_zp[slot].buf, (unsigned long)offset);
         nvx_present_trace(m);
         if (nvx_zp[slot].buf)
            pipe_resource_reference(&nvx_zp[slot].buf, NULL);
         memset(&nvx_zp[slot], 0, sizeof(nvx_zp[slot]));
         nvx_zp_failures = 8;
         goto done;
      }
      nvx_zp[slot].mem = mem;
      nvx_zp_screen = screen;
      nvx_zp_w = res->width0;
      nvx_zp_h = res->height0;
      nvx_present_trace("Zink GPU present: staging buffer imported");
   } else if (!nvx_zink_resource_vkmem(nvx_zp[slot].buf, &mem, &offset) ||
              mem != nvx_zp[slot].mem || offset) {
      /* Zink replaced the backing memory: the import is stale. */
      nvx_zp_drop();
      goto done;
   }

   memset(&box, 0, sizeof(box));
   box.width = res->width0;
   box.height = res->height0;
   box.depth = 1;
   ctx->resource_copy_region(ctx, nvx_zp[slot].buf, 0, 0, 0, 0, res, 0, &box);
   ctx->flush(ctx, &fence, 0);
   /* The copy engine runs on another channel: the GR copy must be done. */
   if (fence) {
      ok = screen->fence_finish(screen, NULL, fence, OS_TIMEOUT_INFINITE);
      screen->fence_reference(screen, &fence, NULL);
   }
   if (ok)
      ok = nvx_wgl_present_gpu_buffer(hDC, nvx_zp[slot].id, nvx_zp[slot].token,
                                      res->width0 * 4u, res->width0,
                                      res->height0) != 0;
   if (ok) {
      nvx_zp_failures = 0;
      nvx_zp_next = (slot + 1) % NVX_ZP_SLOTS;
   } else if (++nvx_zp_failures == 8) {
      nvx_present_trace("Zink GPU present: disabled after repeated failures");
   }
done:
   InterlockedExchange(&nvx_present_busy, 0);
   return ok;
}

"""
wg = root / 'src/gallium/targets/wgl/wgl.c'
if wg.exists():
    wt = wg.read_text()
    old = '   if (use_nouveau && nvx_wgl_present_gpu(screen, ctx, res, hDC))'
    if old in wt:
        # the nvc0 GPU present exports a nouveau BO; Zink resources take the readback path
        wt = wt.replace(old, '   if (use_nouveau && !memcmp(screen->get_name(screen), "zink", 4) &&\n'
                             '       nvx_zink_present_gpu(screen, ctx, res, hDC))\n'
                             '      return;\n'
                             '   if (use_nouveau && memcmp(screen->get_name(screen), "zink", 4) &&\n'
                             '       nvx_wgl_present_gpu(screen, ctx, res, hDC))', 1)
        anchor = 'static struct pipe_screen *\nwgl_screen_create_by_name('
        assert anchor in wt, 'wgl.c anchor'
        wt = wt.replace(anchor, ZINK_PRESENT + anchor, 1)
    # Nine's MesaPresent export: the nvc0 GPU present cannot export a Zink
    # resource and always failed (D3DERR_DRIVERINTERNALERROR from every
    # Present). Zink goes through wgl_present: zero-copy GPU present, else
    # readback.
    old = '   if (use_nouveau)\n      return nvx_wgl_present_gpu(screen, ctx, res, dc);\n'
    if old in wt:
        wt = wt.replace(old,
            '   if (use_nouveau && memcmp(screen->get_name(screen), "zink", 4))\n'
            '      return nvx_wgl_present_gpu(screen, ctx, res, dc);\n', 1)
    wg.write_text(wt)

p = root / 'src/gallium/drivers/zink/zink_screen.c'
t = p.read_text()
if 'NVX_NVK_DLL' in t:
    raise SystemExit(0)
def sub(old, new):
    global t
    if old not in t:
        raise SystemExit(f"zink patch anchor not found: {old[:70]!r}")
    t = t.replace(old, new, 1)

sub('#define VK_LIBNAME "vulkan-1.dll"',
    '#define VK_LIBNAME "vulkan-1.dll"\n'
    '#ifdef NVX_STATIC_NVK\n'
    'extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_icdGetInstanceProcAddr(VkInstance, const char *);\n'
    'extern VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vk_common_GetDeviceProcAddr(VkDevice, const char *);\n'
    '#endif')
sub('   screen->loader_lib = util_dl_open(VK_LIBNAME);\n'
    '   if (!screen->loader_lib) {\n'
    '      if (!screen->driver_name_is_inferred)\n'
    '         mesa_loge("ZINK: failed to load "VK_LIBNAME);\n'
    '      goto fail;\n'
    '   }\n'
    '\n'
    '   screen->vk_GetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)util_dl_get_proc_address(screen->loader_lib, "vkGetInstanceProcAddr");\n'
    '   screen->vk_GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)util_dl_get_proc_address(screen->loader_lib, "vkGetDeviceProcAddr");\n',
    '#if defined(NVX_STATIC_NVK)\n'
    '   screen->loader_lib = NULL;\n'
    '   screen->vk_GetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)vk_icdGetInstanceProcAddr;\n'
    '   screen->vk_GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)vk_common_GetDeviceProcAddr;\n'
    '#elif defined(NVX_NVK_DLL)\n'
    '   screen->loader_lib = util_dl_open(NVX_NVK_DLL);\n'
    '   if (!screen->loader_lib) {\n'
    '      mesa_loge("ZINK: failed to load " NVX_NVK_DLL);\n'
    '      goto fail;\n'
    '   }\n'
    '   screen->vk_GetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)util_dl_get_proc_address(screen->loader_lib, "vk_icdGetInstanceProcAddr");\n'
    '   /* real vkGetDeviceProcAddr is resolved through the instance once it exists */\n'
    '   screen->vk_GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)screen->vk_GetInstanceProcAddr;\n'
    '#else\n'
    '   screen->loader_lib = util_dl_open(VK_LIBNAME);\n'
    '   if (!screen->loader_lib) {\n'
    '      if (!screen->driver_name_is_inferred)\n'
    '         mesa_loge("ZINK: failed to load "VK_LIBNAME);\n'
    '      goto fail;\n'
    '   }\n'
    '\n'
    '   screen->vk_GetInstanceProcAddr = (PFN_vkGetInstanceProcAddr)util_dl_get_proc_address(screen->loader_lib, "vkGetInstanceProcAddr");\n'
    '   screen->vk_GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)util_dl_get_proc_address(screen->loader_lib, "vkGetDeviceProcAddr");\n'
    '#endif\n')
sub('   vk_instance_uncompacted_dispatch_table_load(&screen->vk.instance,\n',
    '#ifdef NVX_NVK_DLL\n'
    '   screen->vk_GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)screen->vk_GetInstanceProcAddr(screen->instance, "vkGetDeviceProcAddr");\n'
    '   if (!screen->vk_GetDeviceProcAddr)\n'
    '      goto fail;\n'
    '#endif\n'
    '   vk_instance_uncompacted_dispatch_table_load(&screen->vk.instance,\n')

# Trace every failure exit of zink_internal_create_screen to C:\nvx_zink_trace.log: Mesa's own log output
# does not reach the file/serial sinks inside system/GUI processes on legacy Windows.
a = t.index('zink_internal_create_screen(const struct pipe_screen_config *config')
b = t.index('\n}\n', a)
body = t[a:b]
import re
n = [0]
def tag(m):
    n[0] += 1
    return m.group(1) + '{ nvx_zfail(%d); ' % n[0] + m.group(2) + ' }'
body = re.sub(r'(\s)(goto fail;|return NULL;)', tag, body)
# Line-level progress trace (NVX_ZINK_STAGES): the last line logged locates a hang/crash in screen init.
body = re.sub(r'(?m)^(   [^ \n#][^\n]*;)$', r'\1 nvx_zstage(__LINE__);', body)
t = t[:a] + body + t[b:]
t = t.replace('#define VK_LIBNAME "vulkan-1.dll"',
    '#define VK_LIBNAME "vulkan-1.dll"\n'
    '#ifdef NVX_NVK_DLL\n'
    'static void nvx_zfail(int site)\n'
    '{\n'
    '   FILE *f = fopen("C:\\\\nvx_zink_trace.log", "a");\n'
    '   if (f) { fprintf(f, "zink_internal_create_screen failure site %d\\n", site); fclose(f); }\n'
    '}\n'
    'static void nvx_zstage(int line)\n'
    '{\n'
    '   FILE *f = fopen("C:\\\\nvx_zink_trace.log", "a");\n'
    '   if (f) { fprintf(f, "zs %d\\n", line); fclose(f); }\n'
    '}\n'
    '#else\n#define nvx_zfail(x) ((void)0)\n#define nvx_zstage(x) ((void)0)\n#endif', 1)
t += """
#ifdef NVX_NVK_DLL
#include "zink_bo.h"
/* NVX zero-copy present: the dedicated VkDeviceMemory behind a Zink buffer. */
bool nvx_zink_resource_vkmem(struct pipe_resource *pres, uint64_t *mem,
                             uint64_t *offset);
bool
nvx_zink_resource_vkmem(struct pipe_resource *pres, uint64_t *mem,
                        uint64_t *offset)
{
   struct zink_resource *res = zink_resource(pres);
   if (!res || !res->obj || !res->obj->bo || !mem || !offset)
      return false;
   *mem = (uint64_t)(uintptr_t)zink_bo_get_mem(res->obj->bo);
   *offset = zink_bo_get_offset(res->obj->bo) + res->obj->offset;
   return *mem != 0;
}
#endif
"""
p.write_text(t)

# Trace zink_create_instance (template zink_instance.py) the same way.
pi = root / 'src/gallium/drivers/zink/zink_instance.py'
if pi.exists():
    s = pi.read_text()
    if 'nvx_ilog' not in s:
        s = s.replace('zink_create_instance(struct zink_screen *screen, struct zink_instance_info *instance_info)\n{',
            'zink_create_instance(struct zink_screen *screen, struct zink_instance_info *instance_info)\n{\n'
            '#ifdef NVX_NVK_DLL\n#define nvx_ilog(...) do { FILE *lf = fopen("C:/nvx_zink_trace.log", "a"); if (lf) { fprintf(lf, __VA_ARGS__); fputc(10, lf); fclose(lf); } } while (0)\n'
            '#else\n#define nvx_ilog(...) ((void)0)\n#endif', 1)
        # NVK's ICD entry point does not expose vkEnumerateInstanceLayerProperties: no layers then.
        s = s.replace('   if (!vk_EnumerateInstanceExtensionProperties ||\n       !vk_EnumerateInstanceLayerProperties)\n      return false;',
            '#ifdef NVX_NVK_DLL\n   if (!vk_EnumerateInstanceLayerProperties) vk_EnumerateInstanceLayerProperties = nvx_no_layers;\n#endif\n   if (!vk_EnumerateInstanceExtensionProperties ||\n       !vk_EnumerateInstanceLayerProperties)\n      return false;', 1)
        s = s.replace('VkInstance\nzink_create_instance(struct zink_screen *screen, struct zink_instance_info *instance_info)\n{',
            '#ifdef NVX_NVK_DLL\nstatic VKAPI_ATTR VkResult VKAPI_CALL nvx_no_layers(uint32_t *n, VkLayerProperties *p) { (void)p; *n = 0; return VK_SUCCESS; }\n#endif\nVkInstance\nzink_create_instance(struct zink_screen *screen, struct zink_instance_info *instance_info)\n{', 1)
        s = s.replace('   if (!vk_EnumerateInstanceExtensionProperties ||\n       !vk_EnumerateInstanceLayerProperties)\n      return false;',
            '   if (!vk_EnumerateInstanceExtensionProperties ||\n       !vk_EnumerateInstanceLayerProperties) {\n      nvx_ilog("instance: enumerate procs missing ext=%p layer=%p", (void*)vk_EnumerateInstanceExtensionProperties, (void*)vk_EnumerateInstanceLayerProperties);\n      return false;\n   }', 1)
        s = s.replace('   GET_PROC_ADDR_INSTANCE_LOCAL(screen, NULL, CreateInstance);\n   assert(vk_CreateInstance);',
            '   GET_PROC_ADDR_INSTANCE_LOCAL(screen, NULL, CreateInstance);\n   nvx_ilog("instance: CreateInstance=%p exts=%u layers=%u api=0x%x", (void*)vk_CreateInstance, num_extensions, num_layers, (unsigned)ai.apiVersion);\n   assert(vk_CreateInstance);', 1)
        s = s.replace('   if (err != VK_SUCCESS) {\n      if (!screen->driver_name_is_inferred)\n          mesa_loge("ZINK: vkCreateInstance failed',
            '   nvx_ilog("instance: vkCreateInstance -> %d", (int)err);\n   if (err != VK_SUCCESS) {\n      if (!screen->driver_name_is_inferred)\n          mesa_loge("ZINK: vkCreateInstance failed', 1)
        pi.write_text(s)

# The XP/9x c11/rwlock shims back u_rwlock with two kernel semaphores, but
# zink never destroys obj->copy_lock (SRWLOCK/pthread need no destroy). Every
# resource object leaked two handles; on Win98 the process handle table hit
# ~20k entries during 3DMark03 and corrupted (ERROR_INVALID_HANDLE on the VxD,
# KERNEL32 faults, frozen GUI). Destroy it with the object.
pr = root / 'src/gallium/drivers/zink/zink_resource.c'
if pr.exists():
    r = pr.read_text()
    old = '   simple_mtx_destroy(&obj->view_lock);\n   if (obj->dt) {\n      FREE(obj->bo); //this is a dummy struct\n'
    new = '   simple_mtx_destroy(&obj->view_lock);\n   u_rwlock_destroy(&obj->copy_lock);\n   if (obj->dt) {\n      FREE(obj->bo); //this is a dummy struct\n'
    if 'u_rwlock_destroy(&obj->copy_lock)' not in r:
        if old not in r:
            raise SystemExit('zink copy_lock destroy anchor not found')
        pr.write_text(r.replace(old, new, 1))

# Win9x can lock only a few hundred MB of system memory in total. pb_cache's
# default cap (total heap size / 8, ~1 GB with an 8 GB GPU) let idle cached
# host-visible BOs exhaust it (3DMark03 GT4: 200 MB GART live, allocations
# failing). Cap the cache on Win9x; NT keeps the upstream value.
pb = root / 'src/gallium/drivers/zink/zink_bo.c'
if pb.exists():
    b = pb.read_text()
    old = ('   pb_cache_init(&screen->pb.bo_cache, screen->info.mem_props.memoryTypeCount,\n'
           '                 500000, 2.0f, 0,\n'
           '                 total_mem / 8, offsetof(struct zink_bo, cache_entry), screen,\n')
    new = ('#ifdef _WIN32\n'
           '   if (GetVersion() & 0x80000000u)\n'
           '      total_mem = MIN2(total_mem, 192ull * 1024 * 1024); /* /8 -> 24 MB cache */\n'
           '#endif\n'
           '   pb_cache_init(&screen->pb.bo_cache, screen->info.mem_props.memoryTypeCount,\n'
           '                 500000, 2.0f, 0,\n'
           '                 total_mem / 8, offsetof(struct zink_bo, cache_entry), screen,\n')
    if 'total_mem = MIN2(total_mem, 192ull' not in b:
        if old not in b:
            raise SystemExit('zink pb_cache anchor not found')
        if '#include <windows.h>' not in b:
            b = b.replace('#include "zink_bo.h"', '#include "zink_bo.h"\n#ifdef _WIN32\n#include <windows.h>\n#endif', 1)
        pb.write_text(b.replace(old, new, 1))

# Win9x: batches that reference more than clamp_video_mem trigger Zink's OOM
# flush+stall, which retires staging BOs. With 80% of an 8 GB GPU this never
# fired, so 3DMark03 GT4's texture uploads kept ~200 MB of GART staging alive
# and exhausted Win98's lockable memory. Clamp it on Win9x only.
ps = root / 'src/gallium/drivers/zink/zink_screen.c'
s2 = ps.read_text()
key = 'screen->clamp_video_mem = screen->total_video_mem * 0.8;'
ins = ('#ifdef _WIN32\n'
       '   if (GetVersion() & 0x80000000u)\n'
       '      screen->clamp_video_mem = MIN2(screen->clamp_video_mem, 96ull * 1024 * 1024);\n'
       '#endif\n')
if 'MIN2(screen->clamp_video_mem, 96ull' not in s2:
    k = s2.find(key)
    if k < 0:
        raise SystemExit('zink clamp_video_mem anchor not found')
    eol = s2.index('\n', k) + 1
    ps.write_text(s2[:eol] + ins + s2[eol:])

# Win9x: completed batch states (and the staging/readback BOs they keep alive)
# were only recycled once >25 were queued. At hundreds of flushes per second
# that pinned ~450 MB of GART in 3DMark03's CPU test, past what Win98 can lock.
# Reap completed states on every flush there (a timeline read per state).
pbt = root / 'src/gallium/drivers/zink/zink_batch.c'
bt = pbt.read_text()
old = '   if (ctx->oom_flush || ctx->batch_states_count > 25) {\n'
new = ('#ifdef _WIN32\n'
       '   static int nvx_reap_threshold = -1;\n'
       '   if (nvx_reap_threshold < 0)\n'
       '      nvx_reap_threshold = (GetVersion() & 0x80000000u) ? 2 : 25;\n'
       '#else\n'
       '   const int nvx_reap_threshold = 25;\n'
       '#endif\n'
       '   if (ctx->oom_flush || ctx->batch_states_count > nvx_reap_threshold) {\n')
if 'nvx_reap_threshold' not in bt:
    if old not in bt:
        raise SystemExit('zink batch reap anchor not found')
    if '#include <windows.h>' not in bt:
        bt = bt.replace('#include "zink_batch.h"', '#include "zink_batch.h"\n#ifdef _WIN32\n#include <windows.h>\n#endif', 1)
    pbt.write_text(bt.replace(old, new, 1))

# NVX diag (temporary): log host-visible BO creation to find what fills the
# 2 MB host-cached slabs during 3DMark03's CPU tests on Win9x.
prd = root / 'src/gallium/drivers/zink/zink_resource.c'
rd = prd.read_text()
if 'nvx_hv_create' not in rd:
    anchor = '   while (1) {\n      /* iterate over all available memory types to reduce chance of oom */\n'
    if anchor not in rd:
        raise SystemExit('zink hv diag anchor not found')
    diag = ('   {\n'
            '      static unsigned nvx_hv_create[ZINK_HEAP_MAX];\n'
            '      static uint64_t nvx_hv_bytes[ZINK_HEAP_MAX];\n'
            '      if (heap < ZINK_HEAP_MAX) {\n'
            '         unsigned n = ++nvx_hv_create[heap];\n'
            '         nvx_hv_bytes[heap] += reqs->size;\n'
            '         if (heap >= ZINK_HEAP_HOST_VISIBLE_COHERENT && (n <= 64 || (n & 63) == 0))\n'
            '            mesa_loge("NVXHV heap=%u n=%u total=%" PRIu64 " size=%" PRIu64 " target=%u bind=0x%x usage=%u flags=0x%x w=%u h=%u fmt=%u live=%d",\n'
            '                      heap, n, nvx_hv_bytes[heap], (uint64_t)reqs->size, templ->target, templ->bind, templ->usage, templ->flags,\n'
            '                      templ->width0, templ->height0, templ->format, nvx_obj_live);\n'
            '      }\n'
            '   }\n')
    rd = rd.replace(anchor, diag + anchor, 1)
    rd = rd.replace('static struct zink_resource_object *\nresource_object_create(',
                    'static struct zink_resource_object *\nresource_object_create(', 1)
    # live object counter
    rd = rd.replace('zink_destroy_resource_object(struct zink_screen *screen, struct zink_resource_object *obj)\n{\n',
                    'zink_destroy_resource_object(struct zink_screen *screen, struct zink_resource_object *obj)\n{\n   nvx_obj_live--;\n', 1)
    rd = rd.replace('   u_rwlock_init(&obj->copy_lock);\n   obj->unordered_read = true;\n',
                    '   u_rwlock_init(&obj->copy_lock);\n   nvx_obj_live++;\n   obj->unordered_read = true;\n', 1)
    # declare counter near top (after first include block)
    k = rd.index('\nvoid\nzink_destroy_resource_object') if '\nvoid\nzink_destroy_resource_object' in rd else None
    if k is None:
        raise SystemExit('zink destroy anchor not found')
    rd = rd[:k] + '\nstatic int nvx_obj_live;\n' + rd[k:]
    prd.write_text(rd)

# NVX diag (temporary): batch queue depth/completion at flush.
pbd = root / 'src/gallium/drivers/zink/zink_batch.c'
bd = pbd.read_text()
if 'NVXBQ' not in bd:
    anchor = '   ctx->last_batch_state = bs;\n   ctx->batch_states_count++;\n   ctx->work_count = 0;\n'
    if anchor not in bd:
        raise SystemExit('zink batch diag anchor not found')
    diag = ('   {\n'
            '      static unsigned nvx_bq_n;\n'
            '      if ((++nvx_bq_n & 127) == 0 || ctx->batch_states_count > 20)\n'
            '         if ((nvx_bq_n & 127) == 0 || (nvx_bq_n & 15) == 0)\n'
            '            mesa_loge("NVXBQ n=%u count=%u rsize=%" PRIu64 " oldest=%u last_finished=%u cur=%u oom=%d bufs=%u",\n'
            '                      nvx_bq_n, ctx->batch_states_count, (uint64_t)bs->resource_size,\n'
            '                      ctx->batch_states ? (unsigned)ctx->batch_states->fence.batch_id : 0u,\n'
            '                      (unsigned)screen->last_finished, (unsigned)bs->fence.batch_id, (int)ctx->oom_flush,\n'
            '                      bs->real_objs.num_buffers + bs->slab_objs.num_buffers + bs->sparse_objs.num_buffers);\n'
            '   }\n')
    pbd.write_text(bd.replace(anchor, anchor + diag, 1))
