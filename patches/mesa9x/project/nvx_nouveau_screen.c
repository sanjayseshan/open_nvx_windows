#include "nvx_nouveau_screen.h"

#include <string.h>

#define NVX_TU102_3D_CLASS 0x0000c597U
#define NVX_GA100_3D_CLASS 0x0000c697U
#define NVX_AMPERE_B_3D_CLASS 0x0000c797U

static int
nvx_nouveau_screen_supported_class(uint32_t class_3d)
{
   return class_3d == NVX_TU102_3D_CLASS ||
          class_3d == NVX_GA100_3D_CLASS ||
          class_3d == NVX_AMPERE_B_3D_CLASS;
}

int
NvxNouveauScreenInit(NVX_NOUVEAU_SCREEN *screen,
                     NVX_NOUVEAU_DEVICE *device,
                     uint64_t client_token)
{
   if (!screen || !device || !client_token ||
       !nvx_nouveau_screen_supported_class(device->class_3d) ||
       device->winsys.ClientToken != client_token ||
       !(device->winsys.caps.Features &
         (NVX_3D_FEATURE_FIXED_PROFILE_SUBMIT|
          NVX_3D_FEATURE_NVC0_BATCH_SUBMIT)))
      return 0;

   memset(screen, 0, sizeof(*screen));
   if (!NvxNouveauPushbufInit(&screen->pushbuf, &device->winsys,
                              client_token))
      return 0;

   screen->device = device;
   screen->client_token = client_token;
   screen->graphics_class = device->class_3d;
   screen->initialized = 1;
   return 1;
}

int
NvxNouveauScreenAllocBuffer(NVX_NOUVEAU_SCREEN *screen,
                            const NVX_3D_ALLOC_BUFFER *description,
                            NVX_NOUVEAU_BO *buffer)
{
   if (!screen || !screen->initialized || !description || !buffer)
      return 0;
   return NvxNouveauBoCreate(&screen->device->winsys, description,
                             screen->client_token, buffer);
}

void *
NvxNouveauScreenMapBuffer(NVX_NOUVEAU_SCREEN *screen,
                          NVX_NOUVEAU_BO *buffer, uint32_t access)
{
   if (!screen || !screen->initialized || !buffer ||
       buffer->device != &screen->device->winsys ||
       buffer->allocation.ClientToken != screen->client_token)
      return NULL;
   return NvxNouveauBoMap(buffer, access);
}

int
NvxNouveauScreenUnmapBuffer(NVX_NOUVEAU_SCREEN *screen,
                            NVX_NOUVEAU_BO *buffer)
{
   if (!screen || !screen->initialized || !buffer ||
       buffer->device != &screen->device->winsys ||
       buffer->allocation.ClientToken != screen->client_token)
      return 0;
   return NvxNouveauBoUnmap(buffer);
}

int
NvxNouveauScreenFreeBuffer(NVX_NOUVEAU_SCREEN *screen,
                           NVX_NOUVEAU_BO *buffer)
{
   if (!screen || !screen->initialized || !buffer ||
       buffer->device != &screen->device->winsys ||
       buffer->allocation.ClientToken != screen->client_token)
      return 0;
   return NvxNouveauBoDestroy(buffer);
}

void
NvxNouveauScreenDestroy(NVX_NOUVEAU_SCREEN *screen)
{
   if (!screen)
      return;
   NvxNouveauPushbufDestroy(&screen->pushbuf);
   memset(screen, 0, sizeof(*screen));
}

int
NvxNouveauScreenSubmitNvc0Clear(NVX_NOUVEAU_SCREEN *screen,
                                NVX_NOUVEAU_BO *target,
                                const uint32_t *dwords,
                                uint32_t dword_count,
                                uint64_t *submitted_fence)
{
   if (submitted_fence)
      *submitted_fence = 0;
   if (!screen || !screen->initialized || !screen->device || !target || !dwords ||
       dword_count != NVX_3D_NVC0_CLEAR_DWORDS || !submitted_fence ||
       target->device != &screen->device->winsys || !target->references ||
       !target->allocation.ClientToken)
      return 0;

   NvxNouveauPushbufReset(&screen->pushbuf);
   screen->pushbuf.client_token = target->allocation.ClientToken;
   if (!NvxNouveauPushbufAppend(&screen->pushbuf, dwords, dword_count) ||
       !NvxNouveauPushbufRelocate(&screen->pushbuf, target, 16, 0,
                                  target->allocation.Bytes,
                                  NVX_NOUVEAU_BO_READ | NVX_NOUVEAU_BO_WRITE) ||
       !NvxNouveauPushbufRelocate(&screen->pushbuf, target, 17, 0,
                                  target->allocation.Bytes,
                                  NVX_NOUVEAU_BO_READ | NVX_NOUVEAU_BO_WRITE) ||
       !NvxNouveauPushbufSubmitNvc0Clear(&screen->pushbuf, target,
                                         submitted_fence)) {
      NvxNouveauPushbufReset(&screen->pushbuf);
      return 0;
   }
   NvxNouveauPushbufReset(&screen->pushbuf);
   return 1;
}
