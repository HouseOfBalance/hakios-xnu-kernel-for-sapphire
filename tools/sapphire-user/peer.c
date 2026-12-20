/* A transitive Mach-O dependency, initialized before libProbe. */
static volatile int ordinal;
__attribute__((constructor)) static void start_peer(void) { ordinal++; }
int peer_ready(void) { return ordinal==1; }
