/* CPU oracle for an ARM LPAE S1 context with a 4 KiB granule. */
#ifndef SAPPHIRE_DMA_TEST_H
#define SAPPHIRE_DMA_TEST_H
#include "sapphire_cp_test.h"
#include "sapphire_fw_test.h"
#include "sapphire_dma.h"

struct dma_fixture {
    struct cp_fixture cp;
    unsigned reject, flip, wrong, late, verified;
    uint64_t tables[5120] __attribute__((aligned(4096)));
    uint8_t sqe[4096], zap[8192], restore[4096];
};
/* Walk by descriptor, not by the driver's allocation order. */
static uint64_t dma_translate(const struct a610_dma *d, unsigned va, bool write)
{
    const uint64_t *p=d->pt;
    for (int shift=30; shift>12; shift-=9) {
        uint64_t entry=p[(va>>shift)&511], next=entry&~4095ull;
        if ((entry&4095)!=3 || next<=d->root || next-d->root>=40960) return 0;
        p=d->pt+(next-d->root)/8;
    }
    uint64_t leaf=p[(va>>12)&511];
    if ((leaf&0xfffff00000000f7full)!=0x0060000000000f47ull ||
        (write && (leaf&128))) return 0;
    return (leaf&0xfffffff000ull)|(va&4095);
}
static bool dma_verify(void *cookie, const struct a610_images *f,
    const struct a610_dma *d, unsigned epoch)
{
    struct dma_fixture *m=cookie;
    if (m->reject || !epoch || f->mdt.bytes!=212 || d->info.loads!=2 ||
        d->info.version!=0xabc345 || m->sqe[0]!=10 || m->zap[4096]!=5) return false;
    m->verified=epoch;
    return true;
}
static unsigned dma_step(void *cookie, const struct a610_dma *d,
    unsigned stage, bool on, unsigned epoch)
{
    struct dma_fixture *m=cookie;
    if (m->verified!=epoch || (on && stage==CP_SMMU &&
        dma_translate(d,0x400000,false)!=d->pa[2])) return 0;
    if (!on && m->wrong==stage) return epoch-1;
    if (on && stage==CP_RING) {
        if (m->flip==1) m->tables[0]=0;
        if (m->flip==2) m->tables[511]=d->root|3;
        if (m->flip==3) m->tables[1024]^=128;
    }
    if (!power_step(&m->cp.owner,stage,on,epoch)) return 0;
    return on && m->late==stage ? epoch-1 : epoch;
}
static int a610_dma_run(const struct khaje_gpu_profile *p, const struct a610_supplies *s,
    const struct a610_layout *layout, const struct a610_smmu *config, unsigned *pixels)
{
    static struct dma_fixture m;
    __builtin_memset(&m,0,sizeof(m));
    struct cp_fixture *c=&m.cp;
    c->bus.rails=3;
    const struct k7_ops ops={cp_map,cp_unmap,bus_read,cp_write,cp_delay};
    struct a610_engine h={0};
    struct a610_dma d={
        .memory={c->ring,c->scratch,32768,4096,0x200000,0x210000,0x400000,4096,0x300000},
        .pa={0x120000000ull,0x82000000,0x83000000,0x84000000},
        .target={m.sqe,4096,m.zap,8192,0x91000000},
        .restore=m.restore,.pt=m.tables,.root=0x85000000,
        .verify=dma_verify,.step=dma_step,.cookie=&m
    };
    uint8_t header[212];
    struct a610_images f=fw_fixture(header);
#define DMA9(x) do { if (!(x)) return __LINE__; } while (0)
struct a610_smmu policy=*config;
#define GO() a610_dma_start(&h,p,s,layout,&policy,&ops,c,&d,&f)
#define ACK() do { c->owner.stop_ack=c->owner.invalidate_ack=h.device.epoch; } while (0)
    DMA9(a610_smmu_matches(config));
    for (unsigned i=0; i<sizeof(policy); ++i) {
        ((uint8_t *)&policy)[i]^=1;
        DMA9(!GO() && !m.verified && !c->bus.writes);
        policy=*config;
    }
    f.sqe.bytes=7;
    DMA9(!GO() && !c->bus.writes && !m.verified);
    f.sqe.bytes=16;
    m.reject=1;
    DMA9(!GO() && !m.verified && !c->bus.writes);
    m.reject=0;
    const uint64_t bad[]={0,1,0x85001000,0x91001000,0x82000000,0x120000001ull,1ull<<40,(1ull<<40)-4096};
    for (unsigned i=0; i<sizeof(bad)/sizeof(*bad); ++i) {
        d.pa[0]=bad[i]; DMA9(!GO() && !m.verified && !c->bus.writes);
    }
    d.pa[0]=0x120000000ull;
    d.memory.sqe_bytes=8192; DMA9(!GO()); d.memory.sqe_bytes=4096;
    d.memory.scratch_va=0x200000; DMA9(!GO()); d.memory.scratch_va=0x210000;
    d.target.sqe=m.restore; DMA9(!GO()); d.target.sqe=m.sqe;
    for (unsigned stage=CP_SQE; stage<=CP_RING; ++stage) {
        c->owner.fail=stage;
        c->owner.invalidate_ack=h.device.epoch+1;
        DMA9(!GO() && !c->mapped && !c->writes && !h.device.held && !d.live);
    }
    c->owner.fail=0;
    /* A stale acquisition reply after the SMMU or ring was published
     * must leave the stage held until it is explicitly drained. */
    for (m.late=CP_SMMU; m.late<=CP_RING; ++m.late) {
        DMA9(!GO() && h.device.held==m.late && d.live && m.tables[0] && !c->writes);
        ACK(); DMA9(a610_end(&h.device) && !m.tables[0] && !d.live);
    }
    m.late=0;
    for (m.flip=1; m.flip<=3; ++m.flip) {
        DMA9(!GO() && !c->writes && h.device.held==CP_RING);
        ACK(); DMA9(a610_end(&h.device) && !d.live);
    }
    m.flip=0;
    DMA9(GO() && d.live==h.device.epoch && c->packet==1);
    DMA9(!dma_translate(&d,0x1fffff,false) && !dma_translate(&d,0x208000,false));
    DMA9(!dma_translate(&d,0x401000,false) && !dma_translate(&d,0x91000000,false));
    for (unsigned i=0; i<32768; i+=4096) {
        DMA9(dma_translate(&d,0x200000+i,false)==d.pa[0]+i);
        DMA9(!dma_translate(&d,0x200000+i,true));
    }
    DMA9(!dma_translate(&d,0x400000,true) && dma_translate(&d,0x400fff,false)==d.pa[2]+4095);
    DMA9(dma_translate(&d,0x300000,true)==d.pa[3]);
    struct a610_queue *q=&h.device.queue;
    DMA9(a610_submit(q,pixels,16,1)==A610_OK);
    DMA9(dma_translate(&d,q->ring[12],true)==d.pa[1]);
    DMA9(dma_translate(&d,q->ring[32],true)==d.pa[1]+64);
    DMA9(a610_consume(q) && a610_wait(q,10)==A610_OK);
    ACK();
    m.wrong=CP_RING;
    DMA9(!a610_end(&h.device) && c->mapped && !GO());
    m.wrong=CP_SMMU;
    DMA9(!a610_end(&h.device) && !c->mapped && d.live && m.tables[0] && !GO());
    m.wrong=0;
    DMA9(a610_end(&h.device) && !d.live && !m.tables[0] && !m.sqe[0]);
    for (unsigned i=0; i<5120; ++i) DMA9(!m.tables[i]);
    unsigned prev=h.device.epoch;
    __builtin_memset((void *)c->regs,0,sizeof(c->regs));
    c->packet=0;
    d.pa[1]+=4096;
    DMA9(GO() && d.live==prev+1 && dma_translate(&d,0x210000,true)==0x82001000);
    ACK(); DMA9(a610_end(&h.device) && !c->bad && !c->owner.bad && !c->bus.bad);
#undef DMA9
#undef ACK
#undef GO
    return 0;
}
#ifndef KERNEL
static int sapphire_dma_test(unsigned *pixels)
{
    const struct khaje_gpu_profile p={0x06010001,0x5900000,0x90000,0x59a0000,0x10000,177,0,1,1,4};
    const struct a610_layout layout={0x5990000,0x9000,0x1400000,0x1f0000};
    if (sapphire_cp_test(pixels) || sapphire_fw_test(pixels)) return -1;
    const struct a610_smmu policy={5,4,1,1,0xa8000,1};
    return a610_dma_run(&p,&a610_expected,&layout,&policy,pixels);
}
#endif
#endif
