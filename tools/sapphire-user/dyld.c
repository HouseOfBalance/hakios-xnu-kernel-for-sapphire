/* Private dyld for the read-only lab root. Only load flat /usr/lib names.
 * XNU validates and maps the executable. Each library is mapped once.
 * A cycle, unsupported relocation or protection failure exits the child. */
#include "../qemu-init/init.h"
#include "macho.h"

typedef struct { Image lib[MAXLIB]; Image *order[MAXLIB+1]; u32 used,ready,ninit; } Cache;
static void clear(void *p,u32 bytes) {
    volatile byte *b=p;
    while(bytes--) *b++=0;
}
#include "library_path.h"
static int protect(Image *f,Segment *s,int how) {
    return syscall6(74,(long)f->base+rva(f,s),s->len,how,0,0,0)==0;
}
static int load(Image *f,const char *name,const char *path) {
    long fd=syscall6(SYS_open,(long)path,0,0,0,0,0);
    if(fd<0) return 102;
    struct stat64_head st;
    long addr=-1;
    if(!syscall6(339,fd,(long)&st,0,0,0,0) && st.size>=PAGE && st.size<=LIMIT)
        addr=syscall6(197,0,st.size,1,2,fd,0); /* R, private */
    if(addr<0) return 103;
    f->length=st.size;
    f->base=(byte*)addr;
    if(!parse(f,1) || !equal(f->id,name,128)) return 104;
    /* Keep the read-only file for metadata. Allocate BSS as zeroed private
     * memory. Replace only the reserved text pages with file-backed RX. */
    long vm=syscall6(197,0,rva(f,f->link),3,0x1002,-1,0);
    if(vm<0 || syscall6(197,vm,f->text->len,5,0x12,fd,0)!=vm) return 105;
    syscall6(SYS_close,fd,0,0,0,0,0);
    for(u32 i=0;i<f->nseg;i++) {
        Segment *s=f->seg[i];
        if(s->prot!=3) continue;
        volatile byte *dst=(byte*)vm+rva(f,s);
        for(u32 j=0;j<s->len;j++) dst[j]=f->base[s->off+j];
    }
    f->base=(byte*)vm;
    return 0;
}
static int bind_image(Cache *cache,Image *f,u32 index) {
    for(u32 i=0;i<f->ndep;i++) {
        const char *name=f->deps[i];
        char path[96];
        if(!library_path(name,index!=0,path)) return 106;
        u32 j=0;
        while(j<cache->used && !equal(cache->lib[j].id,name,128)) {
            char existing[96];
            if(!library_path(cache->lib[j].id,1,existing) || equal(existing,path,96)) return 106;
            j++;
        }
        if(j==cache->used) {
            if(j==MAXLIB) return 107;
            cache->used++;
            int err=load(&cache->lib[j],name,path);
            if(!err) err=bind_image(cache,&cache->lib[j],j+1);
            if(err) return err;
            cache->ready|=1u<<j;
        }
        if(!(cache->ready&(1u<<j))) return 108;
        f->libs[i]=&cache->lib[j];
    }
    if(!fix(f) || !install_tls(f,index)) return 109;
    if(f->ro && !protect(f,f->ro,1)) return 110;
    cache->order[cache->ninit++]=f;
    return 0;
}
static int launch_main(long *sp) {
    Cache cache;
    Image exe;
    clear(&cache,sizeof(cache));
    clear(&exe,sizeof(exe));
    exe.base=(byte*)sp[0];
    exe.length=LIMIT; /* the validated last __LINKEDIT sets the actual extent */
    if(!parse(&exe,0)) return 101;
    int err=bind_image(&cache,&exe,0);
    if(err) return err;
    /* All imports, protections and TLV descriptors are ready before any
     * user initializer executes. Dependencies precede their dependents. */
    for(u32 i=0;i<cache.ninit;i++) {
        Image *f=cache.order[i];
        u32 *offsets=(u32*)(f->base+f->init);
        for(u32 j=0;j<f->init_count;j++)
            ((void (*)(void))(f->base+offsets[j]))();
    }
    int result=((int (*)(int,char **))(exe.base+exe.entry))((int)sp[1],(char **)(sp+2));
    /* Template pointers in TLV descriptors must outlive main, even with
     * sibling-call optimization. */
    __asm__ volatile ("" : : "r"(&cache),"r"(&exe) : "memory");
    return result;
}
__asm__(".globl _start\n_start:\n\tmov x0, sp\n\tand x9, x0, #-16\n\tmov sp, x9\n\tb _enter\n");
void enter(long *sp) {
    syscall6(SYS_exit,launch_main(sp),0,0,0,0,0);
    __builtin_trap();
}
