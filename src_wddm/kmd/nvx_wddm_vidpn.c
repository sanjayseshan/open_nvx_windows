/*
 * WDDM 1.0 VidPN management for a single-source / single-target adapter.
 * Written against the WDK d3dkmddi.h types; the DXGKRNL_INTERFACE callback
 * table is declared locally because dispmprt.h is not available.
 */
#include <ntddk.h>
#include <windef.h>
#include <d3dkmddi.h>
#include "nvx_wddm_vidpn.h"

typedef NTSTATUS (APIENTRY *NVX_QUERYVIDPNINTERFACE)(D3DKMDT_HVIDPN hVidPn,
        DXGK_VIDPN_INTERFACE_VERSION version, const DXGK_VIDPN_INTERFACE **ppIf);

/* First members of DXGKRNL_INTERFACE in declaration order (dispmprt.h). */
typedef struct NVX_DXGKRNL_INTERFACE {
    ULONG Size;
    ULONG Version;
    HANDLE DeviceHandle;
    void *DxgkCbEvalAcpiMethod;
    void *DxgkCbGetDeviceInformation;
    void *DxgkCbIndicateChildStatus;
    void *DxgkCbMapMemory;
    void *DxgkCbQueueDpc;
    void *DxgkCbQueryServices;
    void *DxgkCbReadDeviceSpace;
    void *DxgkCbSynchronizeExecution;
    void *DxgkCbUnmapMemory;
    void *DxgkCbWriteDeviceSpace;
    void *DxgkCbIsDevicePresent;
    void *DxgkCbGetHandleData;
    void *DxgkCbGetHandleParent;
    void *DxgkCbEnumHandleChildren;
    void *DxgkCbNotifyInterrupt;
    void *DxgkCbNotifyDpc;
    NVX_QUERYVIDPNINTERFACE DxgkCbQueryVidPnInterface;
} NVX_DXGKRNL_INTERFACE;

extern void nvx_wddm_serial_puts(const char *s);
extern void nvx_wddm_serial_hex(unsigned long long v);

/* One 60 Hz entry per size first (first overall = preferred, matches the EDID DTD, CVT-RB), then extra
 * refresh rates for the same sizes so the Monitor tab offers a rate list. The hardware modeset is chosen by
 * size only (the miniport's available-mode table), so the extra rates are advertised, not separately timed. */
const NvxVidPnMode g_NvxVidPnModes[] = {
    { 2560, 1440, 2720, 1481, 60 },
    { 1920, 1080, 2200, 1125, 60 },
    { 1280,  720, 1650,  750, 60 },
    { 1024,  768, 1344,  806, 60 },
    { 2560, 1440, 2720, 1481, 75 },
    { 2560, 1440, 2720, 1481, 50 },
    { 2560, 1440, 2720, 1481, 30 },
    { 1920, 1080, 2200, 1125, 120 },
    { 1920, 1080, 2200, 1125, 75 },
    { 1920, 1080, 2200, 1125, 50 },
    { 1920, 1080, 2200, 1125, 30 },
    { 1280,  720, 1650,  750, 75 },
    { 1280,  720, 1650,  750, 50 },
    { 1280,  720, 1650,  750, 30 },
    { 1024,  768, 1344,  806, 75 },
    { 1024,  768, 1344,  806, 50 },
    { 1024,  768, 1344,  806, 30 },
};
const unsigned g_NvxVidPnModeCount = sizeof(g_NvxVidPnModes) / sizeof(g_NvxVidPnModes[0]);

/* Source modes carry no refresh rate: add one per size only. */
static int FirstOfSize(unsigned i)
{
    unsigned k;
    for (k = 0; k < i; ++k)
        if (g_NvxVidPnModes[k].w == g_NvxVidPnModes[i].w && g_NvxVidPnModes[k].h == g_NvxVidPnModes[i].h)
            return 0;
    return 1;
}

unsigned g_NvxCommitW[2], g_NvxCommitH[2]; /* per-head size of the last committed VidPN, 0 = head inactive */
unsigned g_NvxHeadCount = 1; /* set by the KMD: 1 or 2 connected heads (source id == target id == head) */

static NTSTATUS GetVidPn(void *dxgk, D3DKMDT_HVIDPN hVidPn, const DXGK_VIDPN_INTERFACE **vp)
{
    NVX_DXGKRNL_INTERFACE *i = (NVX_DXGKRNL_INTERFACE *)dxgk;
    if (!i || !i->DxgkCbQueryVidPnInterface)
        return STATUS_INVALID_PARAMETER;
    return i->DxgkCbQueryVidPnInterface(hVidPn, DXGK_VIDPN_INTERFACE_VERSION_V1, vp);
}

static void FillSourceMode(D3DKMDT_VIDPN_SOURCE_MODE *m, const NvxVidPnMode *md)
{
    m->Type = D3DKMDT_RMT_GRAPHICS;
    m->Format.Graphics.PrimSurfSize.cx = md->w;
    m->Format.Graphics.PrimSurfSize.cy = md->h;
    m->Format.Graphics.VisibleRegionSize.cx = md->w;
    m->Format.Graphics.VisibleRegionSize.cy = md->h;
    m->Format.Graphics.Stride = md->w * 4;
    m->Format.Graphics.PixelFormat = D3DDDIFMT_A8R8G8B8;
    m->Format.Graphics.ColorBasis = D3DKMDT_CB_SRGB;
    m->Format.Graphics.PixelValueAccessMode = D3DKMDT_PVAM_DIRECT;
}

static void FillTargetMode(D3DKMDT_VIDPN_TARGET_MODE *m, const NvxVidPnMode *md, int preferred)
{
    D3DKMDT_VIDEO_SIGNAL_INFO *s = &m->VideoSignalInfo;
    s->VideoStandard = D3DKMDT_VSS_VESA_DMT;
    s->TotalSize.cx = md->htotal;
    s->TotalSize.cy = md->vtotal;
    s->ActiveSize.cx = md->w;
    s->ActiveSize.cy = md->h;
    s->VSyncFreq.Numerator = md->hz;
    s->VSyncFreq.Denominator = 1;
    s->HSyncFreq.Numerator = md->hz * md->vtotal;
    s->HSyncFreq.Denominator = 1;
    s->PixelRate = (SIZE_T)md->hz * md->htotal * md->vtotal;
    s->ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
    m->Preference = preferred ? D3DKMDT_MP_PREFERRED : D3DKMDT_MP_NOTPREFERRED;
}

static int FindMode(unsigned w, unsigned h)
{
    unsigned i;
    for (i = 0; i < g_NvxVidPnModeCount; ++i)
        if (g_NvxVidPnModes[i].w == w && g_NvxVidPnModes[i].h == h)
            return (int)i;
    return -1;
}

/*
 * EnumVidPnCofuncModality constrains the driver: an existing, non-empty mode set
 * is a constraint (from the monitor / previous pivots) and must be left alone;
 * only a missing or empty set may be populated.
 */
static int SourceSetPopulated(const DXGK_VIDPN_INTERFACE *vp, D3DKMDT_HVIDPN hVidPn, unsigned id)
{
    D3DKMDT_HVIDPNSOURCEMODESET hSet;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *si;
    SIZE_T n = 0;
    if (!NT_SUCCESS(vp->pfnAcquireSourceModeSet(hVidPn, id, &hSet, &si)))
        return 0;
    if (!NT_SUCCESS(si->pfnGetNumModes(hSet, &n)))
        n = 0;
    vp->pfnReleaseSourceModeSet(hVidPn, hSet);
    return n != 0;
}

static int TargetSetPopulated(const DXGK_VIDPN_INTERFACE *vp, D3DKMDT_HVIDPN hVidPn, unsigned id)
{
    D3DKMDT_HVIDPNTARGETMODESET hSet;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
    SIZE_T n = 0;
    if (!NT_SUCCESS(vp->pfnAcquireTargetModeSet(hVidPn, id, &hSet, &ti)))
        return 0;
    if (!NT_SUCCESS(ti->pfnGetNumModes(hSet, &n)))
        n = 0;
    vp->pfnReleaseTargetModeSet(hVidPn, hSet);
    return n != 0;
}

/* Replace the source mode set. If pinW is non-zero only that size is kept and pinned. */
static NTSTATUS BuildSourceSet(const DXGK_VIDPN_INTERFACE *vp, D3DKMDT_HVIDPN hVidPn, unsigned id,
                               unsigned onlyW, unsigned onlyH, int pin)
{
    D3DKMDT_HVIDPNSOURCEMODESET hSet;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *si;
    D3DKMDT_VIDEO_PRESENT_SOURCE_MODE_ID pinId = 0;
    int havePin = 0;
    unsigned i;
    NTSTATUS st = vp->pfnCreateNewSourceModeSet(hVidPn, id, &hSet, &si);
    if (!NT_SUCCESS(st))
        return st;
    for (i = 0; i < g_NvxVidPnModeCount; ++i) {
        D3DKMDT_VIDPN_SOURCE_MODE *m;
        const NvxVidPnMode *md = &g_NvxVidPnModes[i];
        if (onlyW && (md->w != onlyW || md->h != onlyH))
            continue;
        if (!FirstOfSize(i))
            continue;
        st = si->pfnCreateNewModeInfo(hSet, &m);
        if (!NT_SUCCESS(st))
            return st;
        FillSourceMode(m, md);
        if (onlyW && pin && !havePin) { pinId = m->Id; havePin = 1; }
        st = si->pfnAddMode(hSet, m);
        if (!NT_SUCCESS(st)) {
            si->pfnReleaseModeInfo(hSet, m);
            return st;
        }
    }
    if (havePin) {
        st = si->pfnPinMode(hSet, pinId);
        if (!NT_SUCCESS(st))
            return st;
    }
    return vp->pfnAssignSourceModeSet(hVidPn, id, hSet);
}

static NTSTATUS BuildTargetSet(const DXGK_VIDPN_INTERFACE *vp, D3DKMDT_HVIDPN hVidPn, unsigned id,
                               unsigned onlyW, unsigned onlyH, int pin)
{
    D3DKMDT_HVIDPNTARGETMODESET hSet;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
    D3DKMDT_VIDEO_PRESENT_TARGET_MODE_ID pinId = 0;
    int havePin = 0;
    unsigned i;
    NTSTATUS st = vp->pfnCreateNewTargetModeSet(hVidPn, id, &hSet, &ti);
    if (!NT_SUCCESS(st)) { nvx_wddm_serial_puts("NVX-WDDM:   tgt CreateNewSet\n"); return st; }
    for (i = 0; i < g_NvxVidPnModeCount; ++i) {
        D3DKMDT_VIDPN_TARGET_MODE *m;
        const NvxVidPnMode *md = &g_NvxVidPnModes[i];
        if (onlyW && (md->w != onlyW || md->h != onlyH))
            continue;
        st = ti->pfnCreateNewModeInfo(hSet, &m);
        if (!NT_SUCCESS(st)) { nvx_wddm_serial_puts("NVX-WDDM:   tgt CreateNewModeInfo\n"); return st; }
        FillTargetMode(m, md, i == 0);
        if (onlyW && pin && !havePin) { pinId = m->Id; havePin = 1; }
        st = ti->pfnAddMode(hSet, m);
        if (!NT_SUCCESS(st)) {
            nvx_wddm_serial_puts("NVX-WDDM:   tgt AddMode i="); nvx_wddm_serial_hex(i); nvx_wddm_serial_puts("\n");
            ti->pfnReleaseModeInfo(hSet, m);
            return st;
        }
    }
    if (havePin) {
        st = ti->pfnPinMode(hSet, pinId);
        if (!NT_SUCCESS(st))
            return st;
    }
    st = vp->pfnAssignTargetModeSet(hVidPn, id, hSet);
    if (!NT_SUCCESS(st)) nvx_wddm_serial_puts("NVX-WDDM:   tgt AssignSet\n");
    return st;
}

/* Size of the mode pinned on the source/target mode set of the VidPN, or 0 if none. */
static void PinnedSourceSize(const DXGK_VIDPN_INTERFACE *vp, D3DKMDT_HVIDPN hVidPn, unsigned id,
                             unsigned *w, unsigned *h)
{
    D3DKMDT_HVIDPNSOURCEMODESET hSet;
    const DXGK_VIDPNSOURCEMODESET_INTERFACE *si;
    const D3DKMDT_VIDPN_SOURCE_MODE *pm = NULL;
    *w = *h = 0;
    if (!NT_SUCCESS(vp->pfnAcquireSourceModeSet(hVidPn, id, &hSet, &si)))
        return;
    if (NT_SUCCESS(si->pfnAcquirePinnedModeInfo(hSet, &pm)) && pm) {
        *w = pm->Format.Graphics.VisibleRegionSize.cx;
        *h = pm->Format.Graphics.VisibleRegionSize.cy;
        si->pfnReleaseModeInfo(hSet, pm);
    }
    vp->pfnReleaseSourceModeSet(hVidPn, hSet);
}

static void PinnedTargetSize(const DXGK_VIDPN_INTERFACE *vp, D3DKMDT_HVIDPN hVidPn, unsigned id,
                             unsigned *w, unsigned *h)
{
    D3DKMDT_HVIDPNTARGETMODESET hSet;
    const DXGK_VIDPNTARGETMODESET_INTERFACE *ti;
    const D3DKMDT_VIDPN_TARGET_MODE *pm = NULL;
    *w = *h = 0;
    if (!NT_SUCCESS(vp->pfnAcquireTargetModeSet(hVidPn, id, &hSet, &ti)))
        return;
    if (NT_SUCCESS(ti->pfnAcquirePinnedModeInfo(hSet, &pm)) && pm) {
        *w = pm->VideoSignalInfo.ActiveSize.cx;
        *h = pm->VideoSignalInfo.ActiveSize.cy;
        ti->pfnReleaseModeInfo(hSet, pm);
    }
    vp->pfnReleaseTargetModeSet(hVidPn, hSet);
}

static NTSTATUS AddHeadPath(const DXGK_VIDPNTOPOLOGY_INTERFACE *ti, D3DKMDT_HVIDPNTOPOLOGY hTopo, unsigned id)
{
    D3DKMDT_VIDPN_PRESENT_PATH *p;
    NTSTATUS st = ti->pfnCreateNewPathInfo(hTopo, &p);
    if (!NT_SUCCESS(st))
        return st;
    p->VidPnSourceId = id;
    p->VidPnTargetId = id;
    p->ImportanceOrdinal = id ? D3DKMDT_VPPI_SECONDARY : D3DKMDT_VPPI_PRIMARY;
    p->ContentTransformation.Scaling = D3DKMDT_VPPS_IDENTITY;
    p->ContentTransformation.ScalingSupport.Identity = 1;
    p->ContentTransformation.Rotation = D3DKMDT_VPPR_IDENTITY;
    p->ContentTransformation.RotationSupport.Identity = 1;
    p->VidPnTargetColorBasis = D3DKMDT_CB_SRGB;
    p->VidPnTargetColorCoeffDynamicRanges.FirstChannel = 8;
    p->VidPnTargetColorCoeffDynamicRanges.SecondChannel = 8;
    p->VidPnTargetColorCoeffDynamicRanges.ThirdChannel = 8;
    p->VidPnTargetColorCoeffDynamicRanges.FourthChannel = 0;
    p->Content = D3DKMDT_VPPC_GRAPHICS;
    p->CopyProtection.CopyProtectionType = D3DKMDT_VPPMT_NOPROTECTION;
    p->GammaRamp.Type = D3DDDI_GAMMARAMP_DEFAULT;
    st = ti->pfnAddPath(hTopo, p);
    if (!NT_SUCCESS(st))
        ti->pfnReleasePathInfo(hTopo, p);
    return st;
}

/* Builds the default topology (one path per head) when the VidPN has none. */
static NTSTATUS EnsurePath(const DXGK_VIDPN_INTERFACE *vp, D3DKMDT_HVIDPN hVidPn)
{
    D3DKMDT_HVIDPNTOPOLOGY hTopo;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *ti;
    SIZE_T paths = 0;
    unsigned id;
    NTSTATUS st = vp->pfnGetTopology(hVidPn, &hTopo, &ti);
    if (!NT_SUCCESS(st))
        return st;
    st = ti->pfnGetNumPaths(hTopo, &paths);
    if (!NT_SUCCESS(st))
        return st;
    nvx_wddm_serial_puts("NVX-WDDM:   topology paths="); nvx_wddm_serial_hex(paths); nvx_wddm_serial_puts("\n");
    if (paths)
        return STATUS_SUCCESS;
    for (id = 0; id < g_NvxHeadCount; ++id) {
        st = AddHeadPath(ti, hTopo, id);
        nvx_wddm_serial_puts("NVX-WDDM:   add path st="); nvx_wddm_serial_hex((ULONG)st); nvx_wddm_serial_puts("\n");
        if (!NT_SUCCESS(st))
            return st;
    }
    return st;
}

/* Does the VidPN topology contain the path head->head? */
static int HasPath(const DXGK_VIDPN_INTERFACE *vp, D3DKMDT_HVIDPN hVidPn, unsigned id)
{
    D3DKMDT_HVIDPNTOPOLOGY hTopo;
    const DXGK_VIDPNTOPOLOGY_INTERFACE *ti;
    const D3DKMDT_VIDPN_PRESENT_PATH *p = NULL;
    if (!NT_SUCCESS(vp->pfnGetTopology(hVidPn, &hTopo, &ti)))
        return 0;
    if (!NT_SUCCESS(ti->pfnAcquirePathInfo(hTopo, id, id, &p)) || !p)
        return 0;
    ti->pfnReleasePathInfo(hTopo, p);
    return 1;
}

long NvxVidPnIsSupported(void *dxgk, void *arg)
{
    DXGKARG_ISSUPPORTEDVIDPN *a = (DXGKARG_ISSUPPORTEDVIDPN *)arg;
    (void)dxgk;
    if (a)
        a->IsVidPnSupported = TRUE;
    return STATUS_SUCCESS;
}

long NvxVidPnEnumCofunc(void *dxgk, void *arg, unsigned *outW, unsigned *outH)
{
    const DXGKARG_ENUMVIDPNCOFUNCMODALITY *a = (const DXGKARG_ENUMVIDPNCOFUNCMODALITY *)arg;
    const DXGK_VIDPN_INTERFACE *vp;
    unsigned id;
    NTSTATUS st = GetVidPn(dxgk, a->hConstrainingVidPn, &vp);
    if (!NT_SUCCESS(st))
        return st;
    st = EnsurePath(vp, a->hConstrainingVidPn);
    if (!NT_SUCCESS(st)) {
        nvx_wddm_serial_puts("NVX-WDDM:   EnsurePath failed st="); nvx_wddm_serial_hex((unsigned)st); nvx_wddm_serial_puts("\n");
        return st;
    }
    if (outW) *outW = 0;
    if (outH) *outH = 0;
    for (id = 0; id < g_NvxHeadCount; ++id) {
        unsigned sw, sh, tw, th, cw = 0, ch = 0;
        int srcPinned, tgtPinned;
        if (!HasPath(vp, a->hConstrainingVidPn, id))
            continue;
        PinnedSourceSize(vp, a->hConstrainingVidPn, id, &sw, &sh);
        PinnedTargetSize(vp, a->hConstrainingVidPn, id, &tw, &th);
        srcPinned = sw && FindMode(sw, sh) >= 0;
        tgtPinned = tw && FindMode(tw, th) >= 0;
        nvx_wddm_serial_puts("NVX-WDDM:   enum head="); nvx_wddm_serial_hex(id);
        nvx_wddm_serial_puts(" pivot="); nvx_wddm_serial_hex((unsigned)a->EnumPivotType);
        nvx_wddm_serial_puts(" src="); nvx_wddm_serial_hex(((unsigned long long)sw << 32) | sh);
        nvx_wddm_serial_puts(" tgt="); nvx_wddm_serial_hex(((unsigned long long)tw << 32) | th);
        nvx_wddm_serial_puts("\n");
        if (srcPinned) { cw = sw; ch = sh; }
        else if (tgtPinned) { cw = tw; ch = th; }
        st = STATUS_SUCCESS;
        if (!SourceSetPopulated(vp, a->hConstrainingVidPn, id))
            st = BuildSourceSet(vp, a->hConstrainingVidPn, id, cw, ch, srcPinned);
        if (NT_SUCCESS(st) && !TargetSetPopulated(vp, a->hConstrainingVidPn, id))
            st = BuildTargetSet(vp, a->hConstrainingVidPn, id, cw, ch, tgtPinned);
        if (!NT_SUCCESS(st)) {
            nvx_wddm_serial_puts("NVX-WDDM:   build sets failed head="); nvx_wddm_serial_hex(id);
            nvx_wddm_serial_puts(" st="); nvx_wddm_serial_hex((unsigned)st); nvx_wddm_serial_puts("\n");
            return st;
        }
        if (id == 0) {
            if (outW) *outW = cw;
            if (outH) *outH = ch;
        }
    }
    return STATUS_SUCCESS;
}

long NvxVidPnRecommendFunctional(void *dxgk, void *arg, unsigned *outW, unsigned *outH)
{
    const DXGKARG_RECOMMENDFUNCTIONALVIDPN *a = (const DXGKARG_RECOMMENDFUNCTIONALVIDPN *)arg;
    const DXGK_VIDPN_INTERFACE *vp;
    const NvxVidPnMode *pref = &g_NvxVidPnModes[0];
    NTSTATUS st = GetVidPn(dxgk, a->hRecommendedFunctionalVidPn, &vp);
    if (!NT_SUCCESS(st))
        return st;
    st = EnsurePath(vp, a->hRecommendedFunctionalVidPn);
    if (!NT_SUCCESS(st))
        return st;
    {
        unsigned id;
        for (id = 0; id < g_NvxHeadCount && NT_SUCCESS(st); ++id) {
            if (!HasPath(vp, a->hRecommendedFunctionalVidPn, id))
                continue;
            st = BuildSourceSet(vp, a->hRecommendedFunctionalVidPn, id, pref->w, pref->h, 1);
            if (NT_SUCCESS(st))
                st = BuildTargetSet(vp, a->hRecommendedFunctionalVidPn, id, pref->w, pref->h, 1);
        }
    }
    if (outW) *outW = pref->w;
    if (outH) *outH = pref->h;
    return st;
}

long NvxVidPnRecommendTopology(void *dxgk, void *arg)
{
    const DXGKARG_RECOMMENDVIDPNTOPOLOGY *a = (const DXGKARG_RECOMMENDVIDPNTOPOLOGY *)arg;
    const DXGK_VIDPN_INTERFACE *vp;
    NTSTATUS st = GetVidPn(dxgk, a->hVidPn, &vp);
    if (!NT_SUCCESS(st))
        return st;
    st = EnsurePath(vp, a->hVidPn);
    /* Recommending a topology is optional. Vista rejects our added path (VIDPN_MODALITY_NOT_SUPPORTED) and then stops the
     * adapter, so report "no recommendation" and let dxgkrnl build the topology itself, as it does on Windows 7. */
    if (!NT_SUCCESS(st))
        return (long)0xC01E031A; /* STATUS_GRAPHICS_NO_RECOMMENDED_VIDPN_TOPOLOGY */
    return st;
}

long NvxVidPnCommit(void *dxgk, void *arg, unsigned *outW, unsigned *outH)
{
    const DXGKARG_COMMITVIDPN *a = (const DXGKARG_COMMITVIDPN *)arg;
    const DXGK_VIDPN_INTERFACE *vp;
    unsigned w, h;
    NTSTATUS st = GetVidPn(dxgk, a->hFunctionalVidPn, &vp);
    if (!NT_SUCCESS(st))
        return st;
    {
        unsigned id;
        for (id = 0; id < 2; ++id) {
            g_NvxCommitW[id] = g_NvxCommitH[id] = 0;
            if (id < g_NvxHeadCount && HasPath(vp, a->hFunctionalVidPn, id))
                PinnedSourceSize(vp, a->hFunctionalVidPn, id, &g_NvxCommitW[id], &g_NvxCommitH[id]);
        }
    }
    w = g_NvxCommitW[0]; h = g_NvxCommitH[0];
    if (outW) *outW = w;
    if (outH) *outH = h;
    return STATUS_SUCCESS;
}

/* 128-byte EDID 1.3 (VESA DMT, native 2560x1440@60 (reduced blanking), 1280x720 and 1024x768 also listed). */
static void BuildEdid(unsigned char *e, unsigned uid)
{
    static const unsigned char head[] = {
        0x00,0xFF,0xFF,0xFF,0xFF,0xFF,0xFF,0x00,
        0x3A,0xD8,                         /* "NVX" */
        0x01,0x00, 0x01,0x00,0x00,0x00,    /* product, serial (byte 12 = uid) */
        0x01,0x20,                         /* week 1, year 2022 */
        0x01,0x03,                         /* EDID 1.3 */
        0x80,0x35,0x1E,0x78,0x0A,          /* digital, 53x30 cm, gamma 2.2, RGB + preferred timing */
        0xEE,0x91,0xA3,0x54,0x4C,0x99,0x26,0x0F,0x50,0x54,
        0x00,0x00,0x08,                    /* established: 1024x768@60 */
        0x81,0xC0,                         /* 1280x720@60 16:9 */
        0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01,0x01
    };
    static const unsigned char dtd[18] = {
        0x56,0x5E,0x00,0xA0,0xA0,0xA0,0x29,0x50,0x30,0x20,0x35,0x00,0x55,0x50,0x21,0x00,0x00,0x1A
    };
    static const unsigned char name[18] = {
        0,0,0,0xFC,0,'N','V','X',' ','D','i','s','p','l','a','y','\n',' '
    };
    static const unsigned char range[18] = {
        0,0,0,0xFD,0,0x3B,0x3D,0x1F,0x5F,0x19,0x0A,0x20,0x20,0x20,0x20,0x20,0x20,0x00
    };
    static const unsigned char dummy[18] = { 0,0,0,0x10,0 };
    unsigned i, sum = 0;
    for (i = 0; i < 128; ++i) e[i] = 0;
    for (i = 0; i < sizeof(head); ++i) e[i] = head[i];
    for (i = 0; i < 18; ++i) { e[0x36 + i] = dtd[i]; e[0x48 + i] = name[i]; e[0x5A + i] = range[i]; e[0x6C + i] = dummy[i]; }
    e[12] = (unsigned char)(1 + uid);
    for (i = 0; i < 127; ++i) sum += e[i];
    e[127] = (unsigned char)(256 - (sum & 0xFF));
}

long NvxVidPnQueryEdid(unsigned uid, unsigned offset, unsigned length, unsigned char *buffer)
{
    unsigned char edid[128];
    unsigned i;
    if (offset >= 128)
        return (long)0xC01E0585L; /* STATUS_GRAPHICS_MONITOR_NO_MORE_DESCRIPTOR_DATA */
    BuildEdid(edid, uid);
    for (i = 0; i < length && offset + i < 128; ++i)
        buffer[i] = edid[offset + i];
    return STATUS_SUCCESS;
}

/* Supplies the monitor's source modes (what Display Settings lists) from the driver table. */
long NvxVidPnRecommendMonitorModes(void *dxgk, void *arg)
{
    const DXGKARG_RECOMMENDMONITORMODES *a = (const DXGKARG_RECOMMENDMONITORMODES *)arg;
    const DXGK_MONITORSOURCEMODESET_INTERFACE *mi;
    unsigned i, added = 0;
    (void)dxgk;
    if (!a || !a->pMonitorSourceModeSetInterface)
        return STATUS_INVALID_PARAMETER;
    mi = a->pMonitorSourceModeSetInterface;
    for (i = 0; i < g_NvxVidPnModeCount; ++i) {
        D3DKMDT_MONITOR_SOURCE_MODE *m;
        const NvxVidPnMode *md = &g_NvxVidPnModes[i];
        NTSTATUS st = mi->pfnCreateNewModeInfo(a->hMonitorSourceModeSet, &m);
        if (!NT_SUCCESS(st))
            break;
        {
            D3DKMDT_VIDEO_SIGNAL_INFO *s = &m->VideoSignalInfo;
            s->VideoStandard = D3DKMDT_VSS_VESA_DMT;
            s->TotalSize.cx = md->htotal;
            s->TotalSize.cy = md->vtotal;
            s->ActiveSize.cx = md->w;
            s->ActiveSize.cy = md->h;
            s->VSyncFreq.Numerator = md->hz;
            s->VSyncFreq.Denominator = 1;
            s->HSyncFreq.Numerator = md->hz * md->vtotal;
            s->HSyncFreq.Denominator = 1;
            s->PixelRate = (SIZE_T)md->hz * md->htotal * md->vtotal;
            s->ScanLineOrdering = D3DDDI_VSSLO_PROGRESSIVE;
        }
        m->ColorBasis = D3DKMDT_CB_SRGB;
        m->ColorCoeffDynamicRanges.FirstChannel = 8;
        m->ColorCoeffDynamicRanges.SecondChannel = 8;
        m->ColorCoeffDynamicRanges.ThirdChannel = 8;
        m->ColorCoeffDynamicRanges.FourthChannel = 0;
        m->Origin = D3DKMDT_MCO_DRIVER;
        m->Preference = (i == 0) ? D3DKMDT_MP_PREFERRED : D3DKMDT_MP_NOTPREFERRED;
        st = mi->pfnAddMode(a->hMonitorSourceModeSet, m);
        if (!NT_SUCCESS(st)) {
            mi->pfnReleaseModeInfo(a->hMonitorSourceModeSet, m);
            nvx_wddm_serial_puts("NVX-WDDM:   monitor AddMode failed st="); nvx_wddm_serial_hex((unsigned)st); nvx_wddm_serial_puts("\n");
            break;
        }
        added++;
    }
    nvx_wddm_serial_puts("NVX-WDDM:   monitor modes added="); nvx_wddm_serial_hex(added); nvx_wddm_serial_puts("\n");
    return STATUS_SUCCESS;
}
