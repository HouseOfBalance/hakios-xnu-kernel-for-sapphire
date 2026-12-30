# Booting & Operating Guide (`sapphire` — QEMU & Real Device)

## 1. QEMU Boot: ARMv8.0-A Cortex-A53 XNU Diagnostic Run

This validates the exact RAM-only boot chain (`OpenDuet` + `loader.efi` + `kernel` + `root.apfs`) on an ARMv8.0-A `cortex-a53` CPU with zero network and zero host device access.

1. Run the offline Sapphire CI gate (builds `loader.efi`, verifies ISA & resource profiles, boots the 7-CPU PSCI probe on `cortex-a53`):
   ```sh
   python3 -B tools/sapphire_ci.py
   ```
2. Pack `OpenDuet.bin` + `loader.efi` + `kernel` + `root.apfs` (`cmdline="fw=0 cpus=4"`) using `boot/opencore/Library/OcDuetLib.py` and `boot/opencore/Library/OcBootImageLib.py`, then boot in QEMU:
   ```sh
   qemu-system-aarch64 \
     -M virt,gic-version=3 -cpu cortex-a53 -accel tcg -smp 20 -m 3328M \
     -nic none -display none -monitor none -device ramfb \
     -serial file:uart.log -no-reboot -kernel test.Image
   ```
3. Expected completion (~46–60s):
   - `Darwin Kernel Version 12377.121.6`, `0 panic`, `0 FAIL`
   - `PASS P11 RAM GENI FIFO`, `PASS P11 RAM FT3519T 10 slots`, `PASS P11 RAM A610 provider`
   - `PASS P12 read-only GCC TLMM exact size single sample`
   - `PASS SMP workers=4 barrier and total`
   - `NIGHT end` -> `SAPPHIRE timeout` -> `OpenDuet: reset asked` (exit code `0`).

## 2. QEMU Boot: Full iOS 27.2 (`24B119`) with Internal SSH/SFTP

Full iOS 27.2 userspace (`SpringBoard`, `backboardd`, `configd`, `dropbear`, `sftp-server`, `sapphire_hid`, `face2d_ctl`, Rootful `/var/jb`) requires a locally unpacked `iPhone12,1` iOS 27.2 (`24B119`) root APFS (`md0`) plus your auxiliary APFS (`md1`) built with `darwin/userland/root26-darwin.sh` and the Sapphire userland binaries from [build-and-ci.md](build-and-ci.md).

Key QEMU networking and CPU flags for iOS 27.2:
- CPU: `-cpu neoverse-v1,sve=off,pauth-impdef=on` (or `cortex-a53` for ARMv8.0-only kernels)
- Networking (exposes guest Dropbear port `22` on host `127.0.0.1:2222`):
  ```sh
  -global virtio-mmio.force-legacy=false \
  -netdev user,id=n0,hostfwd=tcp:127.0.0.1:2222-:22 \
  -device virtio-net-device,netdev=n0
  ```
- Expected boot logs on UART:
  - `sapphire: netboot single-owner active inside configd`
  - `sapphire: netboot spawned sapphire_net_sshd`
  - `sapphire: SSHD_READY en0=... port=22 from_launchd=1 listening=1`
  - `Not backgrounding` (Dropbear listening on `0.0.0.0:22`).

## 3. Real Device RAM-Only Boot (`fastboot boot` — NEVER `fastboot flash`)

### Pre-Flight Safety Checklist
Before every real-device boot:
1. Verify `adb shell getprop ro.product.device` == `sapphire`, active slot (`ro.boot.slot_suffix`), battery `>= 20%`, temperature `< 45 C`.
2. Confirm bootloader unlocked (`fastboot getvar unlocked` == `yes`).
3. Confirm image SHA-256 and Android v4 structure (`RAM-only`, `ufs=0`, `45s` CPU0 timer, optional local AVB hash footer matching the phone's `boot` partition size `128 MiB`).
4. **Never** run `fastboot flash`, `fastboot erase`, `fastboot format`, or `fastboot set_active`.

### Pack & Boot RAM-Only
```sh
# 1. Inspect or pack RAM-only image from your private local dump + loader + kernel + ramdisk:
bash tools/ios/sapphire.sh /path/to/private/dump

# 2. Reboot to bootloader and boot strictly from RAM:
adb reboot bootloader
fastboot boot /path/to/sapphire-ram-only.img
```

### USB ADB Diagnostics While UEFI / XNU Runs (`UEFI000001`)
Within a few seconds, the phone enumerates over USB DWC3 (`0x04e00000`) as ADB serial `UEFI000001`:
```sh
adb -s UEFI000001 shell info     # MIDR 0x51af8014, EL1, 1080x2400 @ 0x5c000000
adb -s UEFI000001 shell log      # OpenDuet + loader + XNU ring buffer (poll repeatedly to avoid wrap)
adb -s UEFI000001 shell frame    # Read-only framebuffer capture
adb -s UEFI000001 shell reboot   # Clean manual reboot back to Android
```
If left alone, CPU 0's independent 45-second counter automatically resets the phone cleanly back into Android. Always save every raw `adb shell log` snapshot before attempting another boot.

### Dual-Condition Watchdog Contract (For Future Full-iOS Hardware Boots)
`drivers/board/sapphire_watchdog.h` and `drivers/board/sapphire_watchdog.c` (mirrored in `xnu-uefi-for-sapphire`) enforce:
- Default boot deadline: `210s` (clamped `45..240s`, warning at `180s`).
- Hard deadline is evaluated **before** any disarm check (an expired timer can never be disarmed).
- Disarm requires **both** signals fresh (`age <= 15s`) with matching `boot_id`:
  1. SpringBoard Home unlocked (`isUILocked == 0`) across `>= 2` distinct fresh timestamps.
  2. Live host-authenticated SSH challenge-response ACK (`auth_ok == true`).
- After disarm, a `60s` runtime heartbeat remains active permanently.

### Persistent Storage Safety (`iosroot` vs Android)
- Android partitions are strictly read-only/off-limits.
- Only after live-verifying a dedicated non-Android GPT partition (e.g. `iosroot`) by matching primary & backup GPT headers, CRC32, partition name, and exact 4K LBA bounds may a future bringup mount persistent `/private/var` (`var_store` / `var_apfs`).

## 4. Operating Internal SSH, SCP, and SFTP v3 inside iOS 27.2

### How the Daemon Starts
1. `configd` (UID 0, real `launchd` bootstrap port) loads `/darwin/lib/libdarwin-netboot.dylib` (`darwin/userland/ssh/sapphire_netboot.c`).
2. `netboot` verifies `getprogname() == "configd"`, acquires atomic lockfile `/private/var/run/sapphire_netboot.lock` (`O_CREAT | O_EXCL`), strips `DYLD_INSERT_LIBRARIES`, and spawns `/darwin/bin/sapphire_net_sshd --from-launchd`.
3. `sapphire_net_sshd` (`darwin/userland/ssh/sapphire_net_sshd.c`) raises priority (`nice -5`), waits for `en0`, preserves DHCP if present (or configures static fallback + `PF_ROUTE` default gateway), launches `/darwin/bin/dropbear -F -s -p 0.0.0.0:22 -P /private/var/run/dropbear.pid -r /darwin/etc/ssh/dropbear_ed25519_host_key -D /darwin/etc/ssh`, and probes loopback TCP `127.0.0.1:22` until listening.
4. SFTP subsystem is served by `/darwin/libexec/sftp-server` (`darwin/userland/ssh/sftp_server.c`, POSIX SFTP v3 with full `/`, `/private/var`, `/var/jb`, `/Applications`, `/System` access).

### Connecting from Host (QEMU or Wi-Fi/USB LAN)
```sh
# Interactive shell or single command (replace 127.0.0.1 / 2222 with phone IP / 22 on LAN):
ssh -i ./local-keys/id_sapphire_ed25519 -p 2222 \
    -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null \
    root@127.0.0.1 'uname -a; id; ls -la /private/var /var/jb'

# Legacy SCP (Dropbear expects -O with modern OpenSSH 9+ clients):
scp -O -i ./local-keys/id_sapphire_ed25519 -P 2222 local.dylib root@127.0.0.1:/var/jb/Library/MobileSubstrate/DynamicLibraries/

# SFTP v3 (works with sftp, WinSCP, Cyberduck, FileZilla):
sftp -i ./local-keys/id_sapphire_ed25519 -P 2222 root@127.0.0.1
```
Permissions inside aux/root image: `/darwin/etc/ssh` `0700`, `authorized_keys` and `dropbear_ed25519_host_key` `0600`, root-owned.

## 5. Operating Touchless HID, Face Unlock 2D, and AirDrop/AWDL

### Touchless HID Over SSH (`sapphire_hid`)
When the physical touch digitizer/screen is broken, inject real 24-byte `struct darwin_touch` records directly into `/dev/darwin-touch` (consumed by `backboardd` as live `IOHIDEvent`s):
```sh
/var/jb/usr/bin/sapphire_hid --dry-run tap 540 1200   # Parse-only check (no device write)
/var/jb/usr/bin/sapphire_hid tap 540 1200             # Tap (x, y) in 1080x2400 space
/var/jb/usr/bin/sapphire_hid swipe 540 2200 540 800   # Swipe gesture (e.g. unlock/home)
/var/jb/usr/bin/sapphire_hid home                     # Home gesture / key
/var/jb/usr/bin/sapphire_hid power                    # Power button
/var/jb/usr/bin/sapphire_hid volup                    # Volume Up
/var/jb/usr/bin/sapphire_hid voldown                  # Volume Down
```
`sapphire_hid` returns non-zero and prints an error if `/dev/darwin-touch` is unavailable (never fakes success).

### Face Unlock 2D Optical Prototype (`face2d_ctl`)
Convenience-only 2D optical prototype (LBPH 4x4x16 + ZNCC + 2-frame delta, FIPS 180-4 SHA-256 profile, persistent 5-fail/30s lockout stored in `/private/var/mobile/Library/FaceUnlock2D/`):
```sh
/var/jb/usr/bin/face2d_ctl status
/var/jb/usr/bin/face2d_ctl enroll <luma_y_file> <width> <height>
/var/jb/usr/bin/face2d_ctl verify <luma_frame_a> <luma_frame_b> <width> <height>
/var/jb/usr/bin/face2d_ctl wipe
```
Note the argument order: `<y_file>` comes **before** `<width> <height>` (minimum `64x64`).

### AirDrop / AWDL Foundation (`darwin/userland/sapphire/airdrop_awdl.h`)
Provides open RFC 6762/6763 `_airdrop._tcp.local` mDNS PTR packet encode/decode and 24-byte Apple BLE Continuity AirDrop advertisement PDU encoding (`0x004C`, type `0x05`). Requires WCN3990 Wi-Fi/BLE bringup before any over-the-air discovery can occur.
