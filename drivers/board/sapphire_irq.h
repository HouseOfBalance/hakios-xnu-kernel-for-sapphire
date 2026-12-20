/* SE2 resource owner serializes resume, service and suspend. Only n7_edge
 * runs at interrupt level. A nonzero ticket must be queued on that owner.
 * The IRQ provider masks and drains callbacks before freeing this object. */
#ifndef SAPPHIRE_IRQ_H
#define SAPPHIRE_IRQ_H
#include "sapphire_fts.h"
struct n7_wiring {
    uint32_t wrapper, master, slave, se_clock, pin0, pin1, drive, spi, reset_low, avdd_low;
};
enum n7_stage {
    N7_MAP_SE2 = 1, N7_AHB_M, N7_AHB_S, N7_SE_CLK, N7_QUP2_PINS,
    N7_AVDD, N7_RESET_RELEASE, N7_FIFO, N7_IRQ
};
/* Release is synchronous. If restoration fails, keep the stage and
 * dependencies pinned until a subsequent suspend succeeds. */
typedef bool (*n7_stage_fn)(void *, unsigned, bool);
struct n7_worker {
    struct n7_touch panel;
    n7_stage_fn stage;
    void *owner;
    unsigned held, generation, latch;
};
static inline bool n7_wired(const struct n7_wiring *w)
{
    return w && w->wrapper == 0x04ac0000 && w->master == 104 && w->slave == 105 &&
        w->se_clock == 96 && w->pin0 == 6 && w->pin1 == 7 && w->drive == 2 &&
        w->spi == 329 && w->reset_low == 1 && w->avdd_low == 0;
}
static inline unsigned n7_edge(struct n7_worker *d, unsigned gpio)
{
    if (!d || gpio != 80) return 0;
    unsigned ticket = __atomic_load_n(&d->latch, __ATOMIC_ACQUIRE);
    if (!ticket || (ticket & 1)) return 0;
    return __atomic_compare_exchange_n(&d->latch, &ticket, ticket | 1, false,
        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED) ? ticket : 0;
}
static inline bool n7_suspend(struct n7_worker *d)
{
    if (!d) return false;
    __atomic_store_n(&d->latch, 0, __ATOMIC_RELEASE);
    while (d->held) {
        if (d->held == N7_FIFO) n7_stop(&d->panel);
        if (!d->stage(d->owner, d->held, false)) return false;
        --d->held;
    }
    d->owner = NULL;
    d->stage = NULL;
    return true;
}
static inline bool n7_resume(struct n7_worker *d, const struct n7_resources *p,
    const struct n7_wiring *w, n7_stage_fn stage, void *owner,
    n7_read_fn read, void *bus, n7_emit_fn emit, void *sink)
{
    if (!d || d->held || d->generation >= 0xfffffffeu || !stage || !read || !emit ||
        !n7_match(p) || !n7_wired(w)) return false;
    d->stage = stage;
    d->owner = owner;
    d->generation += 2;
    for (unsigned step = N7_MAP_SE2; step <= N7_IRQ; ++step) {
        if (step == N7_IRQ) __atomic_store_n(&d->latch, d->generation, __ATOMIC_RELEASE);
        if (!stage(owner, step, true)) goto rollback;
        d->held = step;
        if (step == N7_FIFO && !n7_probe(&d->panel, p, read, bus, emit, sink)) goto rollback;
    }
    return true;
rollback:
    n7_suspend(d);
    return false;
}
static inline bool n7_service(struct n7_worker *d, unsigned ticket)
{
    unsigned expected = ticket | 1;
    if (!d || !ticket || (ticket & 1) || d->held != N7_IRQ ||
        !__atomic_compare_exchange_n(&d->latch, &expected, ticket + 2, false,
            __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) return false;
    /* Re-arm before the transfer so a new edge can queue. Never reuse a
     * consumed ticket, even within one resume or after a failed read. */
    if (ticket == 0xfffffffeu) {
        n7_suspend(d);
        return false;
    }
    d->generation = ticket + 2;
    if (n7_poll(&d->panel)) return true;
    if (!d->panel.read) n7_suspend(d);
    return false;
}
#endif
