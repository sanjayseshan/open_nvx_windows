#include <nv.h>
#include <osapi.h>
extern int RmInitRm(void);
int nvx_openrm_probe_global(void)
{
    return RmInitRm();
}
int nvx_openrm_probe_private(nv_state_t *nv)
{
    int status = RmInitPrivateState(nv);
    RmFreePrivateState(nv);
    return status;
}
int nvx_openrm_probe_adapter(nv_state_t *nv)
{
    int status = RmInitAdapter(nv);
    RmShutdownAdapter(nv);
    return status;
}
