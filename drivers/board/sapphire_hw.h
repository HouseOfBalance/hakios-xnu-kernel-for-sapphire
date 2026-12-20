/* Kernel-private board-owner interface. No automatic probe, userspace
 * register access, or boot-argument override. All calls are serialized by
 * the owner, which holds power, clocks and mappings through close/reset. */
#ifndef DARWIN_SAPPHIRE_HW_H
#define DARWIN_SAPPHIRE_HW_H
#include "sapphire_gpu.h"
#include "sapphire_fts.h"

struct darwin_geni_i2c;
struct sapphire_panel {
    struct n7_touch touch;
    struct darwin_geni_i2c *controller;
};
struct sapphire_cp_lease {
    bool powered, clocks, authenticated, exclusive, pinned_coherent;
    uint32_t physical, reg_bytes, ring_bytes, scratch_bytes, ring_va, scratch_va;
    volatile uint32_t *regs, *ring, *scratch;
};
int darwin_sapphire_fts_start(struct sapphire_panel *panel, struct darwin_geni_i2c *controller,
    uint32_t se_phys, bool exclusive_powered);
int darwin_sapphire_fts_poll(struct sapphire_panel *panel);
void darwin_sapphire_fts_stop(struct sapphire_panel *panel);
int darwin_sapphire_cp_open(struct a610_queue *queue, const struct sapphire_cp_lease *lease);
int darwin_sapphire_cp_write(struct a610_queue *queue, const uint32_t *data, unsigned n, uint32_t seq);
int darwin_sapphire_cp_finish(struct a610_queue *queue, unsigned budget);
#endif
