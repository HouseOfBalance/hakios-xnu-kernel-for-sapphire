/* A610v2 adapter for an already reserved, pinned and quiescent context.
 * DT describes the stream, never the chosen bank or ASID. The parent
 * keeps this binding and the images immutable through the last release.
 * No default provider, platform calls or hardware access here. */
#ifndef SAPPHIRE_PROVIDER_H
#define SAPPHIRE_PROVIDER_H
#include "sapphire_dma.h"

struct a610_grant {
    unsigned epoch, bank, asid, sid, mask;
    uint64_t root;
};

struct a610_provider {
    const struct khaje_gpu_profile *gpu;
    const struct a610_smmu *policy;
    const struct a610_images *images;
    struct a610_dma *mapping;
    struct a610_grant grant;
    void *parent;
    /* Independent confirmations of exact staged bytes and exclusive
     * ownership of the coherent mappings. Both must return this epoch. */
    unsigned (*firmware)(void *, const struct a610_images *, const struct a610_dma *, unsigned);
    unsigned (*owns)(void *, const struct a610_grant *, const struct a610_dma *);
    /* Authenticate ZAP at CP_ZAP, install the context at CP_SMMU and
     * fence reset and TLBI before acknowledging release. The return
     * convention for late grants is the same as a610_dma.step. */
    unsigned (*apply)(void *, const struct a610_grant *, const struct a610_dma *, unsigned, bool);
};

static inline bool a610_provider_ready(const struct a610_provider *p,
    const struct a610_dma *d, unsigned epoch)
{
    if (!p || !d || d!=p->mapping || !epoch || d->live!=epoch || !p->images ||
        !p->parent || !p->firmware || !p->owns || !p->apply ||
        !khaje_matches(p->gpu) || !a610_smmu_matches(p->policy)) return false;
    const struct a610_grant *g=&p->grant;
    return g->epoch==epoch && g->bank<p->policy->banks && g->root==d->root &&
        g->sid==p->gpu->sid && g->mask==p->gpu->mask &&
        p->owns(p->parent,g,d)==epoch && p->firmware(p->parent,p->images,d,epoch)==epoch;
}

static inline bool a610_provider_verify(void *arg, const struct a610_images *f,
    const struct a610_dma *d, unsigned epoch)
{
    const struct a610_provider *p=arg;
    return p && f==p->images && a610_provider_ready(p,d,epoch);
}

static inline unsigned a610_provider_step(void *arg, const struct a610_dma *d,
    unsigned stage, bool on, unsigned epoch)
{
    const struct a610_provider *p=arg;
    if (!p || !d || !p->apply || !p->parent || d!=p->mapping || !epoch || d->live!=epoch ||
        p->grant.epoch!=epoch || stage<CP_CX || stage>CP_RING) return 0;
    /* Revocation blocks further grants, never cleanup of the old one. */
    if (on && stage>=CP_SQE) {
        if (!a610_provider_ready(p,d,epoch)) return 0;
        if (stage>=CP_SMMU && !a610_s1(p->mapping,true)) return 0;
    }
    return p->apply(p->parent,&p->grant,d,stage,on);
}
#endif
