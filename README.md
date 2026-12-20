# macOS-ForUke (Xiaomi Pad 7 / POCO Pad X1 · `uke`, SM7675)

[简体中文](README.zh-CN.md)

UniXNU format-2 device repository for running **macOS 27.3 (`26C5035r`, profile `macos-27.3-uke`)** natively on **Xiaomi Pad 7 / POCO Pad X1 (`uke`, Qualcomm SM7675 / Snapdragon 7+ Gen 3, Adreno 732, 8 GiB RAM, 11.2" 3200×2136 144 Hz LCD)** via UEFI.

---

## Hardware Verification Status (2026-12-20 · `exp16k-r11`)

| Area | Status | Hardware Evidence (`exp16k-r11` / `bt267d`–`bt317`) |
| --- | --- | --- |
| **Native 16 KiB Kernel & 32 KiB Stacks** | ✅ Hardware-verified | Native `ARM_PGSHIFT=14` (`hw.pagesize = 16384`, `TG0=2 / TG1=1 / T0SZ=T1SZ=17`) + 32 KiB kernel stacks (`kernel_stack_pages=2`) + 4 KiB GPU SMMU & 4 KiB Gunyah/Linux mixed-granule isolation |
| **Memory (7.19 GiB) & Swap Policy** | ✅ Hardware-verified | `hw.memsize = 7,717,634,048` B (**7.19 GiB** usable on 8 GiB device) + official 8/8 UniXNU macOS memory/swap policies (`vm_compression_limit=163840` 2.5 GiB cap, `vm.swapin_iotier_boost=1` `TIER0` UFS swap-in boost, `macos-jetsam-swap-policy`, encrypted APFS swap on UFS 4.0) |
| **GPU, NativeMetal V2 & End-to-End UBWC 4.0** | ✅ Hardware-verified | Adreno 732 (`0x43030b00`) running `UniXNU/NativeMetal@82c2454f + PR #81` + SM7675 `UkeDpu9Backend` end-to-end UBWC 4.0 direct scanout (`dpu-ubwc=2`, `MDSS_UBWC_DEC=0x40030001`, `errs=0`, 2-pipe unified topology eliminating boot flash) + 3.2 MiB LLCC + Iris 3.0 VPU |
| **144 Hz VFP Display, HiDPI & Auto-Rotation** | ✅ Hardware-verified | `GopFramebuffer` PR #18 (`protectionBits()=0`) & PR #19 + 7-tier VFP zero-glitch refresh switching (`30/48/50/60/90/120/144 Hz`, `UkeAutoDfps`) + 5-tier 2× HiDPI + Display P3 + kernel-native backlight (`15%–90%`) + 4-way gravity auto-rotation |
| **CPU / L3 / GPU Adaptive Scheduling** | ✅ Hardware-verified | SM7675 big.LITTLE dynamic recommended cores (`sched_perfcontrol_update_recommended_cores`) + dynamic EPSS L3 frequency scaling (`kern.unixnu_cpu_sched`) + 9-tier Adreno 732 DCVS (`500–950 MHz`) with `tsens1` 90–95°C thermal control (`kern.unixnu_gpu_dcvs`) |
| **Storage (UFSHCI 4.0 MCQ)** | ✅ Hardware-verified | Native 8-queue lock-free UFSHCI 4.0 MCQ (`ShengUfs#21` 16K page-aligned verification, `SEQ 1M` read **3.22 GB/s**, write **2.85 GB/s**, 4K random read **80k IOPS**) |
| **Audio & Built-in Mic** | ✅ Hardware-verified | 4×FS19xx quad built-in speakers (`LPAIF_VA` 4ch TDM) + WCD939x SoundWire built-in mic (`48 kHz`, low-latency ~30 ms) |
| **Wi-Fi, AWDL (`awdl0`) & Bluetooth** | ✅ Hardware-verified | WCN6750 (`ath11k` AHB, WB-IS coherent DMA, `Ath12kWifi#18` datapath) + `awdl0` (`wifip2pd`/`sharingd` live) + `QcaBluetooth` (3 Mbaud BT audio) |
| **Keyboard Cover, Trackpad & Power** | ✅ Hardware-verified | `nanosic,803` / `WN8030` (`devauth` TA in `__UNIXNU_RO,__firmware`) + native `AppleMultitouchDriver` 120 Hz trackpad + true deep sleep / magnetic lid wake + clean reboot & battery-only shutdown |
| **GUI Auth & SEP (`MinimalAppleACM` / `MinimalAppleSEP`)** | ✅ Hardware-verified | Fail-Closed `AppleCredentialManager` (`acm=3`, 300 s TTL) + `MinimalAppleSEP` (`sep=3`, read-only `QTEE + UFS RPMB backend=3`, `AppleKeyStoreState#4`) + OpenDirectory PBKDF2 auto-sync (`tools/sep/`) |
| **Gunyah EL2 Virtualization (`uke-vmm`)** | ✅ Hardware-verified | Native SM7675 Gunyah EL2 control plane (`UkeGunyahService` ABI v2: 512 MiB `MEM_APPEND`, 16 MiB `MEM_SHARE` DMA pool, multi-vCPU SMP, Doorbell IRQ) booting 4 KiB ARM64 Alpine Linux 6.12 + `fastfetch` inside 16 KiB macOS terminal |

---

## 1. Post-Install Setup & FAQ (Important!)

### A. Fixing Password Change (`passwd` / System Settings fails with `AKS Code: e00002c7`)

On a freshly seeded macOS 27.3 `unixnu` admin account, `opendirectoryd` considers the user eligible for **SecureToken** and attempts to create the first hardware SecureToken/LocalPolicy AKS verifier during password change, which fails with `0xe00002c7 (kIOReturnUnsupported)` (`ODErrorCredentialsOperationFailed`).

**Fix (run once in macOS Terminal on the tablet):**
```sh
sudo dscl . -append /Users/unixnu AuthenticationAuthority ";DisabledTags;SecureToken"
```
After running this command, both **System Settings → Change Password** and CLI `passwd` work normally without manually editing `ShadowHashData`.

### B. Enabling `MinimalAppleACM` + `MinimalAppleSEP` Password Sync (`acm=3 sep=3`)

If you boot with `acm=3 sep=3` (for GUI authorization prompts and `keybag 3` verification), install the companion OpenDirectory sync daemon (`tools/sep/`) so `MinimalAppleSEP` automatically tracks your macOS login password hash (PBKDF2-SHA512, zero plaintext stored):

```sh
# On the tablet (requires Command Line Tools / clang):
clang -O2 -Wall -framework IOKit -framework CoreFoundation \
    tools/sep/uke-sep-tool.c -o /usr/local/bin/uke-sep-tool
sudo codesign -s - -f /usr/local/bin/uke-sep-tool

sudo cp tools/sep/com.uke.sep-sync.plist /Library/LaunchDaemons/
sudo chown root:wheel /Library/LaunchDaemons/com.uke.sep-sync.plist
sudo chmod 644 /Library/LaunchDaemons/com.uke.sep-sync.plist
sudo launchctl bootstrap system /Library/LaunchDaemons/com.uke.sep-sync.plist

# Verify status
sudo /usr/local/bin/uke-sep-tool status
```

### C. Running ARM64 Linux via Gunyah EL2 (`uke-vmm`)

Boot with `gunyah-probe=1` (reserves a 64 MiB early-boot contiguous RAM pool; tune via `gunyah-pool-mb=<N>` or disable with `gunyah-pool-mb=0`), then build `uke-vmm` on the tablet:

```sh
clang -O2 -Wall -Wextra -pthread -framework IOKit -framework CoreFoundation \
    tools/gunyah/uke-vmm.c -o /usr/local/bin/uke-vmm
sudo codesign -s - -f /usr/local/bin/uke-vmm

# Check capabilities & run built-in EL1 selftest
/usr/local/bin/uke-vmm info
/usr/local/bin/uke-vmm selftest

# Boot 2-vCPU ARM64 Alpine Linux (press Ctrl-A then X to force exit, or run `poweroff -f`)
/usr/local/bin/uke-vmm linux /Users/Shared/linux/Image \
    --initrd /Users/Shared/linux/initramfs.cpio.gz \
    --mem-mb 64 --cpus 2
```

### D. Useful Kernel Boot-Args & Live Telemetry

- **Recommended extra boot-args**: `gpu-metal=2 dpu-ubwc=2 acm=3 sep=3 gunyah-probe=1`
- **Live diagnostics sysctls**:
  ```sh
  sysctl hw.pagesize hw.memsize hw.unixnu_dpu_ubwc_scanout \
         kern.unixnu_dpu9_ubwc_diag kern.unixnu_gpu_dcvs kern.unixnu_cpu_sched \
         vm.swapusage vm.swapin_iotier_boost vm.swapin_iotier_grants
  ```

---

## 2. Repository Architecture

This repository is the **device** layer for `uke` in the UniXNU format-2 layout (`schema_version = 2`):

- `board.toml` / `feeds.toml` / `dts/uke.dts`: Board profile (`macos-27.3-uke`), pinned module revisions, SM7675 DTS, dynamic memory exclusion/outside-memory map.
- `package/`: Board-side kernel probes & drivers (`UkeDpu9Backend.cpp`, `UkeDpu9Sysctl.c`, `UkeGunyah{Abi.h,Probe.cpp,Service.cpp}`, `GpuPowerProbe.cpp`, `CpuFreqProbe.cpp`, `UkeAudioProbe.cpp`, `WifiAth11k.cpp`, `WifiAwdl.{cpp,h}`, `KeyboardCover.cpp`, `AppleARMBacklight.cpp`, `UkeSleep.cpp`, `minimal-appleacm/`, `minimal-applesep/`, etc.).
- `drivers/`: Board-side driver trees (`Adreno740`, `GopFramebuffer`, `ShengUfs`, `ArmCpu`, `Ath12kWifi`, `NativeNovatekTouch`, `QcaBluetooth`, `QcomDwc3`, `QcomIris`, etc.).
- `patches/exp-16k/`: 16 KiB macOS XNU & driver patch series (`macos-swapin-io-priority`, `macos-jetsam-swap-policy`, `cshash-timebase-fixup-revalidation`, `aksstate-pr4-code`).
- `tools/sep/` & `tools/gunyah/`: Userspace companions (`uke-sep-tool`, `com.uke.sep-sync.plist`, `uke-vmm`, `uke_hv.h`, `virtio_blk.h`).
- `.github/workflows/` & `.github/patches/`: GitHub Actions macOS CI workflows (including `NativeAdrenoMetalV2` A732 + PR #81 builds).

### Related Repositories

- **Core**: `UniXNU/UniXNU` / `TongHuaQWQ/UniXNU`
- **Device**: `TongHuaQWQ/macOS-ForUke` (this repo)
- **Bootloader**: `TongHuaQWQ/DarwinBoot` (`r16-uke` with `.lzma` & 32 MiB 16K alignment)
- **SoC**: `Allenwdk/UniXNU-sm7675-common`
- **UEFI**: `Allenwdk/uefi-uke`
- **Community Drivers**: `TongHuaQWQ/MinimalAppleACM`, `TongHuaQWQ/MinimalAppleSEP`

---

## 3. Build & Flash Overview

```sh
# 1. Build prelinked kernel, payload & vendor_boot
./unixnu build prelink -D ../macOS-ForUke
./unixnu build payload -D ../macOS-ForUke --kernel <kernel.macho> \
    --owner-trust-cache <trustcache> --data-ramdisk <data-ramdisk.img> \
    --gpu-addon <gpuaddon> --unique-chip-id <HEX> \
    --kernel-arg gpu-metal=2 --kernel-arg dpu-ubwc=2 \
    --kernel-arg acm=3 --kernel-arg sep=3 --kernel-arg gunyah-probe=1
./unixnu vendor_boot -D ../macOS-ForUke --stock <stock-vendor_boot_a.img> \
    --ramdisk <payload.img> -o vendor_boot_round-<tag>.img

# 2. Flash paired images (do NOT erase userdata unless rebuilding root/Data)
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

## 4. Compliance & Disclaimer

This repository follows UniXNU open-source compliance rules and **never distributes proprietary Apple or Qualcomm binaries** (IPSW, KDK, trust cache, Data seed, vendor firmware, or device backups).
