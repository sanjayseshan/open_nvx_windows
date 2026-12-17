/* UMD <-> KMD private escape protocol (D3DKMTEscape / DxgkDdiEscape). Our own ABI. */
#ifndef NVX_ESCAPE_H
#define NVX_ESCAPE_H
#define NVX_ESC_MAGIC 0x5845564eu /* 'NVEX' */
#define NVX_ESC_PING  1           /* reply: version, head count */
#define NVX_ESC_LOG   2           /* arg2 = byte count of text that follows the header; KMD prints it to serial */
#define NVX_ESC_LOG_MAX 240
typedef struct _NVX_ESCAPE {
    unsigned int magic;
    unsigned int op;
    unsigned int status;   /* out */
    unsigned int arg0;     /* out for PING: protocol version */
    unsigned int arg1;     /* out for PING: head count */
    unsigned int arg2;
} NVX_ESCAPE;
#endif
