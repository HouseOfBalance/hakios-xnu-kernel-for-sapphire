/* Same pure-C model compiled for host x86_64 and as an XNU arm64 Mach-O. */
#include "ring.h"
#define REQUIRE(x) do { if(!(x)) return __LINE__; } while(0)
int ring_test(void) {
    Ring q;
    q.read=q.write=0;
    REQUIRE(header(1)==0x70100001 && header(3)==0x70108003);
    REQUIRE(!valid_iova(0xfffff000ULL,8192) && valid_iova(0xfffff000ULL,4096));
    REQUIRE(!valid_iova(1,4096) && !valid_iova(4096,0));
    REQUIRE(!push(&q,0,0) && !push(&q,WORDS,0));
    REQUIRE(push(&q,WORDS-2,7));
    REQUIRE(!push(&q,1,8) && q.write==WORDS-1 && !q.read);
    REQUIRE(consume(&q,7)==1);
    REQUIRE(push(&q,3,9) && q.write==3);
    q.words[WORDS-1]^=1u<<15;
    REQUIRE(consume(&q,9)<0 && q.read==WORDS-1);
    q.words[WORDS-1]=header(4);
    REQUIRE(consume(&q,9)<0 && q.read==WORDS-1);
    q.words[WORDS-1]=header(3);
    REQUIRE(consume(&q,9)==1 && consume(&q,0)==0);
    for(unsigned i=0;i<4096;i++) {
        REQUIRE(push(&q,1+i%13,i));
        REQUIRE(push(&q,1,i+1));
        REQUIRE(consume(&q,i)==1 && consume(&q,i+1)==1);
    }
    REQUIRE(q.read==q.write);
    return 0;
}
#ifdef QEMU_PROGRAM
extern long write(int,const void*,unsigned long);
int main(int argc,char **argv) {
    if(argc!=2) return 1;
    int fd=0;
    for(char *q=argv[1];*q;q++) fd=fd*10+*q-'0';
    int code=ring_test();
    if(code) return code;
    const char msg[]="PASS A610 CPU model 8192 NOP packets, wrap, full, parity, length, IOVA\n";
    write(fd,msg,sizeof(msg)-1);
    return 0;
}
#endif
