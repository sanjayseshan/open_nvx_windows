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

/*
 * GPU-rendered XDDM solid fills (PATCOPY, BLACKNESS, WHITENESS) on the primary bitmap.
 * GDI keeps an authoritative system-memory shadow, while the GPU copy engine
 * writes the corresponding scanout pixels directly. Unsupported operations
 * continue through EngBitBlt and the normal upload path.
 */
static BOOL
NvxTrySolidFill(PPDEV ppdev, SURFOBJ *pso, CLIPOBJ *pco,
                BRUSHOBJ *pbo, RECTL *prcl, ROP4 rop4)
{
    NVX_ACCEL_FILL_PARAMS params;
    RECTL rect;
    ULONG color, ulTemp, rowBytes, rowsPerBatch, rows, batchBytes;
    LONG y, x;
    PULONG shadow, presented;

    if (!ppdev || !pso || !prcl || !ppdev->PresentationValid ||
        !ppdev->ScreenGpuVaBase ||
        ppdev->BitsPerPixel != 32 || pso->dhpdev != (DHPDEV)ppdev ||
        ppdev->RedMask != 0x00FF0000UL ||
        ppdev->GreenMask != 0x0000FF00UL ||
        ppdev->BlueMask != 0x000000FFUL ||
        pso->iType != STYPE_BITMAP || pso->pvBits != ppdev->ScreenPtr ||
        pso->iBitmapFormat != BMF_32BPP || pso->lDelta <= 0 ||
        (ULONG)pso->lDelta != ppdev->ScreenDelta ||
        (pco && pco->iDComplexity == DC_COMPLEX))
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

    rect = *prcl;
    if (pco && pco->iDComplexity == DC_RECT) {
        if (rect.left < pco->rclBounds.left) rect.left = pco->rclBounds.left;
        if (rect.top < pco->rclBounds.top) rect.top = pco->rclBounds.top;
        if (rect.right > pco->rclBounds.right) rect.right = pco->rclBounds.right;
        if (rect.bottom > pco->rclBounds.bottom) rect.bottom = pco->rclBounds.bottom;
    } else if (pco && pco->iDComplexity != DC_TRIVIAL) {
        return FALSE;
    }
    if (rect.left < 0) rect.left = 0;
    if (rect.top < 0) rect.top = 0;
    if (rect.right > (LONG)ppdev->ScreenWidth) rect.right = (LONG)ppdev->ScreenWidth;
    if (rect.bottom > (LONG)ppdev->ScreenHeight) rect.bottom = (LONG)ppdev->ScreenHeight;
    if (rect.left >= rect.right || rect.top >= rect.bottom)
        return TRUE;

    rowBytes = (ULONG)(rect.right - rect.left) * 4;
    if (!rowBytes || rowBytes > 0x01000000UL || (rowBytes & 3))
        return FALSE;

    shadow = (PULONG)ppdev->ScreenPtr;
    presented = (PULONG)ppdev->PresentedPixels;
    params.Color = color;
    if (rect.left == 0 && rect.right == (LONG)ppdev->ScreenWidth &&
        (ULONG64)ppdev->ScreenWidth * 4 == ppdev->ScreenDelta) {
        /* Full-width rows are contiguous in VRAM. Batch them to reduce CE
           queue submissions for fills such as a desktop-wide clear. */
        rowsPerBatch = 0x01000000UL / ppdev->ScreenDelta;
        if (!rowsPerBatch)
            rowsPerBatch = 1;
        for (y = rect.top; y < rect.bottom;) {
            rows = (ULONG)(rect.bottom - y);
            if (rows > rowsPerBatch)
                rows = rowsPerBatch;
            batchBytes = rows * ppdev->ScreenDelta;
            params.DstGpuVa = ppdev->ScreenGpuVaBase +
                (ULONG64)(ULONG)y * ppdev->ScreenDelta;
            params.Bytes = batchBytes;
            if (EngDeviceIoControl(ppdev->hDriver, IOCTL_NVX_ACCEL_FILL,
                                   &params, sizeof(params), NULL, 0, &ulTemp)) {
                ppdev->PresentationValid = FALSE;
                return FALSE;
            }
            for (x = 0; x < (LONG)(batchBytes / 4); ++x) {
                ULONG index = (ULONG)y * (ppdev->ScreenDelta / 4) + (ULONG)x;
                shadow[index] = color;
                presented[index] = color;
            }
            y += (LONG)rows;
        }
    } else {
        params.Bytes = rowBytes;
        for (y = rect.top; y < rect.bottom; ++y) {
            params.DstGpuVa = ppdev->ScreenGpuVaBase +
                (ULONG64)(ULONG)y * ppdev->ScreenDelta + (ULONG64)(ULONG)rect.left * 4;
            if (EngDeviceIoControl(ppdev->hDriver, IOCTL_NVX_ACCEL_FILL,
                                   &params, sizeof(params), NULL, 0, &ulTemp)) {
                /* A partial GPU operation is repaired by the standard full diff upload. */
                ppdev->PresentationValid = FALSE;
                return FALSE;
            }
            for (x = rect.left; x < rect.right; ++x) {
                shadow[(ULONG)y * (ppdev->ScreenDelta / 4) + (ULONG)x] = color;
                presented[(ULONG)y * (ppdev->ScreenDelta / 4) + (ULONG)x] = color;
            }
        }
    }
    ppdev->AccelFills++;
    return TRUE;
}

/* Upload software-rendered primary-surface rows through coherent DMA staging. */
BOOL
NvxUploadSurfaceRect(PPDEV ppdev, SURFOBJ *pso, RECTL *prcl, ULONG kind)
{
    RECTL r;
    LONG y;
    ULONG bytesPerPixel, lineBytes, batchBytes, rowsPerBatch, rows, requestBytes, ulTemp;
    PNVX_ACCEL_UPLOAD_PARAMS params;
    BOOL success=TRUE;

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

    if (pso->iBitmapFormat!=BMF_32BPP||ppdev->BitsPerPixel!=32)
        return FALSE;

    /* OpenRM may have created and registered the pitch-linear RM scanout
       allocation even though this device cannot provide a GSP copy VA yet.
       Keep GDI's bitmap in system memory and present changed rows through its
       BAR1 mapping. The mapping is uncached RM local memory, so publish the
       completed CPU writes before allowing the next scanout read. */
    if (!ppdev->ScreenGpuVaBase) {
        ULONG lineBytes=ppdev->ScreenDelta;
        ULONG changedRows=0;
        ULONG headerBytes=offsetof(NVX_SCANOUT_UPLOAD,Data);
        ULONG maxRows;
        PUCHAR source=(PUCHAR)pso->pvBits;
        PUCHAR presented=(PUCHAR)ppdev->PresentedPixels;
        NVX_SCANOUT_UPLOAD *upload;
        if(!ppdev->MappedFramebuffer||!source||!presented||!lineBytes||
           lineBytes>NVX_ACCEL_UPLOAD_MAX_BYTES)
            return FALSE;
        maxRows=NVX_SCANOUT_UPLOAD_MAX_BYTES/lineBytes;
        if(!maxRows) return FALSE;
        if (!ppdev->UploadScratch) {
            ppdev->UploadScratch = EngAllocMem(0,
                headerBytes + NVX_SCANOUT_UPLOAD_MAX_BYTES, ALLOC_TAG);
        }
        upload = (NVX_SCANOUT_UPLOAD *)ppdev->UploadScratch;
        if(!upload) return FALSE;
        for(y=0; y<(LONG)ppdev->ScreenHeight;) {
            ULONG offset=(ULONG)y*lineBytes;
            if(ppdev->PresentationValid &&
               !memcmp(source+offset,presented+offset,lineBytes)) {
                y++;
                continue;
            }
            {
                ULONG rows=1,batchBytes;
                while(rows<maxRows && y+(LONG)rows<(LONG)ppdev->ScreenHeight) {
                    ULONG nextOffset=((ULONG)y+rows)*lineBytes;
                    if(ppdev->PresentationValid &&
                       !memcmp(source+nextOffset,presented+nextOffset,lineBytes))
                        break;
                    rows++;
                }
                batchBytes=lineBytes*rows;
                upload->Offset=offset;
                upload->Bytes=batchBytes;
                upload->Reserved=0;
                memcpy(upload->Data,source+offset,batchBytes);
                if(EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_SCANOUT_UPLOAD,
                        upload,headerBytes+batchBytes,NULL,0,&ulTemp)) {
                    ppdev->PresentationValid=FALSE;
                    return FALSE;
                }
                memcpy(presented+offset,upload->Data,batchBytes);
                changedRows+=rows;
                y+=(LONG)rows;
            }
        }
        __sync_synchronize();
        ppdev->PresentationValid=TRUE;
        NvxDispLogEvent(0x119,changedRows,lineBytes,
                        (ULONG)ppdev->ScanoutReadbackChecked);
        if(!ppdev->ScanoutReadbackChecked && changedRows) {
            NVX_SCANOUT_READBACK check;
            ULONG returned=0,hash=2166136261UL,i;
            ULONG bytes=(lineBytes<4096U)?lineBytes:4096U;
            BOOL nonzero=FALSE;
            for(i=0;i<bytes;i++) {
                if(source[i]) nonzero=TRUE;
                hash^=source[i];
                hash*=16777619UL;
            }
            if(nonzero) {
                check.Offset=0;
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
            }
        }
        if(ppdev->hDriver) NvxDispFlushMiniportLog(ppdev->hDriver);
        return TRUE;
    }

    /* Check the whole bitmap to retain v124's handling of direct GDI writes.
       Transfer only changed row runs; cursor motion should not upload 8MB. */
    r.left=0; r.top=0;
    r.right=(LONG)ppdev->ScreenWidth; r.bottom=(LONG)ppdev->ScreenHeight;
    if(r.left<0) r.left=0;
    if(r.top<0) r.top=0;
    if(r.right>(LONG)ppdev->ScreenWidth) r.right=(LONG)ppdev->ScreenWidth;
    if(r.bottom>(LONG)ppdev->ScreenHeight) r.bottom=(LONG)ppdev->ScreenHeight;
    if(r.left>=r.right||r.top>=r.bottom) return TRUE;

    bytesPerPixel=4;
    /* Include pitch padding when sending full-width rows. This keeps each
       staged row adjacent to the next and preserves its destination stride. */
    lineBytes=ppdev->ScreenDelta;
    if(!lineBytes||lineBytes>NVX_ACCEL_UPLOAD_MAX_BYTES) return FALSE;
    /* The CE copy is linear: only adjacent rows with no pitch padding can be
       coalesced. Partial-width spans must be submitted one row at a time so
       the next row starts at ScreenDelta rather than immediately after pixels. */
    rowsPerBatch=(r.left==0&&lineBytes==ppdev->ScreenDelta)
        ?NVX_ACCEL_UPLOAD_MAX_BYTES/lineBytes:1;
    if(!rowsPerBatch) rowsPerBatch=1;
    requestBytes=FIELD_OFFSET(NVX_ACCEL_UPLOAD_PARAMS,Data)+lineBytes*rowsPerBatch;
    params=(PNVX_ACCEL_UPLOAD_PARAMS)EngAllocMem(0,requestBytes,ALLOC_TAG);
    if(!params) return FALSE;

    params->Reserved=kind;
    for(y=r.top;y<r.bottom;) {
        if(ppdev->PresentationValid &&
           !memcmp((PUCHAR)pso->pvBits+(ULONG)y*lineBytes,
                   (PUCHAR)ppdev->PresentedPixels+(ULONG)y*lineBytes,lineBytes)) {
            y++;
            continue;
        }
        rows=1;
        while(rows<rowsPerBatch && y+(LONG)rows<r.bottom) {
            ULONG offset=((ULONG)y+rows)*lineBytes;
            if(ppdev->PresentationValid &&
               !memcmp((PUCHAR)pso->pvBits+offset,
                       (PUCHAR)ppdev->PresentedPixels+offset,lineBytes))
                break;
            rows++;
        }
        batchBytes=lineBytes*rows;
        params->DstGpuVa=ppdev->ScreenGpuVaBase+
            (ULONG64)(ULONG)y*ppdev->ScreenDelta+(ULONG64)(ULONG)r.left*bytesPerPixel;
        params->Bytes=batchBytes;
        memcpy(params->Data,(PUCHAR)pso->pvBits+(ULONG)y*(ULONG)pso->lDelta+
               (ULONG)r.left*bytesPerPixel,batchBytes);
        requestBytes=FIELD_OFFSET(NVX_ACCEL_UPLOAD_PARAMS,Data)+batchBytes;
        if(EngDeviceIoControl(ppdev->hDriver,IOCTL_NVX_ACCEL_UPLOAD,
                              params,requestBytes,NULL,0,&ulTemp)) {
            success=FALSE;
            break;
        }
        /* Cache the exact staged snapshot, and only after GPU completion. */
        memcpy((PUCHAR)ppdev->PresentedPixels+(ULONG)y*lineBytes,
               params->Data,batchBytes);
        y+=(LONG)rows;
    }
    if(success) ppdev->PresentationValid=TRUE;
    else ppdev->PresentationValid=FALSE;

    EngFreeMem(params);
    return success;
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
    NVX_ACCEL_COPY_PARAMS params;
    ULONG width, height, rowBytes, ulTemp, row;
    ULONG srcX, srcY, dstX, dstY, sourceIndex, targetIndex;
    ULONG scratchBytes;
    ULONG64 srcOffset, dstOffset, srcSpan, dstSpan;
    PULONG shadow, presented;
    BOOL overlaps;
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
       coherent. Keep unsupported clips/translations on the GDI path. */
    if (ppdev && ppdev->ScreenGpuVaBase && psoDest && psoSrc && prclDest && pptlSrc &&
        ppdev->PresentationValid && ppdev->BitsPerPixel == 32 &&
        psoDest->dhpdev == (DHPDEV)ppdev && psoSrc->dhpdev == (DHPDEV)ppdev &&
        psoDest->iType == STYPE_BITMAP && psoSrc->iType == STYPE_BITMAP &&
        psoDest->pvBits == ppdev->ScreenPtr && psoSrc->pvBits == ppdev->ScreenPtr &&
        psoDest->iBitmapFormat == BMF_32BPP && psoSrc->iBitmapFormat == BMF_32BPP &&
        psoDest->lDelta > 0 && psoSrc->lDelta > 0 &&
        (ULONG)psoDest->lDelta == ppdev->ScreenDelta &&
        (ULONG)psoSrc->lDelta == ppdev->ScreenDelta &&
        (!pco || pco->iDComplexity == DC_TRIVIAL || pco->iDComplexity == DC_RECT) &&
        (!pxlo || (pxlo->flXlate & XO_TRIVIAL)) &&
        prclDest->right > prclDest->left && prclDest->bottom > prclDest->top) {

        LONG clipDstLeft = prclDest->left;
        LONG clipDstTop = prclDest->top;
        LONG clipDstRight = prclDest->right;
        LONG clipDstBottom = prclDest->bottom;
        LONG clipSrcX = pptlSrc->x;
        LONG clipSrcY = pptlSrc->y;

        if (pco && pco->iDComplexity == DC_RECT) {
            if (clipDstLeft < pco->rclBounds.left) {
                clipSrcX += (pco->rclBounds.left - clipDstLeft);
                clipDstLeft = pco->rclBounds.left;
            }
            if (clipDstTop < pco->rclBounds.top) {
                clipSrcY += (pco->rclBounds.top - clipDstTop);
                clipDstTop = pco->rclBounds.top;
            }
            if (clipDstRight > pco->rclBounds.right)
                clipDstRight = pco->rclBounds.right;
            if (clipDstBottom > pco->rclBounds.bottom)
                clipDstBottom = pco->rclBounds.bottom;
        }

        if (clipDstLeft < 0) {
            clipSrcX -= clipDstLeft;
            clipDstLeft = 0;
        }
        if (clipDstTop < 0) {
            clipSrcY -= clipDstTop;
            clipDstTop = 0;
        }
        if (clipDstRight > (LONG)ppdev->ScreenWidth)
            clipDstRight = (LONG)ppdev->ScreenWidth;
        if (clipDstBottom > (LONG)ppdev->ScreenHeight)
            clipDstBottom = (LONG)ppdev->ScreenHeight;

        if (clipDstRight > clipDstLeft && clipDstBottom > clipDstTop &&
            clipSrcX >= 0 && clipSrcY >= 0) {
            width = (ULONG)(clipDstRight - clipDstLeft);
            height = (ULONG)(clipDstBottom - clipDstTop);
            srcX = (ULONG)clipSrcX;
            srcY = (ULONG)clipSrcY;
            dstX = (ULONG)clipDstLeft;
            dstY = (ULONG)clipDstTop;
            if (srcX <= ppdev->ScreenWidth && width <= ppdev->ScreenWidth - srcX &&
                srcY <= ppdev->ScreenHeight && height <= ppdev->ScreenHeight - srcY &&
                width <= 0x003FFFFFUL && height >= 2) {
                rowBytes = width * 4;
                overlaps = srcX < dstX + width && dstX < srcX + width &&
                    srcY < dstY + height && dstY < srcY + height;
                srcOffset = (ULONG64)srcY * ppdev->ScreenDelta + (ULONG64)srcX * 4;
                dstOffset = (ULONG64)dstY * ppdev->ScreenDelta + (ULONG64)dstX * 4;
                srcSpan = (ULONG64)(height - 1) * ppdev->ScreenDelta + rowBytes;
                dstSpan = (ULONG64)(height - 1) * ppdev->ScreenDelta + rowBytes;
                /* One pitched CE operation only for large disjoint rectangles.
                   Small and overlapping window moves stay on the GDI path. */
                if (!overlaps &&
                    (srcOffset + srcSpan <= dstOffset || dstOffset + dstSpan <= srcOffset) &&
                    (ULONG64)rowBytes * height >= 4096 &&
                    srcSpan <= 0x01000000ULL && dstSpan <= 0x01000000ULL) {
                    params.SrcGpuVa = ppdev->ScreenGpuVaBase + srcOffset;
                    params.DstGpuVa = ppdev->ScreenGpuVaBase + dstOffset;
                    params.BytesPerLine = rowBytes;
                    params.SrcPitch = ppdev->ScreenDelta;
                    params.DstPitch = ppdev->ScreenDelta;
                    params.LineCount = height;
                    scratchBytes = rowBytes * height;
                    if (ppdev->CopyScratchBytes < scratchBytes) {
                        if (ppdev->CopyScratch)
                            EngFreeMem(ppdev->CopyScratch);
                        ppdev->CopyScratch = EngAllocMem(0, scratchBytes, ALLOC_TAG);
                        ppdev->CopyScratchBytes = ppdev->CopyScratch ? scratchBytes : 0;
                    }
                    if (!ppdev->CopyScratch)
                        goto copybits_fallback;
                    shadow = (PULONG)ppdev->ScreenPtr;
                    presented = (PULONG)ppdev->PresentedPixels;
                    /* Save source pixels before changing either surface so the
                       GDI fallback can still read the original source. */
                    for (row = 0; row < height; ++row) {
                        sourceIndex = (srcY + row) * (ppdev->ScreenDelta / 4) + srcX;
                        memcpy((PUCHAR)ppdev->CopyScratch + row * rowBytes,
                               shadow + sourceIndex, rowBytes);
                    }
                    /* Make the software bitmap coherent before attempting DMA.
                       On failure restore the source and let GDI perform the copy. */
                    for (row = 0; row < height; ++row) {
                        targetIndex = (dstY + row) * (ppdev->ScreenDelta / 4) + dstX;
                        memcpy(shadow + targetIndex,
                               (PUCHAR)ppdev->CopyScratch + row * rowBytes, rowBytes);
                    }
                    if (!EngDeviceIoControl(ppdev->hDriver, IOCTL_NVX_ACCEL_COPY,
                                            &params, sizeof(params), NULL, 0, &ulTemp)) {
                        for (row = 0; row < height; ++row) {
                            targetIndex = (dstY + row) * (ppdev->ScreenDelta / 4) + dstX;
                            memcpy(presented + targetIndex,
                                   (PUCHAR)ppdev->CopyScratch + row * rowBytes, rowBytes);
                        }
                        ppdev->AccelCopies++;
                        return TRUE;
                    }
                    /* An incomplete or failed CE transfer is repaired by upload. */
                    for (row = 0; row < height; ++row) {
                        sourceIndex = (srcY + row) * (ppdev->ScreenDelta / 4) + srcX;
                        memcpy(shadow + sourceIndex,
                               (PUCHAR)ppdev->CopyScratch + row * rowBytes, rowBytes);
                    }
                    ppdev->PresentationValid = FALSE;
                }
            }
        }
    }

copybits_fallback:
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
