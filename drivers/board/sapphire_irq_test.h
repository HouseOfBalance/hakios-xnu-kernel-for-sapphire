/* Run the IRQ half and the sleepable half separately, including stale work. */
#ifndef SAPPHIRE_IRQ_TEST_H
#define SAPPHIRE_IRQ_TEST_H
#include "sapphire_irq.h"
struct irq_fixture {
    unsigned depth, fail, read, down, up, move, short_frame;
    bool bad;
};
static bool irq_stage(void *arg, unsigned step, bool acquire)
{
    struct irq_fixture *m = arg;
    if (acquire) {
        if (step != m->depth + 1) m->bad = true;
        if (step == m->fail) return false;
        ++m->depth;
    } else if (step != m->depth--) m->bad = true;
    return !m->bad;
}
static unsigned irq_read(void *arg, unsigned addr, uint8_t reg, uint8_t *b, unsigned n)
{
    struct irq_fixture *m = arg;
    ++m->read;
    if (m->depth < N7_FIFO || addr != 56) return 0;
    if (n == 1 && (reg == 0xa3 || reg == 0x9f)) {
        b[0] = reg == 0xa3 ? 0x54 : 0x52;
        return 1;
    }
    if (reg != 1 || n != N7_FRAME) return 0;
    for (unsigned i = 0; i < n; i++) b[i] = 0;
    b[1] = 0x2a;
    for (unsigned i = 0; i < 10; i++) {
        b[3 + i*6] = (uint8_t)(11 + i);
        b[4 + i*6] = (uint8_t)(i << 4);
        b[5 + i*6] = 90;
    }
    if (m->short_frame == 1) b[58] = 0; /* duplicate slot */
    return m->short_frame == 2 ? 61 : m->short_frame == 3 ? 0 : n;
}
static void irq_event(void *arg, unsigned event, unsigned id, unsigned x, unsigned y)
{
    struct irq_fixture *m = arg;
    unsigned *counter = event == N7_UP ? &m->up : event == N7_MOVE ? &m->move : &m->down;
    if (id != *counter % 10 || !x || !y) m->bad = true;
    ++*counter;
}
static int n7_irq_run(const struct n7_resources *p, const struct n7_wiring *w)
{
    struct irq_fixture m = {0};
    struct n7_worker d = {0};
    struct n7_wiring bad = *w;
    ++bad.se_clock;
#define IRQ_CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
#define WAKE(wire) n7_resume(&d, p, wire, irq_stage, &m, irq_read, &m, irq_event, &m)
    IRQ_CHECK(!WAKE(&bad) && !m.read && !m.depth);
    for (m.fail = 1; m.fail <= N7_IRQ; m.fail++)
        IRQ_CHECK(!WAKE(w) && !m.bad && !m.depth && !d.panel.read && !n7_edge(&d,80));
    m.fail = 0;
    IRQ_CHECK(WAKE(w) && !WAKE(w) && !n7_edge(&d, 329));
    unsigned first = n7_edge(&d, 80);
    IRQ_CHECK(first && !n7_edge(&d, 80) && !n7_service(&d, first+2));
    IRQ_CHECK(n7_service(&d, first) && m.down == 10 && !n7_service(&d, first));
    IRQ_CHECK(n7_service(&d,n7_edge(&d,80)) && m.move == 10);
    unsigned late = n7_edge(&d,80);
    n7_suspend(&d);
    n7_suspend(&d);
    unsigned reads = m.read;
    IRQ_CHECK(m.up == 10 && !m.depth && !n7_edge(&d,80) && !n7_service(&d,late) && m.read == reads);
    IRQ_CHECK(WAKE(w));
    unsigned next = n7_edge(&d,80);
    IRQ_CHECK(next && next != late && !n7_service(&d,late) && n7_service(&d,next) && m.down == 20);
    for (m.short_frame = 1; m.short_frame <= 3; ++m.short_frame) {
        IRQ_CHECK(!n7_service(&d,n7_edge(&d,80)));
        IRQ_CHECK(m.up == (m.short_frame == 3 ? 20u : 10u));
    }
    IRQ_CHECK(!m.bad && !m.depth && !n7_edge(&d,80));
    m.short_frame = 0;
    IRQ_CHECK(WAKE(w) && n7_service(&d,n7_edge(&d,80)));
    n7_suspend(&d);
    IRQ_CHECK(!m.bad && !m.depth && m.up == 30 && m.down == 30 && m.move == 10);
#undef WAKE
#undef IRQ_CHECK
    return 0;
}
#ifndef KERNEL
static int sapphire_irq_test(unsigned *pixels)
{
    (void)pixels;
    const struct n7_resources p = {0x4a88000,0x4000,56,80,2,86,36,17279,38399,10};
    const struct n7_wiring w = {0x04ac0000,104,105,96,6,7,2,329,1,0};
    return n7_irq_run(&p, &w);
}
#endif
#endif
