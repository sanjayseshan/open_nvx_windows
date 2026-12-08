#ifndef NVX_OPENRM_XP_ASSERT_H
#define NVX_OPENRM_XP_ASSERT_H
#include <libraries/utils/nvassert.h>
#undef NV_ASSERT_FAILED
#undef NV_ASSERT_FAILED_FUNC
#undef NV_ASSERT_FAILED_PRECOMP
#define NV_ASSERT_FAILED(message) nvx_rm_assert(__FILE__,__LINE__)
#define NV_ASSERT_FAILED_FUNC(message) nvx_rm_assert(__FILE__,__LINE__)
#define NV_ASSERT_FAILED_PRECOMP(message) nvx_rm_assert(__FILE__,__LINE__)
#undef NV_ASSERT
#undef NV_ASSERT_OR_RETURN
#undef NV_ASSERT_OK_OR_RETURN
#undef NV_ASSERT_CHECKED
#undef NV_ASSERT_FAILED
#define NV_ASSERT(expr) do { if(!(expr)) nvx_rm_assert(__FILE__,__LINE__); } while(0)
#define NV_ASSERT_OR_RETURN(expr,status) do { if(!(expr)) { nvx_rm_assert(__FILE__,__LINE__); return (status); } } while(0)
#define NV_ASSERT_OK_OR_RETURN(expr) do { NV_STATUS nvx_status=(expr); if(nvx_status!=NV_OK) return nvx_status; } while(0)
#if PORT_IS_CHECKED_BUILD
#define NV_ASSERT_CHECKED(expr) NV_ASSERT(expr)
#else
#define NV_ASSERT_CHECKED(expr) do { } while (0)
#endif
#define NV_ASSERT_FAILED(message) nvx_rm_assert(__FILE__,__LINE__)
#endif
