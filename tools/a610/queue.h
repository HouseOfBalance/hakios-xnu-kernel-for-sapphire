/* Six words per batch: a tagged type-7 NOP followed by CP_MEM_WRITE.
 * No command memory or register is shared with any hardware. */
#include "gpu_evidence.h"
enum { OFF=20,FULL,EMPTY,STALLED,TIMEOUT,STALE,BAD_PACKET,EXHAUSTED };
enum { PENDING=40,SIGNALED,FAULTED,CANCELED,TIMED_OUT,EXPIRED };
enum { BATCH=6,HISTORY=64,WATCHDOG=4 };
typedef struct { Addr id,va,generation; unsigned state; } Fence;
typedef struct {
    Power power;
    Memory mem;
    Ring ring;
    Fence history[HISTORY];
    Addr issued,retired;
    Proof *proofs;
    unsigned *executions; /* optional, one 16-ID row per client */
    unsigned lock,epoch,hung,stalls,wraps;
} Device;
static void acquire(Device *d) {
    while(__atomic_exchange_n(&d->lock,1,__ATOMIC_ACQUIRE))
        while(__atomic_load_n(&d->lock,__ATOMIC_RELAXED)) {}
}
static void release(Device *d) { __atomic_store_n(&d->lock,0,__ATOMIC_RELEASE); }
static unsigned write_header(void) {
    /* CP_MEM_WRITE (0x3d) and CP_NOP (0x10) both have odd parity. */
    return header(3)^((0x3du^0x10u)<<16);
}
static int status(Device *d,Addr id) {
    acquire(d);
    Fence f=d->history[id%HISTORY];
    release(d);
    return id && id==f.id?f.state:EXPIRED;
}
static int submit_checked(Device *d,Addr va,unsigned value,Addr generation,Addr *f) {
    if(va&3) return ALIGNMENT;
    acquire(d);
    Ring *q=&d->ring;
    int rc=OK;
    Entry *e=lookup_page(&d->mem,va);
    if(generation && (!e || e->generation!=generation)) rc=WRONG_GENERATION;
    else if(e && e->state) rc=BUSY;
    else if(d->power.clocks!=ALL_CLOCKS || d->power.rails!=(CX|GX)) rc=OFF;
    else if(((q->read-q->write-1)&MASK)<BATCH) rc=FULL;
    else if(d->issued==~0ULL) rc=EXHAUSTED;
    else {
        unsigned pos=q->write;
        Addr id=++d->issued;
        unsigned packet[BATCH]={header(1),(unsigned)id,write_header(),(unsigned)va,(unsigned)(va>>32),value};
        for(unsigned j=0;j<BATCH;j++) q->words[(pos+j)&MASK]=packet[j];
        Fence *job=&d->history[id%HISTORY];
        job->id=id; job->state=PENDING; job->va=va;
        job->generation=e?e->generation:0;
        if(e) e->pins++;
        d->power.busy=1;
        q->write=(pos+BATCH)&MASK;
        d->wraps+=q->write<pos;
        *f=id;
    }
    release(d);
    return rc;
}
/* Raw test submissions may deliberately target unmapped pages for fault
 * injection. Reusing clients must supply the generation from allocation. */
static int submit(Device *d,Addr va,unsigned value,Addr *f) {
    return submit_checked(d,va,value,0,f);
}
static void retire_one(Device *d,unsigned state) {
    Fence *job=&d->history[(d->retired+1)%HISTORY];
    Entry *e=lookup_page(&d->mem,job->va);
    if(job->generation) {
        if(!e || e->generation!=job->generation || !e->pins) __builtin_trap();
        if(!--e->pins && e->state==DRAINING) e->state=QUARANTINED;
    }
    job->state=state;
    d->retired++;
}
/* Locked recovery. Keep the SMMU table and monotonic fence sequence, invalidate
 * the old interrupt generation and cancel every younger queued fence. */
static void recover(Device *d,unsigned state) {
    while(d->retired<d->issued) {
        retire_one(d,state);
        state=CANCELED;
    }
    d->ring.read=d->ring.write=0;
    d->stalls=d->hung=d->power.busy=0;
    d->epoch++;
}
static int execute(Device *d) {
    Ring *q=&d->ring;
    unsigned p[BATCH];
    for(unsigned i=0;i<BATCH;i++) p[i]=q->words[(q->read+i)&MASK];
    if(((q->write-q->read)&MASK)<BATCH || p[0]!=header(1) ||
        p[1]!=(unsigned)(d->retired+1) || p[2]!=write_header() || (p[3]&3)) return BAD_PACKET;
    Addr va=p[3]|((Addr)p[4]<<32);
    Fence *job=&d->history[(d->retired+1)%HISTORY];
    Entry *e=lookup_page(&d->mem,va);
    if(va!=job->va || (e?e->generation:0)!=job->generation) return BAD_PACKET;
    if(d->executions && (!job->id || job->id>16)) return BAD_PACKET;
    /* Mark STARTED before touching backing memory. An interrupted store
     * must never leave an apparently untouched queue entry. */
    if(d->proofs && (!job->id || job->id>2 || !begin_write(d->proofs+job->id-1))) return BAD_PACKET;
    int rc=access_bytes(&d->mem,va,(Byte*)&p[5],4,WRITE);
    /* Observe completed PM4 writes independently of replies and journal RPCs. */
    if(!rc && d->executions)
        __atomic_fetch_add(d->executions+job->id-1,1,__ATOMIC_RELEASE);
    return rc;
}
/* Each matching service event is one virtual tick. Activity on the producer
 * side cannot extend the watchdog deadline for a stalled consumer. */
static int service_locked(Device *d,unsigned epoch) {
    int rc;
    if(d->epoch!=epoch) rc=STALE;
    else if(!d->power.busy) rc=EMPTY;
    else if(d->hung) {
        if(++d->stalls<WATCHDOG) rc=STALLED;
        else { recover(d,TIMED_OUT); rc=TIMEOUT; }
    } else {
        rc=execute(d);
        if(rc) recover(d,FAULTED);
        else {
            d->stalls=0;
            d->ring.read=(d->ring.read+BATCH)&MASK;
            retire_one(d,SIGNALED);
            d->power.busy=d->retired!=d->issued;
        }
    }
    return rc;
}
/* A local poll samples the current head. Delayed interrupts always carry the
 * full token and must go through deliver(), never through this poll path. */
static int tick(Device *d,unsigned epoch) {
    acquire(d);
    int rc=service_locked(d,epoch);
    release(d);
    return rc;
}
typedef struct { Addr id,generation; unsigned epoch,asid; } Event;
static Event capture_event(Device *d) {
    acquire(d);
    Event ev={0,0,d->epoch,d->mem.asid};
    if(d->power.busy) {
        Fence *job=&d->history[(d->retired+1)%HISTORY];
        ev.id=job->id;
        ev.generation=job->generation;
    }
    release(d);
    return ev;
}
static int deliver(Device *d,Event ev) {
    acquire(d);
    Fence *job=&d->history[(d->retired+1)%HISTORY];
    int rc=STALE;
    if(ev.asid==d->mem.asid && d->power.busy && d->epoch==ev.epoch && job->id==ev.id &&
       job->generation==ev.generation && job->state==PENDING)
        rc=service_locked(d,ev.epoch);
    release(d);
    return rc;
}
typedef struct { Addr va,gen,seq; unsigned asid,epoch; } Ack;
/* Simulated TLBI request/ack transport. No event can skip the queue's
 * generation or release a live page. A reset permits reissue in a new epoch. */
static int issue(Device *d,Addr va,Addr gen,Ack *out) {
    acquire(d);
    Memory *m=&d->mem;
    Entry *e=lookup_page(m,va);
    int rc=OK;
    if(!m->asid || !e || e->va!=va || e->generation!=gen) rc=STALE;
    else if(e->pins || e->state!=QUARANTINED) rc=BUSY;
    else if(e->seq && e->epoch==d->epoch) rc=DUPLICATE;
    else if(m->next_seq==~0ULL) rc=EXHAUSTED;
    else {
        e->seq=++m->next_seq;
        e->epoch=d->epoch;
        *out=(Ack){va,gen,e->seq,m->asid,d->epoch};
    }
    release(d);
    return rc;
}
static int acknowledge(Device *d,Ack a) {
    acquire(d);
    Memory *m=&d->mem;
    Entry *e=lookup_page(m,a.va);
    int rc=STALE;
    if(e && a.asid && a.asid==m->asid && a.epoch==d->epoch && a.epoch==e->epoch &&
        a.seq && a.seq==e->seq && a.va==e->va && a.gen==e->generation)
        rc=release_page(m,a.va,a.gen);
    release(d);
    return rc;
}
