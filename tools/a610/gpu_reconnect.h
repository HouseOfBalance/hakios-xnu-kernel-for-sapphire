/* Keep the supervisor bootstrap right across both service lifetimes. */
#include "gpu_control.h"
static int locate(U registry,U parent,U owner,U era) {
    Buffer b;
    control(&b,registry,reply,LOOKUP,owner,0,era);
    if(!send_receive(&b,0,reply,ENDPOINT_ID,parent)) return 0;
    if(b.word[10]!=owner || b.word[11]!=era || b.word[12]<2 || b.word[12]==parent) return 0;
    service=b.word[7]; server_pid=b.word[12];
    serial=0; epoch=era;
    return 1;
}
static int open_session(Pages *p,U owner) {
    Buffer b;
    b.body=(Message){{COPY_SEND|(MAKE_ONCE<<8),sizeof(Message),service,reply,0,REQ_ID},
        ++serial,HELLO,owner,0,0,0,epoch};
    return !transfer(&b,SEND|RECEIVE|QUEUE_CALL,0,reply) && b.h.local==reply &&
           !b.h.remote && attach(p,&b,server_pid,owner,epoch,0);
}
static int recover_client(U owner) {
    U parent=server_pid,registry=service;
    REQUIRE(locate(registry,parent,owner,1));
    U dead_pid=server_pid,dead_port=service;
    U notify=receive_port(),previous=0;
    REQUIRE(notify);
    last=trap8(-77,task(),service,DEAD_NAME,0,notify,MAKE_ONCE,(long)&previous,0);
    REQUIRE(!last && !previous);
    Pages pages;
    REQUIRE(open_session(&pages,owner));
    U marker=owner<<24;
    for(U id=1;id<=2;id++) {
        U off=(id-1)*sizeof(Command);
        publish_slot(pages.ring+id-1,id,id,marker+id);
        REQUIRE(request(STAGE,off,16,id,0) && request(SUBMIT,off,16,id,0));
        if(id==1) {
            REQUIRE(request(WAIT_READ,off,16,id,0));
            REQUIRE(get_word(&pages.status->completed)==id && get_word(&pages.status->value)==marker+id);
        }
    }
    Buffer death;
    REQUIRE(!transfer(&death,RECEIVE,0,notify));
    REQUIRE(death.h.local==notify && !death.h.remote && death.h.id==DEAD_NAME);
    REQUIRE(audit_pid(&death,36)==0 && death.word[8]==dead_port);
    REQUIRE(get_word(&pages.status->completed)==1 && get_word(&pages.ring[1].version)==4);
    REQUIRE(release_pages(&pages));
    /* The original send right and the notification each own a dead-name ref. */
    last=trap8(-19,task(),dead_port,4,-2,0,0,0,0);
    REQUIRE(!last && !trap8(-19,task(),notify,1,-1,0,0,0,0));
    line("REC dead-name pid=",pid_self()," epoch=",epoch," unmapped=",2);
    REQUIRE(locate(registry,parent,owner,2));
    REQUIRE(server_pid!=dead_pid && service!=dead_port && open_session(&pages,owner));
    REQUIRE(!get_word(&pages.ring[1].version) && !get_word(&pages.status->value));
    line("REC connected pid=",pid_self()," service=",server_pid," epoch=",epoch);
    /* Real, apparently well-formed retries of old work on the new endpoint. */
    publish_slot(pages.ring,1,1,marker+1);
    publish_slot(pages.ring+1,2,2,marker+2);
    epoch=1;
    REQUIRE(request(STAGE,0,16,1,WRONG_EPOCH) && request(SUBMIT,16,16,2,WRONG_EPOCH));
    epoch=2;
    REQUIRE(request(STAGE,0,16,1,ALREADY_DONE) && request(SUBMIT,16,16,2,WAS_CANCELED));
    REQUIRE(!get_word(&pages.status->completed));
    for(U id=3;id<=10;id++) {
        U slot=id%8,off=slot*sizeof(Command);
        publish_slot(pages.ring+slot,id,id,marker+id);
        REQUIRE(request(STAGE,off,16,id,0) && request(SUBMIT,off,16,id,0));
        if(id==3) REQUIRE(request(SUBMIT,off,16,id,IN_FLIGHT));
        REQUIRE(request(WAIT_READ,off,16,id,0));
        REQUIRE(get_word(&pages.status->completed)==id && get_word(&pages.status->value)==marker+id);
        if(id==3) REQUIRE(request(SUBMIT,off,16,id,ALREADY_DONE));
    }
    REQUIRE(release_pages(&pages) && request(CLOSE,0,0,0,0));
    return 0;
}
