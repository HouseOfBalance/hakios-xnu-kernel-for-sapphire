/* Native test only. Caller owns fresh copies of the three images. */
#include <stdint.h>
#include "macho.h"
void *memset(void *dst,int value,__SIZE_TYPE__ n) {
    volatile byte *p=dst;
    while(n--) *p++=value;
    return dst;
}
int check(int test,byte *a,u32 alen,byte *b,u32 blen,byte *c,u32 clen) {
    Image lib={.base=a,.length=alen}, probe={.base=b,.length=blen},f={.base=c,.length=clen};
    if(!parse(&lib,1)||!parse(&probe,1))return -1;
    probe.libs[0]=&lib;
    if(!fix(&lib)||!fix(&probe)||!install_tls(&lib,1))return -2;
    uint32_t *h=(uint32_t*)f.base;
    if(test==1) h[2]=2;                    /* arm64e */
    if(test==2) h[9]=0;                    /* invalid command size */
    if(test==3) f.length--;                /* truncated linkedit */
    if(test==4) h[4]--;                    /* trailing commands */
    int ok=parse(&f,0);
    if(ok) {
        f.libs[0]=&lib;
        f.libs[1]=&probe;
        u32 *hdr=(u32 *)(f.base+f.chains[2]);
        u32 *starts=(u32*)((byte*)hdr+hdr[1]);
        byte *seg=(byte*)starts+starts[3];
        if(test==5) hdr[2]=0xffffffff;
        if(test==6) seg[6]=1;              /* authenticated format */
        if(test==7) seg[22]=0xff,seg[23]=0x3f;
        if(test==8) ((byte*)hdr)[hdr[2]]=7;
        if(test==9) starts[3]=0x80000000;
        if(test==10) hdr[5]=99;
        if(test==11) {
            /* Convert the fixture's one data rebase to PTR_64_OFFSET, leaving
             * the bindings (and library order) intact. */
            u32 *data=(u32*)((byte*)starts+starts[4]);
            u64 *slots=(u64*)(f.base+data[2]);
            if((slots[2]>>63) || slots[2]<f.preferred) return -3;
            slots[2]-=f.preferred;
            ((u16*)data)[3]=6;
        }
        if(test==12) ((byte*)hdr)[hdr[2]+1]|=1;
        if(test==13) hdr[6]=1;
        if(test==14) starts[0]++;
        if(test==15) hdr[4]=0;
        ok=fix(&f);
        if(ok && test==11) {
            u32 *data=(u32*)((byte*)starts+starts[4]);
            u64 *slots=(u64*)(f.base+data[2]);
            if(*(u32*)slots[2]!=41) return -4;
        }
    }
    return ok;
}
