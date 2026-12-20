#include "device_pair.h"
#ifndef QEMU_PROGRAM
#include "gpu_session.h"
#include "gpu_slots.h"
#include "gpu_ledger.h"
#include "gpu_receipts.h"
int test_proof(void) {
    Record original={.owner=1,.id=1,.era=1,.index=7,.argument=101,.state=SUBMITTED};
    Proof good;
    proof_queued(&good,1,1,1,7,101);
    Record r=original;
    CHECK(lose_worker(&r) && !lose_worker(&r) && r.state==UNCERTAIN);
    CHECK(permit(&r,2,7,101)==UNCERTAIN);
    CHECK(reconcile(&r,&good,0)==RETRY_ALLOWED);
    CHECK(permit(&r,1,7,101)==BAD_RETRY && permit(&r,2,7,102)==BAD_RETRY);
    CHECK(permit(&r,2,7,101)==0 && permit(&r,2,7,101)==SUBMITTED);
    CHECK(!commit_retry(&r,2,1,99) && commit_retry(&r,2,1,101));
    CHECK(permit(&r,2,7,101)==PROVEN);
    r=original; lose_worker(&r);
    CHECK(reconcile(&r,&good,1)==INDETERMINATE);
    CHECK(begin_write(&good));
    r=original; lose_worker(&r);
    CHECK(reconcile(&r,&good,0)==INDETERMINATE);
    proof_done(&good,1,101);
    r=original; lose_worker(&r);
    CHECK(reconcile(&r,&good,1)==PROVEN && r.value==101 && r.fence==1);
    CHECK(!begin_write(&good) && permit(&r,2,7,101)==PROVEN);
    for(unsigned n=0;n<10;n++) {
        Proof p=good;
        unsigned count=1;
        if(n==0) p.owner++;
        if(n==1) p.id++;
        if(n==2) p.era++;
        if(n==3) p.argument++;
        if(n==4) p.index++;
        if(n==5) p.fence++;
        if(n==6) p.value++;
        if(n==7) count=0;
        if(n==8) count=2;
        p.checksum=proof_sum(&p,p.phase);
        if(n==9) p.checksum^=1;
        r=original; lose_worker(&r);
        CHECK(reconcile(&r,&p,count)==INDETERMINATE && !r.fence);
        CHECK(reconcile(&r,&good,1)==INDETERMINATE && permit(&r,2,7,101)==INDETERMINATE);
    }
    r=original; lose_worker(&r);
    CHECK(reconcile(&r,0,0)==INDETERMINATE && permit(&r,2,7,101)==INDETERMINATE);
    return 0;
}
int test_receipts(void) {
    Ledger l={0};
    Receipt rec[16]={0},out={0};
    CHECK(!tx_update(&l,rec,RESERVE,1,1,5,42));
    CHECK(!tx_update(&l,rec,COMMIT,1,1,1,42));
    CHECK(!tx_update(&l,rec,RESERVE,1,2,6,43));
    lost_service(&l);
    CHECK(tx_query(&l,rec,1,2,2,2,1,&out)==NO_ACCESS && !out.fence);
    CHECK(tx_query(&l,rec,1,1,2,1,1,&out)==WRONG_EPOCH && !out.fence);
    CHECK(tx_query(&l,rec,1,1,2,2,3,&out)==BAD_ID && !out.fence);
    CHECK(tx_query(&l,rec,1,1,2,2,0,&out)==BAD_ID && !out.fence);
    CHECK(tx_query(&l,rec,1,1,2,2,2,&out)==WAS_CANCELED && !out.fence);
    CHECK(!tx_query(&l,rec,1,1,2,2,1,&out) && out.origin==1 && out.fence==1 && out.value==42);
    CHECK(tx_update(&l,rec,REISSUE,2,1,5,42)==ALREADY_DONE);
    CHECK(tx_update(&l,rec,REISSUE,1,2,6,43)==WRONG_EPOCH);
    CHECK(tx_update(&l,rec,REISSUE,2,2,6,44)==CHANGED && l.canceled==2);
    CHECK(!tx_update(&l,rec,REISSUE,2,2,6,43));
    CHECK(tx_update(&l,rec,REISSUE,2,2,6,43)==IN_FLIGHT);
    CHECK(!tx_update(&l,rec,COMMIT,2,2,2,43));
    CHECK(tx_update(&l,rec,REISSUE,2,2,6,43)==ALREADY_DONE);
    CHECK(!tx_query(&l,rec,1,1,2,2,2,&out) && out.origin==2 && out.fence==2 && out.value==43);
    CHECK(!start_pair());
    unsigned actual[16]={0},v,id;
    pair[0].executions=actual;
    CHECK(!enqueue_word(pair,0,42,&id) && id==1 && !actual[0]);
    CHECK(!read_fence(pair,0,1,&v) && v==42 && actual[0]==1);
    CHECK(read_fence(pair,0,1,&v)==STALE && actual[0]==1);
    CHECK(!enqueue_word(pair,0,43,&id) && id==2 && !actual[1]);
    Ack ack;
    CHECK(!disconnect_gpu(pair,&ack) && !free_gpu(pair,ack) && !actual[1]);
    return 0;
}

int test_ledger(void) {
    Ledger a={0},b={0};
    CHECK(admit(&a,0)==BAD_ID && admit(&a,17)==BAD_ID && admit(&a,2)==BAD_ID);
    CHECK(!note(&a,RESERVE,1) && !note(&b,RESERVE,1));
    CHECK(admit(&a,1)==IN_FLIGHT && note(&a,COMMIT,2)==BAD_ID);
    CHECK(!note(&a,COMMIT,1) && admit(&a,1)==ALREADY_DONE);
    CHECK(note(&a,COMMIT,1)==BAD_ID && !note(&a,RESERVE,2));
    CHECK(admit(&b,1)==IN_FLIGHT && admit(&b,2)==BAD_ID);
    lost_service(&a);
    lost_service(&b);
    CHECK(admit(&a,2)==WAS_CANCELED && admit(&b,1)==WAS_CANCELED);
    CHECK(admit(&a,1)==ALREADY_DONE && note(&a,COMMIT,2)==BAD_ID);
    CHECK(note(&a,RESERVE,1)==ALREADY_DONE && note(&a,RESERVE,2)==WAS_CANCELED);
    CHECK(!note(&a,RESERVE,3) && !note(&a,COMMIT,3));
    lost_service(&a);
    CHECK(a.committed==5 && a.canceled==2 && !a.pending);
    CHECK(!b.committed && b.canceled==1 && !b.pending);
    return 0;
}

int test_shared(void) {
    static Command ring[SLOTS];
    Snapshot saved;
    publish_slot(ring,1,3,17);
    CHECK(!snapshot(ring,0,sizeof(Command),1,&saved));
    CHECK(snapshot(ring,1,16,1,&saved)==BAD_DESC);
    CHECK(snapshot(ring,REGION,16,1,&saved)==BAD_DESC);
    CHECK(snapshot(ring,0,~0u,1,&saved)==BAD_DESC);
    CHECK(snapshot(ring,0xfffffff0u,16,1,&saved)==BAD_DESC);
    CHECK(snapshot(ring,0,0,1,&saved)==BAD_DESC);
    CHECK(snapshot(ring,0,16,2,&saved)==CHANGED);
    CHECK(!snapshot(ring,0,16,1,&saved));
    publish_slot(ring,1,3,18);
    CHECK(confirm(ring,0,16,1,&saved)==CHANGED && saved.value==17);
    publish_slot(ring,1,1024,19);
    CHECK(snapshot(ring,0,16,1,&saved)==BAD_WORD);
    publish_slot(ring+SLOTS-1,2,1023,0xf00d);
    CHECK(!snapshot(ring,REGION-16,16,2,&saved));
    CHECK(!confirm(ring,REGION-16,16,2,&saved));
    publish_slot(ring+SLOTS-1,2,1023,0xbad);
    CHECK(saved.value==0xf00d);
    return 0;
}

/* Reuse A only after its TLBI and leave B live. */
int test_restart(void) {
    CHECK(!start_pair());
    Device *a=pair,*b=pair+1;
    unsigned fa,fb,v;
    CHECK(!enqueue_word(a,0,0x6101,&fa) && !enqueue_word(b,0,0x6102,&fb));
    Event old=capture_event(a);
    Ack ack;
    CHECK(!disconnect_gpu(a,&ack) && status(a,fa)==CANCELED);
    CHECK(reopen_gpu(a)==BUSY);
    CHECK(!read_fence(b,0,fb,&v) && v==0x6102);
    CHECK(!free_gpu(a,ack) && !reopen_gpu(a));
    CHECK(a->epoch==2 && lookup_page(&a->mem,BASE)->generation==2);
    CHECK(!enqueue_word(a,0,0x6103,&fa) && fa==2);
    CHECK(acknowledge(a,ack)==STALE && deliver(a,old)==STALE);
    CHECK(read_fence(a,0,1,&v)==STALE && status(a,fa)==PENDING);
    CHECK(!read_fence(a,0,fa,&v) && v==0x6103);
    CHECK(!enqueue_word(b,1,0x6104,&fb) && !read_fence(b,1,fb,&v) && v==0x6104);
    CHECK(b->epoch==1 && !a->mem.faults && !b->mem.faults);
    CHECK(!disconnect_gpu(a,&ack) && ack.gen==2 && !free_gpu(a,ack));
    CHECK(!disconnect_gpu(b,&ack) && !free_gpu(b,ack));
    return 0;
}
/* Simulate both exits without any Mach calls. */
int test_disconnect(void) {
    for(unsigned crash=0;crash<2;crash++) {
        CHECK(!start_pair());
        Device *a=pair,*b=pair+1;
        unsigned fa=0,fb=0,v=0;
        CHECK(enqueue_word(a,1024,1,&fa)==BOUNDS && !a->issued);
        CHECK(!enqueue_word(a,0,0xa1,&fa) && !enqueue_word(b,0,0xb1,&fb));
        CHECK(fa==fb && fa==1);
        CHECK(enqueue_word(a,1,2,&fa)==BUSY && a->issued==1);
        CHECK(read_fence(b,0,fb+1,&v)==STALE && status(b,fb)==PENDING);
        CHECK(read_fence(b,1,fb,&v)==STALE && status(b,fb)==PENDING);
        Event old=capture_event(a);
        if(!crash) CHECK(!read_fence(a,0,fa,&v) && v==0xa1);
        Ack ack;
        CHECK(!disconnect_gpu(a,&ack));
        CHECK(status(a,fa)==(crash?CANCELED:SIGNALED));
        CHECK(acknowledge(b,ack)==STALE && deliver(b,old)==STALE);
        CHECK(!read_fence(b,0,fb,&v) && v==0xb1);
        CHECK(!free_gpu(a,ack) && free_gpu(a,ack)==STALE);
        CHECK(!enqueue_word(b,1023,0xb2,&fb) && !read_fence(b,1023,fb,&v) && v==0xb2);
        CHECK(b->epoch==1 && !b->mem.faults && !a->mem.faults);
        CHECK(!disconnect_gpu(b,&ack) && !free_gpu(b,ack));
        CHECK(!shared.data[0] && !shared.data[2*PAGE_BYTES] && !shared.data[3*PAGE_BYTES-4]);
    }
    return 0;
}
#endif
int test_asid(void) {
    CHECK(!start_pair());
    Device *a=&pair[0],*b=&pair[1];
    Memory *x=&a->mem,*y=&b->mem;
    unsigned av=0xa1,bv=0xb2,got=0;
    CHECK(!gpu_word(x,BASE,&av,WRITE));
    CHECK(!gpu_word(y,BASE,&bv,WRITE));
    CHECK(shared.data[0]==av && shared.data[2*PAGE_BYTES]==bv);
    /* Negative control: a lookup keyed by VA alone selects bank zero.
     * Observe only the scratch marker, never issue a cross-context write. */
    Translation *wrong=slot_for(y,0,BASE);
    CHECK(wrong->va==BASE && wrong->pa==PA0 && shared.data[wrong->pa-PA0]==av);
    CHECK(slot_for(y,y->asid,BASE)!=wrong);
    for(unsigned i=0;i<16;i++) {
        CHECK(!gpu_word(x,BASE,&got,READ) && got==av);
        CHECK(!gpu_word(y,BASE,&got,READ) && got==bv);
    }
    CHECK(x->misses==1 && y->misses==1);
    CHECK(map_pages(x,BASE+PAGE_BYTES,PA0+2*PAGE_BYTES,PAGE_BYTES,RW)==DENIED);
    CHECK(map_pages(x,BASE+PAGE_BYTES,PA0+PAGE_BYTES,2*PAGE_BYTES,RW)==DENIED);
    CHECK(cpu_word(y,PA0,&got,READ)==DENIED && cpu_sync(y,PA0,CLEAN)==DENIED);
    CHECK(!cpu_word(y,PA0+2*PAGE_BYTES,&got,READ) && got==bv);
    Addr first,second;
    CHECK(!submit(a,BASE,0xa3,&first) && !submit(b,BASE,0xb4,&second) && first==second);
    Event ea=capture_event(a),eb=capture_event(b);
    CHECK(ea.id==eb.id && ea.generation==eb.generation && ea.epoch==eb.epoch);
    CHECK(deliver(b,ea)==STALE && deliver(a,eb)==STALE);
    CHECK(!deliver(a,ea) && status(a,first)==SIGNALED && status(b,second)==PENDING);
    CHECK(shared.data[0]==0xa3 && shared.data[2*PAGE_BYTES]==bv);
    CHECK(!deliver(b,eb) && shared.data[2*PAGE_BYTES]==0xb4);
    CHECK(!cpu_word(y,PA0+2*PAGE_BYTES,&got,READ) && got==bv);
    CHECK(!cpu_sync(y,PA0+2*PAGE_BYTES,INVALIDATE));
    CHECK(!cpu_word(y,PA0+2*PAGE_BYTES,&got,READ) && got==0xb4);
    return 0;
}
int test_ack(void) {
    CHECK(!start_pair());
    Device *a=pair,*b=pair+1;
    Memory *x=&a->mem,*y=&b->mem;
    unsigned word=0x1234;
    CHECK(!gpu_word(x,BASE,&word,WRITE) && !gpu_word(y,BASE,&word,WRITE));
    CHECK(unmap_page(x,BASE)==NEED_TLBI);
    CHECK(!defer_page(x,BASE,1) && !defer_page(y,BASE,1));
    CHECK(tlbi_complete(x,BASE,1)==NEED_TLBI);
    Ack ax,by,dup;
    CHECK(!issue(a,BASE,1,&ax) && !issue(b,BASE,1,&by));
    CHECK(ax.seq==by.seq && ax.gen==by.gen && ax.asid!=by.asid);
    CHECK(issue(a,BASE,1,&dup)==DUPLICATE);
    CHECK(acknowledge(b,ax)==STALE && acknowledge(a,by)==STALE);
    CHECK(map_pages(x,BASE,PA0,PAGE_BYTES,RW)==BUSY && map_pages(y,BASE,PA0+2*PAGE_BYTES,PAGE_BYTES,RW)==BUSY);
    /* The newer request B finishes first. Keep A's TLB line resident. */
    CHECK(!acknowledge(b,by) && acknowledge(b,by)==STALE);
    CHECK(lookup_page(x,BASE) && !lookup_page(y,BASE));
    CHECK(slot_for(x,x->asid,BASE)->rights && !slot_for(y,y->asid,BASE)->rights);
    CHECK(map_pages(x,BASE,PA0,PAGE_BYTES,RW)==BUSY);
    CHECK(!map_pages(y,BASE,PA0+3*PAGE_BYTES,PAGE_BYTES,RW));
    CHECK(!defer_page(y,BASE,2) && !issue(b,BASE,2,&dup));
    CHECK(acknowledge(b,by)==STALE);
    Ack bad=dup; bad.gen=by.gen;
    CHECK(acknowledge(b,bad)==STALE);
    bad=dup; bad.seq=by.seq;
    CHECK(acknowledge(b,bad)==STALE);
    bad=dup; bad.va+=4;
    CHECK(acknowledge(b,bad)==STALE);
    CHECK(!acknowledge(a,ax) && acknowledge(a,ax)==STALE);
    CHECK(lookup_page(y,BASE) && !acknowledge(b,dup));
    CHECK(!map_pages(x,BASE,PA0,PAGE_BYTES,RW));
    Addr f;
    CHECK(!submit(a,BASE,22,&f) && !defer_page(x,BASE,2));
    CHECK(issue(a,BASE,2,&ax)==BUSY && !tick(a,1));
    CHECK(!issue(a,BASE,2,&ax));
    /* An unrelated fault changes only A's epoch. Reissue its pending TLBI
     * without changing the mapping generation; an old ack cannot free it. */
    CHECK(!submit(a,BASE+PAGE_BYTES,1,&f) && tick(a,1)==UNMAPPED);
    CHECK(acknowledge(a,ax)==STALE && lookup_page(x,BASE));
    CHECK(!issue(a,BASE,2,&dup) && dup.seq!=ax.seq);
    CHECK(acknowledge(a,ax)==STALE && !acknowledge(a,dup));
    return 0;
}

/* A runs with an outstanding fault/hang while B services four packets.
 * Leave B's next four fences pending across A's reset. A third thread
 * delivers invalidation acks after both sides have drained. */
enum { PAIR_ROUNDS=32, PEER_BATCH=12 };
static struct {
    unsigned started,mid,reset,requested[2],released;
    Ack ack[2];
    unsigned timeouts,faults,success[2],canceled,reverse;
} run;
static Addr frame(unsigned n,unsigned round) {
    return PA0+(2*n+((round-1)&1))*PAGE_BYTES;
}
int begin_pair(void) {
    clear_bytes(&run,sizeof(run));
    aborted=0;
    return start_pair();
}
int finish_pair(void) {
    Device *a=pair,*b=pair+1;
    CHECK(!aborted && run.released==PAIR_ROUNDS);
    CHECK(run.timeouts==16 && run.faults==16 && run.canceled==64);
    CHECK(run.success[0]==32 && run.success[1]==384 && run.reverse==16);
    CHECK(a->epoch==33 && b->epoch==1 && a->mem.faults==16 && b->mem.faults==0);
    CHECK(a->issued==128 && b->issued==384);
    for(unsigned n=0;n<2;n++) {
        Device *d=pair+n;
        CHECK(d->issued==d->retired && !d->power.busy && d->ring.read==d->ring.write);
        CHECK(d->mem.next_seq==PAIR_ROUNDS && d->mem.next_gen==PAIR_ROUNDS);
        CHECK(!lookup_page(&d->mem,BASE) && !slot_for(&d->mem,n+1,BASE)->rights);
        CHECK(!shutdown(&d->power));
    }
    CHECK(shared.before==0x610a && shared.after==0x610b);
    return 0;
}
static unsigned sample(unsigned n,unsigned r,unsigned j) {
    return (n?0xb0000000u:0xa0000000u)|(r<<8)|j;
}
static int prepare_context(unsigned n,unsigned r) {
    Memory *m=&pair[n].mem;
    Addr pa=frame(n,r);
    Entry *e=lookup_page(m,BASE);
    CHECK(e && e->generation==r && e->pa==pa && !e->pins && !e->state);
    for(unsigned j=0;j<PEER_BATCH;j++) {
        unsigned v=~sample(n,r,j);
        CHECK(!cpu_word(m,pa+4*j,&v,WRITE));
    }
    unsigned readback;
    CHECK(!cpu_sync(m,pa,CLEAN));
    CHECK(!gpu_word(m,BASE,&readback,READ) && readback==~sample(n,r,0));
    return 0;
}
static int reset_a(unsigned r) {
    Device *a=pair;
    Addr ids[3],revived;
    unsigned hang=r&1;
    a->hung=hang;
    /* In even rounds the head is a raw test packet with no valid PTE. */
    CHECK(!submit(a,hang?BASE:BASE+3*PAGE_BYTES,0xdead,&ids[0]));
    CHECK(!submit_checked(a,BASE+4,0xcafe,r,&ids[1]));
    CHECK(!submit_checked(a,BASE+8,0xfeed,r,&ids[2]));
    Event old=capture_event(a);
    if(hang) for(unsigned i=1;i<WATCHDOG;i++) CHECK(deliver(a,old)==STALLED);
    publish(&run.started,r);
    CHECK(until(&run.mid,r));
    /* B has four pending fences. Its actor cannot advance until reset. */
    Event peer=capture_event(pair+1);
    CHECK(peer.id==PEER_BATCH*(r-1)+5 && status(pair+1,peer.id)==PENDING);
    CHECK(deliver(pair+1,old)==STALE && deliver(a,peer)==STALE);
    CHECK(deliver(a,old)==(hang?TIMEOUT:UNMAPPED));
    CHECK(status(a,ids[0])==(hang?TIMED_OUT:FAULTED));
    if(hang) run.timeouts++; else run.faults++;
    for(unsigned i=1;i<3;i++) {
        CHECK(status(a,ids[i])==CANCELED);
        run.canceled++;
    }
    CHECK(a->epoch==r+1 && a->ring.read==0 && a->ring.write==0);
    CHECK(status(pair+1,peer.id)==PENDING && capture_event(pair+1).id==peer.id);
    publish(&run.reset,r);
    CHECK(!submit_checked(a,BASE,sample(0,r,0),r,&revived));
    CHECK(deliver(a,old)==STALE && status(a,revived)==PENDING);
    CHECK(deliver(a,capture_event(a))==OK && status(a,revived)==SIGNALED);
    run.success[0]++;
    return 0;
}
static int serve_b(unsigned r) {
    Device *b=pair+1;
    CHECK(until(&run.started,r));
    for(unsigned base=0;base<PEER_BATCH;base+=4) {
        Addr ids[4];
        for(unsigned j=0;j<4;j++) {
            CHECK(!submit_checked(b,BASE+4*(base+j),sample(1,r,base+j),r,&ids[j]));
            CHECK(ids[j]==PEER_BATCH*(r-1)+base+j+1);
        }
        Event saved=capture_event(b);
        if(base==4) {
            publish(&run.mid,r);
            CHECK(until(&run.reset,r));
        }
        for(unsigned j=0;j<4;j++) {
            CHECK(status(b,ids[j])==PENDING && b->epoch==1);
            CHECK(deliver(b,j?capture_event(b):saved)==OK);
            CHECK(status(b,ids[j])==SIGNALED);
            run.success[1]++;
        }
    }
    return 0;
}
static int check_and_request(unsigned n,unsigned r) {
    Device *d=pair+n;
    Memory *m=&d->mem;
    Addr pa=frame(n,r);
    CHECK(!cpu_sync(m,pa,INVALIDATE));
    for(unsigned j=0;j<PEER_BATCH;j++) {
        unsigned v,expected=sample(n,r,j);
        if(!n && j) expected=~expected; /* canceled writes cannot land */
        CHECK(!cpu_word(m,pa+4*j,&v,READ) && v==expected);
    }
    CHECK(!defer_page(m,BASE,r) && !issue(d,BASE,r,&run.ack[n]));
    publish(&run.requested[n],r);
    CHECK(until(&run.released,r));
    return 0;
}
static int ack_round(unsigned r,Ack previous[2]) {
    CHECK(until(run.requested,r) && until(run.requested+1,r));
    unsigned first=r&1;
    run.reverse+=first;
    for(unsigned i=0;i<2;i++) {
        unsigned n=first^i;
        Device *d=pair+n;
        Ack current=run.ack[n];
        CHECK(current.seq==r && current.gen==r);
        if(r>1) CHECK(acknowledge(d,previous[n])==STALE);
        CHECK(acknowledge(d,run.ack[1-n])==STALE);
        CHECK(map_pages(&d->mem,BASE,frame(n,r+1),PAGE_BYTES,RW)==BUSY);
        CHECK(acknowledge(d,current)==OK && acknowledge(d,current)==STALE);
        if(!i) {
            Memory *other=&pair[1-n].mem;
            CHECK(lookup_page(other,BASE) && slot_for(other,other->asid,BASE)->rights);
        }
        if(r<PAIR_ROUNDS)
            CHECK(!map_pages(&d->mem,BASE,frame(n,r+1),PAGE_BYTES,RW));
        previous[n]=current;
    }
    publish(&run.released,r);
    return 0;
}
int pair_worker(unsigned n) {
    Ack previous[2];
#ifdef QEMU_PROGRAM
    client=n+1;
#endif
    CHECK(n<3);
    for(unsigned r=1;r<=PAIR_ROUNDS;r++) {
        int rc;
        if(n==2) rc=ack_round(r,previous);
        else {
            rc=prepare_context(n,r);
            if(!rc) rc=n?serve_b(r):reset_a(r);
            if(!rc) rc=check_and_request(n,r);
        }
        if(rc) { publish(&aborted,1); return rc; }
#ifdef QEMU_PROGRAM
        CHECK(client==n+1);
#endif
    }
    return 0;
}
