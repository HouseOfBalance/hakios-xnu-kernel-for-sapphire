/* Synthetic split MDT only. No firmware bytes from a device. */
#ifndef SAPPHIRE_FW_TEST_H
#define SAPPHIRE_FW_TEST_H
#include "sapphire_ucode.h"

static void fw_put32(uint8_t *p, unsigned x)
{
    for (unsigned i=0; i<4; ++i) p[i]=(uint8_t)(x>>(8*i));
}
static struct a610_images fw_fixture(uint8_t *m)
{
    static const uint8_t sqe[]={1,2,3,4,0x0a,0xc0,0xab,0,0,0,0,0,0,0x50,0x34,0};
    static const uint8_t a[]={1,2,3,4}, b[]={5,6,7};
    __builtin_memset(m,0,212);
    fw_put32(m,0x464c457f);
    m[4]=m[5]=m[6]=1;
    fw_put32(m+28,52);
    m[40]=52; m[42]=32; m[44]=4;
    fw_put32(m+52+16,180);
    fw_put32(m+84+16,32); fw_put32(m+84+24,2u<<24);
    for (unsigned i=0; i<2; ++i) {
        uint8_t *p=m+116+32*i;
        fw_put32(p,1); fw_put32(p+12,0x80000000+i*4096);
        fw_put32(p+16,4-i); fw_put32(p+20,128); fw_put32(p+24,1u<<27);
    }
    return (struct a610_images){{sqe,sizeof(sqe)},{m,212},{{0},{0},{a,4},{b,3}}};
}
static int sapphire_fw_test(unsigned *pixels)
{
    (void)pixels;
    static uint8_t sqe[4096], zap[8192];
    uint8_t m[212];
    struct a610_images f=fw_fixture(m);
    struct a610_target t={sqe,sizeof(sqe),zap,sizeof(zap),0x91000000};
    struct a610_info info;
#define FW9(expr) do { if (!(expr)) return __LINE__; } while (0)
#define REJECT() do { sqe[0]=zap[0]=99; FW9(!a610_stage_fw(&f,&t,&info)); \
    FW9(sqe[0]==99 && zap[0]==99); } while (0)
    __builtin_memset(sqe,0xaa,sizeof(sqe));
    __builtin_memset(zap,0xaa,sizeof(zap));
    FW9(a610_stage_fw(&f,&t,&info));
    FW9(info.version==0xabc345 && info.words==3 && info.loads==2);
    FW9(sqe[0]==10 && sqe[11]==0 && sqe[12]==0 && sqe[4095]==0);
    FW9(zap[0]==1 && zap[3]==4 && !zap[4] && !zap[4095] && zap[4096]==5 &&
        zap[4098]==7 && !zap[4099] && !zap[8191]);
    for (unsigned i=0; i<212; ++i) { f.mdt.bytes=i; REJECT(); }
    f.mdt.bytes=212;
    for (unsigned i=0; i<16; ++i) { f.sqe.bytes=i; REJECT(); }
    f.sqe.bytes=16;
    for (unsigned i=0; i<4; ++i) { f.part[2].bytes=i; REJECT(); }
    f.part[2].bytes=4;
    const unsigned fields[]={0,4,5,6,28,40,42,44,68,100,111,116,132,139,164};
    for (unsigned i=0; i<sizeof(fields)/sizeof(*fields); ++i) {
        uint8_t old=m[fields[i]]; m[fields[i]]=0xff; REJECT(); m[fields[i]]=old;
    }
    fw_put32(m+160,0x80000001); REJECT();
    fw_put32(m+160,0xfffffff0); REJECT();
    fw_put32(m+160,0x80002000); REJECT();
    f=fw_fixture(m);
    fw_put32(m+140,0); fw_put32(m+172,0); REJECT();
    t.zap_pa=0x80000000;
    FW9(a610_stage_fw(&f,&t,&info));
    t.zap=sqe; REJECT();
    t.zap=zap; f.sqe.ptr=zap; REJECT();
#undef REJECT
#undef FW9
    return 0;
}
#endif
