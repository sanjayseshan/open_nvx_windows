#ifndef NVX_WDDM_VIDPN_H
#define NVX_WDDM_VIDPN_H
/* Plain-C interface between the KMD shim and the VidPN implementation, which is
 * compiled against the real WDK headers (see include/wddm_sal.h). */
typedef struct NvxVidPnMode { unsigned w, h, htotal, vtotal, hz; } NvxVidPnMode;
extern const NvxVidPnMode g_NvxVidPnModes[];
extern const unsigned g_NvxVidPnModeCount;
extern unsigned g_NvxHeadCount;
extern unsigned g_NvxCommitW[2], g_NvxCommitH[2];

/* All return NTSTATUS-compatible 32-bit values. */
long NvxVidPnIsSupported(void *dxgkInterface, void *isSupportedArg);
long NvxVidPnEnumCofunc(void *dxgkInterface, void *enumArg, unsigned *outW, unsigned *outH);
long NvxVidPnRecommendFunctional(void *dxgkInterface, void *recommendArg, unsigned *outW, unsigned *outH);
long NvxVidPnRecommendTopology(void *dxgkInterface, void *recommendArg);
long NvxVidPnRecommendMonitorModes(void *dxgkInterface, void *recommendArg);
long NvxVidPnCommit(void *dxgkInterface, void *commitArg, unsigned *outW, unsigned *outH);
long NvxVidPnQueryEdid(unsigned uid, unsigned offset, unsigned length, unsigned char *buffer);
#endif
