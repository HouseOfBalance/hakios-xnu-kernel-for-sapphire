/* Exercise the diagnostic sysctl from PID 1 only. */
#ifdef SAPPHIRE_RAM_SELFTEST
#include "init.h"
#include <stdbool.h>
#include "../../drivers/board/sapphire_fts.h"
#include "../sapphire_rgba.h"

static unsigned i2c_offline(void *bus, unsigned addr, uint8_t reg, uint8_t *v, unsigned bytes)
{
    (void)v;
    unsigned *count=bus;
    *count+=(addr==0x38 && reg==0xa3 && bytes==1) ? 1 : 10;
    return (unsigned)-107; /* saved Android transfer failure */
}
static void unexpected(void *sink, unsigned t, unsigned id, unsigned x, unsigned y)
{
    (void)t; (void)id; (void)x; (void)y;
    ++*(unsigned *)sink;
}
static long get_sample(unsigned *result, size_t *bytes)
{
    const char *name="kern.darwin.sapphire_observe";
    return syscall6(SYS_sysctlbyname, (long)name, (long)length(name),
                    (long)result, (long)bytes, 0, 0);
}
int sapphire_sample_test(void)
{
    struct n7_touch touch={0};
    const struct n7_resources dt={0x4a88000,0x4000,0x38,80,2,86,36,17279,38399,10};
    unsigned calls=0,events=0;
    if (n7_probe(&touch,&dt,i2c_offline,&calls,unexpected,&events) ||
        calls!=1 || touch.read || events || n7_poll(&touch)) return __LINE__;
    say("PASS P12 FT transport -107 no bind no event\n");
    unsigned image[256];
    for (unsigned i=0;i<256;++i) image[i]=reference_pixel(i);
    if (count_pixels(image)!=256) return __LINE__;
    image[255]^=1;
    if (count_pixels(image)!=255) return __LINE__;
    say("PASS P12 RGBA CPU reference and mismatch\n");

    unsigned result[15]={0};
    size_t bytes=sizeof(result)-4;
    if (get_sample(result,&bytes)>=0 || result[0]) return __LINE__;
    bytes=sizeof(result);
    if (get_sample(result,&bytes)<0 || bytes!=sizeof(result)) return __LINE__;
    if (result[0]==2) {
        const unsigned expected[]={0x141f004,0x141f008,0x141f3a4,0x1471154,0x143600c,0x1436018,
            0x506000,0x507000,0x550000,0x550004,0x556000,0x556004,0xd24000,0xd24004};
        for (unsigned i=0;i<14;i++) if (result[i+1]!=(expected[i]^0x12340000u)) return __LINE__;
        say("P12 source VM\n");
    } else if (result[0]==1) {
        say("P12 source Sapphire\n");
    } else return __LINE__;
    say("P12 GCC");
    for (unsigned i=1;i<15;i++) {
        if (i==7) say("\nP12 TLMM");
        say(" "); say_number(result[i]);
    }
    say("\n");
    if (get_sample(result,&bytes)>=0) return __LINE__;
    say("PASS P12 read-only GCC TLMM exact size single sample\n");
    return 0;
}
#endif
