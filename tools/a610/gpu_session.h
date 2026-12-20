/* Single dispatcher, one in-flight word per context. Clients hold neither
 * mappings nor physical addresses. Reject bad offsets before arithmetic. */
static int enqueue_word(Device *d,unsigned index,unsigned value,unsigned *id) {
    if(index>=PAGE_BYTES/4) return BOUNDS;
    if(d->power.busy) return BUSY;
    if(d->issued>=0xffffffffu) return EXHAUSTED;
    Entry *e=lookup_page(&d->mem,BASE);
    if(!e) return UNMAPPED;
    Addr ticket;
    int rc=submit_checked(d,BASE+4*index,value,e->generation,&ticket);
    if(!rc) *id=(unsigned)ticket;
    return rc;
}
static int read_fence(Device *d,unsigned index,unsigned id,unsigned *value) {
    if(index>=PAGE_BYTES/4) return BOUNDS;
    Event ev=capture_event(d);
    if(!id || ev.id!=id || d->history[id%HISTORY].va!=BASE+4*index) return STALE;
    int rc=deliver(d,ev);
    if(rc) return rc;
    Addr pa=lookup_page(&d->mem,BASE)->pa+4*index;
    rc=cpu_sync(&d->mem,pa,INVALIDATE);
    return rc?rc:cpu_word(&d->mem,pa,value,READ);
}
/* A single path for both normal close and death. Cancel pinned work before
 * issuing TLBI. Storage stays quarantined until the matching ack arrives. */
static int disconnect_gpu(Device *d,Ack *ack) {
    Entry *e=lookup_page(&d->mem,BASE);
    if(!e) return UNMAPPED;
    int rc=defer_page(&d->mem,BASE,e->generation);
    if(rc) return rc;
    if(d->power.busy) {
        acquire(d);
        recover(d,CANCELED);
        release(d);
    }
    return issue(d,BASE,e->generation,ack);
}
/* Retain the old epoch, next generation and fence sequence across restart. */
static int reopen_gpu(Device *d) {
    if(lookup_page(&d->mem,BASE) || d->power.busy) return BUSY;
    int rc=startup(&d->power,NO_FAIL);
    if(rc) return rc;
    Addr pa=PA0+(d->mem.asid-1)*2*PAGE_BYTES;
    rc=map_pages(&d->mem,BASE,pa,PAGE_BYTES,RW);
    if(rc) shutdown(&d->power);
    return rc;
}
static int free_gpu(Device *d,Ack ack) {
    Entry *e=lookup_page(&d->mem,BASE);
    if(!e || ack.va!=BASE) return STALE;
    unsigned offset=e->pa-PA0;
    int rc=acknowledge(d,ack);
    if(rc) return rc;
    clear_bytes(shared.data+offset,PAGE_BYTES);
    clear_bytes(shared.shadow+offset,PAGE_BYTES);
    return shutdown(&d->power);
}
