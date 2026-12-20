/* Deterministic I2C replies only. Same FT3519T probe, parser and slot state
 * as the GENI path. No fixture data is taken from a device recording. */
#include "sapphire_fts.h"
struct n7_mock {
    uint8_t frame[N7_FRAME], hi, lo;
    unsigned count, reads, emitted;
    n7_emit_fn forward;
    bool wrong;
};

static unsigned n7_reply(void *arg, unsigned addr, uint8_t reg, uint8_t *bytes, unsigned len)
{
    struct n7_mock *m = arg;
    ++m->reads;
    if (addr != 0x38) return 0;
    if (reg == 0xa3 && len == 1) { bytes[0] = m->hi; return 1; }
    if (reg == 0x9f && len == 1) { bytes[0] = m->lo; return 1; }
    if (reg != 1 || len != 62) return 0;
    for (unsigned i = 0; i < m->count; i++) bytes[i] = m->frame[i];
    return m->count;
}

static void n7_capture(void *arg, unsigned type, unsigned id, unsigned x, unsigned y)
{
    struct n7_mock *m = arg;
    static const unsigned expected[][4] = {
        {1,2,0,0}, {1,9,65535,65535}, {3,9,65535,65535},
        {2,2,32788,32787}, {3,2,32788,32787},
        {1,5,65535,65535}, {3,5,65535,65535}
    };
    unsigned i = m->emitted++;
    if (i >= 7 || expected[i][0] != type || expected[i][1] != id ||
        expected[i][2] != x || expected[i][3] != y) m->wrong = true;
    if (m->forward) m->forward(NULL, type, id, x, y);
}

static int sapphire_fts_run(const struct n7_resources *p, n7_emit_fn forward)
{
    struct n7_mock m = { .hi = 0x54, .lo = 0x53, .count = 62, .forward = forward };
    struct n7_touch t = {0};
    struct n7_resources bad = *p;
    bad.se += 0x4000;
#define CHECK_N7(e) do { if (!(e)) return __LINE__; } while (0)
    CHECK_N7(!n7_probe(&t, &bad, n7_reply, &m, n7_capture, &m) && !m.reads);
    CHECK_N7(!n7_probe(&t, p, n7_reply, &m, n7_capture, &m) && m.reads == 2);
    m.lo = 0x52;
    CHECK_N7(n7_probe(&t, p, n7_reply, &m, n7_capture, &m));
    uint8_t *b = m.frame;
    b[1] = 2;
    b[4] = 0x20;
    b[8] = 0x38; b[9] = 0x6f; b[10] = 0x99;
    b[11] = 0x5f; b[12] = 0xf0; b[13] = 0x80; b[16] = 0xff;
    CHECK_N7(n7_poll(&t) && m.emitted == 2);
    for (unsigned len = 0; len < 62; ++len) CHECK_N7(!n7_report(&t,b,len));
    b[10] = 0x29;
    CHECK_N7(!n7_report(&t,b,62));
    b[10] = 0x99;
    ++b[9];
    CHECK_N7(!n7_report(&t,b,62));
    --b[9];
    ++b[11];
    CHECK_N7(!n7_report(&t,b,62));
    --b[11];
    b[1] = 1;
    CHECK_N7(!n7_report(&t,b,62));
    b[1] = 0x32;
    CHECK_N7(!n7_report(&t,b,62));
    b[1] = 0x2b;
    CHECK_N7(!n7_report(&t,b,62) && m.emitted == 2 && t.active == 0x204);
    b[1] = 1; b[2] = 0xb4; b[3] = 0x38; b[4] = 0x24;
    b[5] = 0xb0; b[6] = 0xa0; b[7] = 0x80; b[10] = 0xff;
    CHECK_N7(n7_poll(&t) && m.emitted == 4);
    b[1] = 0; b[2] = 0x40;
    CHECK_N7(n7_poll(&t) && !t.active && m.emitted == 5);
    b[1] = 0x21; b[2] = 4; b[3] = 55; b[4] = 0x59; b[5] = 95;
    CHECK_N7(n7_poll(&t) && m.emitted == 6);
    m.count = 61;
    CHECK_N7(!n7_poll(&t) && !n7_poll(&t) && t.active == 32);
    m.count = 0;
    CHECK_N7(!n7_poll(&t) && !t.active && !t.read);
    unsigned reads = m.reads;
    n7_stop(&t);
    CHECK_N7(!n7_poll(&t) && reads == m.reads && !m.wrong && m.emitted == 7);
#undef CHECK_N7
    return 0;
}
#ifndef KERNEL
static int sapphire_touch_test(unsigned *pixels)
{
    (void)pixels;
    const struct n7_resources p = {0x4a88000,0x4000,56,80,2,86,36,17279,38399,10};
    return sapphire_fts_run(&p, NULL);
}
#endif
