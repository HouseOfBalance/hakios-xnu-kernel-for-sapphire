#ifndef SAPPHIRE_POWER_TEST_H
#define SAPPHIRE_POWER_TEST_H
#include "sapphire_power.h"
struct power_mock {
    unsigned depth, fail, stop_ack, invalidate_ack, resets, tlbis;
    bool bad;
};
static bool power_step(void *arg, unsigned stage, bool enable, unsigned epoch)
{
    struct power_mock *m = arg;
    if (!epoch) m->bad = true;
    if (enable) {
        if (stage != m->depth + 1) m->bad = true;
        if (m->fail == stage) return false;
        ++m->depth;
    } else {
        if (m->depth != stage) m->bad = true;
        if (stage == CP_RING) {
            ++m->resets;
            if (m->stop_ack != epoch) return false;
        }
        if (stage == CP_SMMU) {
            ++m->tlbis;
            if (m->invalidate_ack != epoch) return false;
        }
        --m->depth;
    }
    return !m->bad;
}
static int a610_power_run(const struct khaje_gpu_profile *p, const struct a610_supplies *s)
{
    struct power_mock m = {0};
    struct a610_device d = {0};
    struct a610_owner owner = {
        .exclusive=true, .coherent=true, .wrapper=true, .sqe_verified=true, .zap_verified=true,
        .sqe="a630_sqe.fw", .zap="a610_zap.mdt", .step=power_step, .cookie=&m
    };
    struct a610_supplies wrong = *s;
#define PWR(e) do { if (!(e)) return __LINE__; } while (0)
#define START() a610_begin(&d,p,s,&owner)
    ++wrong.clocks[7];
    PWR(!a610_begin(&d,p,&wrong,&owner));
    owner.sqe = "a660_sqe.fw"; PWR(!START()); owner.sqe = "a630_sqe.fw";
    owner.zap = NULL; PWR(!START()); owner.zap = "a610_zap.mdt";
    owner.wrapper = false; PWR(!START()); owner.wrapper = true;
    owner.exclusive = false; PWR(!START()); owner.exclusive = true;
    owner.coherent = false; PWR(!START()); owner.coherent = true;
    owner.sqe_verified = false; PWR(!START()); owner.sqe_verified = true;
    owner.zap_verified = false; PWR(!START()); owner.zap_verified = true;
    PWR(!m.depth && !d.epoch);
    for (m.fail=1; m.fail<=CP_RING; m.fail++) {
        m.invalidate_ack = d.epoch+1;
        PWR(!START() && !m.bad && !m.depth && !d.held);
    }
    m.fail = 0;
    PWR(START() && !START() && m.depth==CP_RING);
    static volatile uint32_t regs[0x822], rb[8192], mem[1024];
    regs[0x800] = 0x200000;
    regs[0x802] = 0x0800020c;
    regs[0x806] = regs[0x807] = 0;
    uint32_t data[16];
    for (unsigned i=0; i<16; i++) data[i] = 11+i;
#define BIND() a610_attach(&d.queue,p,true,regs,sizeof(regs),rb,sizeof(rb),0x200000,mem,sizeof(mem),0x210000)
    PWR(BIND()==A610_OK);
    PWR(a610_submit(&d.queue,data,16,1)==A610_OK);
    PWR(a610_wait(&d.queue,8)==A610_TIMEOUT);
    unsigned old = d.epoch;
    PWR(!a610_end(&d) && m.depth==CP_RING && !START());
    m.stop_ack = old;
    PWR(!a610_end(&d) && m.depth==CP_SMMU && d.queue.stopped && !START());
    m.invalidate_ack = old;
    PWR(a610_end(&d) && !m.depth && !d.queue.regs && !m.bad);
    PWR(START() && d.epoch!=old);
    regs[0x806] = regs[0x807] = 0;
    PWR(BIND()==A610_OK);
    PWR(a610_submit(&d.queue,data,16,2)==A610_OK);
    /* One control-bit corruption per batch, including the fence value.
     * Compare before allowing any simulated DMA write or RPTR advance. */
    const unsigned controls[] = {0,1,2,19,20,21,22,23,24};
    mem[0] = 0x11223344;
    for (unsigned i=0; i<9; i++) {
        unsigned j=controls[i];
        for (unsigned bit=0; bit<32; bit++) {
            rb[j] ^= 1u << bit;
            PWR(!a610_valid_batch(&d.queue,0,2) && !a610_consume(&d.queue));
            PWR(!regs[0x806] && !mem[16] && mem[0]==0x11223344);
            rb[j] ^= 1u << bit;
        }
    }
    PWR(a610_consume(&d.queue) && a610_wait(&d.queue,1)==A610_OK);
    PWR(mem[16]==2 && mem[0]==11 && mem[15]==26);
    PWR(!a610_end(&d) && m.depth==CP_RING);
    m.stop_ack=d.epoch;
    PWR(!a610_end(&d) && m.depth==CP_SMMU);
    m.invalidate_ack=d.epoch;
    PWR(a610_end(&d) && !m.depth && !m.bad && m.resets==4 && m.tlbis>=4);
#undef BIND
#undef PWR
#undef START
    return 0;
}
#ifndef KERNEL
static int sapphire_power_test(unsigned *pixels)
{
    const struct khaje_gpu_profile p={0x06010001,0x5900000,0x90000,0x59a0000,0x10000,177,0,1,1,4};
    return sapphire_gpu_test(pixels) ? -1 : a610_power_run(&p,&a610_expected);
}
#endif
#endif
