/* Also exercised inside XNU or launchd in the local RAM-only suite. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "../drivers/board/sapphire_gpu_test.h"
#include "../drivers/board/sapphire_bus_test.h"
#include "../drivers/board/sapphire_cp_test.h"
#include "../drivers/board/sapphire_fw_test.h"
#include "../drivers/board/sapphire_dma_test.h"
#include "../drivers/board/sapphire_power_test.h"
#include "../drivers/board/sapphire_touch_test.h"
#include "../drivers/board/sapphire_irq_test.h"
#include "../drivers/board/sapphire_hid_test.h"

extern int sapphire_geni_test(void);
extern int sapphire_panel_test(void);
extern int sapphire_provider_test(void);
int main(void)
{
    unsigned pixels[16] = {0};
#define RUN(expr) do { int line = (expr); if (line) { \
    fprintf(stderr, "%s failed at line %d\n", #expr, line); return 1; } } while (0)
    for (unsigned i=0; i<128; i++) {
        RUN(sapphire_geni_test());
        RUN(sapphire_panel_test());
        RUN(sapphire_bus_test(pixels));
        RUN(sapphire_touch_test(pixels));
        RUN(sapphire_irq_test(pixels));
        RUN(sapphire_power_test(pixels));
        RUN(sapphire_cp_test(pixels));
        RUN(sapphire_fw_test(pixels));
        RUN(sapphire_dma_test(pixels));
        RUN(sapphire_provider_test());
        for (unsigned j=0; j<16; j++)
            if (pixels[j] != 0xff20d000u+j*13) return 1;
        RUN(sapphire_hid_test(pixels));
    }
    puts("PASS Khaje GPIO GCC AVDD, SE2, FT3519T, A610 and HID x128");
    return 0;
}
