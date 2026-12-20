/* A and B issue the same requests. Only A's second, positively queued
 * job may run. Both clients probe before and after reconciliation. */
static int gap_queries(U owner,Pages *p,U a,U b) {
    publish_slot(p->ring,1,7,a);
    publish_slot(p->ring+1,2,8,b);
    for(U id=1;id<=2;id++) {
        REQUIRE(request(FETCH,owner,0,id,UNCERTAIN));
        REQUIRE(request(REISSUE,(id-1)*16,16,id,UNCERTAIN));
    }
    REQUIRE(!get_word(&p->status->completed));
    REQUIRE(request(RECONCILE,3-owner,0,1,NO_ACCESS));
    epoch=1;
    REQUIRE(request(RECONCILE,owner,0,1,WRONG_EPOCH));
    epoch=2;
    for(U i=0;i<2;i++) {
        U decision=owner==2?INDETERMINATE:(i?RETRY_ALLOWED:PROVEN);
        REQUIRE(request(RECONCILE,owner,0,i+1,decision));
        REQUIRE(request(RECONCILE,owner,0,i+1,decision));
    }
    if(owner==1) {
        REQUIRE(request(FETCH,owner,0,1,0));
        REQUIRE(get_word(&p->status->completed)==1 && get_word(&p->status->origin)==1 &&
                get_word(&p->status->value)==a);
        REQUIRE(request(REISSUE,0,16,1,PROVEN));
        REQUIRE(request(FETCH,owner,0,2,RETRY_ALLOWED));
        publish_slot(p->ring+1,2,8,b+1);
        REQUIRE(request(REISSUE,16,16,2,BAD_RETRY));
        publish_slot(p->ring+1,2,8,b);
        REQUIRE(request(REISSUE,16,16,2,0));
        REQUIRE(request(REISSUE,16,16,2,PROVEN));
        REQUIRE(request(FETCH,owner,0,2,0));
        REQUIRE(get_word(&p->status->completed)==2 && get_word(&p->status->origin)==2 &&
                get_word(&p->status->value)==b);
        line("GAP A pid=",pid_self()," restored=",a," retried=",b);
    } else {
        for(U i=0;i<2;i++) {
            REQUIRE(request(FETCH,owner,0,i+1,INDETERMINATE));
            REQUIRE(request(REISSUE,16*i,16,i+1,INDETERMINATE));
            REQUIRE(!get_word(&p->status->completed) && !get_word(&p->status->value));
        }
        line("GAP B pid=",pid_self()," missing=",1," corrupt=",1);
    }
    REQUIRE(release_pages(p) && request(CLOSE,0,0,0,0));
    return 0;
}
