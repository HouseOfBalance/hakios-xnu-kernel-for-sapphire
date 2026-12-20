/* The GENI FIFO is managed separately from the TLMM/GCC journal. */
#ifndef SAPPHIRE_PANEL_H
#define SAPPHIRE_PANEL_H
#include "sapphire_hw.h"
#include "sapphire_geni.h"
static inline bool sapphire_fts_stage(void *arg, unsigned step, bool enable)
{
    struct sapphire_panel *panel=arg;
    struct darwin_geni_i2c *bus=panel->controller;
    struct k7_device *hw=&panel->hw;
    if (step!=N7_FIFO) return k7_stage(hw,step,enable);
    if (enable) {
        if (!hw->se || bus->se.base || bus->se.saved || bus->timing) return false;
        bus->se.name="Khaje SE2";
        bus->se.base=hw->se;
        bus->source_hz=19200000;
        bus->clock_select=hw->level;
        if (!darwin_geni_i2c_setup(bus,400000)) return true;
    }
    darwin_geni_i2c_release(bus);
    bus->se.base=0;
    bus->source_hz=0;
    bus->clock_select=0;
    return !enable;
}
static inline bool sapphire_panel_start(struct sapphire_panel *panel,
    const struct n7_resources *p, const struct n7_wiring *w,
    const struct k7_layout *layout, const struct k7_ops *ops, void *arg,
    bool exclusive, bool vio_ready, n7_emit_fn emit, void *sink)
{
    if (!panel || !panel->controller || panel->controller->se.base ||
        panel->controller->se.saved || panel->controller->timing || panel->worker.held ||
        !k7_init(&panel->hw,layout,ops,arg,exclusive,vio_ready)) return false;
    return n7_resume(&panel->worker,p,w,sapphire_fts_stage,panel,
        sapphire_geni_read,panel->controller,emit,sink);
}
#endif
