/* A610v2 owner contract for a single private context. No boot-time GPU
 * takeover. The provider owns authentication, mapping and reset. */
#ifndef SAPPHIRE_POWER_H
#define SAPPHIRE_POWER_H
#include "sapphire_gpu.h"
struct a610_supplies {
    uint32_t cx, gx;
    uint32_t clocks[24];
};
static const struct a610_supplies a610_expected = {
    0x0599106c, 0x0599100c,
    {1,10, 1,7, 2,3, 1,0, 2,76, 1,4, 1,12, 3,8, 1,0, 2,76, 1,12, 2,77}
};
/* Clock steps each acquire one named vote. The three aliases share
 * provider references. A clock named gmu_clk is not a full GMU. */
enum a610_stage {
    CP_CX=1, CP_GX, CP_CLK_FIRST, CP_CLK_LAST=CP_CLK_FIRST+11,
    CP_WRAPPER, CP_SQE, CP_ZAP, CP_SMMU, CP_RING
};
typedef bool (*a610_step_fn)(void *, unsigned, bool, unsigned);
struct a610_owner {
    bool exclusive, coherent, wrapper, sqe_verified, zap_verified;
    const char *sqe, *zap;
    a610_step_fn step;
    void *cookie;
};
struct a610_device {
    struct a610_queue queue;
    a610_step_fn step;
    void *cookie;
    unsigned held, epoch;
};
static inline bool a610_filename(const char *name, const char *expected)
{
    if (!name) return false;
    while (*expected && *expected == *name) { ++name; ++expected; }
    return !*expected && !*name;
}
/* Disable must fence DMA/reset before acknowledging CP_RING, and unmap
 * and wait for TLBI completion before acknowledging CP_SMMU. A false
 * return keeps that stage and every dependency pinned for later drain. */
static inline bool a610_end(struct a610_device *d)
{
    if (!d) return false;
    d->queue.stopped = true;
    while (d->held) {
        if (!d->step(d->cookie,d->held,false,d->epoch)) return false;
        --d->held;
    }
    d->queue = (struct a610_queue){0};
    d->step = NULL;
    d->cookie = NULL;
    return true;
}
/* Acquisition is transactional per step. No MMIO before preflight. */
static inline bool a610_begin(struct a610_device *d, const struct khaje_gpu_profile *p,
    const struct a610_supplies *s, const struct a610_owner *owner)
{
    if (!d || d->held || d->epoch == 0xffffffffu || !khaje_matches(p) ||
        !s || s->cx != a610_expected.cx || s->gx != a610_expected.gx ||
        !owner || !owner->exclusive || !owner->coherent || !owner->wrapper ||
        !owner->sqe_verified || !owner->zap_verified || !owner->step ||
        !a610_filename(owner->sqe,"a630_sqe.fw") ||
        !a610_filename(owner->zap,"a610_zap.mdt")) return false;
    for (unsigned i=0; i<24; ++i)
        if (s->clocks[i] != a610_expected.clocks[i]) return false;
    d->step = owner->step;
    d->cookie = owner->cookie;
    ++d->epoch;
    while (d->held < CP_RING) {
        if (!d->step(d->cookie,d->held+1,true,d->epoch)) {
            a610_end(d);
            return false;
        }
        ++d->held;
    }
    return true;
}
#endif
