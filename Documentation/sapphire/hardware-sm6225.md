# Verified SM6225 (Khaje) Hardware Reference — Xiaomi Redmi Note 13 4G (`sapphire`)

Every physical address, GIC SPI, TLMM GPIO, SPMI PPID, clock domain, and sensor parameter below was extracted directly from the real device's Android DTB (`sapphire`, model `23129RAA4G`, Qualcomm SM6225-AD / Khaje) and cross-checked against Qualcomm/Xiaomi Khaje kernel sources.

Machine-readable reference DTS files live in:
- `device/xiaomi/sapphire/dts/khaje-sm6225.dtsi`
- `device/xiaomi/sapphire/dts/sapphire-full.dts`

The minimal RAM-only boot manifest used by CI and `tools/boards.py doctor sapphire` stays in:
- `arch/arm64/boot/dts/sapphire/soc.dtsi`
- `arch/arm64/boot/dts/sapphire/board.dts`

## 1. CPU, Interrupts, Clocks, and Memory Map

| Block | Verified Value | Notes |
| --- | --- | --- |
| SoC / Product | Qualcomm SM6225-AD (Khaje), `sapphire`, `23129RAA4G` | 4x Kryo 265 Silver (LITTLE) + 4x Kryo 265 Gold (BIG) |
| ISA / MIDR | **ARMv8.0-A**, `MIDR 0x51af8014` | **No LSE, no PAC, no PAN, no UAO.** Always compile with `-march=armv8-a+nolse -mno-outline-atomics`. |
| MPIDRs | `0, 1, 2, 3, 0x100, 0x101, 0x102, 0x103` | Small cores mask `0xf`; CPU 0 stays with resident UEFI loader during monitored RAM-only runs (`cpus=4` hands `1, 2, 3, 0x100` to XNU). |
| PSCI | `smc` | `CPU_ON` verified across both clusters (`0x1..0x3` and `0x100`). |
| IO Window | `0x00400000`, size `0x3fc00000` | Matches loader convention. |
| GICv3 | Dist `0x0f200000` (`0x10000`), Redist `0x0f300000` (`0x100000`) | Timer PPI 19 on silicon (PPI 27 on QEMU virt). |
| TLMM | `0x00400000`, size `0x00c00000`, summary SPI `227` | West/East tiles; do not assume single flat tile. |
| Clocks | GCC `0x01400000` (`0x1f0000`), GPUCC `0x05990000` (`0x9000`), DispCC `0x05f00000` (`0x20000`), XO `19.2 MHz` | Camera clocks live inside **GCC** (there is no separate `camcc` MMIO block like SM7325). |
| SPMI Arbiter | Core `0x01c40000` (`0x1100`), Chnls `0x01e00000` (`0x2000000`), Obsrvr `0x03e00000` (`0x100000`), Intr `0x03f00000` (`0xa0000`) | PM6125 (SID 0/1) + PM7250B (SID 2/3). |
| Splash FB | `0x5c000000`, size `0x00f00000` (15 MiB) | `1080x2400`, 32-bit packed pixels, stride `1080` (`4320` bytes/line), camera punch-hole `(540, 56, r=36)`. |
| Payload Window | `0xf0000000`, capacity `0x04000000` (64 MiB) | Android boot header v4, page size `4096`, A/B + dynamic partitions. |
| USB DWC3 | `0x04e00000`, SMMU `0x0c600000`, stream `0x120` | Verified live in OpenDuet (`DSTS 0x00820001`, controller ID `0x5533330a`, `UEFI000001` ADB). |

## 2. Read-Only Boot Clock Observation (`P12` Silicon Evidence)

On a clean RAM-only boot (`kern.darwin.sapphire_observe`, `drivers/board/sapphire_observe.h`), 14 GCC and TLMM registers were sampled safely using `ml_io_map_unmappable(..., VM_WIMG_IO)`:
- **Observed state at boot**: QUP SE2 and GPU BIMC/MEMNOC/SNOC clock branches report `CLK_OFF=1` when Android's ABL hands control to OpenDuet.
- **Consequence**: Drivers **must** explicitly vote/enable their GCC/GPUCC/DispCC clocks and GDSCs before touching downstream peripheral MMIO registers, or the SoC will fault/hang on unclocked bus reads.

## 3. Peripheral Subsystem Map & Matching Drivers

### Display, Backlight, Touch, Buttons, Haptic (`drivers/board/sapphire_display_input_khaje.h`, `drivers/board/sapphire_display_input_khaje.c`)
- **OLED Panel**: `n7_38_0c_0a_fhdp_video`, `1080x2400`, refresh rates `120 / 90 / 60 Hz`, HFP `180`, HBP `24`, HPW `16`, VFP `20`, VBP `10`, VPW `2`, reset GPIO `82`, PM6125 enable GPIO `9`, ESD IRQ GPIO `33`.
- **MDSS / DSI0**: MDP `0x05e00000` (`0x8f030`), VBIF `0x05eb0000`, SID `0x05e8f000`, INTF0 `0x05e6b800`, DSI0 ctrl `0x05e94000` (`0x400`), SDE GDSC `0x05f01004`, SPI `186`.
- **Backlight**: DSI DCS command `0x51` (`bl_ctrl_dcs`), 11-bit range `1..2047` (`0x07FF`), inverted-DBV / DSI little-endian encoding, ALS auto-brightness supported.
- **Touchscreen (FocalTech FT3519T)**: QUP0 wrapper `0x04ac0000`, SE2 I2C `0x04a88000` (`0x4000`, SPI `329`, GCC clk `96`), I2C addr `0x38`, IRQ GPIO `80`, reset GPIO `86`, AVDD GPIO `36`, 16x subpixel grid `17279 x 38399`, 10 slots (`drivers/board/sapphire_fts.h`). DT2W via register `0xd0` bit 0, gesture output `0xd3`, double-tap code `0x24`.
- **Physical Buttons**: Power (`PM6125` SPMI SID `0`, `pon@800` RT_STS `+0x810` bit 0, `KEY_POWER`), Volume Down (`pon@800` RT_STS `+0x810` bit 1, `KEY_VOLUMEDOWN`), Volume Up (`PM6125` GPIO `5`, active-low).
- **Haptic**: `qcom,qpnp-vibrator-ldo` on `PM7250B` SPMI SID `3`, peripheral `0x53` (PPID `0x353`), VSET `+0x40/+0x41` u16 LE mV (max `3000 mV`), enable `+0x46` bit 7.

### GPU Adreno 610v2 (`drivers/board/sapphire_adreno610_khaje.h`, `drivers/board/sapphire_adreno610_khaje.c`, `drivers/board/khaje_gpu.h`)
- **Identity**: `Adreno610v2`, chip ID `0x06010001` (**never use A660 profile**).
- **MMIO & IRQ**: KGSL `0x05900000` (`0x90000`), CX DBGC `0x05961000` (`0x800`), SMMU `0x059a0000` (`0x10000`), SMMU TCU `0x059c2000`, GPUCC `0x05990000` (`0x9000`), VDD GDSC `0x0599100c`, VDDCX GDSC `0x0599106c`, SPI `177`.
- **Capabilities**: `132 KiB` (`135168` B) GMEM, 32-bit GPU VA, `skip-init = 1`.
- **OEM Firmware names (local device only, never committed)**: `a630_sqe.fw` and `a610_zap.mdt`.

### Camera & Flash/Torch (`drivers/board/sapphire_camera_khaje.h`, `drivers/board/sapphire_camera_khaje.c`)
- **ISP Pipeline**: SM6225 uses **Titan-FE (`TFE530`) + `CSID530` + `CSIPHY v1.2.1` + `CCI0 v1.2`** (not IFE/CAMCC from SM7325).
- **MMIO & SPIs**: CAMSS top `0x05c11000`, CAMNOC `0x05c13000`, CAMSS GDSC `0x01458004`, CCI0 `0x05c1b000` (`0x1000`, SPI `206`, M0 pins `22/23`, M1 pins `29/30`), CSIPHY0 `0x05c52000` (SPI `72`), CSIPHY1 `0x05c54000` (SPI `73`), CSIPHY2 `0x05c56000` (SPI `74`), TFE0 `0x05c6e000` (SPI `211`, CSID0 `210`), TFE1 `0x05c75000` (SPI `213`, CSID1 `212`), TFE2 `0x05c7c000` (SPI `78`, CSID2 `77`).
- **Power rails**: `PM8008@8/@9` are **disabled** in `android.dtb`; camera I/O uses `cam_vio` TLMM GPIO `54` plus per-sensor board/PMIC GPIOs.
- **Sensors**:
  1. `wide` (back): `S5KHM6` (108MP, binned `4000x3000`, GRBG, CCI M0, CSIPHY `0`, MCLK GPIO `20` / GCC clk `24`, RST `18`, power GPIOs `26, 85`, DTB roll `270`).
  2. `front`: `OV16A1Q` (alt SKU `GC16B3C`, `2304x1728`, BGGR, CCI M1, CSIPHY `2`, MCLK GPIO `21` / GCC clk `26`, RST `24`, PM6125 GPIO `2`, PM7250B GPIO `3`).
  3. `ultra-wide` (back): `S5K4H7` (`3264x2448`, GRBG, CCI M1, CSIPHY `1`, MCLK GPIO `27` / GCC clk `28`, RST `19`).
  4. `macro` (back): `SC202PCS` (`1600x1200`, BGGR, CCI M0, CSIPHY `1`, MCLK GPIO `28` / GCC clk `30`, RST `68`, power GPIO `34`).
- **Torch / Flash**: Dual-GPIO binary driver (`ENM = PM6125 GPIO 8`, `ENF = TLMM GPIO 93`): off `[0,0]`, torch `[1,0]`, flash `[1,1]` (strictly enforce `ENF` deasserted before `ENM`, max flash duration `1280 ms`, thermal cutoff `48.0 C` / resume `46.0 C`).

### Power, Thermal, CPUFreq, Audio, Connectivity, NFC (`drivers/board/sapphire_power_conn_khaje.h`, `drivers/board/sapphire_power_conn_khaje.c`)
- **Battery / Charger**: `PM7250B` QG on SPMI SID `2`, PPID `0x248` (`+0xBF` MSOC, `+0xC0` Vraw, `+0xC2` Iraw), `qcom,pm7250b-smb5`, `5000 mAh`. Note: `smb1355@8/@c` are disabled in DTB; `i2c@4a84000` has enabled DT charger candidates `sc8541@6a` and `bq25960@65` (require live I2C probe before binding).
- **Thermal**: `qcom,tsens24xx`, SROT `0x04410000`, TM `0x04411000`, status `+0xA0 + 4*id`, TRDY `+0xE4`, sensor IDs `6, 7, 8, 9, 10, 11, 12, 14, 15`. PMIC temp alarms: PM6125 PPID `0x024`, PM7250B PPID `0x224`.
- **CPUFreq**: `qcom,cpufreq-hw` (OSM, **not** EPSS), Domain 0 (LITTLE) `0x0f521000`, Domain 1 (BIG) `0x0f523000`, size `0x1000`, `12` LUT entries.
- **Audio**: `qcom,bengal-asoc-snd`, Bolero RX `0x0a600000` (SWR SPI `297`), TX `0x0a620000`, VA `0x0a730000` (SWR SPI `296`, wake SPI `79`). Codec `WCD937x` on SoundWire logical slave addresses `0x0a:0x01170224` (RX) and `0x0a:0x01170223` (TX) — **not MMIO**. Note: `wsa881x@e/@44` are disabled in DTB; `i2c@4a84000` has enabled DT amp candidates `fs16xx@34/@35` and `aw87xxx_pa@58/@5b` (require live I2C probe).
- **Wi-Fi & Bluetooth**: `WCN3990`, ICNSS `0x0c800000` (`0x800000`, SPIs `358..369`), WLAN MSA `0x51900000` (`0x100000`), BT HS-UART QUP0 SE3 `0x04a8c000` (GCC clk `98`), SW-ctrl GPIO `87`.
- **NFC**: Global SKU `23129RAA4G` (`sapphire`) has **no NFC chip populated** (`nfc-populated = <0>`). Only the `sapphiren` sibling SKU populates `st,st21nfc`.

## 4. Critical Differences vs SM7325 (`redwood`) — Never Copy Blindly

| Area | SM7325 (`redwood`) | SM6225 (`sapphire`) |
| --- | --- | --- |
| CPU ISA | ARMv8.2-A (LSE / PAC) | **ARMv8.0-A (NO LSE / NO PAC / NO PAN / NO UAO)** |
| GPU | Adreno 642L / A660 path | **Adreno 610v2 (`0x06010001`), 132 KiB GMEM, 32-bit VA** |
| CPUFreq | EPSS | **OSM (`0x0f521000`, `0x0f523000`, 12 LUTs)** |
| Camera ISP & Clocks | IFE + `camcc` + PM8008 | **Titan-FE (`TFE530`) + GCC clocks + TLMM GPIO 54 (`PM8008` disabled)** |
| Flash / Torch | PM8350C LED driver | **Dual-GPIO binary (`PM6125.8` ENM + `TLMM93` ENF)** |
| Wi-Fi / BT | WCN6750 | **WCN3990 (ICNSS + QUP0 SE3 `0x04a8c000`)** |
| Audio Codec / Amp | WCD938x + AW88261 | **WCD937x (SoundWire) + probe `fs16xx`/`aw87xxx` on `0x04a84000`** |
