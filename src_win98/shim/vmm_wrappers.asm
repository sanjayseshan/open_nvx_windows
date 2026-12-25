; vmm_wrappers.asm - VMM Service wrappers for 32-bit Ring 0 VxD
BITS 32
SECTION .text

global __MapPhysToLinear@12
global __PageAllocate@32
global __PageFree@8
global __CopyPageTable@16
global __PageReserve@12
global __PageCommit@20
global __PageCommitPhys@16
global __PageDecommit@12
global _Out_Debug_String@4
global __NvxVmmCreateSemaphore@4
global __NvxVmmDestroySemaphore@4
global __NvxVmmWaitSemaphore@8
global __NvxVmmSignalSemaphore@4
global __NvxVmmScheduleGlobalEvent@8
global __NvxVmmBeginCriticalSection@0
global __NvxVmmEndCriticalSection@0
global __NvxVmmGetSystemTime@0
global __NvxVmmGetLastUpdatedSystemTime@0
global __NvxVmmSetGlobalTimeout@12
global __NvxVmmCancelGlobalTimeout@4
global __NvxCallOnLargeStack@12
global _NvxVmmGlobalDpcCallback
global _NvxVmmGlobalTimeoutCallback
global _NvxVmmDplibTimeoutCallback
global _NvxVmmDeferredAttachTimeoutCallback
extern _NvxLargeStackAcquire
extern _NvxLargeStackRelease
extern _NvxVxDRunQueuedDpc@4
extern _NvxVxDRunDplibTimeout@4
extern _NvxVxDDeferredAttachTimeout@4
extern _NvxOpenRmTimeoutCallback@4
%ifdef NVX_WIN98_DIAG_TRACE_VMM_PAGE_TARGET
%define NVX_WIN98_DIAG_TRACE_VMM_PAGES 1
%endif
%ifdef NVX_WIN98_DIAG_TRACE_VMM_PAGE_RANGE
%define NVX_WIN98_DIAG_TRACE_VMM_PAGES 1
%endif
%ifdef NVX_WIN98_DIAG_TRACE_VMM_PAGES
extern _NvxVmmTracePageAllocation
extern _NvxVmmTracePageFree
%endif

; void * __attribute__((stdcall)) _MapPhysToLinear(uint32_t physAddr, uint32_t nBytes, uint32_t flags);
__MapPhysToLinear@12:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword [ebp + 16]  ; flags
    push dword [ebp + 12]  ; nBytes
    push dword [ebp + 8]   ; physAddr
    int 0x20
    dd 0x0001006C          ; VMM Service 0x6C (_MapPhysToLinear)
    add esp, 12
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 12

; void * __attribute__((stdcall)) _PageAllocate(uint32_t nPages, uint32_t pType, uint32_t VM, uint32_t AlignMask, uint32_t minPhys, uint32_t maxPhys, uint32_t *PhysAddr, uint32_t flags);
__PageAllocate@32:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword [ebp + 36]  ; flags
    push dword [ebp + 32]  ; PhysAddr
    push dword [ebp + 28]  ; maxPhys
    push dword [ebp + 24]  ; minPhys
    push dword [ebp + 20]  ; AlignMask
    push dword [ebp + 16]  ; VM
    push dword [ebp + 12]  ; pType
    push dword [ebp + 8]   ; nPages
    int 0x20
    dd 0x00010053          ; VMM Service 0x53 (_PageAllocate)
    add esp, 32
%ifdef NVX_WIN98_DIAG_TRACE_VMM_PAGES
    push eax                ; Preserve the VMM return value across the trace.
    push dword [ebp + 8]    ; nPages
    push dword [esp + 4]    ; returned base (saved EAX)
    call _NvxVmmTracePageAllocation
    add esp, 8
    pop eax
%endif
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 32

; int __attribute__((stdcall)) _PageFree(void *hMem, uint32_t flags);
__PageFree@8:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword [ebp + 12]  ; flags
    push dword [ebp + 8]   ; hMem
    int 0x20
    dd 0x00010055          ; VMM Service 0x55 (_PageFree)
    add esp, 8
%ifdef NVX_WIN98_DIAG_TRACE_VMM_PAGES
    push eax                ; Preserve the VMM status across the trace.
    push dword [ebp + 8]    ; hMem
    call _NvxVmmTracePageFree
    add esp, 4
    pop eax
%endif
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 8

; uint32_t stdcall _PageReserve(page, nPages, flags): linear address or -1
__PageReserve@12:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword [ebp + 16]  ; flags
    push dword [ebp + 12]  ; nPages
    push dword [ebp + 8]  ; page
    int 0x20
    dd 0x0001011D          ; VMM Service 0x11D
    add esp, 12
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 12

; uint32_t stdcall _PageCommit(page, nPages, hpd, pagerdata, flags): nonzero on success
__PageCommit@20:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword [ebp + 24]  ; flags
    push dword [ebp + 20]  ; pagerdata
    push dword [ebp + 16]  ; hpd
    push dword [ebp + 12]  ; nPages
    push dword [ebp + 8]  ; page
    int 0x20
    dd 0x0001011E          ; VMM Service 0x11E
    add esp, 20
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 20

; uint32_t stdcall _PageCommitPhys(page, nPages, physPage, flags): nonzero on success
__PageCommitPhys@16:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword [ebp + 20]  ; flags
    push dword [ebp + 16]  ; physPage
    push dword [ebp + 12]  ; nPages
    push dword [ebp + 8]  ; page
    int 0x20
    dd 0x00010128          ; VMM Service 0x128
    add esp, 16
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 16

; uint32_t stdcall _PageDecommit(page, nPages, flags): nonzero on success
__PageDecommit@12:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword [ebp + 16]  ; flags
    push dword [ebp + 12]  ; nPages
    push dword [ebp + 8]  ; page
    int 0x20
    dd 0x0001011F          ; VMM Service 0x11F
    add esp, 12
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 12

; uint32_t __attribute__((stdcall)) _CopyPageTable(uint32_t LinPgNum, uint32_t nPages, void *Buffer, uint32_t Flags);
__CopyPageTable@16:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword [ebp + 20]  ; Flags
    push dword [ebp + 16]  ; Buffer
    push dword [ebp + 12]  ; nPages
    push dword [ebp + 8]   ; LinPgNum
    int 0x20
    dd 0x00010061          ; VMM Service 0x61 (_CopyPageTable)
    add esp, 16
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 16



; void __attribute__((stdcall)) Out_Debug_String(const char *str);
_Out_Debug_String@4:
    push ebp
    mov ebp, esp
    push esi
    mov esi, [ebp + 8]
    int 0x20
    dd 0x0001000C          ; VMM Service 0x0C (Out_Debug_String)
    pop esi
    pop ebp
    ret 4

; VMM semaphore primitives used by the Win98 VideoPort event shim.
; Create_Semaphore: ECX initial count, EAX handle, carry indicates failure.
__NvxVmmCreateSemaphore@4:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov ecx, [ebp + 8]
    int 0x20
    dd 0x00010025          ; VMM Service 0x25 (Create_Semaphore)
    jnc .create_done
    xor eax, eax
.create_done:
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 4

; Destroy_Semaphore: EAX handle.
__NvxVmmDestroySemaphore@4:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov eax, [ebp + 8]
    int 0x20
    dd 0x00010026          ; VMM Service 0x26 (Destroy_Semaphore)
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 4

; Wait_Semaphore: EAX handle, ECX flags. Return 1 when CF is clear.
__NvxVmmWaitSemaphore@8:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov eax, [ebp + 8]
    mov ecx, [ebp + 12]
    int 0x20
    dd 0x00010027          ; VMM Service 0x27 (Wait_Semaphore)
    setnc al
    movzx eax, al
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 8

; Signal_Semaphore: EAX handle. Return 1 when CF is clear.
__NvxVmmSignalSemaphore@4:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov eax, [ebp + 8]
    int 0x20
    dd 0x00010028          ; VMM Service 0x28 (Signal_Semaphore)
    setnc al
    movzx eax, al
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 4

; Schedule_Global_Event: ESI callback, EDX reference data.  This is the VMM
; deferred callback primitive used to bridge VideoPortQueueDpc safely out of
; interrupt context.
__NvxVmmScheduleGlobalEvent@8:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov esi, [ebp + 8]
    mov edx, [ebp + 12]
    int 0x20
    dd 0x0001000E          ; VMM Service 0x0E (Schedule_Global_Event)
    setnc al
    movzx eax, al
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 8

; VMM Begin_Critical_Section / End_Critical_Section services. OpenRM uses
; these around its VxD preemption-disable contract, not as a GPU lock.
__NvxVmmBeginCriticalSection@0:
    push ebx
    push esi
    push edi
    xor ecx, ecx            ; Begin_Critical_Section takes flags in ECX; 0 = none
    int 0x20
    dd 0x0001001F
    pop edi
    pop esi
    pop ebx
    ret

__NvxVmmEndCriticalSection@0:
    push ebx
    push esi
    push edi
    int 0x20
    dd 0x00010020
    pop edi
    pop esi
    pop ebx
    ret

; VMM Get_System_Time returns uptime in milliseconds in EAX.
__NvxVmmGetSystemTime@0:
    push ebx
    push esi
    push edi
    int 0x20
    dd 0x0001003F
    pop edi
    pop esi
    pop ebx
    ret

; Get_Last_Updated_System_Time is callable from interrupt context and returns
; monotonically increasing uptime milliseconds in EAX.
__NvxVmmGetLastUpdatedSystemTime@0:
    push ebx
    push esi
    push edi
    int 0x20
    dd 0x000100CF
    pop edi
    pop esi
    pop ebx
    ret

; VMM Set_Global_Time_Out: EAX delay-ms, EDX reference data, ESI callback;
; returns the timeout handle in EAX (the VMM returns it in ESI).
__NvxVmmSetGlobalTimeout@12:
    push ebp
    mov ebp, esp
    push ebx
    push ecx
    push esi
    push edi
    mov eax, [ebp + 8]
    mov esi, [ebp + 12]
    mov edx, [ebp + 16]
    int 0x20
    dd 0x0001003C
    mov eax, esi
    pop edi
    pop esi
    pop ecx
    pop ebx
    pop ebp
    ret 12

; VMM Cancel_Time_Out takes the handle in ESI.
__NvxVmmCancelGlobalTimeout@4:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    mov esi, [ebp + 8]
    int 0x20
    dd 0x0001003E
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 4

; VMM calls the scheduled callback with EDX holding the reference data.
_NvxVmmGlobalDpcCallback:
    pushad
    push edx
    call _NvxVxDRunQueuedDpc@4
    popad
    ret

; The VMM timeout callback supplies its reference data in EDX.
_NvxVmmGlobalTimeoutCallback:
    pushad
    push edx
    call _NvxOpenRmTimeoutCallback@4
    popad
    ret

; DPLib timeout callbacks also arrive with reference data in EDX. Route them
; through the RM DLL export table, then defer the DisplayPort callback to the
; existing VideoPort DPC bridge.
_NvxVmmDplibTimeoutCallback:
    pushad
    push edx
    call _NvxVxDRunDplibTimeout@4
    popad
    ret

_NvxVmmDeferredAttachTimeoutCallback:
    pushad
    push edx
    call _NvxVxDDeferredAttachTimeout@4
    popad
    ret

global __R0_OpenFile@8
global __R0_ReadFile@16
global __R0_CloseFile@4

; int __attribute__((stdcall)) _R0_OpenFile(const char *path, uint32_t *phFile);
__R0_OpenFile@8:
    push ebp
    mov ebp, esp
    push ebx
    push ecx
    push edx
    push esi
    push edi
    mov eax, 0x0000D500     ; R0_OPENCREATFILE
    mov ebx, 0x00000000     ; Read-only
    xor ecx, ecx            ; Normal attributes
    mov edx, 0x00000001     ; Action: open existing
    mov esi, [ebp + 8]      ; Filename path
    int 0x20
    dd 0x00400032          ; IFSMgr_Ring0_FileIO (Service 0x32)
    jc .open_err
    mov edx, [ebp + 12]     ; phFile
    mov [edx], eax          ; Store handle
    xor eax, eax            ; Success (0)
    jmp .open_done
.open_err:
    ; EAX contains error code
    mov edx, [ebp + 12]
    mov dword [edx], 0
.open_done:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop ebp
    ret 8

; int __attribute__((stdcall)) _R0_ReadFile(uint32_t hFile, uint32_t count, void *buf, uint32_t fileOffset, uint32_t *pBytesRead);
global __R0_ReadFileAt@20
__R0_ReadFileAt@20:
    push ebp
    mov ebp, esp
    push ebx
    push ecx
    push edx
    push esi
    push edi
    mov eax, 0x0000D600     ; R0_READFILE
    mov ebx, [ebp + 8]      ; File handle
    mov ecx, [ebp + 12]     ; Count
    mov esi, [ebp + 16]     ; Destination buffer
    mov edx, [ebp + 20]     ; File offset
    int 0x20
    dd 0x00400032          ; IFSMgr_Ring0_FileIO (Service 0x32)
    jc .read_err
    ; On success, EAX contains actual number of bytes read
    mov edx, [ebp + 24]     ; pBytesRead
    test edx, edx
    jz .read_ok
    mov [edx], eax          ; Store actual bytes read
.read_ok:
    xor eax, eax            ; Success (0)
    jmp .read_done
.read_err:
    ; On error, EAX contains error code
    mov edx, [ebp + 24]
    test edx, edx
    jz .read_done
    mov dword [edx], 0
.read_done:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop ebp
    ret 20

; int __attribute__((stdcall)) _R0_CloseFile(uint32_t hFile);
__R0_CloseFile@4:
    push ebp
    mov ebp, esp
    push ebx
    push edi
    push esi
    mov eax, 0x0000D700     ; R0_CLOSEFILE
    mov ebx, [ebp + 8]      ; File handle
    int 0x20
    dd 0x00400032
    jc .close_err
    xor eax, eax
    jmp .close_done
.close_err:
.close_done:
    pop esi
    pop edi
    pop ebx
    pop ebp
    ret 4

; int __attribute__((stdcall)) _R0_OpenLogFile(const char *path, uint32_t truncate, uint32_t *phFile);
; Opens (creating if needed) a read/write, write-through file via IFSMgr_Ring0_FileIO.
global __R0_OpenLogFile@12
__R0_OpenLogFile@12:
    push ebp
    mov ebp, esp
    push ebx
    push ecx
    push edx
    push esi
    push edi
    mov eax, 0x0000D500     ; R0_OPENCREATFILE
    mov ebx, 0x00006042     ; read/write, deny none, no critical errors, auto-commit
    xor ecx, ecx            ; Normal attributes
    mov edx, 0x00000011     ; open existing, else create
    cmp dword [ebp + 12], 0
    je .olf_go
    mov edx, 0x00000012     ; truncate existing, else create
.olf_go:
    mov esi, [ebp + 8]      ; Filename path
    int 0x20
    dd 0x00400032           ; IFSMgr_Ring0_FileIO (Service 0x32)
    jc .olf_err
    mov edx, [ebp + 16]     ; phFile
    mov [edx], eax
    xor eax, eax
    jmp .olf_done
.olf_err:
    mov edx, [ebp + 16]
    mov dword [edx], 0
    movzx eax, ax
    test eax, eax
    jnz .olf_done
    mov eax, 0xFFFFFFFF
.olf_done:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop ebp
    ret 12

; int __attribute__((stdcall)) _R0_WriteFileAt(uint32_t hFile, uint32_t count, const void *buf, uint32_t fileOffset, uint32_t *pWritten);
global __R0_WriteFileAt@20
__R0_WriteFileAt@20:
    push ebp
    mov ebp, esp
    push ebx
    push ecx
    push edx
    push esi
    push edi
    mov eax, 0x0000D601     ; R0_WRITEFILE
    mov ebx, [ebp + 8]      ; File handle
    mov ecx, [ebp + 12]     ; Count
    mov esi, [ebp + 16]     ; Source buffer
    mov edx, [ebp + 20]     ; File offset
    int 0x20
    dd 0x00400032           ; IFSMgr_Ring0_FileIO (Service 0x32)
    jc .wf_err
    mov edx, [ebp + 24]     ; pWritten
    test edx, edx
    jz .wf_ok
    mov [edx], eax
.wf_ok:
    xor eax, eax
    jmp .wf_done
.wf_err:
    mov edx, [ebp + 24]
    test edx, edx
    jz .wf_errcode
    mov dword [edx], 0
.wf_errcode:
    movzx eax, ax
    test eax, eax
    jnz .wf_done
    mov eax, 0xFFFFFFFF
.wf_done:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    pop ebp
    ret 20

; uint32_t __attribute__((stdcall)) _NvxCallOnLargeStack(void *fn, uint32_t arg1, uint32_t arg2);
; Runs fn(arg1, arg2) (cdecl) on one of several private 64 KiB stacks. Each
; entry acquires its own stack atomically, so a call preempted by a VMM thread
; switch cannot have its frames overwritten by another entry. Nested entries
; already running on one of those stacks stay on it.
__NvxCallOnLargeStack@12:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push esp                       ; arg: current ESP (also saved by Acquire)
    call _NvxLargeStackAcquire     ; EAX = new stack top, or 0 = stay put
    add esp, 4
    mov ebx, eax
    mov eax, [ebp + 8]             ; fn
    mov ecx, [ebp + 12]            ; arg1
    mov edx, [ebp + 16]            ; arg2
    test ebx, ebx
    jz .same_stack
    mov esp, ebx
    push edx
    push ecx
    call eax                       ; ESP must be top-8 again here
    mov ecx, esp                   ; ESP actually seen at return
    push eax                       ; result
    push ecx
    push ebx
    call _NvxLargeStackRelease     ; cdecl: release(top, espAtReturn) -> old ESP
    mov edx, [esp + 8]             ; result
    mov esp, eax                   ; back on the caller's stack (from memory)
    mov eax, edx
    jmp .done
.same_stack:
    push edx
    push ecx
    call eax
    add esp, 8
.done:
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret 12

