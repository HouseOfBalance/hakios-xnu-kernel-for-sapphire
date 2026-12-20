/* Trusted, locally built little-endian arm64 images. Keep file offsets separate
 * from VM addresses (zero-fill does not consume file bytes). Parse the metadata before modifying any private writable pages.
 * Layout definitions: Apple's loader.h and mach-o/fixup-chains.h. */
#include "tls.h"
typedef uint8_t byte;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
enum { PAGE=16384, LIMIT=16*1024*1024, MAXSEG=8, MAXLIB=6 };
typedef struct {
    u32 cmd,size;
    char name[16];
    u64 addr,mem,off,len;
    u32 maxprot,prot,nsects,flags;
} Segment;
typedef struct { u32 strx; byte type,sect; u16 desc; u64 value; } Symbol;
typedef struct Image Image;
struct Image {
    byte *base,*metadata;
    Template tls;
    u64 descriptors,count,tls_addr,init,init_count,code,code_len;
    u64 length,preferred,entry;
    u32 nseg,ndep;
    Segment *seg[MAXSEG],*text,*link,*ro;
    const char *deps[MAXLIB],*id;
    Image *libs[MAXLIB];
    u32 *chains,*sym;
};
static int equal(const char *a,const char *b,u32 max) {
    while(max--) {
        if(*a!=*b) return 0;
        if(!*a) return 1;
        ++a; ++b;
    }
    return 0;
}
static int span(u64 limit,u64 off,u64 size) {
    return off<=limit && size<=limit-off;
}
static int in_link(Image *f,u64 off,u64 size) {
    return off>=f->link->off && span(f->length,off,size);
}
static const char *string_at(byte *b,u32 size,u32 off) {
    for(u32 i=off;i<size;i++) if(!b[i]) return (const char*)b+off;
    return 0;
}
static u64 rva(Image *f,Segment *s) { return s->addr-f->preferred; }
static byte *metadata(Image *f,u32 off) { return f->metadata+(off-f->link->off); }
static int segment(Image *f,Segment *s,int lib) {
    if(f->nseg==MAXSEG || s->size<72 || 72+80ULL*s->nsects!=s->size) return 0;
    f->seg[f->nseg++]=s;
    if(equal(s->name,"__PAGEZERO",16))
        return !lib && f->nseg==1 && !s->addr && !s->prot && !s->len && !s->nsects;
    if(!s->mem || s->mem<s->len || s->off%PAGE || !span(f->length,s->off,s->len) ||
        s->maxprot!=s->prot || f->link) return 0;
    if(equal(s->name,"__TEXT",16)) {
        if(f->text || s->len!=s->mem || s->off || s->prot!=5 || s->addr%PAGE || s->addr>~(u64)0-LIMIT) return 0;
        f->text=s;
        f->preferred=s->addr;
    } else {
        if(!f->text || s->addr<f->preferred || !span(LIMIT,rva(f,s),s->mem)) return 0;
        Segment *prev=f->seg[f->nseg-2];
        if(s->off!=prev->off+prev->len || s->addr!=prev->addr+prev->mem) return 0;
        if(equal(s->name,"__LINKEDIT",16)) {
            if(s->prot!=1 || s->nsects || s->mem!=s->len) return 0;
            f->link=s;
            return 1;
        }
        if(s->prot!=3) return 0;
        if(equal(s->name,"__DATA_CONST",16)) {
            if(f->ro) return 0;
            f->ro=s;
        } else if(!equal(s->name,"__DATA",16)) return 0;
    }
    if(s->len%PAGE || s->mem%PAGE) return 0;
    for(u32 i=0;i<s->nsects;i++) {
        u32 *q=(u32*)(s+1)+20*i;
        u64 addr=((u64*)q)[4],size=((u64*)q)[5];
        u32 type=q[16]&255;
        if(addr<s->addr || !span(s->mem,addr-s->addr,size) ||
            (type!=1 && type!=18 &&
             (q[12]!=addr-s->addr+s->off || !span(s->len,addr-s->addr,size)))) return 0;
        if(type==9 || type==10 || type==20 || type==21) return 0;
        if(s==f->text && equal((char*)q,"__text",16)) {
            if(f->code_len || addr-f->preferred<32+((u32*)f->base)[5]) return 0;
            f->code=addr-f->preferred;
            f->code_len=size;
        }
        if(type==22) { /* S_INIT_FUNC_OFFSETS */
            if(s!=f->text || f->init_count || !size || addr%4 || size%4 || size>256) return 0;
            f->init=addr-f->preferred;
            f->init_count=size/4;
        }
        if(type>=17 && type<=19 && (s->prot!=3 || q[13]>4)) return 0;
        if(type==19) {
            if(f->count || addr%8 || !size || size%sizeof(Descriptor)) return 0;
            f->descriptors=addr-f->preferred;
            f->count=size/sizeof(Descriptor);
        }
        if(type==17 || type==18) {
            if(!f->tls_addr) f->tls_addr=addr;
            if(addr<f->tls_addr || addr-f->tls_addr<f->tls.total ||
               !span(TLS_BYTES,addr-f->tls_addr,size)) return 0;
            if(type==17) {
                if(f->tls.total) return 0;
                f->tls.initialized=size;
            }
            f->tls.total=addr-f->tls_addr+size;
        }
    }
    return 1;
}
static int parse(Image *f,int lib) {
    u32 *h=(u32*)f->base;
    if(f->length<PAGE || f->length>LIMIT || h[0]!=0xfeedfacf || h[1]!=0x100000c ||
       h[2]!=0 || h[3]!=(lib?6u:2u) || h[4]>96 || h[5]>PAGE-32) return 0;
    u32 off=32,end=32+h[5];
    for(u32 i=0;i<h[4];i++) {
        if(!span(end,off,8)) return 0;
        u32 *c=(u32*)(f->base+off);
        if(c[1]<8 || c[1]%8 || !span(end,off,c[1])) return 0;
        switch(c[0]) {
        case 25: if(!segment(f,(Segment*)c,lib)) return 0; break;
        case 2:
            if(c[1]!=24 || f->sym) return 0;
            f->sym=c; break;
        case 0x80000034:
            if(c[1]!=16 || f->chains) return 0;
            f->chains=c; break;
        case 0x80000028:
            if(lib || f->entry || c[1]!=24) return 0;
            f->entry=((u64*)c)[1]; break;
        case 12: case 13: {
            if(c[1]<24 || c[2]<24) return 0;
            const char *name=string_at((byte*)c,c[1],c[2]);
            if(!name) return 0;
            if(c[0]==13) {
                if(!lib || f->id) return 0;
                f->id=name;
            } else {
                if(f->ndep==MAXLIB) return 0;
                f->deps[f->ndep++]=name;
            }
            break;
        }
        case 0x2c: if(c[1]!=24 || c[4]) return 0; break;
        case 0x80000033: break; /* exports resolved from nlist */
        case 0x22: case 0x80000022: return 0;
        default: if(c[0]&0x80000000) return 0;
        }
        off+=c[1];
    }
    if(off!=end || !f->text || !f->link || !f->chains || !f->sym) return 0;
    u64 used=f->link->off+f->link->len;
    if(lib && used!=f->length) return 0;
    f->length=used;
    f->metadata=f->base+(lib?f->link->off:rva(f,f->link));
    u32 *s=f->sym,*c=f->chains;
    if(s[2]%8 || c[2]%4 || !in_link(f,s[2],16ULL*s[3]) ||
       !in_link(f,s[4],s[5]) || !in_link(f,c[2],c[3]) || c[3]<28) return 0;
    if(!f->code_len) return 0;
    u32 *inits=(u32*)(f->base+f->init);
    for(u32 i=0;i<f->init_count;i++) {
        if(inits[i]%4 || inits[i]<f->code || inits[i]-f->code>=f->code_len) return 0;
    }
    return lib ? f->id!=0 : (f->entry>=f->code && !(f->entry&3) && f->entry-f->code<f->code_len);
}
static int valid_target(Image *f,u64 rva) {
    return rva>=32+((u32*)f->base)[5] && rva<f->link->addr-f->preferred;
}
static u64 lookup(Image *f,const char *name,u64 add) {
    u32 *s=f->sym;
    Symbol *tab=(Symbol*)metadata(f,s[2]);
    for(u32 i=0;i<s[3];i++) {
        Symbol e=tab[i];
        if(e.type!=15 || !e.sect || e.strx>=s[5] || e.value<f->preferred) continue;
        u64 rva=e.value-f->preferred;
        if(valid_target(f,rva) && add<f->link->addr-f->preferred-rva &&
           equal((char*)metadata(f,s[4])+e.strx,name,s[5]-e.strx))
            return (u64)f->base+rva+add;
    }
    return 0;
}
static int chain(Image *f,byte *page,u32 offset,u32 size,u32 format,u32 *hdr) {
    byte *b=(byte*)hdr;
    u32 *imports=(u32*)(b+hdr[2]);
    for(;;) {
        if(offset%8 || !span(size,offset,8)) return 0;
        u64 *location=(u64*)(page+offset),raw=*location;
        u32 next=(raw>>51)&4095;
        if(raw>>63) {
            u32 index=raw&0xffffff;
            if(index>=hdr[4] || ((raw>>32)&0x7ffff)) return 0;
            u32 imp=imports[index],ordinal=imp&255;
            if(!ordinal || ordinal>f->ndep || (imp&256)) return 0;
            const char *name=string_at(b+hdr[3],f->chains[3]-hdr[3],imp>>9);
            Image *lib=f->libs[ordinal-1];
            if(!lib || !name) return 0;
            u64 target=lookup(lib,name,(raw>>24)&255);
            if(!target) return 0;
            *location=target;
        } else {
            if((raw>>36)&0x7fff) return 0; /* no tagged pointers */
            u64 target=raw&0xfffffffffULL;
            if(format==2) {
                if(target<f->preferred) return 0;
                target-=f->preferred;
            }
            if(!valid_target(f,target)) return 0;
            *location=(u64)f->base+target;
        }
        if(!next) return 1;
        offset+=next*4;
    }
}
static int fix(Image *f) {
    byte *b=metadata(f,f->chains[2]);
    u32 *h=(u32*)b,n=f->chains[3];
    if(h[0] || h[5]!=1 || h[6] || h[1]<28 || h[1]%4 || h[2]%4 ||
       h[3]>n || !span(h[3],h[2],4ULL*h[4]) || !span(h[2],h[1],4+4*f->nseg)) return 0;
    u32 *starts=(u32*)(b+h[1]);
    if(starts[0]!=f->nseg) return 0;
    u32 limit=h[2]-h[1];
    for(u32 i=0;i<f->nseg;i++) {
        u32 at=starts[1+i];
        if(!at) continue;
        Segment *s=f->seg[i];
        if(s->prot!=3 || at%4 || at<4+4*f->nseg || !span(limit,at,22)) return 0;
        u32 *a=(u32*)((byte*)starts+at);
        u16 *p=(u16*)a;
        u32 size=p[2],fmt=p[3],pages=p[10];
        if(!span(limit,at,a[0]) || a[0]<22+2*pages || (size!=PAGE && size!=4096) ||
            (fmt!=2 && fmt!=6) || a[2]!=rva(f,s) || a[3] || a[4] || pages>s->len/size) return 0;
        for(u32 j=0;j<pages;j++) {
            u32 start=p[11+j];
            if(start!=65535 && !chain(f,f->base+rva(f,s)+size*j,start,size,fmt,h)) return 0;
        }
    }
    return 1;
}

static int install_tls(Image *f,u32 index) {
    if(!f->count) return !f->tls.total;
    if(!f->tls.total || index>=MODULES) return 0;
    f->tls.data=f->base+(f->tls_addr-f->preferred);
    f->tls.index=index;
    Descriptor *d=(Descriptor*)(f->base+f->descriptors);
    for(u32 i=0;i<f->count;i++) {
        if(!d[i].function || d[i].key || d[i].offset>=f->tls.total) return 0;
        d[i].key=&f->tls;
    }
    return 1;
}
