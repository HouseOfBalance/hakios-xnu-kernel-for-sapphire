/* No SDK used. Exercise the subset this freestanding libSystem implements. */
typedef unsigned long word;
typedef void *Thread;
extern int pthread_create(Thread *,const void *,void *(*)(void *),void *);
extern int pthread_join(Thread,void **),pthread_key_create(word *,void (*)(void *));
extern Thread pthread_self(void);
extern int pthread_setspecific(word,const void *);
extern void *pthread_getspecific(word);
extern int pthread_threadid_np(Thread, unsigned long long *);
extern int gettimeofday(long *,void *),usleep(unsigned);
extern int * __error(void);
extern unsigned task_self_trap(void),mach_thread_self(void);
extern int mach_port_deallocate(unsigned,unsigned);
extern long write(int,const void *,word), read(int,void *,word);
extern int open(const char *,int),close(int);
extern void *mmap(void *,word,int,int,int,long);
extern int munmap(void *,word),mprotect(void *,word,int);
extern word strlen(const char *);
extern int memcmp(const void *,const void *,word);
extern int module_tls(int);
extern int pthread_key_delete(word);
extern int lib_ready(void);
static word key;
static unsigned cleanups[3];
static void cleanup(void *arg) {
    word n=(word)arg;
    if(n<1 || n>2 || pthread_getspecific(key)) return;
    if(++cleanups[n]==1) pthread_setspecific(key,arg);
}
static unsigned long long ids[3];
static __thread volatile int initialized=37;
static __thread volatile int zero;
static void *worker(void *arg) {
    word n=(word)arg;
    if(!pthread_self() || pthread_threadid_np(0,&ids[n]) || !ids[n]) return 0;
    if(module_tls(70+n)!=91 || initialized!=37 || zero!=0 || pthread_getspecific(key)) return 0;
    initialized+=n; zero=n;
    if(pthread_setspecific(key,arg)) return 0;
    if(open("/no-such-file",0)!=-1 || *__error()!=2) return 0;
    *__error()=80+n;
    if(usleep(12000)) return 0;
    if(module_tls(0)!=70+(int)n || initialized!=37+(int)n || zero!=(int)n || pthread_getspecific(key)!=arg ||
       *__error()!=80+(int)n) return 0;
    return (void*)(100+n);
}
int main(int argc,char **argv) {
    if(argc!=2) return 20;
    int fd=0;
    for(char *q=argv[1];*q;q++) fd=fd*10+*q-'0';
    unsigned task=task_self_trap(),thread=mach_thread_self();
    if(!task || !thread || task==thread || mach_port_deallocate(task,thread)) return 21;
    long tv[2]={0};
    if(gettimeofday(tv,0) || !tv[0]) return 22;
    char *buf=mmap(0,16384,3,0x1002,-1,0);
    if(buf==(void*)-1) return 23;
    int file=open("/etc/motd",0);
    if(file<0 || read(file,buf,16384)<8 || close(file) || mprotect(buf,16384,1) ||
       memcmp(buf,"Sapphire",8) || munmap(buf,16384)) return 24;
    const char *ok="PASS SYSCALL file vm time mach ports\n";
    write(fd,ok,strlen(ok));
    word old;
    if(!lib_ready() || pthread_key_create(&old,cleanup) || pthread_setspecific(old,(void*)1) ||
       pthread_key_delete(old) || pthread_key_delete(old)!=22 || cleanups[1]) return 31;
    if(module_tls(50)!=91 || pthread_key_create(&key,cleanup) || pthread_threadid_np(0,&ids[0]) ||
       initialized!=37 || zero || pthread_setspecific(key,(void*)55)) return 25;
    if(old==key || pthread_getspecific(old) || pthread_setspecific(old,(void*)1)!=22) return 32;
    initialized=200; zero=93; *__error()=123;
    Thread a,b; void *x,*y;
    if(pthread_create(&a,0,worker,(void*)1) || pthread_create(&b,0,worker,(void*)2)) return 26;
    if(pthread_join(a,&x) || pthread_join(b,&y)) return 27;
    if(x!=(void*)101 || y!=(void*)102 || !ids[0] || ids[0]==ids[1] ||
        ids[1]==ids[2] || ids[0]==ids[2]) return 28;
    if(module_tls(0)!=50 || initialized!=200 || zero!=93 || pthread_getspecific(key)!=(void*)55 || *__error()!=123) return 29;
    if(pthread_join(a,&x)==0) return 30;
    if(cleanups[1]!=2 || cleanups[2]!=2 || pthread_key_delete(key)) return 33;
    ok="PASS DARWIN loader_path peer ctor TSD stale key rejected 4 destructors\n";
    write(fd,ok,strlen(ok));
    ok="PASS TLS main + 2 bsdthreads, keys, errno, two TLV modules init/zero, join\n";
    write(fd,ok,strlen(ok));
    return 0;
}
