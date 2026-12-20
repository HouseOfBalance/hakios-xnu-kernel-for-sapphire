/* Shared command slots. The service only executes its private snapshot. */
enum { REGION=16384, SLOTS=REGION/16, BAD_DESC=10, CHANGED, BAD_WORD, WRONG_EPOCH, NO_ACCESS };
typedef struct { unsigned version,index,value,seal; } Command;
typedef struct { unsigned offset,ticket,index,value; } Snapshot;
typedef struct { unsigned owner,epoch,value,completed,origin; } Completion;
_Static_assert(sizeof(Command)==16,"slot layout");
static inline unsigned get_word(unsigned *p) {return __atomic_load_n(p,__ATOMIC_ACQUIRE);}
static inline void put_word(unsigned *p,unsigned v) {__atomic_store_n(p,v,__ATOMIC_RELEASE);}
static inline void publish_slot(Command *c,unsigned ticket,unsigned index,unsigned value) {
    put_word(&c->version,2*ticket-1);
    put_word(&c->index,index);
    put_word(&c->value,value);
    put_word(&c->seal,~(ticket^index^value));
    put_word(&c->version,2*ticket);
}
static inline unsigned snapshot(Command *ring,unsigned offset,unsigned length,unsigned ticket,Snapshot *s) {
    if(length!=sizeof(Command) || offset%sizeof(Command) || offset>REGION-sizeof(Command) ||
       !ticket || ticket>0x7fffffffu) return BAD_DESC;
    Command *c=ring+offset/sizeof(Command);
    if(get_word(&c->version)!=2*ticket) return CHANGED;
    unsigned index=get_word(&c->index),value=get_word(&c->value),seal=get_word(&c->seal);
    if(get_word(&c->version)!=2*ticket || seal!=~(ticket^index^value)) return CHANGED;
    if(index>=1024) return BAD_WORD;
    *s=(Snapshot){offset,ticket,index,value};
    return 0;
}
static inline unsigned confirm(Command *ring,unsigned offset,unsigned length,unsigned ticket,const Snapshot *s) {
    Snapshot now;
    unsigned rc=snapshot(ring,offset,length,ticket,&now);
    if(rc) return rc;
    if(now.ticket!=s->ticket || now.offset!=s->offset || now.index!=s->index || now.value!=s->value)
        return CHANGED;
    return 0;
}
