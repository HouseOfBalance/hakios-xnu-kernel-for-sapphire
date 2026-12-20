/* Khaje GPUCC/GCC branch votes. The board owner holds CX/GX, the parent
 * PLLs, RPM APB and the bus bandwidth for the entire transaction. */
#ifndef SAPPHIRE_BUS_H
#define SAPPHIRE_BUS_H
#include "sapphire_khaje.h"
struct a610_layout {
    unsigned gpucc, gpucc_bytes, gcc, gcc_bytes;
};
struct a610_bus {
    const struct k7_ops *ops;
    void *cookie;
    uintptr_t page[4], votes[8];
    unsigned mapped, count;
};
/* Physical branch order. GCC BIMC, MEMNOC and SNOC precede GX. Each of
 * the repeated DT names (AHB, MEMNOC, SMMU) refers to just one CBCR. */
static const struct { unsigned page, offset, poll; } a610_branches[]={
    {0,0x1078,0}, {0,0x109c,1}, {3,0x1154,0}, {2,0x200c,1},
    {2,0x2018,1}, {1,0x1000,0}, {0,0x1098,1}, {0,0x1054,0}
};
static inline bool a610_bus_off(struct a610_bus *b)
{
    const struct k7_ops *io=b->ops;
    while (b->count) {
        uintptr_t r=b->votes[b->count-1];
        unsigned v=io->read(b->cookie,r);
        if (v==~0u) return false;
        if (v&1) io->write(b->cookie,r,v & ~1u);
        io->delay(b->cookie,10);
        if (io->read(b->cookie,r)&1) return false;
        --b->count;
    }
    while (b->mapped) io->unmap(b->cookie,b->page[--b->mapped]);
    return true;
}
static inline bool a610_bus_on(struct a610_bus *b, const struct a610_layout *p,
    const struct k7_ops *io, void *arg, bool leased)
{
    if (!leased || !b || b->mapped || b->count || !p ||
        p->gpucc!=0x5990000 || p->gpucc_bytes!=0x9000 ||
        p->gcc!=0x1400000 || p->gcc_bytes!=0x1f0000 ||
        !io || !io->map || !io->unmap || !io->read || !io->write || !io->delay) return false;
    unsigned pa[]={p->gpucc,p->gpucc+K7_PAGE,p->gcc+0x34000,p->gcc+0x70000};
    b->ops=io;
    b->cookie=arg;
    for (unsigned i=0; i<4; ++i) {
        b->page[i]=io->map(arg,pa[i]);
        if (!b->page[i]) goto fail;
        ++b->mapped;
    }
    /* PWR_ON with SW_COLLAPSE clear. Never force a GDSC on. */
    if ((io->read(arg,b->page[0]+0x106c)&0x80000001)!=0x80000000 ||
        (io->read(arg,b->page[0]+0x100c)&0x80000001)!=0x80000000) goto fail;
    for (unsigned i=0; i<8; ++i) {
        uintptr_t r=b->page[a610_branches[i].page]+a610_branches[i].offset;
        unsigned v=io->read(arg,r);
        if (v==~0u) goto fail;
        if (!(v&1)) {
            b->votes[b->count++]=r;
            io->write(arg,r,v|1);
        }
        /* HW clock gating can keep MEMNOC halted until first traffic. */
        bool poll=a610_branches[i].poll && !(i==3 && (v&2));
        if (!poll) io->delay(arg,10);
        unsigned wait=100;
        do {
            v=io->read(arg,r);
            if (v==~0u || !(v&1)) goto fail;
            if (!poll || !(v>>31)) break;
            io->delay(arg,1);
        } while (--wait);
        if (!wait) goto fail;
    }
    return true;
fail:
    /* A failed restore leaves mapped nonzero. Keep the lease and retry off. */
    a610_bus_off(b);
    return false;
}
#endif
