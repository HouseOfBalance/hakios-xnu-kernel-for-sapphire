# HackiOS-XNU kernel for Sapphire

Apple's XNU kernel (`xnu-12377.121.6`, Darwin 26 and 27) made to boot on Qualcomm phones and in QEMU.
On top of Apple's release there is a loader, drivers, and replacements for Apple's closed parts.

This checkout contains the Sapphire port for the Xiaomi Redmi Note 13 4G (SM6225-AD, Khaje), including
the ARMv8.0 seven-core path, the Adreno 610v2 command path, and the FocalTech FT3519T input path.

No Apple files are in this repository: no firmware, no IPSW, no system images, no screenshots. You make them on
your own machine from files you have.

Documentation in Simplified Chinese: [中文](Documentation/README.md#中文).

## Status

| What | State |
| --- | --- |
| Sapphire target | Xiaomi Redmi Note 13 4G, SM6225-AD / Khaje, ARMv8.0, seven-core topology `{0..3, 0x100..0x103}`. |
| QEMU | Seven Cortex-A53 cores run XNU. CPU 0 keeps a 45-second watchdog. The test suite includes Khaje register and GENI FIFO models. |
| Adreno 610v2 | The RAM model checks 19 resource transitions, 288 PM4 mutations, reset and TLB acknowledgement. Real power control, firmware authentication and DMA ownership still need a platform provider. |
| FocalTech FT3519T | The Khaje backend maps the WEST and EAST TLMM tiles, votes for the QUP0 AHB and SE2 clocks, sequences AVDD and reset, and polls GPIO 80. Activation requires exclusive ownership and a powered I/O rail. Only model registers have been exercised. |
| Darwin input | On QEMU, launchd sends ten touch reports through IOHIDResource, reads them from /dev/darwin-hid and draws the decoded events into an IOSurface. |
| Physical phone | Not tested in this phase. Storage, UFS, A660 and automatic physical-device activation remain disabled. |

"Seen on a phone", "runs in QEMU" and "passes the host tests" are three different things here.

The [Sapphire workflow](.github/workflows/sapphire.yml) builds the loader and Darwin userspace, checks
the source tree and runs a small seven-core PSCI probe. The full XNU boot uses a separately built kernel,
OpenDuet and a RAM disk on a local machine. No private boot images are needed by the public workflow.

More: **[Sapphire handoff guide](Documentation/sapphire/README.md)** (complete hardware map, build, boot, SSH/touchless usage, and continuation roadmap),
[booting Darwin](Documentation/darwin26-boot.md), [drivers](Documentation/drivers.md),
[images](Documentation/images.md), [Metal and glass](Documentation/metal-glass.md).

## Build

Unified product workflow (`envsetup.sh` / `out/target/product/<codename>/`):

    source ./envsetup.sh
    lunch darwin_sapphire-userdebug
    mka bootimage        # OpenCore EFI + OpenDuet boot.img
    mka package          # out/target/product/sapphire/ bundle (manifest, SHA256SUMS, zip)

Or directly step by step:

1. Kernel: `kernel/build.sh` (or `make kernel-check`, with LLVM's tools).
2. Loader & OpenCore/OpenDuet: `arch/arm64/boot/build.sh`, then `tools/opencore.sh` (or `make package DEVICE=sapphire`).
3. Darwin's images: `darwin/userland/inj26.sh`, then `darwin/userland/root26-darwin.sh`.

What each step needs: [Documentation/building.md](Documentation/building.md).

## Run

In portable QEMU:

    make qemu

The Sapphire phase-5 checks use a Cortex-A53 QEMU machine with seven Darwin CPUs. The run is RAM-only and
ends through the existing watchdog reset path.

On a phone, no automatic hardware run is provided by this checkout. If you independently prepare a compatible
RAM image, use `fastboot boot` only and keep storage disabled.

    ./bench enter
    ./bench ramdisk IMAGE
    BENCH_DEFCONFIG=NAME ./bench run

For Sapphire, the validated workflow is the QEMU sequence `01-gpu`, `02-touch`, `03-geni`.
`tools/defconfig.py --list` names all the defconfigs. The runs in order and what each must say:
[Documentation/phone-test.ru.md](Documentation/phone-test.ru.md).

A new phone: [Documentation/porting.md](Documentation/porting.md), and on one page
[Documentation/porting-checklist.md](Documentation/porting-checklist.md). This repository is currently focused on
Sapphire. Its matching UEFI source is in [xnu-uefi-for-sapphire](https://github.com/HouseOfBalance/xnu-uefi-for-sapphire).

## Layout

| Directory | What |
| --- | --- |
| `boot/opencore/` | **Darwin OpenCore** & **OpenDuet** UEFI boot kit (portable Snapdragon ADB dumper, `EFI/` builder, `boot.img` packager) |
| `device/` | Declarative device and SoC product manifests (`device/common/`, `device/qcom/`, `device/xiaomi/redwood/`) |
| `arch/arm64/` | The loader, the UEFI port, the boards (`boot/dts/`), the defconfigs (`configs/`) |
| `drivers/` | The drivers (`board/`) and the IOKit replacements (`iokit/`) |
| `fs/` | APFS, read and written, and the file system in memory |
| `crypto/`, `security/` | The kernel's cryptography provider and the AMFI replacement |
| `init/`, `lib/` | The first programs Darwin runs and their small C library |
| `graphics/arcturus/` | **Arcturus Engine** GPU driver, PM4/GMEM scheduler, AIR→NIR→IR3 compiler, runtime plug-in & Rust helper |
| `components/` | Parts of Darwin: Apple ID, the keystore, camera, sound, brightness, wallpaper, status bar, tweaks |
| `kernel/` | Apple's release, the patches to it, and the tools that build the kernel |
| `darwin/` | Darwin 26/27 user space: the image and library builders |
| `tools/`, `workbench/`, `scripts/` | The tools, the tests that need no phone, and what you run by hand |
| `samples/` | Starting points to copy: a phone's own repository, a defconfig |

The whole map: [Documentation/layout.md](Documentation/layout.md). Who keeps what: `MAINTAINERS`.

## Contributing

* Change the file where it is kept (`drivers/board/thermal.c`), not a copy in an assembled tree.
* `make check` must pass; for a kernel change also `kernel/verify.sh` and `kernel/syntax-check.sh`.
* Sapphire changes must pass the native driver checks and the relevant portable QEMU milestone.
* One topic a commit. The subject starts with what it touches (`drivers/board/thermal:`), the body says why.
* Nothing of Apple's, of a phone maker's or of a vendor's is committed: `tools/check-publishable.sh` looks.

More: [CONTRIBUTING.md](CONTRIBUTING.md).

## Developers

* @oodze
* @netusd
* @chainarb
* @wryzzew
* @hxfuxyyXD
* 🇨🇳 @hualuo520, Rhaenja Hun｜杭润嘉, Developer / Sponsor

## Licence

Our work is MIT (`LICENSES/preferred/MIT`). What extends Apple's kernel and what came from Darwin is APSL 2.0
(`LICENSES/other/APSL-2.0`). The list: [NOTICE.md](NOTICE.md).
