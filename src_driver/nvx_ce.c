/*
 * NVIDIA copy-engine submission and channel helpers
 */


static volatile LONG NvxOpenRmCeSpinLock = 0;

static BOOLEAN NvxOpenRmCeLock(VOID)
{
    ULONG wait;
    for (wait = 0; wait < 20000U; wait++) {
        if (!__sync_lock_test_and_set(&NvxOpenRmCeSpinLock, 1))
            return TRUE;
        VideoPortStallExecution(10U);
    }
    return FALSE;
}

static VOID NvxOpenRmCeUnlock(VOID)
{
    __sync_synchronize();
    __sync_lock_release(&NvxOpenRmCeSpinLock);
}

static BOOLEAN NvxOpenRmCeReady(PNVX_DEVICE_EXTENSION dev)
{
    return dev && dev->OpenRmGpuStateReady &&
           dev->GspCeChannelHandle && dev->GspCeGpfifoVirtual &&
           dev->GspCeGpfifoGpuVa && dev->GspCeUserdVirtual &&
           dev->GspUserdVirtual && dev->GspCeSubmitToken &&
           dev->GspCeCopyClassId && !dev->GspChannelFaulted;
}

static VOID NvxOpenRmCeKick(PNVX_DEVICE_EXTENSION dev, ULONG64 pushVa, ULONG nDwords)
{
    volatile ULONG64 *fifo = (volatile ULONG64 *)dev->GspCeGpfifoVirtual;
    volatile ULONG *userd = (volatile ULONG *)dev->GspCeUserdVirtual;
    volatile ULONG *doorbell = (volatile ULONG *)((PUCHAR)dev->GspUserdVirtual +
                                                  NVX_RM_USERMODE_DOORBELL_OFFSET);
    ULONG put = dev->GspCePut % 512U;
    fifo[put] = (pushVa & 0xfffffffcULL) | (((pushVa >> 32) & 0xffULL) << 32) |
                ((ULONG64)nDwords << 42);
    __sync_synchronize();
    dev->GspCePut = (put + 1U) % 512U;
    userd[NVX_RM_USERD_GP_PUT_OFFSET / 4] = dev->GspCePut;
    __sync_synchronize();
    *doorbell = dev->GspCeSubmitToken;
    NVX_DOORBELL_FLUSH(doorbell);
    __sync_synchronize();
}

static BOOLEAN NvxOpenRmCeWaitFencePtr(volatile ULONG *fence, ULONG fv, ULONG timeoutMs)
{
    ULONG elapsed, limit = timeoutMs * 100U;
    for (elapsed = 0; elapsed <= limit; elapsed++) {
        if (fence[0] >= fv) {
            __sync_synchronize();
            return TRUE;
        }
        if (timeoutMs) VideoPortStallExecution(10U);
        else break;
    }
    return FALSE;
}

BOOLEAN NvxGspSubmitCopyRectsAsync(PVOID extension, const NVX_GPU_COPY_RECT *rects,
                                   ULONG count, ULONG slot, ULONG64 *fenceValue)
{
    PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)extension;
    PUCHAR base;
    PULONG push;
    volatile ULONG *fence;
    ULONG n = 0, i, fv;
    ULONG64 pushVa, fenceVa;

    if (!NvxOpenRmCeReady(dev) || !rects || !count ||
        count > NVX_3D_MAX_COPY_RECTS || slot >= NVX_CE_ASYNC_COPY_SLOTS ||
        !fenceValue || dev->GspCopySlotFence[slot] != ~0ULL ||
        (2U + count * 12U + 7U) > NVX_CE_ASYNC_COPY_FENCE_OFFSET / sizeof(ULONG))
        return FALSE;
    if (!NvxOpenRmCeLock()) return FALSE;
    for (i = 0; i < count; i++) {
        const NVX_GPU_COPY_RECT *r = &rects[i];
        ULONG64 srcSpan, dstSpan;
        if (!r->BytesPerLine || r->BytesPerLine > 0x1000000U || !r->LineCount ||
            r->SrcPitch < r->BytesPerLine || r->DstPitch < r->BytesPerLine ||
            (r->BytesPerLine & 3U) || (r->SrcPitch & 3U) || (r->DstPitch & 3U)) {
            NvxOpenRmCeUnlock(); return FALSE;
        }
        srcSpan = (ULONG64)(r->LineCount - 1U) * r->SrcPitch + r->BytesPerLine;
        dstSpan = (ULONG64)(r->LineCount - 1U) * r->DstPitch + r->BytesPerLine;
        if (srcSpan > 0x1000000ULL || dstSpan > 0x1000000ULL ||
            r->SrcVa > ~0ULL - srcSpan || r->DstVa > ~0ULL - dstSpan) {
            NvxOpenRmCeUnlock(); return FALSE;
        }
    }
    base = (PUCHAR)dev->GspCeGpfifoVirtual;
    push = (PULONG)(base + NVX_CE_ASYNC_COPY_BASE + slot * NVX_CE_ASYNC_COPY_STRIDE);
    fence = (volatile ULONG *)(base + NVX_CE_ASYNC_COPY_BASE +
                               slot * NVX_CE_ASYNC_COPY_STRIDE +
                               NVX_CE_ASYNC_COPY_FENCE_OFFSET);
    pushVa = dev->GspCeGpfifoGpuVa + NVX_CE_ASYNC_COPY_BASE +
             slot * NVX_CE_ASYNC_COPY_STRIDE;
    fenceVa = pushVa + NVX_CE_ASYNC_COPY_FENCE_OFFSET;
    fv = dev->GspCeNextFence++;
    if (!fv) fv = dev->GspCeNextFence++;
    fence[0] = 0;
    push[n++] = 0x20018000U; push[n++] = dev->GspCeCopyClassId;
    for (i = 0; i < count; i++) {
        const NVX_GPU_COPY_RECT *r = &rects[i];
        push[n++] = 0x20048100U;
        push[n++] = (ULONG)(r->SrcVa >> 32); push[n++] = (ULONG)r->SrcVa;
        push[n++] = (ULONG)(r->DstVa >> 32); push[n++] = (ULONG)r->DstVa;
        push[n++] = 0x20048104U;
        push[n++] = r->SrcPitch; push[n++] = r->DstPitch;
        push[n++] = r->BytesPerLine; push[n++] = r->LineCount;
        push[n++] = 0x200180c0U; push[n++] = 0x04000386U;
    }
    push[n++] = 0x20038090U;
    push[n++] = (ULONG)(fenceVa >> 32);
    push[n++] = (ULONG)fenceVa;
    push[n++] = fv;
    push[n++] = 0x200180c0U; push[n++] = 0x0400000cU;
    NvxOpenRmCeKick(dev, pushVa, n);
    dev->GspCopySlotFence[slot] = fv;
    *fenceValue = fv;
    NvxOpenRmCeUnlock();
    return TRUE;
}

BOOLEAN NvxGspWaitCopyFence(PVOID extension, ULONG slot, ULONG64 fenceValue,
                            ULONG timeoutMs)
{
    PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)extension;
    volatile ULONG *fence;
    if (!dev || !dev->GspCeGpfifoVirtual || slot >= NVX_CE_ASYNC_COPY_SLOTS ||
        !fenceValue || timeoutMs > 30000U)
        return FALSE;
    fence = (volatile ULONG *)((PUCHAR)dev->GspCeGpfifoVirtual +
        NVX_CE_ASYNC_COPY_BASE + slot * NVX_CE_ASYNC_COPY_STRIDE +
        NVX_CE_ASYNC_COPY_FENCE_OFFSET);
    return NvxOpenRmCeWaitFencePtr(fence, (ULONG)fenceValue, timeoutMs);
}

static BOOLEAN NvxOpenRmCeSyncCopy2D(PNVX_DEVICE_EXTENSION dev, ULONG64 dstVa,
    ULONG64 srcVa, ULONG srcPitch, ULONG dstPitch, ULONG rowBytes, ULONG lines,
    BOOLEAN reverse)
{
    PUCHAR base;
    PULONG push;
    volatile ULONG *fence;
    ULONG n = 0, fv;
    ULONG64 pushVa, fenceVa;
    if (!NvxOpenRmCeReady(dev) || !rowBytes || !lines ||
        srcPitch < rowBytes || dstPitch < rowBytes ||
        (rowBytes & 3U) || (srcPitch & 3U) || (dstPitch & 3U))
        return FALSE;
    if (!NvxOpenRmCeLock()) return FALSE;
    base = (PUCHAR)dev->GspCeGpfifoVirtual;
    push = (PULONG)(base + 0x10000UL);
    fence = (volatile ULONG *)(base + 0x10F00UL);
    pushVa = dev->GspCeGpfifoGpuVa + 0x10000UL;
    fenceVa = dev->GspCeGpfifoGpuVa + 0x10F00UL;
    fv = dev->GspCeNextFence++;
    if (!fv) fv = dev->GspCeNextFence++;
    fence[0] = 0;
    push[n++] = 0x20018000U; push[n++] = dev->GspCeCopyClassId;
    if (reverse && lines > 1U) {
        ULONG rowIdx;
        for (rowIdx = lines; rowIdx > 0U; rowIdx--) {
            ULONG64 sRow = srcVa + (ULONG64)(rowIdx - 1U) * srcPitch;
            ULONG64 dRow = dstVa + (ULONG64)(rowIdx - 1U) * dstPitch;
            if (n + 19U > 0xF00U / 4U) {
                /* Flush batch if approaching sync slot limit */
                push[n++] = 0x20038090U;
                push[n++] = (ULONG)(fenceVa >> 32); push[n++] = (ULONG)fenceVa;
                push[n++] = fv;
                push[n++] = 0x200180c0U; push[n++] = 0x0400000cU;
                NvxOpenRmCeKick(dev, pushVa, n);
                if (!NvxOpenRmCeWaitFencePtr(fence, fv, 5000U)) {
                    NvxOpenRmCeUnlock(); return FALSE;
                }
                n = 0;
                fv = dev->GspCeNextFence++;
                if (!fv) fv = dev->GspCeNextFence++;
                fence[0] = 0;
                push[n++] = 0x20018000U; push[n++] = dev->GspCeCopyClassId;
            }
            push[n++] = 0x20048100U;
            push[n++] = (ULONG)(sRow >> 32); push[n++] = (ULONG)sRow;
            push[n++] = (ULONG)(dRow >> 32); push[n++] = (ULONG)dRow;
            push[n++] = 0x20048104U;
            push[n++] = srcPitch; push[n++] = dstPitch;
            push[n++] = rowBytes; push[n++] = 1U;
            push[n++] = 0x200180c0U; push[n++] = 0x04000386U;
        }
    } else {
        push[n++] = 0x20048100U;
        push[n++] = (ULONG)(srcVa >> 32); push[n++] = (ULONG)srcVa;
        push[n++] = (ULONG)(dstVa >> 32); push[n++] = (ULONG)dstVa;
        push[n++] = 0x20048104U;
        push[n++] = srcPitch; push[n++] = dstPitch;
        push[n++] = rowBytes; push[n++] = lines;
        push[n++] = 0x200180c0U; push[n++] = 0x04000386U;
    }
    push[n++] = 0x20038090U;
    push[n++] = (ULONG)(fenceVa >> 32);
    push[n++] = (ULONG)fenceVa;
    push[n++] = fv;
    push[n++] = 0x200180c0U; push[n++] = 0x0400000cU;
    NvxOpenRmCeKick(dev, pushVa, n);
    {
        BOOLEAN ok = NvxOpenRmCeWaitFencePtr(fence, fv, 5000U);
        NvxOpenRmCeUnlock();
        return ok;
    }
}

BOOLEAN NvxGspSubmitCopy(PVOID e, ULONG64 d, ULONG64 s, ULONG b)
{
    if (!b || (b & 3U)) return FALSE;
    return NvxOpenRmCeSyncCopy2D((PNVX_DEVICE_EXTENSION)e, d, s, b, b, b, 1U, FALSE);
}


BOOLEAN NvxGspSubmitCopy2D(PVOID e, ULONG64 d, ULONG64 s, ULONG sp, ULONG dp,
                           ULONG row, ULONG lines)
{
    return NvxOpenRmCeSyncCopy2D((PNVX_DEVICE_EXTENSION)e, d, s, sp, dp, row, lines, FALSE);
}

BOOLEAN NvxGspSubmitCopy2DLocked(PVOID e, ULONG64 d, ULONG64 s, ULONG sp,
                                 ULONG dp, ULONG row, ULONG lines)
{
    return NvxOpenRmCeSyncCopy2D((PNVX_DEVICE_EXTENSION)e, d, s, sp, dp, row, lines, FALSE);
}

BOOLEAN NvxGspSubmitMemmove2D(PVOID e, ULONG64 d, ULONG64 s, ULONG pitch,
                              ULONG row, ULONG lines, BOOLEAN reverse)
{
    return NvxOpenRmCeSyncCopy2D((PNVX_DEVICE_EXTENSION)e, d, s, pitch, pitch, row, lines, reverse);
}

BOOLEAN NvxGspSubmitFill(PVOID extension, ULONG64 dstVa, ULONG color, ULONG bytes)
{
    PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)extension;
    PUCHAR base;
    PULONG push;
    volatile ULONG *fence;
    ULONG n = 0, fv, pixels;
    ULONG64 pushVa, fenceVa;
    if (!NvxOpenRmCeReady(dev) || !bytes || (bytes & 3U)) return FALSE;
    if (!NvxOpenRmCeLock()) return FALSE;
    pixels = bytes / 4U;
    base = (PUCHAR)dev->GspCeGpfifoVirtual;
    push = (PULONG)(base + 0x10000UL);
    fence = (volatile ULONG *)(base + 0x10F00UL);
    pushVa = dev->GspCeGpfifoGpuVa + 0x10000UL;
    fenceVa = dev->GspCeGpfifoGpuVa + 0x10F00UL;
    fv = dev->GspCeNextFence++;
    if (!fv) fv = dev->GspCeNextFence++;
    fence[0] = 0;
    push[n++] = 0x20018000U; push[n++] = dev->GspCeCopyClassId;
    push[n++] = 0x20028102U;
    push[n++] = (ULONG)(dstVa >> 32); push[n++] = (ULONG)dstVa;
    push[n++] = 0x20028106U;
    push[n++] = pixels; push[n++] = 1U;
    push[n++] = 0x200281c1U; push[n++] = color; push[n++] = 0x00030005U;
    push[n++] = 0x200180c0U; push[n++] = 0x04000586U;
    push[n++] = 0x20038090U;
    push[n++] = (ULONG)(fenceVa >> 32); push[n++] = (ULONG)fenceVa;
    push[n++] = fv;
    push[n++] = 0x200180c0U; push[n++] = 0x0400000cU;
    NvxOpenRmCeKick(dev, pushVa, n);
    {
        BOOLEAN ok = NvxOpenRmCeWaitFencePtr(fence, fv, 5000U);
        NvxOpenRmCeUnlock();
        return ok;
    }
}

BOOLEAN NvxGspSubmitFillLocked(PVOID e, ULONG64 d, ULONG color, ULONG bytes)
{
    return NvxGspSubmitFill(e, d, color, bytes);
}
BOOLEAN NvxGspSubmitFillRect(PVOID extension, ULONG64 dstVa, ULONG color,
                             ULONG rowBytes, ULONG pitch, ULONG lines)
{
    PNVX_DEVICE_EXTENSION dev = (PNVX_DEVICE_EXTENSION)extension;
    PUCHAR base;
    PULONG push;
    volatile ULONG *fence;
    ULONG n = 0, fv, pixels;
    ULONG64 pushVa, fenceVa;
    if (!NvxOpenRmCeReady(dev) || !rowBytes || (rowBytes & 3U) ||
        !lines || pitch < rowBytes || (pitch & 3U)) {
        static ULONG s_rejLog;
        if (s_rejLog++ < 4) {
            LogStr("NVX [CE-FILL]: rejected ready=");LogHex(NvxOpenRmCeReady(dev));
            LogStr(" rowBytes=");LogHex(rowBytes);LogStr(" lines=");LogHex(lines);
            LogStr(" pitch=");LogHex(pitch);LogStr("\n");
        }
        return FALSE;
    }
    if (!NvxOpenRmCeLock()) {
        LogStr("NVX [CE-FILL]: CE lock timeout\n");
        return FALSE;
    }
    pixels = rowBytes / 4U;
    base = (PUCHAR)dev->GspCeGpfifoVirtual;
    push = (PULONG)(base + 0x10000UL);
    fence = (volatile ULONG *)(base + 0x10F00UL);
    pushVa = dev->GspCeGpfifoGpuVa + 0x10000UL;
    fenceVa = dev->GspCeGpfifoGpuVa + 0x10F00UL;
    fv = dev->GspCeNextFence++;
    if (!fv) fv = dev->GspCeNextFence++;
    fence[0] = 0;
    push[n++] = 0x20018000U; push[n++] = dev->GspCeCopyClassId;
    /* Multi-line launches also latch the source registers: point them at the
       destination (unused by a constant remap, but always a valid VA). */
    push[n++] = 0x20048100U;
    push[n++] = (ULONG)(dstVa >> 32); push[n++] = (ULONG)dstVa;
    push[n++] = (ULONG)(dstVa >> 32); push[n++] = (ULONG)dstVa;
    push[n++] = 0x20048104U;
    push[n++] = pitch; push[n++] = pitch; push[n++] = pixels; push[n++] = lines;
    push[n++] = 0x200281c1U; push[n++] = color; push[n++] = 0x00030005U;
    /* MULTI_LINE_ENABLE (bit 9) is required for LINE_COUNT > 1 */
    push[n++] = 0x200180c0U; push[n++] = 0x04000786U;
    push[n++] = 0x20038090U;
    push[n++] = (ULONG)(fenceVa >> 32); push[n++] = (ULONG)fenceVa;
    push[n++] = fv;
    push[n++] = 0x200180c0U; push[n++] = 0x0400000cU;
    NvxOpenRmCeKick(dev, pushVa, n);
    {
        BOOLEAN ok = NvxOpenRmCeWaitFencePtr(fence, fv, 5000U);
        if (!ok) {
            static ULONG s_toLog;
            if (s_toLog++ < 4) {
                LogStr("NVX [CE-FILL]: fence timeout fence=");LogHex(fence[0]);
                LogStr(" want=");LogHex(fv);LogStr(" dst=");LogHex(dstVa);
                LogStr(" rowBytes=");LogHex(rowBytes);LogStr(" pitch=");LogHex(pitch);
                LogStr(" lines=");LogHex(lines);
                LogStr(" gpGet=");LogHex(((volatile ULONG *)dev->GspCeUserdVirtual)[NVX_RM_USERD_GP_GET_OFFSET/4]);
                LogStr(" gpPut=");LogHex(((volatile ULONG *)dev->GspCeUserdVirtual)[NVX_RM_USERD_GP_PUT_OFFSET/4]);
                LogStr(" swPut=");LogHex(dev->GspCePut);LogStr("\n");
            }
        }
        NvxOpenRmCeUnlock();
        return ok;
    }
}
BOOLEAN NvxGspUpload(PVOID e, ULONG64 d, const void *src, ULONG bytes)
{ (void)e; (void)d; (void)src; (void)bytes; return FALSE; }
BOOLEAN NvxGspUploadSpans(PVOID e, ULONG64 d, const NVX_3D_UPLOAD_SPANS *r)
{ (void)e; (void)d; (void)r; return FALSE; }
BOOLEAN NvxGspReadUserColorTargetTile(PVOID e, ULONG64 src, ULONG w, ULONG h,
    ULONG tile, ULONG tx, ULONG ty, PULONG out, ULONG pixels)
{ (void)e; (void)src; (void)w; (void)h; (void)tile; (void)tx; (void)ty;
  (void)out; (void)pixels; return FALSE; }
BOOLEAN NvxGspVerifyZeroRange(PVOID e, ULONG64 va, ULONG bytes)
{ (void)e; (void)va; (void)bytes; return FALSE; }

