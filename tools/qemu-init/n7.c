/* Compile the production FIFO and N7 paths against the workbench GENI
 * register model, both in a freestanding Darwin process and on the PC. */
#ifdef SAPPHIRE_QMP_TEST
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __APPLE__
/* clang lowers zero-initialization of the larger panel state to bzero.
 * This freestanding PID 1 does not link against libSystem. */
void bzero(void *dst, size_t bytes)
{
    volatile uint8_t *p=dst;
    while (bytes--) *p++=0;
}
#endif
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
#include "../../drivers/board/sapphire_panel.h"
#include "../../drivers/board/sapphire_khaje_test.h"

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

/* Exercise the production resource transactions, FIFO, probe, IRQ latch
 * and input state together. Only the backing register pages differ. */
static uintptr_t panel_map(void *arg, unsigned pa)
{
    uintptr_t addr=k7_test_map(arg,pa);
    return addr && pa==0x04a88000 ? GENI_MODEL_BASE : addr;
}

int sapphire_panel_test(void)
{
    const struct n7_resources p={0x4a88000,0x4000,56,80,2,86,36,17279,38399,10};
    const struct n7_wiring w={0x04ac0000,104,105,96,6,7,2,329,1,0};
    const struct k7_layout layout={0x400000,0xc00000,0x1400000,0x1f0000,227,4,8192};
    static const struct k7_ops ops={panel_map,k7_test_unmap,k7_test_read,k7_test_write,k7_test_delay};
    struct k7_model m;
    struct darwin_geni_i2c bus={0};
    struct sapphire_panel panel={.controller=&bus};
    struct n7_worker *worker=&panel.worker;
#define START_N7() sapphire_panel_start(&panel,&p,&w,&layout,&ops,&m,true,true,receive,NULL)
#define PANEL_CHECK(x) do { if (!(x)) return __LINE__; } while (0)
    PANEL_CHECK(!sapphire_khaje_test(NULL));
    k7_seed(&m);
    geni_model_reset(1);
    PANEL_CHECK(!START_N7() && !bus.se.base && k7_clean(&m) && !geni.commands);
    geni_model_reset(3);
    geni.dev.reg[0xa3]=0x54;
    geni.dev.reg[0x9f]=0x53;
    *geni_reg(0x278)=0x456;
    PANEL_CHECK(!START_N7() && !worker->held && !bus.se.base && k7_clean(&m));
    PANEL_CHECK(*geni_reg(0x278)==0x456 && !bus.se.saved);
    geni.dev.reg[0x9f]=0x52;
    m.values[6]=m.original[6]=1;
    m.values[17]=m.original[17]=0x201;
    m.values[18]=m.original[18]=1;
    PANEL_CHECK(START_N7() && !START_N7() && bus.clock_select==1 && bus.source_hz==19200000);
    PANEL_CHECK(bus.timing && bus.timing->bus_hz==400000 && *geni_reg(0x7c)==1);
    uint8_t *b=&geni.dev.reg[1];
    b[1]=0x21; b[2]=4; b[3]=55; b[4]=0x99; b[5]=95;
    samples=0;
    for (unsigned i=0;i<2;i++) {
        m.values[12]=1;
        PANEL_CHECK(k7_pending(&panel.hw) && !k7_pending(&panel.hw));
        PANEL_CHECK(n7_service(worker,n7_edge(worker,80)) && samples==i+1);
    }
    /* An edge can latch after the final scheduled transfer. */
    m.values[12]=1;
    unsigned old=n7_edge(worker,80);
    PANEL_CHECK(n7_suspend(worker) && samples==3 && k7_clean(&m));
    PANEL_CHECK(!bus.se.base && !bus.timing && !bus.se.saved && *geni_reg(0x278)==0x456);
    PANEL_CHECK(START_N7() && !k7_pending(&panel.hw) && !n7_service(worker,old));
    samples=0;
    m.values[10]=0;
    PANEL_CHECK(k7_pending(&panel.hw) && n7_service(worker,n7_edge(worker,80)) && samples==1);
    m.values[10]=1;
    PANEL_CHECK(n7_service(worker,n7_edge(worker,80)) && samples==2);
    geni.dev.away=true;
    for (unsigned i=0;i<3;i++) PANEL_CHECK(!n7_service(worker,n7_edge(worker,80)));
    PANEL_CHECK(samples==3 && !worker->held && !bus.timing && !bus.se.base && k7_clean(&m));
    geni.dev.away=false;
    PANEL_CHECK(START_N7());
    m.blocked=12;
    PANEL_CHECK(!n7_suspend(worker) && worker->held==N7_IRQ && m.maps==7 && !START_N7());
    PANEL_CHECK(!n7_edge(worker,80));
    m.blocked=0;
    m.values[12]=1;
    m.blocked=13;
    PANEL_CHECK(!n7_suspend(worker) && worker->held==N7_IRQ && m.maps==7 && !START_N7());
    m.blocked=0;
    PANEL_CHECK(n7_suspend(worker) && k7_clean(&m) && !geni.while_running &&
        !geni.over_depth && !geni.elsewhere && !geni.dev.written && !geni.running);
#undef PANEL_CHECK
#undef START_N7
    return 0;
}
#endif
