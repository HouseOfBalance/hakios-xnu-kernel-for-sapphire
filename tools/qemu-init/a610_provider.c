/* Same provider path on Windows and in QMP launchd. All registers and
 * firmware are synthetic. This fixture never installs a hardware provider. */
#if defined(SAPPHIRE_QMP_TEST) || defined(SAPPHIRE_RAM_SELFTEST)
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#ifdef __APPLE__
/* The standalone test launchd has no libSystem. Avoid lowering these
 * loops back into calls when compiling the firmware staging helpers. */
void *memcpy(void *dst, const void *src, size_t bytes)
{
    volatile uint8_t *to=dst;
    const uint8_t *from=src;
    while (bytes--) *to++=*from++;
    return dst;
}
void *memset(void *dst, int value, size_t bytes)
{
    volatile uint8_t *to=dst;
    while (bytes--) *to++=(uint8_t)value;
    return dst;
}
#endif
#include "../../drivers/board/sapphire_gpu_test.h"
#include "../../drivers/board/sapphire_dma_test.h"
#include "../../drivers/board/sapphire_provider.h"

struct parent_mock {
    struct dma_fixture *dma;
    unsigned epoch, revoked, revoke_at, tamper_after_map, stale_fw, stale_bank;
};

/* Exact fixture comparison for the tests only. The board must rely on
 * platform authentication of pinned SQE and ZAP instead. */
static unsigned fixture_firmware(void *arg, const struct a610_images *f,
    const struct a610_dma *d, unsigned epoch)
{
    struct parent_mock *m=arg;
    uint8_t header[212];
    struct a610_images ref=fw_fixture(header);
    if (epoch!=m->epoch || f->sqe.bytes!=ref.sqe.bytes || f->mdt.bytes!=sizeof(header) ||
        d->target.sqe!=m->dma->sqe || d->target.zap!=m->dma->zap ||
        d->target.sqe_bytes!=4096 || d->target.zap_bytes!=8192 || d->target.zap_pa!=0x91000000)
        return 0;
    for (unsigned i=0;i<sizeof(header);i++) if (header[i]!=f->mdt.ptr[i]) return 0;
    for (unsigned i=0;i<ref.sqe.bytes;i++) if (ref.sqe.ptr[i]!=f->sqe.ptr[i]) return 0;
    for (unsigned i=0;i<4096;i++)
        if (d->target.sqe[i]!=(i<12?ref.sqe.ptr[i+4]:0)) return 0;
    for (unsigned i=0;i<8192;i++) {
        struct a610_blob b=ref.part[2+i/4096];
        if (d->target.zap[i]!=((i%4096)<b.bytes?b.ptr[i%4096]:0)) return 0;
    }
    if (!dma_verify(m->dma,f,d,epoch)) return 0;
    return m->stale_fw ? epoch+1 : epoch;
}

static unsigned fixture_owns(void *arg, const struct a610_grant *g, const struct a610_dma *d)
{
    struct parent_mock *m=arg;
    /* Synthetic bank and ASID allocated by this RAM fixture only. */
    if (m->revoked || g->bank!=2 || g->asid!=37 || g->root!=0x85000000 ||
        d->pt!=m->dma->tables || d->memory.ring!=m->dma->cp.ring ||
        d->memory.scratch!=m->dma->cp.scratch || d->restore!=m->dma->restore ||
        d->pa[0]!=0x120000000ull || d->pa[1]!=0x82000000 ||
        d->pa[2]!=0x83000000 || d->pa[3]!=0x84000000) return 0;
    return m->stale_bank ? m->epoch+1 : m->epoch;
}

static unsigned fixture_apply(void *arg, const struct a610_grant *g,
    const struct a610_dma *d, unsigned stage, bool on)
{
    struct parent_mock *m=arg;
    unsigned ack=dma_step(m->dma,d,stage,on,g->epoch);
    if (on && stage==m->revoke_at) m->revoked=1;
    if (on && stage==CP_SMMU && m->tamper_after_map) d->target.zap[8191]=1;
    return ack;
}

int sapphire_provider_test(void)
{
    unsigned pixels[16]={0};
    static struct dma_fixture m;
    __builtin_memset(&m,0,sizeof(m));
    struct cp_fixture *c=&m.cp;
    c->bus.rails=3;
    const struct k7_ops ops={cp_map,cp_unmap,bus_read,cp_write,cp_delay};
    const struct khaje_gpu_profile p={0x06010001,0x5900000,0x90000,0x59a0000,0x10000,177,0,1,1,4};
    const struct a610_layout layout={0x5990000,0x9000,0x1400000,0x1f0000};
    const struct a610_smmu policy={5,4,1,1,0xa8000,1};
    struct a610_engine h={0};
    struct a610_dma d={
        .memory={c->ring,c->scratch,32768,4096,0x200000,0x210000,0x400000,4096,0x300000},
        .pa={0x120000000ull,0x82000000,0x83000000,0x84000000},
        .target={m.sqe,4096,m.zap,8192,0x91000000},
        .restore=m.restore,.pt=m.tables,.root=0x85000000,
        .verify=a610_provider_verify,.step=a610_provider_step
    };
    uint8_t header[212];
    struct a610_images f=fw_fixture(header);
    struct parent_mock parent={.dma=&m,.epoch=1};
    struct a610_provider provider={
        .gpu=&p,.policy=&policy,.mapping=&d,.images=&f,.parent=&parent,
        .grant={1,2,37,0,1,0x85000000},
        .firmware=fixture_firmware,.owns=fixture_owns,.apply=fixture_apply
    };
    struct a610_grant *g=&provider.grant;
    d.cookie=&provider;
#define READY(x) do { if (!(x)) return __LINE__; } while (0)
#define START() a610_dma_start(&h,&p,&a610_expected,&layout,&policy,&ops,c,&d,&f)
    READY(!sapphire_dma_test(pixels));
    /* Valid layout and version, altered payload byte. */
    uint8_t altered[16];
    __builtin_memcpy(altered,f.sqe.ptr,sizeof(altered));
    altered[9]^=1;
    f.sqe.ptr=altered;
    READY(!START() && !d.live && !c->bus.writes && !c->writes);
    f=fw_fixture(header);
#define DENY() READY(!START() && !d.live && !h.device.held && !c->bus.writes && !c->writes && !m.sqe[0])
    header[210]^=1; DENY(); header[210]^=1;
    provider.firmware=NULL; DENY(); provider.firmware=fixture_firmware;
    provider.owns=NULL; DENY(); provider.owns=fixture_owns;
    provider.apply=NULL; DENY(); provider.apply=fixture_apply;
    parent.stale_fw=1; DENY(); parent.stale_fw=0;
    parent.stale_bank=1; DENY(); parent.stale_bank=0;
    g->bank=5; DENY(); g->bank=1; DENY(); g->bank=2;
    g->asid++; DENY(); g->asid--;
    g->sid++; DENY(); g->sid--;
    g->mask++; DENY(); g->mask--;
    g->root+=4096; DENY(); g->root-=4096;
    g->epoch=2; DENY(); g->epoch=1;
    d.pa[2]+=4096; DENY(); d.pa[2]-=4096;
    parent.revoked=1; DENY(); parent.revoked=0;
    parent.revoke_at=CP_ZAP;
    READY(!START() && !d.live && !c->writes && !h.device.held && !c->owner.depth && !m.tables[0]);
    parent.revoked=parent.revoke_at=0;
    parent.epoch=g->epoch=2;
    parent.tamper_after_map=1;
    READY(!START() && !c->writes && h.device.held==CP_SMMU && d.live==2 && m.tables[0]);
    c->owner.invalidate_ack=1;
    READY(!a610_end(&h.device) && !START() && m.tables[0]);
    c->owner.invalidate_ack=2;
    READY(a610_end(&h.device) && !d.live && !m.tables[0] && !m.zap[8191]);
    parent.tamper_after_map=0;
    READY(!START()); /* old grant cannot authorize the new engine epoch */
    parent.epoch=g->epoch=3;
    READY(START() && c->packet==1 && h.device.held==CP_RING && !START());
    c->owner.stop_ack=2;
    READY(!a610_end(&h.device) && c->mapped);
    c->owner.stop_ack=3;
    READY(!a610_end(&h.device) && !c->mapped && m.tables[0]);
    c->owner.invalidate_ack=3;
    READY(a610_end(&h.device) && !d.live && !m.tables[0] && !m.sqe[0] &&
        !c->bad && !c->owner.bad && !c->bus.bad && !c->owner.depth);
#undef DENY
#undef START
#undef READY
    return 0;
}
#endif
