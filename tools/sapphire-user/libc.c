/* Small Darwin libc subset. Only syscall veneers and pure functions. */
#include "../qemu-init/init.h"
extern int *__error(void);
static long checked(long value) {
    if(value<0) { *__error()=(int)-value; return -1; }
    return value;
}
long write(int fd, const void *p, size_t n) { return checked(syscall6(SYS_write,fd,(long)p,n,0,0,0)); }
long read(int fd, void *p, size_t n) { return checked(syscall6(SYS_read,fd,(long)p,n,0,0,0)); }
int open(const char *p, int how) { return checked(syscall6(SYS_open,(long)p,how,0,0,0,0)); }
int close(int fd) { return checked(syscall6(SYS_close,fd,0,0,0,0,0)); }
int getpid(void) { return syscall6(SYS_getpid,0,0,0,0,0,0); }
int getppid(void) { return syscall6(39,0,0,0,0,0,0); }
int getuid(void) { return syscall6(24,0,0,0,0,0,0); }
int dup2(int fd, int to) { return checked(syscall6(90,fd,to,0,0,0,0)); }
size_t strlen(const char *p) { size_t n=0; while(p[n]) n++; return n; }
int strcmp(const char *p,const char *q) {
    while (*p && *p == *q) { p++; q++; }
    return (unsigned char)*p-(unsigned char)*q;
}
int sysctlbyname(const char *key, void *buf, size_t *n, void *data, size_t len) {
    return checked(syscall6(SYS_sysctlbyname,(long)key,strlen(key),(long)buf,(long)n,(long)data,len));
}

int memcmp(const void *a,const void *b,size_t n) {
    const unsigned char *x=a,*y=b;
    for(size_t i=0;i<n;i++) if(x[i]!=y[i]) return x[i]-y[i];
    return 0;
}
void *mmap(void *p,size_t n,int prot,int flags,int fd,long off) {
    return (void*)checked(syscall6(197,(long)p,n,prot,flags,fd,off));
}
int mprotect(void *p,size_t n,int how) { return checked(syscall6(74,(long)p,n,how,0,0,0)); }
int munmap(void *p,size_t n) { return checked(syscall6(73,(long)p,n,0,0,0,0)); }
int gettimeofday(void *tv,void *tz) { return checked(syscall6(SYS_gettimeofday,(long)tv,(long)tz,0,0,0,0)); }
int usleep(unsigned us) {
    long tv[2]={us/1000000,us%1000000};
    return checked(syscall6(93,0,0,0,0,(long)tv,0));
}
unsigned task_self_trap(void) { return trap8(-28,0,0,0,0,0,0,0,0); }
unsigned mach_thread_self(void) { return trap8(-27,0,0,0,0,0,0,0,0); }
int mach_port_deallocate(unsigned task,unsigned port) { return trap8(-18,task,port,0,0,0,0,0,0); }
