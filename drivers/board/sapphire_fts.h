/* Sapphire N7. FT3519T reports start at register 1, with a status byte
 * followed by event type/count. The input owner serializes poll and stop. */
#ifndef SAPPHIRE_FTS_H
#define SAPPHIRE_FTS_H
#include "sapphire_touch.h"

enum { N7_FRAME = 62, N7_SLOTS = 10, N7_DOWN = 1, N7_MOVE = 2, N7_UP = 3 };
struct n7_resources {
    uint32_t se, bytes, address, irq, trigger, reset, avdd, xmax, ymax, slots;
};
struct n7_point { unsigned x, y; };
typedef unsigned (*n7_read_fn)(void *, unsigned addr, uint8_t reg, uint8_t *, unsigned size);
typedef void (*n7_emit_fn)(void *, unsigned type, unsigned id, unsigned x, unsigned y);
struct n7_touch {
    n7_read_fn read;
    n7_emit_fn emit;
    void *bus, *sink;
    unsigned active, errors;
    struct n7_point last[N7_SLOTS];
};

static inline bool n7_match(const struct n7_resources *p)
{
    return p && p->se == 0x04a88000 && p->bytes == 0x4000 && p->address == 0x38 &&
        p->irq == 80 && p->trigger == 2 && p->reset == 86 && p->avdd == 36 &&
        p->xmax == 17279 && p->ymax == 38399 && p->slots == N7_SLOTS;
}

static inline bool n7_probe(struct n7_touch *t, const struct n7_resources *p,
    n7_read_fn read, void *bus, n7_emit_fn emit, void *sink)
{
    uint8_t hi, lo;
    if (!t || t->read || !n7_match(p) || !read || !emit ||
        read(bus, 0x38, 0xa3, &hi, 1) != 1 || hi != 0x54 ||
        read(bus, 0x38, 0x9f, &lo, 1) != 1 || lo != 0x52) return false;
    t->read = read;
    t->bus = bus;
    t->emit = emit;
    t->sink = sink;
    t->active = t->errors = 0;
    return true;
}

static inline void n7_release(struct n7_touch *t, unsigned keep)
{
    for (unsigned i = 0; i < N7_SLOTS; i++)
        if ((t->active & ~keep) & (1u << i))
            t->emit(t->sink, N7_UP, i, t->last[i].x, t->last[i].y);
    t->active &= keep;
}

static inline void n7_stop(struct n7_touch *t)
{
    if (!t || !t->read) return;
    n7_release(t, 0);
    t->read = NULL;
    t->bus = NULL;
    t->emit = NULL;
    t->sink = NULL;
}

/* Parse the entire report before changing state. Type 0 counts active
 * contacts, type 2 counts records (including explicit releases). */
static inline bool n7_report(struct n7_touch *t, const uint8_t *b, unsigned size)
{
    if (!t || !t->read || !b || size != N7_FRAME) return false;
    unsigned mode = b[1] >> 4, n = b[1] & 15;
    if ((mode != 0 && mode != 2) || n > N7_SLOTS || (mode == 2 && !n)) return false;
    struct n7_point current[N7_SLOTS];
    unsigned seen = 0, mask = 0, live = 0;
    for (unsigned i = 0; i < (mode ? n : N7_SLOTS); i++) {
        const uint8_t *v = b + 2 + i * 6;
        unsigned id = v[2] >> 4, flag = v[0] >> 6;
        if (!mode && id == 15) break;
        if (id >= N7_SLOTS || flag == 3 || (seen & (1u << id))) return false;
        seen |= 1u << id;
        if (flag == 1) continue;
        unsigned x = ((v[0] & 15u) << 8) | v[1];
        unsigned y = ((v[2] & 15u) << 8) | v[3];
        if (!mode) {
            /* N7 extended axes: 15-bit X and 16-bit Y. */
            x = (x << 3) | ((v[4] & 0xc0u) >> 5) | ((v[0] >> 5) & 1);
            y = (y << 4) | ((v[4] & 0x30u) >> 2) | ((v[0] & 16u) >> 3) | (v[5] >> 7);
        } else {
            /* Plain 12-bit pixel coordinates, expanded to the DT grid. */
            if (x >= 1080 || y >= 2400) return false;
            x = (x * 17279u + 539) / 1079;
            y = (y * 38399u + 1199) / 2399;
        }
        if (!sapphire_touch_point(id, x, y, &current[id].x, &current[id].y)) return false;
        mask |= 1u << id;
        ++live;
    }
    if (!mode && (live != n || !seen)) return false;
    n7_release(t, mask);
    for (unsigned i = 0; i < N7_SLOTS; ++i) {
        if (!(mask & (1u << i))) continue;
        unsigned event = t->active & (1u << i) ? N7_MOVE : N7_DOWN;
        t->last[i] = current[i];
        t->emit(t->sink, event, i, current[i].x, current[i].y);
    }
    t->active = mask;
    return true;
}

static inline bool n7_poll(struct n7_touch *t)
{
    uint8_t bytes[N7_FRAME];
    if (!t || !t->read) return false;
    unsigned n = t->read(t->bus, 0x38, 1, bytes, sizeof(bytes));
    if (!n7_report(t, bytes, n)) {
        if (++t->errors == 3) n7_stop(t);
        return false;
    }
    t->errors = 0;
    return true;
}
#endif
