/* RAM-backed CP oracle for the kernel and native tests only. Decode the
 * captured dwords independently of the packet builder. */
#include "sapphire_gpu.h"

static bool a610_consume(struct a610_queue *q)
{
    unsigned r = q->regs[0x806];
    if (r == 8184 && q->ring[r] == 0x70100007) r = 0;
    if (r > 8192 - 25 || q->regs[0x807] != (r + 25) % 8192) return false;
    volatile uint32_t *p = q->ring + r;
    if (p[0] != 0x703d8012 || p[1] != 0x210000 || p[2] ||
        p[19] != 0x70928000 || p[20] != 0x703d8003 || p[21] != 0x210040 ||
        p[22] || !p[23] || p[23] != q->pending || p[24] != 0x70928000) return false;
    for (unsigned i = 0; i < 16; i++) q->scratch[i] = p[i+3];
    q->scratch[16] = p[23];
    q->regs[0x806] = q->regs[0x807];
    return true;
}

static int sapphire_gpu_run(const struct khaje_gpu_profile *profile, unsigned *pixels)
{
    static volatile uint32_t regs[0x822], ring[8192], scratch[1024];
    struct a610_queue q;
    uint32_t src[16];
    for (unsigned i = 0; i < 16; i++) src[i] = 0xff20d000u + i*13;
    regs[0x800] = 0x200000;
    regs[0x802] = 0x0800020c;
    regs[0x821] = 0;
    regs[0x806] = regs[0x807] = 8184;
    struct khaje_gpu_profile wrong = *profile;
    wrong.chip = 0x06060001;
#define ATTACH(P,L,V) a610_attach(&q,P,L,regs,sizeof(regs),ring,sizeof(ring),0x200000,scratch,sizeof(scratch),V)
#define REQUIRE_GPU(e) do { if (!(e)) return __LINE__; } while (0)
    REQUIRE_GPU(ATTACH(&wrong, true, 0x210000) == A610_INVALID);
    REQUIRE_GPU(ATTACH(profile, false, 0x210000) == A610_INVALID);
    REQUIRE_GPU(ATTACH(profile, true, 0x201000) == A610_INVALID);
    REQUIRE_GPU(ATTACH(profile, true, 0x210001) == A610_INVALID);
    regs[0x210] = 2;
    REQUIRE_GPU(ATTACH(profile, true, 0x210000) == A610_BUSY);
    regs[0x210] = 0;
    REQUIRE_GPU(ATTACH(profile, true, 0x210000) == A610_OK);
    REQUIRE_GPU(a610_submit(&q, src, 17, 1) == A610_INVALID && regs[0x807] == 8184);
    REQUIRE_GPU(a610_submit(&q, src, 16, 1) == A610_OK);
    REQUIRE_GPU(a610_submit(&q, src, 16, 2) == A610_BUSY);
    REQUIRE_GPU(regs[0x807] == 25 && !scratch[16]);
    REQUIRE_GPU(a610_consume(&q) && a610_wait(&q, 10) == A610_OK);
    REQUIRE_GPU(a610_submit(&q, src, 16, 1) == A610_INVALID);
    REQUIRE_GPU(a610_submit(&q, src, 16, 2) == A610_OK);
    REQUIRE_GPU(a610_consume(&q) && a610_wait(&q, 1) == A610_OK && q.last == 2);
    for (unsigned i = 0; i < 16; ++i) {
        pixels[i] = scratch[i];
        REQUIRE_GPU(pixels[i] == src[i]);
    }
    REQUIRE_GPU(a610_submit(&q, src, 16, 3) == A610_OK);
    regs[0x806] = regs[0x807];
    scratch[16] = 2;
    REQUIRE_GPU(a610_wait(&q, 8) == A610_TIMEOUT);
    REQUIRE_GPU(a610_submit(&q, src, 16, 4) == A610_LOST);
    /* Independent simulated hardware resets between failure probes. */
    REQUIRE_GPU(ATTACH(profile, true, 0x210000) == A610_OK);
    REQUIRE_GPU(a610_submit(&q, src, 16, 4) == A610_OK);
    regs[0x821] = 1;
    REQUIRE_GPU(a610_wait(&q, 8) == A610_LOST);
    regs[0x821] = 0;
    regs[0x806] = regs[0x807];
    REQUIRE_GPU(ATTACH(profile, true, 0x210000) == A610_OK);
    regs[0x800] += 32768;
    REQUIRE_GPU(a610_submit(&q, src, 16, 5) == A610_LOST);
#undef ATTACH
#undef REQUIRE_GPU
    return 0;
}

#ifndef KERNEL
static int sapphire_gpu_test(unsigned *pixels)
{
    const struct khaje_gpu_profile p = {0x06010001,0x5900000,0x90000,0x59a0000,0x10000,177,0,1,1,4};
    return sapphire_gpu_run(&p, pixels);
}
#endif
