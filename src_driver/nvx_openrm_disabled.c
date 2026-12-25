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
#include <g_conf_compute_nvoc.h>
#include <g_spdm_nvoc.h>
#include <kernel/gpu/nvlink/bitvector_nvlink.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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
                                         NvHandle subdevice, NvHandle channel)
{
    (void)client;
    (void)subdevice;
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
    const NvU8 *input, const NvU8 *iv, NvU32 keyRotationId, const NvU8 *aad,
    NvU32 aadBytes, NvU8 *output, const NvU8 *tag)
{
    (void)ctx; (void)bytes; (void)input; (void)iv; (void)keyRotationId; (void)aad;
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
NV_STATUS gpuFabricProbeSetBwMode(NvU16 mode, NvBool bSync)
{ (void)mode; (void)bSync; return NV_ERR_NOT_SUPPORTED; }


/* 620 references into modules the XP profile compiles out. */
/* Upstream conf_compute.c: without trusted TDISP, allocations are forced
 * into unprotected memory. That is the non-CC answer on every NVX target. */
NvBool confComputeForceUnprotAlloc(struct OBJGPU *pGpu)
{ (void)pGpu; return NV_TRUE; }
void confComputeGetKeyRotationThreshold_IMPL(
    struct ConfidentialCompute *pConfCompute, NvU64 *pLower, NvU64 *pUpper)
{
    (void)pConfCompute;
    if (pLower) *pLower = 0;
    if (pUpper) *pUpper = 0;
}
NV_STATUS ccslContextUpdate_KERNEL(pCcslContext ctx)
{ (void)ctx; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS ccslEncryptWithRotationChecks_KERNEL(pCcslContext pCtx,
    NvU32 bufferSize, const NvU8 *inputBuffer, const NvU8 *aadBuffer,
    NvU32 aadSize, NvU8 *outputBuffer, NvU8 *authTagBuffer)
{
    (void)pCtx; (void)bufferSize; (void)inputBuffer; (void)aadBuffer;
    (void)aadSize; (void)outputBuffer; (void)authTagBuffer;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS ccslDecryptWithRotationChecks_KERNEL(pCcslContext pCtx,
    NvU32 bufferSize, const NvU8 *inputBuffer, const NvU8 *decryptIv,
    const NvU8 *aadBuffer, NvU32 aadSize, NvU8 *outputBuffer,
    const NvU8 *authTagBuffer)
{
    (void)pCtx; (void)bufferSize; (void)inputBuffer; (void)decryptIv;
    (void)aadBuffer; (void)aadSize; (void)outputBuffer; (void)authTagBuffer;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS ccslLogEncryption_IMPL(pCcslContext pCtx, NvU8 direction,
                                 NvU32 bufferSize)
{ (void)pCtx; (void)direction; (void)bufferSize; return NV_ERR_NOT_SUPPORTED; }
bool libspdm_hkdf_sha256_expand(const uint8_t *prk, size_t prk_size,
                                const uint8_t *info, size_t info_size,
                                uint8_t *out, size_t out_size)
{
    (void)prk; (void)prk_size; (void)info; (void)info_size; (void)out;
    (void)out_size;
    return false;
}

NV_STATUS spdmEstablishSession_IMPL(OBJGPU *pGpu, struct Spdm *pSpdm,
                                    NvU32 requesterId)
{ (void)pGpu; (void)pSpdm; (void)requesterId; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS spdmSetupCommunicationBuffers_IMPL(OBJGPU *pGpu, struct Spdm *pSpdm)
{ (void)pGpu; (void)pSpdm; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS spdmGetCertFromChain_IMPL(OBJGPU *pGpu, struct Spdm *pSpdm,
    const NvU8 *pCertChain, NvU32 certChainSize, NvS32 certIndex,
    const NvU8 **ppCert, NvU32 *pCertSize)
{
    (void)pGpu; (void)pSpdm; (void)pCertChain; (void)certChainSize;
    (void)certIndex; (void)ppCert; (void)pCertSize;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS spdmGetCertSerialNumber_IMPL(OBJGPU *pGpu, struct Spdm *pSpdm,
    const NvU8 *pCert, NvU32 certSize, NvU8 *pSerial, NvU32 *pSerialSize)
{
    (void)pGpu; (void)pSpdm; (void)pCert; (void)certSize; (void)pSerial;
    (void)pSerialSize;
    return NV_ERR_NOT_SUPPORTED;
}
NV_STATUS spdmVerifyDeviceCertChain_IMPL(OBJGPU *pGpu, struct Spdm *pSpdm,
    const NvU8 *pCertChain, NvU32 certChainSize)
{ (void)pGpu; (void)pSpdm; (void)pCertChain; (void)certChainSize; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS subdeviceSpdmRetrieveTranscript_IMPL(struct Subdevice *pSubdevice,
    NV2080_CTRL_INTERNAL_SPDM_RETRIEVE_TRANSCRIPT_PARAMS *pParams)
{ (void)pSubdevice; (void)pParams; return NV_ERR_NOT_SUPPORTED; }

/* NVLink (no NVLink bridge support in NVX; pKernelNvlink is always NULL). */
static NVLINK_BIT_VECTOR g_NvxEmptyNvlinkMask;
NV_STATUS knvlinkExecGspRmRpc_IMPL(struct OBJGPU *pGpu,
    struct KernelNvlink *pKernelNvlink, NvU32 cmd, void *params, NvU32 size)
{ (void)pGpu; (void)pKernelNvlink; (void)cmd; (void)params; (void)size; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS knvlinkFatalErrorRecovery_IMPL(struct OBJGPU *pGpu,
    struct KernelNvlink *pKernelNvLink, NvBool bRecoverable, NvBool bLazy)
{ (void)pGpu; (void)pKernelNvLink; (void)bRecoverable; (void)bLazy; return NV_ERR_NOT_SUPPORTED; }
NvU64 knvlinkGetBWModeEpoch_IMPL(struct OBJGPU *pGpu,
                                 struct KernelNvlink *pKernelNvlink)
{ (void)pGpu; (void)pKernelNvlink; return 0; }
union NVLINK_BIT_VECTOR *knvlinkGetDiscoveredLinkMask_IMPL(struct OBJGPU *pGpu,
    struct KernelNvlink *pKernelNvlink)
{ (void)pGpu; (void)pKernelNvlink; bitVectorClrAll(&g_NvxEmptyNvlinkMask); return &g_NvxEmptyNvlinkMask; }
union NVLINK_BIT_VECTOR *knvlinkGetLinkMaskToPeer_IMPL(struct OBJGPU *pGpu0,
    struct KernelNvlink *pKernelNvlink0, struct OBJGPU *pGpu1)
{ (void)pGpu0; (void)pKernelNvlink0; (void)pGpu1; bitVectorClrAll(&g_NvxEmptyNvlinkMask); return &g_NvxEmptyNvlinkMask; }
NvU32 knvlinkGetNumLinksToPeer_IMPL(struct OBJGPU *pGpu,
    struct KernelNvlink *pKernelNvlink, struct OBJGPU *pRemoteGpu)
{ (void)pGpu; (void)pKernelNvlink; (void)pRemoteGpu; return 0; }
NvBool knvlinkIsForcedConfig_IMPL(struct OBJGPU *pGpu,
                                  struct KernelNvlink *pKernelNvlink)
{ (void)pGpu; (void)pKernelNvlink; return NV_FALSE; }
NvBool knvlinkIsGpuConnectedToNvswitch_IMPL(struct OBJGPU *pGpu,
    struct KernelNvlink *pKernelNvlink)
{ (void)pGpu; (void)pKernelNvlink; return NV_FALSE; }
void knvlinkSetDegradedMode_IMPL(struct OBJGPU *pGpu,
    struct KernelNvlink *pKernelNvlink, NvS32 linkId)
{ (void)pGpu; (void)pKernelNvlink; (void)linkId; }
NV_STATUS knvlinkTrafficQuiesceAction_IMPL(struct OBJGPU *pGpu,
    struct KernelNvlink *pKernelNvLink, NvU32 action)
{ (void)pGpu; (void)pKernelNvLink; (void)action; return NV_ERR_NOT_SUPPORTED; }

#define NVX_SUBDEVICE_UNSUPPORTED(name, type) \
    NV_STATUS name(struct Subdevice *pSubdevice, type *pParams) \
    { (void)pSubdevice; (void)pParams; return NV_ERR_NOT_SUPPORTED; }
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdBusGetNvlinkCaps_VF,
    NV2080_CTRL_CMD_NVLINK_GET_NVLINK_CAPS_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkGetBWMode_IMPL,
    NV2080_CTRL_NVLINK_GET_BW_MODE_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkGetLocalDeviceInfo_IMPL,
    NV2080_CTRL_NVLINK_GET_LOCAL_DEVICE_INFO_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkGetRemapTableInfoV2_IMPL,
    NV2080_CTRL_NVLINK_GET_REMAP_TABLE_INFO_V2_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkGetSupportedBWMode_IMPL,
    NV2080_CTRL_NVLINK_GET_SUPPORTED_BW_MODE_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkLockRemapTableAndMse_IMPL,
    NV2080_CTRL_NVLINK_LOCK_REMAP_TABLE_AND_MSE_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkSetBWModeAsync_IMPL,
    NV2080_CTRL_NVLINK_SET_BW_MODE_ASYNC_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkSetBWMode_IMPL,
    NV2080_CTRL_NVLINK_SET_BW_MODE_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkSetNvleReady_IMPL,
    NV2080_CTRL_NVLINK_SET_NVLE_READY_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdNvlinkSetupNvleEncryptionKey_IMPL,
    NV2080_CTRL_NVLINK_SETUP_NVLE_ENCRYPTION_KEY_PARAMS)
NVX_SUBDEVICE_UNSUPPORTED(subdeviceCtrlCmdOsUnixGetPciePeerMmioRemapInfo_IMPL,
    NV2080_CTRL_OS_UNIX_GET_PCIE_PEER_MMIO_REMAP_INFO_PARAMS)
#undef NVX_SUBDEVICE_UNSUPPORTED

/* GPU fabric probe (NVSwitch fabric manager) is excluded. */
NV_STATUS gpuFabricProbeGetFabricCliqueIdByType(
    GPU_FABRIC_PROBE_INFO_KERNEL *info, NvU8 cliqueType, NvU32 *pCliqueId)
{ (void)info; (void)cliqueType; if (pCliqueId) *pCliqueId = 0; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS gpuFabricProbeGetFabricHealthStatus(
    GPU_FABRIC_PROBE_INFO_KERNEL *info, NvU32 *pMask)
{ (void)info; if (pMask) *pMask = 0; return NV_ERR_NOT_SUPPORTED; }
NV_STATUS gpuFabricProbeSetBwModePerGpu(OBJGPU *pGpu, NvU16 mode, NvBool bSync)
{ (void)pGpu; (void)mode; (void)bSync; return NV_ERR_NOT_SUPPORTED; }

#endif
