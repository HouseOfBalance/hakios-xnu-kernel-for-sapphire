/* Lab-only subset: default attributes, four one-shot joinable workers, no
 * cancellation. No reliance on Apple's pthread layout. */
#include "../qemu-init/init.h"
#include "tls.h"
enum { WORKERS=4, KEYS=8, STACK=65536, PAGE_SIZE=16384 };
typedef unsigned long word;
typedef struct {
    uint64_t id;
    int error;
    unsigned ready,done,joined;
    void *keys[KEYS];
    word generation[KEYS];
    void *(*start)(void *);
    void *arg,*result;
    unsigned char storage[MODULES][TLS_BYTES] __attribute__((aligned(16)));
} Thread;
static Thread main_thread;
static Thread *workers[WORKERS];
static unsigned registered;
static uint64_t tid(void) { return syscall6(372,0,0,0,0,0,0); }
Thread *pthread_self(void) {
    uint64_t id=tid();
    for(unsigned i=0;i<WORKERS;i++) {
        Thread *t=__atomic_load_n(&workers[i],__ATOMIC_ACQUIRE);
        if(t && __atomic_load_n(&t->id,__ATOMIC_ACQUIRE)==id) return t;
    }
    main_thread.id=id;
    return &main_thread;
}
int pthread_threadid_np(Thread *t,uint64_t *id) {
    if(!id) return 22;
    *id=t?__atomic_load_n(&t->id,__ATOMIC_ACQUIRE):tid();
    return *id?0:3;
}
int *__error(void) { return &pthread_self()->error; }
/* A key includes its slot generation. A deleted key cannot see values left
 * by an older thread in that slot. Never hold the lock during callbacks. */
typedef void (*Destructor)(void *);
static struct { word generation; int live; Destructor cleanup; } slots[KEYS];
static unsigned key_lock;
static void lock_keys(void) {
    while(__atomic_exchange_n(&key_lock,1,__ATOMIC_ACQUIRE))
        while(__atomic_load_n(&key_lock,__ATOMIC_RELAXED)) __asm__ volatile("yield");
}
static void unlock_keys(void) {
    __atomic_store_n(&key_lock,0,__ATOMIC_RELEASE);
}
static int valid_key(word key) {
    unsigned i=key%KEYS;
    return slots[i].live && slots[i].generation==key/KEYS;
}
int pthread_key_create(word *key,Destructor cleanup) {
    if(!key) return 22;
    lock_keys();
    for(unsigned i=0;i<KEYS;i++) {
        if(slots[i].live || slots[i].generation>=~0ul/KEYS) continue;
        slots[i].live=1;
        slots[i].cleanup=cleanup;
        *key=slots[i].generation*KEYS+i;
        unlock_keys();
        return 0;
    }
    unlock_keys();
    return 35;
}
int pthread_key_delete(word key) {
    lock_keys();
    if(!valid_key(key)) { unlock_keys(); return 22; }
    unsigned i=key%KEYS;
    slots[i].live=0;
    slots[i].cleanup=0;
    slots[i].generation++;
    unlock_keys();
    return 0;
}
int pthread_setspecific(word key,const void *p) {
    Thread *t=pthread_self();
    lock_keys();
    if(!valid_key(key)) { unlock_keys(); return 22; }
    t->keys[key%KEYS]=(void *)p;
    t->generation[key%KEYS]=key/KEYS;
    unlock_keys();
    return 0;
}
void *pthread_getspecific(word key) {
    Thread *t=pthread_self();
    lock_keys();
    void *value=valid_key(key) && t->generation[key%KEYS]==key/KEYS ? t->keys[key%KEYS] : 0;
    unlock_keys();
    return value;
}
static void destroy_keys(Thread *t) {
    for(unsigned pass=0;pass<4;pass++) {
        int invoked=0;
        for(unsigned i=0;i<KEYS;i++) {
            void *p=t->keys[i];
            if(!p) continue;
            t->keys[i]=0;
            lock_keys();
            Destructor fn=slots[i].live && slots[i].generation==t->generation[i] ? slots[i].cleanup : 0;
            unlock_keys();
            if(fn) { invoked=1; fn(p); }
        }
        if(!invoked) break;
    }
}
void *resolve_tlv(const Descriptor *d) {
    const Template *m=d->key;
    if(!m || m->index>=MODULES || d->offset>=m->total || m->total>TLS_BYTES) {
        syscall6(SYS_exit,111,0,0,0,0,0);
        __builtin_unreachable();
    }
    Thread *t=pthread_self();
    unsigned char *base=t->storage[m->index];
    if(!(t->ready&(1u<<m->index))) {
        for(word i=0;i<m->initialized;i++) base[i]=m->data[i];
        t->ready|=1u<<m->index;
    }
    return base+d->offset;
}
/* The TLV call preserves even volatile registers except x0. This translation
 * unit is compiled with -mgeneral-regs-only so SIMD state is untouched. */
__asm__(".globl __tlv_bootstrap\n__tlv_bootstrap:\n"
    "sub sp,sp,#144\nstp x1,x2,[sp]\nstp x3,x4,[sp,#16]\n"
    "stp x5,x6,[sp,#32]\nstp x7,x8,[sp,#48]\nstp x9,x10,[sp,#64]\n"
    "stp x11,x12,[sp,#80]\nstp x13,x14,[sp,#96]\nstp x15,x16,[sp,#112]\n"
    "stp x17,x30,[sp,#128]\nbl _resolve_tlv\n"
    "ldp x17,x30,[sp,#128]\nldp x15,x16,[sp,#112]\nldp x13,x14,[sp,#96]\n"
    "ldp x11,x12,[sp,#80]\nldp x9,x10,[sp,#64]\nldp x7,x8,[sp,#48]\n"
    "ldp x5,x6,[sp,#32]\nldp x3,x4,[sp,#16]\nldp x1,x2,[sp]\nadd sp,sp,#144\nret\n");

/* After publishing completion this thread only accesses its private stack.
 * The kernel releases that stack and the send right at termination. */
void run_worker(Thread *t) {
    __atomic_store_n(&t->id,tid(),__ATOMIC_RELEASE);
    t->result=t->start(t->arg);
    destroy_keys(t);
    __atomic_store_n(&t->done,1,__ATOMIC_RELEASE);
}
__asm__(".globl _worker_entry\n_worker_entry:\n"
    "mov x19,x1\nmov x20,sp\nmov x0,x3\nbl _run_worker\n"
    "mov x1,#65536\nsub x0,x20,x1\nmov x2,x19\nmov x3,#0\n"
    "mov x16,#361\nsvc #0x80\nbrk #1\n");
void worker_entry(void);
int pthread_create(Thread **out,const void *attr,void *(*start)(void*),void *arg) {
    if(!out || attr || !start || pthread_self()!=&main_thread) return 22;
    if(!registered) {
        if(syscall6(366,(long)worker_entry,0,0,0,0,0)<0) return 35;
        registered=1;
    }
    unsigned i=0;
    while(i<WORKERS && __atomic_load_n(&workers[i],__ATOMIC_ACQUIRE)) i++;
    if(i==WORKERS) return 35;
    long base=syscall6(197,0,PAGE_SIZE+STACK,3,0x1002,-1,0);
    if(base<0) return 35;
    Thread *t=(Thread*)(base+4096);
    _Static_assert(sizeof(Thread)<=PAGE_SIZE-4096,"thread layout");
    t->start=start; t->arg=arg;
    __atomic_store_n(&workers[i],t,__ATOMIC_RELEASE);
    if(syscall6(360,(long)run_worker,(long)t,base+PAGE_SIZE+STACK,base,0x01000000,0)<0) {
        __atomic_store_n(&workers[i],0,__ATOMIC_RELEASE);
        syscall6(73,base,PAGE_SIZE+STACK,0,0,0,0);
        return 35;
    }
    *out=t;
    return 0;
}
int pthread_join(Thread *t,void **result) {
    if(!t || pthread_self()!=&main_thread || t==&main_thread) return 22;
    unsigned i=0;
    while(i<WORKERS && __atomic_load_n(&workers[i],__ATOMIC_ACQUIRE)!=t) i++;
    if(i==WORKERS || t->joined) return 22;
    while(!__atomic_load_n(&t->done,__ATOMIC_ACQUIRE)) {
        long delay[2]={0,1000};
        syscall6(93,0,0,0,0,(long)delay,0);
    }
    t->joined=1;
    if(result) *result=t->result;
    return 0;
}
