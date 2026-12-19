# macOS-ForUke

Device repository for **Xiaomi Pad 7 / POCO Pad X1 (`uke`, Qualcomm SM7675 "Cliffs7", Adreno 732, 8 GiB RAM)** running **macOS 27.3 (`26C5035r`, profile `macos-27.3-uke`)** through UEFI + UniXNU with a 4 KiB `arm64e`/PAC XNU kernel.

## Current Hardware-Verified Status (2026-12-14 · `bt267d`)

| Area | Status | Hardware Evidence (`bt202i`–`bt267d`) |
| --- | --- | --- |
| **Memory (8 GiB Device)** | ✅ **7.20 GiB usable** | Dynamic memory reclaim (`DarwinBoot@59fcf5d` + `.lzma` + `BsData` high-window fix + low-bank outside memory adoption + `trust_ui_vm`/`oem_vm`/`mpss` reclaim): `hw.memsize = 7,734,411,264` B (**7.203 GiB / 7.73 GB**, 90.0% of 8 GiB RAM, +2.45 GiB over 4.75 GiB) |
| **Storage (UFSHCI 4.0 MCQ)** | ✅ **3.22 GB/s read** | Native 8-queue lock-free UFSHCI 4.0 MCQ engine (`drivers/ShengUfs/UfsMcq.h`, `gear=5/5 lanes=2/2 ver=0x400 mcq=1 wb=1/6144`): `SEQ 1M QD=24` read **3215.5 MB/s**, `QD=16` write **2845.7 MB/s**, 4K random read **80,298 IOPS** (`F_NOCACHE`); opt-out `native-ufs-mcq=0` |
| **GPU, NativeMetalV2 & LLCC** | ✅ Hardware-verified | Adreno 732 (`0x43030b00`) running `UniXNU/NativeMetal` PR #73 (`aaaa1f9b`, A732 + `safe_constlen`, Minecraft 100–120 FPS & macOS UI SYSMEM/UBWC 4.0/LRZ optimizations) + **SM7675 LLCC 3.2 MiB system cache** (`ver=0x5000000 banks=4 SCID9=3200KiB SCID11=256KiB GBIF=2500/1294a529 fail=0/0/0`, opt-out `gpu-llcc=0`) + SM7675 Iris 3.0 VPU (`kern.vt_paravirt=2`) |
| **120 Hz Display, P3 & Backlight** | ✅ Hardware-verified | `UniXNU/GopFramebuffer` PR #15 (`f39d82b4` + `uke` dynamic GOP / Display P3 / kernel-native `swapSubmit()` backlight `15%–90%` without userspace JS bridge) + `Adreno740` lock-free ring fence (`WindowServer` idle **1.8%–3.6%**, `120.0 Hz`) |
| **Low-Latency Audio & Mic** | ✅ Hardware-verified | 4×FS19xx quad speakers (`LPAIF_VA` 4ch TDM) + WCD939x SoundWire built-in mic (`Transport: Built-in`, `48 kHz`); `UkeAudioProbe` low-latency tuning (`period=96`, `inflight=3`, `lead=1152` ≈ ~30 ms total latency, DSP thread `MAXPRI_KERNEL`, override via `audio-lead-ms`) |
| **CPU / GPU Adaptive DVFS** | ✅ Hardware-verified | Interactive-burst + smooth-idle balance: Cortex-X4 2.8 GHz boost (85°C thermal cap) + rendering floor (CPU 85% / GPU `l9` ~850 MHz) on touch/trackpad/keyboard; smoothly drops to CPU `691/576 MHz` and GPU `l3` (~450–500 MHz) after 1 s idle |
| **Wi-Fi, AWDL (`awdl0`) & BT** | ✅ Hardware-verified | WCN6750 (`ath11k` AHB) with **WB-IS cached-coherent DMA** (`err=0, dropped=0`, 32 MiB SSH stream **18.3–21.9 MB/s**) + `Ath12kWifi#18` datapath (2048-slot TX ring, 2560 B DMA pool, `skb_pool` 2048, `4 ms` slice) + **`awdl0` (`status: active`, `fe80::`, `wifip2pd`/`sharingd` live, STA coexistence >99% home airtime, opt-out `awdl=0`)** + `QcaBluetooth` (3 Mbaud continuous BT audio) |
| **Keyboard Cover & 120 Hz Trackpad** | ✅ Hardware-verified | `nanosic,803` / `WN8030` + stock QTEE `devauth` auth + `UkeMagicTrackpad` direct to native `AppleMultitouchDriver` with `120.0 Hz` (`+8333 us`) VSync-aligned timestamps |
| **True Deep Sleep & Lid Wake** | ✅ Hardware-verified | Continuous deep sleep (`CPU 1->0`), lid hall-sensor gating (2-frame wake flip gate, zero artifacts), touch mute while closed, automatic Wi-Fi resume |
| **GUI Auth & SEP (`MinimalAppleACM` / `MinimalAppleSEP`)** | ✅ Hardware-verified | Fail-Closed software `AppleCredentialManager` (`acm=3`, 300 s monotonic TTL) + `MinimalAppleSEP` (`sep=3`, read-only `QTEE + UFS RPMB backend=3`, `AppleKeyStore` `sel=17/35/42/142`) |
| **Battery, Fast Charge & Logs** | ✅ Hardware-verified | MiPPS 29W charge pump + `AppleSmartBatteryPack` + `ArmDTRamNvramController` + `userdata` tail 32 MiB persistent log (`log=1` / `sheng-log=1`) |

---

## 1. Repository Architecture

This repository is the **device** layer for `uke` in the UniXNU format-2 layout (`schema_version = 2`):

- `board.toml`: OS profile (`macos-27.3-uke`), component selection, dynamic memory window / outside-memory exclusion map, payload & ADT configuration, kernel boot arguments.
- `feeds.toml`: Pinned upstream / local module revisions (`IOStorageFamily`, `sm7675`, `GopFramebuffer`, `AdrenoMetal`, `Adreno740`, `ShengUfs`, `Ath12kWifi`, `QcaBluetooth`, `QcomDwc3`, etc.).
- `dts/uke.dts`: SM7675 / `uke` device tree (`dram_base = 0x80000000`, `dram_size = 0x80000000` for full low+high bank outside-memory adoption).
- `package/`: board-side kernel probes & drivers (`UkeAudioProbe.cpp`, `GpuPowerProbe.cpp`, `GpuLlcc.h`, `CpuFreqProbe.cpp`, `ShengEthernet.cpp`, `WifiAth11k.cpp`, `WifiNet.cpp`, `WifiAwdl.{cpp,h}`, `KeyboardCover.cpp`, `AppleARMBacklight.cpp`, `UkeSleep.cpp`, `minimal-appleacm/`, `minimal-applesep/`, `UkeLastLog.c`, etc.).
- `drivers/`: board-side driver trees (`Adreno740`, `ArmCpu`, `Ath12kWifi`, `ShengUfs`, `NativeNovatekTouch`, `QcaBluetooth`, `QcomDwc3`, `QcomIris`, etc.).
- `scripts/` & `.github/workflows/`: Linux cross-build & GitHub Actions macOS CI workflows.

### Related Repositories

| Layer | Repository | Branch / Role |
| --- | --- | --- |
| **Core** | [`TongHuaQWQ/UniXNU`](https://github.com/TongHuaQWQ/UniXNU) (fork of [`UniXNU/UniXNU`](https://github.com/UniXNU/UniXNU)) | `macos` — `./unixnu` build driver & `macos-27.3-uke` XNU patch series |
| **Device** | [`TongHuaQWQ/macOS-ForUke`](https://github.com/TongHuaQWQ/macOS-ForUke) (this repo) | `main` / `bluetooth-on-macos` — `uke` board config, DTS, drivers & probes |
| **Bootloader** | [`TongHuaQWQ/DarwinBoot`](https://github.com/TongHuaQWQ/DarwinBoot) (fork of [`UniXNU/DarwinBoot`](https://github.com/UniXNU/DarwinBoot)) | `r16-uke` — `DarwinBoot@59fcf5d` + `.lzma` loader + `BsData` high-window sizing fix |
| **SoC** | [`Allenwdk/UniXNU-sm7675-common`](https://github.com/Allenwdk/UniXNU-sm7675-common) | SM7675 shared SoC platform layer |
| **UEFI** | [`Allenwdk/uefi-uke`](https://github.com/Allenwdk/uefi-uke) (Mu-Silicium fork) | `uke` UEFI firmware (`SILICIUM_UEFI.fd` + `MemoryMapLib.c` reclaiming `trust_ui_vm`/`oem_vm`/`mpss`) |
| **Community Drivers** | [`TongHuaQWQ/MinimalAppleACM`](https://github.com/TongHuaQWQ/MinimalAppleACM) · [`TongHuaQWQ/ShengUfs`](https://github.com/TongHuaQWQ/ShengUfs) | Standalone `MinimalAppleACM` & UFSHCI 4.0 MCQ PR branch (`feat/ufs4-mcq-engine`) |

---

## 2. Official UniXNU Build & GitHub Actions Reproducibility

This repository aligns with the [UniXNU Building & Reproducibility](https://unixnu.com/zh/building#%E5%8F%AF%E5%A4%8D%E7%8E%B0%E6%80%A7) model:

- **GitHub Actions macOS runners** (`.github/workflows/build-kernel.yml`, `build-kernel-min.yml`, `build-macos27-gpu-addon.yml`, `build-data-seed.yml`, `build-macos27-bt-helpers.yml`):
  - `build-macos27-gpu-addon.yml` is verified on `macos-26` runners (e.g., building `NativeAdrenoMetalV2` from `UniXNU/NativeMetal` PR #73 `aaaa1f9b` + A732 adaptation).
  - Full kernel/payload CI requires repository secrets (`UNIXNU_UNIQUE_CHIP_ID`) and clean commit pins in `feeds.toml` / `unixnu.lock` (no local-only unpushed patches).
- **Reproducibility Lock-In Status (2026-12-14 · `bt267d`)**:
  - [x] `bt261`–`bt267d` device-tree / `package/` / `drivers/` changes audited, debug boot-args (`amfi_get_out_of_my_way=1`, `lp-sip0`, serials) stripped, and pushed to `TongHuaQWQ/macOS-ForUke`.
  - [x] `GopFramebuffer` (`f39d82b4` + 68-line `uke` deltas: dynamic boot FB IOVA/stride, Display-P3 chromaticity, `swapSubmit`/`setBrightnessGated` backlight hooks) vendored under `drivers/GopFramebuffer` and pinned in `feeds.toml`.
  - [x] Both XNU kernel patches persisted under `patches/xnu-12377/` and registered in `patches/xnu/series` (`macos-corebrightness-physical-blcontrol.patch` + `macos-awdl-wifip2pd-unblock.patch`).
  - [x] Host-relative `local = "../UniXNU-sm7675-common"` removed from `feeds.toml` (host overrides belong in git-ignored `local.toml`).

### Local Build & Flash Overview

```sh
# 1. Payload, Firmware & Paired Images
./unixnu build prelink -D ../macOS-ForUke
./unixnu build payload -D ../macOS-ForUke --kernel <kernel.macho> \
    --owner-trust-cache <trustcache> --data-ramdisk <data-ramdisk.img> \
    --gpu-addon <gpuaddon> --unique-chip-id <HEX>
./unixnu vendor_boot -D ../macOS-ForUke --stock <stock-vendor_boot_a.img> \
    --ramdisk <payload.img> -o vendor_boot_round-<tag>.img

# 2. Flash Paired Images (do NOT erase userdata unless rebuilding root/Data)
fastboot --set-active=a
fastboot flash boot_a        boot-round-<tag>.img
fastboot flash vendor_boot_a vendor_boot_round-<tag>.img
fastboot reboot
```

To restore stock Android / TWRP:

```sh
fastboot flash boot_a        stock-boot_a.img
fastboot flash vendor_boot_a stock-vendor_boot_a.img
fastboot reboot
```

---

## 3. Known Gaps & Next Steps

1. **AirDrop over-the-air transfer verification**: `awdl0` is `status: active` with live PSF/MIF/Service TLV TX; verify end-to-end file transfer with an iPhone/Mac (or Linux OWL `-c 149 -f` + OpenDrop).
2. **GitHub Actions end-to-end verification**: Run `build-kernel.yml` / `python3 scripts/porting-record.py check --device .` on the newly pushed commit and publish a clean `unixnu.lock`.
3. **HiDPI multi-scale resolutions**: Add source layer scaling in `DpuProbe` / `NativeLegacyDisplay` beyond the fixed `3200×2136` canvas.
4. **Upstream PRs**: Continue upstreaming `uke` improvements (UFS 4.0 MCQ, SM7675 LLCC, WCN6750 AWDL/coherent DMA, low-latency audio) to `Allenwdk/UniXNU-uke` and `UniXNU`.

---

## 4. Compliance & Disclaimer

This repository follows [UniXNU](https://github.com/UniXNU/UniXNU) open-source compliance rules and **never distributes proprietary Apple or Qualcomm binaries** (IPSW, KDK, trust cache, Data seed, vendor firmware, or device backups).
