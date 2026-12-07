/* XP VideoPort debug backend for NvPort's Windows kernel interface. */
#ifndef NVX_OPENRM_XP_DEBUG_WIN_KERNEL_H
#define NVX_OPENRM_XP_DEBUG_WIN_KERNEL_H

#include "miniport.h"

#ifdef __cplusplus
extern "C" {
#endif

PORT_DEBUG_INLINE void
portDbgPrintString(const char *str, NvLength length)
{
    if (str && length)
        VideoPortDebugPrint(Info, "%.*s", (int)length, str);
}

#undef PORT_BREAKPOINT
#define PORT_BREAKPOINT() DbgBreakPoint()
#define portDbgInitialize() ((void)0)
#define portDbgShutdown() ((void)0)
#undef portDbgPrintf_SUPPORTED
#define portDbgPrintf_SUPPORTED 1
#define portDbgPrintf(format, ...) \
    VideoPortDebugPrint(Info, format, ##__VA_ARGS__)
extern volatile int g_NvxGspLogToSerial;
extern void NvxOpenRmSerialLog(const char *fmt, ...);

#undef portDbgExPrintfLevel_SUPPORTED
#define portDbgExPrintfLevel_SUPPORTED 1
#define portDbgExPrintfLevel(level, format, ...) \
    do { if (g_NvxGspLogToSerial) NvxOpenRmSerialLog(format, ##__VA_ARGS__); else VideoPortDebugPrint((level), format, ##__VA_ARGS__); } while (0)

extern VOID NTAPI DbgBreakPoint(VOID);

#ifdef __cplusplus
}
#endif

#endif
