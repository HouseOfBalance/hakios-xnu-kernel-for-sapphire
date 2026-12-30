# Sapphire (Xiaomi Redmi Note 13 4G, SM6225 / Khaje) — Complete Handoff Guide

This documentation set is a self-contained technical handoff for continuing the iOS 27.2 (`24B119`, `xnu-12377.121.6`) port to the **Xiaomi Redmi Note 13 4G (`sapphire`, SKU `23129RAA4G`, Qualcomm SM6225-AD / Khaje)**. Any engineer or AI agent starting from a fresh checkout should be able to understand the full architecture, verified hardware truth, build commands, boot workflows, live usage, solved pitfalls, and exact next milestones solely from these files.

## Reading Order

| Document | Purpose |
| --- | --- |
| [README.md](README.md) | This overview: repository split, golden safety rules, and honest status matrix. |
| [hardware-sm6225.md](hardware-sm6225.md) | Verified SM6225 / Khaje hardware map (CPU, memory, OLED 120Hz, FT3519T, Adreno 610v2, Titan-FE camera/flash, PM6125/PM7250B, TSENS, OSM, Bolero/WCD937x, WCN3990, NFC SKU). |
| [build-and-ci.md](build-and-ci.md) | Toolchains, required private local inputs (IPSW, SDK, DTB, SSH keys), ARMv8.0-A build/link commands, and CI/publishability gates. |
| [boot-and-usage.md](boot-and-usage.md) | Step-by-step QEMU (Cortex-A53 XNU and full iOS 27.2), real-device RAM-only `fastboot boot`, `UEFI000001` USB ADB, internal SSH/SCP/SFTP v3, touchless HID, Face Unlock 2D, and AirDrop/AWDL. |
| [agent-continuation.md](agent-continuation.md) | Prioritized continuation roadmap (P0–P3), already-solved traps/bugs, and hard hardware/Apple boundaries. |

## Two-Repository Split

| Repository | Scope | Key Sapphire Paths |
| --- | --- | --- |
| [xnu-uefi-for-sapphire](https://github.com/HouseOfBalance/xnu-uefi-for-sapphire) | OpenDuet UEFI, freestanding AArch64 UEFI loader, Android v4 RAM-only packager (`boot/opencore/`), local AVB hash footer helper. | `arch/arm64/boot/dts/sapphire/`, `xnu-uefi-for-sapphire/arch/arm64/boot/src/sapphire_watchdog.{h,c}`, `device/xiaomi/sapphire/` |
| [hakios-xnu-kernel-for-sapphire](https://github.com/HouseOfBalance/hakios-xnu-kernel-for-sapphire) | XNU `12377.121.6` overlay/patches, SM6225 hardware drivers, ARMv8.0 RAM-only root builder, Arcturus GPU engine, and iOS 27.2 Sapphire userland (SSH/SFTP, touchless HID, Face2D, AirDrop/AWDL). | `drivers/board/sapphire_*.h`, `drivers/board/sapphire_*.c`, `device/xiaomi/sapphire/`, `darwin/userland/ssh/`, `darwin/userland/sapphire/`, `tools/sapphire_ci.py`, `tools/sapphire_root.py` |

## Golden Safety & Hygiene Rules

1. **Kryo 265 is strict ARMv8.0-A (NO LSE, NO PAC, NO PAN, NO UAO).**
   - Every native binary, loader, and kernel targeting `sapphire` must compile with `-march=armv8-a+nolse -mno-outline-atomics` (or `-march=armv8-a -mno-outline-atomics` where `+nolse` is implied) and pass `tools/sapphire_isa.py` with zero forbidden instructions.
2. **Never `fastboot flash`, erase, format, or alter Android partitions.**
   - All physical-device experiments use RAM-only `fastboot boot` with UFS and storage writes disabled by default (`CONFIG_SAPPHIRE_RAM_ONLY=1`, `CONFIG_QCOM_UFS=0`, `CONFIG_VIRTIO_BLK=0`).
   - Never touch Android partitions (`boot*`, `dtbo*`, `vendor_boot*`, `super`, `userdata`, `metadata`, `persist`, `modem*`, `efs`, `fsg`, `misc`, `recovery*`, `vbmeta*`). Before ever writing to a dedicated `iosroot` partition on a phone, live-verify its GPT name, sector bounds, and CRC32 first.
3. **Mandatory auto-reboot safety timer on real hardware.**
   - RAM-only diagnostic runs keep CPU 0 with the resident UEFI loader running an independent 45-second architectural-counter reset timer (`OpenDuet: reset asked`), outside XNU's CPU mask.
   - Full-iOS boots on real hardware must enforce the dual-condition watchdog contract (`drivers/board/sapphire_watchdog.h`): disarm only when **both** (a) SpringBoard Home is unlocked (`isUILocked == 0`) across at least 2 distinct fresh timestamps (`<= 15s`) **and** (b) a live host-authenticated SSH ACK was received within `15s`; otherwise force reboot back to Android.
4. **Public repository hygiene (`tools/check-publishable.sh`).**
   - Never commit IPSW files, Apple binaries/DeviceTrees/identities, OEM firmware blobs, compiled Mach-O/ELF/PE/DTB/APFS/IMG files, SSH keys, device serial numbers, disk GUIDs, screenshots, logs, or personal home paths.
5. **Do not break the RAM-only board manifest.**
   - Keep `arch/arm64/boot/dts/sapphire/board.dts` and `arch/arm64/boot/dts/sapphire/soc.dtsi` in their minimal RAM-only form required by `tools/boards.py doctor sapphire` and `tools/sapphire_ci.py`. Full SM6225 peripheral descriptions live in `device/xiaomi/sapphire/dts/khaje-sm6225.dtsi` and `device/xiaomi/sapphire/dts/sapphire-full.dts`.

## Verified Project Status Matrix

| Subsystem | Verification Level | Concrete Evidence |
| --- | --- | --- |
| OpenDuet + UEFI loader + 4-CPU XNU `12377.121.6` SMP boot | **Verified on real `sapphire` silicon** (`MIDR 0x51af8014`) & QEMU | Booted RAM-only via `fastboot boot` (Android boot v4, local AVB footer, `fw=0 cpus=4`), CPU 1/2/3/`0x100` SMP barrier + GICR timer SGI + `MiniIOMobileFramebuffer` `1125x2436` + USB ADB (`UEFI000001`) + clean 45s auto-reboot back to Android `_b`. |
| Read-only Khaje GCC/TLMM observe (`kern.darwin.sapphire_observe`) | **Verified on real `sapphire` silicon** & QEMU | Temporary unmappable I/O windows (`ml_io_map_unmappable` + `ml_io_unmap`) sampled 14 allowlisted GCC/TLMM registers once from PID 1 on physical `sapphire` (`P12 source Sapphire`). |
| SM6225 drivers (`drivers/board/sapphire_*_khaje.c`, `sapphire_watchdog.c`, `sapphire_touchless.c`) | **Compiled/linked Mach-O ARMv8.0-A + CI `kernel/syntax-check.sh` + live Cortex-A53 XNU harness** | Zero warnings (`-mkernel -nostdinc -Wall -Wextra -Werror`), 39 global symbols, 0 collisions against 24,274 real XNU symbols, 0 forbidden ARMv8.1+ instructions, all functional state-machine assertions passed on QEMU Cortex-A53 XNU and real Kryo 265 RAM-only suite. **Not yet wired into `bsd/conf/files` (`kernel/patches/0001-build.patch`) or driven against live hardware MMIO.** |
| iOS 27.2 (`24B119`) internal SSH (`dropbear` + `sapphire_netboot` + `sapphire_net_sshd`) & SFTP v3 (`sftp_server.c`) | **Verified live on QEMU iOS 27.2** (from pushed GitHub sources) | Single-owner `configd` lockfile (`sapphire_netboot.lock`), stripped `DYLD_INSERT_LIBRARIES`, `sapphire: SSHD_READY`, live SSH exec, SCP `-O` round-trip, and SFTP v3 `put`/`ls`/`get`/`rm` byte-exact match over TCP port 22. |
| Touchless HID (`sapphire_hid` + `sapphire_touchless.c`) | **Verified live on QEMU iOS 27.2** | Injects 24-byte `struct darwin_touch` records directly into `/dev/darwin-touch` (`SAPPHIRE_HID_INJECTED_DEV`, `rc=0`) for broken-screen operation over SSH. |
| Face Unlock 2D prototype (`face2d_engine.c` + `face2d_ctl.c`) | **Verified live on QEMU iOS 27.2** & Cortex-A53 XNU | LBPH 4x4x16 + ZNCC + 2-frame delta, FIPS 180-4 SHA-256 profile integrity, persistent 5-fail/30s lockout, atomic write + wipe. **2D optical convenience prototype only — never replaces SEP/Passcode/Apple Pay.** |
| AirDrop / AWDL foundation (`airdrop_awdl.c`) | **Verified on Cortex-A53 XNU + Mach-O link/ISA** | Exact 24-byte Apple BLE Continuity AirDrop PDU (`0x004C`, type `0x05`) + RFC 6762/6763 `_airdrop._tcp.local` mDNS PTR codec. Physical `awdl0`/WCN3990 transport and proprietary Apple AWDL sync/certificates are not implemented. |
| iOS 27.2 SpringBoard, Rootful `/var/jb`, TrollStore (`miniamfi`), Camera viewfinder | **Verified live on QEMU iOS 27.2 (`24B119`)** | SpringBoard unlock, `MSHookMessageEx` tweak hook, differential `miniamfi` entitlement proof (`sandbox_check` `1` vs `0`), external DNS + TCP HTTP, Camera live viewfinder + `STILL_DELIVERED 4224x2376` (CPU-only QEMU cannot persist `DCIM/*.HEIC`/`Photos.sqlite` without GPU/Metal/ISP). |
| Real-device display/touch/GPU/camera/radio MMIO bringup | **Pending physical display replacement & Linux kernel rebuild** | Blocked on physical screen replacement on the test unit and building a full ARMv8.0-A XNU kernel on Linux/macOS with per-subsystem clock/GDSC bringup. |
