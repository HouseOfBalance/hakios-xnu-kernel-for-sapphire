/* ARM64 MIG, packed on four-byte boundaries. Entries are granted once,
 * to the audited sender of the opening request only. */
#include "gpu_slots.h"
enum { MAKE_ENTRY=4817, MAP_ENTRY=4811, VM_COPY=4807, PROT_R=1, PROT_RW=3, VM_NONE=2 };
typedef struct { Command *ring; Completion *status; } Pages;
static void wide(U *w,Wide v) { w[0]=(U)v; w[1]=(U)(v>>32); }
static int vm_call(Buffer *b,U id,U bytes,U descriptor) {
    static U reply_port;
    if(!reply_port) reply_port=trap8(-26,0,0,0,0,0,0,0,0);
    U bits=COPY_SEND|(MAKE_ONCE<<8)|(descriptor?COMPLEX:0);
    b->h=(Head){bits,bytes,task(),reply_port,0,id};
    U n=6;
    if(descriptor) {
        b->word[6]=1; b->word[8]=0; b->word[9]=COPY_SEND<<16;
        n=10;
    }
    b->word[n]=0; b->word[n+1]=1;
    if(transfer(b,SEND|RECEIVE|KERNEL_CALL,descriptor,reply_port)) return 0;
    if(b->h.id!=id+100 || b->h.size<36) { last=b->h.id;return 0; }
    last=(b->h.bits&COMPLEX)?0:b->word[8];
    return !last;
}
static int copy_word(Wide from,Wide to) {
    Buffer b;
    wide(b.word+8,from); wide(b.word+10,4); wide(b.word+12,to);
    return vm_call(&b,VM_COPY,56,0);
}
static inline int release_pages(Pages *p) {
    if(!p->ring || !p->status) return 0;
    last=trap8(-12,task(),(long)p->ring,REGION,0,0,0,0,0);
    if(last) return 0;
    last=trap8(-12,task(),(long)p->status,REGION,0,0,0,0,0);
    if(last) return 0;
    /* Verify absence immediately, before another allocation can reuse VA. */
    U tmp;
    if(copy_word((Wide)p->ring,(Wide)&tmp) || last!=1) return 0;
    if(copy_word((Wide)p->status,(Wide)&tmp) || last!=1) return 0;
    p->ring=0; p->status=0;
    return 1;
}
static inline int map_entry(U name,Wide address,U prot) {
    Buffer b;
    b.word[7]=name;
    wide(b.word+12,address); wide(b.word+14,REGION);
    wide(b.word+16,0); b.word[18]=0; /* VM_FLAGS_FIXED */
    wide(b.word+19,0); b.word[21]=0; /* shared, not copy-on-write */
    b.word[22]=prot; b.word[23]=prot; b.word[24]=VM_NONE;
    if(!vm_call(&b,MAP_ENTRY,100,1)) return 0;
    return b.h.size==44 && pack(b.word[9],b.word[10])==address;
}
#if defined(GPU_SERVER) || defined(GPU_SUPERVISOR)
static U export_page(Wide *address,U protection) {
    *address=0;
    last=trap8(-10,task(),(long)address,REGION,1,0,0,0,0);
    if(last) return 0;
    Buffer b;
    b.word[7]=0;
    wide(b.word+12,REGION);
    wide(b.word+14,*address);
    b.word[16]=protection;
    if(!vm_call(&b,MAKE_ENTRY,68,1)) return 0;
    if(!(b.h.bits&COMPLEX) || b.h.size!=56 || b.word[6]!=1 ||
       pack(b.word[12],b.word[13])!=REGION) {last=b.h.size;return 0;}
    return b.word[7];
}
#endif
#ifdef GPU_SERVER
static int grant_pages(Pages *p,Message *m,U owner,U epoch) {
    if(p->ring || p->status || m->sequence!=1) return 0;
    Wide cmd,completion;
    U c=export_page(&cmd,PROT_RW);
    if(!c) return 0;
    U f=export_page(&completion,PROT_R);
    if(!f) return 0;
    p->ring=(Command*)cmd;
    p->status=(Completion*)completion;
    if(get_word(&p->ring[0].version) || get_word(&p->ring[1].version) ||
       get_word(&p->ring[1].index) || get_word(&p->status->completed)) return 0;
    p->status->owner=owner; put_word(&p->status->epoch,epoch);
    Buffer b;
    b.h=(Head){COMPLEX|MOVE_ONCE,64,m->h.remote,0,0,REPLY_ID};
    b.word[6]=2;
    b.word[7]=c; b.word[8]=0; b.word[9]=17<<16; /* MOVE_SEND */
    b.word[10]=f; b.word[11]=0; b.word[12]=17<<16;
    b.word[13]=m->sequence; b.word[14]=epoch; b.word[15]=owner;
    return !transfer(&b,SEND|QUEUE_CALL,2,0);
}
#elif !defined(GPU_SUPERVISOR)
/* Fixed, non-overwriting client windows make absent peer mappings testable.
 * Only our own task is targeted. Never request the other process's task port. */
static Wide window(U owner) { return 0x140000000ULL+owner*0x100000ULL; }
static int attach(Pages *p,Buffer *b,U parent,U owner,U epoch,int report) {
    if(!(b->h.bits&COMPLEX) || b->h.id!=REPLY_ID || b->h.size!=64 ||
       b->word[6]!=2 || b->word[13]!=1 || b->word[14]!=epoch || b->word[15]!=owner) return 0;
    b->h.bits&=~COMPLEX;
    if(audit_pid(b,64)!=parent || b->word[9]!=(17u<<16) || b->word[12]!=(17u<<16)) return 0;
    U c=b->word[7],f=b->word[10];
    Wide base=window(owner);
    if(!map_entry(c,base,PROT_RW)) return 0;
    if(!map_entry(f,base+REGION,PROT_R)) return 0;
    p->ring=(Command*)base; p->status=(Completion*)(base+REGION);
    if(get_word(&p->status->epoch)!=epoch || p->status->owner!=owner ||
       get_word(&p->status->completed) || get_word(&p->ring->version)) return 0;
    /* Check both the memory entry's protection and the mapping's maximum. */
    if(map_entry(f,base+2*REGION,PROT_RW) || last!=17) return 0; /* KERN_INVALID_RIGHT */
    U remap=last;
    last=trap8(-14,task(),base+REGION,REGION,0,PROT_RW,0,0,0);
    if(last!=2) return 0; /* KERN_PROTECTION_FAILURE */
    if(report) line("SHM protection pid=",pid_self()," remap=",remap," protect=",last);
    if(trap8(-18,task(),c,0,0,0,0,0,0) || trap8(-18,task(),f,0,0,0,0,0,0)) return 0;
    unsigned tmp=0;
    if(!copy_word(base+REGION,(Wide)&tmp) || tmp!=owner) return 0;
    Wide other=window(3-owner);
    U reads=0,writes=0;
    for(unsigned i=0;i<2;i++) {
        Wide addr=other+i*REGION;
        if(copy_word(addr,(Wide)&tmp) || last!=1) return 0;
        reads++;
        if(copy_word((Wide)&tmp,addr) || last!=1) return 0;
        writes++;
    }
    if(report) line("SHM peer pid=",pid_self()," read-denied=",reads," write-denied=",writes);
    return 1;
}
#endif
