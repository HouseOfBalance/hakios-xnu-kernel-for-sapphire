/* Authenticated rendezvous. Each child inherits only its own control port.
 * Only the worker owns the receive rights of the two service endpoints. */
#include "gpu_ledger.h"
enum { REGISTER_ID=0x4612, ENDPOINT_ID=0x4613, CONTROL_ID=0x4614,
       ACK_ID=0x4615, TRANSFER_SEND=17, DEAD_NAME=72 };
static inline void envelope(Buffer *b,U dest,U reply_name,U id,U size) {
    U disposition=reply_name?(COPY_SEND|(MAKE_ONCE<<8)):MOVE_ONCE;
    b->h=(Head){disposition,size,dest,reply_name,0,id};
}
static inline void pass_endpoint(Buffer *b,U dest,U reply_name,U right,U owner,U era,U pid) {
    envelope(b,dest,reply_name,reply_name?REGISTER_ID:ENDPOINT_ID,52);
    b->h.bits|=COMPLEX;
    b->word[6]=1; b->word[7]=right; b->word[8]=0;
    b->word[9]=(reply_name?MAKE_SEND:TRANSFER_SEND)<<16;
    b->word[10]=owner; b->word[11]=era; b->word[12]=pid;
}
static inline int received(Buffer *b,U local,U id,U pid) {
    if(b->h.id!=id || b->h.local!=local) return 0;
    if(id==REGISTER_ID || id==ENDPOINT_ID) {
        if(!(b->h.bits&COMPLEX) || b->word[6]!=1 || !b->word[7] ||
           b->word[9]!=(TRANSFER_SEND<<16)) return 0;
        b->h.bits&=~COMPLEX;
    }
    if(id==REGISTER_ID || id==CONTROL_ID) {
        if(!b->h.remote || (b->h.bits&255)!=MOVE_ONCE) return 0;
    } else if(b->h.remote) return 0;
    return sender(b)==pid;
}
static inline void control(Buffer *b,U dest,U reply_name,U op,U owner,U id,U era) {
    envelope(b,dest,reply_name,reply_name?CONTROL_ID:ACK_ID,sizeof(Message));
    Message *m=&b->body;
    m->sequence=owner;
    m->op=op;
    m->fence=id;
    m->epoch=era;
    m->code=m->offset=m->length=0;
}
static inline int send_receive(Buffer *b,U count,U reply_name,U type,U parent) {
    return !transfer(b,SEND|RECEIVE|QUEUE_CALL,count,reply_name) && received(b,reply_name,type,parent);
}
