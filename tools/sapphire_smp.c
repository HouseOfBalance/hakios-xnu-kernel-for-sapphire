/* Freestanding QEMU virt sanity check for both loader trees. 20 virtual
 * positions expose Aff1=1. CPU0 starts the seven allowed secondaries. */
#include <stdint.h>
#include "../arch/arm64/boot/src/sapphire_topology.h"

static volatile uint64_t observed[7];

static void finish(const char *result)
{
    volatile uint32_t *uart = (volatile uint32_t *)0x09000000;
    while (*result) *uart = (unsigned char)*result++;
    __asm__ volatile("movz x0, #0x8400, lsl #16; movk x0, #8; hvc #0" ::: "x0", "memory");
    for (;;) __asm__ volatile("wfe");
}

__attribute__((naked)) static void secondary(void)
{
    __asm__ volatile(
        "mrs x1, mpidr_el1\n"
        "and x1, x1, #0xffffff\n"
        "stlr x1, [x0]\n"
        "sev\n"
        "1: wfe\n"
        "b 1b\n");
}

__attribute__((used)) static void boot(void)
{
    static const uint64_t targets[] = {1,2,3,0x100,0x101,0x102,0x103};
    uint64_t ids[7];
    for (unsigned i=0; i<7; ++i) {
        register uint64_t op __asm__("x0") = 0xc4000003;
        register uint64_t id __asm__("x1") = targets[i];
        register uint64_t pc __asm__("x2") = (uintptr_t)secondary;
        register uint64_t slot __asm__("x3") = (uintptr_t)&observed[i];
        __asm__ volatile("hvc #0" : "+r"(op), "+r"(id), "+r"(pc), "+r"(slot) :: "memory");
        if (op) finish("FAIL CPU_ON\n");
        while (!(ids[i] = __atomic_load_n(&observed[i], __ATOMIC_ACQUIRE)))
            __asm__ volatile("wfe");
    }
    if (!sapphire_topology_valid(ids,3,3,1) || !sapphire_topology_valid(ids,4,4,1) ||
        !sapphire_topology_valid(ids,7,7,1) || sapphire_topology_valid(ids,7,7,0) ||
        sapphire_topology_valid(ids,3,4,1) || sapphire_topology_valid(ids,5,5,1) ||
        sapphire_topology_valid(ids,4,4,0))
        finish("FAIL topology\n");
    finish("PASS PSCI 1 2 3 100 101 102 103\n");
}

__attribute__((naked,section(".text.start"))) void _start(void)
{
    __asm__ volatile("mov x0, #0x41000000; mov sp, x0; b boot");
}
