#define GPU_SERVER
#include "gpu_mach.h"
#include "gpu_vm.h"
#undef WORDS /* qemu-init shell token count vs. ring.h capacity */
/* The shared model also defines helpers for the standalone test binary. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "power.h"
#include "memory.h"
#include "queue.h"
#pragma clang diagnostic pop
#define CHECK(cond) do { if(!(cond)) return __LINE__; } while(0)
#define BASE 0x20000000u
#include "device_pair.h"
#include "gpu_session.h"

typedef struct {
    Device *gpu;
    Pages pages;
    Snapshot saved;
    U staged,denied,bounds,changed,wrong_epoch;
    U port,pid,seq,audit,reads,closed,bad_index,bad_fence;
    U notify,notified,reaped;
} Peer;
static int launch(Peer *p,char *fd,char *mode) {
    p->port=receive_port();
    if(!p->port || !special(SET_SPECIAL,p->port)) return 0;
    char *args[]={"gpuclient",fd,mode,NULL},*env[]={NULL};
    last=syscall6(244,(long)&p->pid,(long)"/bin/gpuclient",0,(long)args,(long)env,0);
    return !last && p->pid;
}
static int accept_request(Peer *p,Message *msg,Buffer *in) {
    p->audit=sender(in);
    if(!p->audit || p->audit!=p->pid || in->h.id!=REQ_ID || in->h.local!=p->port ||
        !in->h.remote || (in->h.bits&255)!=MOVE_ONCE || in->body.sequence!=p->seq+1) {
        line("IPC FAIL audit=",p->audit," id=",in->h.id," bits=",in->h.bits);return 0;
    }
    p->seq++;
    *msg=in->body;
    return 1;
}
static int receive_ms(Peer *p,Message *msg,U ms) {
    Buffer buf;
    return !transfer_ms(&buf,RECEIVE,0,p->port,ms) && accept_request(p,msg,&buf);
}
static int respond(Message *msg) {
    Buffer buf;
    buf.body=*msg;
    buf.h=(Head){MOVE_ONCE,sizeof(Message),msg->h.remote,0,0,REPLY_ID};
    return !transfer(&buf,SEND|QUEUE_CALL,0,0);
}
static int answer(Peer *p,Message *m) {
    if(m->op==HELLO && !m->code) return grant_pages(&p->pages,m,p->gpu->mem.asid,p->gpu->epoch);
    return respond(m);
}
static int dispatch(Peer *p,Message *m) {
    Device *d=p->gpu;
    if(p->closed || m->code) return 0;
    if(m->op==HELLO) {
        if(m->offset!=d->mem.asid) {
            m->code=NO_ACCESS;
            p->denied++;
        } else if(p->seq!=1 || m->epoch!=d->epoch || m->length || m->fence) return 0;
        return 1;
    }
    if(!p->pages.ring) return 0;
    if(m->epoch!=d->epoch) { m->code=WRONG_EPOCH; p->wrong_epoch++; return 1; }
    Snapshot *s=&p->saved;
    switch(m->op) {
    case STAGE:
        if(d->power.busy || p->staged || m->fence!=d->issued+1) return 0;
        m->code=snapshot(p->pages.ring,m->offset,m->length,m->fence,s);
        if(m->code==BAD_WORD) { m->code=BAD_INDEX; p->bad_index++; }
        else if(m->code==BAD_DESC) p->bounds++;
        else if(!m->code) p->staged=1;
        return 1;
    case SUBMIT:
        if(!p->staged) return 0;
        p->staged=0;
        m->code=confirm(p->pages.ring,m->offset,m->length,m->fence,s);
        if(m->code==CHANGED) p->changed++;
        if(m->code) return 1;
        /* Once validated, neither enqueue nor completion consults live commands. */
        last=enqueue_word(d,s->index,s->value,&m->fence);
        return !last && m->fence==s->ticket;
    case WAIT_READ: {
        if(m->offset!=s->offset || m->length!=sizeof(Command)) return 0;
        U word;
        last=read_fence(d,s->index,m->fence,&word);
        if(last==STALE) { m->code=BAD_FENCE; p->bad_fence++; return 1; }
        if(last || word!=s->value) return 0;
        put_word(&p->pages.status->value,word);
        put_word(&p->pages.status->completed,m->fence);
        p->reads++;
        return 1;
    }
    case CLOSE:
        if(d->power.busy || p->staged) return 0;
        p->closed=1;
        return 1;
    default: return 0;
    }
}
static int next(Peer *p,Message *msg,U op) {
    return receive_ms(p,msg,1500) && msg->op==op && dispatch(p,msg);
}
/* Poll wait4(WNOHANG) between bounded receives. The driver path does not
 * know whether a client is going to exit cleanly or die in flight. */
static int drain(Peer *p,U *result) {
    for(unsigned i=0;i<60;i++) {
        long pid=syscall6(7,p->pid,(long)result,1,0,0,0);
        if(pid==(long)p->pid) {
            last=trap8(-19,task(),p->port,1,-1,0,0,0,0);
            return !last;
        }
        if(pid<0) {last=(U)-pid;return 0;}
        Message m;
        if(!receive_ms(p,&m,10)) {
            if(last==RCV_TIMED_OUT) continue;
            return 0;
        }
        if(!dispatch(p,&m) || !respond(&m)) return 0;
    }
    return 0;
}
#include "gpu_restart.h"
#include "gpu_worker.h"
#include "gpu_receipts.h"
#include "tx_worker.h"

int main(int argc,char **argv) {
    if(!init_output(argc,argv) || argc!=3) return 1;
    int crash=argv[2][0]=='c';
    REQUIRE(!start_pair());
    if(argv[2][0]=='l') return loss_worker(argv[2][4]=='1'?1:2,0);
    if(argv[2][0]=='g') return loss_worker(argv[2][3]=='1'?1:2,1);
    if(argv[2][0]=='w') return worker(argv[2][6]=='1'?1:2);
    if(argv[2][0]=='p') return run_port_set(argv[1]);
    Peer a={.gpu=pair},b={.gpu=pair+1};
    REQUIRE(launch(&a,argv[1],argv[2]));
    REQUIRE(launch(&b,argv[1],"B"));
    REQUIRE(special(SET_SPECIAL,0) && a.port!=b.port);
    line(crash?"IPC crash service=":"IPC normal service=",pid_self()," A=",a.pid," B=",b.pid);
    Message ma,mb;
    REQUIRE(next(&a,&ma,HELLO) && next(&b,&mb,HELLO));
    line("Mach audit A=",a.audit," B=",b.audit," ports=",2);
    REQUIRE(answer(&a,&ma) && answer(&b,&mb));
    REQUIRE(next(&b,&mb,STAGE) && mb.code==BAD_INDEX && !b.gpu->issued && respond(&mb));

    /* Both first submissions are pending before either client sees its ID. */
    REQUIRE(next(&a,&ma,STAGE) && next(&b,&mb,STAGE));
    REQUIRE(!ma.code && !mb.code && respond(&ma) && respond(&mb));
    REQUIRE(next(&a,&ma,SUBMIT) && next(&b,&mb,SUBMIT) && !ma.code && !mb.code);
    Event old=capture_event(a.gpu);
    REQUIRE(status(a.gpu,ma.fence)==PENDING && status(b.gpu,mb.fence)==PENDING);
    line("Pending A=",ma.fence," B=",mb.fence,NULL,0);
    REQUIRE(respond(&mb) && respond(&ma));
    U result=0;
    REQUIRE(drain(&a,&result));
    U dead=result&127; /* wait4 signal, excluding the core bit */
    line("Reaped A=",a.pid,dead?" signal=":" exit=",dead?dead:result>>8,NULL,0);
    REQUIRE(crash?(dead==6 && !a.closed && !a.reads):(!result && a.closed && a.reads==1));
    REQUIRE(status(a.gpu,1)==(dead?PENDING:SIGNALED));
    Ack ack;
    REQUIRE(!disconnect_gpu(a.gpu,&ack));
    REQUIRE(status(a.gpu,1)==(dead?CANCELED:SIGNALED));
    REQUIRE(a.gpu->epoch==(dead?2u:1u) && !a.gpu->mem.faults);
    Entry *e=lookup_page(&a.gpu->mem,BASE);
    REQUIRE(e && !e->pins && e->state==QUARANTINED);
    if(dead) REQUIRE(!shared.data[3]); /* aborted A never committed 0xa6100000 */
    REQUIRE(map_pages(&a.gpu->mem,BASE,PA0,PAGE_BYTES,RW)==BUSY);
    line(dead?"A fence=canceled quarantined=":"A fence=signaled quarantined=",1,NULL,0,NULL,0);

    REQUIRE(deliver(b.gpu,old)==STALE && acknowledge(b.gpu,ack)==STALE);
    REQUIRE(next(&b,&mb,WAIT_READ) && mb.code==BAD_FENCE && respond(&mb));
    REQUIRE(status(b.gpu,1)==PENDING && !b.reads);
    REQUIRE(next(&b,&mb,WAIT_READ) && !mb.code && status(b.gpu,1)==SIGNALED);
    REQUIRE(!free_gpu(a.gpu,ack) && release_pages(&a.pages) && !lookup_page(&a.gpu->mem,BASE));
    REQUIRE(acknowledge(a.gpu,ack)==STALE && deliver(a.gpu,old)==STALE);
    const char ok[]="B first=signaled A TLBI=done stale=blocked\n";
    syscall6(SYS_write,output,(long)ok,sizeof(ok)-1,0,0,0);
    REQUIRE(respond(&mb));
    REQUIRE(drain(&b,&result) && !result && b.closed);
    line("Reaped B=",b.pid," exit=",result,NULL,0);
    REQUIRE(b.reads==16 && b.gpu->retired==16 && b.gpu->issued==16);
    REQUIRE(b.gpu->epoch==1 && !b.gpu->mem.faults);
    REQUIRE(!disconnect_gpu(b.gpu,&ack) && !free_gpu(b.gpu,ack) && release_pages(&b.pages));
    REQUIRE(!lookup_page(&b.gpu->mem,BASE) && shared.before==0x610a && shared.after==0x610b);
    line("B writes=",b.gpu->retired," readbacks=",b.reads," epoch=1 faults=",b.gpu->mem.faults);
    line("Rejected index=",b.bad_index," fence=",b.bad_fence,NULL,0);
    REQUIRE(a.seq==(dead?3u:5u) && b.seq==52 && b.bad_index==1 && b.bad_fence==1);
    line("Mach round trips A=",a.seq," B=",b.seq,NULL,0);
    line(crash?"PASS IPC crash released=":"PASS IPC normal released=",2,NULL,0,NULL,0);
    return 0;
}
