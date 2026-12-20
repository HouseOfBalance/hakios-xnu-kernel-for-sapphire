/* Compile the production FIFO and N7 paths against the workbench GENI
 * register model, both in a freestanding Darwin process and on the PC. */
#ifdef SAPPHIRE_QMP_TEST
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef uintptr_t vm_offset_t;
#define GENI_MODEL_FREESTANDING
#include "../../workbench/geni_model.h"
#define _DARWIN_LOG_H
#define DARWIN_TIME_H
#define darwin_say(...) ((void)0)
static void spin_us(unsigned usec) { (void)usec; }
static uint32_t rd(vm_offset_t a) { return geni_model_rd(a); }
static void wr(vm_offset_t a, uint32_t v) { geni_model_wr(a, v); }
#include "../../drivers/board/geni_i2c.h"
#include "../../drivers/board/sapphire_fts.h"
#include "../../drivers/board/sapphire_geni.h"

static unsigned samples;
static void receive(void *ctx, unsigned event, unsigned id, unsigned x, unsigned y)
{
    (void)ctx;
    if (id != 9 || x != 65535 || y != 65535 || event != samples + 1)
        samples = 100;
    else
        ++samples;
}

int sapphire_geni_test(void)
{
    static struct darwin_geni_i2c bus;
    static struct n7_touch panel;
    const struct n7_resources p = {0x4a88000,0x4000,56,80,2,86,36,17279,38399,10};
    geni_model_reset(3);
    bus.se.name = "se2";
    bus.se.base = GENI_MODEL_BASE;
    bus.source_hz = 19200000;
    bus.clock_select = 0;
    samples = 0;
    *geni_reg(0x278) = 0x123;
#define VERIFY_FIFO(e) do { if (!(e)) return __LINE__; } while (0)
    VERIFY_FIFO(!darwin_geni_i2c_setup(&bus, 400000));
    geni.dev.reg[0xa3] = 0x54;
    geni.dev.reg[0x9f] = 0x52;
    geni.dev.away = true;
    VERIFY_FIFO(!n7_probe(&panel, &p, sapphire_geni_read, &bus, receive, NULL));
    geni.dev.away = false;
    VERIFY_FIFO(n7_probe(&panel, &p, sapphire_geni_read, &bus, receive, NULL));
    VERIFY_FIFO(geni.commands == 5 && geni.stops == 2);
    uint8_t *b = &geni.dev.reg[1];
    b[1] = 1; b[2] = 0x38; b[3] = 0x6f; b[4] = 0x99;
    b[5] = 0x5f; b[6] = 0xf0; b[7] = 0x80; b[10] = 0xff;
    VERIFY_FIFO(n7_poll(&panel) && samples == 1);
    /* 61 and 62 bytes both occupy 16 words. Do not accept padding. */
    geni.short_by = 1;
    VERIFY_FIFO(!n7_poll(&panel) && samples == 1);
    geni.short_by = 0;
    b[2] |= 0x80;
    VERIFY_FIFO(n7_poll(&panel) && samples == 2);
    geni.dev.holds = true;
    VERIFY_FIFO(!n7_poll(&panel) && geni.cancels == 1);
    geni.dev.holds = false;
    n7_stop(&panel);
    VERIFY_FIFO(samples == 3 && !geni.while_running && !geni.over_depth &&
        !geni.elsewhere && !geni.dev.written && !geni.running);
    darwin_geni_i2c_release(&bus);
    VERIFY_FIFO(*geni_reg(0x278) == 0x123 && !bus.se.saved && !bus.timing);
#undef VERIFY_FIFO
    return 0;
}
#endif
