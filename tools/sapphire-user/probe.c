/* Exercise a dependent library with cross-image imports, BSS and data rebases. */
extern int getpid(void);
extern unsigned long strlen(const char *);
extern int peer_ready(void);
int counter;
static volatile int stage;
__attribute__((constructor)) static void init_lib(void) { stage+=peer_ready(); }
int lib_ready(void) { return stage==1; }
static __thread int instance=91;
int module_tls(int n) { int old=instance; instance=n; return old; }
int numbers[]={5,8,13,21};
static int *volatile data=&numbers[2];
static int (*volatile pid)(void)=getpid;
int compute(int expected) {
    return lib_ready() && pid()==expected && *data==13 && strlen("shared")==6 && counter++==0;
}
