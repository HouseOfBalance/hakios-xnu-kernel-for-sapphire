/* The counter memory object is independent of the private receipt tables.
 * Both workers map the same object and only PM4 execute increments it. */
static Receipt receipts[2][16];
static int tx_journal(Child c,U era,U memory) {
    Buffer b;
    if(!receive_child(&b,c,CONTROL_ID,era) || b.body.op!=COUNTERS) return 0;
    pass_endpoint(&b,b.h.remote,0,memory,0,era,pid_self());
    b.word[9]=COPY_SEND<<16; /* retain the entry across worker death */
    if(transfer(&b,SEND|QUEUE_CALL,1,0)) return 0;
    for(U n=0;n<64;n++) {
        if(!receive_child(&b,c,CONTROL_ID,era)) return 0;
        U owner=b.body.sequence,op=b.body.op,id=b.body.fence;
        U x=b.body.offset,value=b.body.length;
        if(owner<1 || owner>2) return 0;
        Ledger *l=books+owner-1;
        Receipt *r=receipts[owner-1];
        control(&b,b.h.remote,0,op,owner,id,era);
        if(op==FETCH) {
            Receipt found;
            b.body.code=tx_query(l,r,owner,x,era,value,id,&found);
            b.body.offset=found.origin;
            b.body.length=found.value;
            if(!b.body.code && found.fence!=id) return 0;
        } else if(op!=FINISH) {
            b.body.code=tx_update(l,r,op,era,id,x,value);
        }
        if(transfer(&b,SEND|QUEUE_CALL,0,0)) return 0;
        if(era==1 && books[0].pending==2 && books[1].pending==2)
            return books[0].committed==1 && books[1].committed==1;
        if(op==FINISH) return era==2;
    }
    return 0;
}
static int loss_supervisor(char *fd) {
    Wide addr;
    U memory=export_page(&addr,PROT_RW);
    REQUIRE(memory);
    Executions *actual=(Executions*)addr;
    REQUIRE(spawn_child(clients,fd,"/bin/gpuclient","lossA"));
    REQUIRE(spawn_child(clients+1,fd,"/bin/gpuclient","lossB"));
    line("TX supervisor=",pid_self()," A=",clients[0].pid," B=",clients[1].pid);
    U result=0,old=0,unique=0,duplicates=0;
    for(U era=1;era<=2;era++) {
        Child service;
        REQUIRE(spawn_child(&service,fd,"/bin/gpusvc",era==1?"loss1":"loss2"));
        REQUIRE(service.pid!=old && rendezvous(service,era,1));
        REQUIRE(tx_journal(service,era,memory));
        REQUIRE(reap(service,&result));
        if(era==1) {
            REQUIRE((result&127)==6);
            old=service.pid;
            for(U i=0;i<2;i++) lost_service(books+i);
            line("TX reaped=",old," signal=",result&127," canceled=",2);
        } else REQUIRE(!result);
        for(U i=0;i<2;i++) {
            REQUIRE(books[i].committed==(era==1?1u:3u) && !books[i].pending);
            REQUIRE(books[i].canceled==(era==1?2u:0u));
            for(U j=0;j<16;j++) {
                U count=get_word(&actual->count[i][j]);
                REQUIRE(count==(j<era));
                if(era==2 && count) {unique++;duplicates+=count-1;}
            }
            line(era==1?"TX before owner=":"TX after owner=",i+1,
                 " id1=",get_word(&actual->count[i][0])," id2=",get_word(&actual->count[i][1]));
        }
    }
    for(U i=0;i<2;i++) REQUIRE(reap(clients[i],&result) && !result);
    REQUIRE(!trap8(-18,task(),memory,0,0,0,0,0,0));
    REQUIRE(!trap8(-12,task(),addr,REGION,0,0,0,0,0));
    REQUIRE(!copy_word(addr,(Wide)&result) && last==1);
    line("TX PASS unique=",unique," duplicates=",duplicates," pending=",books[0].pending|books[1].pending);
    return 0;
}
