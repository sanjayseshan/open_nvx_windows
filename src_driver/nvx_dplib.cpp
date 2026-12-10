/* XP adapter for NVIDIA's upstream DisplayPort library. */
#include <xmmintrin.h>
#include <stdint.h>
#include <nvtypes.h>
#include <dp_connector.h>
#include <dp_evoadapter.h>
#include <dp_timer.h>
#include "nvx_dplib.h"
#include "nvx_dplib_timer.h"

extern "C" void *nvx_rm_alloc(NvLength bytes);
extern "C" void nvx_rm_free(void *pointer);
extern "C" void LogStr(const char *text);
namespace {

struct NvxDplibTimer : DisplayPort::RawTimer {
    void queueCallback(DisplayPort::RawTimer::Callback *callback,
                       int milliseconds) override
    {
        static volatile LONG traceCount;
        LONG traceSlot = __sync_fetch_and_add(&traceCount, 1);
        if (!callback || milliseconds < 0 || !timerHandle) return;
        if (traceSlot < 16) {
            LogStr("NVX [DPLIB-TIMER]: queue self=");
            LogHex((NvU64)(uintptr_t)this);
            LogStr(" callback=");
            LogHex((NvU64)(uintptr_t)callback);
            LogStr(" delay-ms=");
            LogHex((NvU64)(NvU32)milliseconds);
            LogStr("\n");
        }
        if (!nvx_dplib_timer_queue(timerHandle, timerThunk, callback,
                                  (ULONG)milliseconds)) {
            VideoPortDebugPrint(Error,
                "NVX [DPLIB]: XP timer could not queue callback.\n");
        }
    }
    NvU64 getTimeUs() override
    {
        return nvx_dplib_time_us();
    }
    void sleep(int milliseconds) override
    {
        if (milliseconds > 0)
            VideoPortStallExecution((ULONG)milliseconds * 1000U);
    }

    NvxDplibTimer() : timerHandle(nvx_dplib_timer_create())
    {
    }

    ~NvxDplibTimer() override
    {
        nvx_dplib_timer_destroy(timerHandle);
    }

private:
    static void timerThunk(void *context)
    {
        static volatile LONG traceCount;
        DisplayPort::RawTimer::Callback *callback;
        LONG traceSlot = __sync_fetch_and_add(&traceCount, 1);
        callback = (DisplayPort::RawTimer::Callback *)context;
        if (traceSlot < 16) {
            LogStr("NVX [DPLIB-TIMER]: thunk expired=");
            LogHex((NvU64)(uintptr_t)callback);
            if (callback) {
                LogStr(" vtable=");
                LogHex((NvU64)*(const NvU32 *)(const void *)callback);
            }
            LogStr("\n");
        }
        if (callback) callback->expired();
        if (traceSlot < 16)
            LogStr("NVX [DPLIB-TIMER]: expired callback returned\n");
    }

    void *timerHandle;
};

struct NvxDplibSink : DisplayPort::Connector::EventSink {
    PNVX_DEVICE_EXTENSION owner;
    ULONG displayId;
    NvxDplibSink(PNVX_DEVICE_EXTENSION o, ULONG id) : owner(o), displayId(id) {}

    void newDevice(DisplayPort::Device *device) override
    {
        ULONG i, bytes;
        if (!owner || !device) return;
        bytes = device->getEDIDSize();
        if (!bytes || bytes > sizeof(owner->MonitorEdid[0])) return;
        for (i = 0; i < owner->MonitorCount && i < 8; ++i) {
            if (owner->MonitorIds[i] != displayId) continue;
            if (device->getEDID((char *)owner->MonitorEdid[i], bytes))
                owner->MonitorEdidBytes[i] = bytes;
            break;
        }
        VideoPortDebugPrint(Info,
            "NVX [DPLIB]: upstream discovered DP sink id=0x%08lx edid=%lu bytes.\n",
            displayId, bytes);
    }
    void lostDevice(DisplayPort::Device *) override
    {
        VideoPortDebugPrint(Info,
            "NVX [DPLIB]: upstream DP sink removed id=0x%08lx.\n", displayId);
    }
    void notifyMustDisconnect(DisplayPort::Group *) override
    {
        VideoPortDebugPrint(Error,
            "NVX [DPLIB]: upstream DP discovery requires a head detach id=0x%08lx.\n",
            displayId);
    }
    void notifyDetectComplete() override
    {
        VideoPortDebugPrint(Info,
            "NVX [DPLIB]: upstream DP discovery completed id=0x%08lx.\n",
            displayId);
    }
    void bandwidthChangeNotification(DisplayPort::Device *, bool) override {}
    void notifyZombieStateChange(DisplayPort::Device *, bool) override {}
    void notifyCableOkStateChange(DisplayPort::Device *, bool) override {}
    void notifyHDCPCapDone(DisplayPort::Device *, bool) override {}
    void notifyMCCSEvent(DisplayPort::Device *) override {}
};

struct NvxDplibProvider : DisplayPort::EvoInterface {
    PNVX_DEVICE_EXTENSION owner;
    ULONG displayId;
    ULONG sor;
    ULONG link;

    NvxDplibProvider(PNVX_DEVICE_EXTENSION o, ULONG id, ULONG s, ULONG l,
                     ULONG) : owner(o), displayId(id), sor(s), link(l) {}

    NvU32 rmControl0073(NvU32 command, void *params, NvU32 bytes) override
    {
        BOOLEAN ok = nvx_openrm_core_control(owner, owner->GspDisplayHandle,
                                             command, params, bytes);
        if (!ok) {
            LogStr("NVX [DPLIB]: RM 0073 control failed cmd=");
            LogHex(command);
            LogStr(" display=");
            LogHex(displayId);
            LogStr(" bytes=");
            LogHex(bytes);
            LogStr("\n");
        }
        return ok ? NV_OK : NV_ERR_GENERIC;
    }
    NvU32 rmControl5070(NvU32 command, void *params, NvU32 bytes) override
    {
        if (!owner->NativeDisplayHandle ||
            !nvx_openrm_core_control(owner, owner->NativeDisplayHandle,
                                     command, params, bytes)) {
            LogStr("NVX [DPLIB]: RM 5070 control failed cmd=");
            LogHex(command);
            LogStr(" display=");
            LogHex(displayId);
            LogStr(" bytes=");
            LogHex(bytes);
            LogStr("\n");
            return NV_ERR_GENERIC;
        }
        return NV_OK;
    }
    NvU32 getSubdeviceIndex() override { return 0; }
    NvU32 getDisplayId() override { return displayId; }
    NvU32 getSorIndex() override { return sor; }
    NvU32 getLinkIndex() override { return link; }
    bool isInbandStereoSignalingSupported() override { return false; }
};

struct NvxDplibConnector {
    PNVX_DEVICE_EXTENSION owner;
    ULONG displayId;
    NvxDplibProvider *provider;
    NvxDplibTimer *rawTimer;
    DisplayPort::Timer *timer;
    NvxDplibSink *sink;
    DisplayPort::MainLink *mainLink;
    DisplayPort::AuxBus *auxBus;
    DisplayPort::Connector *connector;
    DisplayPort::Group *headGroups[4];
    BOOLEAN resumed;
};

struct NvxDplibState {
    NvxDplibConnector *connectors[8];
};

static NvxDplibState *getState(PNVX_DEVICE_EXTENSION owner, bool createState)
{
    NvxDplibState *state;
    if (!owner) return NULL;
    state = (NvxDplibState *)owner->OpenRmDplibState;
    if (!state && createState) {
        state = (NvxDplibState *)nvx_rm_alloc(sizeof(*state));
        if (!state) {
            LogStr("NVX [DPLIB-DIAG]: state allocation failed.\n");
            return NULL;
        }
        VideoPortZeroMemory(state, sizeof(*state));
        owner->OpenRmDplibState = state;
        LogStr("NVX [DPLIB-DIAG]: state allocated.\n");
    }
    return state;
}

static NvxDplibConnector *create(PNVX_DEVICE_EXTENSION owner, ULONG index)
{
    NvxDplibConnector *c;
    if (index >= owner->MonitorCount ||
        !NvxIsDisplayPortProtocol(owner->MonitorProtocol[index]))
        return NULL;
    c = (NvxDplibConnector *)nvx_rm_alloc(sizeof(*c));
    if (!c) {
        LogStr("NVX [DPLIB-DIAG]: connector allocation failed.\n");
        return NULL;
    }
    VideoPortZeroMemory(c, sizeof(*c));
    c->owner = owner;
    c->displayId = owner->MonitorIds[index];
    c->provider = new NvxDplibProvider(owner, c->displayId,
        owner->MonitorSor[index], NvxDisplayPortLink(owner->MonitorProtocol[index]),
        owner->MonitorProtocol[index]);
    c->rawTimer = new NvxDplibTimer();
    if (c->rawTimer) c->timer = new DisplayPort::Timer(c->rawTimer);
    c->sink = new NvxDplibSink(owner, c->displayId);
    if (c->provider && c->timer) {
        c->mainLink = DisplayPort::MakeEvoMainLink(c->provider, c->timer);
        c->auxBus = DisplayPort::MakeEvoAuxBus(c->provider, c->timer);
    }
    if (!c->provider) LogStr("NVX [DPLIB-DIAG]: provider allocation failed.\n");
    if (!c->rawTimer) LogStr("NVX [DPLIB-DIAG]: raw timer allocation failed.\n");
    if (!c->timer) LogStr("NVX [DPLIB-DIAG]: wrapped timer allocation failed.\n");
    if (!c->sink) LogStr("NVX [DPLIB-DIAG]: event sink allocation failed.\n");
    if (c->provider && c->timer && !c->mainLink)
        LogStr("NVX [DPLIB-DIAG]: EVO main-link creation failed.\n");
    if (c->provider && c->timer && !c->auxBus)
        LogStr("NVX [DPLIB-DIAG]: EVO AUX-bus creation failed.\n");
    if (c->mainLink && c->auxBus && c->sink)
        c->connector = DisplayPort::createConnector(c->mainLink, c->auxBus,
                                                     c->timer, c->sink);
    if (!c->connector) {
        LogStr("NVX [DPLIB-DIAG]: connector creation failed.\n");
        if (c->auxBus) delete c->auxBus;
        if (c->mainLink) delete c->mainLink;
        if (c->sink) delete c->sink;
        if (c->timer) delete c->timer;
        if (c->rawTimer) delete c->rawTimer;
        if (c->provider) delete c->provider;
        nvx_rm_free(c);
        return NULL;
    }
    c->connector->setPolicyAssessLinkSafely(true);
    return c;
}

static void destroy(NvxDplibConnector *c)
{
    ULONG head;
    if (!c) return;
    if (c->connector) {
        for (head = 0; head < 4; ++head) {
            if (!c->headGroups[head]) continue;
            c->connector->notifyDetachBegin(c->headGroups[head]);
            c->connector->notifyDetachEnd();
            c->headGroups[head]->destroy();
            c->headGroups[head] = NULL;
        }
    }
    if (c->connector) c->connector->destroy();
    delete c->auxBus;
    delete c->mainLink;
    delete c->sink;
    delete c->timer;
    delete c->rawTimer;
    delete c->provider;
    nvx_rm_free(c);
}

} // namespace

extern "C" BOOLEAN nvx_dplib_initialize(PNVX_DEVICE_EXTENSION owner)
{
    NvxDplibState *state = getState(owner, true);
    ULONG i;
    if (!owner || !owner->OpenRmLifecycleState || !state) {
        LogStr("NVX [DPLIB-DIAG]: initialization prerequisites missing.\n");
        return FALSE;
    }
    for (i = 0; i < owner->MonitorCount && i < 8; ++i) {
        if (!NvxIsDisplayPortProtocol(owner->MonitorProtocol[i])) continue;
        if (!state->connectors[i]) state->connectors[i] = create(owner, i);
        if (!state->connectors[i]) {
            LogStr("NVX [DPLIB-DIAG]: connector setup failed for display.\n");
            return FALSE;
        }
        /* Initial state is established by the same DPLib discovery path used
           for hotplug. resume() will run DP/AUX discovery and link policy. */
        if (!state->connectors[i]->resumed) {
            DisplayPort::Group *firmwareGroup =
                state->connectors[i]->connector->resume(
                false, false, true, false, 0, false, false, false);
            state->connectors[i]->resumed = TRUE;
            /* resume() returns a group only when firmwareDPActive was true.
               A null group is expected here: firmwareDPActive is false and
               the connector is asked to discover the attached sink. */
            LogStr(firmwareGroup ?
                "NVX [DPLIB-DIAG]: connector resumed with firmware group.\n" :
                "NVX [DPLIB-DIAG]: connector resumed; no firmware group expected.\n");
        }
    }
    return TRUE;
}

extern "C" VOID nvx_dplib_shutdown(PNVX_DEVICE_EXTENSION owner)
{
    NvxDplibState *state = getState(owner, false);
    ULONG i;
    if (!state) return;
    for (i = 0; i < 8; ++i) {
        destroy(state->connectors[i]);
        state->connectors[i] = NULL;
    }
    owner->OpenRmDplibState = NULL;
    nvx_rm_free(state);
}

extern "C" BOOLEAN nvx_dplib_notify(PNVX_DEVICE_EXTENSION owner,
                                      ULONG displayId, BOOLEAN connected)
{
    NvxDplibState *state = getState(owner, false);
    ULONG i;
    if (!state) return FALSE;
    for (i = 0; i < 8; ++i) {
        if (state->connectors[i] && state->connectors[i]->displayId == displayId) {
            state->connectors[i]->connector->notifyLongPulse(connected != FALSE);
            return TRUE;
        }
    }
    return FALSE;
}

extern "C" BOOLEAN nvx_dplib_attach_begin(PNVX_DEVICE_EXTENSION owner,
                                            ULONG displayId, ULONG head,
                                            const NVX_DISPLAY_TIMING *timing)
{
    NvxDplibState *state = getState(owner, false);
    ULONG i;
    NVX_EVO_RASTER raster;
    if (!owner || !state || !timing) {
        LogStr("NVX [DPLIB-MODE]: attach prerequisites missing owner/state/timing.\n");
        return FALSE;
    }
    if (!NvxEncodeEvoRaster(timing, &raster)) {
        LogStr("NVX [DPLIB-MODE]: timing cannot be encoded as EVO raster.\n");
        return FALSE;
    }
    for (i = 0; i < 8; ++i) {
        NvxDplibConnector *c = state->connectors[i];
        DisplayPort::Device *device;
        DisplayPort::Group *group = NULL;
        DisplayPort::DpModesetParams modeset;
        DisplayPort::DscParams dsc;
        BOOLEAN temporaryGroup = FALSE;
        BOOLEAN queryOk;
        if (!c || c->owner != owner || c->displayId != displayId ||
            !c->connector)
            continue;
        if (head >= 4) return FALSE;
        group = c->headGroups[head];
        if (!group) {
            group = c->connector->newGroup();
            if (!group) return FALSE;
            temporaryGroup = TRUE;
            for (device = c->connector->enumDevices(NULL); device;
                 device = c->connector->enumDevices(device)) {
                if (device->isVideoSink() && !device->isMustDisconnect() &&
                    !device->isZombie())
                    group->insert(device);
            }
        }
        if (!group->enumDevices(NULL)) {
            LogStr("NVX [DPLIB-MODE]: no upstream sink in device group display=");
            LogHex(displayId);
            LogStr(" head=");
            LogHex(head);
            LogStr(" temporary=");
            LogHex(temporaryGroup);
            LogStr("\n");
            if (temporaryGroup) group->destroy();
            return FALSE;
        }
        modeset.headIndex = head;
        modeset.colorFormat = dpColorFormat_RGB;
        modeset.modesetInfo.pixelClockHz = timing->pixelClockHz;
        modeset.modesetInfo.rasterWidth = timing->hTotal;
        modeset.modesetInfo.rasterHeight = timing->vTotal;
        modeset.modesetInfo.surfaceWidth = timing->hActive;
        modeset.modesetInfo.surfaceHeight = timing->vActive;
        modeset.modesetInfo.depth = 24;
        modeset.modesetInfo.bitsPerComponent = 8;
        modeset.modesetInfo.rasterBlankEndX = raster.blankEnd & 0xffffU;
        modeset.modesetInfo.rasterBlankStartX = raster.blankStart & 0xffffU;
        /* NVKMS always supplies connector identity to DPLib's MSA control,
           even when no MSA feature override is requested. */
        modeset.msaparams.subDeviceInstance = 0;
        modeset.msaparams.displayId = displayId;
        /* Match NVKMS timing validation. DSC is omitted until this XDDM
           modeset path can program the returned PPS into EVO. DPLib still
           selects and validates the best uncompressed link configuration. */
        dsc.forceDsc = DisplayPort::DSC_FORCE_DISABLE;
        c->connector->beginCompoundQuery();
        queryOk = c->connector->compoundQueryAttach(group, modeset, &dsc);
        queryOk = c->connector->endCompoundQuery() && queryOk;
        if (!queryOk) {
            LogStr("NVX [DPLIB-MODE]: compound timing query rejected display=");
            LogHex(displayId);
            LogStr(" head=");
            LogHex(head);
            LogStr(" clockHz=");
            LogHex(timing->pixelClockHz);
            LogStr(" raster=");
            LogHex(timing->hTotal);
            LogStr("x");
            LogHex(timing->vTotal);
            LogStr(" active=");
            LogHex(timing->hActive);
            LogStr("x");
            LogHex(timing->vActive);
            LogStr("\n");
            if (temporaryGroup) group->destroy();
            return FALSE;
        }
        if (!c->connector->notifyAttachBegin(group, modeset)) {
            LogStr("NVX [DPLIB-MODE]: notifyAttachBegin rejected display=");
            LogHex(displayId);
            LogStr(" head=");
            LogHex(head);
            LogStr(" clockHz=");
            LogHex(timing->pixelClockHz);
            LogStr(" lanes=");
            LogHex(owner->MonitorDpLaneCount[i]);
            LogStr(" linkRate=");
            LogHex(owner->MonitorDpMaxLinkRate[i]);
            LogStr("\n");
            /* Valid parameters reach DPLib's transition state before its
               link-training result is returned. Balance the failed attach. */
            c->connector->notifyAttachEnd(true);
            if (temporaryGroup) group->destroy();
            return FALSE;
        }
        c->headGroups[head] = group;
        LogStr("NVX [DPLIB-MODE]: notifyAttachBegin accepted display=");
        LogHex(displayId);
        LogStr(" head=");
        LogHex(head);
        LogStr(" clockHz=");
        LogHex(timing->pixelClockHz);
        LogStr("\n");
        return TRUE;
    }
    LogStr("NVX [DPLIB-MODE]: no connector matched display=");
    LogHex(displayId);
    LogStr(" monitorCount=");
    LogHex(owner ? owner->MonitorCount : 0);
    LogStr("\n");
    return FALSE;
}

extern "C" VOID nvx_dplib_attach_end(PNVX_DEVICE_EXTENSION owner,
                                       ULONG displayId, BOOLEAN cancelled)
{
    NvxDplibState *state = getState(owner, false);
    ULONG i;
    if (!owner || !state) return;
    for (i = 0; i < 8; ++i) {
        NvxDplibConnector *c = state->connectors[i];
        if (c && c->owner == owner && c->displayId == displayId &&
            c->connector) {
            c->connector->notifyAttachEnd(cancelled != FALSE);
            return;
        }
    }
}
