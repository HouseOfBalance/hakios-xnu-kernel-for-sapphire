/* Pinned, private 32-bit IOVA domain, 40-bit output. The board's SMMU
 * is skip-init. Never reset a shared SMMU or invent a context-bank ID.
 * The parent owns the stream, pins coherent pages, authenticates firmware
 * and installs TTBR only for a quiescent, exclusive context. */
#ifndef SAPPHIRE_DMA_H
#define SAPPHIRE_DMA_H
#include "sapphire_cp.h"
#include "sapphire_ucode.h"

/* One L1, at most four L2 and five L3 pages: an aligned 32 KiB ring,
 * two single pages, and SQE crossing at most one 2 MiB boundary. */
enum { A610_PT_BYTES=10*4096 };
struct a610_smmu {
    unsigned banks, smrs, static_asid, three_levels, gpu_offset, generic_dma_disabled;
};
static inline bool a610_smmu_matches(const struct a610_smmu *s)
{
    return s && s->banks==5 && s->smrs==4 && s->static_asid==1 &&
        s->three_levels==1 && s->gpu_offset==0xa8000 && s->generic_dma_disabled==1;
}
struct a610_dma {
    struct a610_memory memory;
    uint64_t pa[4]; /* contiguous ring, scratch, SQE, restore spans */
    struct a610_target target;
    uint8_t *restore;
    uint64_t *pt, root;
    /* verify must check the pinned bytes and all CPU/PA bindings.
     * stage must authenticate ZAP through the platform at CP_ZAP and
     * install the 4 KiB S1 context (MAIR index 1 = normal WB) at CP_SMMU.
     * Return 0 only for failure before publication. A late nonzero
     * grant still requires a matching release. On release, return
     * the matching epoch only AFTER reset (RING) and TLBI sync (SMMU).
     * The caller keeps all buffers pinned until a610_end succeeds. */
    bool (*verify)(void *, const struct a610_images *, const struct a610_dma *, unsigned);
    unsigned (*step)(void *, const struct a610_dma *, unsigned, bool, unsigned);
    void *cookie;
    struct a610_info info;
    unsigned live;
    bool stale;
};
static inline bool a610_spans(const struct a610_dma *d)
{
    const struct a610_memory *m=&d->memory;
    if (!a610_valid_memory(m) || d->target.sqe_bytes!=m->sqe_bytes ||
        m->sqe_bytes>A610_SQE_MAX || !d->target.zap_bytes || d->target.zap_bytes>A610_ZAP_MAX)
        return false;
    const uintptr_t cpu[]={(uintptr_t)m->ring,(uintptr_t)m->scratch,(uintptr_t)d->target.sqe,
        (uintptr_t)d->restore,(uintptr_t)d->pt,(uintptr_t)d->target.zap};
    const uint64_t pa[]={d->pa[0],d->pa[1],d->pa[2],d->pa[3],d->root,d->target.zap_pa};
    const unsigned bytes[]={32768,4096,m->sqe_bytes,4096,A610_PT_BYTES,d->target.zap_bytes};
    for (unsigned i=0; i<6; ++i) {
        if (!cpu[i] || !pa[i] || ((cpu[i]|pa[i]|bytes[i])&4095) ||
            pa[i]>(1ull<<40)-bytes[i] || cpu[i]>~(uintptr_t)0-bytes[i]) return false;
        for (unsigned j=0; j<i; ++j)
            if (!a610_separate(cpu[i],bytes[i],cpu[j],bytes[j]) ||
                !a610_separate(pa[i],bytes[i],pa[j],bytes[j])) return false;
    }
    return true;
}

/* ARM LPAE stage 1. No executable mappings. The CP writes timestamps
 * and the restore-list lock. It only fetches the ring and SQE image. */
static inline bool a610_s1(struct a610_dma *d, bool audit)
{
    const struct a610_memory *m=&d->memory;
    const unsigned start[]={m->ring_va,m->scratch_va,m->sqe_va,m->restore_va};
    const unsigned bytes[]={32768,4096,m->sqe_bytes,4096};
    const uint64_t page=(3ull<<53)|(1u<<11)|(1u<<10)|(3u<<8)|(1u<<6)|(1u<<2)|3;
    unsigned used=1, leaves=0;
    if (!audit) __builtin_memset(d->pt,0,A610_PT_BYTES);
    for (unsigned i=0; i<4; ++i) {
        for (unsigned off=0; off<bytes[i]; off+=4096) {
            unsigned va=start[i]+off;
            uint64_t *table=d->pt;
            for (int shift=30; shift>12; shift-=9) {
                uint64_t *entry=&table[(va>>shift)&511];
                if (!*entry) {
                    if (audit || used==A610_PT_BYTES/4096) return false;
                    *entry=(d->root+4096*used++)|3;
                }
                uint64_t next=(*entry&~4095ull)-d->root;
                if ((*entry&4095)!=3 || !next || next>=A610_PT_BYTES) return false;
                /* The canonical page order also catches aliasing or extra tables. */
                if (audit && next==4096*used) ++used;
                if (next>=4096*used) return false;
                table=d->pt+next/8;
            }
            uint64_t leaf=(d->pa[i]+off)|page|((i==0 || i==2) ? 128u : 0);
            uint64_t *entry=&table[(va>>12)&511];
            if (*entry!=(audit ? leaf : 0)) return false;
            if (!audit) *entry=leaf;
            ++leaves;
        }
    }
    if (audit) {
        unsigned entries=0;
        for (unsigned i=0; i<A610_PT_BYTES/8; ++i) entries+=d->pt[i]!=0;
        if (entries!=leaves+used-1) return false;
    }
    return true;
}
static inline void a610_scrub(struct a610_dma *d)
{
    __builtin_memset(d->target.sqe,0,d->target.sqe_bytes);
    __builtin_memset(d->target.zap,0,d->target.zap_bytes);
    d->info=(struct a610_info){0};
    d->live=0;
    d->stale=false;
}
static bool a610_dma_step(void *arg, unsigned stage, bool on, unsigned epoch)
{
    struct a610_dma *d=arg;
    if (epoch!=d->live || (on && d->stale)) return false;
    if (on && stage==CP_SMMU) {
        if (!a610_s1(d,false)) return false;
        a610_barrier(true);
    }
    unsigned ack=d->step(d->cookie,d,stage,on,epoch);
    if (ack!=epoch) {
        if (on && ack) {
            /* Record this dependency in held, then refuse the next
             * acquisition (or the final authorization) to force drain. */
            d->stale=true;
            return true;
        }
        if (on && stage==CP_SMMU) __builtin_memset(d->pt,0,A610_PT_BYTES);
        return false;
    }
    if (!on && stage==CP_SMMU) {
        __builtin_memset(d->pt,0,A610_PT_BYTES);
        a610_barrier(true);
    }
    if (!on && stage==CP_CX) a610_scrub(d);
    return true;
}
static bool a610_dma_authorize(void *arg, unsigned epoch, const struct a610_memory *m)
{
    struct a610_dma *d=arg;
    const struct a610_memory *a=&d->memory;
    return !d->stale && d->live==epoch && a->ring==m->ring && a->scratch==m->scratch &&
        a->ring_va==m->ring_va && a->scratch_va==m->scratch_va &&
        a->sqe_va==m->sqe_va && a->sqe_bytes==m->sqe_bytes &&
        a->restore_va==m->restore_va && a610_spans(d) && a610_s1(d,true);
}
/* Owner serializes start/close. Descriptors and all image bytes are
 * immutable, kernel-owned and separate from the writable DMA buffers. */
static inline bool a610_dma_start(struct a610_engine *h, const struct khaje_gpu_profile *p,
    const struct a610_supplies *s, const struct a610_layout *layout,
    const struct a610_smmu *policy, const struct k7_ops *ops, void *arg,
    struct a610_dma *d, const struct a610_images *images)
{
    if (!h || h->device.held || h->device.epoch==~0u || !khaje_matches(p) ||
        !a610_smmu_matches(policy) || !d || d->live || d->stale || !d->step || !d->verify || !a610_spans(d) ||
        !a610_stage_fw(images,&d->target,&d->info)) return false;
    d->live=h->device.epoch+1;
    if (d->verify(d->cookie,images,d,d->live)) {
        struct a610_owner owner={true,true,true,true,true,"a630_sqe.fw","a610_zap.mdt",a610_dma_step,d};
        if (a610_start(h,p,s,layout,ops,arg,&owner,&d->memory,a610_dma_authorize)) return true;
    }
    if (!h->device.held && d->live) a610_scrub(d);
    return false;
}
#endif
