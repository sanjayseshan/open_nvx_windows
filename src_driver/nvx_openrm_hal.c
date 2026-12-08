/*
 * XP entry point for the OpenRM-generated family HAL registry.
 *
 * Keep the implementation in NVIDIA's generated headers and shared HAL
 * manager. This adapter gives the XP bootstrap a narrow callable boundary;
 * it does not make registration complete until all HAL interface objects are
 * linked into the miniport.
 */
#include <core/core.h>
#include <gpu/gpu.h>
#include <gpu/eng_desc.h>
#include <vgpu/rpc.h>
#define RMCFG_ENGINE_SETUP 1
#define RMCFG_HAL_SETUP_TU10X 1
#define RMCFG_HAL_SETUP_GA10X 1
#define RMCFG_HAL_SETUP_AD10X 1
#include <g_hal_register.h>
#include <g_hal_private.h>

NV_STATUS nvx_openrm_register_supported_hals(void)
{
    NV_STATUS status;

    status = REGISTER_TU10X_HALS();
    if (status != NV_OK)
        return status;
    status = REGISTER_GA10X_HALS();
    if (status != NV_OK)
        return status;
    return REGISTER_AD10X_HALS();
}
