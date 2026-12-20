/* The loader installs a pointer to the read-only template in descriptor.key.
 * Each program has its own bounded set of modules and per-thread copies. */
enum { MODULES=7, TLS_BYTES=256 };
typedef struct {
    const unsigned char *data;
    unsigned long index, initialized, total;
} Template;
typedef struct {
    void *function;
    const Template *key;
    unsigned long offset;
} Descriptor;
