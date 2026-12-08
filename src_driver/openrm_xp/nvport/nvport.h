#ifndef NVX_OPENRM_XP_NVPORT_H
#define NVX_OPENRM_XP_NVPORT_H
#include <stddef.h>
#include <nvtypes.h>
#include <nvstatus.h>
/* Configuration for the OpenRM kernel-facing modules used by XP. */
#ifndef PORT_IS_KERNEL_BUILD
#define PORT_IS_KERNEL_BUILD 1
#endif
#ifndef PORT_IS_CHECKED_BUILD
#define PORT_IS_CHECKED_BUILD 0
#endif
/* NvPort's platform autodetection is not configured for this XP miniport. */
#undef NVOS_IS_WINDOWS
#define NVOS_IS_WINDOWS 1
#undef NVOS_IS_UNIX
#define NVOS_IS_UNIX 0
#if defined(__x86_64__) || defined(_M_AMD64)
#ifndef _AMD64_
#define _AMD64_ 1
#endif
#endif
#if defined(__i386__) || defined(_M_IX86)
#ifndef _X86_
#define _X86_ 1
#endif
#endif
#ifndef PORT_MODULE_atomic
#define PORT_MODULE_atomic 1
#define PORT_MODULE_core 1
#define PORT_MODULE_cpu 1
#define PORT_MODULE_crypto 1
#define PORT_MODULE_debug 1
#define PORT_MODULE_memory 1
#define PORT_MODULE_safe 1
#define PORT_MODULE_string 1
#define PORT_MODULE_sync 1
#define PORT_MODULE_thread 1
#define PORT_MODULE_util 1
#define PORT_MODULE_example 0
#define PORT_MODULE_mmio 0
#define PORT_MODULE_time 0
#endif
#ifndef PORT_BREAKPOINT_CHECKED
#define PORT_BREAKPOINT_CHECKED()
#endif
#ifndef PORT_COVERAGE_PUSH_OFF
#define PORT_COVERAGE_PUSH_OFF()
#define PORT_COVERAGE_POP()
#endif
/* Keep NVIDIA's public NvPort declarations, inline helpers, and object types.
 * This local header overrides only the operating-system implementation. */
#include <libraries/nvport/nvport.h>
void nvx_rm_port_bind(void *deviceExtension);
void nvx_rm_port_unbind(void *deviceExtension);
void *nvx_rm_port_get_owner(void);
void *nvx_rm_alloc(NvLength bytes);
void nvx_rm_free(void *pointer);
void *nvx_rm_set(void *pointer,NvU8 value,NvLength bytes);
void nvx_rm_assert(const char *file,unsigned line);
void *_portMemAllocPagedUntracked(NvLength bytes);
void *_portMemAllocNonPagedUntracked(NvLength bytes);
void _portMemFreeUntracked(void *pointer);
#define portMemSet nvx_rm_set
#endif
