/* Read-only Khaje dependency sample. Sources: Xiaomi gcc-khaje.c and
 * pinctrl-khaje.c (345999da). No I2C transfer, GPIO ack, clock vote,
 * GPUCC, CP or SMMU access. A snapshot never grants a hardware lease. */
#ifndef SAPPHIRE_OBSERVE_H
#define SAPPHIRE_OBSERVE_H
struct sapphire_ro {
    uintptr_t (*map)(unsigned);
    void (*unmap)(uintptr_t);
    unsigned (*load)(uintptr_t);
};
enum { SAPPHIRE_SAMPLES=14 };
static inline bool sapphire_observe(const struct sapphire_ro *io, unsigned *out)
{
    /* QUP master/slave/SE2, GPU BIMC/MEMNOC/SNOC, SDA/SCL CFG,
     * IRQ, RESET and AVDD CFG + IN_OUT in their respective TLMM tiles. */
    static const unsigned regs[SAPPHIRE_SAMPLES]={
        0x141f004,0x141f008,0x141f3a4,0x1471154,0x143600c,0x1436018,
        0x506000,0x507000,0x550000,0x550004,0x556000,0x556004,0xd24000,0xd24004
    };
    if (!io || !io->map || !io->unmap || !io->load || !out) return false;
    unsigned sample[SAPPHIRE_SAMPLES];
    for (unsigned i=0; i<SAPPHIRE_SAMPLES;) {
        unsigned page=regs[i]&~0x3fffu;
        uintptr_t va=io->map(page);
        if (!va) return false;
        if (va&0x3fff) {
            io->unmap(va);
            return false;
        }
        do {
            unsigned value=io->load(va+(regs[i]-page));
            if (value==~0u) {
                io->unmap(va);
                return false;
            }
            sample[i++]=value;
        } while (i<SAPPHIRE_SAMPLES && (regs[i]&~0x3fffu)==page);
        io->unmap(va);
    }
    for (unsigned i=0;i<SAPPHIRE_SAMPLES;i++) out[i]=sample[i];
    return true;
}
#endif
