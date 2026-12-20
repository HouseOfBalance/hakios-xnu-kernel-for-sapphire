/* Khaje QUP0 SE2 / FT3519T. Register facts: Xiaomi_Kernel_OpenSource
 * 345999da, drivers/{pinctrl/qcom/pinctrl-khaje,clk/qcom/gcc-khaje}.c.
 * The owner serializes access to the GPIO bank and GCC vote word. All
 * operations, including polling the GPIO latch, run on a sleepable worker.
 * No PMIC writes. The board must already provide the I2C I/O supply. */
#ifndef SAPPHIRE_KHAJE_H
#define SAPPHIRE_KHAJE_H
#include "sapphire_irq.h"

struct k7_layout {
    uint32_t tlmm, tlmm_size, gcc, gcc_size, parent_spi, trigger, wrapper_size;
};
struct k7_ops {
    uintptr_t (*map)(void *, unsigned);
    void (*unmap)(void *, uintptr_t);
    unsigned (*read)(void *, uintptr_t);
    void (*write)(void *, uintptr_t, unsigned);
    void (*delay)(void *, unsigned);
};
enum { K7_PAGE=0x4000, K7_PAGES=7, K7_CHANGES=16 };
struct k7_change {
    uintptr_t reg;
    unsigned mask, old, stage;
};
struct k7_device {
    const struct k7_ops *ops;
    void *arg;
    uintptr_t pages[K7_PAGES];
    uintptr_t vote, clocks, pins, irq, reset, avdd, se;
    unsigned mapped, level, depth, stage;
    struct k7_change changes[K7_CHANGES];
};

static inline bool k7_init(struct k7_device *d, const struct k7_layout *p,
    const struct k7_ops *ops, void *arg, bool exclusive, bool vio_ready)
{
    if (!d || d->mapped || d->depth || !exclusive || !vio_ready ||
        !ops || !ops->map || !ops->unmap || !ops->read || !ops->write || !ops->delay ||
        !p || p->tlmm!=0x400000 || p->tlmm_size!=0xc00000 || p->gcc!=0x1400000 ||
        p->gcc_size!=0x1f0000 || p->parent_spi!=227 || p->trigger!=4 ||
        p->wrapper_size!=0x2000) return false;
    d->ops=ops;
    d->arg=arg;
    return true;
}
static inline unsigned k7_rd(const struct k7_device *d, uintptr_t reg)
{
    return d->ops->read(d->arg,reg);
}
static inline bool k7_update(struct k7_device *d, uintptr_t reg, unsigned mask, unsigned value)
{
    unsigned old=k7_rd(d,reg);
    if (!((old^value)&mask)) return true;
    d->ops->write(d->arg,reg,(old&~mask)|(value&mask));
    return !((k7_rd(d,reg)^value)&mask);
}
static inline bool k7_save(struct k7_device *d, uintptr_t reg, unsigned mask, unsigned value)
{
    unsigned old=k7_rd(d,reg);
    if (!((old^value)&mask)) return true;
    if (d->depth>=K7_CHANGES) return false;
    d->changes[d->depth++]=(struct k7_change){reg,mask,old,d->stage};
    return k7_update(d,reg,mask,value);
}
static inline bool k7_restore(struct k7_device *d, unsigned stage)
{
    while (d->depth && d->changes[d->depth-1].stage>=stage) {
        const struct k7_change *c=&d->changes[d->depth-1];
        if (!k7_update(d,c->reg,c->mask,c->old)) return false;
        /* Disable our raw detector before draining the last edge. Never
         * acknowledge a pre-existing latch or one belonging to another owner. */
        if (c->stage==N7_IRQ && (k7_rd(d,d->irq+12)&1)) {
            d->ops->write(d->arg,d->irq+12,0);
            if (k7_rd(d,d->irq+12)&1) return false;
        }
        /* Hold reset low for at least one millisecond before removing AVDD. */
        if (c->stage==N7_RESET_RELEASE) d->ops->delay(d->arg,1000);
        --d->depth;
    }
    if (stage<=N7_MAP_SE2) {
        while (d->mapped) d->ops->unmap(d->arg,d->pages[--d->mapped]);
        d->se=0;
        d->level=0;
    }
    if (d->stage>=stage) d->stage=stage-1;
    return true;
}
static inline bool k7_stop(struct k7_device *d)
{
    return d && k7_restore(d,N7_MAP_SE2);
}
static inline bool k7_map(struct k7_device *d)
{
    /* Only the seven 16 KiB windows covering our registers. GPIO number
     * multiplies the 4 KiB stride inside its WEST or EAST tile. */
    static const unsigned pa[K7_PAGES]={
        0x1478000,0x141c000,0x504000,0x550000,0x554000,0xd24000,0x4a88000
    };
    for (unsigned i=0;i<K7_PAGES;i++) {
        uintptr_t va=d->ops->map(d->arg,pa[i]);
        if (!va) return false;
        d->pages[d->mapped++]=va;
        if (va&(K7_PAGE-1)) return false;
    }
    d->vote=d->pages[0]+0x100c;
    d->clocks=d->pages[1]+0x3000;
    d->pins=d->pages[2]+0x2000;
    d->irq=d->pages[3];
    d->reset=d->pages[4]+0x2000;
    d->avdd=d->pages[5];
    d->se=d->pages[6];
    /* Leave active IRQ owners, pending events and externally controlled
     * pins alone. Never change secure routing or the GIC distributor. */
    if ((k7_rd(d,d->irq+8)&0x11) || (k7_rd(d,d->irq+12)&1)) return false;
    uintptr_t pins[]={d->pins,d->pins+0x1000,d->irq,d->reset,d->avdd};
    for (unsigned i=0;i<5;i++)
        if ((k7_rd(d,pins[i])&0x1800)==0x800) return false;
    return true;
}
static inline bool k7_vote(struct k7_device *d, unsigned bit, unsigned offset, bool ahb)
{
    if (!k7_save(d,d->vote,1u<<bit,1u<<bit)) return false;
    for (unsigned i=0;i<500;i++) {
        unsigned status=k7_rd(d,d->clocks+offset);
        if (status!=0xffffffffu && (!(status&0x80000000u) || (ahb && (status&2)))) return true;
        d->ops->delay(d->arg,1);
    }
    return false;
}
static inline bool k7_se_clock(struct k7_device *d)
{
    /* Accept only an undivided 19.2 MHz XO. Select an existing DFS
     * performance level or verify the direct RCG. Never retune a PLL. */
    uintptr_t base=d->clocks+0x3a4;
    if (k7_rd(d,base+4)&1) return false;
    bool dfs=(k7_rd(d,base+0x18)&1)!=0;
    for (unsigned i=0;i<(dfs ? 8u : 1u);i++) {
        unsigned cfg=k7_rd(d,base+(dfs ? 0x20+4*i : 8));
        if ((cfg&0x371f)==1) {
            d->level=i;
            return k7_vote(d,12,0x3a4,false);
        }
    }
    return false;
}
static inline bool k7_activate(struct k7_device *d, unsigned stage)
{
    switch (stage) {
    case N7_MAP_SE2: return k7_map(d);
    case N7_AHB_M: return k7_vote(d,6,4,true);
    case N7_AHB_S: return k7_vote(d,7,8,true);
    case N7_SE_CLK: return k7_se_clock(d);
    case N7_QUP2_PINS:
        /* GPIO6/7: QUP2 mux 1, no pull, 2 mA. IRQ80: input, pull-up, 8 mA. */
        return k7_save(d,d->pins,0x3ff,4) && k7_save(d,d->pins+0x1000,0x3ff,4) &&
               k7_save(d,d->irq,0x3ff,0xc3);
    case N7_AVDD:
        /* Load the output latch before enabling output to avoid a pulse.
         * Xiaomi N7 focaltech_core.c asserts reset before AVDD. */
        if (!k7_save(d,d->reset+4,2,0) || !k7_save(d,d->reset,0x3ff,0x2c3)) return false;
        d->ops->delay(d->arg,1000);
        if (!k7_save(d,d->avdd+4,2,2) || !k7_save(d,d->avdd,0x3ff,0x2c3)) return false;
        d->ops->delay(d->arg,1000);
        return true;
    case N7_RESET_RELEASE:
        if (!k7_save(d,d->reset+4,2,2)) return false;
        d->ops->delay(d->arg,100000);
        return true;
    case N7_IRQ:
        /* Falling edge, RAW_STATUS_EN, no CPU interrupt delivery.
         * Keep the target bits. Drain only an edge we own. */
        if (k7_rd(d,d->irq+12)&1) return false;
        return k7_save(d,d->irq+8,0x1f,0x1a);
    default: return false;
    }
}
static inline bool k7_stage(void *arg, unsigned stage, bool enable)
{
    struct k7_device *d=arg;
    if (!d || !d->ops || !stage || stage>N7_IRQ || stage==N7_FIFO) return false;
    if (!enable) return k7_restore(d,stage);
    if (stage!=(d->stage==N7_RESET_RELEASE ? N7_IRQ : d->stage+1)) return false;
    d->stage=stage;
    if (k7_activate(d,stage)) return true;
    k7_restore(d,stage);
    return false;
}
static inline bool k7_pending(struct k7_device *d)
{
    if (!d || d->stage!=N7_IRQ || d->mapped!=K7_PAGES) return false;
    if (k7_rd(d,d->irq+12)&1) {
        d->ops->write(d->arg,d->irq+12,0); /* Khaje GPIO_INTR_STATUS is W0C */
        return true;
    }
    return !(k7_rd(d,d->irq+4)&1);
}
#endif
