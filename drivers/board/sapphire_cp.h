/* Sapphire A610v2 CP startup. The private board provider owns the
 * quiesced context, verified firmware, protected registers, GMU wrapper,
 * parent rates, rails and DMA mappings. Never take over a live queue. */
#ifndef SAPPHIRE_CP_H
#define SAPPHIRE_CP_H
#include "sapphire_power.h"
#include "sapphire_bus.h"

/* Bound by the provider to this exact lease before granting CP_RING.
 * SQE is read-only to the GPU. The prebuilt power restore list is a
 * separate pinned 4 KiB page, never supplied by a user process. */
struct a610_memory {
    volatile uint32_t *ring, *scratch;
    unsigned ring_bytes, scratch_bytes, ring_va, scratch_va;
    unsigned sqe_va, sqe_bytes, restore_va;
};
/* Confirm the exact CPU mappings, IOVAs, permissions and authenticated SQE
 * against the provider's pinned context for this epoch, before CP MMIO. */
typedef bool (*a610_authorize_fn)(void *, unsigned, const struct a610_memory *);
struct a610_engine {
    struct a610_device device;
    struct a610_bus bus;
    struct a610_layout layout;
    struct a610_owner provider;
    const struct k7_ops *ops;
    void *arg;
    uintptr_t cp;
};
static inline bool a610_valid_memory(const struct a610_memory *m)
{
    if (!m || !m->ring || !m->scratch || m->ring_bytes!=32768 || m->scratch_bytes!=4096 ||
        (m->ring_va&32767) || (((uintptr_t)m->ring|(uintptr_t)m->scratch)&3)) return false;
    uintptr_t a=(uintptr_t)m->ring, b=(uintptr_t)m->scratch;
    if (a>~(uintptr_t)0-32767 || b>~(uintptr_t)0-4095 ||
        (a<=b ? b-a<32768 : a-b<4096)) return false;
    unsigned va[]={m->ring_va,m->scratch_va,m->sqe_va,m->restore_va};
    unsigned size[]={m->ring_bytes,m->scratch_bytes,m->sqe_bytes,4096};
    for (unsigned i=0; i<4; ++i) {
        if (!va[i] || !size[i] || ((va[i]|size[i])&4095) || va[i]>~0u-(size[i]-1)) return false;
        for (unsigned j=0; j<i; ++j) {
            if (va[i]<=va[j] ? va[j]-va[i]<size[i] : va[i]-va[j]<size[j]) return false;
        }
    }
    return true;
}
/* Take the local votes after the owner pins the clock parents. Drop them
 * only after the provider acknowledges reset and SMMU invalidation. */
static bool a610_platform_step(void *cookie, unsigned stage, bool on, unsigned epoch)
{
    struct a610_engine *h=cookie;
    struct a610_owner *o=&h->provider;
    if (on && stage==CP_WRAPPER &&
        !a610_bus_on(&h->bus,&h->layout,h->ops,h->arg,true)) return false;
    if (!on && stage==CP_CLK_LAST && !a610_bus_off(&h->bus)) return false;
    if (!o->step(o->cookie,stage,on,epoch)) return false;
    if (!on && stage==CP_RING && h->cp) {
        h->ops->unmap(h->arg,h->cp);
        h->cp=0;
    }
    return true;
}
static inline bool a610_program(struct a610_engine *h, const struct a610_memory *m)
{
    volatile uint32_t *r=(volatile uint32_t *)h->cp;
    if (!r || r[A610_IRQ] || (r[A610_STATUS]&~1u) || r[A610_FAULT] ||
        r[A610_RPTR] || r[A610_WPTR] || r[A610_BASE] || r[A610_BASE_HI] ||
        r[A610_RPTR_LO] || r[A610_RPTR_HI] || r[A610_UCODE] || r[A610_UCODE_HI] ||
        (r[A610_SQE]!=0 && r[A610_SQE]!=3)) return false;
    /* A6xx KGSL CP_ME_INIT. The final address names the kernel-owned
     * power-up register list with spinlock. No raw packet input. */
    const uint32_t init[]={a610_packet(0x48,10),0x16f,3,0x20000000,0,0,0,2,m->restore_va,0,0};
    for (unsigned i=0; i<A610_WORDS; ++i) m->ring[i]=0;
    for (unsigned i=0; i<11; ++i) m->ring[i]=init[i];
    m->scratch[16]=m->scratch[32]=0;
    a610_barrier(true);
    const struct { unsigned index, value; } setup[]={
        {A610_RPTR_LO,m->scratch_va+128}, {A610_RPTR_HI,0},
        {A610_CONTROL,A610_RB_CNTL}, {A610_BASE,m->ring_va}, {A610_BASE_HI,0},
        {A610_UCODE,m->sqe_va}, {A610_UCODE_HI,0}, {A610_SQE,1}, {A610_WPTR,11}
    };
    for (unsigned i=0; i<sizeof(setup)/sizeof(*setup); ++i) {
        unsigned word=setup[i].index;
        h->ops->write(h->arg,h->cp+word*4,setup[i].value);
        if (r[word]!=setup[i].value || r[A610_FAULT] || r[A610_IRQ]) return false;
    }
    for (unsigned i=0; i<1000; ++i) {
        h->ops->delay(h->arg,1);
        if (r[A610_FAULT] || r[A610_IRQ] || r[A610_WPTR]!=11 || r[A610_RPTR]>11) return false;
        if (r[A610_RPTR]==11 && !(r[A610_STATUS]&~1u)) {
            a610_barrier(false);
            return true;
        }
    }
    return false;
}
/* On failure, held!=0 means the resource owner must resume a610_end().
 * Initialize the engine to zero once. Preserve its epoch across resets. */
static inline bool a610_start(struct a610_engine *h, const struct khaje_gpu_profile *p,
    const struct a610_supplies *s, const struct a610_layout *layout,
    const struct k7_ops *ops, void *arg, const struct a610_owner *owner,
    const struct a610_memory *memory, a610_authorize_fn authorize)
{
    if (!h || h->device.held || h->bus.mapped || h->cp || !layout ||
        !owner || !owner->step || !memory || !authorize) return false;
    struct a610_memory m=*memory;
    if (!a610_valid_memory(&m)) return false;
    h->provider=*owner;
    h->layout=*layout;
    h->ops=ops;
    h->arg=arg;
    struct a610_owner proxy=*owner;
    proxy.step=a610_platform_step;
    proxy.cookie=h;
    if (!a610_begin(&h->device,p,s,&proxy)) return false;
    if (!authorize(h->provider.cookie,h->device.epoch,&m)) {
        a610_end(&h->device);
        return false;
    }
    h->cp=ops->map(arg,p->gpu);
    struct a610_queue *q=&h->device.queue;
    if (a610_program(h,&m) && a610_attach(q,p,true,(volatile uint32_t *)h->cp,K7_PAGE,
        m.ring,m.ring_bytes,m.ring_va,m.scratch,m.scratch_bytes,m.scratch_va)==A610_OK) {
        q->sqe_va=m.sqe_va;
        if (q->expected==11 && a610_bound(q)) return true;
    }
    a610_end(&h->device);
    return false;
}
#endif
