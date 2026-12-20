/* Single in-flight request per client. The supervisor owns the ledger,
 * independent of worker lifetime. Never recycle IDs inside a session. */
enum { LOOKUP=30, RESERVE, COMMIT, FINISH };
enum { ALREADY_DONE=60, WAS_CANCELED, IN_FLIGHT, BAD_ID };
typedef struct { unsigned committed,canceled,pending; } Ledger;
static inline unsigned admit(const Ledger *l,unsigned id) {
    if(!id || id>16) return BAD_ID;
    unsigned bit=1u<<(id-1);
    if(l->committed&bit) return ALREADY_DONE;
    if(l->canceled&bit) return WAS_CANCELED;
    if(l->pending&bit) return IN_FLIGHT;
    return !l->pending && (l->committed|l->canceled)==bit-1?0:BAD_ID;
}
static inline unsigned note(Ledger *l,unsigned op,unsigned id) {
    unsigned state=admit(l,id);
    if(op==RESERVE) {
        if(state) return state;
        l->pending=1u<<(id-1);
    } else if(op==COMMIT && state==IN_FLIGHT) {
        l->committed|=l->pending;
        l->pending=0;
    } else return BAD_ID;
    return 0;
}
static inline void lost_service(Ledger *l) {
    l->canceled|=l->pending;
    l->pending=0;
}
