/* Worker mode of gpusvc. No client is its child and no receive right for
 * a service endpoint survives the death of this task. */
#include "gpu_control.h"
typedef struct { U parent,bootstrap,reply,era; } Link;
static int register_port(Link link,Peer *p,U set,Ledger *book) {
    U owner=p->gpu->mem.asid;
    p->port=receive_port();
    if(!p->port || trap8(-22,task(),p->port,set,0,0,0,0,0)) return 0;
    Buffer b;
    pass_endpoint(&b,link.bootstrap,link.reply,p->port,owner,link.era,pid_self());
    if(!send_receive(&b,1,link.reply,ACK_ID,link.parent)) return 0;
    Message *m=&b.body;
    if(m->op!=LOOKUP || m->sequence!=owner || m->epoch!=link.era || m->fence<2) return 0;
    p->pid=m->fence;
    if(!book) {
        /* Unresolved reservations are not old commits or cancellations. */
        p->gpu->epoch=link.era;
        return !m->offset && !m->length && !p->gpu->issued && !p->gpu->retired;
    }
    *book=(Ledger){m->offset,m->length,0};
    if(book->committed!=(link.era==1?0u:1u) || book->canceled!=(link.era==1?0u:2u)) return 0;
    Device *d=p->gpu;
    if(d->issued || d->retired || d->power.busy || d->mem.faults) return 0;
    /* Reserve old IDs without reconstructing any old queue entries. */
    U high=0;
    while(high<16 && admit(book,high+1)) high++;
    d->issued=d->retired=high;
    d->epoch=link.era;
    return 1;
}
static int record_event(Link link,Ledger *book,U owner,U op,U id) {
    Buffer b;
    control(&b,link.bootstrap,link.reply,op,owner,id,link.era);
    if(!send_receive(&b,0,link.reply,ACK_ID,link.parent)) return 0;
    Message *m=&b.body;
    return m->op==op && m->sequence==owner && m->fence==id && m->epoch==link.era &&
           !note(book,op,id);
}
static int worker(U era) {
    Link link={syscall6(39,0,0,0,0,0,0),special(GET_SPECIAL,0),receive_port(),era};
    U set=allocate_right(PORT_SET);
    REQUIRE(link.bootstrap && link.reply && set);
    Peer peers[2]={{.gpu=pair},{.gpu=pair+1}};
    Ledger books[2];
    for(U i=0;i<2;i++) REQUIRE(register_port(link,peers+i,set,books+i));
    U committed=0,canceled=0,inflight=0;
    for(U n=0;n<100;n++) {
        Buffer buf;
        REQUIRE(!transfer(&buf,RECEIVE,0,set));
        U i=buf.h.local==peers[0].port?0:1;
        Peer *p=peers+i;
        Message m;
        REQUIRE(accept_request(p,&m,&buf) && !m.code);
        if(m.epoch==era && (m.op==STAGE || m.op==SUBMIT)) {
            m.code=admit(books+i,m.fence);
            if(m.code==ALREADY_DONE) committed++;
            if(m.code==WAS_CANCELED) canceled++;
            if(m.code==IN_FLIGHT) inflight++;
        }
        if(!m.code) REQUIRE(dispatch(p,&m));
        if(!m.code && (m.op==SUBMIT || m.op==WAIT_READ))
            REQUIRE(record_event(link,books+i,i+1,m.op==SUBMIT?RESERVE:COMMIT,m.fence));
        REQUIRE(answer(p,&m));
        if(era==1 && books[0].pending==2 && books[1].pending==2) {
            for(U j=0;j<2;j++) {
                REQUIRE(status(pair+j,2)==PENDING && pair[j].power.busy && pair[j].retired==1);
                REQUIRE(peers[j].reads==1 && get_word(&peers[j].pages.status->completed)==1);
            }
            line("REC crash pending=",2," retired=",pair[0].retired+pair[1].retired,NULL,0);
            /* Deliberately die without CLOSE, fence delivery or unmapping. */
            syscall6(37,pid_self(),6,1,0,0,0);
            return fail_at(__LINE__,6);
        }
        if(peers[0].closed && peers[1].closed) break;
    }
    U stale=0,reads=0;
    for(U i=0;i<2;i++) {
        Peer *p=peers+i;
        Device *d=p->gpu;
        REQUIRE(p->closed && p->reads==8 && p->wrong_epoch==2 && !books[i].pending);
        REQUIRE(d->issued==10 && d->retired==10 && !d->mem.faults && !d->power.busy);
        REQUIRE(status(d,1)==EXPIRED && status(d,2)==EXPIRED);
        REQUIRE(books[i].committed==0x3fd && books[i].canceled==2);
        reads+=p->reads; stale+=p->wrong_epoch;
        Ack ack;
        REQUIRE(!disconnect_gpu(d,&ack) && !free_gpu(d,ack) && release_pages(&p->pages));
        REQUIRE(drop(p->port,1));
    }
    REQUIRE(drop(set,PORT_SET) && committed==4 && canceled==2 && inflight==2);
    line("REC reject stale=",stale," committed=",committed," canceled=",canceled);
    line("REC fresh reads=",reads," duplicates=",reads-16," pending=",books[0].pending|books[1].pending);
    return 0;
}
