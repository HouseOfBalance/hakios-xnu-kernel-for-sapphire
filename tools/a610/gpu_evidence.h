#ifndef GPU_EVIDENCE_H
#define GPU_EVIDENCE_H
/* Isolated test protocol, two requests per client. The first worker alone
 * writes proofs. After wait4, the supervisor owns the only live mapping. */
enum { E_QUEUED=1,E_STARTED,E_DONE };
enum { PROOFS=90,RECONCILE,SUBMITTED,UNCERTAIN,PROVEN,RETRY_ALLOWED,INDETERMINATE,BAD_RETRY };
typedef struct {
    unsigned owner,id,era,index,argument,fence,value,phase,checksum;
} Proof;
typedef struct {
    unsigned owner,id,era,index,argument,fence,value,state;
} Record;
typedef struct { Proof row[2][2]; } Witnesses;
/* Non-cryptographic integrity check. Authority comes from the private
 * memory entry, matching the original reservation and the execution count. */
static inline unsigned proof_sum(const Proof *p,unsigned phase) {
    unsigned words[]={p->owner,p->id,p->era,p->index,p->argument,p->fence,p->value,phase};
    unsigned sum=2166136261u;
    for(unsigned i=0;i<8;i++) sum=(sum^words[i])*16777619u;
    return sum;
}
static inline void proof_queued(Proof *p,unsigned owner,unsigned id,unsigned era,unsigned index,unsigned arg) {
    *p=(Proof){owner,id,era,index,arg,0,0,0,0};
    p->checksum=proof_sum(p,E_QUEUED);
    __atomic_store_n(&p->phase,E_QUEUED,__ATOMIC_RELEASE);
}
static inline int begin_write(Proof *p) {
    unsigned queued=E_QUEUED;
    return __atomic_compare_exchange_n(&p->phase,&queued,E_STARTED,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE);
}
static inline void proof_done(Proof *p,unsigned fence,unsigned value) {
    if(__atomic_load_n(&p->phase,__ATOMIC_ACQUIRE)!=E_STARTED) return;
    p->fence=fence; p->value=value;
    p->checksum=proof_sum(p,E_DONE);
    __atomic_store_n(&p->phase,E_DONE,__ATOMIC_RELEASE);
}
static inline int lose_worker(Record *r) {
    if(r->state!=SUBMITTED) return 0;
    r->state=UNCERTAIN;
    return 1;
}
static inline unsigned reconcile(Record *r,const Proof *p,unsigned count) {
    if(r->state!=UNCERTAIN) return r->state;
    r->state=INDETERMINATE;
    if(!p) return r->state;
    unsigned phase=__atomic_load_n(&p->phase,__ATOMIC_ACQUIRE);
    if(p->owner!=r->owner || p->id!=r->id || p->era!=r->era || p->index!=r->index ||
       p->argument!=r->argument || p->checksum!=proof_sum(p,phase)) return r->state;
    if(phase==E_DONE && count==1 && p->fence==r->id && p->value==r->argument) {
        r->value=p->value;
        r->fence=p->fence;
        r->state=PROVEN;
    } else if(phase==E_QUEUED && !count && !p->fence && !p->value) {
        r->state=RETRY_ALLOWED;
    }
    return r->state;
}
static inline unsigned permit(Record *r,unsigned era,unsigned index,unsigned arg) {
    if(r->state!=RETRY_ALLOWED) return r->state?r->state:BAD_RETRY;
    if(era<=r->era || index!=r->index || arg!=r->argument) return BAD_RETRY;
    r->state=SUBMITTED;
    r->era=era;
    return 0;
}
static inline int commit_retry(Record *r,unsigned era,unsigned id,unsigned value) {
    if(r->state!=SUBMITTED || era!=r->era || r->id!=id || value!=r->argument) return 0;
    r->value=value; r->fence=id; r->state=PROVEN;
    return 1;
}
#endif
