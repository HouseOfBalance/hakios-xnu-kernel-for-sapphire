# Redmi Note 13 4G (sapphire)

The target is ARMv8-A without LSE or pointer authentication. Only the offline OpenDuet
build is supported. Use a local capture outside the checkout. Keep it private.

    bash tools/ios/sapphire.sh /path/to/saved/dump
    python3 tools/test_sapphire.py
    python3 tools/opencore-kit.py --twrp --sapphire-ram build/sapphire/UEFI-sapphire.img

The last command creates an inspection ZIP. Its recovery entry prints a message and exits.
The dedicated loader accepts info, log and reboot only. File transfer, partition restore,
UFS startup, a kernel upload and unrestricted shell commands are unavailable. The idle
deadline is 90 seconds, polled from the architectural counter. The VM kernel build uses
45 seconds. These timers require the loader to keep running. No hardware watchdog is claimed.
The generic installer and device commands of this project are outside this target.

| Field | Source and interpretation |
| --- | --- |
| Model and product | Saved Android properties, sapphire, Khaje, SM6225-AD product designation |
| Header | Saved boot v4, A/B and dynamic partitions. Page 4096 is the v4 format. The OS version word is retained. No stock command line, footer, DTB, firmware or identity is packed. |
| CPUs | DT /cpus/cpu@*/reg, 0 1 2 3 0x100 0x101 0x102 0x103. Capacity 1024 then 1638. CPU 0 stays with the resident loader during monitored SMP runs. |
| GIC and PSCI | DT interrupt-controller@f200000, GICv3 distributor 0x0f200000, redistributors 0x0f300000 size 0x100000. /psci uses SMC. |
| Display | DT panel n7_38_0c_0a_fhdp_video timing 1080 by 2400, splash 0x5c000000 size 15 MiB. Assumed packed 32-bit pixels, stride 1080. Android viewport differs. No panel programming. |
| USB | Saved ssusb@4e00000, DWC3, SMMU 0x0c600000 stream 0x120. GCC clock bits follow MiCode Xiaomi_Kernel_OpenSource 345999da0be9cd37afdf87b15449d30b585a7091 drivers/clk/qcom/gcc-khaje.c. Tested with emulated registers only. |
| Memory | IO window 0x00400000..0x3fffffff follows the loader convention. Payload at 0xf0000000 for up to 64 MiB checked against the saved RAM map. |
| Graphics | Adreno 610 from GPU chip ID 0x06010001. A660, GPU acceleration, hardware brightness, thermal control, storage, touch, audio and radios stay off pending driver work. |

The VM uses virt, GICv3 and HVC. Its CPU topology is separate. No hardware SMP, display,
USB timing, physical reset or bootloader compatibility was verified here. A placeholder
identity keeps Apple files out of the build. The diagnostics image contains no XNU kernel.
