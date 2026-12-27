/* Opaque interface between the WDDM D3D9 UMD and its Gallium Nine back end. */
#ifndef NVX_NINE_BRIDGE_H
#define NVX_NINE_BRIDGE_H

/* Creates the selected NVX Gallium screen and NineAdapter9 once per process. 1 on success. */
int nvx_nine_init(void);
/* Text of the last failure, for logging. */
const char *nvx_nine_last_error(void);
/* Returns an IDirect3DDevice9 * (as void *) or NULL. flags = D3DCREATE_* (0 = default). */
void *nvx_nine_create_device(unsigned width, unsigned height, unsigned flags);
/* Fills a D3DCAPS9 with what Nine reports for the HAL device. */
int nvx_nine_get_caps(void *caps9);
/* NineAdapter9_CheckDeviceFormat wrapper; 1 when supported. */
int nvx_nine_check_format(unsigned adapter_fmt, unsigned usage, unsigned rtype, unsigned fmt);

/* GPU copy of a Nine render-target surface (IDirect3DSurface9 *) into a locked video-memory-segment allocation. */
int nvx_nine_is_zink(void);
int nvx_nine_readback(void *dev9, void *surf9, unsigned w, unsigned h, void *dst, unsigned dstPitch);
int nvx_nine_present_gpu(void *dev9, void *surf9, unsigned w, unsigned h, void *dstUserVa, unsigned dstPitch, unsigned head);

/* Surfaces shared between processes: a GPU buffer registered with the miniport (id/token name it there) and GPU copies
 * between it and an IDirect3DSurface9. to_share: surface -> buffer, else buffer -> surface. */
void *nvx_share_create(unsigned w, unsigned h, unsigned long long *id, unsigned long long *token);
void nvx_share_destroy(void *share);
int nvx_share_copy(void *surf9, void *share, int to_share);

#endif
