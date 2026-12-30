# AI Agent Continuation Playbook, Solved Pitfalls & Roadmap (`sapphire`)

This document is written specifically for a future AI agent or engineer picking up the Sapphire port from a clean checkout. Follow the prioritized roadmap and review the solved pitfalls first to avoid repeating already-debugged issues.

## 1. Prioritized Continuation Roadmap

### P0 — Physical Hardware Prerequisite
- Replace the broken display/touch assembly on the `sapphire` test phone (or continue headless bringup over `UEFI000001` USB ADB + `sapphire_hid` once Wi-Fi/USB networking is active).
- Never attempt live panel/touch/camera MMIO bringup without an active recovery path (45s CPU0 timer or verified dual-condition Home+SSH watchdog).

### P1 — Full ARMv8.0-A XNU Kernel Rebuild on Linux/macOS with SM6225 Drivers Wired
1. On a Linux (Ubuntu 24.04) or macOS host with `iPhoneOS16.5.sdk` and LLVM 19/20, verify a clean baseline build of `BUILD_CONFIG=build.config.sapphire kernel/build.sh`.
2. Wire the six SM6225 driver sources under `drivers/board/sapphire_*_khaje.c`, `drivers/board/sapphire_watchdog.c`, and `drivers/board/sapphire_touchless.c` into `bsd/conf/files` (`kernel/patches/0001-build.patch`), keeping every hardware MMIO path **disabled by default** behind `drivers/board/Kconfig` + explicit boot-args so RAM-only safety is preserved.
3. Verify `kernel/verify.sh`, `kernel/syntax-check.sh`, `make check`, and `tools/sapphire_isa.py` on the resulting `mach.development.bcm2837` (must have 0 LSE/PAC/PAN/UAO instructions).

### P2 — Incremental Single-Subsystem Hardware Bringup (One Peripheral at a Time!)
Because `kern.darwin.sapphire_observe` proved QUP SE2 and GPU clock branches start with `CLK_OFF=1` at ABL handoff, enable and verify **one subsystem per RAM-only boot**, saving full `adb -s UEFI000001 shell log` captures after every run:
1. **Display & Backlight**: Verify DispCC (`0x05f00000`), SDE GDSC (`0x05f01004`), DSI0 (`0x05e94000`) DCS `0x51` 11-bit backlight (`1..2047`), 120/90/60Hz mode switch, and ALS auto-brightness.
2. **Touch, Buttons & Haptic**: Enable GCC QUP0 AHB + SE2 clocks (`clk 96`), power FT3519T (`AVDD GPIO 36`, `RST GPIO 86`, `IRQ GPIO 80`), verify I2C `0x38` chip ID `0xA3` and 10-slot reports + DT2W (`0xd0`/`0xd3`); enable PM6125 buttons (`pon@800` + GPIO 5) and PM7250B haptic (`PPID 0x353`).
3. **Power, Thermal & CPUFreq**: Read PM7250B QG (`PPID 0x248`), TSENS 2.4 (`0x04411000`, 9 sensors), and OSM CPUFreq (`0x0f521000` / `0x0f523000`, 12 LUTs); verify thermal throttling before enabling GPU or radios.
4. **GPU Adreno 610v2 (`0x06010001`)**: Power VDDCX (`0x0599106c`) + VDD (`0x0599100c`) GDSCs + 12 GPUCC/GCC clock votes, authenticate `a610_zap.mdt` + load `a630_sqe.fw`, verify private SMMU S1 (`0x059a0000`) PM4 submit + Arcturus Engine (`graphics/arcturus/`).
5. **Wi-Fi, Bluetooth & Audio**: Bring up WCN3990 (`ICNSS 0x0c800000`, BT HS-UART `0x04a8c000`, `bluetoothd`) together with Bolero/WCD937x SoundWire + live I2C probe on `0x04a84000` for speaker amp (`fs16xx` vs `aw87xxx`) and `DarwinAudio` + `audiomxd` (avoid `audiomxd` spinning on missing `bluetoothd`).
6. **Camera & Flash**: Assert `cam_vio` (TLMM GPIO 54), GCC MCLKs, CCI0 (`0x05c1b000`), CSIPHY0/2, TFE530 (`0x05c6e000`), bind S5KHM6 (wide) + OV16A1Q/GC16B3C (front) to `/dev/darwin-camera` (`components/camera/`) and dual-GPIO Torch/Flash (`PM6125.8` ENM + `TLMM93` ENF) to `/dev/darwin-torch`.

### P3 — Full iOS 27.2 Boot on Real Hardware with Watchdog & Persistent `/private/var`
- Integrate `drivers/board/sapphire_watchdog.c` (and its mirror in `xnu-uefi-for-sapphire`) into the UEFI loader's live monitor so real full-iOS boots enforce the dual-condition Home (`isUILocked == 0` x2 fresh) + authenticated SSH ACK disarm contract (`210s` deadline).
- After explicit live GPT verification of a dedicated non-Android `iosroot` partition, mount persistent `/private/var` (`var_store` / `var_apfs`) and Rootful `/var/jb` using `darwin/userland/sapphire/inject-sapphire-real.conf` and `darwin/userland/sapphire/var-sapphire.skel`.

## 2. Hard-Won Pitfalls & Already-Solved Bugs

| Pitfall | Root Cause & Proven Fix |
| --- | --- |
| Permanent kernel VA leak on temporary MMIO reads | `ml_io_map` creates permanent mappings. Always use `ml_io_map_unmappable(pa, size, VM_WIMG_IO)` paired with `ml_io_unmap(va, size)` (fixed in `drivers/board/input.c`). |
| `configd` fork-bomb when launching SSH via `DYLD_INSERT_LIBRARIES` | Child processes inherited `DYLD_INSERT_LIBRARIES` and re-entered `netboot`. Fixed in `darwin/userland/ssh/sapphire_netboot.c`: check `getprogname() == "configd"`, acquire `O_CREAT \| O_EXCL` lockfile `/private/var/run/sapphire_netboot.lock`, and strip `DYLD_INSERT_LIBRARIES` from child `envp`. |
| `PF_ROUTE` `RTM_ADD`/`RTM_GET` failing with `EINVAL` on Darwin | XNU `struct rt_msghdr` is exactly **92 bytes**. Always keep `_Static_assert(sizeof(struct darwin_rt_msghdr) == 92)` (see `darwin/userland/ssh/sapphire_net_sshd.c`). |
| Dropbear `scp` failing with OpenSSH 9+ host client | OpenSSH 9+ defaults to SFTP protocol for `scp`. Either pass `scp -O` (legacy SCP) or install `/darwin/libexec/sftp-server` (`darwin/userland/ssh/sftp_server.c`) for native SFTP v3. |
| `SIGILL` on Kryo 265 hardware | Any LSE atomic (`cas`/`ldadd`/`swp`), PAC, PAN, or UAO instruction faults on ARMv8.0-A. Always run `tools/sapphire_isa.py` on every binary before booting silicon. |
| CI `make check` failing after adding Sapphire files | `drivers/board/` is in `OVERLAY_PLACES` (`kernel/lib.sh`): every `.c` added there is compiled by `kernel/syntax-check.sh` with `-nostdinc -mkernel` and must match `MAINTAINERS`. Every file directly in `tools/` must appear in `tools/README.md`. Every backticked repo path in Markdown must exist (`tools/check-links.py`). No `%#0Nx` C formats (`tools/lint.sh`). |
| Overwriting `arch/arm64/boot/dts/sapphire/{board.dts,soc.dtsi}` | Breaks `tools/boards.py doctor sapphire` and `tools/sapphire_ci.py` RAM-only assertions. Keep full hardware DTS in `device/xiaomi/sapphire/dts/`. |
| Camera `Photos.sqlite` / `DCIM/*.HEIC` empty on CPU-only QEMU (`gpu=0 metal=0`) | Virtual camera viewfinder and `STILL_DELIVERED 4224x2376` succeed on QEMU, but `assetsd`/Metal ISP persistence requires a working GPU/Metal pipeline; do not waste time debugging CPU-only Photos disk writes in QEMU. |
| Testing `miniamfi` / TrollStore entitlements on iOS via `PRIV_NETINET_RESERVEDPORT` | In XNU `bsd/netinet/in_pcb.c`, `PRIV_NETINET_RESERVEDPORT` is `#if XNU_TARGET_OS_OSX` only (N/A on iOS). Verify `miniamfi` differentially with `sandbox_check` (`com.apple.private.sandbox.profile`) on a signed binary with vs without entitlements. |
| `face2d_ctl` returning `bad dims` | CLI syntax is `face2d_ctl enroll <y_file> <w> <h>` (path first, dimensions after). |

## 3. Hard Hardware & Apple Ecosystem Limits (Cannot Be Bypassed)

Document these honestly to users; do not promise workarounds that break security boundaries:
1. **No Apple Secure Enclave (SEP)**: Apple Pay, hardware Keychain SEP keys, TrueDepth 3D Face ID, and SEP-attested services cannot run natively. `face2d_ctl` is strictly a 2D optical convenience prototype.
2. **No Physical NFC on `sapphire` Global (`23129RAA4G`)**: Hardware NFC controller (`st,st21nfc`) is unpopulated on this SKU (present only on `sapphiren`).
3. **Stock Apple AirDrop Device-to-Device Transfer**: Requires proprietary AWDL 802.11 frame timing and Apple identity certificates/TLS beyond open mDNS/BLE discovery (`darwin/userland/sapphire/airdrop_awdl.c`).
4. **Apple Proprietary Binaries & OEM Firmware**: Never commit IPSW contents, Apple `DeviceTree`/`dyld_shared_cache`, or Qualcomm `a630_sqe.fw`/`a610_zap.mdt` blobs to public GitHub repositories.
