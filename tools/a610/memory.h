#include "ring.h"
enum { PAGE_BYTES=4096, FRAMES=4, TABLE=8, READ=1,WRITE=2,RW=3 };
enum { UNMAPPED=10, DENIED, ALIGNMENT, BOUNDS, OVERLAP, NO_SPACE };
#define PA0 0x10000000ULL
typedef unsigned long long Addr;
typedef unsigned char Byte;
typedef struct { Addr va,pa; unsigned rights,pins,state,epoch; Addr generation,seq; } Entry;
enum { DRAINING=1,QUARANTINED, NEED_TLBI=37, WRONG_GENERATION };
typedef struct { Addr va,pa,generation; unsigned rights; } Translation;
enum { CLEAN,INVALIDATE,DIRTY=35,STALE_CPU };
enum { LINE=64,CACHED=1,MODIFIED,OUTDATED };
typedef struct {
    Byte shadow[FRAMES*PAGE_BYTES],state[FRAMES*PAGE_BYTES/LINE];
    unsigned before;
    Byte data[FRAMES*PAGE_BYTES];
    unsigned after;
    Translation tlb[2][4];
} Backing;
typedef struct {
    Backing local,*pool;
    unsigned asid;
    Entry table[TABLE];
    Addr next_gen,next_seq;
    unsigned hits,misses;
    Addr fault;
    unsigned fault_kind,faults;
} Memory;
static Backing *ram(Memory *m) { return m->pool?m->pool:&m->local; }
static Translation *slot_for(Memory *m,unsigned asid,Addr va) {
    /* Two disjoint banks: same set index for matching IOVAs, even when
     * both threads miss at once. ASID 0 is reserved for standalone tests. */
    return &ram(m)->tlb[asid==2][(va/PAGE_BYTES)%4];
}
static int permitted_pa(Memory *m,Addr pa,unsigned n) {
    if(!m->pool) return m->asid==0;
    if(m->asid!=1 && m->asid!=2) return 0;
    Addr start=PA0+(m->asid-1)*2*PAGE_BYTES;
    return pa>=start && n<=2*PAGE_BYTES && pa-start<=2*PAGE_BYTES-n;
}
static void clear_bytes(void *p,unsigned size) {
    volatile Byte *q=p;
    while(size--) *q++=0;
}
static Entry *lookup_page(Memory *m,Addr v) {
    v&=~(Addr)(PAGE_BYTES-1);
    for(unsigned i=0;i<TABLE;i++)
        if(m->table[i].rights && m->table[i].va==v) return &m->table[i];
    return 0;
}
static int map_pages(Memory *m,Addr v,Addr p,unsigned size,unsigned rights) {
    if(!size || !rights || rights>RW) return INVALID;
    if((v|p|size)&(PAGE_BYTES-1)) return ALIGNMENT;
    if(!valid_iova(v,size) || p<PA0 || p-PA0>=sizeof(ram(m)->data) ||
       size>sizeof(ram(m)->data)-(p-PA0)) return BOUNDS;
    if(!permitted_pa(m,p,size)) return DENIED;
    if(m->next_gen>~0ULL-size/PAGE_BYTES) return NO_SPACE;
    for(unsigned i=0;i<TABLE;i++) {
        Entry *e=&m->table[i];
        if(!e->rights || (!e->pins && !e->state)) continue;
        if((e->va>=v && e->va-v<size) || (e->pa>=p && e->pa-p<size)) return BUSY;
    }
    unsigned free=0;
    for(unsigned i=0;i<TABLE;i++) free+=!m->table[i].rights;
    if(size/PAGE_BYTES>free) return NO_SPACE;
    for(unsigned i=0;i<size;i+=PAGE_BYTES)
        if(lookup_page(m,v+i)) return OVERLAP;
    for(unsigned i=0;i<TABLE && size;i++) if(!m->table[i].rights) {
        m->table[i]=(Entry){.va=v,.pa=p,.rights=rights,.generation=++m->next_gen};
        v+=PAGE_BYTES; p+=PAGE_BYTES; size-=PAGE_BYTES;
    }
    return OK;
}
static void invalidate_va(Memory *m,Addr v) {
    Translation *t=slot_for(m,m->asid,v);
    if(t->va==v) t->rights=0;
}
static int translate(Memory *m,Addr v,Translation **out) {
    Addr va=v&~(Addr)(PAGE_BYTES-1);
    Translation *t=slot_for(m,m->asid,va);
    Entry *e=lookup_page(m,va);
    /* A real stale translation can return old data. Check against the PTE as
     * a simulator invariant, so the stale-write test cannot change either PA. */
    if(e && !permitted_pa(m,e->pa,PAGE_BYTES)) return DENIED;
    if(e && e->state==QUARANTINED) return NEED_TLBI;
    if(t->rights && t->va==va) {
        if(!e || e->generation!=t->generation || e->pa!=t->pa || e->rights!=t->rights)
            return NEED_TLBI;
        m->hits++;
    } else {
        if(!e) return UNMAPPED;
        t->va=va; t->pa=e->pa; t->rights=e->rights; t->generation=e->generation;
        m->misses++;
    }
    *out=t;
    return OK;
}
/* Model one page per release request. Draining mappings still serve jobs
 * already pinned. Quarantined mappings reserve VA and PA until sync. */
static int defer_page(Memory *m,Addr va,Addr generation) {
    if(va&(PAGE_BYTES-1)) return ALIGNMENT;
    Entry *e=lookup_page(m,va);
    if(!e) return UNMAPPED;
    if(e->generation!=generation) return WRONG_GENERATION;
    if(e->state) return DUPLICATE;
    unsigned first=(e->pa-PA0)/LINE;
    for(unsigned i=first;i<first+PAGE_BYTES/LINE;i++)
        if(ram(m)->state[i]==MODIFIED) return DIRTY;
    e->state=e->pins?DRAINING:QUARANTINED;
    return OK;
}
static int release_page(Memory *m,Addr va,Addr generation) {
    if(va&(PAGE_BYTES-1)) return ALIGNMENT;
    Entry *e=lookup_page(m,va);
    if(!e) return UNMAPPED;
    if(e->generation!=generation) return WRONG_GENERATION;
    if(e->state!=QUARANTINED || e->pins) return BUSY;
    invalidate_va(m,va);
    unsigned first=(e->pa-PA0)/LINE;
    for(unsigned i=first;i<first+PAGE_BYTES/LINE;i++) ram(m)->state[i]=0;
    e->rights=0;
    return OK;
}
/* The original single-address-space tests use synchronous invalidation. */
static int tlbi_complete(Memory *m,Addr v,Addr gen) {
    if(m->asid) return NEED_TLBI;
    return release_page(m,v,gen);
}
static int unmap_page(Memory *m,Addr v) {
    if(m->asid) return NEED_TLBI;
    if(v&(PAGE_BYTES-1)) return ALIGNMENT;
    Entry *e=lookup_page(m,v);
    if(!e) return UNMAPPED;
    if(e->pins || e->state) return BUSY;
    int rc=defer_page(m,v,e->generation);
    return rc?rc:tlbi_complete(m,v,e->generation);
}
static int fault(Memory *m,Addr va,unsigned reason) {
    m->fault=va;
    m->fault_kind=reason;
    m->faults++;
    return reason;
}
/* Physical line tags are implicit: one CPU shadow per simulated PA line.
 * The device sees backing RAM. A stale CPU read intentionally returns the
 * old value. Conflicting writes fail without dropping dirty data. */

static int cpu_word(Memory *m,Addr pa,unsigned *word,unsigned mode) {
    if(pa<PA0 || pa-PA0>=sizeof(ram(m)->data)) return BOUNDS;
    if(pa&3) return ALIGNMENT;
    if(!permitted_pa(m,pa,4)) return DENIED;
    if(mode!=READ && mode!=WRITE) return INVALID;
    if(mode==WRITE) for(unsigned i=0;i<TABLE;i++) {
        Entry *e=&m->table[i];
        if(e->rights && (e->pins || e->state) && pa>=e->pa && pa-e->pa<PAGE_BYTES) return BUSY;
    }
    unsigned pos=pa-PA0,line=pos/LINE,start=line*LINE;
    if(!ram(m)->state[line]) {
        for(unsigned i=start;i<start+LINE;i++) ram(m)->shadow[i]=ram(m)->data[i];
        ram(m)->state[line]=CACHED;
    }
    if(mode==WRITE && ram(m)->state[line]==OUTDATED) return STALE_CPU;
    for(unsigned i=0;i<4;i++) {
        if(mode==READ) ((Byte*)word)[i]=ram(m)->shadow[pos+i];
        else ram(m)->shadow[pos+i]=((Byte*)word)[i];
    }
    if(mode==WRITE) ram(m)->state[line]=MODIFIED;
    return OK;
}
static int cpu_sync(Memory *m,Addr pa,unsigned action) {
    if(pa<PA0 || pa-PA0>=sizeof(ram(m)->data)) return BOUNDS;
    if(!permitted_pa(m,pa,1)) return DENIED;
    unsigned line=(pa-PA0)/LINE;
    if(action==CLEAN) {
        if(ram(m)->state[line]==MODIFIED) {
            for(unsigned i=line*LINE;i<(line+1)*LINE;i++) ram(m)->data[i]=ram(m)->shadow[i];
            ram(m)->state[line]=CACHED;
        }
    } else if(action==INVALIDATE) {
        if(ram(m)->state[line]==MODIFIED) return DIRTY;
        ram(m)->state[line]=0;
    } else return INVALID;
    return OK;
}
/* Validate every page before copying a single byte. All mappings are in a
 * private byte array, never host pointers or actual physical addresses. */
static int access_bytes(Memory *m,Addr v,Byte *buf,unsigned n,unsigned mode) {
    if(!n || (mode!=READ && mode!=WRITE)) return INVALID;
    if(v>=1ULL<<32 || n>(1ULL<<32)-v) return fault(m,v,BOUNDS);
    for(unsigned pass=0;pass<2;pass++) {
        for(unsigned i=0;i<n;) {
            unsigned offset=(v+i)&(PAGE_BYTES-1), len=PAGE_BYTES-offset;
            if(len>n-i) len=n-i;
            Translation *e;
            int rc=translate(m,v+i,&e);
            if(rc) return fault(m,v+i,rc);
            if(!(e->rights&mode)) return fault(m,v+i,DENIED);
            if(mode==WRITE) {
                unsigned pos=(unsigned)(e->pa-PA0)+offset;
                for(unsigned line=pos/LINE;line<=(pos+len-1)/LINE;line++) {
                    if(ram(m)->state[line]==MODIFIED) return fault(m,v+i,DIRTY);
                    if(pass && ram(m)->state[line]==CACHED) ram(m)->state[line]=OUTDATED;
                }
            }
            if(pass) {
                Byte *p=ram(m)->data+(e->pa-PA0)+offset;
                for(unsigned j=0;j<len;j++) {
                    if(mode==WRITE) p[j]=buf[i+j]; else buf[i+j]=p[j];
                }
            }
            i+=len;
        }
    }
    return OK;
}
