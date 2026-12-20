/* Offline PM4 model, no device pointers, no MMIO. One empty word
 * distinguishes a full ring. Counts and indices are in 32-bit words. */
enum { WORDS=32, MASK=WORDS-1 };
typedef struct { unsigned read,write,words[WORDS]; } Ring;
static inline int valid_iova(unsigned long long base,unsigned long long len) {
    const unsigned long long limit=1ULL<<32;
    return base && len && !((base|len)&4095) && base<limit && len<=limit-base;
}
static inline unsigned header(unsigned n) {
    /* CP_NOP (0x10) already has odd parity. Count bit 15 gives odd parity. */
    unsigned parity=1;
    for(unsigned b=n;b;b>>=1) parity^=b&1;
    return 0x70100000u|(parity<<15)|n;
}
static inline int push(Ring *q,unsigned n,unsigned tag) {
    unsigned free_words=(q->read-q->write-1)&MASK;
    if(!n || n>=free_words) return 0;
    unsigned pos=q->write;
    q->words[pos]=header(n);
    for(unsigned i=1;i<=n;i++) q->words[(pos+i)&MASK]=tag;
    q->write=(pos+n+1)&MASK;
    return 1;
}
static inline int consume(Ring *q,unsigned tag) {
    unsigned avail=(q->write-q->read)&MASK;
    if(!avail) return 0;
    unsigned h=q->words[q->read],n=h&0x3fff;
    if(!n || n>=avail || header(n)!=h) return -1;
    for(unsigned i=1;i<=n;i++)
        if(q->words[(q->read+i)&MASK]!=tag) return -1;
    q->read=(q->read+n+1)&MASK;
    return 1;
}
