/* Sparse register model. Physical addresses and expected values are kept
 * independent of the translation code under test. */
#ifndef SAPPHIRE_KHAJE_TEST_H
#define SAPPHIRE_KHAJE_TEST_H
#include "sapphire_khaje.h"
struct k7_model {
    unsigned values[20], original[20], maps, attempts, map_fail, writes, reject;
    unsigned elapsed, reset_at, powered_at, released_at, blocked, bad;
};
static const unsigned k7_test_regs[] = {
    0x147900c,0x141f004,0x141f008,0x141f3a4,0x141f3a8,0x141f3ac,0x141f3bc,
    0x506000,0x507000,0x550000,0x550004,0x550008,0x55000c,
    0x556000,0x556004,0xd24000,0xd24004,0x141f3c4,0x141f3c8,0x141f3cc
};
static uintptr_t k7_test_map(void *arg, unsigned pa)
{
    struct k7_model *m = arg;
    if (++m->attempts == m->map_fail) return 0;
    if (pa != 0x1478000 && pa != 0x141c000 && pa != 0x504000 &&
        pa != 0x550000 && pa != 0x554000 && pa != 0xd24000 && pa != 0x4a88000) m->bad++;
    ++m->maps;
    return (uintptr_t)pa + 0x10000000;
}
static void k7_test_unmap(void *arg, uintptr_t va)
{
    struct k7_model *m = arg;
    if (!m->maps || (va & 0x3fff)) ++m->bad;
    --m->maps;
}
static unsigned k7_index(struct k7_model *m, uintptr_t va)
{
    if (m->maps==7)
        for (unsigned i=0;i<20;i++) if (va==0x10000000+k7_test_regs[i]) return i;
    ++m->bad;
    return 0;
}
static unsigned k7_test_read(void *arg, uintptr_t va)
{
    struct k7_model *m=arg;
    return m->values[k7_index(m,va)];
}
static void k7_test_write(void *arg, uintptr_t va, unsigned val)
{
    struct k7_model *m=arg;
    unsigned i=k7_index(m,va);
    if (++m->writes==m->reject || m->blocked==i+1) return;
    if ((i>0 && i<7) || i==10 || i>16) m->bad++;
    if (i==13 && (val&512) && !(m->values[14]&2)) m->reset_at=m->elapsed;
    if (i==15 && (val&512) && (m->values[16]&2)) {
        if (m->elapsed<m->reset_at+1000 || !(m->values[13]&512) || (m->values[14]&2)) m->bad++;
        m->powered_at=m->elapsed;
    }
    if (i==14 && (val&2) && (m->values[13]&512)) {
        if (!(m->values[15]&512) || !(m->values[16]&2) || m->elapsed<m->powered_at+1000) m->bad++;
        m->released_at=m->elapsed;
    }
    if (i==12) m->values[i]&=val;
    else m->values[i]=val;
}
static void k7_test_delay(void *arg, unsigned us)
{
    ((struct k7_model *)arg)->elapsed+=us;
}
static void k7_seed(struct k7_model *m)
{
    *m=(struct k7_model){0};
    m->values[0]=0x200040; /* pre-existing M-AHB vote and unrelated bit */
    m->values[1]=0x80000002u; /* hardware gating */
    m->values[5]=1;
    m->values[7]=m->values[8]=0x4003;
    m->values[9]=m->values[13]=m->values[15]=0x4001;
    m->values[10]=1;
    m->values[11]=0x60;
    for (unsigned i=0;i<20;i++) m->original[i]=m->values[i];
}
static bool k7_clean(const struct k7_model *m)
{
    if (m->maps || m->bad) return false;
    for (unsigned i=0;i<20;i++) if (m->original[i]!=m->values[i]) return false;
    return true;
}
static const struct k7_ops k7_mock_ops = {
    k7_test_map,k7_test_unmap,k7_test_read,k7_test_write,k7_test_delay
};
static bool k7_up(struct k7_device *d)
{
    for (unsigned s=1;s<=N7_IRQ;s++) {
        if (s==N7_FIFO) continue;
        if (!k7_stage(d,s,true)) return false;
    }
    return true;
}
static int k7_run(const struct k7_layout *layout)
{
    struct k7_model m;
    struct k7_device d={0};
    struct k7_layout bad=*layout;
    bad.tlmm+=0x1000;
    k7_seed(&m);
#define K7_CHECK(x) do { if (!(x)) return __LINE__; } while (0)
    K7_CHECK(!k7_init(&d,&bad,&k7_mock_ops,&m,true,true));
    K7_CHECK(!k7_init(&d,layout,&k7_mock_ops,&m,false,true));
    K7_CHECK(!k7_init(&d,layout,&k7_mock_ops,&m,true,false) && !m.attempts);
    K7_CHECK(k7_init(&d,layout,&k7_mock_ops,&m,true,true));
    for (unsigned i=1;i<=7;i++) {
        k7_seed(&m);
        m.map_fail=i;
        K7_CHECK(!k7_up(&d) && !m.writes && k7_clean(&m));
    }
    for (unsigned i=1;i<=3;i++) {
        k7_seed(&m);
        m.values[i]=m.original[i]=0x80000000u;
        K7_CHECK(!k7_up(&d) && m.elapsed>=100 && m.elapsed<=1000);
        K7_CHECK(k7_stop(&d) && k7_clean(&m));
    }
    k7_seed(&m);
    K7_CHECK(k7_up(&d) && !m.bad && d.se==0x14a88000 && d.level==0);
    K7_CHECK(m.values[0]==0x2010c0 && m.values[7]==0x4004 && m.values[8]==0x4004);
    K7_CHECK(m.values[9]==0x40c3 && m.values[13]==0x42c3 && m.values[15]==0x42c3);
    K7_CHECK((m.values[11]&255)==0x7a && m.elapsed>=m.released_at+100000 && m.released_at);
    unsigned writes=m.writes;
    K7_CHECK(!k7_pending(&d));
    m.values[12]=1;
    K7_CHECK(k7_pending(&d) && !m.values[12] && !k7_pending(&d));
    m.values[0]|=1u<<22;
    m.original[0]|=1u<<22;
    K7_CHECK(k7_stop(&d) && k7_stop(&d) && k7_clean(&m));
    for (unsigned i=1;i<=writes;i++) {
        k7_seed(&m);
        m.reject=i;
        K7_CHECK(!k7_up(&d) && k7_stop(&d) && k7_clean(&m));
    }
    for (unsigned i=0;i<5;i++) {
        static const unsigned where[]={4,5,11,12,9};
        static const unsigned val[]={1,0x301,0x61,1,0x800};
        k7_seed(&m);
        m.values[where[i]]=m.original[where[i]]=val[i];
        K7_CHECK(!k7_up(&d) && k7_stop(&d) && k7_clean(&m));
    }
    k7_seed(&m);
    m.values[6]=m.original[6]=1;
    m.values[17]=m.original[17]=0x201;
    m.values[18]=m.original[18]=1;
    K7_CHECK(k7_up(&d) && d.level==1);
    m.blocked=12;
    K7_CHECK(!k7_stop(&d) && m.maps==7 && !k7_up(&d));
    m.blocked=0;
    K7_CHECK(k7_stop(&d) && k7_clean(&m));
#undef K7_CHECK
    return 0;
}
#ifndef KERNEL
static int sapphire_khaje_test(unsigned *pixels)
{
    (void)pixels;
    const struct k7_layout layout={0x400000,0xc00000,0x1400000,0x1f0000,227,4,8192};
    return k7_run(&layout);
}
#endif
#endif
