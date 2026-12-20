/* Kernel-private board-owner interface. No automatic probe, userspace
 * register access, or boot-argument override. All calls are serialized by
 * the owner, which holds power, clocks and mappings through close/reset. */
#ifndef DARWIN_SAPPHIRE_HW_H
#define DARWIN_SAPPHIRE_HW_H
#include "sapphire_power.h"
#include "sapphire_cp.h"
#include "sapphire_khaje.h"

struct darwin_geni_i2c;
struct sapphire_panel {
    struct n7_worker worker;
    struct k7_device hw;
    struct darwin_geni_i2c *controller;
};
struct sapphire_cp_lease {
    struct a610_owner owner;
    uint32_t physical, reg_bytes, ring_bytes, scratch_bytes, ring_va, scratch_va;
    volatile uint32_t *regs, *ring, *scratch;
};
int darwin_sapphire_fts_start(struct sapphire_panel *panel, bool exclusive, bool vio_ready);
unsigned darwin_sapphire_fts_irq(struct sapphire_panel *panel, unsigned gpio);
int darwin_sapphire_fts_poll(struct sapphire_panel *panel, unsigned ticket);
int darwin_sapphire_fts_stop(struct sapphire_panel *panel);
/* Startup path for a reset private queue. Drain with darwin_sapphire_cp_close
 * on engine->device even after a failed start if device.held is nonzero. */
int darwin_sapphire_a610_start(struct a610_engine *engine, const struct a610_owner *owner,
    const struct a610_memory *memory, a610_authorize_fn authorize);
int darwin_sapphire_cp_open(struct a610_device *device, const struct sapphire_cp_lease *lease);
int darwin_sapphire_cp_close(struct a610_device *device);
int darwin_sapphire_cp_write(struct a610_queue *queue, const uint32_t *data, unsigned n, uint32_t seq);
int darwin_sapphire_cp_finish(struct a610_queue *queue, unsigned budget);
#endif
