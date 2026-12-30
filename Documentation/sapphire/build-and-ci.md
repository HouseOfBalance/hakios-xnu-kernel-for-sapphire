# Build, Cross-Compile, Linking, and CI Guide (`sapphire`)

This guide gives the exact prerequisites, compiler flags, build commands, and CI/publishability verification gates for both [xnu-uefi-for-sapphire](https://github.com/HouseOfBalance/xnu-uefi-for-sapphire) and [hakios-xnu-kernel-for-sapphire](https://github.com/HouseOfBalance/hakios-xnu-kernel-for-sapphire).

## 1. Host Prerequisites & Private Local Inputs

### Tools Needed
- **Any OS (Windows / Linux / macOS)** for loader, RAM root, userland cross-compile, and offline CI:
  - Python 3.12+
  - LLVM/Clang (`clang`, `ld.lld`, `lld-link`, `llvm-objdump`, `llvm-nm`; Clang 19–23 tested)
  - `qemu-system-aarch64` (for Cortex-A53 PSCI / XNU / iOS 27.2 tests)
  - `git`, `bash`, `file`, `adb`, `fastboot`
- **Linux (Ubuntu 24.04) or macOS** for building the full XNU kernel (`kernel/build.sh`):
  - Clang 19/20 + `ld64.lld` (or Theos cctools / Xcode on macOS)
  - See [Documentation/building.md](../building.md) and [Documentation/darwin27-ubuntu.ru.md](../darwin27-ubuntu.ru.md).

### Private Inputs (Keep Outside Every Git Checkout!)
Nothing proprietary is stored in git. Stage these in a private local workspace outside both repositories:
1. **iPhoneOS SDK**: `iPhoneOS16.5.sdk` (for compiling Darwin Mach-O userland tools and kernel deps).
2. **Apple IPSW** (only needed for full iOS 27.2 boot): `iPhone12,1` (N104AP) iOS 27.2 (`24B119`) IPSW — provides `DeviceTree.n104ap.im4p` and the Darwin root filesystem unpacked via `darwin/tools/` (`darwin/README.md`).
3. **Device dump (for physical `sapphire` packaging)**: saved `android.dtb` + stock boot header metadata from the target phone (never commit raw dumps or serial numbers).
4. **Local SSH Ed25519 keypair** (for iOS 27.2 internal SSH):
   ```sh
   ssh-keygen -t ed25519 -N "" -f ./local-keys/id_sapphire_ed25519
   cp ./local-keys/id_sapphire_ed25519.pub ./local-keys/authorized_keys
   # Convert or generate a Dropbear host key locally (dropbearkey -t ed25519 -f dropbear_ed25519_host_key)
   ```

## 2. Mandatory ARMv8.0-A Compiler Flags

Kryo 265 lacks LSE atomics, PAC, PAN, and UAO. Always use:
- **UEFI loader (PE/COFF)**:
  `--target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar -mgeneral-regs-only -march=armv8-a -mno-outline-atomics`
- **XNU kernel / `drivers/board/sapphire_*.c` (Mach-O kernel)**:
  `--target=arm64-apple-darwin -mcpu=generic -march=armv8-a+nolse -mno-outline-atomics -mkernel -O2`
- **Darwin userland (`darwin/userland/ssh/`, `darwin/userland/sapphire/`)**:
  `-target arm64-apple-ios16.5 -mcpu=generic -march=armv8-a+nolse -mno-outline-atomics -isysroot <SDK> -O2 -Wall -Wextra -Werror`

Verify every produced Mach-O with `tools/sapphire_isa.py`:
```sh
python3 tools/sapphire_isa.py --user-tool --objdump llvm-objdump <macho-file>
# Must report: LSE/PAC/PAN/UAO hits {}
```

## 3. Building Each Component

### A. Sapphire RAM-Only UEFI Loader (`loader.efi`)
Works identically in both repositories:
```sh
mkdir -p build/sapphire-ci
LOADER_BUILD_CONFIG=build.config.sapphire \
LOADER_CFLAGS="-DSAPPHIRE_XNU -DSAPPHIRE_VM -DSAPPHIRE_RAMDISK -DSAPPHIRE_VM_SPLIT" \
LOADER_OUT=build/sapphire-ci \
bash arch/arm64/boot/build.sh
```
For a physical-board loader with read-only Khaje observe enabled (without `SAPPHIRE_VM`), add `-DSAPPHIRE_OBSERVE` and omit `-DSAPPHIRE_VM -DSAPPHIRE_VM_SPLIT`.

### B. Full XNU Kernel (`mach.development.bcm2837`) on Linux / macOS
```sh
export BUILD_CONFIG=build.config.sapphire
export DARWIN_SDK=/path/to/iPhoneOS16.5.sdk
# Optional: export TOOLCHAIN=llvm XNU_CLANG_DIR=/usr/lib/llvm-20/bin
kernel/build.sh -j4
```
Output: `$XNU_SRC/BUILD/obj/mach.development.bcm2837`.

> **Important note on `drivers/board/sapphire_*.c`**:
> The six SM6225 driver sources (`drivers/board/sapphire_camera_khaje.c`, `drivers/board/sapphire_adreno610_khaje.c`, `drivers/board/sapphire_display_input_khaje.c`, `drivers/board/sapphire_power_conn_khaje.c`, `drivers/board/sapphire_watchdog.c`, `drivers/board/sapphire_touchless.c`) already assemble into `bsd/dev/board/`, pass `kernel/syntax-check.sh` on Ubuntu Clang 19, link cleanly with zero symbol collisions against all 24,274 global symbols of `mach.development.bcm2837`, and emit zero forbidden ARMv8.1+ instructions.
> They are **not yet listed in `bsd/conf/files`** inside `kernel/patches/0001-build.patch` because the current default Sapphire build stays RAM-only with hardware MMIO disabled. When bringing up a subsystem on real silicon, add its `.c` entry to `bsd/conf/files` (and gate activation behind `drivers/board/Kconfig` + boot-args) then re-run `kernel/verify.sh`, `kernel/syntax-check.sh`, and `kernel/build.sh`.

### C. ARMv8.0-A Diagnostic RAM Root (`root.apfs`)
```sh
# QMP/virt test root:
SAPPHIRE_QMP_TEST=1 python3 -B tools/sapphire_root.py "$(llvm-config --bindir)" build/sapphire-ci/root.apfs

# Physical-board RAM selftest root (no QMP):
SAPPHIRE_RAM_SELFTEST=1 python3 -B tools/sapphire_root.py "$(llvm-config --bindir)" build/sapphire-ci/root-board.apfs
```
This compiles `tools/sapphire-user/` and `tools/qemu-init/`, runs `kernel/host/llvm/place-kernel.py`, scans all 15 Mach-O binaries via `tools/sapphire_isa.py`, and builds an 8 MiB dual-volume APFS image (4 MiB `Root` + 4 MiB `Scratch`).

### D. iOS 27.2 Sapphire Userland Tools (SSH/SFTP, Touchless HID, Face2D, AirDrop/AWDL)
All sources live under `darwin/userland/ssh/` and `darwin/userland/sapphire/`:
```sh
SDK=/path/to/iPhoneOS16.5.sdk
CC_FLAGS="--no-default-config -target arm64-apple-ios16.5 -mcpu=generic -march=armv8-a+nolse -mno-outline-atomics -isysroot $SDK -O2 -Wall -Wextra -Werror"
LD_FLAGS="-flavor darwin -arch arm64 -platform_version ios 16.5 16.5 -syslibroot $SDK -fixup_chains -adhoc_codesign"

# 1. SFTP v3 server -> /darwin/libexec/sftp-server
clang $CC_FLAGS -c darwin/userland/ssh/sftp_server.c -o build/sftp_server.o
ld.lld $LD_FLAGS -o build/sftp-server build/sftp_server.o -lSystem

# 2. configd single-owner netboot launcher -> /darwin/lib/libdarwin-netboot.dylib
clang $CC_FLAGS -fPIC -c darwin/userland/ssh/sapphire_netboot.c -o build/sapphire_netboot.o
ld.lld $LD_FLAGS -dylib -install_name /darwin/lib/libdarwin-netboot.dylib \
  -o build/libdarwin-netboot.dylib build/sapphire_netboot.o -lSystem

# 3. Dropbear SSH supervisor -> /darwin/bin/sapphire_net_sshd
clang $CC_FLAGS -c darwin/userland/ssh/sapphire_net_sshd.c -o build/sapphire_net_sshd.o
ld.lld $LD_FLAGS -o build/sapphire_net_sshd build/sapphire_net_sshd.o -lSystem

# 4. Touchless HID CLI -> /var/jb/usr/bin/sapphire_hid
clang $CC_FLAGS -Idrivers/board -c drivers/board/sapphire_touchless.c -o build/sapphire_touchless.o
clang $CC_FLAGS -Idrivers/board -c darwin/userland/sapphire/sapphire_hid_ctl.c -o build/sapphire_hid_ctl.o
ld.lld $LD_FLAGS -o build/sapphire_hid build/sapphire_touchless.o build/sapphire_hid_ctl.o -lSystem

# 5. Face Unlock 2D prototype CLI -> /var/jb/usr/bin/face2d_ctl
clang $CC_FLAGS -Idarwin/userland/sapphire -c darwin/userland/sapphire/face2d_engine.c -o build/face2d_engine.o
clang $CC_FLAGS -Idarwin/userland/sapphire -c darwin/userland/sapphire/face2d_ctl.c -o build/face2d_ctl.o
ld.lld $LD_FLAGS -o build/face2d_ctl build/face2d_engine.o build/face2d_ctl.o -lSystem

# 6. AirDrop/AWDL codec library -> /darwin/lib/libairdrop_awdl.dylib
clang $CC_FLAGS -fPIC -Idarwin/userland/sapphire -c darwin/userland/sapphire/airdrop_awdl.c -o build/airdrop_awdl.o
ld.lld $LD_FLAGS -dylib -install_name /darwin/lib/libairdrop_awdl.dylib \
  -o build/libairdrop_awdl.dylib build/airdrop_awdl.o -lSystem
```
For iOS 27.2 (`24B119`) QEMU/device userspace execution, also build `dropbear`, `scp`, and `sh` via `darwin/userland/ssh.sh` (using `darwin/userland/ssh/dropbear-ios.patch`), and patch/ad-hoc-sign binaries for `arm64e` Mach-O subtype (`0x80000002`, `CS_ADHOC`) as done by `darwin/userland/root26-darwin.sh`.
Real-device injection and skeleton configs are committed in:
- `darwin/userland/sapphire/inject-sapphire-real.conf`
- `darwin/userland/sapphire/hosts-sapphire`
- `darwin/userland/sapphire/var-sapphire.skel`
- `darwin/userland/ssh/com.darwin.sshd.plist`
- `darwin/userland/rc.jobs.ssh-sapphire`

## 4. Mandatory CI & Publishability Gates (Run Before Every Push)

Every push must keep all four GitHub Actions workflows green:
- **In both repositories**:
  ```sh
  python3 tools/boards.py check
  python3 tools/boards.py doctor sapphire
  python3 tools/kconfig.py check
  bash tools/check-publishable.sh
  python3 -B tools/sapphire_ci.py
  ```
- **Additionally in `hakios-xnu-kernel-for-sapphire`**:
  ```sh
  clang -std=c11 -O2 -Wall -Wextra -Werror -DSAPPHIRE_QMP_TEST \
    tools/sapphire_drivers.c tools/qemu-init/n7.c tools/qemu-init/a610_provider.c \
    -o build/sapphire-ci/drivers && build/sapphire-ci/drivers
  kernel/verify.sh
  kernel/syntax-check.sh
  make check
  ```
- **Common lint rules enforced by `make check` (`tools/lint.sh` & `workbench/maintainers_test.py`)**:
  - Every file under `drivers/`, `tools/`, `scripts/`, `arch/arm64/boot/`, `include/board/`, `samples/` must match an `F:` rule in `MAINTAINERS`.
  - Every entry directly under `tools/` or `scripts/` must be documented in `tools/README.md` or `scripts/README.md`.
  - Every relative link and backticked repository path in Markdown is checked by `tools/check-links.py`.
  - Never use `%#0Nx` in C/Obj-C format strings (use `0x%0Mx`).
  - Keep LF (`\n`) line endings (`git config core.autocrlf false`).
