/* Small Darwin ABI subset. All rights are local to the QEMU guest.
 * The launcher pipe is used only for diagnostics. Protocol traffic travels
 * as fixed-size descriptors. HELLO transfers two memory entry rights. */
#include "../qemu-init/init.h"
typedef uint32_t U;
typedef uint64_t Wide;
typedef struct {
    U bits,size,remote,local,voucher,id;
} Head;
typedef struct {
    Head h;
    U sequence,op,offset,length,code,fence,epoch;
} Message;
typedef union { Head h; Message body; U word[80]; } Buffer;
_Static_assert(sizeof(Message)==52,"Mach wire layout");
enum { BAD_INDEX=1,BAD_FENCE=2,FINISHED=3,RCV_TIMED_OUT=0x10004003 };
enum { HELLO=1,STAGE,SUBMIT,WAIT_READ,CLOSE,REQ_ID=0x4610,REPLY_ID=0x4611 };
enum { COPY_SEND=19,MAKE_SEND=20,MAKE_ONCE=21,MOVE_ONCE=18,COMPLEX=0x80000000u };
enum { GET_SPECIAL=3409,SET_SPECIAL=3410,BOOTSTRAP=4 };
enum { SEND=1,RECEIVE=2,SEND_LIMIT=0x10,RECEIVE_LIMIT=0x100,AUDIT=3<<24 };
#define KERNEL_CALL (2ULL<<32)
#define QUEUE_CALL (4ULL<<32)

static int output;
static U last;
static void line(const char *a,U x,const char *b,U y,const char *c,U z) {
    char buf[160]; unsigned used=0;
    const char *parts[]={a,b,c};
    U numbers[]={x,y,z};
    for(int k=0;k<3;k++) if(parts[k]) {
        for(const char *s=parts[k];*s && used<135;s++) buf[used++]=*s;
        U n=numbers[k];
        char digits[10]; unsigned end=10;
        do {digits[--end]='0'+n%10; n/=10;} while(n);
        while(end<10) buf[used++]=digits[end++];
    }
    buf[used++]='\n';
    syscall6(SYS_write,output,(long)buf,used,0,0,0);
}
static int init_output(int argc,char **argv) {
    if(argc<2) return 0;
    for(char *s=argv[1];*s;s++) {
        if(*s<'0'||*s>'9'||output>10000) return 0;
        output=10*output+*s-'0';
    }
    return output>0;
}
static U pid_self(void) { return syscall6(SYS_getpid,0,0,0,0,0,0); }
static int fail_at(U n,U code) {
    line("IPC FAIL pid=",pid_self()," line=",n," code=",code);
    return 100;
}
#define REQUIRE(expr) do { if(!(expr)) return fail_at(__LINE__,last); } while(0)
static U task(void) { return trap8(-28,0,0,0,0,0,0,0,0); }
static U allocate_right(U kind) {
    U p=0;
    last=trap8(-16,task(),kind,(long)&p,0,0,0,0,0);
    return last?0:p;
}
static U receive_port(void) { return allocate_right(1); }
static Wide pack(U lo,U hi) { return lo|((Wide)hi<<32); }
static U transfer_ms(Buffer *m,Wide options,U desc,U port,U ms) {
    Head *h=&m->h;
    Wide bits=0,ports=0,ids=0;
    if(options&SEND) {
        bits=pack(h->bits,h->size);
        ports=pack(h->remote,h->local);
        ids=pack(0,h->id);
        options|=SEND_LIMIT;
    }
    if(options&RECEIVE) options|=RECEIVE_LIMIT|AUDIT;
    last=(U)trap8(-47,(long)m,options,bits,ports,ids,pack(desc,port),port?sizeof(*m):0,ms);
    return last;
}
static U transfer(Buffer *m,Wide options,U desc,U port) {
    return transfer_ms(m,options,desc,port,1500);
}
/* task.defs task_get/set_special_port. Children inherit their respective
 * send right. No client can select the other context with a payload field. */
static U special(U id,U port) {
    static U reply;
    if(!reply) reply=trap8(-26,0,0,0,0,0,0,0,0);
    Buffer m;
    U set=id==SET_SPECIAL;
    m.h=(Head){COPY_SEND|(MAKE_ONCE<<8)|(set?COMPLEX:0),set?52u:36u,task(),reply,0,id};
    if(set) {
        m.word[6]=1; m.word[7]=port; m.word[8]=0;
        m.word[9]=(port?MAKE_SEND:COPY_SEND)<<16;
    }
    U i=set?10:6;
    m.word[i]=0; m.word[i+1]=1; /* NDR, little endian */
    m.word[i+2]=BOOTSTRAP;
    if(transfer(&m,SEND|RECEIVE|KERNEL_CALL,set,reply)) return 0;
    if(m.h.id!=id+100 || m.h.size<36) { last=m.h.id;return 0; }
    if(m.h.bits&COMPLEX) {
        return !set && m.h.size==40 && m.word[6]==1?m.word[7]:0;
    }
    last=m.word[8];
    return set && !last;
}
/* Validate the kernel audit trailer, not a PID claimed by the peer. */
static U audit_pid(Buffer *m,U size) {
    if(m->h.size!=size || (m->h.bits&COMPLEX)) return ~0u;
    U *t=m->word+size/4;
    if(t[0] || t[1]<52 || t[1]>sizeof(Buffer)-size) {last=t[1];return ~0u;}
    return t[10]; /* audit_token.val[5] */
}
static U sender(Buffer *m) { return audit_pid(m,sizeof(Message)); }
