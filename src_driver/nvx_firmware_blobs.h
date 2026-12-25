/*
 * GSP-RM firmware payloads that match the OpenRM release in the
 * open-gpu-kernel-modules submodule (tools/extract_nvidia_firmware.sh pins
 * their SHA-256). Sizes are used by the loaders that read the payloads from
 * disk (Win98 VxD, NT 3.1); the XP/NT4/WDDM builds embed them.
 *
 * Family map (upstream nv-firmware.h):
 *   tu10x: TU10x, TU11x, GA100
 *   ga10x: GA10x, AD10x, GH100, GB10x, GB20x, GB10y, GB20y, GR10x
 * Each family needs both its gsp_*.bin (GSP-RM ELF) and its ucodes_*.bin
 * (booter/FWSEC/scrubber ucodes that GSP-RM reads as external bindata).
 */
#ifndef NVX_FIRMWARE_BLOBS_H
#define NVX_FIRMWARE_BLOBS_H

#define NVX_FW_RM_VERSION            "620.85.02"
#define NVX_FW_GSP_TU10X_SIZE        16704400U
#define NVX_FW_GSP_GA10X_SIZE        18290840U
#define NVX_FW_UCODES_TU10X_SIZE     12532480U
#define NVX_FW_UCODES_GA10X_SIZE     56128512U

#endif
