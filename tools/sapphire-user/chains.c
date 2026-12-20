extern long write(int,const void *,unsigned long);
extern int getpid(void), compute(int);
extern int numbers[], counter;
static int (*volatile call)(int)=compute;
static int *volatile external=&numbers[3];
static int value=41;
static int *volatile local=&value;
extern int lib_ready(void);
static volatile int constructed;
__attribute__((constructor)) static void init_exe(void) {
    if(lib_ready()) constructed++;
}
int main(int argc,char **argv) {
    if(argc!=2 || constructed!=1 || !call(getpid()) || counter!=1 || *external!=21 || ++*local!=42) return 12;
    int fd=0;
    for(char *p=argv[1];*p;p++) fd=fd*10+*p-'0';
    const char msg[]="PASS CHAIN rebase bind ordinal addend bss constructors\n";
    return write(fd,msg,sizeof(msg)-1)==sizeof(msg)-1?0:13;
}
