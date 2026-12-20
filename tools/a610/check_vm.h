/* Shared Windows/XNU assertions for non-coherent memory. */
static int gpu_word(Memory *m,Addr va,unsigned *word,unsigned mode) {
    return access_bytes(m,va,(Byte*)word,sizeof(*word),mode);
}
int test_visibility(void) {
    CHECK(setup()==OK);
    Memory *m=&gpu.mem;
    unsigned a=0x6100, b=0xcafe, got=9;
    CHECK(cpu_word(m,PA0,&a,WRITE)==OK);
    CHECK(gpu_word(m,BASE,&got,READ)==OK && got==0); /* no clean */
    CHECK(gpu_word(m,BASE,&b,WRITE)==DIRTY);
    CHECK(cpu_sync(m,PA0,INVALIDATE)==DIRTY);
    CHECK(cpu_sync(m,PA0,CLEAN)==OK);
    CHECK(gpu_word(m,BASE,&got,READ)==OK && got==a);
    CHECK(gpu_word(m,BASE,&b,WRITE)==OK);
    CHECK(cpu_word(m,PA0,&got,READ)==OK && got==a); /* no invalidate */
    CHECK(cpu_word(m,PA0,&a,WRITE)==STALE_CPU);
    CHECK(cpu_sync(m,PA0+64,INVALIDATE)==OK);
    CHECK(cpu_word(m,PA0,&got,READ)==OK && got==a);
    CHECK(cpu_sync(m,PA0,INVALIDATE)==OK);
    CHECK(cpu_word(m,PA0,&got,READ)==OK && got==b);
    CHECK(cpu_word(m,PA0+4,&a,WRITE)==OK);
    CHECK(cpu_word(m,PA0+64,&b,WRITE)==OK);
    CHECK(cpu_sync(m,PA0+63,CLEAN)==OK);
    CHECK(gpu_word(m,BASE+4,&got,READ)==OK && got==a);
    CHECK(gpu_word(m,BASE+64,&got,READ)==OK && got==0);
    CHECK(cpu_sync(m,PA0+64,CLEAN)==OK);
    CHECK(gpu_word(m,BASE+64,&got,READ)==OK && got==b);
    CHECK(cpu_word(m,PA0-4,&got,READ)==BOUNDS && cpu_sync(m,~0ULL,CLEAN)==BOUNDS);
    CHECK(cpu_word(m,PA0+3,&got,READ)==ALIGNMENT);
    return 0;
}

int test_tlb(void) {
    CHECK(!setup());
    Memory *m=&gpu.mem;
    unsigned word=0xabcd,got=0;
    CHECK(gpu_word(m,BASE,&word,WRITE)==OK);
    CHECK(gpu_word(m,BASE,&got,READ)==OK && word==got);
    CHECK(m->hits>0 && m->misses==1);
    Entry *e=lookup_page(m,BASE);
    Addr original=e->generation;
    CHECK(defer_page(m,BASE,original)==OK);
    CHECK(gpu_word(m,BASE,&got,READ)==NEED_TLBI);
    CHECK(gpu_word(m,BASE,&word,WRITE)==NEED_TLBI);
    CHECK(map_pages(m,BASE,PA0+2*PAGE_BYTES,PAGE_BYTES,RW)==BUSY);
    CHECK(map_pages(m,BASE+3*PAGE_BYTES,PA0,PAGE_BYTES,RW)==BUSY);
    CHECK(tlbi_complete(m,BASE,original+1)==WRONG_GENERATION);
    CHECK(tlbi_complete(m,BASE,original)==OK);
    CHECK(gpu_word(m,BASE,&got,READ)==UNMAPPED);
    CHECK(map_pages(m,BASE,PA0+2*PAGE_BYTES,PAGE_BYTES,RW)==OK);
    e=lookup_page(m,BASE);
    CHECK(e->generation!=original && tlbi_complete(m,BASE,original)==WRONG_GENERATION);
    CHECK(gpu_word(m,BASE,&got,READ)==OK && got==0);
    /* Deliberately omit invalidation in this test-only PTE mutation. */
    unsigned sum=checksum(m);
    Addr pa=e->pa;
    e->pa=PA0;
    CHECK(gpu_word(m,BASE,&word,WRITE)==NEED_TLBI && checksum(m)==sum);
    e->pa=pa;
    e->rights=READ;
    CHECK(gpu_word(m,BASE,&word,WRITE)==NEED_TLBI);
    invalidate_va(m,BASE);
    CHECK(gpu_word(m,BASE,&word,WRITE)==DENIED);
    CHECK(unmap_page(m,BASE)==OK);
    CHECK(map_pages(m,BASE,PA0,PAGE_BYTES,RW)==OK);
    CHECK(gpu_word(m,BASE,&got,READ)==OK && got==word);
    CHECK(cpu_word(m,PA0,&word,WRITE)==OK && unmap_page(m,BASE)==DIRTY);
    CHECK(cpu_sync(m,PA0,CLEAN)==OK && unmap_page(m,BASE)==OK);
    return 0;
}

int test_lifetime(void) {
    CHECK(!setup());
    Device *d=&gpu; Memory *m=&d->mem;
    Addr a=0,b=0,c=0,va=BASE;
    Entry *e=lookup_page(m,va);
    Addr gen=e->generation;
    unsigned value=0;
    CHECK(submit_checked(d,va,11,gen,&a)==OK && submit_checked(d,va+4,22,gen,&b)==OK);
    CHECK(e->pins==2 && unmap_page(m,va)==BUSY);
    CHECK(map_pages(m,va,PA0+2*PAGE_BYTES,PAGE_BYTES,RW)==BUSY);
    CHECK(map_pages(m,va+3*PAGE_BYTES,PA0,PAGE_BYTES,RW)==BUSY);
    CHECK(cpu_word(m,PA0,&value,WRITE)==BUSY);
    CHECK(defer_page(m,va,gen)==OK && e->state==DRAINING);
    CHECK(defer_page(m,va,gen)==DUPLICATE && tlbi_complete(m,va,gen)==BUSY);
    CHECK(submit(d,va,33,&c)==BUSY && !c);
    CHECK(tick(d,1)==OK && e->pins==1 && e->state==DRAINING);
    CHECK(tlbi_complete(m,va,gen)==BUSY && status(d,b)==PENDING);
    CHECK(tick(d,1)==OK && !e->pins && e->state==QUARANTINED);
    CHECK(status(d,a)==SIGNALED && status(d,b)==SIGNALED);
    CHECK(ram(m)->data[0]==11 && ram(m)->data[4]==22);
    CHECK(unmap_page(m,va)==BUSY && map_pages(m,va,PA0,PAGE_BYTES,RW)==BUSY);
    CHECK(tlbi_complete(m,va,gen)==OK && !lookup_page(m,va));
    CHECK(map_pages(m,va,PA0+2*PAGE_BYTES,PAGE_BYTES,RW)==OK);
    CHECK(submit_checked(d,va,33,gen,&c)==WRONG_GENERATION && !c);
    e=lookup_page(m,va); gen=e->generation;
    CHECK(submit_checked(d,va,33,gen,&c)==OK);
    CHECK(submit(d,va,44,&b)==OK && defer_page(m,va,gen)==OK);
    d->hung=1;
    for(unsigned i=1;i<WATCHDOG;i++) CHECK(tick(d,1)==STALLED && e->pins==2);
    CHECK(tick(d,1)==TIMEOUT && status(d,c)==TIMED_OUT && status(d,b)==CANCELED);
    CHECK(!e->pins && e->state==QUARANTINED && d->epoch==2);
    CHECK(map_pages(m,va,PA0,PAGE_BYTES,RW)==BUSY && gpu_word(m,va,&value,READ)==NEED_TLBI);
    CHECK(tlbi_complete(m,va,gen)==OK && map_pages(m,va,PA0,PAGE_BYTES,RW)==OK);
    CHECK(submit(d,va,55,&c)==OK && tick(d,2)==OK && ram(m)->data[0]==55 && !ram(m)->data[2*PAGE_BYTES]);
    return 0;
}

/* The device must be byte-for-byte unchanged by any stale notification. */
static int ignored(Device *d,Event old) {
    static Byte before[sizeof(Device)];
    volatile Byte *p=(volatile Byte*)d;
    for(unsigned i=0;i<sizeof(Device);i++) before[i]=p[i];
    CHECK(deliver(d,old)==STALE);
    for(unsigned i=0;i<sizeof(Device);i++) CHECK(before[i]==p[i]);
    return 0;
}
int test_events(void) {
    CHECK(!setup());
    Device *d=&gpu;
    Addr f,g,h;
    CHECK(submit(d,BASE,1,&f)==OK && submit(d,BASE,2,&g)==OK);
    Event old=capture_event(d);
    CHECK(deliver(d,old)==OK && status(d,f)==SIGNALED && status(d,g)==PENDING);
    CHECK(!ignored(d,old));
    Event second=capture_event(d);
    CHECK(deliver(d,second)==OK && !ignored(d,second));
    CHECK(!unmap_page(&d->mem,BASE));
    CHECK(!map_pages(&d->mem,BASE,PA0+2*PAGE_BYTES,PAGE_BYTES,RW));
    CHECK(submit(d,BASE,3,&h)==OK);
    Event third=capture_event(d);
    CHECK(third.epoch==old.epoch && third.generation!=old.generation);
    CHECK(!ignored(d,second));
    Event fake=third;
    fake.generation=old.generation;
    CHECK(!ignored(d,fake) && status(d,h)==PENDING);
    d->hung=1;
    for(unsigned i=0;i<WATCHDOG;i++) tick(d,d->epoch);
    CHECK(status(d,h)==TIMED_OUT);
    CHECK(submit(d,BASE,4,&f)==OK);
    Event fresh=capture_event(d);
    CHECK(fresh.generation==third.generation && fresh.epoch!=third.epoch);
    CHECK(!ignored(d,third));
    fake=fresh; fake.epoch=third.epoch;
    CHECK(!ignored(d,fake));
    fake=fresh; fake.id=third.id;
    CHECK(!ignored(d,fake));
    CHECK(deliver(d,fresh)==OK && !ignored(d,fresh) && d->mem.local.data[2*PAGE_BYTES]==4);
    /* Reuse a fence history slot. An old ID must not alias the current one. */
    for(unsigned i=1;i<=HISTORY;i++) {
        CHECK(!submit(d,BASE,5,&h));
        if(i==HISTORY) CHECK(!ignored(d,fresh) && status(d,f)==EXPIRED && status(d,h)==PENDING);
        CHECK(!deliver(d,capture_event(d)));
    }
    CHECK(d->retired==h && !d->power.busy);
    return 0;
}
/* Two workers plus IRQ consumer, one virtual address, two alternating frames.
 * Publication points bound the interleaving without a single global script. */
enum { ROUNDS=64 };
static unsigned opened,first,posted,closing,drained;
static Addr active_gen;
int start_remap(void) {
    opened=first=posted=closing=drained=aborted=0;
    active_gen=0;
    return setup();
}
int verify_remap(void) {
    CHECK(opened==ROUNDS && drained==ROUNDS && !aborted);
    CHECK(!gpu.power.busy && gpu.epoch==1+ROUNDS/8);
    CHECK(gpu.issued==3*ROUNDS && gpu.retired==gpu.issued);
    CHECK(gpu.ring.read==gpu.ring.write && !lookup_page(&gpu.mem,BASE));
    CHECK(!gpu.mem.faults && gpu.mem.misses==ROUNDS);
    CHECK(!shutdown(&gpu.power));
    return 0;
}
static int until(unsigned *counter,unsigned target) {
    unsigned n=0;
    while(load(counter)<target) {
#ifdef QEMU_PROGRAM
        /* Let short producer bursts run without paying a guest sleep tick. */
        for(unsigned spin=0;spin<256;spin++) if(load(counter)>=target) return 1;
#endif
        if(!pause_worker(&n)) return 0;
    }
    return 1;
}
static int stalls(unsigned i) { return i%8==3; }
static unsigned stamp(unsigned i,unsigned j) { return 0xa6100000u+4*i+j; }
static int submit_round(unsigned i) {
    CHECK(until(&opened,i));
    Addr id=0,gen=active_gen;
    for(unsigned j=0;j<3;j++) {
        CHECK(submit_checked(&gpu,BASE+4*j,stamp(i,j),gen,&id)==OK);
        CHECK(id==3*(i-1)+j+1);
        if(!j) publish(&first,i);
    }
    publish(&posted,i);
    CHECK(until(&closing,i));
    /* Race release and reallocation with a client retaining the old handle. */
    Addr unwanted=0;
    int rc=submit_checked(&gpu,BASE,0xbad,gen,&unwanted);
    CHECK((rc==BUSY || rc==WRONG_GENERATION) && !unwanted);
    return 0;
}
static int prepare_round(unsigned i,Addr pa) {
    Memory *m=&gpu.mem;
    if(i>1) CHECK(map_pages(m,BASE,pa,PAGE_BYTES,RW)==OK);
    Entry *e=lookup_page(m,BASE);
    CHECK(e && !e->pins && e->generation>active_gen && e->pa==pa);
    active_gen=e->generation;
    gpu.hung=stalls(i);
    for(unsigned j=0;j<3;j++) {
        unsigned seed=~stamp(i,j);
        CHECK(cpu_word(m,pa+4*j,&seed,WRITE)==OK);
    }
    CHECK(cpu_sync(m,pa,CLEAN)==OK);
    unsigned v=0;
    CHECK(gpu_word(m,BASE,&v,READ)==OK && v==~stamp(i,0));
    return 0;
}
static int request_release(void) {
    Memory *m=&gpu.mem;
    Entry *e=lookup_page(m,BASE);
    CHECK(e && e->pins>=2 && e->pins<=3);
    CHECK(unmap_page(m,BASE)==BUSY);
    CHECK(defer_page(m,BASE,active_gen)==OK);
    CHECK(tlbi_complete(m,BASE,active_gen)==BUSY);
    return 0;
}
static int finish_release(unsigned i,Addr pa) {
    Memory *m=&gpu.mem;
    Entry *e=lookup_page(m,BASE);
    CHECK(e && !e->pins && e->state==QUARANTINED);
    CHECK(map_pages(m,BASE,pa,PAGE_BYTES,RW)==BUSY);
    unsigned v;
    CHECK(cpu_word(m,pa,&v,READ)==OK && v==~stamp(i,0));
    CHECK(cpu_sync(m,pa,INVALIDATE)==OK);
    for(unsigned j=0;j<3;j++) {
        CHECK(cpu_word(m,pa+4*j,&v,READ)==OK);
        CHECK(v==(stalls(i)?~stamp(i,j):stamp(i,j)));
    }
    CHECK(tlbi_complete(m,BASE,active_gen)==OK);
    CHECK(!lookup_page(m,BASE));
    return 0;
}
static int remap_round(unsigned i) {
    Addr pa=PA0+((i-1)%2)*2*PAGE_BYTES;
    acquire(&gpu);
    int rc=prepare_round(i,pa);
    release(&gpu);
    if(rc) return rc;
    publish(&opened,i);
    CHECK(until(&posted,i));
    acquire(&gpu);
    rc=request_release();
    release(&gpu);
    if(rc) return rc;
    publish(&closing,i);
    CHECK(until(&drained,i));
    acquire(&gpu);
    rc=finish_release(i,pa);
    release(&gpu);
    return rc;
}
static int consume_round(unsigned i,Event *late) {
    CHECK(until(&first,i));
    Event ev=capture_event(&gpu);
    CHECK(ev.id==3*(i-1)+1);
    if(i>1) CHECK(deliver(&gpu,*late)==STALE && status(&gpu,ev.id)==PENDING);
    *late=ev;
    if(!stalls(i)) CHECK(deliver(&gpu,ev)==OK);
    CHECK(until(&closing,i));
    if(stalls(i)) {
        for(unsigned k=1;k<WATCHDOG;k++) CHECK(deliver(&gpu,ev)==STALLED);
        CHECK(deliver(&gpu,ev)==TIMEOUT);
    } else {
        for(unsigned j=1;j<3;j++) CHECK(deliver(&gpu,capture_event(&gpu))==OK);
    }
    for(unsigned j=0;j<3;j++)
        CHECK(status(&gpu,ev.id+j)==(stalls(i)?(j?CANCELED:TIMED_OUT):SIGNALED));
    CHECK(deliver(&gpu,ev)==STALE);
    publish(&drained,i);
    return 0;
}
int remap_worker(unsigned role) {
    Event late={0};
#ifdef QEMU_PROGRAM
    client=role+1;
#endif
    for(unsigned i=1;i<=ROUNDS;i++) {
        int rc=role==0?submit_round(i):role==1?remap_round(i):consume_round(i,&late);
        if(rc) { publish(&aborted,1); return rc; }
#ifdef QEMU_PROGRAM
        CHECK(client==role+1);
#endif
    }
    return 0;
}
