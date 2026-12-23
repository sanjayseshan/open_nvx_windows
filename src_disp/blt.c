/*
 * NVX XP XDDM Display Driver
 *
 * DrvBitBlt & DrvCopyBits hardware acceleration routines.
 */

#include "driver.h"
#include "color.h"

static volatile LONG g_NvxBluePatBltTrace;
static volatile LONG g_NvxLargeBitBltTraceCount;
static volatile LONG g_NvxBlueBrushBitBltTrace;
static volatile LONG g_NvxNonBackgroundFillTrace;
static volatile LONG g_NvxCopyBitsTraceCount;
static volatile LONG g_NvxBitBltTraceCount;

/* Maximum rows per FILL_RECT request (the miniport rejects more). */
#define NVX_FILL_RECT_MAX_ROWS 4096UL

typedef struct _NVX_CLIP_RECTS {
    ULONG c;
    RECTL arcl[16];
} NVX_CLIP_RECTS;

/* Solid-fill one screen rectangle (already clamped and non-empty) on the GPU
   and mirror the result into the shadow and the presented copy. */
static BOOL
NvxGpuFillRect(PPDEV ppdev, const RECTL *rect, ULONG color)
{
    NVX_ACCEL_FILL_PARAMS params;
    ULONG ulTemp, rowBytes, rowsPerBatch, rows, batchBytes;
    LONG y, x;
    PULONG shadow=(PULONG)ppdev->ScreenPtr;
    PULONG presented=(PULONG)ppdev->PresentedPixels;
    ULONG pitchPixels=ppdev->ScreenDelta/4;

    rowBytes=(ULONG)(rect->right-rect->left)*4;
    if(!rowBytes||rowBytes>0x01000000UL||(rowBytes&3))
        return FALSE;
    params.Color=color;
    if(rect->left==0&&rect->right==(LONG)ppdev->ScreenWidth&&
       (ULONG64)ppdev->ScreenWidth*4==ppdev->ScreenDelta) {
        /* Full-width rows are contiguous in VRAM. Batch them to reduce CE
           queue submissions for fills such as a desktop-wide clear. */
        rowsPerBatch=0x01000000UL/ppdev->ScreenDelta;
        if(!rowsPerBatch) rowsPerBatch=1;
        for(y=rect->top;y<rect->bottom;) {
            rows=(ULONG)(rect->bottom-y);
            if(rows>rowsPerBatch) rows=rowsPerBatch;
            batchBytes=rows*ppdev->ScreenDelta;
            params.DstGpuVa=ppdev->ScreenGpuVaBase+
                (ULONG64)(ULONG)y*ppdev->ScreenDelta;
            params.Bytes=batchBytes;
            if(EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_ACCEL_FILL,
                                  &params,sizeof(params),NULL,0,&ulTemp)) {
                ppdev->PresentationValid=FALSE;
                return FALSE;
            }
            for(x=0;x<(LONG)(batchBytes/4);++x) {
                ULONG index=(ULONG)y*pitchPixels+(ULONG)x;
                shadow[index]=color;
                presented[index]=color;
            }
            y+=(LONG)rows;
        }
        return TRUE;
    }
    /* Partial-width rectangle: one pitched request per band of rows instead
       of one request per scanline. */
    for(y=rect->top;y<rect->bottom;) {
        NVX_ACCEL_FILL_RECT_PARAMS rectParams;
        BOOL sent;
        rows=(ULONG)(rect->bottom-y);
        if(rows>NVX_FILL_RECT_MAX_ROWS) rows=NVX_FILL_RECT_MAX_ROWS;
        rectParams.DstGpuVa=ppdev->ScreenGpuVaBase+
            (ULONG64)(ULONG)y*ppdev->ScreenDelta+(ULONG64)(ULONG)rect->left*4;
        rectParams.Color=color;
        rectParams.Pitch=ppdev->ScreenDelta;
        rectParams.BytesPerLine=rowBytes;
        rectParams.LineCount=rows;
        sent=!EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_ACCEL_FILL_RECT,
                                 &rectParams,sizeof(rectParams),NULL,0,&ulTemp);
        if(!sent) {
            /* Older miniports: fall back to one linear fill per scanline. */
            ULONG row;
            params.Bytes=rowBytes;
            sent=TRUE;
            for(row=0;row<rows&&sent;row++) {
                params.DstGpuVa=ppdev->ScreenGpuVaBase+
                    (ULONG64)((ULONG)y+row)*ppdev->ScreenDelta+
                    (ULONG64)(ULONG)rect->left*4;
                sent=!EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_ACCEL_FILL,
                                         &params,sizeof(params),NULL,0,&ulTemp);
            }
        }
        if(!sent) {
            /* A partial GPU operation is repaired by the standard full diff upload. */
            ppdev->PresentationValid=FALSE;
            return FALSE;
        }
        {
            ULONG row;
            for(row=0;row<rows;row++) {
                for(x=rect->left;x<rect->right;++x) {
                    ULONG index=((ULONG)y+row)*pitchPixels+(ULONG)x;
                    shadow[index]=color;
                    presented[index]=color;
                }
            }
        }
        y+=(LONG)rows;
    }
    return TRUE;
}

#define NVX_WIN32_ERROR_INVALID_FUNCTION 1UL
#define NVX_WIN32_ERROR_NOT_SUPPORTED    50UL

/* Remembers that the miniport has no FILL_RECTS so it is not retried. */
static volatile LONG g_NvxFillRectsUnsupported;

/* Mirror a completed GPU fill into the shadow and presented copies. */
static VOID
NvxMirrorFill(PPDEV ppdev, const RECTL *rect, ULONG color)
{
    PULONG shadow=(PULONG)ppdev->ScreenPtr;
    PULONG presented=(PULONG)ppdev->PresentedPixels;
    ULONG pitchPixels=ppdev->ScreenDelta/4;
    LONG y, x;
    for(y=rect->top;y<rect->bottom;y++)
        for(x=rect->left;x<rect->right;x++) {
            shadow[(ULONG)y*pitchPixels+(ULONG)x]=color;
            presented[(ULONG)y*pitchPixels+(ULONG)x]=color;
        }
}

/* Fill several clamped, non-empty rectangles with one color. Rectangles are
   sent to the miniport in a single request when it supports that; otherwise
   (or for one rectangle) each is filled separately. */
static BOOL
NvxGpuFillRects(PPDEV ppdev, const RECTL *rects, ULONG count, ULONG color)
{
    ULONG i, ioStatus, returned=0;

    if(count>1 && count<=NVX_ACCEL_FILL_RECTS_MAX &&
       !g_NvxFillRectsUnsupported &&
       (ULONG64)ppdev->ScreenWidth*4<=ppdev->ScreenDelta) {
        UCHAR storage[FIELD_OFFSET(NVX_ACCEL_FILL_RECTS_PARAMS,Rects)+
                      NVX_ACCEL_FILL_RECTS_MAX*4*sizeof(LONG)];
        PNVX_ACCEL_FILL_RECTS_PARAMS params=(PNVX_ACCEL_FILL_RECTS_PARAMS)storage;
        ULONG bytes=FIELD_OFFSET(NVX_ACCEL_FILL_RECTS_PARAMS,Rects)+
                    count*4*sizeof(LONG);
        params->BaseGpuVa=ppdev->ScreenGpuVaBase;
        params->Color=color;
        params->Pitch=ppdev->ScreenDelta;
        params->Count=count;
        params->Reserved=0;
        for(i=0;i<count;i++) {
            params->Rects[i][0]=rects[i].left;
            params->Rects[i][1]=rects[i].top;
            params->Rects[i][2]=rects[i].right;
            params->Rects[i][3]=rects[i].bottom;
        }
        ioStatus=EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_ACCEL_FILL_RECTS,
                                    params,bytes,NULL,0,&returned);
        if(!ioStatus) {
            for(i=0;i<count;i++) NvxMirrorFill(ppdev,&rects[i],color);
            return TRUE;
        }
        /* Rejected before any pixel was written (validation precedes
           submission), so the individual path below is safe. A failure after
           submission began is repaired by the full upload it triggers. */
        if(ioStatus==NVX_WIN32_ERROR_INVALID_FUNCTION||
           ioStatus==NVX_WIN32_ERROR_NOT_SUPPORTED)
            InterlockedExchange(&g_NvxFillRectsUnsupported,1);
        else {
            ppdev->PresentationValid=FALSE;
            return FALSE;
        }
    }
    for(i=0;i<count;i++)
        if(!NvxGpuFillRect(ppdev,&rects[i],color))
            return FALSE;
    return TRUE;
}

/*
 * GPU-rendered XDDM solid fills (PATCOPY, BLACKNESS, WHITENESS) on the primary bitmap.
 * GDI keeps an authoritative system-memory shadow, while the GPU copy engine
 * writes the corresponding scanout pixels directly. Unsupported operations
 * continue through EngBitBlt and the normal upload path. Rectangular and
 * complex clips are both handled by filling each clip rectangle.
 */
static BOOL
NvxTrySolidFill(PPDEV ppdev, SURFOBJ *pso, CLIPOBJ *pco,
                BRUSHOBJ *pbo, RECTL *prcl, ROP4 rop4)
{
    RECTL bound;
    ULONG color;
    NVX_CLIP_RECTS clipRects;
    RECTL pieces[NVX_ACCEL_FILL_RECTS_MAX];
    ULONG npieces = 0;
    BOOL more;

    if (!ppdev || !pso || !prcl || !ppdev->PresentationValid ||
        !ppdev->ScreenGpuVaBase ||
        ppdev->BitsPerPixel != 32 || pso->dhpdev != (DHPDEV)ppdev ||
        ppdev->RedMask != 0x00FF0000UL ||
        ppdev->GreenMask != 0x0000FF00UL ||
        ppdev->BlueMask != 0x000000FFUL ||
        pso->iType != STYPE_BITMAP || pso->pvBits != ppdev->ScreenPtr ||
        pso->iBitmapFormat != BMF_32BPP || pso->lDelta <= 0 ||
        (ULONG)pso->lDelta != ppdev->ScreenDelta)
        return FALSE;

    /* Accelerated ROPs: PATCOPY (0xF0F0), BLACKNESS (0x0000), WHITENESS (0xFFFF) */
    if (rop4 == 0xF0F0) {
        if (!pbo) return FALSE;
        color = BRUSHOBJ_ulGetBrushColor(pbo);
        if (color == CLR_INVALID) return FALSE;
        /* BRUSHOBJ returns COLORREF (0x00BBGGRR); convert to 32bpp XRGB (0x00RRGGBB). */
        color = NvxColorRefToXrgb(color);
    } else if (rop4 == 0x0000) {
        color = 0x00000000UL; /* BLACKNESS */
    } else if (rop4 == 0xFFFF) {
        color = 0x00FFFFFFUL; /* WHITENESS */
    } else {
        return FALSE;
    }

    bound = *prcl;
    if (bound.left < 0) bound.left = 0;
    if (bound.top < 0) bound.top = 0;
    if (bound.right > (LONG)ppdev->ScreenWidth) bound.right = (LONG)ppdev->ScreenWidth;
    if (bound.bottom > (LONG)ppdev->ScreenHeight) bound.bottom = (LONG)ppdev->ScreenHeight;
    if (pco && pco->iDComplexity != DC_TRIVIAL) {
        if (bound.left < pco->rclBounds.left) bound.left = pco->rclBounds.left;
        if (bound.top < pco->rclBounds.top) bound.top = pco->rclBounds.top;
        if (bound.right > pco->rclBounds.right) bound.right = pco->rclBounds.right;
        if (bound.bottom > pco->rclBounds.bottom) bound.bottom = pco->rclBounds.bottom;
    }
    if (bound.left >= bound.right || bound.top >= bound.bottom)
        return TRUE;

    if (!pco || pco->iDComplexity != DC_COMPLEX) {
        if (!NvxGpuFillRect(ppdev, &bound, color))
            return FALSE;
        ppdev->AccelFills++;
        return TRUE;
    }

    CLIPOBJ_cEnumStart(pco, FALSE, CT_RECTANGLES, CD_ANY, 0);
    do {
        ULONG i;
        more = CLIPOBJ_bEnum(pco, sizeof(clipRects), &clipRects.c);
        if ((ULONG)more == DDI_ERROR)
            return FALSE;
        for (i = 0; i < clipRects.c; i++) {
            RECTL piece = clipRects.arcl[i];
            if (piece.left < bound.left) piece.left = bound.left;
            if (piece.top < bound.top) piece.top = bound.top;
            if (piece.right > bound.right) piece.right = bound.right;
            if (piece.bottom > bound.bottom) piece.bottom = bound.bottom;
            if (piece.left >= piece.right || piece.top >= piece.bottom)
                continue;
            /* A fill with a single clip band per row often yields many
               rectangles; send them to the miniport 64 at a time. */
            pieces[npieces++] = piece;
            if (npieces == NVX_ACCEL_FILL_RECTS_MAX) {
                if (!NvxGpuFillRects(ppdev, pieces, npieces, color))
                    return FALSE;
                npieces = 0;
            }
        }
    } while (more);
    if (npieces && !NvxGpuFillRects(ppdev, pieces, npieces, color))
        return FALSE;
    ppdev->AccelFills++;
    return TRUE;
}

/* A run of changed pixels is split when this many unchanged pixels separate
   two changed ones. GPU-rendered pixels (OpenGL, Nine) exist only in VRAM, so
   they are equal in the shadow and in PresentedPixels. Uploading the unchanged
   gap would overwrite them with stale desktop pixels. */
#define NVX_SPAN_MERGE_GAP 32

static BOOL
NvxClampToScreen(PPDEV ppdev, const RECTL *in, RECTL *out)
{
    *out=*in;
    if(out->left<0) out->left=0;
    if(out->top<0) out->top=0;
    if(out->right>(LONG)ppdev->ScreenWidth) out->right=(LONG)ppdev->ScreenWidth;
    if(out->bottom>(LONG)ppdev->ScreenHeight) out->bottom=(LONG)ppdev->ScreenHeight;
    return out->left<out->right && out->top<out->bottom;
}

/* Interrupt time in 100 ns units from KUSER_SHARED_DATA. NT 4.0's WIN32K.SYS
   has no EngQueryPerformanceCounter (added in Windows 2000), so the display
   DLL must not import it; this layout is the same on NT 4 through XP. */
LONGLONG
NvxNow100ns(VOID)
{
#ifdef _WIN64
    volatile const ULONG *t=(volatile const ULONG *)0xFFFFF78000000008ULL;
#else
    volatile const ULONG *t=(volatile const ULONG *)0xFFDF0008UL;
#endif
    LONG hi1, hi2;
    ULONG lo;
    do {
        hi1=(LONG)t[1];
        lo=t[0];
        hi2=(LONG)t[2];
    } while(hi1!=hi2);
    return ((LONGLONG)hi1<<32)|lo;
}

/* Record a screen area whose VRAM contents may differ from the shadow in a way
   the shadow-vs-presented diff cannot see (OpenGL output). The next upload
   rewrites it from the shadow. */
VOID
NvxMarkRegionDirty(PPDEV ppdev, const RECTL *rc)
{
    RECTL r;
    if(!ppdev||!rc||!NvxClampToScreen(ppdev,rc,&r)) return;
    if(ppdev->GlDirtyCount<8) {
        ppdev->GlDirty[ppdev->GlDirtyCount++]=r;
    } else {
        RECTL *last=&ppdev->GlDirty[7];
        if(r.left<last->left) last->left=r.left;
        if(r.top<last->top) last->top=r.top;
        if(r.right>last->right) last->right=r.right;
        if(r.bottom>last->bottom) last->bottom=r.bottom;
    }
}

/* Find the next run of changed pixels at or after *pStart and before x1.
   Returns FALSE when the rest of the row matches. */
static BOOL
NvxNextDirtyRun(const ULONG *src, const ULONG *old, LONG x1,
                LONG *pStart, LONG *pEnd)
{
    LONG x=*pStart, start, end, gap=0;
    while(x<x1 && src[x]==old[x]) x++;
    if(x>=x1) return FALSE;
    start=x;
    end=x+1;
    for(x=end; x<x1; x++) {
        if(src[x]!=old[x]) {
            end=x+1;
            gap=0;
        } else if(++gap>=NVX_SPAN_MERGE_GAP) {
            break;
        }
    }
    *pStart=start;
    *pEnd=end;
    return TRUE;
}

/* One buffer serves every upload IOCTL: it is large enough for the span
   request (header plus a full payload), which is also the biggest of them. */
static PVOID
NvxEnsureUploadScratch(PPDEV ppdev)
{
    if(!ppdev->UploadScratch)
        ppdev->UploadScratch=EngAllocMem(0,
            FIELD_OFFSET(NVX_SCANOUT_UPLOAD_SPANS,Data)+NVX_SCANOUT_UPLOAD_MAX_BYTES,
            ALLOC_TAG);
    return ppdev->UploadScratch;
}

/* Send bytes [offset, offset+bytes) of the shadow to the screen and record them
   as presented. The range never exceeds NVX_ACCEL_UPLOAD_MAX_BYTES. */
static BOOL
NvxSendShadowBytes(PPDEV ppdev, ULONG kind, ULONG offset, ULONG bytes)
{
    ULONG headerBytes, ulTemp, ioctl;
    PUCHAR data;
    PVOID request=ppdev->UploadScratch;

    if(ppdev->ScreenGpuVaBase) {
        headerBytes=FIELD_OFFSET(NVX_ACCEL_UPLOAD_PARAMS,Data);
        ioctl=IOCTL_NVX_ACCEL_UPLOAD;
    } else {
        headerBytes=offsetof(NVX_SCANOUT_UPLOAD,Data);
        ioctl=IOCTL_NVX_SCANOUT_UPLOAD;
    }
    if(!request) {
        request=NvxEnsureUploadScratch(ppdev);
        if(!request) return FALSE;
    }
    if(ppdev->ScreenGpuVaBase) {
        PNVX_ACCEL_UPLOAD_PARAMS params=(PNVX_ACCEL_UPLOAD_PARAMS)request;
        params->DstGpuVa=ppdev->ScreenGpuVaBase+offset;
        params->Bytes=bytes;
        params->Reserved=kind;
        data=params->Data;
    } else {
        NVX_SCANOUT_UPLOAD *upload=(NVX_SCANOUT_UPLOAD *)request;
        upload->Offset=offset;
        upload->Bytes=bytes;
        upload->Reserved=0;
        data=upload->Data;
    }
    memcpy(data,(PUCHAR)ppdev->ScreenPtr+offset,bytes);
    if(EngDeviceIoControl(ppdev->hDriver,ioctl,request,headerBytes+bytes,
                          NULL,0,&ulTemp))
        return FALSE;
    /* Cache the exact staged snapshot, and only after the transfer completed. */
    memcpy((PUCHAR)ppdev->PresentedPixels+offset,data,bytes);
    return TRUE;
}

/* Set once the miniport reports it has no span upload. */
static volatile LONG g_NvxSpansUnsupported;

/* Send the staged spans with one request. Falls back to one request per span
   on a miniport without IOCTL_NVX_SCANOUT_UPLOAD_SPANS. */
static BOOL
NvxFlushSpans(PPDEV ppdev, ULONG kind)
{
    NVX_SCANOUT_UPLOAD_SPANS *req=(NVX_SCANOUT_UPLOAD_SPANS *)ppdev->UploadScratch;
    ULONG count, i, cursor=0, status, returned=0;
    ULONG offsets[NVX_SCANOUT_UPLOAD_SPANS_MAX], lengths[NVX_SCANOUT_UPLOAD_SPANS_MAX];

    /* With a GPU VA every range goes out through NvxSendShadowBytes, which
       reuses this scratch buffer for its ACCEL_UPLOAD header. The span header
       fields then hold part of a GPU address, not a span count. */
    if(ppdev->ScreenGpuVaBase) return TRUE;
    if(!req||!req->Count) return TRUE;
    count=req->Count;
    status=EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_SCANOUT_UPLOAD_SPANS,req,
        FIELD_OFFSET(NVX_SCANOUT_UPLOAD_SPANS,Data)+req->DataBytes,NULL,0,&returned);
    if(!status) {
        /* Cache the exact staged snapshot, and only after the transfer completed. */
        for(i=0;i<count;i++) {
            memcpy((PUCHAR)ppdev->PresentedPixels+req->Span[i].Offset,
                   req->Data+cursor,req->Span[i].Bytes);
            cursor+=req->Span[i].Bytes;
        }
        req->Count=0; req->DataBytes=0;
        return TRUE;
    }
    for(i=0;i<count;i++) {
        offsets[i]=req->Span[i].Offset;
        lengths[i]=req->Span[i].Bytes;
    }
    req->Count=0; req->DataBytes=0;
    if(status!=NVX_WIN32_ERROR_INVALID_FUNCTION&&status!=NVX_WIN32_ERROR_NOT_SUPPORTED)
        return FALSE;
    InterlockedExchange(&g_NvxSpansUnsupported,1);
    /* Nothing was written; the shadow still holds every span. */
    for(i=0;i<count;i++)
        if(!NvxSendShadowBytes(ppdev,kind,offsets[i],lengths[i]))
            return FALSE;
    return TRUE;
}

/* Queue bytes [offset, offset+bytes) of the shadow for upload. */
static BOOL
NvxQueueSpan(PPDEV ppdev, ULONG kind, ULONG offset, ULONG bytes)
{
    NVX_SCANOUT_UPLOAD_SPANS *req;

    if(ppdev->ScreenGpuVaBase||g_NvxSpansUnsupported)
        return NvxSendShadowBytes(ppdev,kind,offset,bytes);
    req=(NVX_SCANOUT_UPLOAD_SPANS *)NvxEnsureUploadScratch(ppdev);
    if(!req) return FALSE;
    if(req->Count==NVX_SCANOUT_UPLOAD_SPANS_MAX||
       req->DataBytes+bytes>NVX_SCANOUT_UPLOAD_MAX_BYTES) {
        if(!NvxFlushSpans(ppdev,kind)) return FALSE;
        if(g_NvxSpansUnsupported)
            return NvxSendShadowBytes(ppdev,kind,offset,bytes);
    }
    req->Span[req->Count].Offset=offset;
    req->Span[req->Count].Bytes=bytes;
    memcpy(req->Data+req->DataBytes,(PUCHAR)ppdev->ScreenPtr+offset,bytes);
    req->Count++;
    req->DataBytes+=bytes;
    return TRUE;
}

/* Clamp a drawn rectangle to the clip's bounds so that callers can pass a
   conservative bounding box. */
BOOL
NvxUploadDrawnRect(SURFOBJ *pso, CLIPOBJ *pco, const RECTL *bounds, ULONG kind)
{
    PPDEV ppdev;
    RECTL r;

    if(!pso||!pso->dhpdev||!bounds) return TRUE;
    ppdev=(PPDEV)pso->dhpdev;
    if(pso->pvBits!=ppdev->ScreenPtr) return TRUE;
    r=*bounds;
    if(pco && pco->iDComplexity!=DC_TRIVIAL) {
        if(r.left<pco->rclBounds.left) r.left=pco->rclBounds.left;
        if(r.top<pco->rclBounds.top) r.top=pco->rclBounds.top;
        if(r.right>pco->rclBounds.right) r.right=pco->rclBounds.right;
        if(r.bottom>pco->rclBounds.bottom) r.bottom=pco->rclBounds.bottom;
    }
    if(r.left>=r.right||r.top>=r.bottom) return TRUE;
    /* The pixels are already in the shadow; a failed transfer leaves
       PresentationValid FALSE so the next call refreshes the whole screen. */
    (void)NvxUploadSurfaceRect(ppdev,pso,&r,kind);
    return TRUE;
}

/* Upload software-rendered primary-surface pixels inside *prcl (the whole
   screen when NULL). Only pixels that differ from the last presented copy are
   sent, in runs, so GPU-rendered pixels elsewhere on the same scanlines are
   not overwritten. After an invalidation (PresentationValid == FALSE) the
   whole screen is refreshed once. */
BOOL
NvxUploadSurfaceRect(PPDEV ppdev, SURFOBJ *pso, RECTL *prcl, ULONG kind)
{
    RECTL r;
    LONG y;
    ULONG lineBytes, batchRows, rows, bpp;
    LONG elL, elR;
    BOOL full, success=TRUE;
    BOOL haveFirst=FALSE;
    ULONG firstOffset=0, firstBytes=0;
    /* GDI's primary bitmap already points at the mapped linear framebuffer. */
    if(!ppdev||!pso||!prcl||pso->dhpdev!=(DHPDEV)ppdev||
       pso->iType!=STYPE_BITMAP||!pso->pvBits||pso->pvBits!=ppdev->ScreenPtr||
       pso->lDelta<=0||(ULONG)pso->lDelta!=ppdev->ScreenDelta)
        return FALSE;

    /* Drawing to the RM-backed BAR1 mapping is already a scanout update. */
    if (ppdev->DirectFramebuffer) {
        /* Verify one span after GDI has drawn it. The miniport reads the same
           RM-backed BAR1 surface through its kernel mapping, independently
           checking that GDI's framebuffer address and the active scanout
           allocation alias the same bytes. */
        if (!ppdev->ScanoutReadbackChecked && pso->iBitmapFormat==BMF_32BPP &&
            ppdev->BitsPerPixel==32 && ppdev->ScreenWidth &&
            ppdev->ScreenHeight && ppdev->ScreenDelta>=ppdev->ScreenWidth*4U) {
            RECTL sample=*prcl;
            NVX_SCANOUT_READBACK check;
            ULONG returned=0, hash=2166136261UL, i;
            ULONG x, y, bytes;
            PUCHAR span;
            ULONG status;
            BOOL modified=FALSE;

            if(sample.left<0) sample.left=0;
            if(sample.top<0) sample.top=0;
            if(sample.right>(LONG)ppdev->ScreenWidth)
                sample.right=(LONG)ppdev->ScreenWidth;
            if(sample.bottom>(LONG)ppdev->ScreenHeight)
                sample.bottom=(LONG)ppdev->ScreenHeight;
            if(sample.left<sample.right && sample.top<sample.bottom) {
                x=(ULONG)sample.left;
                y=(ULONG)sample.top;
                bytes=((ULONG)(sample.right-sample.left))*4U;
                if(bytes>4096U) bytes=4096U;
                span=(PUCHAR)pso->pvBits+y*ppdev->ScreenDelta+x*4U;
                for(i=0;i<bytes;i++) {
                    if(span[i]) modified=TRUE;
                    hash^=span[i];
                    hash*=16777619UL;
                }
                /* Early desktop paints commonly touch only empty/black
                   areas. Keep waiting until GDI has written a nonzero sample
                   so this compares the live user/kernel views after a real
                   drawing operation instead of validating untouched memory. */
                if(modified) {
                    check.Offset=(uint64_t)y*ppdev->ScreenDelta+
                                 (uint64_t)x*4U;
                    check.Bytes=bytes;
                    check.ExpectedHash=hash;
                    check.ActualHash=0;
                    check.Reserved=0;
                    ppdev->ScanoutReadbackChecked=TRUE;
                    status=EngDeviceIoControl(ppdev->hDriver,
                        IOCTL_NVX_SCANOUT_READBACK,&check,sizeof(check),
                        &check,sizeof(check),&returned);
                    NvxDispLogEvent(0x104,status,check.ExpectedHash,
                                    check.ActualHash);
                    NvxDispFlushMiniportLog(ppdev->hDriver);
                }
            }
        }
        return TRUE;
    }

    /* The span copy is byte based, so 16 bpp (R5G6B5) uploads like 32 bpp. */
    if(!((pso->iBitmapFormat==BMF_32BPP&&ppdev->BitsPerPixel==32)||
         (pso->iBitmapFormat==BMF_16BPP&&ppdev->BitsPerPixel==16)))
        return FALSE;
    bpp=ppdev->BitsPerPixel>>3;
    lineBytes=ppdev->ScreenDelta;
    if(!lineBytes||lineBytes>NVX_ACCEL_UPLOAD_MAX_BYTES||
       !ppdev->PresentedPixels||!ppdev->hDriver)
        return FALSE;
    /* Without a GSP copy VA, rows are presented through the RM-backed BAR1
       mapping with CPU copies; the mapped framebuffer must exist. */
    if(!ppdev->ScreenGpuVaBase && !ppdev->MappedFramebuffer)
        return FALSE;

    full=!ppdev->PresentationValid;
    if(full||!prcl) {
        r.left=0; r.top=0;
        r.right=(LONG)ppdev->ScreenWidth; r.bottom=(LONG)ppdev->ScreenHeight;
        if(r.left>=r.right||r.top>=r.bottom) return TRUE;
    } else if(!NvxClampToScreen(ppdev,prcl,&r)) {
        return TRUE;
    }

    /* Areas GPU-rendered pixels may still occupy (a destroyed or moved GL
       window): make the presented copy disagree with the shadow there so the
       diff below rewrites them, and cover them in this upload. */
    if(full) {
        ppdev->GlDirtyCount=0;
        ppdev->GlSwapValid=FALSE;
        ppdev->GlTouched=FALSE;
    } else {
        /* A GL window that stopped swapping and is now being painted over by
           GDI has most likely been closed or covered: its VRAM pixels must be
           replaced from the shadow. (A GL window that is merely idle is left
           alone unless GDI touches it.) */
        if(ppdev->GlSwapValid) {
            const RECTL *g=&ppdev->GlSwapRect;
            LONGLONG now=NvxNow100ns();
            BOOL idle=(now-ppdev->GlSwapTime)>NVX_GL_IDLE_100NS;
            if(r.left<g->right&&r.right>g->left&&r.top<g->bottom&&r.bottom>g->top) {
                if(idle) {
                    NvxMarkRegionDirty(ppdev,g);
                    ppdev->GlSwapValid=FALSE;
                } else {
                    /* Painted over while GL was still swapping: the window may
                       just have been destroyed (repaint is immediate), so
                       re-check once it has been quiet. */
                    ppdev->GlTouched=TRUE;
                }
            } else if(idle&&ppdev->GlTouched) {
                NvxMarkRegionDirty(ppdev,g);
                ppdev->GlSwapValid=FALSE;
                ppdev->GlTouched=FALSE;
            }
        }
    }
    if(!full&&ppdev->GlDirtyCount) {
        ULONG i;
        for(i=0;i<ppdev->GlDirtyCount;i++) {
            const RECTL *d=&ppdev->GlDirty[i];
            LONG gy, gx;
            LONG gl=(LONG)(((ULONG)d->left*bpp)>>2);
            LONG gr=(LONG)((((ULONG)d->right*bpp)+3U)>>2);
            for(gy=d->top;gy<d->bottom;gy++) {
                const ULONG *s=(const ULONG *)((PUCHAR)pso->pvBits+(ULONG)gy*lineBytes);
                ULONG *o=(ULONG *)((PUCHAR)ppdev->PresentedPixels+(ULONG)gy*lineBytes);
                for(gx=gl;gx<gr;gx++) o[gx]=~s[gx];
            }
            if(d->left<r.left) r.left=d->left;
            if(d->top<r.top) r.top=d->top;
            if(d->right>r.right) r.right=d->right;
            if(d->bottom>r.bottom) r.bottom=d->bottom;
        }
        ppdev->GlDirtyCount=0;
    }

    /* Rows can only be coalesced when they are adjacent in memory, and only
       a whole-screen refresh may send unchanged pixels along with them. */
    batchRows=(full && r.left==0 && r.right==(LONG)ppdev->ScreenWidth &&
               lineBytes==ppdev->ScreenWidth*bpp)
        ?NVX_ACCEL_UPLOAD_MAX_BYTES/lineBytes:1;
    if(!batchRows) batchRows=1;
    /* Dirty tracking and spans work in 32-bit units (one pixel at 32 bpp,
       two at 16 bpp). */
    elL=(LONG)(((ULONG)r.left*bpp)>>2);
    elR=(LONG)((((ULONG)r.right*bpp)+3U)>>2);

    {
        NVX_SCANOUT_UPLOAD_SPANS *req=
            (NVX_SCANOUT_UPLOAD_SPANS *)NvxEnsureUploadScratch(ppdev);
        if(!req) return FALSE;
        req->Count=0;
        req->DataBytes=0;
    }
    for(y=r.top; y<r.bottom && success;) {
        const ULONG *src=(const ULONG *)((PUCHAR)pso->pvBits+(ULONG)y*lineBytes);
        const ULONG *old=(const ULONG *)((PUCHAR)ppdev->PresentedPixels+(ULONG)y*lineBytes);
        ULONG offset=(ULONG)y*lineBytes;

        if(batchRows>1) {
            rows=(ULONG)(r.bottom-y);
            if(rows>batchRows) rows=batchRows;
            if(!haveFirst) {
                haveFirst=TRUE; firstOffset=offset; firstBytes=lineBytes;
            }
            success=NvxQueueSpan(ppdev,kind,offset,rows*lineBytes);
            y+=(LONG)rows;
            continue;
        }
        if(full) {
            if(!haveFirst) {
                haveFirst=TRUE;
                firstOffset=offset+(ULONG)elL*4U;
                firstBytes=(ULONG)(elR-elL)*4U;
            }
            success=NvxQueueSpan(ppdev,kind,offset+(ULONG)elL*4U,
                                 (ULONG)(elR-elL)*4U);
        } else {
            LONG x=elL, runStart, runEnd;
            while(success && x<elR &&
                  (runStart=x, NvxNextDirtyRun(src,old,elR,&runStart,&runEnd))) {
                ULONG spanOffset=offset+(ULONG)runStart*4U;
                if(!haveFirst) {
                    haveFirst=TRUE; firstOffset=spanOffset;
                    firstBytes=(ULONG)(runEnd-runStart)*4U;
                }
                success=NvxQueueSpan(ppdev,kind,spanOffset,
                                     (ULONG)(runEnd-runStart)*4U);
                x=runEnd;
            }
        }
        y++;
    }
    if(success) success=NvxFlushSpans(ppdev,kind);
    __sync_synchronize();
    if(!success) {
        ppdev->PresentationValid=FALSE;
        return FALSE;
    }
    if(full) ppdev->PresentationValid=TRUE;

    /* One-time check that the uploaded bytes landed in the RM scanout. */
    if(!ppdev->ScreenGpuVaBase && !ppdev->ScanoutReadbackChecked && haveFirst) {
        NVX_SCANOUT_READBACK check;
        ULONG returned=0, hash=2166136261UL, i;
        ULONG bytes=(firstBytes<4096U)?firstBytes:4096U;
        PUCHAR span=(PUCHAR)pso->pvBits+firstOffset;
        BOOL nonzero=FALSE;
        for(i=0;i<bytes;i++) {
            if(span[i]) nonzero=TRUE;
            hash^=span[i];
            hash*=16777619UL;
        }
        if(nonzero) {
            check.Offset=firstOffset;
            check.Bytes=bytes;
            check.ExpectedHash=hash;
            check.ActualHash=0;
            check.Reserved=0;
            ppdev->ScanoutReadbackChecked=TRUE;
            {
                ULONG status=EngDeviceIoControl(ppdev->hDriver,
                    IOCTL_NVX_SCANOUT_READBACK,&check,sizeof(check),
                    &check,sizeof(check),&returned);
                NvxDispLogEvent(0x104,status,check.ExpectedHash,
                                check.ActualHash);
            }
            NvxDispFlushMiniportLog(ppdev->hDriver);
        }
    }
    return TRUE;
}

/* Overlap-safe byte move (no CRT is linked into the display driver). */
static VOID
NvxMoveBytes(PVOID dst, const VOID *src, ULONG bytes)
{
    PUCHAR d=(PUCHAR)dst;
    const UCHAR *s=(const UCHAR *)src;
    if(d<=s) {
        while(bytes--) *d++=*s++;
    } else {
        d+=bytes; s+=bytes;
        while(bytes--) *--d=*--s;
    }
}

/* Copy one clamped screen rectangle inside the primary surface. The shadow is
   always updated in software through a snapshot, so overlapping source and
   destination are exact. The pixels reach the screen through one pitched CE
   copy when it is worthwhile; otherwise the caller uploads the destination. */
static BOOL
NvxCopyScreenRect(PPDEV ppdev, ULONG srcX, ULONG srcY, ULONG dstX, ULONG dstY,
                  ULONG width, ULONG height)
{
    NVX_ACCEL_COPY_PARAMS params;
    ULONG rowBytes=width*4, ulTemp, row, scratchBytes=rowBytes*height;
    ULONG pitchPixels=ppdev->ScreenDelta/4;
    ULONG64 srcOffset=(ULONG64)srcY*ppdev->ScreenDelta+(ULONG64)srcX*4;
    ULONG64 dstOffset=(ULONG64)dstY*ppdev->ScreenDelta+(ULONG64)dstX*4;
    ULONG64 span=(ULONG64)(height-1)*ppdev->ScreenDelta+rowBytes;
    PULONG shadow=(PULONG)ppdev->ScreenPtr;
    PULONG presented=(PULONG)ppdev->PresentedPixels;
    BOOL useCe;

    if(ppdev->CopyScratchBytes<scratchBytes) {
        if(ppdev->CopyScratch) EngFreeMem(ppdev->CopyScratch);
        ppdev->CopyScratch=EngAllocMem(0,scratchBytes,ALLOC_TAG);
        ppdev->CopyScratchBytes=ppdev->CopyScratch?scratchBytes:0;
    }
    if(!ppdev->CopyScratch) {
        /* No snapshot memory: copy rows in the safe direction and let the
           next full-screen refresh present them. */
        for(row=0;row<height;row++) {
            ULONG r=(dstY>srcY)?height-1-row:row;
            NvxMoveBytes(shadow+(dstY+r)*pitchPixels+dstX,
                         shadow+(srcY+r)*pitchPixels+srcX,rowBytes);
        }
        ppdev->PresentationValid=FALSE;
        return FALSE;
    }
    for(row=0;row<height;row++)
        memcpy((PUCHAR)ppdev->CopyScratch+row*rowBytes,
               shadow+(srcY+row)*pitchPixels+srcX,rowBytes);
    for(row=0;row<height;row++)
        memcpy(shadow+(dstY+row)*pitchPixels+dstX,
               (PUCHAR)ppdev->CopyScratch+row*rowBytes,rowBytes);

    /* An IOCTL costs more than moving a few hundred pixels. */
    useCe=(ULONG64)rowBytes*height>=1024 && span<=0x01000000ULL &&
          srcOffset<0x7FFFFFFFULL && dstOffset<0x7FFFFFFFULL;
    if(!useCe)
        return FALSE;
    params.SrcGpuVa=ppdev->ScreenGpuVaBase+srcOffset;
    params.DstGpuVa=ppdev->ScreenGpuVaBase+dstOffset;
    params.BytesPerLine=rowBytes;
    params.SrcPitch=ppdev->ScreenDelta;
    params.DstPitch=ppdev->ScreenDelta;
    params.LineCount=height;
    /* The miniport resolves overlapping rectangles with a scratch memmove. */
    if(EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_ACCEL_COPY,
                          &params,sizeof(params),NULL,0,&ulTemp)) {
        /* An incomplete or failed CE transfer is repaired by a full upload. */
        ppdev->PresentationValid=FALSE;
        return FALSE;
    }
    for(row=0;row<height;row++)
        memcpy(presented+(dstY+row)*pitchPixels+dstX,
               (PUCHAR)ppdev->CopyScratch+row*rowBytes,rowBytes);
    ppdev->AccelCopies++;
    return TRUE;
}

/*
 * DrvCopyBits:
 * Screen-to-screen bitmap copy acceleration.
 */
BOOL APIENTRY
DrvCopyBits(
    SURFOBJ *psoDest,
    SURFOBJ *psoSrc,
    CLIPOBJ *pco,
    XLATEOBJ *pxlo,
    RECTL *prclDest,
    POINTL *pptlSrc)
{
    PPDEV ppdev;
    BOOL result;

    ppdev = (PPDEV)(psoDest ? psoDest->dhpdev : NULL);

    /* PatBlt can be rasterized by GDI into a temporary bitmap and reach the
       display surface as CopyBits. Record a bounded sample of that route; the
       direct RM framebuffer path otherwise returns success without an upload
       operation that would identify where the pixels came from. */
    if (psoDest && psoSrc && prclDest && pptlSrc) {
        LONG traceIndex=(LONG)InterlockedIncrement(&g_NvxCopyBitsTraceCount);
        if (traceIndex<=64) {
            ULONG dstInfo=(ULONG)(psoDest->iType&0xff) |
                ((ULONG)(psoDest->iBitmapFormat&0xff)<<8) |
                ((ULONG)(psoDest->pvBits!=NULL)<<16) |
                ((ULONG)(ppdev && psoDest->pvBits==ppdev->ScreenPtr)<<17);
            ULONG srcInfo=(ULONG)(psoSrc->iType&0xff) |
                ((ULONG)(psoSrc->iBitmapFormat&0xff)<<8) |
                ((ULONG)(psoSrc->pvBits!=NULL)<<16);
            ULONG dimensions=((ULONG)(prclDest->right-prclDest->left)&0xffffUL) |
                (((ULONG)(prclDest->bottom-prclDest->top)&0xffffUL)<<16);
            ULONG srcPixel=0xffffffffUL;
            if (psoSrc->pvBits && psoSrc->iBitmapFormat==BMF_32BPP &&
                psoSrc->lDelta>0 && pptlSrc->x>=0 && pptlSrc->y>=0 &&
                pptlSrc->x<psoSrc->sizlBitmap.cx &&
                pptlSrc->y<psoSrc->sizlBitmap.cy) {
                memcpy(&srcPixel,(PUCHAR)psoSrc->pvBits+
                    (ULONG)pptlSrc->y*(ULONG)psoSrc->lDelta+
                    (ULONG)pptlSrc->x*4U,sizeof(srcPixel));
            }
            NvxDispLogEvent(0x110,(ULONG)traceIndex,dstInfo,dimensions);
            NvxDispLogEvent(0x111,srcInfo,srcPixel,
                ((ULONG)pptlSrc->x&0xffffUL) |
                (((ULONG)pptlSrc->y&0xffffUL)<<16));
            if (ppdev) NvxDispFlushMiniportLog(ppdev->hDriver);
        }
    }

    /* Accelerate same-primary-surface copies when the surface is already
       coherent. Overlapping rectangles, small rectangles and complex clips are
       all handled; anything unsupported stays on the GDI path. */
    if (ppdev && ppdev->ScreenGpuVaBase && psoDest && psoSrc && prclDest && pptlSrc &&
        ppdev->PresentationValid && ppdev->BitsPerPixel == 32 &&
        psoDest->dhpdev == (DHPDEV)ppdev && psoSrc->dhpdev == (DHPDEV)ppdev &&
        psoDest->iType == STYPE_BITMAP && psoSrc->iType == STYPE_BITMAP &&
        psoDest->pvBits == ppdev->ScreenPtr && psoSrc->pvBits == ppdev->ScreenPtr &&
        psoDest->iBitmapFormat == BMF_32BPP && psoSrc->iBitmapFormat == BMF_32BPP &&
        psoDest->lDelta > 0 && psoSrc->lDelta > 0 &&
        (ULONG)psoDest->lDelta == ppdev->ScreenDelta &&
        (ULONG)psoSrc->lDelta == ppdev->ScreenDelta &&
        (!pxlo || (pxlo->flXlate & XO_TRIVIAL)) &&
        prclDest->right > prclDest->left && prclDest->bottom > prclDest->top) {

        RECTL bound = *prclDest;
        LONG offX, offY;
        BOOL boundsOk;

        if (pco && pco->iDComplexity != DC_TRIVIAL) {
            if (bound.left < pco->rclBounds.left) bound.left = pco->rclBounds.left;
            if (bound.top < pco->rclBounds.top) bound.top = pco->rclBounds.top;
            if (bound.right > pco->rclBounds.right) bound.right = pco->rclBounds.right;
            if (bound.bottom > pco->rclBounds.bottom) bound.bottom = pco->rclBounds.bottom;
        }
        if (bound.left < 0) bound.left = 0;
        if (bound.top < 0) bound.top = 0;
        if (bound.right > (LONG)ppdev->ScreenWidth) bound.right = (LONG)ppdev->ScreenWidth;
        if (bound.bottom > (LONG)ppdev->ScreenHeight) bound.bottom = (LONG)ppdev->ScreenHeight;
        if (bound.left >= bound.right || bound.top >= bound.bottom)
            return TRUE;

        /* Destination (x, y) reads source (x + offX, y + offY). The whole
           clamped destination must map to an on-screen source. */
        offX = pptlSrc->x - prclDest->left;
        offY = pptlSrc->y - prclDest->top;
        boundsOk = bound.left + offX >= 0 && bound.top + offY >= 0 &&
            bound.right + offX <= (LONG)ppdev->ScreenWidth &&
            bound.bottom + offY <= (LONG)ppdev->ScreenHeight;

        if (boundsOk) {
            NVX_CLIP_RECTS clipRects;
            RECTL pending = {0, 0, 0, 0};
            BOOL havePending = FALSE, more = FALSE, failed = FALSE;
            ULONG dir = CD_ANY;

            if (pco && pco->iDComplexity == DC_COMPLEX) {
                /* Visit rectangles so that a rectangle is copied before a
                   later rectangle overwrites its source. */
                if (pptlSrc->y >= prclDest->top)
                    dir = (pptlSrc->x >= prclDest->left) ? CD_RIGHTDOWN : CD_LEFTDOWN;
                else
                    dir = (pptlSrc->x >= prclDest->left) ? CD_RIGHTUP : CD_LEFTUP;
                CLIPOBJ_cEnumStart(pco, FALSE, CT_RECTANGLES, dir, 0);
            } else {
                clipRects.c = 1;
                clipRects.arcl[0] = bound;
            }
            do {
                ULONG i;
                if (pco && pco->iDComplexity == DC_COMPLEX) {
                    more = CLIPOBJ_bEnum(pco, sizeof(clipRects), &clipRects.c);
                    if ((ULONG)more == DDI_ERROR) { failed = TRUE; break; }
                } else {
                    more = FALSE;
                }
                for (i = 0; i < clipRects.c; i++) {
                    RECTL d = clipRects.arcl[i];
                    if (d.left < bound.left) d.left = bound.left;
                    if (d.top < bound.top) d.top = bound.top;
                    if (d.right > bound.right) d.right = bound.right;
                    if (d.bottom > bound.bottom) d.bottom = bound.bottom;
                    if (d.left >= d.right || d.top >= d.bottom)
                        continue;
                    if (!NvxCopyScreenRect(ppdev, (ULONG)(d.left + offX),
                            (ULONG)(d.top + offY), (ULONG)d.left, (ULONG)d.top,
                            (ULONG)(d.right - d.left), (ULONG)(d.bottom - d.top))) {
                        /* Shadow is updated; the screen is not. Upload it. */
                        if (!havePending) { pending = d; havePending = TRUE; }
                        else {
                            if (d.left < pending.left) pending.left = d.left;
                            if (d.top < pending.top) pending.top = d.top;
                            if (d.right > pending.right) pending.right = d.right;
                            if (d.bottom > pending.bottom) pending.bottom = d.bottom;
                        }
                    }
                }
            } while (more);
            if (!failed) {
                if (havePending)
                    (void)NvxUploadSurfaceRect(ppdev, psoDest, &pending,
                                               NVX_UPLOAD_KIND_COPYBITS);
                return TRUE;
            }
            /* The enumeration failed part way: GDI repeats the whole copy
               and the full-screen refresh repairs the screen. */
            ppdev->PresentationValid = FALSE;
        }
    }

    result = EngCopyBits(psoDest,psoSrc,pco,pxlo,prclDest,pptlSrc);
    if (result && psoDest && psoDest->dhpdev)
        return NvxUploadSurfaceRect((PPDEV)psoDest->dhpdev,psoDest,prclDest,
                                    NVX_UPLOAD_KIND_COPYBITS);
    return result;
}

/*
 * DrvBitBlt:
 * General bit-block transfer, supporting accelerated fills (PATCOPY, BLACKNESS, WHITENESS)
 * and screen-to-screen copies (SRCCOPY).
 */
BOOL APIENTRY
DrvBitBlt(
    SURFOBJ *psoTrg,
    SURFOBJ *psoSrc,
    SURFOBJ *psoMask,
    CLIPOBJ *pco,
    XLATEOBJ *pxlo,
    RECTL *prclTrg,
    POINTL *pptlSrc,
    POINTL *pptlMask,
    BRUSHOBJ *pbo,
    POINTL *pptlBrush,
    ROP4 rop4)
{
    PPDEV ppdev = (PPDEV)(psoTrg ? psoTrg->dhpdev : NULL);
    BOOL blueProbe;
    BOOL bltResult;
    ULONG brushColor=0xffffffffUL;
    ULONG traceIndex;
    (void)pptlMask;
    (void)pptlBrush;

    blueProbe = psoTrg && pbo && rop4 == 0xF0F0 &&
        BRUSHOBJ_ulGetBrushColor(pbo) == 0x00C06020UL;
    if (pbo)
        brushColor=BRUSHOBJ_ulGetBrushColor(pbo);

    if (psoTrg && pbo && prclTrg) {
        ULONG traceIndex=(ULONG)InterlockedIncrement(&g_NvxBitBltTraceCount);
        if (traceIndex<=128) {
            ULONG targetInfo=(ULONG)(psoTrg->iType&0xff) |
                ((ULONG)(psoTrg->iBitmapFormat&0xff)<<8) |
                ((ULONG)(psoTrg->pvBits!=NULL)<<16) |
                ((ULONG)(ppdev && psoTrg->pvBits==ppdev->ScreenPtr)<<17);
            ULONG dimensions=((ULONG)(prclTrg->right-prclTrg->left)&0xffffUL) |
                (((ULONG)(prclTrg->bottom-prclTrg->top)&0xffffUL)<<16);
            NvxDispLogEvent(0x113,traceIndex,brushColor,rop4);
            NvxDispLogEvent(0x114,targetInfo,dimensions,
                ((ULONG)prclTrg->left&0xffffUL) |
                (((ULONG)prclTrg->top&0xffffUL)<<16));
            if (ppdev) NvxDispFlushMiniportLog(ppdev->hDriver);
        }
    }

    /* Trace the fill color regardless of the ROP or whether GDI supplied a
       driver PDEV. PatBlt can be routed through a different engine operation
       than expected, which the narrower ROP-specific probe cannot reveal. */
    if (psoTrg && pbo && brushColor==0x00C06020UL &&
        InterlockedCompareExchange(&g_NvxBlueBrushBitBltTrace,1,0)==0) {
        NvxDispLogEvent(0x10A,
            (ULONG)(ULONG_PTR)psoTrg->dhpdev,
            (ULONG)(psoTrg->iType & 0xff) |
                ((ULONG)(psoTrg->iBitmapFormat & 0xff)<<8) |
                ((ULONG)(psoTrg->pvBits!=NULL)<<16),
            rop4);
        NvxDispLogEvent(0x10B,brushColor,
            prclTrg ? (((ULONG)(prclTrg->right-prclTrg->left)&0xffffUL) |
                       (((ULONG)(prclTrg->bottom-prclTrg->top)&0xffffUL)<<16)) : 0,
            (ppdev && psoTrg->pvBits==ppdev->ScreenPtr) ? 1UL : 0UL);
        if (ppdev) NvxDispFlushMiniportLog(ppdev->hDriver);
    }

    /* Log an unexpected large solid fill even if Windows exposes the brush
       using a different COLORREF encoding or ROP than the test expects. */
    if (psoTrg && pbo && prclTrg &&
        (ULONG64)(prclTrg->right-prclTrg->left) *
        (ULONG64)(prclTrg->bottom-prclTrg->top) >= 640ULL*480ULL &&
        brushColor!=0x00984E00UL && brushColor!=0x00A56E3AUL &&
        InterlockedCompareExchange(&g_NvxNonBackgroundFillTrace,1,0)==0) {
        NvxDispLogEvent(0x10C,brushColor,rop4,
            (ULONG)(ULONG_PTR)psoTrg->dhpdev);
        NvxDispLogEvent(0x10D,
            (ULONG)(psoTrg->iType & 0xff) |
                ((ULONG)(psoTrg->iBitmapFormat & 0xff)<<8) |
                ((ULONG)(psoTrg->pvBits!=NULL)<<16),
            (ppdev && psoTrg->pvBits==ppdev->ScreenPtr) ? 1UL : 0UL,
            (((ULONG)(prclTrg->right-prclTrg->left)&0xffffUL) |
             (((ULONG)(prclTrg->bottom-prclTrg->top)&0xffffUL)<<16)));
        if (ppdev) NvxDispFlushMiniportLog(ppdev->hDriver);
    }

    if (ppdev && psoTrg && prclTrg &&
        (ULONG64)(prclTrg->right-prclTrg->left) *
        (ULONG64)(prclTrg->bottom-prclTrg->top) >=
        (ULONG64)ppdev->ScreenWidth*ppdev->ScreenHeight/2) {
        traceIndex=(ULONG)InterlockedIncrement(&g_NvxLargeBitBltTraceCount);
        if (traceIndex<=16) {
            NvxDispLogEvent(0x109,rop4,brushColor,
                (ppdev->DirectFramebuffer ? 1UL : 0UL) |
                ((psoSrc ? 1UL : 0UL)<<1) |
                ((psoMask ? 1UL : 0UL)<<2) |
                ((pxlo ? 1UL : 0UL)<<3));
            NvxDispFlushMiniportLog(ppdev->hDriver);
        }
    }

    /* One-shot bring-up probe for GDI solid fills. Record the actual target
       surface contract rather than assuming pvBits matches our DHPDEV. */
    if (ppdev && psoTrg && pbo && rop4 == 0xF0F0 &&
        InterlockedCompareExchange(&g_NvxBluePatBltTrace,1,0)==0) {
        NvxDispLogEvent(0x105,ppdev->DirectFramebuffer,
            (ULONG)(psoTrg->iType & 0xff) |
            ((ULONG)(psoTrg->iBitmapFormat & 0xff)<<8) |
            ((ULONG)(psoTrg->pvBits==ppdev->ScreenPtr)<<16),
            BRUSHOBJ_ulGetBrushColor(pbo));
        if (ppdev) NvxDispFlushMiniportLog(ppdev->hDriver);
    }
    if (blueProbe) {
        NvxDispLogEvent(0x106,ppdev ? ppdev->DirectFramebuffer : 0,
            (ULONG)(psoTrg->iType & 0xff) |
            ((ULONG)(psoTrg->iBitmapFormat & 0xff)<<8) |
            ((ULONG)(ppdev && psoTrg->pvBits==ppdev->ScreenPtr)<<16),
            prclTrg ? (((ULONG)(prclTrg->right-prclTrg->left)&0xffffUL) |
                       (((ULONG)(prclTrg->bottom-prclTrg->top)&0xffffUL)<<16)) : 0);
        if (ppdev) NvxDispFlushMiniportLog(ppdev->hDriver);
    }

    /* Accelerated solid fills: PATCOPY (0xF0F0), BLACKNESS (0x0000), WHITENESS (0xFFFF) */
    if (!psoSrc && !psoMask && !pxlo &&
        NvxTrySolidFill(ppdev, psoTrg, pco, pbo, prclTrg, rop4))
        return TRUE;

    /* Accelerated screen-to-screen blits: SRCCOPY (0xCCCC / 0xCCAA) */
    if (ppdev && psoSrc && !psoMask && (!pxlo || (pxlo->flXlate & XO_TRIVIAL)) &&
        (rop4 == 0xCCCC || rop4 == 0xCCAA) &&
        psoSrc->pvBits == ppdev->ScreenPtr && psoTrg && psoTrg->pvBits == ppdev->ScreenPtr) {
        if (DrvCopyBits(psoTrg, psoSrc, pco, pxlo, prclTrg, pptlSrc))
            return TRUE;
    }

    bltResult=EngBitBlt(psoTrg,psoSrc,psoMask,pco,pxlo,prclTrg,pptlSrc,
                        pptlMask,pbo,pptlBrush,rop4);
    if (blueProbe) {
        NvxDispLogEvent(0x107,bltResult,
            ppdev ? ppdev->DirectFramebuffer : 0,
            prclTrg ? (((ULONG)(prclTrg->right-prclTrg->left)&0xffffUL) |
                       (((ULONG)(prclTrg->bottom-prclTrg->top)&0xffffUL)<<16)) : 0);
        if (ppdev) NvxDispFlushMiniportLog(ppdev->hDriver);
    }
    if(bltResult && psoTrg && psoTrg->dhpdev) {
        BOOL uploadResult=NvxUploadSurfaceRect((PPDEV)psoTrg->dhpdev,psoTrg,
            prclTrg,NVX_UPLOAD_KIND_BITBLT);
        if (blueProbe) {
            NvxDispLogEvent(0x108,uploadResult,
                ppdev ? ppdev->DirectFramebuffer : 0,
                ppdev ? ppdev->ScanoutReadbackChecked : 0);
            if (ppdev) NvxDispFlushMiniportLog(ppdev->hDriver);
        }
        return uploadResult;
    }
    return bltResult;
}
