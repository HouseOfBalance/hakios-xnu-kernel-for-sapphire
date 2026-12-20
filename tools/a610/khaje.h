/* Simulated dependencies only. Keep the firmware-owned SMMU intact.
 * Wrapper and queue ordering are test policy, not a hardware recipe. */
#include "../../drivers/board/khaje_gpu.h"
enum { KH_SMMU=CLOCKS+2, KH_WRAPPER, KH_QUEUE, KH_READY };
typedef struct { Power power; unsigned stage,attached,wrapper,queue; } KhajeMock;

static int khaje_stop(KhajeMock *m) {
    if(m->power.busy) return BUSY;
    if(!m->stage) return DUPLICATE;
    m->queue=0;
    m->wrapper=0;
    m->attached=0;
    int rc=shutdown(&m->power);
    if(!rc) m->stage=0;
    return rc;
}

static int khaje_start(KhajeMock *m,const struct khaje_gpu_profile *p,unsigned fail) {
    if(!khaje_matches(p) || fail>KH_READY) return INVALID;
    if(m->stage || m->attached || m->wrapper || m->queue) return DUPLICATE;
    int rc=startup(&m->power,fail);
    if(rc) return rc;
    m->stage=KH_SMMU;
    /* A context can only be borrowed after its clock vote is present. */
    if(fail==KH_SMMU) goto rollback;
    m->attached=1;
    m->stage=KH_WRAPPER;
    if(fail==KH_WRAPPER) goto rollback;
    m->wrapper=1;
    m->stage=KH_QUEUE;
    if(fail==KH_QUEUE) goto rollback;
    m->queue=1;
    m->stage=KH_READY;
    return OK;
rollback:
    rc=khaje_stop(m);
    return rc?rc:INJECTED;
}
