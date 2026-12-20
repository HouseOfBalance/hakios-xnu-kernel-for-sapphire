/* The first epoch never publishes a result to the client. In the second,
 * FETCH obtains the original value and fence from the parent, not the ring. */
static int tx_rpc(Link l,U owner,U op,U id,U x,U value,Message *out) {
    Buffer b;
    control(&b,l.bootstrap,l.reply,op,owner,id,l.era);
    b.body.offset=x; b.body.length=value;
    if(!send_receive(&b,0,l.reply,ACK_ID,l.parent)) return 0;
    *out=b.body;
    return out->sequence==owner && out->op==op && out->fence==id && out->epoch==l.era;
}
static int tx_batch(Link link,Peer *p,Message *m) {
    Device *d=p->gpu;
    U owner=d->mem.asid;
    if(m->epoch!=1 || m->offset || m->length!=2*sizeof(Command) || m->fence!=1 ||
       !p->pages.ring || d->issued) return 0;
    Snapshot s[2];
    for(U j=0;j<2;j++)
        if(snapshot(p->pages.ring,j*16,16,j+1,s+j)) return 0;
    Message ack;
    if(!tx_rpc(link,owner,RESERVE,1,s[0].index,s[0].value,&ack) || ack.code) return 0;
    /* Both jobs are real pinned queue entries. Only the head is executed. */
    for(U j=0;j<2;j++) {
        Addr ticket;
        if(submit_checked(d,BASE+4*s[j].index,s[j].value,1,&ticket) || ticket!=j+1) return 0;
    }
    U got;
    if(read_fence(d,s[0].index,1,&got) || got!=s[0].value) return 0;
    if(!tx_rpc(link,owner,COMMIT,1,1,got,&ack) || ack.code) return 0;
    return tx_rpc(link,owner,RESERVE,2,s[1].index,s[1].value,&ack) && !ack.code;
}
static int tx_recover(Link l,Peer *p,Message *m) {
    Device *d=p->gpu;
    U owner=d->mem.asid,id=m->fence;
    Message ack;
    if(!p->pages.ring || p->closed) return 0;
    Completion *page=p->pages.status;
    if(m->op==FETCH || m->op==RECONCILE) {
        if(!tx_rpc(l,owner,m->op,id,m->offset,m->epoch,&ack)) return 0;
        m->code=ack.code;
        if(!m->code) {
            put_word(&page->value,ack.length);
            put_word(&page->origin,ack.offset);
            put_word(&page->completed,ack.fence);
        }
        return 1;
    }
    if(m->op!=REISSUE) return 0;
    if(m->epoch!=l.era) {m->code=WRONG_EPOCH;return 1;}
    Snapshot s;
    m->code=snapshot(p->pages.ring,m->offset,m->length,id,&s);
    if(m->code) return 1;
    if(!tx_rpc(l,owner,REISSUE,id,s.index,s.value,&ack)) return 0;
    m->code=ack.code;
    if(m->code) return 1;
    U ticket,got;
    if(enqueue_word(d,s.index,s.value,&ticket) || ticket!=id ||
       read_fence(d,s.index,id,&got) || got!=s.value) return 0;
    if(!tx_rpc(l,owner,COMMIT,id,ticket,got,&ack) || ack.code) return 0;
    put_word(&page->value,got);
    put_word(&page->origin,l.era);
    put_word(&page->completed,id);
    p->reads++;
    return 1;
}
#include "gap_batch.h"
static int loss_worker(U era,int gap) {
    Link l={syscall6(39,0,0,0,0,0,0),special(GET_SPECIAL,0),receive_port(),era};
    U set=allocate_right(PORT_SET);
    REQUIRE(l.bootstrap && l.reply && set);
    Peer peers[2]={{.gpu=pair},{.gpu=pair+1}};
    for(U i=0;i<2;i++) {
        Ledger book;
        REQUIRE(register_port(l,peers+i,set,gap?0:&book));
        /* Request 2 is eligible for explicit replay after authorization. */
        if(era==2 && (!gap || !i)) pair[i].issued=pair[i].retired=1;
    }
    Buffer b;
    control(&b,l.bootstrap,l.reply,COUNTERS,1,0,era);
    REQUIRE(send_receive(&b,0,l.reply,ENDPOINT_ID,l.parent));
    REQUIRE(!b.word[10] && b.word[11]==era && b.word[12]==(gap?pid_self():l.parent));
    Wide addr=0x140300000ULL;
    REQUIRE(map_entry(b.word[7],addr,PROT_RW));
    REQUIRE(!trap8(-18,task(),b.word[7],0,0,0,0,0,0));
    Executions *actual=(Executions*)addr;
    for(U i=0;i<2;i++) pair[i].executions=actual->count[i];
    if(gap && era==1) {
        control(&b,l.bootstrap,l.reply,PROOFS,1,0,era);
        REQUIRE(send_receive(&b,0,l.reply,ENDPOINT_ID,l.parent));
        REQUIRE(!b.word[10] && b.word[11]==1 && b.word[12]==pid_self());
        Wide proof_va=addr+REGION;
        REQUIRE(map_entry(b.word[7],proof_va,PROT_RW));
        REQUIRE(!trap8(-18,task(),b.word[7],0,0,0,0,0,0));
        for(U i=0;i<2;i++) pair[i].proofs=((Witnesses*)proof_va)->row[i];
    }
    U early=0,locked=0;
    U held=0,wrong=0,stale=0,missing=0,replayed=0,changed=0;
    for(U n=0;n<64;n++) {
        REQUIRE(!transfer(&b,RECEIVE,0,set));
        Peer *p=peers+(b.h.local!=peers[0].port);
        Message m;
        REQUIRE(accept_request(p,&m,&b) && !m.code);
        if(m.op==HELLO || m.op==CLOSE) REQUIRE(dispatch(p,&m));
        else if(era==1) {
            REQUIRE(m.op==PAIR_CALL && (gap?gap_batch(l,p,&m):tx_batch(l,p,&m)));
            /* Retain both unused send-once rights until process death. */
            if(++held!=2) continue;
            for(U i=0;i<2;i++) {
                REQUIRE(status(pair+i,1)==SIGNALED && status(pair+i,2)==(gap && i?SIGNALED:PENDING));
                REQUIRE(!get_word(&peers[i].pages.status->completed));
                REQUIRE(get_word(&actual->count[i][0])==1 && get_word(&actual->count[i][1])==(gap && i));
            }
            if(gap) line("GAP crash writes=",3," queued=",1," commits=",0);
            else line("TX crash committed=",2," pending=",2," replies=",0);
            syscall6(37,pid_self(),6,1,0,0,0);
            return fail_at(__LINE__,6);
        } else {
            REQUIRE(tx_recover(l,p,&m));
            early+=m.op==REISSUE && m.code==UNCERTAIN;
            locked+=m.op==REISSUE && m.code==INDETERMINATE;
            wrong+=m.code==NO_ACCESS; stale+=m.code==WRONG_EPOCH;
            missing+=m.code==BAD_ID; replayed+=m.code==ALREADY_DONE;
            changed+=m.code==CHANGED;
        }
        REQUIRE(answer(p,&m));
        if(peers[0].closed && peers[1].closed) break;
    }
    for(U i=0;i<2;i++) {
        Peer *p=peers+i;
        REQUIRE(p->closed && p->reads==!(gap && i) && !pair[i].mem.faults);
        REQUIRE(status(pair+i,1)==EXPIRED && status(pair+i,2)==(gap && i?EXPIRED:SIGNALED));
        Ack ack;
        REQUIRE(!disconnect_gpu(pair+i,&ack) && !free_gpu(pair+i,ack) && release_pages(&p->pages));
        REQUIRE(drop(p->port,1));
    }
    REQUIRE(wrong==2 && stale==2);
    if(gap) {
        REQUIRE(early==4 && locked==2);
        line("GAP denied early=",early," locked=",locked," invalid=",wrong+stale);
    } else {
        REQUIRE(missing==2 && replayed==4 && changed==2);
        line("TX denied owner=",wrong," epoch=",stale," missing=",missing);
        line("TX blocked committed=",replayed," changed=",changed,NULL,0);
    }
    REQUIRE(!trap8(-12,task(),addr,REGION,0,0,0,0,0) && drop(set,PORT_SET));
    Message ack;
    REQUIRE(tx_rpc(l,1,FINISH,0,0,0,&ack) && !ack.code);
    return 0;
}
