/* One table per authenticated client in the parent. IDs are scoped to
 * that client and retain their original arguments across worker lifetimes. */
enum { PAIR_CALL=80, FETCH, REISSUE, COUNTERS };
typedef struct { unsigned index,argument,origin,fence,value; } Receipt;
typedef struct { unsigned count[2][16]; } Executions;
static inline unsigned tx_query(const Ledger *l,const Receipt *r,unsigned owner,unsigned requested,
                                unsigned current,unsigned epoch,unsigned id,Receipt *out) {
    *out=(Receipt){0};
    if(owner!=requested || owner<1 || owner>2) return NO_ACCESS;
    if(epoch!=current) return WRONG_EPOCH;
    unsigned state=admit(l,id);
    if(state!=ALREADY_DONE) return state?state:BAD_ID;
    *out=r[id-1];
    return 0;
}
static inline unsigned tx_update(Ledger *l,Receipt *r,unsigned op,unsigned era,unsigned id,
                                 unsigned x,unsigned value) {
    if(!id || id>16) return BAD_ID;
    Receipt *e=r+id-1;
    if(op==REISSUE) {
        unsigned state=admit(l,id);
        if(state!=WAS_CANCELED) return state?state:BAD_ID;
        if(era<=e->origin) return WRONG_EPOCH;
        if(x!=e->index || value!=e->argument) return CHANGED;
        if(l->pending) return IN_FLIGHT;
        l->pending=1u<<(id-1);
        l->canceled&=~l->pending;
        e->origin=era;
        return 0;
    }
    if(op==COMMIT && (x!=id || e->origin!=era || e->argument!=value)) return BAD_ID;
    unsigned rc=note(l,op,id);
    if(rc) return rc;
    if(op==RESERVE) *e=(Receipt){x,value,era,0,0};
    else { e->fence=x; e->value=value; }
    return 0;
}
