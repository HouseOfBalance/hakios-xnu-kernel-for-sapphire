/* One unanswered batch per client: a committed first word and a second
 * queued word. Neither value is published to the original fence page. */
#include "gap_client.h"
static int loss_client(U owner,int gap) {
    U registry=service,parent=server_pid;
    REQUIRE(locate(registry,parent,owner,1));
    U old=service,old_pid=server_pid;
    U notify=receive_port(),previous=0;
    REQUIRE(notify && !trap8(-77,task(),old,DEAD_NAME,0,notify,MAKE_ONCE,(long)&previous,0));
    REQUIRE(!previous);
    Pages pages;
    REQUIRE(open_session(&pages,owner));
    U a=owner*100+1,b=owner*100+2;
    publish_slot(pages.ring,1,7,a);
    publish_slot(pages.ring+1,2,8,b);
    Buffer msg;
    msg.body=(Message){{COPY_SEND|(MAKE_ONCE<<8),sizeof(Message),old,reply,0,REQ_ID},
        ++serial,PAIR_CALL,0,32,0,1,epoch};
    REQUIRE(!transfer(&msg,SEND|QUEUE_CALL,0,0));
    REQUIRE(!transfer(&msg,RECEIVE,0,notify));
    REQUIRE(msg.h.id==DEAD_NAME && msg.h.local==notify && !msg.h.remote &&
            audit_pid(&msg,36)==0 && msg.word[8]==old);
    /* MACH_NOTIFY_SEND_ONCE is evidence that the reply right was destroyed
     * without a response. Consume it before reusing the reply port. */
    REQUIRE(!transfer(&msg,RECEIVE,0,reply));
    REQUIRE(msg.h.id==71 && msg.h.local==reply && !msg.h.remote && msg.h.size==24);
    REQUIRE(!get_word(&pages.status->completed) && !get_word(&pages.status->value));
    REQUIRE(release_pages(&pages));
    REQUIRE(!trap8(-19,task(),old,4,-2,0,0,0,0) && !trap8(-19,task(),notify,1,-1,0,0,0,0));
    line(gap?"GAP lost pid=":"TX lost pid=",pid_self()," unused=",msg.h.id," unmapped=",2);
    REQUIRE(locate(registry,parent,owner,2));
    REQUIRE(service!=old && server_pid!=old_pid && open_session(&pages,owner));
    REQUIRE(!get_word(&pages.status->completed) && !get_word(&pages.status->value));
    if(gap) return gap_queries(owner,&pages,a,b);
    REQUIRE(request(FETCH,3-owner,0,1,NO_ACCESS));
    epoch=1;
    REQUIRE(request(FETCH,owner,0,1,WRONG_EPOCH));
    epoch=2;
    REQUIRE(request(FETCH,owner,0,9,BAD_ID));
    REQUIRE(request(FETCH,owner,0,2,WAS_CANCELED));
    REQUIRE(!get_word(&pages.status->completed) && !get_word(&pages.status->value));
    /* The replacement ring is empty during both reads of the saved result. */
    for(U n=0;n<2;n++) {
        REQUIRE(request(FETCH,owner,0,1,0));
        REQUIRE(get_word(&pages.status->completed)==1 && get_word(&pages.status->origin)==1 &&
                get_word(&pages.status->value)==a);
    }
    line("TX restored pid=",pid_self()," value=",get_word(&pages.status->value),
         " fence=",get_word(&pages.status->completed));
    publish_slot(pages.ring,1,7,a);
    REQUIRE(request(REISSUE,0,16,1,ALREADY_DONE));
    publish_slot(pages.ring+1,2,8,b+1);
    REQUIRE(request(REISSUE,16,16,2,CHANGED) && get_word(&pages.status->completed)==1);
    publish_slot(pages.ring+1,2,8,b);
    REQUIRE(request(REISSUE,16,16,2,0));
    REQUIRE(get_word(&pages.status->completed)==2 && get_word(&pages.status->value)==b);
    REQUIRE(request(REISSUE,16,16,2,ALREADY_DONE));
    REQUIRE(request(FETCH,owner,0,2,0));
    REQUIRE(get_word(&pages.status->completed)==2 && get_word(&pages.status->origin)==2 &&
            get_word(&pages.status->value)==b);
    line("TX retried pid=",pid_self()," value=",get_word(&pages.status->value),
         " fence=",get_word(&pages.status->completed));
    REQUIRE(release_pages(&pages) && request(CLOSE,0,0,0,0));
    return 0;
}
