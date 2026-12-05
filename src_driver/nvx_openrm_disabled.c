/* Explicit fail-closed paths for features outside the XP profile. */
#include <rmconfig.h>

#if defined(NVX_OPENRM_FULL_RM) && !RMCFG_MODULE_CONF_COMPUTE
#include <g_device_nvoc.h>
#include <g_ccsl_nvoc.h>
#include <g_hypervisor_nvoc.h>
#include <g_os_nvoc.h>
#include <g_subdevice_nvoc.h>
#include <kernel/gpu/gpu_fabric_probe.h>
#include <kernel/gpu/nvlink/common_nvlink.h>
#include <g_kernel_nvlink_nvoc.h>

NV_STATUS ccslSign_IMPL(pCcslContext ctx, NvU32 bufferSize,
                        const NvU8 *inputBuffer, NvU8 *authTagBuffer)
{
    (void)ctx;
    (void)bufferSize;
    (void)inputBuffer;
    (void)authTagBuffer;
    return NV_ERR_NOT_SUPPORTED;
}

NV_STATUS ccslContextInitViaChannel_IMPL(pCcslContext *ctx, NvHandle client,
                                         NvHandle channel)
{
    (void)client;
    (void)channel;
    if (ctx)
        *ctx = NULL;
    return NV_ERR_NOT_SUPPORTED;
}

void ccslContextClear_IMPL(pCcslContext ctx)
{
    /* Context creation is unavailable in this profile; a non-null value
     * indicates a violated feature gate and is deliberately not freed here. */
    NV_ASSERT(ctx == NULL);
}

NV_STATUS ccslRotateIv_IMPL(pCcslContext ctx, NvU8 direction)
{ (void)ctx; (void)direction; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS ccslEncryptWithIv_IMPL(pCcslContext ctx, NvU32 bytes,
    const NvU8 *input, NvU8 *iv, const NvU8 *aad, NvU32 aadBytes,
    NvU8 *output, NvU8 *tag)
{
    (void)ctx; (void)bytes; (void)input; (void)iv; (void)aad;
    (void)aadBytes; (void)output; (void)tag;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS ccslEncrypt_KERNEL(pCcslContext ctx, NvU32 bytes,
    const NvU8 *input, const NvU8 *aad, NvU32 aadBytes, NvU8 *output,
    NvU8 *tag)
{
    (void)ctx; (void)bytes; (void)input; (void)aad; (void)aadBytes;
    (void)output; (void)tag;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS ccslDecrypt_KERNEL(pCcslContext ctx, NvU32 bytes,
    const NvU8 *input, const NvU8 *iv, const NvU8 *aad, NvU32 aadBytes,
    NvU8 *output, const NvU8 *tag)
{
    (void)ctx; (void)bytes; (void)input; (void)iv; (void)aad;
    (void)aadBytes; (void)output; (void)tag;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS ccslIncrementIv_IMPL(pCcslContext ctx, NvU8 direction,
                               NvU64 increment, NvU8 *iv)
{ (void)ctx; (void)direction; (void)increment; (void)iv; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS ccslQueryMessagePool_IMPL(pCcslContext ctx, NvU8 direction,
                                    NvU64 *messageNum)
{ (void)ctx; (void)direction; if (messageNum) *messageNum = 0; return NV_ERR_NOT_SUPPORTED; }

NvBool hypervisorIsVgxHyper_IMPL(void)
{
    return NV_FALSE;
}

NV_STATUS hypervisorInjectInterrupt_IMPL(struct OBJHYPERVISOR *hypervisor,
                                         VGPU_NS_INTR *interrupt)
{
    (void)hypervisor;
    (void)interrupt;
    return NV_ERR_NOT_SUPPORTED;
}

#if !defined(NVX_OPENRM_HAS_UPSTREAM_DYNAMIC_POWER)
NvU32 osGetDynamicPowerSupportMask(void)
{
    return 0;
}

NV_STATUS osRefGpuAccessNeeded(OS_GPU_INFO *osGpuInfo)
{
    return osGpuInfo ? NV_OK : NV_ERR_INVALID_ARGUMENT;
}

void osUnrefGpuAccessNeeded(OS_GPU_INFO *osGpuInfo)
{
    (void)osGpuInfo;
}

void osClientGcoffDisallowRefcount(OS_GPU_INFO *osGpuInfo, NvBool disallow)
{
    (void)osGpuInfo;
    (void)disallow;
}
#endif

#if !defined(NVX_OPENRM_HAS_UPSTREAM_OSAPI)
void osHandleDeferredRecovery(OBJGPU *gpu)
{
    (void)gpu;
}

NvBool osIsSwPreInitOnly(OS_GPU_INFO *osGpuInfo)
{
    (void)osGpuInfo;
    return NV_FALSE;
}
#endif /* !NVX_OPENRM_HAS_UPSTREAM_OSAPI */

NV_STATUS subdeviceCtrlCmdBusGetNvlinkCaps_IMPL(struct Subdevice *subdevice,
    NV2080_CTRL_CMD_NVLINK_GET_NVLINK_CAPS_PARAMS *params)
{ (void)subdevice; (void)params; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS subdeviceCtrlCmdBusGetNvlinkStatus_IMPL(struct Subdevice *subdevice,
    NV2080_CTRL_CMD_NVLINK_GET_NVLINK_STATUS_PARAMS *params)
{ (void)subdevice; (void)params; return NV_ERR_NOT_SUPPORTED; }
#if !defined(NVX_OPENRM_HAS_UPSTREAM_DYNAMIC_POWER)
NV_STATUS subdeviceCtrlCmdOsUnixGc6BlockerRefCnt_IMPL(
    struct Subdevice *subdevice,
    NV2080_CTRL_OS_UNIX_GC6_BLOCKER_REFCNT_PARAMS *params)
{ (void)subdevice; (void)params; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS subdeviceCtrlCmdOsUnixAllowDisallowGcoff_IMPL(
    struct Subdevice *subdevice,
    NV2080_CTRL_OS_UNIX_ALLOW_DISALLOW_GCOFF_PARAMS *params)
{ (void)subdevice; (void)params; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS subdeviceCtrlCmdOsUnixAudioDynamicPower_IMPL(
    struct Subdevice *subdevice,
    NV2080_CTRL_OS_UNIX_AUDIO_DYNAMIC_POWER_PARAMS *params)
{ (void)subdevice; (void)params; return NV_ERR_NOT_SUPPORTED; }
#endif /* !NVX_OPENRM_HAS_UPSTREAM_DYNAMIC_POWER */
NV_STATUS subdeviceCtrlCmdOsUnixVidmemPersistenceStatus_IMPL(
    struct Subdevice *subdevice,
    NV2080_CTRL_OS_UNIX_VIDMEM_PERSISTENCE_STATUS_PARAMS *params)
{ (void)subdevice; (void)params; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS subdeviceCtrlCmdOsUnixUpdateTgpStatus_IMPL(
    struct Subdevice *subdevice,
    NV2080_CTRL_OS_UNIX_UPDATE_TGP_STATUS_PARAMS *params)
{ (void)subdevice; (void)params; return NV_ERR_NOT_SUPPORTED; }

NV_STATUS deviceCtrlCmdOsUnixVTSwitch_IMPL(
    struct Device *device, NV0080_CTRL_OS_UNIX_VT_SWITCH_PARAMS *params)
{ (void)device; (void)params; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS deviceCtrlCmdOsUnixVTGetFBInfo_IMPL(
    struct Device *device, NV0080_CTRL_OS_UNIX_VT_GET_FB_INFO_PARAMS *params)
{ (void)device; (void)params; return NV_ERR_NOT_SUPPORTED; }

NV_STATUS nvlinkCtrlCmdBusGetNvlinkCaps(OBJGPU *gpu,
    NV2080_CTRL_CMD_NVLINK_GET_NVLINK_CAPS_PARAMS *params)
{ (void)gpu; (void)params; return NV_ERR_NOT_SUPPORTED; }

NV_STATUS knvlinkInbandMsgCallbackDispatcher_IMPL(OBJGPU *gpu,
    struct KernelNvlink *nvlink, NvU32 bytes, NvU8 *message)
{ (void)gpu; (void)nvlink; (void)bytes; (void)message; return NV_ERR_NOT_SUPPORTED; }

NvBool gpuFabricProbeIsSupported(OBJGPU *gpu)
{ (void)gpu; return NV_FALSE; }
NvBool gpuFabricProbeIsReceived(GPU_FABRIC_PROBE_INFO_KERNEL *info)
{ (void)info; return NV_FALSE; }
NV_STATUS gpuFabricProbeStart(OBJGPU *gpu,
    GPU_FABRIC_PROBE_INFO_KERNEL **info)
{ (void)gpu; if (info) *info = NULL; return NV_ERR_NOT_SUPPORTED; }
void gpuFabricProbeStop(GPU_FABRIC_PROBE_INFO_KERNEL *info) { (void)info; }
void gpuFabricProbeSuspend(GPU_FABRIC_PROBE_INFO_KERNEL *info) { (void)info; }
NV_STATUS gpuFabricProbeResume(GPU_FABRIC_PROBE_INFO_KERNEL *info)
{ (void)info; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS gpuFabricProbeGetNumProbeReqs(GPU_FABRIC_PROBE_INFO_KERNEL *info,
                                        NvU64 *count)
{ (void)info; if (count) *count = 0; return NV_ERR_NOT_SUPPORTED; }
NvBool gpuFabricProbeIsSuccess(GPU_FABRIC_PROBE_INFO_KERNEL *info)
{ (void)info; return NV_FALSE; }
NV_STATUS gpuFabricProbeGetFmStatus(GPU_FABRIC_PROBE_INFO_KERNEL *info)
{ (void)info; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS gpuFabricProbeGetClusterUuid(GPU_FABRIC_PROBE_INFO_KERNEL *info,
                                        NvUuid *uuid)
{ (void)info; if (uuid) portMemSet(uuid, 0, sizeof(*uuid)); return NV_ERR_NOT_SUPPORTED; }
NV_STATUS gpuFabricProbeGetFabricPartitionId(
    GPU_FABRIC_PROBE_INFO_KERNEL *info, NvU16 *partition)
{ (void)info; if (partition) *partition = 0; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS gpuFabricProbeGetfmCaps(GPU_FABRIC_PROBE_INFO_KERNEL *info,
                                  NvU64 *caps)
{ (void)info; if (caps) *caps = 0; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS gpuFabricProbeSetBwMode(NvU8 mode)
{ (void)mode; return NV_ERR_NOT_SUPPORTED; }

#endif
