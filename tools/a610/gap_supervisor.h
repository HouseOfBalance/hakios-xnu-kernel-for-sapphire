/* Two requests per owner survive the first worker only as reservations.
 * This journal never accepts proofs over a client or worker RPC. */
static Record reservations[2][2];
static int gap_grant(Child c,U era,U op,U memory) {
    Buffer b;
    if(!receive_child(&b,c,CONTROL_ID,era) || b.body.op!=op) return 0;
    pass_endpoint(&b,b.h.remote,0,memory,0,era,c.pid);
    b.word[9]=COPY_SEND<<16;
    return !transfer(&b,SEND|QUEUE_CALL,1,0);
}
static int gap_journal(Child c,U era,const Witnesses *w,Executions *actual) {
    for(U n=0;n<64;n++) {
        Buffer b;
        if(!receive_child(&b,c,CONTROL_ID,era)) return 0;
        U owner=b.body.sequence,op=b.body.op,id=b.body.fence;
        U x=b.body.offset,y=b.body.length;
        /* FINISH closes the control session and carries no request ID. */
        if(op==FINISH) {
            if(era!=2 || owner!=1 || id || x || y) return 0;
            control(&b,b.h.remote,0,op,owner,0,era);
            return !transfer(&b,SEND|QUEUE_CALL,0,0);
        }
        if(owner<1 || owner>2 || !id || id>2) return 0;
        Record *r=&reservations[owner-1][id-1];
        U count=get_word(&actual->count[owner-1][id-1]);
        control(&b,b.h.remote,0,op,owner,id,era);
        if(era==1) {
            if(op!=RESERVE || r->state || x>=1024) return 0;
            *r=(Record){owner,id,era,x,y,0,0,SUBMITTED};
        } else if(op==FETCH || op==RECONCILE) {
            if(x!=owner) b.body.code=NO_ACCESS;
            else if(y!=era) b.body.code=WRONG_EPOCH;
            else if(op==RECONCILE) {
                b.body.code=reconcile(r,&w->row[owner-1][id-1],count);
            } else if(r->state==PROVEN && r->fence==id) {
                b.body.offset=r->era;
                b.body.length=r->value;
            } else b.body.code=r->state;
        } else if(op==REISSUE) {
            if(r->state==RETRY_ALLOWED && count) r->state=INDETERMINATE;
            b.body.code=permit(r,era,x,y);
        } else if(op==COMMIT) {
            if(x!=id || count!=1 || !commit_retry(r,era,id,y)) return 0;
        } else return 0;
        if(transfer(&b,SEND|QUEUE_CALL,0,0)) return 0;
        if(era==1 && n==3) return 1;
    }
    return 0;
}
static int gap_supervisor(char *fd) {
    Wide counter_va,proof_va;
    U counters=export_page(&counter_va,PROT_RW),proofs=export_page(&proof_va,PROT_RW);
    REQUIRE(counters && proofs && proofs!=counters);
    Executions *actual=(Executions*)counter_va;
    Witnesses *w=(Witnesses*)proof_va;
    REQUIRE(spawn_child(clients,fd,"/bin/gpuclient","gapA"));
    REQUIRE(spawn_child(clients+1,fd,"/bin/gpuclient","gapB"));
    line("GAP supervisor=",pid_self()," A=",clients[0].pid," B=",clients[1].pid);
    U result=0,old=0;
    for(U era=1;era<=2;era++) {
        Child service;
        REQUIRE(spawn_child(&service,fd,"/bin/gpusvc",era==1?"gap1":"gap2"));
        REQUIRE(service.pid!=old && rendezvous(service,era,2));
        REQUIRE(gap_grant(service,era,COUNTERS,counters));
        if(era==1) REQUIRE(gap_grant(service,era,PROOFS,proofs));
        REQUIRE(gap_journal(service,era,w,actual) && reap(service,&result));
        if(era==1) {
            REQUIRE((result&127)==6);
            old=service.pid;
            for(U i=0;i<2;i++) for(U j=0;j<2;j++)
                REQUIRE(lose_worker(&reservations[i][j]));
            line("GAP reaped=",old," signal=",result&127," uncertain=",4);
            /* Inject missing and corrupt evidence only after the old writer
             * has exited. The replacement receives no right to this page. */
            REQUIRE(w->row[1][0].phase==E_DONE && w->row[1][1].phase==E_DONE);
            w->row[1][0]=(Proof){0};
            w->row[1][1].checksum^=1;
            REQUIRE(!trap8(-18,task(),proofs,0,0,0,0,0,0));
            REQUIRE(!trap8(-14,task(),proof_va,REGION,1,PROT_R,0,0,0));
        } else REQUIRE(!result);
        for(U i=0;i<2;i++) {
            for(U j=0;j<16;j++) {
                U expected=j<2 && !(era==1 && i==0 && j==1);
                REQUIRE(get_word(&actual->count[i][j])==expected);
            }
            line(era==1?"GAP before owner=":"GAP after owner=",i+1,
                 " id1=",get_word(&actual->count[i][0])," id2=",get_word(&actual->count[i][1]));
        }
    }
    for(U i=0;i<2;i++) {
        REQUIRE(reap(clients[i],&result) && !result);
        REQUIRE(reservations[0][i].state==PROVEN && reservations[0][i].era==i+1);
        REQUIRE(reservations[1][i].state==INDETERMINATE && !reservations[1][i].fence);
    }
    REQUIRE(!trap8(-18,task(),counters,0,0,0,0,0,0));
    REQUIRE(!trap8(-12,task(),proof_va,REGION,0,0,0,0,0));
    REQUIRE(!trap8(-12,task(),counter_va,REGION,0,0,0,0,0));
    REQUIRE(!copy_word(proof_va,(Wide)&result) && last==1);
    REQUIRE(!copy_word(counter_va,(Wide)&result) && last==1);
    line("GAP PASS proven=",1," retried=",1," locked=",2);
    return 0;
}
