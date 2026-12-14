#include <stdint.h>
#include <stddef.h>

/*
 * Windows NT 4.0 compatibility shims for XP XDDM miniport/display exports
 * that are absent in NT 4.0 videoprt.sys / win32k.sys, with bounded COM1 logging.
 */

static inline uint8_t nvx_nt4_inb(uint16_t port)
{
    uint8_t val;
    __asm__ __volatile__("inb %1, %0" : "=a"(val) : "Nd"(port));
    return val;
}

static inline void nvx_nt4_outb(uint16_t port, uint8_t val)
{
    __asm__ __volatile__("outb %0, %1" : : "a"(val), "Nd"(port));
}

static void nvx_nt4_serial_putc(char c)
{
    for (int i = 0; i < 64; ++i) {
        uint8_t lsr = nvx_nt4_inb(0x3FD);
        if (lsr == 0xFF)
            return;
        if (lsr & 0x20) {
            nvx_nt4_outb(0x3F8, (uint8_t)c);
            return;
        }
    }
}

void nvx_nt4_serial_puts(const char *s)
{
    if (!s)
        return;
    while (*s) {
        if (*s == '\n')
            nvx_nt4_serial_putc('\r');
        nvx_nt4_serial_putc(*s++);
    }
}

uint32_t __stdcall VideoPortCreateSecondaryDisplay(void *HwDeviceExtension,
                                                   void **SecondaryDeviceExtension,
                                                   uint32_t Flag)
{
    (void)HwDeviceExtension;
    (void)SecondaryDeviceExtension;
    (void)Flag;
    nvx_nt4_serial_puts("NVX-NT4: VideoPortCreateSecondaryDisplay (unsupported on NT4)\n");
    return 1; /* ERROR_INVALID_FUNCTION */
}

uint32_t __stdcall VideoPortQueryServices(void *HwDeviceExtension,
                                          uint32_t ServicesType,
                                          void *Services)
{
    (void)HwDeviceExtension;
    (void)ServicesType;
    (void)Services;
    nvx_nt4_serial_puts("NVX-NT4: VideoPortQueryServices (unsupported on NT4)\n");
    return 1;
}

void *__stdcall VideoPortGetAssociatedDeviceExtension(void *DeviceObject)
{
    (void)DeviceObject;
    nvx_nt4_serial_puts("NVX-NT4: VideoPortGetAssociatedDeviceExtension\n");
    return NULL;
}

uint8_t __stdcall VideoPortCheckForDeviceExistence(void *HwDeviceExtension,
                                                   uint16_t VendorId,
                                                   uint16_t DeviceId,
                                                   uint8_t SubVendorId,
                                                   uint8_t SubSystemId,
                                                   uint8_t RevisionId,
                                                   uint32_t Flags)
{
    (void)HwDeviceExtension;
    (void)VendorId;
    (void)DeviceId;
    (void)SubVendorId;
    (void)SubSystemId;
    (void)RevisionId;
    (void)Flags;
    nvx_nt4_serial_puts("NVX-NT4: VideoPortCheckForDeviceExistence\n");
    return 0;
}
