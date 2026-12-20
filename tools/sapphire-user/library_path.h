/* Only a dylib already loaded from the flat /usr/lib directory may
 * use @loader_path. Keep the original install name for ID checks. */
static int library_path(const char *name,int from_library,char out[96]) {
    const char *base="/usr/lib/";
    const char *prefix=from_library && *name=='@' ? "@loader_path/" : base;
    while(*prefix) if(*prefix++!=*name++) return 0;
    while(*base) *out++=*base++;
    const char *p=name;
    while(*p) {
        char c=*p++;
        if(p-name>80 || !((c>='a' && c<='z') || (c>='A' && c<='Z') ||
            (c>='0' && c<='9') || c=='.' || c=='_')) return 0;
        *out++=c;
    }
    *out=0;
    return p-name>6 && equal(p-6,".dylib",7);
}
