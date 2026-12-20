/* Host-side checks of the same userspace digitizer used by launchd. */
#include "../../userland/sapphire_hid.h"
static int sapphire_hid_test(unsigned *pixels)
{
    struct sapphire_digitizer d = {0};
    uint8_t report[7];
    struct darwin_touch t = {123, DARWIN_TOUCH_DOWN, 0, 0, 65535}, out;
#define HID_CHECK(e) do { if (!(e)) return __LINE__; } while (0)
    for (t.finger=0; t.finger<10; t.finger++) {
        HID_CHECK(sapphire_encode(&t, report));
        HID_CHECK(report[0]==1 && report[1]==1 && report[2]==t.finger &&
            !report[3] && !report[4] && report[5]==255 && report[6]==255);
        HID_CHECK(sapphire_decode(&d,t.time,report,7,&out) && out.type==DARWIN_TOUCH_DOWN);
    }
    HID_CHECK(d.active==1023 && !sapphire_encode(&t,report));
    t.finger=0;
    t.x=65536;
    HID_CHECK(!sapphire_encode(&t,report));
    t.x=0x9876;
    t.type=DARWIN_TOUCH_MOVE;
    HID_CHECK(sapphire_encode(&t,report));
    HID_CHECK(!sapphire_decode(&d,122,report,7,&out));
    for (unsigned n=0; n<9; n++)
        if (n!=7) HID_CHECK(!sapphire_decode(&d,124,report,n,&out));
    for (unsigned i=0; i<3; i++) {
        report[i] ^= 128;
        HID_CHECK(!sapphire_decode(&d,124,report,7,&out));
        report[i] ^= 128;
    }
    HID_CHECK(d.active==1023 && d.time==123);
    HID_CHECK(sapphire_decode(&d,124,report,7,&out) && out.type==DARWIN_TOUCH_MOVE &&
        out.x==t.x && out.y==65535);
    t.type=DARWIN_TOUCH_UP;
    for (; t.finger<10; t.finger++) {
        HID_CHECK(sapphire_encode(&t,report) && sapphire_decode(&d,125,report,7,&out));
        HID_CHECK(out.type==DARWIN_TOUCH_UP && !sapphire_decode(&d,125,report,7,&out));
    }
    HID_CHECK(!d.active && !sapphire_stamp(pixels,4,4,3,0,0,55));
    HID_CHECK(!sapphire_stamp(pixels,4,4,4,65536,0,55));
    HID_CHECK(sapphire_stamp(pixels,4,4,4,65535,0,55));
    for (unsigned i=0;i<16;i++) HID_CHECK(pixels[i]==55);
#undef HID_CHECK
    return 0;
}
