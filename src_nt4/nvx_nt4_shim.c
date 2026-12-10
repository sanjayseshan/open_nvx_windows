#include <stdint.h>

/*
 * Windows NT 4.0 compatibility shims for XP XDDM miniport/display exports
 * that are absent in NT 4.0 videoprt.sys / win32k.sys.
 */

uint32_t __stdcall VideoPortCreateSecondaryDisplay(void *HwDeviceExtension,
                                                   void **SecondaryDeviceExtension,
                                                   uint32_t Flag)
{
    (void)HwDeviceExtension;
    (void)SecondaryDeviceExtension;
    (void)Flag;
    return 1; /* ERROR_INVALID_FUNCTION / unsupported on NT 4.0 */
}

uint32_t __stdcall VideoPortQueryServices(void *HwDeviceExtension,
                                          uint32_t ServicesType,
                                          void *Services)
{
    (void)HwDeviceExtension;
    (void)ServicesType;
    (void)Services;
    return 1; /* Unsupported on NT 4.0 */
}
