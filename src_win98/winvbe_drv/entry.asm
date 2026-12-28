; WINVBE - low level entry points (NASM, OMF output)
;   LibEntry, INT 2Fh screen switch hook, real-mode INT 10h thunk,
;   real-mode VBE window function call.

        cpu     386
        bits    16

segment _DATA public class=DATA use16 align=2
segment _BSS public class=BSS use16 align=2
group DGROUP _DATA _BSS

segment _DATA
        global  _nvx_vxd_api_entry_asm
_nvx_vxd_api_entry_asm dd 0

        extern  rmr                 ; RMREGS (C)
        extern  rm_stack_seg
        extern  rm_stack_top
        extern  rm_winfunc_ptr      ; DWORD
        extern  rm_winfunc_both     ; BYTE
        extern  old_int2f           ; DWORD
        extern  _driver_load        ; void far cdecl driver_load(WORD hInst)
        extern  _on_int2f           ; void far cdecl on_int2f(WORD ax)

segment _DATA
save_ss dw      0
save_sp dw      0
vdd_entry dd    0
i2f_ss  dw      0
i2f_sp  dw      0
i2f_busy db     0

%ifndef OLDWIN
; own stack for the INT 2Fh notifications (a segment of its own, DGROUP is
; full): they arrive on whatever stack the VDD or WINVBE.386 uses (the VMM's
; small locked stack), and a mode set through the BIOS goes deep
segment I2F_STACK public class=FAR_DATA use16 align=16
i2f_stack times 4096 db 0
i2f_top:
%endif

segment ENTRY_TEXT public class=CODE use16 align=16

; DWORD far cdecl nvx_pm_fill_call(x,y,w,h,color)
; VxD PM API client registers: EBX=operation, ECX=x, EDX=y,
; ESI=width, EDI=height, EAX=color. The PM API returns status in EAX.
        global  _nvx_pm_fill_call
_nvx_pm_fill_call:
        push    bp
        mov     bp,sp
        push    ebx
        push    esi
        push    edi
        movzx   ecx,word [bp+6]
        movzx   edx,word [bp+8]
        movzx   esi,word [bp+10]
        movzx   edi,word [bp+12]
        mov     eax,dword [bp+14]
        mov     ebx,1
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     edi
        pop     esi
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_mode_call(width,height,bpp)
; EBX=2, ECX=width, EDX=height, ESI=bpp. EAX=0 means committed.
        global  _nvx_pm_mode_call
_nvx_pm_mode_call:
        push    bp
        mov     bp,sp
        push    ebx
        push    esi
        movzx   ecx,word [bp+6]
        movzx   edx,word [bp+8]
        movzx   esi,word [bp+10]
        mov     ebx,2
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     esi
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_attach_call()
; EBX=8. EAX=0 means the VxD has attached the adapter (OpenRM) in this call.
        global  _nvx_pm_attach_call
_nvx_pm_attach_call:
        push    bp
        mov     bp,sp
        push    ebx
        mov     ebx,8
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_query_mode_call()
; EBX=3. EAX packs native width in the high word and height in the low word.
        global  _nvx_pm_query_mode_call
_nvx_pm_query_mode_call:
        push    bp
        mov     bp,sp
        push    ebx
        mov     ebx,3
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_enum_mode_call(index)
; EBX=9, ECX=index. EAX packs width (high) and height (low); 0 past the end.
        global  _nvx_pm_enum_mode_call
_nvx_pm_enum_mode_call:
        push    bp
        mov     bp,sp
        push    ebx
        movzx   ecx,word [bp+6]
        mov     ebx,9
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_query_framebuffer_call()
; EBX=6. EAX returns the physical BAR1 address of the active RM scanout.
        global  _nvx_pm_query_framebuffer_call
_nvx_pm_query_framebuffer_call:
        push    bp
        mov     bp,sp
        push    ebx
        mov     ebx,6
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_query_framebuffer_mapping_call()
; EBX=7. EAX returns the OpenRM MapToCpu address for GDI LFB writes.
        global  _nvx_pm_query_framebuffer_mapping_call
_nvx_pm_query_framebuffer_mapping_call:
        push    bp
        mov     bp,sp
        push    ebx
        mov     ebx,7
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_copy_call(sx,sy,dx,dy,width,height)
; EBX=4. Pack each coordinate pair into one 32-bit PM client register:
; ECX=(sy<<16)|sx, EDX=(dy<<16)|dx, ESI=(height<<16)|width.
        global  _nvx_pm_copy_call
_nvx_pm_copy_call:
        push    bp
        mov     bp,sp
        push    ebx
        push    esi
        push    edi
        movzx   ecx,word [bp+8]
        shl     ecx,16
        mov     cx,word [bp+6]
        movzx   edx,word [bp+12]
        shl     edx,16
        mov     dx,word [bp+10]
        movzx   esi,word [bp+16]
        shl     esi,16
        mov     si,word [bp+14]
        mov     ebx,4
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     edi
        pop     esi
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_readback_call(x,y,color)
; EBX=5, ECX=x, EDX=y, EAX=expected XRGB color. The VxD compares one
; scanout pixel through the miniport and returns zero only on a match.
        global  _nvx_pm_readback_call
_nvx_pm_readback_call:
        push    bp
        mov     bp,sp
        push    ebx
        movzx   ecx,word [bp+6]
        movzx   edx,word [bp+8]
        mov     eax,dword [bp+10]
        mov     ebx,5
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_cursor_image_call(linear, wh, visible)
; EBX=10, ECX=linear address of the pixels (0 = keep image), EDX=(h<<16)|w,
; ESI=visible. Returns 0 on success.
        global  _nvx_pm_cursor_image_call
_nvx_pm_cursor_image_call:
        push    bp
        mov     bp,sp
        push    ebx
        push    esi
        mov     ecx,dword [bp+6]
        mov     edx,dword [bp+10]
        movzx   esi,word [bp+14]
        mov     ebx,10
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     esi
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_cursor_move_call(x, y)   EBX=11, ECX=x, EDX=y (signed)
        global  _nvx_pm_cursor_move_call
_nvx_pm_cursor_move_call:
        push    bp
        mov     bp,sp
        push    ebx
        movsx   ecx,word [bp+6]
        movsx   edx,word [bp+8]
        mov     ebx,11
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_cursor_query_call(void)   EBX=12, 0 = supported
        global  _nvx_pm_cursor_query_call
_nvx_pm_cursor_query_call:
        push    bp
        mov     bp,sp
        push    ebx
        mov     ebx,12
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

; DWORD far cdecl nvx_pm_log_call(DWORD linear, WORD len)   EBX=13
        global  _nvx_pm_log_call
_nvx_pm_log_call:
        push    bp
        mov     bp,sp
        push    ebx
        mov     ecx,[bp+6]
        movzx   edx,word [bp+10]
        mov     ebx,13
        call    far [_nvx_vxd_api_entry_asm wrt DGROUP]
        mov     edx,eax
        shr     edx,16
        pop     ebx
        pop     bp
        retf

        global  LibEntry
..start:
LibEntry:
%ifdef MARK
        mov     al,'L'
        mov     dx,03F8h
        out     dx,al
%endif
        push    bp
        mov     bp,sp
        push    ds
        push    si
        push    di
        push    di                  ; hInstance
        call    far _driver_load
        add     sp,2
        pop     di
        pop     si
        pop     ds
        pop     bp
        mov     ax,1
        retf

; ---------------------------------------------------------------------
; void far rm_int10(void)  -- real mode only, uses global rmr
        global  rm_int10
rm_int10:
        pushf                       ; keep the caller's interrupt flag
        pushad
        push    ds
        push    es
        mov     ax,DGROUP
        mov     ds,ax
        mov     [save_ss wrt DGROUP],ss
        mov     [save_sp wrt DGROUP],sp
        mov     ax,[rm_stack_seg wrt DGROUP]
        or      ax,ax
        jz      .nostk
        cli
        mov     ss,ax
        mov     sp,[rm_stack_top wrt DGROUP]
        sti
.nostk:
        push    ds
        mov     edi,[rmr+0 wrt DGROUP]
        mov     esi,[rmr+4 wrt DGROUP]
        mov     ebp,[rmr+8 wrt DGROUP]
        mov     ebx,[rmr+16 wrt DGROUP]
        mov     edx,[rmr+20 wrt DGROUP]
        mov     ecx,[rmr+24 wrt DGROUP]
        mov     eax,[rmr+28 wrt DGROUP]
        mov     es,[rmr+34 wrt DGROUP]
        int     10h
        pop     ds                  ; DGROUP
        pushf
        mov     [rmr+0 wrt DGROUP],edi
        mov     [rmr+4 wrt DGROUP],esi
        mov     [rmr+8 wrt DGROUP],ebp
        mov     [rmr+16 wrt DGROUP],ebx
        mov     [rmr+20 wrt DGROUP],edx
        mov     [rmr+24 wrt DGROUP],ecx
        mov     [rmr+28 wrt DGROUP],eax
        mov     [rmr+34 wrt DGROUP],es
        pop     ax
        mov     [rmr+32 wrt DGROUP],ax
        cli
        mov     ss,[save_ss wrt DGROUP]
        mov     sp,[save_sp wrt DGROUP]
        pop     es
        pop     ds
        popad
        popf
        retf

; ---------------------------------------------------------------------
; void far rm_winfunc(WORD pos)  -- pos in DX, real mode only
        global  rm_winfunc
rm_winfunc:
        pushf                       ; some BIOS window functions leave IF clear
        pushad
        push    ds
        push    es
        mov     ax,DGROUP
        mov     ds,ax
        push    dx
        xor     bx,bx
        call    far [rm_winfunc_ptr wrt DGROUP]
        pop     dx
        cmp     byte [rm_winfunc_both wrt DGROUP],0
        je      .done
        mov     bx,1
        call    far [rm_winfunc_ptr wrt DGROUP]
.done:
        pop     es
        pop     ds
        popad
        popf
        retf

; ---------------------------------------------------------------------
; INT 2Fh hook: 4001h = going to background, 4002h = coming to foreground
int2f_handler:
        cmp     ax,4001h
        je      .ours
        cmp     ax,4002h
        je      .ours
        cmp     ax,0B57Eh           ; WVB_NOTIFY from WINVBE.386 (BX = event)
        je      .ours
        ; chain to old handler
        sub     sp,4
        push    bp
        mov     bp,sp
        push    ds
        push    ax
        mov     ax,DGROUP
        mov     ds,ax
        mov     ax,[old_int2f wrt DGROUP]
        mov     [bp+2],ax
        mov     ax,[old_int2f+2 wrt DGROUP]
        mov     [bp+4],ax
        pop     ax
        pop     ds
        pop     bp
        retf
.ours:
        push    bp
        mov     bp,sp
        pushad
        push    ds
        push    es
        push    fs
        push    gs
        mov     cx,DGROUP
        mov     ds,cx
%ifndef OLDWIN
        cmp     byte [i2f_busy wrt DGROUP],0
        jne     .same                       ; nested: stay on this stack
        mov     byte [i2f_busy wrt DGROUP],1
        mov     [i2f_ss wrt DGROUP],ss
        mov     [i2f_sp wrt DGROUP],sp
        mov     dx,seg i2f_top
        cli
        mov     ss,dx
        mov     sp,i2f_top
        sti
        push    bx
        push    ax
        call    far _on_int2f
        add     sp,4
        cli
        mov     ss,[i2f_ss wrt DGROUP]
        mov     sp,[i2f_sp wrt DGROUP]
        sti
        mov     byte [i2f_busy wrt DGROUP],0
        jmp     .done
%endif
.same:  push    bx
        push    ax
        call    far _on_int2f
        add     sp,4
.done:  pop     gs
        pop     fs
        pop     es
        pop     ds
        popad
        and     word [bp+6],0FFFEh  ; clear carry in iret frame
        pop     bp
        iret

        global  hook_int2f
hook_int2f:
        push    ds
        push    es
        push    bx
        push    dx
        mov     ax,DGROUP
        mov     ds,ax
        mov     ax,352Fh
        int     21h
        mov     [old_int2f wrt DGROUP],bx
        mov     [old_int2f+2 wrt DGROUP],es
        push    ds
        mov     dx,int2f_handler
        mov     ax,cs
        mov     ds,ax
        mov     ax,252Fh
        int     21h
        pop     ds
        pop     dx
        pop     bx
        pop     es
        pop     ds
        retf

; ---------------------------------------------------------------------
; vdd_assist(on): Windows 3.x 386 enhanced mode only (INT 2Fh 1600h).
; AX=4000h asks the VDD for VM-assisted save/restore: it then sends us
; 4001h/4002h instead of trying to restore a SVGA mode it does not know.
; AX=4007h ends it.  Returns AX = 1 when enhanced mode was found.
        global  vdd_assist
        extern  _screen_busy
vdd_assist:
        push    bp
        mov     bp,sp
        push    bx
        push    cx
        push    dx
        push    si
        push    di
        push    es
        push    ds
        mov     ax,DGROUP
        mov     ds,ax
        mov     ax,1600h
        int     2Fh
        test    al,7Fh
        jz      .none
        cmp     word [bp+6],0
        je      .off
        cmp     word [bp+6],1
        je      .i4000
        ; register with the VDD like VGA.DRV does (VDD PM API 0Ch):
        ; BX = latch byte offset (none), DX = 0, SI = our "screen busy" byte
        xor     di,di
        mov     es,di
        mov     ax,1684h
        mov     bx,000Ah
        int     2Fh
        mov     ax,es
        or      ax,di
        jz      .i4000
        mov     [vdd_entry wrt DGROUP],di
        mov     [vdd_entry+2 wrt DGROUP],es
        mov     ax,000Ch
        mov     bx,0FFFFh
        xor     dx,dx
        mov     si,_screen_busy
        call    far [vdd_entry wrt DGROUP]
        mov     ax,2
        jmp     .out
.i4000: mov     ax,4000h
        int     2Fh
        mov     ax,1
        jmp     .out
.off:   mov     ax,4007h
        int     2Fh
        mov     ax,1
        jmp     .out
.none:  xor     ax,ax
.out:   pop     ds
        pop     es
        pop     di
        pop     si
        pop     dx
        pop     cx
        pop     bx
        pop     bp
        retf

        global  unhook_int2f
unhook_int2f:
        push    ds
        push    dx
        mov     ax,DGROUP
        mov     ds,ax
        mov     dx,[old_int2f wrt DGROUP]
        mov     ax,[old_int2f+2 wrt DGROUP]
        or      ax,dx
        jz      .no
        mov     ax,[old_int2f+2 wrt DGROUP]
        push    ds
        mov     ds,ax
        mov     ax,252Fh
        int     21h
        pop     ds
        mov     word [old_int2f wrt DGROUP],0
        mov     word [old_int2f+2 wrt DGROUP],0
.no:
        pop     dx
        pop     ds
        retf

%ifndef OLDWIN
; ---------------------------------------------------------------------
; DIB engine mode (dibeng.c): the drawing entry points GDI calls go to
; DIBENG.DLL when dibeng_on is set, else to WINVBE's own functions. Only
; AX, ECX and ES change - not used by the Pascal calling convention.
; The DIB_xxxExt functions take one more argument (the last one): the
; screen PDEVICE or the palettized flag, pushed below the return address.
        extern  dibeng_on           ; BYTE
        extern  dibeng_hwc          ; BYTE
        extern  dibe_tab             ; DWORD[]
        extern  scr_pdev            ; DWORD
        extern  dib_palettized      ; WORD

%macro DIBFWD 3                     ; stub, own function, dibe_tab index
        extern  %2
        global  %1
%1:
        mov     ax,DGROUP
        mov     es,ax
        cmp     byte [es:dibeng_on wrt DGROUP],0
        jne     %%dib
        jmp     far %2
%%dib:
        jmp     far [es:dibe_tab + 4*%3 wrt DGROUP]
%endmacro

%macro DIBFWDP 3                    ; + the screen PDEVICE
        extern  %2
        global  %1
%1:
        mov     ax,DGROUP
        mov     es,ax
        cmp     byte [es:dibeng_on wrt DGROUP],0
        jne     %%dib
        jmp     far %2
%%dib:
        pop     ecx
        push    dword [es:scr_pdev wrt DGROUP]
        push    ecx
        jmp     far [es:dibe_tab + 4*%3 wrt DGROUP]
%endmacro

%macro DIBFWDW 3                    ; + the palettized flag
        extern  %2
        global  %1
%1:
        mov     ax,DGROUP
        mov     es,ax
        cmp     byte [es:dibeng_on wrt DGROUP],0
        jne     %%dib
        jmp     far %2
%%dib:
        pop     ecx
        push    word [es:dib_palettized wrt DGROUP]
        push    ecx
        jmp     far [es:dibe_tab + 4*%3 wrt DGROUP]
%endmacro

; BitBlt: with the DIB engine on, NVXDIBBITBLT (blt.c) takes screen copies
; to the GPU and forwards the rest
        extern  BITBLT
        extern  NVXDIBBITBLT
        global  W_BITBLT
W_BITBLT:
        mov     ax,DGROUP
        mov     es,ax
        cmp     byte [es:dibeng_on wrt DGROUP],0
        jne     .dib
        jmp     far BITBLT
.dib:
        jmp     far NVXDIBBITBLT
        DIBFWD  W_COLORINFO, COLORINFO, 1
        DIBFWD  W_ENUMDFONTS, ENUMDFONTS, 2
        DIBFWDP W_ENUMOBJ, ENUMOBJ, 3
        DIBFWD  W_OUTPUT, OUTPUT, 4
        DIBFWD  W_PIXEL, PIXEL, 5
        DIBFWDP W_REALIZEOBJECT, REALIZEOBJECT, 6
        DIBFWD  W_STRBLT, STRBLT, 7
        DIBFWD  W_SCANLR, SCANLR, 8
        DIBFWD  W_DEVICEMODE, DEVICEMODE, 9
        DIBFWD  W_EXTTEXTOUT, EXTTEXTOUT, 10
        DIBFWD  W_GETCHARWIDTH, GETCHARWIDTH, 11
        DIBFWD  W_DEVICEBITMAP, DEVICEBITMAP, 12
        DIBFWD  W_FASTBORDER, FASTBORDER, 13
        DIBFWD  W_SETATTRIBUTE, SETATTRIBUTE, 14
        DIBFWDW W_DEVICEBITMAPBITS, DEVICEBITMAPBITS, 15
        DIBFWD  W_CREATEBITMAP, CREATEBITMAP, 16
        DIBFWD  W_DIBTODEVICE, DIBTODEVICE, 17
        DIBFWDP W_GETPALETTE, GETPALETTE, 18
        DIBFWDP W_SETPALETTETRANSLATE, SETPALETTETRANSLATE, 19
        DIBFWDP W_GETPALETTETRANSLATE, GETPALETTETRANSLATE, 20
        DIBFWDP W_UPDATECOLORS, UPDATECOLORS, 21
        DIBFWD  W_STRETCHBLT, STRETCHBLT, 22
        DIBFWD  W_STRETCHDIBITS, STRETCHDIBITS, 23
        DIBFWD  W_SELECTBITMAP, SELECTBITMAP, 24
        DIBFWD  W_BITMAPBITS, BITMAPBITS, 25
        DIBFWD  W_INQUIRE, INQUIRE, 26
        extern  MOVECURSOR
        extern  NVXHWMOVECURSOR
        global  W_MOVECURSOR
W_MOVECURSOR:
        mov     ax,DGROUP
        mov     es,ax
        cmp     byte [es:dibeng_on wrt DGROUP],0
        jne     .dib
        jmp     far MOVECURSOR
.dib:
        cmp     byte [es:dibeng_hwc wrt DGROUP],0
        je      .eng
        jmp     far NVXHWMOVECURSOR
.eng:
        pop     ecx
        push    dword [es:scr_pdev wrt DGROUP]
        push    ecx
        jmp     far [es:dibe_tab + 4*28 wrt DGROUP]
%endif
