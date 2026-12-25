/* XP VideoPort debug backend for NvPort's Windows kernel interface. */
#ifndef NVX_OPENRM_XP_DEBUG_WIN_KERNEL_H
#define NVX_OPENRM_XP_DEBUG_WIN_KERNEL_H

/* No miniport.h/windows.h here: 620 nv.h pulls nvport.h (and this file)
 * into units that use <ddk/wdm.h>, which conflicts with <windows.h>. The
 * printers below live in nvx_openrm_port.c and forward to VideoPortDebugPrint. */
void NvxPortDbgPrintString(const char *str, NvLength length);
void NvxPortDbgPrintf(int level, const char *format, ...);

#ifdef __cplusplus
extern "C" {
#endif

PORT_DEBUG_INLINE void
portDbgPrintString(const char *str, NvLength length)
{
    if (str && length)
        NvxPortDbgPrintString(str, length);
}

#undef PORT_BREAKPOINT
#define PORT_BREAKPOINT() DbgBreakPoint()
#define portDbgInitialize() ((void)0)
#define portDbgShutdown() ((void)0)
#undef portDbgPrintf_SUPPORTED
#define portDbgPrintf_SUPPORTED 1
#define portDbgPrintf(format, ...) \
    NvxPortDbgPrintf(3 /* Info */, format, ##__VA_ARGS__)
extern volatile int g_NvxGspLogToSerial;
extern void NvxOpenRmSerialLog(const char *fmt, ...);

#undef portDbgExPrintfLevel_SUPPORTED
#define portDbgExPrintfLevel_SUPPORTED 1
#define portDbgExPrintfLevel(level, format, ...) \
    do { if (g_NvxGspLogToSerial) NvxOpenRmSerialLog(format, ##__VA_ARGS__); else NvxPortDbgPrintf((int)(level), format, ##__VA_ARGS__); } while (0)

#if defined(__i386__)
extern void __attribute__((stdcall)) DbgBreakPoint(void);
#else
extern void DbgBreakPoint(void);
#endif

/* OpenRM 620 device-scoped logging (CPER dumps, op-event log). The XP port
 * keeps one device; the message goes to the same sink as nv_printf. */
typedef struct nv_state_t PORT_DEVICE;
void NvxPortDbgDeviceVPrintf(void *device, int level, const char *format,
                             va_list args);
#define portDbgDeviceVPrintf(device, level, format, args) \
    NvxPortDbgDeviceVPrintf((void *)(device), (int)(level), (format), args)

#ifdef __cplusplus
}
#endif

#endif
