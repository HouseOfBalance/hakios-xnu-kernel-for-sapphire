#include "resources.h"
enum { OK,DEPENDENCY,DUPLICATE,BUSY,INJECTED,INVALID };
enum { CX=1,GX=2,S3=1,S5=2,NO_FAIL=CLOCKS+2 };
typedef struct { unsigned parents,rails,clocks,refs[GATES],busy; } Power;
static int rail(Power *p,unsigned which,unsigned on) {
    if(which!=CX && which!=GX) return INVALID;
    if(!!(p->rails&which)==on) return DUPLICATE;
    if(!on && p->busy) return BUSY;
    if(on) {
        if(!(p->parents&S3) || (which==GX && !(p->rails&CX))) return DEPENDENCY;
        p->rails|=which;
    } else {
        if(p->clocks || (which==CX && (p->rails&GX))) return DEPENDENCY;
        p->rails&=~which;
    }
    return OK;
}
static int clock_vote(Power *p,unsigned i,unsigned on) {
    if(i>=CLOCKS) return INVALID;
    unsigned bit=1u<<i;
    if(!!(p->clocks&bit)==on) return DUPLICATE;
    if(on) {
        if(p->rails!=(CX|GX) || (clk_requires[i] && !(p->parents&S5)) ||
           (p->clocks&clk_requires[i])!=clk_requires[i]) return DEPENDENCY;
        p->refs[clk_slot[i]]++;
        p->clocks|=bit;
    } else {
        if(p->busy) return BUSY;
        for(unsigned j=0;j<CLOCKS;j++)
            if((p->clocks&(1u<<j)) && (clk_requires[j]&bit)) return DEPENDENCY;
        p->refs[clk_slot[i]]--;
        p->clocks&=~bit;
    }
    return OK;
}
static unsigned enabled_gates(Power *p) {
    unsigned count=0;
    for(unsigned i=0;i<GATES;i++) count+=!!p->refs[i];
    return count;
}
static int step(Power *p,unsigned i,unsigned on) {
    return i<2?rail(p,1u<<i,on):clock_vote(p,clk_order[i-2],on);
}
static int startup(Power *p,unsigned fail) {
    if(p->rails || p->clocks) return DUPLICATE;
    for(unsigned i=0;i<CLOCKS+2;i++) {
        int rc=fail==i?INJECTED:step(p,i,1);
        if(rc) {
            while(i) step(p,--i,0);
            return rc;
        }
    }
    return OK;
}
static int shutdown(Power *p) {
    if(p->busy) return BUSY;
    if(!p->rails) return DUPLICATE;
    for(unsigned i=CLOCKS+2;i>0;i--) {
        int rc=step(p,i-1,0);
        if(rc!=OK && rc!=DUPLICATE) return rc;
    }
    return OK;
}
