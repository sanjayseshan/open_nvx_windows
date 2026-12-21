/* UMD <-> KMD private escape protocol (D3DKMTEscape / DxgkDdiEscape). Our own ABI. */
#ifndef NVX_ESCAPE_H
#define NVX_ESCAPE_H
#define NVX_ESC_MAGIC 0x5845564eu /* 'NVEX' */
#define NVX_ESC_PING  1           /* reply: version, head count */
#define NVX_ESC_LOG   2           /* arg2 = byte count of text that follows the header; KMD prints it to serial */
#define NVX_ESC_LOG_MAX 240
/* XDDM miniport 3D/RMAPI request for the nouveau winsys (same codes as XP DrvEscape,
 * NVX_ESCAPE_* in src_driver/nvx_3d_abi.h). In: arg0 = escape code, arg1 = input
 * bytes, arg2 = output bytes; payload of max(arg1, arg2) bytes follows the header
 * and is rewritten with the output. Out: status = NTSTATUS, arg0 = bytes returned
 * (1 when none; 0 on failure). */
#define NVX_ESC_XDDM  3
/* GPU present: copy a linear GART buffer rectangle into a video-memory-segment allocation that the caller
 * has locked (DstUserVa). The 3D present request follows the header (struct NVX_WDDM_PRESENT_ESC). */
#define NVX_ESC_PRESENT_GPU 4
typedef struct _NVX_ESCAPE {
    unsigned int magic;
    unsigned int op;
    unsigned int status;   /* out */
    unsigned int arg0;     /* out for PING: protocol version */
    unsigned int arg1;     /* out for PING: head count */
    unsigned int arg2;
} NVX_ESCAPE;
#endif
