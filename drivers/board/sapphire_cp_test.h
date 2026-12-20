/* Run the hardware startup path on fake pages. Reads of the published
 * init packet and PM4 stream are independent of the driver's encoder. */
#ifndef SAPPHIRE_CP_TEST_H
#define SAPPHIRE_CP_TEST_H
#include "sapphire_cp.h"
#include "sapphire_power_test.h"
#include "sapphire_bus_test.h"
struct cp_fixture {
    struct bus_fixture bus;
    struct power_mock owner;
    volatile uint32_t regs[4096];
    volatile uint32_t ring[8192] __attribute__((aligned(4096)));
    volatile uint32_t scratch[1024];
    unsigned mapped, fail_map, stall, packet, bad, reject, writes, authorized_epoch;
};
static bool cp_authorize(void *arg, unsigned epoch, const struct a610_memory *memory)
{
    struct power_mock *provider=arg;
    struct cp_fixture *m=(struct cp_fixture *)((char *)arg-__builtin_offsetof(struct cp_fixture,owner));
    return provider->depth==CP_RING && epoch==m->authorized_epoch &&
        memory->ring==m->ring && memory->scratch==m->scratch &&
        memory->ring_va==0x200000 && memory->scratch_va==0x210000 &&
        memory->sqe_va==0x400000 && memory->sqe_bytes==0x10000 && memory->restore_va==0x300000;
}
static uintptr_t cp_map(void *arg, unsigned pa)
{
    struct cp_fixture *m=arg;
    if (pa!=0x5900000) return bus_map(&m->bus,pa);
    if (m->owner.depth!=CP_RING || m->mapped) ++m->bad;
    if (m->fail_map) return 0;
    ++m->mapped;
    return (uintptr_t)m->regs;
}
static void cp_unmap(void *arg, uintptr_t va)
{
    struct cp_fixture *m=arg;
    if (va!=(uintptr_t)m->regs) { bus_unmap(&m->bus,va); return; }
    if (m->mapped!=1 || m->owner.depth>=CP_RING) ++m->bad;
    --m->mapped;
}
static void cp_write(void *arg, uintptr_t va, unsigned v)
{
    struct cp_fixture *m=arg;
    uintptr_t off=va-(uintptr_t)m->regs;
    if (off>=sizeof(m->regs)) { bus_write(&m->bus,va,v); return; }
    if (m->mapped!=1 || m->owner.depth!=CP_RING) ++m->bad;
    if (++m->writes!=m->reject) m->regs[off/4]=v;
}
static void cp_delay(void *arg, unsigned us)
{
    struct cp_fixture *m=arg;
    if (!m->mapped || m->stall || m->regs[0x807]!=11 || m->packet) return;
    static const unsigned init[]={0x70c8800a,0x16f,3,0x20000000,0,0,0,2,0x300000,0,0};
    if (m->regs[0x808]!=1 || m->regs[0x830]!=0x400000 || m->regs[0x831] ||
        m->regs[0x800]!=0x200000 || m->regs[0x801] || m->regs[0x802]!=0x0800020c ||
        m->regs[0x804]!=0x210080 || m->regs[0x805] || !us) ++m->bad;
    for (unsigned i=0; i<11; ++i) if (m->ring[i]!=init[i]) ++m->bad;
    ++m->packet;
    m->regs[0x806]=11;
}
static int a610_cp_run(const struct khaje_gpu_profile *p, const struct a610_supplies *s,
    const struct a610_layout *layout, unsigned *pixels)
{
    static struct cp_fixture m;
    const struct k7_ops ops={cp_map,cp_unmap,bus_read,cp_write,cp_delay};
    struct a610_engine h={0};
    struct a610_owner o={true,true,true,true,true,"a630_sqe.fw","a610_zap.mdt",power_step,&m.owner};
    struct a610_memory mem={m.ring,m.scratch,32768,4096,0x200000,0x210000,0x400000,0x10000,0x300000};
    struct a610_queue *q=&h.device.queue;
    uint32_t data[16];
#define CP8(e) do { if (!(e)) return __LINE__; } while (0)
#define OPEN() a610_start(&h,p,s,layout,&ops,&m,&o,&mem,cp_authorize)
#define FRESH() do { for (unsigned k=0; k<sizeof(m); ++k) ((volatile unsigned char *)&m)[k]=0; \
    m.bus.rails=3; m.authorized_epoch=h.device.epoch+1; } while (0)
#define DRAIN() do { m.owner.stop_ack=m.owner.invalidate_ack=h.device.epoch; \
    CP8(a610_end(&h.device) && !m.mapped && !m.bus.mapped && !m.owner.depth && \
    !m.bad && !m.owner.bad && !m.bus.bad); } while (0)
    FRESH();
    mem.sqe_va=0x200000;
    CP8(!OPEN() && !m.bus.writes);
    mem.sqe_va=0xfffff000;
    CP8(!OPEN() && !m.bus.writes);
    mem.sqe_va=0x400000;
    mem.restore_va=0x401000;
    CP8(!OPEN() && !m.bus.writes);
    mem.restore_va=0x300000;
    mem.scratch=m.ring+1;
    CP8(!OPEN() && !m.bus.writes);
    mem.scratch=m.scratch;
    o.zap_verified=false;
    CP8(!OPEN() && !m.bus.writes);
    o.zap_verified=true;
    CP8(!a610_start(&h,p,s,layout,&ops,&m,&o,&mem,NULL) && !m.bus.writes);
    m.authorized_epoch=0;
    CP8(!OPEN() && !m.mapped && !m.writes && h.device.held==CP_RING);
    DRAIN();
    FRESH();
    mem.ring_va+=32768;
    CP8(!OPEN() && !m.mapped && !m.writes && h.device.held==CP_RING);
    DRAIN();
    mem.ring_va=0x200000;
    for (unsigned i=1; i<=CP_RING; ++i) {
        FRESH();
        m.owner.fail=i;
        CP8(!OPEN() && !m.writes);
        DRAIN();
    }
    FRESH();
    m.bus.stuck=5;
    CP8(!OPEN() && !m.mapped && !m.bus.mapped && !m.owner.depth);
    FRESH();
    m.fail_map=1;
    CP8(!OPEN() && !m.writes);
    DRAIN();
    const unsigned busy[]={0x201,0x210,0x800,0x801,0x804,0x805,0x806,0x807,0x808,0x821,0x830,0x831};
    for (unsigned i=0; i<sizeof(busy)/sizeof(*busy); ++i) {
        FRESH();
        m.regs[busy[i]]=0x101;
        CP8(!OPEN() && !m.writes);
        DRAIN();
    }
    const unsigned blocked[]={1,3,4,6,8,9};
    for (unsigned i=0; i<sizeof(blocked)/sizeof(*blocked); ++i) {
        FRESH();
        m.reject=blocked[i];
        CP8(!OPEN() && !m.packet);
        DRAIN();
    }
    FRESH();
    m.stall=1;
    CP8(!OPEN() && h.device.held==CP_RING && m.mapped && m.bus.mapped);
    CP8(!OPEN() && !m.packet && !a610_end(&h.device));
    m.owner.stop_ack=h.device.epoch;
    CP8(!a610_end(&h.device) && !m.mapped && h.device.held==CP_SMMU && m.bus.mapped);
    DRAIN();
    FRESH();
    CP8(OPEN() && m.packet==1 && !m.bad && !OPEN());
    for (unsigned i=0; i<16; ++i) data[i]=0xff20d000+i*13;
    CP8(a610_submit(q,data,16,1)==A610_OK && m.regs[0x807]==36);
    CP8(a610_consume(q) && a610_wait(q,8)==A610_OK);
    for (unsigned i=0; i<16; ++i) {
        pixels[i]=m.scratch[i];
        CP8(pixels[i]==data[i]);
    }
    m.regs[0x830]+=0x1000;
    CP8(a610_submit(q,data,16,2)==A610_LOST && m.regs[0x807]==36);
    m.owner.stop_ack=h.device.epoch-1;
    CP8(!a610_end(&h.device) && m.mapped);
    DRAIN();
#undef DRAIN
#undef FRESH
#undef OPEN
#undef CP8
    return 0;
}
#ifndef KERNEL
static int sapphire_cp_test(unsigned *pixels)
{
    const struct khaje_gpu_profile p={0x06010001,0x5900000,0x90000,0x59a0000,0x10000,177,0,1,1,4};
    const struct a610_layout layout={0x5990000,0x9000,0x1400000,0x1f0000};
    if (sapphire_power_test(pixels) || sapphire_bus_test(pixels)) return -1;
    return a610_cp_run(&p,&a610_expected,&layout,pixels);
}
#endif
#endif
