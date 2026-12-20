/* Freestanding CPU model. Bounded PM4 writes and copies with byte
 * offsets in a single mapped surface. Never submit these offsets to a GPU. */
#ifndef ARCTURUS_SURFACE_WRITE_H
#define ARCTURUS_SURFACE_WRITE_H

static inline unsigned arc_write_header(unsigned pixels) {
    unsigned n = pixels + 2;
    /* The opcode 0x3d already has odd parity. */
    return 0x703d0000u | n | ((1u ^ __builtin_parity(n)) << 15);
}

/* Capture once. Validation precedes all stores, even for a malformed last packet.
 * A copy may read a preceding write, but its own ranges must not overlap. */
#define ARC_COPY_HEADER 0x70758005u
static inline int arc_execute(unsigned *dst, size_t capacity, const unsigned *stream,
                              size_t words, int single_write) {
    unsigned local[64];
    if (!dst || !stream || words < 4 || words > 64 || (single_write && words > 19)) return 0;
    for (size_t i = 0; i < words; i++) local[i] = stream[i];
    for (unsigned execute = 0; execute < 2; execute++) {
        for (size_t pos = 0; pos < words;) {
            const unsigned *p = local + pos;
            unsigned n = p[0] & 0x3fff;
            if (n >= words - pos || (single_write && n + 1 != words)) return 0;
            if (p[0] == ARC_COPY_HEADER && !single_write) {
                if (!p[1] || p[1] > 65536 || p[3] || p[5] || ((p[2] | p[4]) & 3)) return 0;
                size_t from = p[2] / 4, to = p[4] / 4, len = p[1];
                if (from > capacity || len > capacity - from || to > capacity || len > capacity - to ||
                    (from < to ? to - from : from - to) < len) return 0;
                if (execute) for (size_t i = 0; i < len; i++) dst[to + i] = dst[from + i];
            } else {
                if (n < 3 || n > 18 || p[0] != arc_write_header(n - 2) || p[2] || (p[1] & 3)) return 0;
                size_t first = p[1] / 4;
                if (first > capacity || n - 2 > capacity - first) return 0;
                if (execute) for (unsigned i = 0; i < n - 2; i++) dst[first + i] = p[3 + i];
            }
            pos += n + 1;
        }
    }
    return 1;
}

static inline int arc_surface_write(unsigned *dst, size_t capacity, const unsigned *packet, size_t words) {
    return arc_execute(dst, capacity, packet, words, 1);
}

static inline int arc_surface_batch(unsigned *dst, size_t capacity, const unsigned *stream, size_t words) {
    return arc_execute(dst, capacity, stream, words, 0);
}
#endif
