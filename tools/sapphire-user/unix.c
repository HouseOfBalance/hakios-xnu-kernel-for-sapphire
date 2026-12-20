/* Independent dynamic Mach-O programs. The launcher passes its pipe as argv[1]. */
typedef __SIZE_TYPE__ size_t;
extern long write(int, const void *, size_t);
extern size_t strlen(const char *);
extern int strcmp(const char *,const char *), getpid(void), getppid(void), getuid(void), dup2(int,int);
extern int sysctlbyname(const char *,void *,size_t *,void *,size_t);
static void out(const char *s) { write(1,s,strlen(s)); }
static void number(unsigned x) {
    char digits[12]; unsigned i=sizeof(digits);
    do { digits[--i]='0'+x%10; x/=10; } while (x);
    write(1,digits+i,sizeof(digits)-i);
}
static int field(const char *key) {
    char buf[512]; size_t n=sizeof(buf);
    if (sysctlbyname(key,buf,&n,0,0) < 0 || !n || n>sizeof(buf)) return 1;
    buf[sizeof(buf)-1]=0;
    out(buf);
    return 0;
}
int main(int argc, char **argv) {
    if(argc<2) return 2;
    unsigned fd=0;
    for(char *q=argv[1];*q;q++) {
        if (*q<'0'||*q>'9'||fd>1000) return 2;
        fd=fd*10+*q-'0';
    }
    if(dup2(fd,1)<0) return 3;
    if(!strcmp(argv[0],"getpid")) {
        out("child pid="); number(getpid()); out(" ppid="); number(getppid()); out("\n");
    } else if(!strcmp(argv[0],"whoami")) {
        if(!getuid()) out("root\n"); else {number(getuid());out("\n");}
    } else {
        const char *flag=argc>2?argv[2]:"-s";
        int all=!strcmp(flag,"-a");
        if(all || !strcmp(flag,"-s")) { if(field("kern.ostype")) return 4; }
        if(all) out(" ");
        if(all || !strcmp(flag,"-r")) { if(field("kern.osrelease")) return 4; }
        if(all) out(" ");
        if(all || !strcmp(flag,"-m")) { if(field("hw.machine")) return 4; }
        if(!all && strcmp(flag,"-s") && strcmp(flag,"-m") && strcmp(flag,"-r")) {
            out("usage: uname [-smra]\n"); return 1;
        }
        out("\n");
    }
    return 0;
}
