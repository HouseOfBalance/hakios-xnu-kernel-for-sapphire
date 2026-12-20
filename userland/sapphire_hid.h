/* Single-contact digitizer reports. A tip update for an active slot is
 * a move. Contact identifiers allow ten simultaneous fingers. */
#ifndef SAPPHIRE_HID_H
#define SAPPHIRE_HID_H
#include "../include/board/input.h"

struct sapphire_digitizer {
    uint64_t time;
    unsigned active;
};
static inline int sapphire_encode(const struct darwin_touch *t, uint8_t report[7])
{
    if (!t || !report || !t->time || t->type < DARWIN_TOUCH_DOWN || t->type > DARWIN_TOUCH_UP ||
        t->finger >= 10 || t->x > 65535 || t->y > 65535) return 0;
    report[0] = 1;
    report[1] = t->type != DARWIN_TOUCH_UP;
    report[2] = t->finger;
    report[3] = t->x;
    report[4] = t->x >> 8;
    report[5] = t->y;
    report[6] = t->y >> 8;
    return 1;
}
static inline int sapphire_decode(struct sapphire_digitizer *d, uint64_t time,
    const uint8_t *r, unsigned n, struct darwin_touch *out)
{
    if (!d || !r || !out || n != 7 || !time || time < d->time ||
        r[0] != 1 || r[1] > 1 || r[2] >= 10) return 0;
    unsigned bit = 1u << r[2];
    if (!r[1] && !(d->active & bit)) return 0;
    unsigned kind = !r[1] ? DARWIN_TOUCH_UP :
        (d->active & bit) ? DARWIN_TOUCH_MOVE : DARWIN_TOUCH_DOWN;
    *out = (struct darwin_touch){time,kind,r[2],r[3] | (r[4]<<8),r[5] | (r[6]<<8)};
    d->time = time;
    if (r[1]) d->active |= bit;
    else d->active &= ~bit;
    return 1;
}
/* The surface owner has checked that pitch*height pixels are mapped. */
static inline int sapphire_stamp(uint32_t *pixels, unsigned width, unsigned height,
    unsigned pitch, unsigned x, unsigned y, uint32_t color)
{
    if (!pixels || !width || !height || pitch < width || pitch > 4096 || height > 4096 ||
        x > 65535 || y > 65535) return 0;
    unsigned cx = x*(width-1)/65535, cy = y*(height-1)/65535;
    for (unsigned row=cy<8 ? 0 : cy-8; row<height && row<cy+8; ++row)
        for (unsigned col=cx<8 ? 0 : cx-8; col<width && col<cx+8; ++col)
            pixels[row*pitch+col] = color;
    return 1;
}
#endif
