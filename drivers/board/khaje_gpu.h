/* Exact match for the saved Khaje GPU node. Data only, no register access. */
#ifndef DARWIN_KHAJE_GPU_H
#define DARWIN_KHAJE_GPU_H
struct khaje_gpu_profile {
    unsigned chip, gpu, gpu_bytes, smmu, smmu_bytes, spi, sid, mask, skip_init, gmu_clock;
};

static inline int khaje_matches(const struct khaje_gpu_profile *p)
{
    return p && p->chip == 0x06010001 && p->gpu == 0x05900000 && p->gpu_bytes == 0x90000 &&
           p->smmu == 0x059a0000 && p->smmu_bytes == 0x10000 && p->spi == 177 &&
           p->sid == 0 && p->mask == 1 && p->skip_init == 1 && p->gmu_clock == 4;
}
#endif
