/* RAM model of the eight physical branches, independent of the driver's table. */
#ifndef SAPPHIRE_BUS_TEST_H
#define SAPPHIRE_BUS_TEST_H
#include "sapphire_bus.h"
struct bus_fixture {
    unsigned mapped, deny, stuck, blocked, bad, writes, delay, rails;
    unsigned bits[8], touched;
};
static const unsigned bus_ports[] = {
    0x5991078, 0x599109c, 0x1471154, 0x143600c,
    0x1436018, 0x5995000, 0x5991098, 0x5991054
};
static uintptr_t bus_map(void *arg, unsigned pa)
{
    struct bus_fixture *m=arg;
    if (pa!=0x5990000 && pa!=0x5994000 && pa!=0x1434000 && pa!=0x1470000) ++m->bad;
    if (m->mapped+1==m->deny) return 0;
    ++m->mapped;
    return pa;
}
static void bus_unmap(void *arg, uintptr_t va)
{
    struct bus_fixture *m=arg;
    if (!m->mapped || !va) ++m->bad;
    else --m->mapped;
}
static unsigned bus_read(void *arg, uintptr_t pa)
{
    struct bus_fixture *m=arg;
    if (m->mapped!=4) ++m->bad;
    if (pa==0x599106c) return (m->rails & 1) ? 0x80000000 : 1;
    if (pa==0x599100c) return (m->rails & 2) ? 0x80000000 : 1;
    for (unsigned i=0; i<8; ++i) if (bus_ports[i]==pa)
        return m->bits[i] | (m->stuck==i+1 ? 0x80000000 : 0);
    ++m->bad;
    return ~0u;
}
static void bus_write(void *arg, uintptr_t pa, unsigned v)
{
    struct bus_fixture *m=arg;
    ++m->writes;
    for (unsigned i=0; i<8; ++i) if (bus_ports[i]==pa) {
        if ((v & ~0x80000001u)!=(m->bits[i] & ~1u)) ++m->bad;
        if (m->blocked!=m->writes) m->bits[i]=v & 0x7fffffff;
        m->touched |= 1u<<i;
        return;
    }
    ++m->bad;
}
static void bus_delay(void *arg, unsigned us)
{
    ((struct bus_fixture *)arg)->delay+=us;
}
static const struct k7_ops bus_ops={bus_map,bus_unmap,bus_read,bus_write,bus_delay};
static int a610_bus_run(const struct a610_layout *layout)
{
    struct a610_bus b={0};
    struct bus_fixture m={0};
#define BUS(e) do { if (!(e)) return __LINE__; } while (0)
#define ON(cfg) a610_bus_on(&b,cfg,&bus_ops,&m,true)
    struct a610_layout wrong=*layout;
    wrong.gcc_bytes--;
    BUS(!ON(&wrong) && !m.mapped);
    BUS(!a610_bus_on(&b,layout,&bus_ops,&m,false) && !m.mapped);
    for (unsigned i=1; i<=4; ++i) {
        m.deny=i;
        BUS(!ON(layout) && !m.mapped && !m.writes && !m.bad);
    }
    m.deny=0;
    for (unsigned i=0; i<3; ++i) {
        m.rails=i;
        BUS(!ON(layout) && !m.mapped && !m.writes && !m.bad);
    }
    for (unsigned i=1; i<=8; ++i) {
        m=(struct bus_fixture){.rails=3,.blocked=i};
        BUS(!ON(layout) && !m.mapped && !m.bad);
        for (unsigned j=0; j<8; ++j) BUS(!m.bits[j]);
    }
    m=(struct bus_fixture){.rails=3,.stuck=5};
    BUS(!ON(layout) && !m.mapped && !m.bad && m.delay>=50 && m.delay<1000);
    for (unsigned mask=0; mask<256; ++mask) {
        m=(struct bus_fixture){.rails=3};
        for (unsigned j=0; j<8; ++j) m.bits[j]=0x40u | ((mask>>j)&1);
        BUS(ON(layout) && !ON(layout) && m.touched==(mask^255u) && m.mapped==4);
        for (unsigned j=0; j<8; ++j) {
            BUS(m.bits[j]==0x41);
            m.bits[j]|=0x100;
        }
        BUS(a610_bus_off(&b) && !m.mapped && !m.bad);
        for (unsigned j=0; j<8; ++j) BUS(m.bits[j]==(0x140u | ((mask>>j)&1)));
    }
    m=(struct bus_fixture){.rails=3,.blocked=9};
    BUS(ON(layout) && !a610_bus_off(&b) && m.mapped==4 && !ON(layout));
    BUS(a610_bus_off(&b) && !m.mapped && !m.bad);
#undef ON
#undef BUS
    return 0;
}
#ifndef KERNEL
static int sapphire_bus_test(unsigned *pixels)
{
    (void)pixels;
    const struct a610_layout layout={0x5990000,0x9000,0x1400000,0x1f0000};
    return a610_bus_run(&layout);
}
#endif
#endif
