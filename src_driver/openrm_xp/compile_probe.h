/*
 * Compile-only NvPort compatibility for checking upstream RM core objects.
 *
 * This header is intentionally not used by production miniport or VxD builds:
 * the no-op debug/breakpoint hooks below are adequate only for object compile
 * checks. A real NT port must implement the NvPort debug, memory, sync, thread,
 * and time backends before linking or calling RM core initialization.
 */
#ifndef NVX_OPENRM_COMPILE_PROBE_H
#define NVX_OPENRM_COMPILE_PROBE_H

#ifndef PORT_IS_CHECKED_BUILD
#define PORT_IS_CHECKED_BUILD 0
#endif
#undef NVOS_IS_WINDOWS
#define NVOS_IS_WINDOWS 1
#undef NVOS_IS_UNIX
#define NVOS_IS_UNIX 0
#define PORT_BREAKPOINT_CHECKED()
#define PORT_COVERAGE_PUSH_OFF()
#define PORT_COVERAGE_POP()
#define PORT_BREAKPOINT()
#endif
#if !PORT_MODULE_debug
#define PORT_BREAKPOINT_ALWAYS() PORT_BREAKPOINT()
#endif
