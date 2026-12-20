/* One port set for both data channels and two private notification rights.
 * Each new receive right gets exactly one MAKE_SEND (its bootstrap port).
 * The launcher must drop its copy or the kernel will never report zero senders. */
enum { PORT_SET=3, NO_SENDERS=70 };
static int watch(U set,Peer *p,char *fd,char *mode) {
    if(!launch(p,fd,mode)) return 0;
    p->notify=receive_port();
    if(!p->notify) return 0;
    last=trap8(-22,task(),p->port,set,0,0,0,0,0);
    if(last) return 0;
    last=trap8(-22,task(),p->notify,set,0,0,0,0,0);
    if(last) return 0;
    U previous=0;
    last=trap8(-77,task(),p->port,NO_SENDERS,1,p->notify,MAKE_ONCE,(long)&previous,0);
    return !last && !previous && special(SET_SPECIAL,0);
}
static int drop(U name,U kind) {
    last=trap8(-19,task(),name,kind,-1,0,0,0,0);
    return !last;
}
/* A NO_SENDERS notification indicates a disconnected channel. Only wait4
 * can distinguish a signal from a clean exit. Never poll a connected PID. */
static int reap_notified(Peer *p,U *status) {
    if(!p->notified || p->reaped) return 0;
    long pid=syscall6(7,p->pid,(long)status,1,0,0,0);
    if(!pid) return 0;
    if(pid!=(long)p->pid) {last=(U)-pid;return -1;}
    if(!drop(p->port,1) || !drop(p->notify,1)) return -1;
    p->reaped=1;
    return 1;
}
static int run_port_set(char *fd) {
    U set=allocate_right(PORT_SET);
    REQUIRE(set);
    Peer first={.gpu=pair},second={.gpu=pair},b={.gpu=pair+1};
    Peer *a=&first;
    REQUIRE(watch(set,a,fd,"Partial") && watch(set,&b,fd,"Loop"));
    line("PSET service=",pid_self()," A=",a->pid," B=",b.pid);

    Event old={0};
    Ack old_ack={0};
    Message held;
    U idle=0,gate=0,notices=0,stale=0,released=0;
    U lost=0,spawn=0,finished=0;
    int restarting=0;
    /* Delay only A's first submit response and the replacement's HELLO.
     * B never waits on a restart barrier. Check real progress at each phase. */
    for(unsigned turns=0;turns<10000 && !b.reaped;turns++) {
        Buffer buf;
        U rc=transfer_ms(&buf,RECEIVE,0,set,10);
        if(!rc) {
            idle=0;
            U port=buf.h.local;
            Peer *p=(port==a->port || port==a->notify)?a:&b;
            REQUIRE((port==p->port || port==p->notify) && !p->notified);
            if(port==p->notify) {
                REQUIRE(buf.h.id==NO_SENDERS && !buf.h.remote);
                REQUIRE(audit_pid(&buf,36)==0 && buf.word[8]==1);
                p->notified=1;
                notices++;
                if(!p->closed) {
                    REQUIRE(p==&first && p->seq==11 && !gate && status(p->gpu,1)==PENDING);
                    REQUIRE(p->bounds==4 && p->changed==1 && p->denied==2);
                    REQUIRE(p->gpu->issued==1 && !p->gpu->retired);
                    line("SHM bounds=",p->bounds," changed=",p->changed," denied=",p->denied);
                    lost=b.reads;
                    line("PSET no-senders A=",p->pid," count=",buf.word[8]," B=",lost);
                    old=capture_event(p->gpu);
                    REQUIRE(!disconnect_gpu(p->gpu,&old_ack));
                    REQUIRE(status(p->gpu,1)==CANCELED && p->gpu->epoch==2);
                }
            } else {
                Message m;
                REQUIRE(accept_request(p,&m,&buf) && dispatch(p,&m));
                if(p==&second && m.op==SUBMIT && m.fence==2) {
                    REQUIRE(deliver(p->gpu,old)==STALE && acknowledge(p->gpu,old_ack)==STALE);
                    REQUIRE(status(p->gpu,2)==PENDING);
                    stale+=2;
                }
                if(p==&second && m.code==BAD_FENCE) {
                    REQUIRE(m.fence==1 && status(p->gpu,2)==PENDING);
                    stale++;
                }
                if(p==&b && m.op==WAIT_READ && !m.code && second.reaped &&
                   b.reads>=16 && b.reads>=finished+4) m.code=FINISHED;
                if(!m.code && ((p==&first && m.op==SUBMIT) || (p==&second && m.op==HELLO))) {
                    REQUIRE(!gate);
                    held=m;
                    gate=p==&first?2:spawn+2;
                } else REQUIRE(answer(p,&m));
            }
        } else REQUIRE(rc==RCV_TIMED_OUT && ++idle<=100);

        if(gate && b.reads>=gate) {
            if(a==&second) line("PSET hello A=",a->audit," epoch=",a->gpu->epoch," B=",b.reads);
            REQUIRE(answer(a,&held));
            gate=0;
        }
        U result=0;
        int done=reap_notified(a,&result);
        REQUIRE(done>=0);
        if(done && !a->closed) {
            REQUIRE(a==&first && (result&127)==6 && !a->gpu->mem.faults);
            Command *partial=a->pages.ring+1;
            REQUIRE(get_word(&partial->version)==3 && get_word(&partial->index)==9);
            REQUIRE(!get_word(&partial->seal) && !get_word(&a->pages.status->completed));
            line("SHM partial version=",get_word(&partial->version)," issued=",a->gpu->issued," completed=",0);
            restarting=1;
            line("PSET reaped A=",a->pid," signal=",result&127," canceled=",1);
        } else if(done) {
            REQUIRE(a==&second && !result && a->reads==8 && a->bad_fence==1 && a->gpu->epoch==2);
            REQUIRE(!a->gpu->mem.faults && status(a->gpu,9)==SIGNALED);
            REQUIRE(a->wrong_epoch==1 && a->seq==28 && get_word(&a->pages.status->completed)==9);
            line("SHM fresh epoch=",a->gpu->epoch," stale=",a->wrong_epoch," fence=",9);
            Ack ack;
            REQUIRE(!disconnect_gpu(a->gpu,&ack) && ack.gen==2 && !free_gpu(a->gpu,ack) && release_pages(&a->pages));
            released++;
            finished=b.reads;
            line("PSET closed A=",a->pid," reads=",a->reads," B=",finished);
        }
        if(restarting && b.reads>=lost+2) {
            restarting=0;
            REQUIRE(!free_gpu(a->gpu,old_ack) && release_pages(&a->pages));
            released++;
            REQUIRE(!reopen_gpu(a->gpu));
            a=&second;
            REQUIRE(watch(set,a,fd,"Replacement"));
            REQUIRE(a->pid!=first.pid && a->port!=first.port && a->notify!=first.notify);
            Entry *e=lookup_page(&a->gpu->mem,BASE);
            REQUIRE(e && e->generation==2);
            spawn=b.reads;
            line("PSET spawn A=",a->pid," gen=",e->generation," B=",spawn);
        }
        done=reap_notified(&b,&result);
        REQUIRE(done>=0);
        if(done) {
            REQUIRE(b.closed && !result && second.reaped && b.reads>=finished+4 && b.reads>=16);
            REQUIRE(b.gpu->epoch==1 && b.gpu->retired==b.reads && !b.gpu->mem.faults);
            REQUIRE(b.bad_index==1 && b.bad_fence==1 && b.seq==3*b.reads+4);
            Ack ack;
            REQUIRE(get_word(&b.pages.status->completed)==b.reads);
            REQUIRE(!disconnect_gpu(b.gpu,&ack) && !free_gpu(b.gpu,ack) && release_pages(&b.pages));
            released++;
            line("PSET closed B=",b.pid," reads=",b.reads," epoch=",b.gpu->epoch);
        }
    }
    REQUIRE(b.reaped && notices==3 && stale==3 && released==3 && !gate);
    REQUIRE(!lookup_page(&a->gpu->mem,BASE) && !lookup_page(&b.gpu->mem,BASE));
    REQUIRE(shared.before==0x610a && shared.after==0x610b);
    REQUIRE(drop(set,PORT_SET));
    REQUIRE(!first.pages.ring && !second.pages.ring && !b.pages.ring);
    line("SHM PASS pages=",2*notices," unmapped=",2*released," payload=",
         sizeof(Message)-sizeof(Head)-7*sizeof(U));
    line("PSET PASS notices=",notices," stale=",stale," released=",released);
    return 0;
}
