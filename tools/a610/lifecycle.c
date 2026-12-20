/* CPU-only test binary, shared by the PC and QEMU builds. */
#include "power.h"
#define CHECK(cond) do { if(!(cond)) return __LINE__; } while(0)

#include "khaje.h"
int test_khaje(void) {
    KhajeMock m={.power.parents=S3|S5};
    struct khaje_gpu_profile good=A610_DTB_PROFILE, bad=good;
    CHECK(khaje_matches(&good));
    bad.chip=0x06060000;
    CHECK(khaje_start(&m,&bad,KH_READY)==INVALID);
    bad.chip=0x06010000;
    CHECK(khaje_start(&m,&bad,KH_READY)==INVALID);
    bad=good; bad.smmu+=4096;
    CHECK(khaje_start(&m,&bad,KH_READY)==INVALID);
    bad=good; bad.sid=1;
    CHECK(khaje_start(&m,&bad,KH_READY)==INVALID);
    bad=good; bad.skip_init=0;
    CHECK(khaje_start(&m,&bad,KH_READY)==INVALID);
    bad=good; bad.gmu_clock=0;
    CHECK(khaje_start(&m,&bad,KH_READY)==INVALID);
    CHECK(!m.stage && !m.power.rails);
    for(unsigned fail=0;fail<KH_READY;fail++) {
        CHECK(khaje_start(&m,&good,fail)==INJECTED);
        CHECK(!m.stage && !m.attached && !m.wrapper && !m.queue);
        CHECK(!m.power.rails && !m.power.clocks && !enabled_gates(&m.power));
    }
    CHECK(khaje_start(&m,&good,KH_READY)==OK && m.stage==KH_READY);
    CHECK(m.attached && m.wrapper && m.queue);
    CHECK(khaje_start(&m,&good,KH_READY)==DUPLICATE);
    m.power.busy=1;
    CHECK(khaje_stop(&m)==BUSY && m.stage==KH_READY && m.power.clocks==ALL_CLOCKS);
    m.power.busy=0;
    CHECK(khaje_stop(&m)==OK && !m.stage && !m.power.rails && !enabled_gates(&m.power));
    CHECK(khaje_stop(&m)==DUPLICATE);
    return 0;
}

int test_power(void) {
    Power p={0};
    CHECK(A610_ID==0x06010001u);
    CHECK(rail(&p,CX,1)==DEPENDENCY);
    p.parents=S3;
    CHECK(rail(&p,GX,1)==DEPENDENCY);
    CHECK(rail(&p,CX,1)==OK && rail(&p,CX,1)==DUPLICATE);
    CHECK(clock_vote(&p,7,1)==DEPENDENCY);
    CHECK(rail(&p,GX,1)==OK && rail(&p,CX,0)==DEPENDENCY);
    CHECK(clock_vote(&p,0,1)==DEPENDENCY);
    CHECK(clock_vote(&p,7,1)==OK);
    CHECK(clock_vote(&p,2,1)==DEPENDENCY);
    p.parents|=S5;
    CHECK(clock_vote(&p,0,1)==DEPENDENCY);
    CHECK(clock_vote(&p,7,0)==OK && clock_vote(&p,7,0)==DUPLICATE);
    CHECK(rail(&p,GX,0)==OK && rail(&p,CX,0)==OK && rail(&p,CX,0)==DUPLICATE);
    for(unsigned i=0;i<CLOCKS+2;i++) {
        CHECK(startup(&p,i)==INJECTED);
        CHECK(!p.rails && !p.clocks && !enabled_gates(&p));
    }
    CHECK(startup(&p,NO_FAIL)==OK && enabled_gates(&p)==9);
    CHECK(startup(&p,NO_FAIL)==DUPLICATE);
    for(unsigned i=0;i<CLOCKS;i++) CHECK(clock_vote(&p,i,1)==DUPLICATE);
    CHECK(clock_vote(&p,7,0)==DEPENDENCY);
    CHECK(clock_vote(&p,8,0)==OK && enabled_gates(&p)==9);
    CHECK(clock_vote(&p,3,0)==OK && enabled_gates(&p)==8);
    CHECK(clock_vote(&p,3,1)==OK && clock_vote(&p,8,1)==OK);
    CHECK(rail(&p,GX,0)==DEPENDENCY);
    p.busy=1;
    CHECK(rail(&p,GX,0)==BUSY && clock_vote(&p,0,0)==BUSY);
    CHECK(shutdown(&p)==BUSY && p.clocks==ALL_CLOCKS && p.rails==(CX|GX));
    p.busy=0;
    CHECK(shutdown(&p)==OK && shutdown(&p)==DUPLICATE && !enabled_gates(&p));
    return 0;
}

#include "memory.h"
static unsigned checksum(Memory *m) {
    unsigned sum=2166136261u;
    for(unsigned i=0;i<sizeof(ram(m)->data);i++) sum=(sum^ram(m)->data[i])*16777619u;
    return sum;
}
int test_memory(void) {
    static Memory m;
    clear_bytes(&m,sizeof(m));
    m.local.before=0x12345678u; m.local.after=0xcafebabeu;
    unsigned n=PAGE_BYTES;
    Addr v=0x40000000;
    CHECK(map_pages(&m,v+1,PA0,n,RW)==ALIGNMENT);
    CHECK(map_pages(&m,v,PA0+1,n,READ)==ALIGNMENT);
    CHECK(map_pages(&m,v,PA0,n-1,READ)==ALIGNMENT);
    CHECK(map_pages(&m,v,PA0,0,READ)==INVALID);
    CHECK(map_pages(&m,0xfffff000ULL,PA0,n*2,RW)==BOUNDS);
    CHECK(map_pages(&m,v,PA0+3*n,2*n,RW)==BOUNDS);
    CHECK(map_pages(&m,v,~4095ULL,n,RW)==BOUNDS);
    CHECK(map_pages(&m,v,PA0,n,0)==INVALID);
    CHECK(map_pages(&m,v+n,PA0,n,READ)==OK);
    CHECK(map_pages(&m,v,PA0+n,n*2,RW)==OVERLAP);
    Byte data[4]={1,2,3,4},dst[4]={5,6,7,8};
    CHECK(access_bytes(&m,v,dst,4,READ)==UNMAPPED && dst[0]==5);
    CHECK(map_pages(&m,v,PA0+3*n,n,RW)==OK);
    CHECK(access_bytes(&m,v,data,4,WRITE)==OK && m.local.data[3*n+3]==4);
    unsigned check=checksum(&m);
    CHECK(access_bytes(&m,v+n-2,data,4,WRITE)==DENIED && m.fault==v+n);
    CHECK(access_bytes(&m,v+2*n-2,dst,4,READ)==UNMAPPED && dst[0]==5);
    CHECK(access_bytes(&m,~1ULL,data,4,WRITE)==BOUNDS);
    CHECK(checksum(&m)==check && m.faults==4);
    CHECK(unmap_page(&m,v+n)==OK && unmap_page(&m,v+n)==UNMAPPED);
    CHECK(map_pages(&m,v+n,PA0,n,WRITE)==OK);
    CHECK(access_bytes(&m,v+n,dst,1,READ)==DENIED);
    CHECK(access_bytes(&m,v+n-2,data,4,WRITE)==OK && m.local.data[0]==3 && m.local.data[1]==4);
    CHECK(unmap_page(&m,v+n)==OK && map_pages(&m,v+n,PA0,n,RW)==OK);
    CHECK(access_bytes(&m,v+n-2,dst,4,READ)==OK && dst[0]==1 && dst[3]==4);
    CHECK(map_pages(&m,0xfffff000ULL,PA0+n,n,RW)==OK);
    CHECK(access_bytes(&m,0xffffffffULL,data,1,WRITE)==OK);
    CHECK(access_bytes(&m,0xffffffffULL,data,2,WRITE)==BOUNDS);
    CHECK(m.local.before==0x12345678u && m.local.after==0xcafebabeu);
    for(unsigned i=3;i<TABLE;i++) CHECK(map_pages(&m,v+i*n,PA0,n,RW)==OK);
    CHECK(map_pages(&m,v+10*n,PA0,n,RW)==NO_SPACE);
    return 0;
}

#include "queue.h"
static Device gpu;
#define BASE 0x20000000u
static int setup(void) {
    clear_bytes(&gpu,sizeof(gpu));
    gpu.power.parents=S3|S5;
    gpu.epoch=1;
    CHECK(startup(&gpu.power,NO_FAIL)==OK);
    CHECK(map_pages(&gpu.mem,BASE,PA0,PAGE_BYTES,RW)==OK);
    CHECK(map_pages(&gpu.mem,BASE+PAGE_BYTES,PA0+PAGE_BYTES,PAGE_BYTES,READ)==OK);
    return 0;
}
int test_queue(void) {
    Device *d=&gpu;
    Addr f[6]={0};
    CHECK(setup()==0);
    CHECK(shutdown(&d->power)==OK && submit(d,BASE,1,&f[0])==OFF);
    CHECK(startup(&d->power,NO_FAIL)==OK);
    CHECK(submit(d,BASE+1,42,&f[0])==ALIGNMENT && !f[0]);
    CHECK(write_header()==0x703d8003u);
    for(unsigned i=0;i<5;i++)
        CHECK(submit(d,BASE+i*4,10+i,&f[i])==OK && f[i]==1+i && status(d,f[i])==PENDING);
    CHECK(d->ring.write==30 && d->ring.read==0);
    CHECK(submit(d,BASE,17,&f[5])==FULL && !f[5] && d->ring.write==30);
    CHECK(rail(&d->power,CX,0)==BUSY && shutdown(&d->power)==BUSY);
    CHECK(tick(d,1)==OK && status(d,1)==SIGNALED && status(d,2)==PENDING);
    CHECK(submit(d,BASE+20,15,&f[5])==OK && d->ring.write==4);
    for(unsigned i=1;i<6;i++) CHECK(tick(d,1)==OK && status(d,f[i])==SIGNALED);
    CHECK(d->ring.read==4 && !d->power.busy && d->mem.local.data[20]==15);
    unsigned check=checksum(&d->mem);
    CHECK(submit(d,BASE+PAGE_BYTES,9,&f[0])==OK && submit(d,BASE,77,&f[1])==OK);
    CHECK(tick(d,1)==DENIED && d->mem.fault==BASE+PAGE_BYTES);
    CHECK(status(d,f[0])==FAULTED && status(d,f[1])==CANCELED && checksum(&d->mem)==check);
    CHECK(submit(d,0x100000000ULL,77,&f[0])==OK && tick(d,d->epoch)==BOUNDS);
    CHECK(submit(d,BASE+3*PAGE_BYTES,1,&f[0])==OK && tick(d,d->epoch)==UNMAPPED);
    CHECK(d->mem.faults==3 && checksum(&d->mem)==check);
    for(unsigned i=0;i<3;i++) {
        CHECK(submit(d,BASE,77,&f[0])==OK);
        d->ring.words[(d->ring.read+2)&MASK]^=1u<<(i==0?15:i==1?16:0);
        CHECK(tick(d,d->epoch)==BAD_PACKET && status(d,f[0])==FAULTED);
    }
    CHECK(checksum(&d->mem)==check);
    d->hung=1;
    unsigned prior=d->epoch;
    CHECK(submit(d,BASE,111,&f[0])==OK);
    for(unsigned i=1;i<WATCHDOG;i++) CHECK(tick(d,prior)==STALLED && status(d,f[0])==PENDING);
    CHECK(submit(d,BASE,112,&f[1])==OK && tick(d,prior)==TIMEOUT);
    CHECK(status(d,f[0])==TIMED_OUT && status(d,f[1])==CANCELED);
    CHECK(d->ring.read==0 && d->ring.write==0 && !d->hung && !d->power.busy);
    CHECK(d->epoch==prior+1 && checksum(&d->mem)==check);
    CHECK(submit(d,BASE,123,&f[2])==OK && f[2]>f[1]);
    CHECK(tick(d,prior)==STALE && status(d,f[2])==PENDING && d->ring.read==0);
    CHECK(tick(d,d->epoch)==OK && d->mem.local.data[0]==123 && status(d,f[2])==SIGNALED);
    CHECK(status(d,f[0])==TIMED_OUT && tick(d,d->epoch)==EMPTY);
    CHECK(shutdown(&d->power)==OK);
    return 0;
}

/* The caller starts two real producer threads and runs a consumer concurrently.
 * The progress window prevents a single producer from filling the entire test. */
enum { PER_THREAD=128,WINDOW=4,TOTAL=PER_THREAD*2 };
static Addr trace[2][PER_THREAD];
static unsigned ready,progress[2],aborted,inject,blocked,resumed;
#ifdef QEMU_PROGRAM
static __thread volatile unsigned client;
extern int usleep(unsigned);
extern long write(int,const void*,unsigned long);
extern int pthread_create(void **,const void *,void *(*)(void *),void *);
extern int pthread_join(void *,void **);
#define MAX_WAITS 800
#else
#define MAX_WAITS 5000000
#endif
static unsigned load(unsigned *p) { return __atomic_load_n(p,__ATOMIC_ACQUIRE); }
static void publish(unsigned *p,unsigned n) { __atomic_store_n(p,n,__ATOMIC_RELEASE); }
static int pause_worker(unsigned *waits) {
    if(load(&aborted)) return 0;
    if(++*waits>MAX_WAITS) { publish(&aborted,1);return 0; }
#ifdef QEMU_PROGRAM
    usleep(100);
#else
    for(unsigned i=0;i<16;i++) __builtin_ia32_pause();
#endif
    return 1;
}
int begin_test(unsigned stall) {
    inject=stall;
    blocked=resumed=0;
    ready=aborted=progress[0]=progress[1]=0;
    clear_bytes(trace,sizeof(trace));
    return setup();
}
static unsigned value_for(unsigned worker,unsigned index) {
    return 0x61000000u|(worker<<16)|index;
}
int drive(unsigned role) {
    CHECK(role<3);
#ifdef QEMU_PROGRAM
    client=role+1;
#endif
    unsigned waits=0;
    __atomic_fetch_or(&ready,1u<<role,__ATOMIC_ACQ_REL);
    while(load(&ready)!=7) CHECK(pause_worker(&waits));
    if(inject) {
        if(role<2) {
            Addr lost=0;
            CHECK(submit(&gpu,BASE+PAGE_BYTES-8+4*role,0xffffffffu,&lost)==OK);
            CHECK(lost==1 || lost==2);
            __atomic_fetch_or(&blocked,1u<<role,__ATOMIC_ACQ_REL);
            while(!load(&resumed)) CHECK(pause_worker(&waits));
        } else {
            while(load(&blocked)!=3) CHECK(pause_worker(&waits));
            CHECK(gpu.issued==2 && !gpu.retired && shutdown(&gpu.power)==BUSY);
            gpu.hung=1;
            for(unsigned i=1;i<WATCHDOG;i++) CHECK(tick(&gpu,1)==STALLED);
            CHECK(tick(&gpu,1)==TIMEOUT && status(&gpu,1)==TIMED_OUT && status(&gpu,2)==CANCELED);
            CHECK(tick(&gpu,1)==STALE && gpu.epoch==2);
            publish(&resumed,1);
        }
    }
    if(role==2) {
        unsigned done=0;
        while(done<TOTAL) {
            int rc=tick(&gpu,1+inject);
            if(rc==EMPTY) { CHECK(pause_worker(&waits));continue; }
            CHECK(rc==OK);
            CHECK(status(&gpu,2*inject+(++done))==SIGNALED);
            if(done<TOTAL) CHECK(status(&gpu,2*inject+done+1)!=SIGNALED);
        }
    } else {
        for(unsigned i=0;i<PER_THREAD;i++) {
            /* Publish only after the whole packet is committed. */
            while(i>=load(&progress[1-role])+WINDOW) CHECK(pause_worker(&waits));
            unsigned index=role*PER_THREAD+i;
            int rc;
            do {
                rc=submit(&gpu,BASE+4*index,value_for(role,i),&trace[role][i]);
                if(rc==FULL) CHECK(pause_worker(&waits));
            } while(rc==FULL);
            CHECK(rc==OK);
            publish(&progress[role],i+1);
#ifdef QEMU_PROGRAM
            CHECK(client==role+1);
#endif
        }
    }
    return 0;
}
int finish_test(void) {
    Byte seen[TOTAL];
    clear_bytes(seen,sizeof(seen));
    CHECK(!aborted && ready==7 && progress[0]==PER_THREAD && progress[1]==PER_THREAD);
    CHECK(gpu.retired==TOTAL+2*inject && gpu.issued==TOTAL+2*inject && gpu.wraps==TOTAL*BATCH/WORDS);
    CHECK(!gpu.power.busy && !gpu.mem.faults && gpu.epoch==1+inject);
    CHECK(gpu.ring.read==gpu.ring.write && gpu.ring.write==(TOTAL*BATCH&MASK));
    for(unsigned w=0;w<2;w++) for(unsigned i=0;i<PER_THREAD;i++) {
        Addr id=trace[w][i]-2*inject;
        CHECK(id>0 && id<=TOTAL && !seen[id-1]);
        seen[id-1]=1;
        CHECK(!i || trace[w][i-1]<trace[w][i]);
        CHECK(status(&gpu,id+2*inject)==(id<=TOTAL-HISTORY?EXPIRED:SIGNALED));
        unsigned value=0;
        CHECK(access_bytes(&gpu.mem,BASE+4*(w*PER_THREAD+i),(Byte*)&value,4,READ)==OK);
        CHECK(value==value_for(w,i));
    }
    CHECK(!gpu.mem.local.data[PAGE_BYTES-8] && !gpu.mem.local.data[PAGE_BYTES-4]);
    CHECK(shutdown(&gpu.power)==OK);
    return 0;
}

#include "check_vm.h"
#include "contexts.h"
#ifdef QEMU_PROGRAM
static void *context_worker(void *arg) {
    return (void*)(unsigned long)pair_worker((unsigned)(unsigned long)arg);
}
static int threaded_pair(void) {
    void *a,*b,*ra,*rb;
    CHECK(!begin_pair());
    CHECK(!pthread_create(&a,0,context_worker,(void*)0));
    CHECK(!pthread_create(&b,0,context_worker,(void*)1));
    int rc=pair_worker(2);
    CHECK(!pthread_join(a,&ra) && !pthread_join(b,&rb));
    if(ra || rb) return (int)(unsigned long)(ra?ra:rb);
    return rc?rc:finish_pair();
}
static void *mapping_worker(void *arg) {
    return (void*)(unsigned long)remap_worker((unsigned)(unsigned long)arg);
}
static int threaded_remap(void) {
    void *a,*b,*ra,*rb;
    CHECK(!start_remap());
    CHECK(!pthread_create(&a,0,mapping_worker,(void*)0));
    CHECK(!pthread_create(&b,0,mapping_worker,(void*)1));
    int rc=remap_worker(2);
    CHECK(!pthread_join(a,&ra) && !pthread_join(b,&rb));
    if(ra || rb) return (int)(unsigned long)(ra?ra:rb);
    return rc?rc:verify_remap();
}
static void *producer(void *arg) { return (void*)(unsigned long)drive((unsigned)(unsigned long)arg); }
static int threaded(unsigned stall) {
    void *a,*b,*ra,*rb;
    CHECK(!begin_test(stall));
    CHECK(pthread_create(&a,0,producer,(void*)0)==0);
    CHECK(pthread_create(&b,0,producer,(void*)1)==0);
    int rc=drive(2);
    if(rc) publish(&aborted,1);
    CHECK(!pthread_join(a,&ra) && !pthread_join(b,&rb));
    if(rc) return rc;
    if(ra || rb) return (int)(unsigned long)(ra?ra:rb);
    return finish_test();
}
#define REPORT(message) write(fd,message,sizeof(message)-1)
int main(int argc,char **argv) {
    if(argc!=2 && argc!=3) return 1;
    int fd=0,rc;
    for(char *p=argv[1];*p;p++) fd=fd*10+*p-'0';
    if(argc==3 && argv[2][0]=='p') {
        if((rc=test_asid())) goto failed;
        REPORT("PASS CTX ASID VA-only negative control, split PA TLB fence and IRQ\n");
        if((rc=test_ack())) goto failed;
        REPORT("PASS CTX ACK reverse delayed duplicate wrong ASID stale generation epoch and reissue\n");
        if((rc=threaded_pair())) goto failed;
        REPORT("PASS CTX PAIR 3 threads, 32 rounds, 64 TLBI acks, 16 B-first\n");
        REPORT("PASS CTX A 16 hangs 16 faults 64 canceled 32 recovered\n");
        REPORT("PASS CTX B 384/384 writes verified, epoch 1, 0 faults\n");
        return 0;
    }
    if(argc==3) {
        if((rc=test_visibility())) goto failed;
        REPORT("PASS VM CACHE missing clean and invalidate observed, sync restores visibility\n");
        if((rc=test_tlb())) goto failed;
        REPORT("PASS VM TLB stale PA and permission blocked until invalidation\n");
        if((rc=test_lifetime())) goto failed;
        REPORT("PASS VM FREE 2 fences, timeout, quarantine, TLBI completion\n");
        if((rc=test_events())) goto failed;
        REPORT("PASS VM IRQ duplicate stale epoch generation ID and history wrap\n");
        if((rc=threaded_remap())) goto failed;
        REPORT("PASS VM REMAP 3 threads 64 generations 192 fences 8 resets 168 signaled 24 aborted\n");
        return 0;
    }
    if((rc=test_khaje())) goto failed;
    REPORT("PASS KHAJE mock profile SMMU wrapper queue 17 rollbacks\n");
    if((rc=test_power())) goto failed;
    REPORT("PASS A610 POWER 2 rails 12 votes 9 gates 14 rollbacks\n");
    if((rc=test_memory())) goto failed;
    REPORT("PASS A610 SMMU R/W bounds cross-page atomicity canaries\n");
    if((rc=test_queue())) goto failed;
    REPORT("PASS A610 QUEUE PM4 wrap busy invalid-packet IOVA fault\n");
    REPORT("PASS A610 RESET 4 ticks timeout cancel stale-event recovery\n");
    if((rc=threaded(0))) goto failed;
    REPORT("PASS A610 SMP 2 producers TLS 256 fences 48 wraps RPTR=WPTR=0\n");
    if((rc=threaded(1))) goto failed;
    REPORT("PASS A610 RESUME 2 in-flight dropped, 256 new writes verified\n");
    return 0;
failed:
    REPORT("FAIL A610 line ");
    char digits[]="0000\n";
    for(int i=3;i>=0;i--) { digits[i]+=rc%10;rc/=10; }
    REPORT(digits);
    return 1;
}
#endif
