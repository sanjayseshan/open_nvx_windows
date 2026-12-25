/*
 * The XP ICD's WGL bridge (submodules/mesa/src/nvx/nvx_wgl_bridge.c) supplies
 * these trace/profile hooks to the patched nouveau winsys. The WDDM UMD has no
 * WGL bridge; they are no-ops here. All return void and the callers' arguments
 * are discarded, so one empty body per name is ABI-safe on x64.
 */
#define NVX_TRACE_NOP(name) void name(void); void name(void) {}
NVX_TRACE_NOP(NvxWglRecordMesaInitFailure)
NVX_TRACE_NOP(NvxWglRecordMesaInitStage)
NVX_TRACE_NOP(NvxWglRecordNouveauBufferDwords)
NVX_TRACE_NOP(NvxWglRecordNouveauDrawState)
NVX_TRACE_NOP(NvxWglRecordNouveauGetparam)
NVX_TRACE_NOP(NvxWglRecordNouveauIoctl)
NVX_TRACE_NOP(NvxWglRecordNouveauObject)
NVX_TRACE_NOP(NvxWglRecordNouveauPushbuf)
NVX_TRACE_NOP(NvxWglRecordNouveauPushbufDwords)
NVX_TRACE_NOP(NvxWglRecordNouveauPushbufItem)
NVX_TRACE_NOP(NvxWglRecordNouveauSclass)
NVX_TRACE_NOP(NvxWglRecordNouveauShaderDwords)
NVX_TRACE_NOP(NvxWglRecordNouveauShadowProfile)
