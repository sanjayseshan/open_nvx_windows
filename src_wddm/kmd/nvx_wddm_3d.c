/*
 * WDDM transport for the GPU (nouveau/nvc0) render path.
 *
 * The x64 D3D9 UMD runs Gallium Nine on Mesa nouveau over the same nvx winsys
 * the XP ICD uses. On XP that winsys reaches the miniport through
 * ExtEscape -> DrvEscape (src_disp/opengl.c) -> EngDeviceIoControl. Here the
 * UMD sends D3DKMTEscape(NVX_ESC_XDDM) and this file forwards the request to
 * the same miniport IOCTL with the same per-escape size checks, in place in
 * dxgkrnl's kernel copy of the private data, in the caller's process context.
 */
#include <stdint.h>
#include <stddef.h>
#include "../include/nvx_escape.h"
#include "../../src_driver/nvx_3d_abi.h"
#include "../../src_driver/include/nvx_openrm_rmapi_abi.h"

extern uint32_t NvxVp3dIoctl(uint32_t code, void *buf, uint32_t inLen, uint32_t outLen, uint64_t *info);
extern void nvx_wddm_serial_puts(const char *s);
extern void nvx_wddm_serial_hex(uint64_t v);

#define NVX_VIDEO_CTL(fn) ((0x23u << 16) | ((uint32_t)(fn) << 2)) /* FILE_DEVICE_VIDEO, METHOD_BUFFERED, ANY */

/* Escape code -> miniport IOCTL, with DrvEscape's input/output validation.
 * Returns 0 when the request is malformed. */
static uint32_t NvxXddmCode(uint32_t esc, const void *pvIn, uint32_t cjIn, uint32_t cjOut)
{
    switch (esc) {
    case NVX_ESCAPE_3D_CLIENT_OPEN:
        if (cjIn != sizeof(NVX_3D_CLIENT_SESSION) || cjOut < sizeof(NVX_3D_CLIENT_SESSION)) return 0;
        return NVX_VIDEO_CTL(0x212);
    case NVX_ESCAPE_3D_CLIENT_CLOSE:
        if (cjIn != sizeof(NVX_3D_CLIENT_SESSION) || cjOut) return 0;
        return NVX_VIDEO_CTL(0x213);
    case NVX_ESCAPE_3D_CHANNEL_LEASE: {
        NVX_3D_CHANNEL_LEASE lease;
        if (cjIn != sizeof(lease) || cjOut < sizeof(lease)) return 0;
        memcpy(&lease, pvIn, sizeof(lease));
        if (!Nvx3dValidateChannelLease(&lease, lease.Operation)) return 0;
        return NVX_VIDEO_CTL(0x214);
    }
    case NVX_ESCAPE_3D_QUERY_CAPS:
        if (cjIn || cjOut < sizeof(NVX_3D_QUERY_CAPS)) return 0;
        return NVX_VIDEO_CTL(0x207);
    case NVX_ESCAPE_3D_ALLOC:
        if (cjIn != sizeof(NVX_3D_ALLOC_BUFFER) || cjOut < sizeof(NVX_3D_ALLOC_BUFFER)) return 0;
        return NVX_VIDEO_CTL(0x208);
    case NVX_ESCAPE_3D_SUBMIT:
        if (cjIn != sizeof(NVX_3D_SUBMIT) || cjOut < sizeof(NVX_3D_SUBMIT)) return 0;
        return NVX_VIDEO_CTL(0x209);
    case NVX_ESCAPE_3D_WAIT:
        if (cjIn != sizeof(NVX_3D_WAIT_FENCE) || cjOut < sizeof(NVX_3D_WAIT_FENCE)) return 0;
        return NVX_VIDEO_CTL(0x20A);
    case NVX_ESCAPE_3D_FREE:
        if (cjIn != sizeof(NVX_3D_FREE_BUFFER) || cjOut) return 0;
        return NVX_VIDEO_CTL(0x20B);
    case NVX_ESCAPE_3D_UPLOAD: {
        NVX_3D_UPLOAD_BUFFER up;
        if (cjIn < sizeof(up) || cjOut) return 0;
        memcpy(&up, pvIn, sizeof(up));
        if (up.Size != sizeof(up) || up.Version != NVX_3D_ABI_VERSION || !up.BufferId || !up.Bytes ||
            up.Bytes > NVX_3D_MAX_UPLOAD_BYTES || cjIn != sizeof(up) + up.Bytes) return 0;
        return NVX_VIDEO_CTL(0x20C);
    }
    case NVX_ESCAPE_3D_DOWNLOAD: {
        NVX_3D_DOWNLOAD_BUFFER dl;
        if (cjIn != sizeof(dl) || cjOut < sizeof(uint32_t)) return 0;
        memcpy(&dl, pvIn, sizeof(dl));
        if (dl.Size != sizeof(dl) || dl.Version != NVX_3D_ABI_VERSION || !dl.BufferId || !dl.Bytes ||
            dl.Bytes > NVX_3D_MAX_DOWNLOAD_BYTES || cjOut < dl.Bytes) return 0;
        return NVX_VIDEO_CTL(0x20F);
    }
    case NVX_ESCAPE_3D_READBACK:
        if (cjIn != sizeof(NVX_3D_READBACK) || cjOut < NVX_3D_READBACK_BYTES) return 0;
        return NVX_VIDEO_CTL(0x20D);
    case NVX_ESCAPE_3D_NVC0_CLEAR:
        if (cjIn != sizeof(NVX_3D_NVC0_CLEAR) || cjOut < sizeof(NVX_3D_NVC0_CLEAR)) return 0;
        return NVX_VIDEO_CTL(0x20E);
    case NVX_ESCAPE_3D_NVC0_NATIVE_CLEAR:
        if (cjIn != sizeof(NVX_3D_NVC0_CLEAR) || cjOut < sizeof(NVX_3D_NVC0_CLEAR)) return 0;
        return NVX_VIDEO_CTL(0x211);
    case NVX_ESCAPE_3D_VALIDATE_BATCH:
    case NVX_ESCAPE_3D_SUBMIT_BATCH: {
        NVX_3D_BATCH_HEADER hdr;
        uint32_t expected;
        if (cjIn < sizeof(hdr)) return 0;
        if (esc == NVX_ESCAPE_3D_VALIDATE_BATCH ? cjOut != 0 : cjOut < sizeof(NVX_3D_BATCH_RESULT)) return 0;
        memcpy(&hdr, pvIn, sizeof(hdr));
        if (!Nvx3dBatchRequiredBytes(&hdr, &expected) || expected != cjIn) return 0;
        return esc == NVX_ESCAPE_3D_VALIDATE_BATCH ? NVX_VIDEO_CTL(0x210) : NVX_VIDEO_CTL(0x215);
    }
    case NVX_ESCAPE_3D_NVK_EXEC: {
        NVX_3D_NVK_EXEC hdr;
        uint32_t expected;
        if (cjIn < sizeof(hdr) || cjOut < sizeof(NVX_3D_NVK_EXEC_RESULT)) return 0;
        memcpy(&hdr, pvIn, sizeof(hdr));
        if (!Nvx3dNvkExecRequiredBytes(&hdr, &expected) || expected != cjIn) return 0;
        return NVX_VIDEO_CTL(0x260);
    }
    case NVX_ESCAPE_3D_NVK_WAIT:
        if (cjIn != sizeof(NVX_3D_NVK_WAIT) || cjOut < sizeof(NVX_3D_NVK_WAIT)) return 0;
        return NVX_VIDEO_CTL(0x261);
    case NVX_ESCAPE_3D_SHARED_COPY:
        if (cjIn != sizeof(NVX_3D_SHARED_COPY) || cjOut) return 0;
        return NVX_VIDEO_CTL(0x263);
    case NVX_ESCAPE_3D_IMPORT_RM:
        if (cjIn != sizeof(NVX_3D_IMPORT_RM) || cjOut < sizeof(NVX_3D_IMPORT_RM)) return 0;
        return NVX_VIDEO_CTL(0x262);
    case NVX_ESCAPE_3D_UPLOAD_SPANS:
        if (cjIn < sizeof(NVX_3D_UPLOAD_SPANS) || cjIn > sizeof(NVX_3D_UPLOAD_SPANS) + NVX_3D_MAX_UPLOAD_BYTES || cjOut)
            return 0;
        return NVX_VIDEO_CTL(0x217);
    case NVX_ESCAPE_3D_PRESENT_BATCH:
        if (cjIn != sizeof(NVX_3D_PRESENT_BATCH) || cjOut) return 0;
        return NVX_VIDEO_CTL(0x218);
    case NVX_ESCAPE_3D_PRESENT_COPY:
        if (cjIn != sizeof(NVX_3D_PRESENT_COPY) || cjOut) return 0;
        return NVX_VIDEO_CTL(0x216);
    case NVX_ESCAPE_3D_MAP_BUFFER:
        if (cjIn != sizeof(NVX_3D_MAP_BUFFER) || cjOut < sizeof(NVX_3D_MAP_BUFFER)) return 0;
        return NVX_VIDEO_CTL(0x219);
    case NVX_ESCAPE_OPENRM_RMAPI: {
        NVX_OPENRM_RMAPI_REQUEST rq;
        if (cjIn != sizeof(rq) || cjOut < sizeof(rq)) return 0;
        memcpy(&rq, pvIn, sizeof(rq));
        if (rq.Size != sizeof(rq) || rq.Reserved || rq.ApiBytes > sizeof(rq.Api) ||
            rq.Operation < NVX_OPENRM_RMAPI_ALLOC || rq.Operation > NVX_OPENRM_RMAPI_SHARE_SCANOUT)
            return 0;
        return NVX_VIDEO_CTL(NVX_OPENRM_RMAPI_IOCTL_FUNCTION);
    }
    default:
        return 0;
    }
}

extern unsigned long long NvxSegOffsetFromUserVa(void *va, unsigned long long bytes);
extern void NvxNoteGpuPresent(unsigned long long off);
extern int NvxGetPrimary(unsigned head, unsigned long long *off, unsigned *pitch, unsigned *w, unsigned *h);

static volatile long g_NvxXddmLogged;

/* NVX_ESC_PRESENT_GPU: payload = { NVX_3D_PRESENT_COPY copy; uint64 DstUserVa; uint32 DstPitch, VisW, VisH, pad }. */
void NvxWddmPresentGpuEscape(NVX_ESCAPE *e, uint32_t privBytes)
{
    typedef struct { NVX_3D_PRESENT_COPY Copy; uint64_t DstUserVa; uint32_t DstPitch, VisW, VisH, Pad; } REQ;
    REQ *r = (REQ *)(e + 1);
    NVX_WDDM_PRESENT wp;
    unsigned long long off;
    uint64_t info = 0;
    uint32_t st;
    e->status = 0xC000000Du;
    e->arg0 = 0;
    if (privBytes < sizeof(*e) + sizeof(REQ)) {
        nvx_wddm_serial_puts("NVX-WDDM: gpu present short payload="); nvx_wddm_serial_hex(privBytes);
        nvx_wddm_serial_puts(" need="); nvx_wddm_serial_hex(sizeof(*e) + sizeof(REQ)); nvx_wddm_serial_puts("\n");
        return;
    }
    if (!r->DstUserVa) {
        /* Destination = the primary of head r->Pad (the UMD passes the swap chain's VidPnSourceId; the runtime's Present carries no destination for windowed blts). */
        unsigned pitch, pw, ph;
        if (!NvxGetPrimary(r->Pad < 2 ? r->Pad : 0, &off, &pitch, &pw, &ph) || !pitch || r->Copy.Width > pw || r->Copy.Height > ph) {
            nvx_wddm_serial_puts("NVX-WDDM: gpu present no primary pitch="); nvx_wddm_serial_hex(pitch);
            nvx_wddm_serial_puts(" pw="); nvx_wddm_serial_hex(pw); nvx_wddm_serial_puts(" w="); nvx_wddm_serial_hex(r->Copy.Width);
            nvx_wddm_serial_puts(" h="); nvx_wddm_serial_hex(r->Copy.Height); nvx_wddm_serial_puts("\n");
            e->status = 0xC0000008u; return;
        }
        r->DstPitch = pitch; r->VisW = pw; r->VisH = ph;
    } else {
        off = NvxSegOffsetFromUserVa((void *)(uintptr_t)r->DstUserVa, (unsigned long long)r->DstPitch * r->VisH);
        if (off == ~0ULL) { e->status = 0xC0000005u; return; }
    }
    memset(&wp, 0, sizeof(wp));
    wp.Copy = r->Copy;
    wp.DstOffset = off;
    wp.DstPitch = r->DstPitch;
    wp.VisWidth = r->VisW;
    wp.VisHeight = r->VisH;
    st = NvxVp3dIoctl(0x002308C4u, &wp, sizeof(wp), 0, &info);
    e->status = st;
    e->arg0 = st == 0 ? 1u : 0u;
    if (st == 0) NvxNoteGpuPresent(off);
    {
        static volatile long n;
        if (st != 0 || n++ < 4) {
            nvx_wddm_serial_puts("NVX-WDDM: gpu present st="); nvx_wddm_serial_hex(st);
            nvx_wddm_serial_puts(" off="); nvx_wddm_serial_hex(off);
            nvx_wddm_serial_puts("\n");
        }
    }
}

/* e->arg0 = escape code, e->arg1 = input bytes, e->arg2 = output bytes; the
 * payload (max of the two) follows the header and is both input and output.
 * On return e->arg0 = DrvEscape-style result (0 failure, else bytes or 1). */
void NvxWddmXddmEscape(NVX_ESCAPE *e, uint32_t privBytes)
{
    uint32_t esc = e->arg0, cjIn = e->arg1, cjOut = e->arg2;
    uint32_t span = cjIn > cjOut ? cjIn : cjOut, code, st;
    uint64_t info = 0;
    void *buf = e + 1;

    e->arg0 = 0;
    e->status = 0xC000000Du; /* STATUS_INVALID_PARAMETER */
    if (privBytes < sizeof(*e) || span > privBytes - sizeof(*e)) return;
    code = NvxXddmCode(esc, buf, cjIn, cjOut);
    if (!code) return;
    st = NvxVp3dIoctl(code, buf, cjIn, cjOut, &info);
    e->status = st;
    if (st == 0)
        e->arg0 = info ? (uint32_t)info : 1u;
    if ((st != 0 && esc != NVX_ESCAPE_3D_NVK_WAIT) || g_NvxXddmLogged < 24) {   /* a wait timing out is normal */
        g_NvxXddmLogged++;
        nvx_wddm_serial_puts("NVX-WDDM: xddm esc=");
        nvx_wddm_serial_hex(esc);
        nvx_wddm_serial_puts(" st=");
        nvx_wddm_serial_hex(st);
        nvx_wddm_serial_puts(" info=");
        nvx_wddm_serial_hex(info);
        nvx_wddm_serial_puts("\n");
    }
}

/* ---- hardware pointer: DXGKARG_SETPOINTERSHAPE / SETPOINTERPOSITION -> the miniport NVKMS cursor IOCTLs ---- */
typedef struct { uint32_t Width, Height, Visible, Reserved; uint32_t Pixels[64 * 64]; } NVX_PTR_IMG;
static NVX_PTR_IMG g_NvxImg;
static volatile int g_NvxImgBusy;
static volatile int32_t g_NvxHotX, g_NvxHotY;
static volatile int32_t g_NvxCurX, g_NvxCurY;

int32_t NvxWddmSetPointerShape(const void *a)
{
    /* x64: Flags@0 (Monochrome:1 Color:2 MaskedColor:4) Pitch@4 pPixels@8 XHot@16 YHot@20 Width@24 Height@28 VidPnSourceId@32 */
    const uint8_t *b = (const uint8_t *)a;
    uint32_t flags = *(const uint32_t *)(b + 0), pitch = *(const uint32_t *)(b + 4);
    const uint8_t *src = *(const uint8_t *const *)(b + 8);
#ifdef __i386__ /* x86: Flags@0 Pitch@4 pPixels@8 XHot@12 YHot@16 Width@20 Height@24 VidPnSourceId@28 */
    uint32_t hx = *(const uint32_t *)(b + 12), hy = *(const uint32_t *)(b + 16);
    uint32_t w = *(const uint32_t *)(b + 20), h = *(const uint32_t *)(b + 24), src_id = *(const uint32_t *)(b + 28);
#else
    uint32_t hx = *(const uint32_t *)(b + 16), hy = *(const uint32_t *)(b + 20);
    uint32_t w = *(const uint32_t *)(b + 24), h = *(const uint32_t *)(b + 28), src_id = *(const uint32_t *)(b + 32);
#endif
    NVX_PTR_IMG *img;
    uint64_t info = 0;
    uint32_t x, y, st;
    if (src_id != 0 || !src || !w || !h || w > 64 || h > 64)
        return (int32_t)0xC000000D;
    if (__sync_lock_test_and_set(&g_NvxImgBusy, 1)) return 0;   /* shape update in flight: drop this one */
    img = &g_NvxImg;
    memset(img, 0, sizeof(*img));
    img->Width = w; img->Height = h; img->Visible = 1;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            uint32_t px;
            if (flags & 1u) {            /* monochrome: AND mask rows 0..h-1, XOR mask rows h..2h-1, 1 bpp */
                uint32_t am = (src[y * pitch + x / 8] >> (7 - (x & 7))) & 1u;
                uint32_t xm = (src[(y + h) * pitch + x / 8] >> (7 - (x & 7))) & 1u;
                px = am ? (xm ? 0xFFFFFFFFu : 0u) : (xm ? 0xFFFFFFFFu : 0xFF000000u);
            } else {
                px = *(const uint32_t *)(src + (size_t)y * pitch + (size_t)x * 4);
                if (!(flags & 2u))       /* masked colour: alpha byte is the mask (0 = opaque, 0xFF = XOR) */
                    px = (px & 0x00FFFFFFu) | ((px >> 24) ? 0u : 0xFF000000u);
            }
            img->Pixels[y * 64 + x] = px;
        }
    }
    g_NvxHotX = (int32_t)hx; g_NvxHotY = (int32_t)hy;
    st = NvxVp3dIoctl(0x00230880u, img, 16u + 64u * 64u * 4u, 0, &info);
    __sync_lock_release(&g_NvxImgBusy);
    {
        static volatile int32_t n;
        if (st != 0 || n++ < 3) {
            nvx_wddm_serial_puts("NVX-WDDM: pointer shape st="); nvx_wddm_serial_hex(st);
            nvx_wddm_serial_puts(" flags="); nvx_wddm_serial_hex(flags);
            nvx_wddm_serial_puts(" wh="); nvx_wddm_serial_hex(((uint64_t)w << 32) | h); nvx_wddm_serial_puts("\n");
        }
    }
    return st == 0 ? 0 : (int32_t)0xC0000001;
}

int32_t NvxWddmSetPointerPosition(const void *a)
{
    /* VidPnSourceId@0 X@4 Y@8 Flags(Visible:1)@12 */
    const uint8_t *b = (const uint8_t *)a;
    int32_t pos[2];
    uint32_t vis = *(const uint32_t *)(b + 12) & 1u, st;
    uint64_t info = 0;
    if (*(const uint32_t *)b != 0)
        return 0;
    if (!vis) {
        typedef struct { uint32_t Width, Height, Visible, Reserved; } HDR;
        HDR hd; hd.Width = 0; hd.Height = 0; hd.Visible = 0; hd.Reserved = 0;
        NvxVp3dIoctl(0x00230880u, &hd, sizeof(hd), 0, &info);
        return 0;
    }
    pos[0] = *(const int32_t *)(b + 4) - g_NvxHotX;
    pos[1] = *(const int32_t *)(b + 8) - g_NvxHotY;
    g_NvxCurX = pos[0]; g_NvxCurY = pos[1];
    st = NvxVp3dIoctl(0x00230884u, pos, sizeof(pos), 0, &info);
    return st == 0 ? 0 : (int32_t)0xC0000001;
}
