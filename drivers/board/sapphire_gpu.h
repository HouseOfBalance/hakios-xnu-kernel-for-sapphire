/* Khaje A610v2 CP transport. Single producer on an exclusively owned, already
 * initialized RB. All DMA buffers must be coherent or uncached and pinned
 * until quiescence. Never assume ownership of a firmware or Android queue. */
#ifndef SAPPHIRE_GPU_H
#define SAPPHIRE_GPU_H
#include "khaje_gpu.h"

enum {
    A610_IRQ = 0x201, A610_STATUS = 0x210, A610_BASE = 0x800,
    A610_BASE_HI = 0x801, A610_CONTROL = 0x802, A610_RPTR = 0x806,
    A610_WPTR = 0x807, A610_FAULT = 0x821, /* register indices in dwords */
    A610_RPTR_LO = 0x804, A610_RPTR_HI = 0x805, A610_SQE = 0x808,
    A610_UCODE = 0x830, A610_UCODE_HI = 0x831, A610_RB_CNTL = 0x0800020c,
    A610_WORDS = 8192, A610_BATCH = 25
};
struct a610_queue {
    volatile uint32_t *regs, *ring, *scratch;
    uint32_t ring_va, scratch_va;
    uint32_t last, expected, pending;
    bool stopped;
    uint32_t sqe_va; /* zero on the existing pre-initialized lease path */
};
enum a610_result { A610_OK, A610_INVALID, A610_BUSY, A610_LOST, A610_TIMEOUT };

static inline void a610_barrier(bool publish)
{
#if defined(__aarch64__) || defined(__arm64__)
    if (publish) __asm__ volatile("dsb oshst" ::: "memory");
    else __asm__ volatile("dmb oshld" ::: "memory");
#else
    (void)publish;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
#endif
}

/* PM4 type 7 uses odd parity on each of the count and opcode fields. */
static inline uint32_t a610_packet(unsigned op, unsigned n)
{
    return 0x70000000u | (op << 16) | n |
        ((unsigned)!__builtin_parity(op) << 23) | ((unsigned)!__builtin_parity(n) << 15);
}

static inline bool a610_bound(const struct a610_queue *q)
{
    return q->regs[A610_BASE] == q->ring_va && !q->regs[A610_BASE_HI] &&
        q->regs[A610_CONTROL] == A610_RB_CNTL && !q->regs[A610_FAULT] &&
        (!q->sqe_va || (q->regs[A610_UCODE] == q->sqe_va && !q->regs[A610_UCODE_HI] &&
        q->regs[A610_SQE] == 1 && q->regs[A610_RPTR_LO] == q->scratch_va+128 &&
        !q->regs[A610_RPTR_HI]));
}

/* Caller passes mapped spans and the lease only after power, clocks,
 * SQE/ZAP, SMMU and exclusive ownership are established. Low IOVAs only. */
static inline enum a610_result
a610_attach(struct a610_queue *q, const struct khaje_gpu_profile *p, bool leased,
    volatile uint32_t *regs, unsigned reg_bytes, volatile uint32_t *ring,
    unsigned ring_bytes, unsigned ring_va, volatile uint32_t *scratch,
    unsigned scratch_bytes, unsigned scratch_va)
{
    if (!leased || !khaje_matches(p) || !q || !regs || !ring || !scratch ||
        reg_bytes < 4 * (A610_FAULT + 1) || ring_bytes != 32768 || scratch_bytes != 4096 ||
        !ring_va || !scratch_va || (ring_va & 32767) || (scratch_va & 4095) ||
        (scratch_va & ~32767u) == ring_va ||
        (((uintptr_t)regs | (uintptr_t)ring | (uintptr_t)scratch) & 3) ||
        ((uintptr_t)ring <= (uintptr_t)scratch ?
        (uintptr_t)scratch - (uintptr_t)ring < ring_bytes :
        (uintptr_t)ring - (uintptr_t)scratch < scratch_bytes)) return A610_INVALID;
    struct a610_queue candidate = {regs, ring, scratch, ring_va, scratch_va, 0, 0, 0, false, 0};
    if (!a610_bound(&candidate)) return A610_INVALID;
    unsigned w = regs[A610_WPTR];
    if (w >= A610_WORDS || w != regs[A610_RPTR] ||
        (regs[A610_STATUS] & ~1u) || regs[A610_IRQ]) return A610_BUSY;
    candidate.expected = w;
    *q = candidate;
    return A610_OK;
}

/* Validate the fixed control words before publishing WPTR. Pixels are
 * opaque data. Only the owner can write this pinned, private ring. */
static inline bool a610_valid_batch(const struct a610_queue *q, unsigned start, uint32_t seq)
{
    if (!q || !q->ring || !seq || start > A610_WORDS-A610_BATCH) return false;
    volatile const uint32_t *b = q->ring + start;
    return b[0] == 0x703d8012 && b[1] == q->scratch_va && !b[2] &&
        b[19] == 0x70928000 && b[20] == 0x703d8003 && b[21] == q->scratch_va+64 &&
        !b[22] && b[23] == seq && b[24] == 0x70928000;
}

static inline enum a610_result
a610_submit(struct a610_queue *q, const uint32_t *src, unsigned count, uint32_t seq)
{
    if (!q || !q->regs || !q->ring || !q->scratch || !src || count != 16 ||
        !seq || seq <= q->last || q->expected >= A610_WORDS) return A610_INVALID;
    if (q->stopped) return A610_LOST;
    if (q->pending) return A610_BUSY;
    if (!a610_bound(q) || q->regs[A610_WPTR] != q->expected) {
        q->stopped = true;
        return A610_LOST;
    }
    unsigned w = q->expected;
    if (q->regs[A610_RPTR] != w || (q->regs[A610_STATUS] & ~1u) ||
        q->regs[A610_IRQ]) return A610_BUSY;
    volatile uint32_t *rb = q->ring;
    if (A610_WORDS - w < A610_BATCH) {
        rb[w] = a610_packet(0x10, A610_WORDS - w - 1);
        w = 0;
    }
    /* No raw packets or GPU addresses supplied by userspace. */
    q->scratch[16] = 0;
    rb[w++] = a610_packet(0x3d, 18);
    rb[w++] = q->scratch_va;
    rb[w++] = 0;
    for (unsigned i = 0; i < 16; ++i) rb[w++] = src[i];
    rb[w++] = a610_packet(0x12, 0);
    rb[w++] = a610_packet(0x3d, 3);
    rb[w++] = q->scratch_va + 64;
    rb[w++] = 0;
    rb[w++] = seq;
    rb[w++] = a610_packet(0x12, 0);
    if (!a610_valid_batch(q, w-A610_BATCH, seq)) {
        q->stopped = true;
        return A610_LOST;
    }
    q->expected = w % A610_WORDS;
    q->pending = seq;
    a610_barrier(true);
    q->regs[A610_WPTR] = q->expected;
    return A610_OK;
}

/* Failure quarantines both mappings. Only the owner can reset the device. */
static inline enum a610_result a610_wait(struct a610_queue *q, unsigned polls)
{
    if (!q || !q->pending || !polls) return A610_INVALID;
    if (q->stopped) return A610_LOST;
    while (polls--) {
        if (!a610_bound(q) || q->regs[A610_WPTR] != q->expected ||
            q->regs[A610_RPTR] >= A610_WORDS || q->regs[A610_IRQ]) {
            q->stopped = true;
            return A610_LOST;
        }
        if (q->regs[A610_RPTR] == q->expected && q->scratch[16] == q->pending) {
            a610_barrier(false);
            q->last = q->pending;
            q->pending = 0;
            return A610_OK;
        }
    }
    q->stopped = true;
    return A610_TIMEOUT;
}
#endif
