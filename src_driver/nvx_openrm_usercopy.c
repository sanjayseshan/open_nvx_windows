/* Fault-contained XP user-buffer copies for OpenRM's NvPort memory API. */
#include "miniport.h"
#include <excpt.h>
#include <nvport/nvport.h>

#if defined(NVX_OPENRM_OS_WIN98)
extern PVOID MmHighestUserAddress;
#elif !defined(NVX_NT31)
extern PVOID __declspec(dllimport) MmHighestUserAddress;
#endif
extern UCHAR NTAPI KeGetCurrentIrql(VOID);

#ifndef APC_LEVEL
#define APC_LEVEL 1
#endif

static NvBool nvx_user_range_valid(const void *user, NvLength bytes)
{
    ULONG_PTR start = (ULONG_PTR)user;
#if defined(NVX_NT31)
    ULONG_PTR highest = (ULONG_PTR)0x7FFEFFFFUL;
#else
    ULONG_PTR highest = (ULONG_PTR)MmHighestUserAddress;
#endif

    return user != NULL && bytes != 0 && start <= highest &&
           bytes - 1 <= (NvLength)(highest - start);
}

#if defined(__i386__) || defined(_M_IX86)
typedef struct NVX_USER_COPY_FRAME {
    PVOID Previous;
    PVOID Handler;
    PVOID CopyStart;
    PVOID CopyEnd;
    PVOID Recovery;
} NVX_USER_COPY_FRAME;

static EXCEPTION_DISPOSITION __cdecl
nvx_user_copy_exception_handler(PEXCEPTION_RECORD record,
                                PVOID establisherFrame,
                                PCONTEXT context,
                                PVOID dispatcherContext)
{
    NVX_USER_COPY_FRAME *frame = (NVX_USER_COPY_FRAME *)establisherFrame;
    ULONG_PTR instruction;

    (void)dispatcherContext;
    if (!record || !frame || !context)
        return ExceptionContinueSearch;
    instruction = context->Eip;
    if (
        (record->ExceptionCode != 0xC0000005UL && /* access violation */
         record->ExceptionCode != 0xC0000006UL && /* in-page error */
         record->ExceptionCode != 0x80000002UL) || /* misalignment */
        instruction < (ULONG_PTR)frame->CopyStart ||
        instruction >= (ULONG_PTR)frame->CopyEnd)
        return ExceptionContinueSearch;

    /* The handler frame is also the exact stack pointer expected by the
     * recovery label. Resume there so faults in REP MOVSB cannot strand an
     * arbitrary partially executed stack frame. */
    context->Esp = (ULONG_PTR)frame;
    context->Eip = (ULONG_PTR)frame->Recovery;
    return ExceptionContinueExecution;
}

static __attribute__((noinline)) NV_STATUS
nvx_user_copy_bytes(void *destination, const void *source, NvLength bytes)
{
    ULONG_PTR count = (ULONG_PTR)bytes;
    NV_STATUS status;

    if ((NvLength)count != bytes)
        return NV_ERR_INVALID_LIMIT;

    __asm__ __volatile__(
        "pushl $1f\n\t"
        "pushl $2f\n\t"
        "pushl $3f\n\t"
        "pushl %5\n\t"
        "pushl %%fs:0\n\t"
        "movl %%esp, %%fs:0\n\t"
        "movl $0, %%eax\n\t"
        "3: cld; rep movsb\n\t"
        "2: jmp 4f\n\t"
        "1: movl $1, %%eax\n\t"
        "4: movl (%%esp), %%edx\n\t"
        "movl %%edx, %%fs:0\n\t"
        "addl $20, %%esp\n\t"
        : "=a"(status), "+S"(source), "+D"(destination), "+c"(count)
        : "0"(0), "i"(nvx_user_copy_exception_handler)
        : "edx", "memory", "cc");

    return status == 0 ? NV_OK : NV_ERR_INVALID_ADDRESS;
}
#elif defined(__x86_64__) || defined(_M_AMD64)
static __attribute__((used, noinline)) int __cdecl
nvx_user_copy_filter(EXCEPTION_POINTERS *exceptionInfo)
{
    ULONG code;

    if (!exceptionInfo || !exceptionInfo->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;
    code = exceptionInfo->ExceptionRecord->ExceptionCode;
    if (code != 0xC0000005UL && /* access violation */
        code != 0xC0000006UL && /* in-page error */
        code != 0x80000002UL)  /* misalignment */
        return EXCEPTION_CONTINUE_SEARCH;
    return EXCEPTION_EXECUTE_HANDLER;
}

static __attribute__((noinline)) NV_STATUS
nvx_user_copy_bytes(void *destination, const void *source, NvLength bytes)
{
    volatile NvU32 completed = 0;
    SIZE_T count = (SIZE_T)bytes;

    if ((NvLength)count != bytes)
        return NV_ERR_INVALID_LIMIT;

    __try1(nvx_user_copy_filter);
    __asm__ __volatile__("cld; rep movsb; movl $1, %3"
                         : "+D"(destination), "+S"(source), "+c"(count),
                           "+m"(completed)
                         :
                         : "memory", "cc");
    __except1;
    return completed ? NV_OK : NV_ERR_INVALID_ADDRESS;
}
#else
#error OpenRM user copies require x86 or x64 XP SEH support.
#endif

static NV_STATUS nvx_copy_user(void *kernel, const void *user,
                               NvLength bytes)
{
    if (!kernel)
        return NV_ERR_INVALID_POINTER;
    if (!bytes)
        return NV_ERR_INVALID_ARGUMENT;
    if (KeGetCurrentIrql() > APC_LEVEL)
        return NV_ERR_ILLEGAL_ACTION;
    if (!nvx_user_range_valid(user, bytes))
        return NV_ERR_INVALID_ADDRESS;
    return nvx_user_copy_bytes(kernel, user, bytes);
}

static NV_STATUS nvx_copy_to_user(const void *kernel, void *user,
                                  NvLength bytes)
{
    if (!kernel)
        return NV_ERR_INVALID_POINTER;
    if (!bytes)
        return NV_ERR_INVALID_ARGUMENT;
    if (KeGetCurrentIrql() > APC_LEVEL)
        return NV_ERR_ILLEGAL_ACTION;
    if (!nvx_user_range_valid(user, bytes))
        return NV_ERR_INVALID_ADDRESS;
    return nvx_user_copy_bytes(user, kernel, bytes);
}

NV_STATUS portMemExCopyFromUser(NvP64 user, void *kernel, NvLength bytes)
{
    return nvx_copy_user(kernel, NvP64_VALUE(user), bytes);
}

NV_STATUS portMemExCopyToUser(const void *kernel, NvP64 user, NvLength bytes)
{
    return nvx_copy_to_user(kernel, NvP64_VALUE(user), bytes);
}
