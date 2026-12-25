/* Smoke test for the NVK-on-NVX Vulkan ICD (vulkan_nouveau.dll).
 * Loads the ICD directly (no Vulkan loader), negotiates the ICD interface,
 * creates an instance and enumerates physical devices.  With no NVX adapter
 * (e.g. under Wine) zero devices is the expected, clean outcome.
 *   x86_64-w64-mingw32-gcc -O2 -I<mesa>/include nvk_icd_smoke.c -o nvk_icd_smoke.exe
 * Usage: nvk_icd_smoke.exe [path\to\libvulkan_nouveau.dll]
 */
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <vulkan/vulkan.h>

typedef VkResult (VKAPI_PTR *PFN_negotiate)(uint32_t *);
typedef PFN_vkVoidFunction (VKAPI_PTR *PFN_gipa)(VkInstance, const char *);

/* --fake-transport: hand the ICD a host escape transport the way the WDDM UMD does
 * (nvx_nvk_set_transport). The fake rejects every escape, so zero devices is still
 * expected, but a non-zero call count proves the hand-off reached the NVX winsys. */
typedef int (*FAKE_ESCAPE)(void *, unsigned, unsigned, const void *, unsigned, void *);
static int g_fake_calls;
static int fake_escape(void *o, unsigned code, unsigned inb, const void *in, unsigned outb, void *out)
{
   (void)o; (void)inb; (void)in; (void)outb; (void)out;
   if (g_fake_calls++ < 3) printf("  fake transport: escape 0x%x\n", code);
   return 0;
}

int main(int argc, char **argv)
{
   const char *path = argc > 1 ? argv[1] : "libvulkan_nouveau.dll";
   HMODULE m = LoadLibraryA(path);
   if (!m) { printf("FAIL LoadLibrary(%s) err=%lu\n", path, GetLastError()); return 1; }
   printf("loaded %s\n", path);

   PFN_gipa gipa = (PFN_gipa)GetProcAddress(m, "vk_icdGetInstanceProcAddr");
   if (!gipa) { printf("FAIL missing vk_icdGetInstanceProcAddr\n"); return 2; }
   /* Mesa ICDs only export vk_icdGetInstanceProcAddr; the loader falls back to
    * asking it for the negotiate entry point, as done here. */
   PFN_negotiate neg = (PFN_negotiate)GetProcAddress(m, "vk_icdNegotiateLoaderICDInterfaceVersion");
   if (!neg) neg = (PFN_negotiate)gipa(NULL, "vk_icdNegotiateLoaderICDInterfaceVersion");
   if (!neg) { printf("FAIL no negotiate entry point\n"); return 2; }

   int fake = argc > 2 && !strcmp(argv[2], "--fake-transport");
   if (fake) {
      void (*set_tr)(FAKE_ESCAPE, void *) = (void (*)(FAKE_ESCAPE, void *))GetProcAddress(m, "nvx_nvk_set_transport");
      if (!set_tr) { printf("FAIL nvx_nvk_set_transport not exported\n"); return 2; }
      set_tr(fake_escape, &g_fake_calls);
   }

   uint32_t ver = 5;
   VkResult r = neg(&ver);
   printf("ICD interface version negotiated: %u (r=%d)\n", ver, r);

   PFN_vkCreateInstance create = (PFN_vkCreateInstance)gipa(NULL, "vkCreateInstance");
   if (!create) { printf("FAIL vkCreateInstance not exported\n"); return 3; }
   VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "nvk-smoke", 1, "none", 0, VK_API_VERSION_1_1 };
   VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL };
   VkInstance inst = NULL;
   r = create(&ci, NULL, &inst);
   printf("vkCreateInstance -> %d\n", r);
   if (r != VK_SUCCESS) return 4;

   PFN_vkEnumeratePhysicalDevices enumpd = (PFN_vkEnumeratePhysicalDevices)gipa(inst, "vkEnumeratePhysicalDevices");
   uint32_t n = 0;
   r = enumpd(inst, &n, NULL);
   printf("vkEnumeratePhysicalDevices -> %d, count=%u\n", r, n);

   if (fake) {
      printf("fake transport escapes seen: %d\n", g_fake_calls);
      if (!g_fake_calls) { printf("FAIL transport not used\n"); return 5; }
   }
   PFN_vkDestroyInstance destroy = (PFN_vkDestroyInstance)gipa(inst, "vkDestroyInstance");
   if (destroy) destroy(inst, NULL);
   printf("OK\n");
   return 0;
}
