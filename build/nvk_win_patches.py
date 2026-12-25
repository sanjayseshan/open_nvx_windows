#!/usr/bin/env python3
"""Source patches that let Mesa 25.1's NVK/NAK build for Windows (rust9x GNU
targets, mingw-w64).  Applied to the exported tree by build_nvk_win.sh; the
Mesa submodule is never modified.  Each patch() fails loudly if its anchor moved."""
import os
import sys
from pathlib import Path
root = Path(sys.argv[1])

def patch(rel, old, new, count=1):
    p = root / rel
    t = p.read_text()
    if old not in t:
        raise SystemExit(f"patch anchor not found in {rel}: {old[:70]!r}")
    p.write_text(t.replace(old, new, count))

# NAK's generated Rust bindings pull in the DRM winsys only for the (cfg(test))
# hardware runner; keep DRM out of the Windows bindings.
patch('src/nouveau/compiler/nak_bindings.h',
      '#include "nouveau_bo.h"\n#include "nouveau_context.h"\n#include "nouveau_device.h"\n',
      '#ifndef _WIN32\n#include "nouveau_bo.h"\n#include "nouveau_context.h"\n#include "nouveau_device.h"\n')
patch('src/nouveau/compiler/nak_bindings.h',
      '   DRM_RS_IOCTL(NOUVEAU_EXEC),\n};\n',
      '   DRM_RS_IOCTL(NOUVEAU_EXEC),\n};\n#endif /* !_WIN32 */\n')

# ---------------------------------------------------------------------------
# NVK for Windows: replace the nouveau-DRM kernel backend (nvkmd/nouveau) with
# the NVX one (nvkmd_nvx.c over the NVX escape transport + OpenRM), drop the
# Linux/DRM-only bits.  argv[2] = repository root.
import shutil
repo = Path(sys.argv[2])
vk = 'src/nouveau/vulkan'

# 1) meson: windows builds nvkmd_nvx (+ the shared user-mode winsys) instead
#    of the six nouveau backend files.
nouveau_files = """  'nvkmd/nouveau/nvkmd_nouveau.h',
  'nvkmd/nouveau/nvkmd_nouveau_ctx.c',
  'nvkmd/nouveau/nvkmd_nouveau_dev.c',
  'nvkmd/nouveau/nvkmd_nouveau_mem.c',
  'nvkmd/nouveau/nvkmd_nouveau_pdev.c',
  'nvkmd/nouveau/nvkmd_nouveau_va.c',
"""
patch(f'{vk}/meson.build', nouveau_files, '')
patch(f'{vk}/meson.build', "  'nvkmd/nvkmd.c',\n  'nvkmd/nvkmd.h',\n)\n",
      "  'nvkmd/nvkmd.c',\n  'nvkmd/nvkmd.h',\n)\n"
      "if host_machine.system() == 'windows'\n"
      "  nvk_files += files(\n"
      "    'nvkmd/nvx/nvkmd_nvx.c',\n    'nvkmd/nvx/nvkmd_nvx.h',\n"
      f"    '{repo}/patches/mesa9x/project/nvx_winsys.c',\n"
      f"    '{repo}/patches/mesa9x/project/nvx_winsys_win32.c',\n"
      f"    '{repo}/patches/mesa9x/project/nvx_winsys_win9x.c',\n"
      f"    '{repo}/patches/mesa9x/nvk/nvkmd_nvx_glue.c',\n"
      f"    '{repo}/patches/mesa9x/project/nvx_win32_xp_tick.c',\n"
      + (f"    '{repo}/patches/mesa9x/nvk/nvx_legacy_compat.c',\n" if os.environ.get('NVX_LEGACY_COMPAT') == '1' else '') +
      "  )\n"
      "else\n  nvk_files += files(\n" + nouveau_files + "  )\nendif\n")
patch(f'{vk}/meson.build', "  idep_nouveau_ws,\n", "")
patch(f'{vk}/meson.build', "nvk_flags = []\n",
      "if host_machine.system() != 'windows'\n  nvk_deps += idep_nouveau_ws\nendif\n\nnvk_flags = []\n")

# 2) our backend sources live in the repo; copy them into the tree.
d = root / vk / 'nvkmd' / 'nvx'
d.mkdir(parents=True, exist_ok=True)
for f in ('nvkmd_nvx.c', 'nvkmd_nvx.h'):
    shutil.copy(repo / 'patches/mesa9x/nvk' / f, d / f)

# 3) nvkmd.c: Windows creates its pdev through the NVX backend.
patch(f'{vk}/nvkmd/nvkmd.c', '#include "nouveau/nvkmd_nouveau.h"',
      '#ifdef _WIN32\n#include "nvx/nvkmd_nvx.h"\n#else\n#include "nouveau/nvkmd_nouveau.h"\n#endif')
patch(f'{vk}/nvkmd/nvkmd.c',
      '   return nvkmd_nouveau_try_create_pdev(drm_device, log_obj,\n                                        debug_flags, pdev_out);',
      '#ifdef _WIN32\n   (void)drm_device; /* no DRM: the NVX transport is the only device */\n'
      '   return nvkmd_nvx_try_create_pdev(log_obj, debug_flags, pdev_out);\n#else\n'
      '   return nvkmd_nouveau_try_create_pdev(drm_device, log_obj,\n                                        debug_flags, pdev_out);\n#endif')

# 4) instance: PE images have no ELF build-id; enumerate the single NVX device.
patch(f'{vk}/nvk_instance.c',
      '   const struct build_id_note *note =\n      build_id_find_nhdr_for_addr(nvk_CreateInstance);',
      '#ifdef _WIN32\n   {\n      /* No ELF build-id on PE images: key the pipeline cache on the build stamp. */\n'
      '      static const char stamp[] = "nvk-nvx " __DATE__ " " __TIME__;\n'
      '      _mesa_sha1_compute(stamp, sizeof(stamp) - 1, instance->driver_build_sha);\n   }\n#else\n'
      '   const struct build_id_note *note =\n      build_id_find_nhdr_for_addr(nvk_CreateInstance);')
patch(f'{vk}/nvk_instance.c',
      '   memcpy(instance->driver_build_sha, build_id_data(note), SHA1_DIGEST_LENGTH);\n',
      '   memcpy(instance->driver_build_sha, build_id_data(note), SHA1_DIGEST_LENGTH);\n#endif /* _WIN32 */\n')
patch(f'{vk}/nvk_instance.c',
      '   instance->vk.physical_devices.destroy = nvk_physical_device_destroy;\n',
      '   instance->vk.physical_devices.destroy = nvk_physical_device_destroy;\n#ifdef _WIN32\n'
      '   instance->vk.physical_devices.enumerate = nvk_nvx_enumerate_physical_devices;\n#endif\n')
patch(f'{vk}/nvk_instance.c', '#include "util/build_id.h"',
      '#ifndef _WIN32\n#include "util/build_id.h"\n#endif')
patch(f'{vk}/nvk_physical_device.h',
      'void nvk_physical_device_destroy(struct vk_physical_device *vk_device);',
      'void nvk_physical_device_destroy(struct vk_physical_device *vk_device);\n'
      'VkResult nvk_nvx_enumerate_physical_devices(struct vk_instance *vk_instance);')

# 5) physical device: no <sys/sysmacros.h>; the one device comes from the NVX pdev.
patch(f'{vk}/nvk_physical_device.c', '#include <sys/sysmacros.h>',
      '#ifdef _WIN32\n#define major(x) 0\n#define minor(x) 0\n#else\n#include <sys/sysmacros.h>\n#endif')
with (root / vk / 'nvk_physical_device.c').open('a') as f:
    f.write('''
#ifdef _WIN32
/* NVX: there is no DRM node list; the transport exposes exactly one adapter. */
VkResult
nvk_nvx_enumerate_physical_devices(struct vk_instance *_instance)
{
   struct vk_physical_device *pdev = NULL;
   VkResult result = nvk_create_drm_physical_device(_instance, NULL, &pdev);
   if (result == VK_ERROR_INCOMPATIBLE_DRIVER)
      return VK_SUCCESS; /* no usable NVX adapter: zero devices */
   if (result != VK_SUCCESS)
      return result;
   list_addtail(&pdev->link, &_instance->physical_devices.list);
   return VK_SUCCESS;
}
#endif
''')

# 6) mmap is unused on Windows.
for rel in (f'{vk}/nvk_device_memory.c', f'{vk}/nvk_descriptor_table.c'):
    patch(rel, '#include <sys/mman.h>', '#ifndef _WIN32\n#include <sys/mman.h>\n#endif')

# 7) NVK uses the DRM format-modifier field of vk_image on every OS.
for rel in ('src/vulkan/runtime/vk_image.h', 'src/vulkan/runtime/vk_image.c'):
    p = root / rel
    p.write_text(p.read_text().replace('#if DETECT_OS_LINUX || DETECT_OS_BSD',
                                       '#if DETECT_OS_LINUX || DETECT_OS_BSD || DETECT_OS_WINDOWS'))

# 8) win32 WSI wants the DirectX-Headers subproject (untracked in the submodule).
dx = repo / 'submodules/x64/mesa/subprojects/DirectX-Headers-1.0'
if dx.is_dir() and not (root / 'subprojects/DirectX-Headers-1.0').exists():
    shutil.copytree(dx, root / 'subprojects/DirectX-Headers-1.0')

# 9) NVK's win32 WSI needs the DirectX headers even though nothing here is D3D12.
patch('meson.build', 'if with_gallium_d3d12 or with_microsoft_clc',
      'if with_nouveau_vk or with_gallium_d3d12 or with_microsoft_clc')
# 10) drf.h and friends are header-only files living in the DRM winsys dir.
patch(f'{vk}/meson.build', "if host_machine.system() != 'windows'\n  nvk_deps += idep_nouveau_ws\nendif\n",
      "if host_machine.system() != 'windows'\n  nvk_deps += idep_nouveau_ws\nelse\n"
      "  nvk_deps += declare_dependency(include_directories : include_directories('../winsys'))\nendif\n")

# 11) Zink loader patch (shared with the Nine/WGL Zink builds).
import runpy
runpy.run_path(str(Path(__file__).with_name('nvx_zink_patch.py')), run_name='__main__')

# 12) Stage tracing of NVK physical-device bring-up (C:\\nvx_nvk.log) for legacy-guest debugging.
_f = root / vk / 'nvk_physical_device.c'
_t = _f.read_text()
if 'nvx_nvk_log' not in _t:
    _t = _t.replace('VkResult\nnvk_create_drm_physical_device(', '#ifdef _WIN32\nextern void nvx_nvk_log(const char *, long, long);\n#define NVXT(n) nvx_nvk_log("pdev stage", (n), 0)\n#else\n#define NVXT(n) ((void)0)\n#endif\nVkResult\nnvk_create_drm_physical_device(', 1)
    for n, anchor in enumerate([
        '   if (result != VK_SUCCESS)\n      return result;\n\n   /* We don\'t support anything pre-Kepler */',
        '   pdev->nvkmd = nvkmd;\n',
        '   nvk_physical_device_init_pipeline_cache(pdev);\n',
        '   uint32_t sysmem_heap_idx = pdev->mem_heap_count++;\n',
        '   pdev->vk.supported_sync_types = nvkmd->sync_types;\n',
        '   *pdev_out = &pdev->vk;\n',
    ], 1):
        if anchor not in _t:
            raise SystemExit('nvk pdev trace anchor missing: %d' % n)
        _t = _t.replace(anchor, 'NVXT(%d);\n' % n + anchor, 1) if n != 1 else _t.replace(anchor, '   NVXT(1);\n' + anchor, 1)
    _f.write_text(_t)

# 13) Same stage tracing for vkCreateDevice: every failure exit logs its source line and result.
_f = root / vk / 'nvk_device.c'
_t = _f.read_text()
if 'NVXD' not in _t:
    import re as _re
    _a = _t.index('\nnvk_CreateDevice(')
    _b = _t.index('\n}\n', _a)
    _body = _t[_a:_b]
    _body = _re.sub(r'goto (fail_\w+);', r'{ NVXD(__LINE__, (long)result); goto \1; }', _body)
    _body = _body.replace('   return VK_SUCCESS;', '   NVXD(-1, 0);\n   return VK_SUCCESS;', 1)
    _body = _re.sub(r'(?m)^(   [^ \n#][^\n]*;)$', r'\1 NVXD(__LINE__, 0);', _body)
    _t = _t[:_a] + _body + _t[_b:]
    _t = _t.replace('\nnvk_CreateDevice(', '\nnvk_CreateDevice(', 1)
    _i = _t.rfind('\n', 0, _a - 1)
    _t = _t[:_a - len('VKAPI_ATTR VkResult VKAPI_CALL')] if False else _t
    _t = '#ifdef _WIN32\nextern void nvx_nvk_log(const char *, long, long);\n#define NVXD(l, r) nvx_nvk_log("CreateDevice line/result", (l), (r))\n#else\n#define NVXD(l, r) ((void)0)\n#endif\n' + _t
    _f.write_text(_t)

# 14) NVK_MME_SET_PRIV_REG (SET_FALCON04 + spin on MME scratch FALCON_0) never
#     completes on the NVX/OpenRM GR channel: the MME spins forever and the whole
#     context-init push stalls (no fault, no exception).  Both users are
#     optional SM tweaks (helper-invocation loads, OOR-address exception mask);
#     keep them opt-in (NVX_NVK_PRIV_REG=1) until they are done through RM.
_f = root / vk / 'nvk_cmd_draw.c'
_t = _f.read_text()
if 'NVX_NVK_PRIV_REG' not in _t:
    _old1 = '   if (pdev->info.cls_eng3d >= MAXWELL_B) {\n      unsigned reg = pdev->info.cls_eng3d >= VOLTA_A ? 0x419ba4 : 0x419f78;'
    _old2 = '   if (pdev->info.cls_eng3d >= MAXWELL_B) {\n      unsigned reg = pdev->info.cls_eng3d >= VOLTA_A ? 0x419ea8 : 0x419e44;'
    for _o in (_old1, _old2):
        if _o not in _t:
            raise SystemExit('nvk priv-reg anchor missing')
        _t = _t.replace(_o, _o.replace('   if (pdev->info.cls_eng3d >= MAXWELL_B) {',
                        '   if (pdev->info.cls_eng3d >= MAXWELL_B && nvx_priv_reg_enabled()) {'), 1)
    _t = _t.replace('#include "util/bitpack_helpers.h"\n',
                    '#include "util/bitpack_helpers.h"\n#include "util/u_debug.h"\n'
                    '#ifdef _WIN32\nstatic bool nvx_priv_reg_enabled(void)\n'
                    '{ return debug_get_bool_option("NVX_NVK_PRIV_REG", false); }\n'
                    '#else\nstatic inline bool nvx_priv_reg_enabled(void) { return true; }\n#endif\n', 1)
    _f.write_text(_t)

# 15) nvk_CreateDescriptorPool: on an allocation failure the error path runs
#     nvk_destroy_descriptor_pool -> util_vma_heap_finish on a heap that was
#     never initialised (zeroed list head): NULL read, process crash instead of
#     VK_ERROR_OUT_OF_DEVICE_MEMORY. Initialise an empty heap first (a later
#     init simply replaces it).
_f = root / vk / 'nvk_descriptor_set.c'
_t = _f.read_text()
_old = '   if (mem_size > 0) {\n      if (pCreateInfo->flags & VK_DESCRIPTOR_POOL_CREATE_HOST_ONLY_BIT_EXT) {'
if 'nvx: empty heap' not in _t:
    if _old not in _t:
        raise SystemExit('nvk descriptor pool anchor missing')
    _t = _t.replace(_old, '   util_vma_heap_init(&pool->heap, 0, 0); /* nvx: empty heap for the error paths */\n' + _old, 1)
    _f.write_text(_t)

# 16) Host-visible VRAM (BAR) memory type. Every CPU mapping of VRAM is an RM
#     user mapping (VideoPortMapMemory); Zink keeps hundreds of upload/staging
#     buffers persistently mapped and a 32-bit XP process starts failing those
#     maps (ERROR_INVALID_PARAMETER, then a NULL transfer in Zink) after ~370
#     live mappings. Without this memory type Zink stages through host-visible
#     system memory instead. Default: on for 64-bit, off for 32-bit;
#     NVX_NVK_BAR_HEAP=0/1 overrides.
_f = root / vk / 'nvk_physical_device.c'
_t = _f.read_text()
_old = '      if (pdev->info.cls_eng3d >= MAXWELL_A) {\n         pdev->mem_types[pdev->mem_type_count++] = (VkMemoryType) {\n            .propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |\n                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |'
if 'NVX_NVK_BAR_HEAP' not in _t:
    if _old not in _t:
        raise SystemExit('nvk bar memory type anchor missing')
    _t = _t.replace(_old, '      if (pdev->info.cls_eng3d >= MAXWELL_A &&\n#ifdef _WIN32\n          debug_get_bool_option("NVX_NVK_BAR_HEAP", sizeof(void *) == 8) &&\n#endif\n          true) {\n         pdev->mem_types[pdev->mem_type_count++] = (VkMemoryType) {\n            .propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT |\n                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |', 1)
    _t = _t.replace('#include "util/detect_os.h"\n', '#include "util/detect_os.h"\n#include "util/u_debug.h"\n', 1)
    _f.write_text(_t)
