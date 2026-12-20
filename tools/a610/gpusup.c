/* Standalone parent of both clients and each successive GPU service. */
#include "gpu_mach.h"
#include "gpu_control.h"
#define GPU_SUPERVISOR
#include "gpu_vm.h"
#include "gpu_receipts.h"
typedef struct { U pid,port; } Child;
static Child clients[2];
static Ledger books[2];
static int spawn_child(Child *c,char *fd,char *path,char *mode) {
    c->port=receive_port();
    if(!c->port || !special(SET_SPECIAL,c->port)) return 0;
    char *args[]={path,fd,mode,NULL},*env[]={NULL};
    last=syscall6(244,(long)&c->pid,(long)path,0,(long)args,(long)env,0);
    return !last && c->pid>1 && special(SET_SPECIAL,0);
}
static int reap(Child c,U *result) {
    for(U i=0;i<150;i++) {
        long pid=syscall6(7,c.pid,(long)result,1,0,0,0);
        if(pid==c.pid) {
            last=trap8(-19,task(),c.port,1,-1,0,0,0,0);
            return !last;
        }
        if(pid<0) {last=(U)-pid;return 0;}
        long delay[2]={0,2000};
        syscall6(93,0,0,0,0,(long)delay,0);
    }
    return 0;
}
static int receive_child(Buffer *b,Child c,U type,U era) {
    if(transfer(b,RECEIVE,0,c.port) || !received(b,c.port,type,c.pid)) return 0;
    return type==REGISTER_ID?b->word[11]==era:b->body.epoch==era;
}
/* Registration transfers send rights. Move each exactly once to its
 * assigned client after validating PID, session and requested epoch. */
static int rendezvous(Child service,U era,int loss) {
    U names[2],replies[2];
    for(U i=0;i<2;i++) {
        Buffer b;
        if(!receive_child(&b,service,REGISTER_ID,era) || b.word[10]!=i+1 ||
           b.word[12]!=service.pid) return 0;
        names[i]=b.word[7];
        control(&b,b.h.remote,0,LOOKUP,i+1,clients[i].pid,era);
        b.body.offset=books[i].committed;
        b.body.length=books[i].canceled;
        if(transfer(&b,SEND|QUEUE_CALL,0,0)) return 0;
    }
    if(names[0]==names[1]) return 0;
    for(U i=0;i<2;i++) {
        Buffer b;
        if(!receive_child(&b,clients[i],CONTROL_ID,era) || b.body.op!=LOOKUP ||
           b.body.sequence!=i+1) return 0;
        replies[i]=b.h.remote;
    }
    line(loss==2?"GAP service=":loss?"TX service=":"REC service=",service.pid," epoch=",era," ready=",2);
    for(U i=0;i<2;i++) {
        Buffer b;
        pass_endpoint(&b,replies[i],0,names[i],i+1,era,service.pid);
        if(transfer(&b,SEND|QUEUE_CALL,1,0)) return 0;
    }
    return 1;
}
/* A worker cannot acknowledge submission or completion to a client until
 * the corresponding transition is recorded outside the worker process. */
static int journal(Child service,U era) {
    for(U count=0;count<40;count++) {
        Buffer b;
        if(!receive_child(&b,service,CONTROL_ID,era)) return 0;
        U owner=b.body.sequence,op=b.body.op,id=b.body.fence;
        if(owner<1 || owner>2 || note(books+owner-1,op,id)) return 0;
        int crash_point=era==1 && books[0].pending==2 && books[1].pending==2;
        if(crash_point) {
            if(books[0].committed!=1 || books[1].committed!=1) return 0;
            line("REC pending A=",2," B=",2," committed=",1);
        }
        control(&b,b.h.remote,0,op,owner,id,era);
        if(transfer(&b,SEND|QUEUE_CALL,0,0)) return 0;
        if(crash_point) return 1;
        /* Final IDs 1 and 3..10 committed. ID 2 stays canceled. */
        if(era==2 && books[0].committed==0x3fd && books[1].committed==0x3fd) return 1;
    }
    return 0;
}
#include "tx_supervisor.h"
#include "gpu_evidence.h"
#include "gap_supervisor.h"
int main(int argc,char **argv) {
    if(!init_output(argc,argv)) return 1;
    if(argc==3 && argv[2][0]=='g') return gap_supervisor(argv[1]);
    if(argc==3 && argv[2][0]=='l') return loss_supervisor(argv[1]);
    REQUIRE(spawn_child(clients,argv[1],"/bin/gpuclient","superA"));
    REQUIRE(spawn_child(clients+1,argv[1],"/bin/gpuclient","superB"));
    line("REC supervisor=",pid_self()," A=",clients[0].pid," B=",clients[1].pid);
    U result=0,old=0;
    for(U era=1;era<=2;era++) {
        Child worker;
        REQUIRE(spawn_child(&worker,argv[1],"/bin/gpusvc",era==1?"worker1":"worker2"));
        REQUIRE(worker.pid!=old && rendezvous(worker,era,0));
        REQUIRE(journal(worker,era));
        REQUIRE(reap(worker,&result));
        if(era==1) {
            REQUIRE((result&127)==6);
            old=worker.pid;
            for(U i=0;i<2;i++) lost_service(books+i);
            line("REC reaped=",old," signal=",result&127," canceled=",2);
        } else REQUIRE(!result);
    }
    for(U i=0;i<2;i++) {
        REQUIRE(reap(clients[i],&result) && !result);
        REQUIRE(books[i].committed==0x3fd && books[i].canceled==2 && !books[i].pending);
    }
    line("REC PASS committed=",18," canceled=",2," clients=",2);
    return 0;
}
