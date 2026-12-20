/* Private, pinned kernel buffers only. Parse the split Qualcomm MDT
 * layout with a packed hash segment. Neither parsing nor staging conveys
 * permission to execute. The platform must authenticate the final buffers. */
#ifndef SAPPHIRE_UCODE_H
#define SAPPHIRE_UCODE_H
enum { A610_PHDRS=8, A610_SQE_MAX=256*1024, A610_ZAP_MAX=1024*1024 };
struct a610_blob { const uint8_t *ptr; unsigned bytes; };
struct a610_images {
    struct a610_blob sqe, mdt, part[A610_PHDRS]; /* part[i] is .bNN at phdr i */
};
struct a610_target {
    uint8_t *sqe;
    unsigned sqe_bytes;
    uint8_t *zap;
    unsigned zap_bytes, zap_pa;
};
struct a610_info { unsigned version, words, loads; };

static inline unsigned a610_le32(const uint8_t *p)
{
    return (unsigned)p[0] | (unsigned)p[1]<<8 | (unsigned)p[2]<<16 | (unsigned)p[3]<<24;
}
static inline bool a610_separate(uintptr_t a, unsigned n, uintptr_t b, unsigned m)
{
    if (!a || !b || !n || !m || a>~(uintptr_t)0-n || b>~(uintptr_t)0-m) return false;
    return a<b ? b-a>=n : a-b>=m;
}
static inline bool a610_fw_source(struct a610_blob b, const struct a610_target *t)
{
    return a610_separate((uintptr_t)b.ptr,b.bytes,(uintptr_t)t->sqe,t->sqe_bytes) &&
        a610_separate((uintptr_t)b.ptr,b.bytes,(uintptr_t)t->zap,t->zap_bytes);
}
static inline bool a610_stage_fw(const struct a610_images *f,
    const struct a610_target *t, struct a610_info *out)
{
    if (!f || !t || !out || t->sqe_bytes>A610_SQE_MAX || t->zap_bytes>A610_ZAP_MAX ||
        !t->zap_pa || (t->sqe_bytes|t->zap_bytes|t->zap_pa)&4095 ||
        t->zap_pa>~0u-(t->zap_bytes-1) ||
        !a610_separate((uintptr_t)t->sqe,t->sqe_bytes,(uintptr_t)t->zap,t->zap_bytes) ||
        f->sqe.bytes<16 || (f->sqe.bytes&3) || f->sqe.bytes-4>t->sqe_bytes ||
        f->mdt.bytes<52 || f->mdt.bytes>A610_ZAP_MAX ||
        !a610_fw_source(f->sqe,t) || !a610_fw_source(f->mdt,t)) return false;

    const uint8_t *m=f->mdt.ptr;
    unsigned count=a610_le32(m+44)&65535;
    if (a610_le32(m)!=0x464c457f || m[4]!=1 || m[5]!=1 || m[6]!=1 ||
        a610_le32(m+28)!=52 || a610_le32(m+40)!=(52u|(32u<<16)) ||
        count<3 || count>A610_PHDRS || 52+32*count>f->mdt.bytes) return false;
    unsigned header=a610_le32(m+52+16), hash=0, low=~0u, loads=0, reloc=0;
    if (a610_le32(m+52)==1 || header<52+32*count || header>=f->mdt.bytes) return false;
    struct { unsigned pa, mem, part; } seg[A610_PHDRS];
    for (unsigned i=1; i<count; ++i) {
        const uint8_t *p=m+52+i*32;
        unsigned file=a610_le32(p+16), mem=a610_le32(p+20), flags=a610_le32(p+24);
        if ((flags&(7u<<24))==(2u<<24)) {
            if (hash || !file || file!=f->mdt.bytes-header || f->part[i].bytes) return false;
            hash=file;
            continue;
        }
        unsigned pa=a610_le32(p+12);
        if (a610_le32(p)!=1 || !mem || file>mem || pa>~0u-(mem-1) ||
            f->part[i].bytes!=file || (file && !a610_fw_source(f->part[i],t))) return false;
        for (unsigned j=0; j<loads; ++j)
            if (!a610_separate(pa,mem,seg[j].pa,seg[j].mem)) return false;
        if (loads && reloc!=(flags&(1u<<27))) return false;
        reloc=flags&(1u<<27);
        if (pa<low) low=pa;
        seg[loads].pa=pa; seg[loads].mem=mem; seg[loads++].part=i;
    }
    if (!hash || !loads || (low&4095) || (!reloc && low!=t->zap_pa)) return false;
    for (unsigned j=0; j<loads; ++j)
        if (seg[j].mem>t->zap_bytes || seg[j].pa-low>t->zap_bytes-seg[j].mem) return false;

    /* KGSL drops the initial size word and decodes extended versions
     * using the fourth word. Preserve the exact SQE length separately. */
    unsigned version=a610_le32(f->sqe.ptr+4);
    if ((version&15)==10)
        version=(version&~4095u)|((a610_le32(f->sqe.ptr+12)>>12)&4095);
    __builtin_memset(t->sqe,0,t->sqe_bytes);
    __builtin_memcpy(t->sqe,f->sqe.ptr+4,f->sqe.bytes-4);
    __builtin_memset(t->zap,0,t->zap_bytes);
    for (unsigned j=0; j<loads; ++j) {
        struct a610_blob part=f->part[seg[j].part];
        if (part.bytes) __builtin_memcpy(t->zap+(seg[j].pa-low),part.ptr,part.bytes);
    }
    *out=(struct a610_info){version,(f->sqe.bytes-4)/4,loads};
    return true;
}
#endif
