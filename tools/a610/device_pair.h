/* Both queues use BASE, generation 1 and the same fence sequence numbers.
 * Only the ASID distinguishes their translations and completions. */
static Device pair[2];
static Backing shared;
static int start_pair(void) {
    clear_bytes(&shared,sizeof(shared));
    clear_bytes(pair,sizeof(pair));
    shared.before=0x610a; shared.after=0x610b;
    for(unsigned n=0;n<2;n++) {
        Device *d=pair+n;
        d->mem.asid=n+1;
        d->mem.pool=&shared;
        d->epoch=1;
        d->power.parents=S3|S5;
        CHECK(!startup(&d->power,NO_FAIL));
        CHECK(!map_pages(&d->mem,BASE,PA0+2*n*PAGE_BYTES,PAGE_BYTES,RW));
    }
    return 0;
}
