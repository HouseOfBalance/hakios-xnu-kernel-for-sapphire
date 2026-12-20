/* No result or completion RPC in epoch one. Publish device-side evidence
 * only after a signaled fence and a successful physical readback. */
static int gap_batch(Link l,Peer *p,Message *m) {
    Device *d=p->gpu;
    U owner=d->mem.asid;
    if(!p->pages.ring || d->issued || m->epoch!=1 || m->offset || m->length!=32 || m->fence!=1)
        return 0;
    Snapshot s[2];
    for(U i=0;i<2;i++)
        if(snapshot(p->pages.ring,16*i,16,i+1,s+i)) return 0;
    for(U i=0;i<2;i++) {
        Message ack;
        Addr ticket;
        if(!tx_rpc(l,owner,RESERVE,i+1,s[i].index,s[i].value,&ack) || ack.code) return 0;
        if(submit_checked(d,BASE+4*s[i].index,s[i].value,1,&ticket) || ticket!=i+1) return 0;
        proof_queued(d->proofs+i,owner,i+1,l.era,s[i].index,s[i].value);
    }
    for(U i=0;i<owner;i++) {
        U value;
        if(read_fence(d,s[i].index,i+1,&value) || value!=s[i].value || status(d,i+1)!=SIGNALED)
            return 0;
        proof_done(d->proofs+i,i+1,value);
    }
    return 1;
}
