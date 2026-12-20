#include "gpu_mach.h"
#include "gpu_vm.h"
static U service,reply,serial,server_pid,epoch;
static int request(U op,U offset,U length,U fence,U expected) {
    Buffer buf;
    buf.body=(Message){{COPY_SEND|(MAKE_ONCE<<8),sizeof(Message),service,reply,0,REQ_ID},
        ++serial,op,offset,length,0,fence,epoch};
    if(transfer(&buf,SEND|RECEIVE|QUEUE_CALL,0,reply)) return 0;
    Message *m=&buf.body;
    if(sender(&buf)!=server_pid || buf.h.local!=reply || buf.h.remote || buf.h.id!=REPLY_ID ||
       m->sequence!=serial || m->op!=op || m->offset!=offset || m->length!=length ||
       m->fence!=fence || m->epoch!=epoch) return 0;
    last=m->code;
    return last==expected;
}
static int negative_cases(Command *ring) {
    if(!request(HELLO,2,PROT_R,0,NO_ACCESS) || !request(HELLO,2,PROT_RW,0,NO_ACCESS)) return 0;
    publish_slot(ring,1,11,42);
    if(!request(STAGE,REGION,16,1,BAD_DESC) || !request(STAGE,1,16,1,BAD_DESC) ||
       !request(STAGE,0,~0u,1,BAD_DESC) || !request(STAGE,0xfffffff0u,16,1,BAD_DESC)) return 0;
    if(!request(STAGE,0,16,1,0)) return 0;
    /* Reseal a different, otherwise valid command with the same version. */
    publish_slot(ring,1,11,43);
    return request(SUBMIT,0,16,1,CHANGED);
}
#include "gpu_reconnect.h"
#include "gpu_receipts.h"
#include "gpu_evidence.h"
#include "tx_client.h"
int main(int argc,char **argv) {
    if(!init_output(argc,argv) || argc!=3) return 1;
    server_pid=syscall6(39,0,0,0,0,0,0);
    service=special(GET_SPECIAL,0);
    REQUIRE(service);
    reply=receive_port();
    REQUIRE(reply);
    if(argv[2][0]=='l') return loss_client(argv[2][4]=='A'?1:2,0);
    if(argv[2][0]=='g') return loss_client(argv[2][3]=='A'?1:2,1);
    if(argv[2][0]=='s') return recover_client(argv[2][5]=='A'?1:2);
    int loop=argv[2][0]=='L', replacement=argv[2][0]=='R',partial=argv[2][0]=='P';
    int b=loop || argv[2][0]=='B';
    U owner=b?2:1;
    epoch=replacement?2:1;
    Pages pages;
    Buffer hello;
    hello.body=(Message){{COPY_SEND|(MAKE_ONCE<<8),sizeof(Message),service,reply,0,REQ_ID},
        ++serial,HELLO,owner,0,0,0,epoch};
    REQUIRE(!transfer(&hello,SEND|RECEIVE|QUEUE_CALL,0,reply));
    REQUIRE(hello.h.local==reply && !hello.h.remote && attach(&pages,&hello,server_pid,owner,epoch,partial||loop||replacement));
    if(partial || loop || replacement)
        line("SHM mapped pid=",pid_self()," owner=",owner," epoch=",epoch);
    if(partial) REQUIRE(negative_cases(pages.ring));
    if(replacement) {
        epoch=1;
        REQUIRE(request(STAGE,0,16,1,WRONG_EPOCH));
        epoch=2;
    }
    if(b) {
        publish_slot(pages.ring,1,1024,77);
        REQUIRE(request(STAGE,0,16,1,BAD_INDEX));
    }
    U limit=loop?4096u:(replacement?8u:(b?16u:1u));
    for(U i=0;i<limit;i++) {
        U ticket=i+1+replacement,slot=i%8,offset=slot*sizeof(Command);
        U value=(b?0xb6100000u:0xa6100000u)+i;
        publish_slot(pages.ring+slot,ticket,i%1024,value);
        REQUIRE(request(STAGE,offset,16,ticket,0));
        REQUIRE(request(SUBMIT,offset,16,ticket,0));
        if(partial || argv[2][0]=='c') {
            if(partial) {
                /* Start slot two and die before writing value, seal or commit. */
                Command *unfinished=pages.ring+1;
                put_word(&unfinished->version,3);
                put_word(&unfinished->index,9);
            }
            syscall6(37,pid_self(),6,1,0,0,0);
            return fail_at(__LINE__,6);
        }
        if((b || replacement) && !i) {
            REQUIRE(request(WAIT_READ,offset,16,replacement?1:ticket+1,BAD_FENCE));
            REQUIRE(!get_word(&pages.status->completed));
        }
        int ok=request(WAIT_READ,offset,16,ticket,0);
        REQUIRE(ok || (loop && last==FINISHED));
        REQUIRE(get_word(&pages.status->completed)==ticket && get_word(&pages.status->value)==value);
        if(loop && last==FINISHED) break;
        REQUIRE(!loop || i+1<limit);
    }
    REQUIRE(release_pages(&pages));
    REQUIRE(request(CLOSE,0,0,0,0));
    return 0;
}
