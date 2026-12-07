# Linux 6.1.145 for Samsung Galaxy A23 5G (`a23xq` / `SM6375`)

Linux **6.1.145** kernel and out-of-tree Qualcomm/Motorola/Samsung module source tree ported for **Samsung Galaxy A23 5G (`SM-A236E` / `a23xq`, Qualcomm SM6375)**.

## Highlights & Status

- **Target OS:** One UI 6.1 (Android 14)
- **Kernel Version:** `6.1.145-android14-0-a23xq`
- **Security:** **SELinux `Enforcing`** (`androidboot.selinux=enforcing`)
- **Root Status:** **Pure Unrooted** (uses stock unrooted ramdisk; **KernelSU** & **Magisk** compatible)

## Working Hardware & Features

- **Universal Display & Touchscreen Support (`r00`–`r10` board revisions):**
  - **LXS** (`A23XQ_SW89112_TCFJ6606` / `lxs_ts_spi`)
  - **TD4375 BOE & Tianma** (`A23XQ_TD4375_BS066FBM` & `A23XQ_TD4375_TL066FVMC03` / `ovt_tcm`)
  - **Novatek NT36672C** (`A23XQ_NT36672C_PM6585JB3` / `nvt_ts_spi`)
- **120Hz Display & GPU:** Qualcomm MSM DRM display driver (`display/`) & Adreno KGSL (`graphics/`) with tuned GPU idle timer
- **Camera:** 50MP Quad Rear Camera + Front Camera + Video recording (`mmi-w1uos/camera/`, `cci_intf`, `msm-mmrm`)
- **Hardware Video Decode/Encode:** Qualcomm Venus video driver (`mmi-w1uos/video/`)
- **Audio:** Media playback, Speaker protection (`TAS256x`), Voice calls, Ringtones & Notifications (`techpack/audio/`)
- **Connectivity:** 5G / VoNR (`dataipa/`, `datarmnet/`, `datarmnet-ext/`), Wi-Fi (`wlan/`), Bluetooth (`bt/`), NFC (`sec_nfc`)
- **Charging & Power:** `65W PD` & Samsung `AFC` fast charging (`S2MU106`, `SM5714`, `HL7132` direct charger)
- **Biometrics & Sensors:** Fingerprint (`FPC1020`, `Goodix`, `GW3x`), `isg6320` SAR/motion, Samsung vibrator & flash LED
- **Memory & Responsiveness:** `5.60 GB` usable RAM + `3 GB zstd` ZRAM (`vm.swappiness=100`), unthrottled `0-7` cpuset (`Cortex-A78` big cores enabled for `top-app`/`foreground`)

## Repository Structure

```text
.
├── kernel/       # Linux 6.1.145 core, a23xq DTS (r00-r10), a23xq.config, sec_input, techpack/audio
├── display/      # Qualcomm MSM DRM / SDE display driver
├── dsp/          # Qualcomm CDSP / FastRPC drivers
├── graphics/     # Qualcomm Adreno KGSL GPU driver
├── mmi-w1uos/    # Camera, Video, BT, WLAN, DataIPA, DataRMNet, MMRM & shared modules
├── peripherals   # Symlink -> mmi-w1uos/motorola-kernel-modules/legacy/fogos
└── securemsm/    # TrustZone SCM / QSEECOM / QCEDEV / QRNG drivers
```

## Building from Source

### Prerequisites
- Linux x86_64 host with **LLVM/Clang 18** (`clang`, `ld.lld`, `llvm-ar`, `llvm-nm`, `llvm-strip`, `llvm-objcopy`), `pahole`, `dtc`, `fdtoverlay`, `fdtput`, `bc`, `bison`, `flex`, `perl`, `make`, `python3`, `libclang`.

### Configure & Build Kernel, DTB, and DTBO

```bash
export PATH=/usr/lib/llvm-18/bin:$PATH
export ARCH=arm64
export LLVM=1
export LLVM_IAS=1

mkdir -p out/kernel

bash kernel/scripts/kconfig/merge_config.sh -m -O out/kernel \
    kernel/arch/arm64/configs/gki_defconfig \
    kernel/arch/arm64/configs/vendor/blair_GKI.config \
    kernel/arch/arm64/configs/vendor/ext_config/moto-blair.config \
    kernel/arch/arm64/configs/vendor/ext_config/a23xq.config

make -C kernel O=../out/kernel -j"$(nproc)" LOCALVERSION= olddefconfig
make -C kernel O=../out/kernel -j"$(nproc)" LOCALVERSION= \
    Image modules \
    vendor/qcom/blair-samsung-a23xq-base.dtb \
    samsung/a23/a23xq/dtbo.img
```

### Build Out-of-Tree Techpack / Vendor Modules

```bash
# Example for out-of-tree modules (peripherals, graphics, display, securemsm, dsp, camera, video, bt, wlan, dataipa, datarmnet)
make -C kernel O=../out/kernel M=../graphics KGSL_PATH="$(pwd)/graphics" KERNEL_SRC="$(pwd)/kernel" CONFIG_QCOM_KGSL=m modules
make -C kernel O=../out/kernel M=../display DISPLAY_ROOT="$(pwd)/display" KERNEL_SRC="$(pwd)/kernel" CONFIG_DRM_MSM=m modules
```

## Flashing Instructions (TWRP / Fastboot)

A complete release package consists of four partition images:
- `boot.img` — Linux `6.1.145` `Image` + base DTB (`blair-samsung-a23xq-base.dtb`) + stock unrooted ramdisk
- `dtbo.img` — Universal `a23xq` (`r00`–`r10`) Device Tree Overlays (LXS, TD4375 BOE/Tianma, Novatek panels)
- `vendor_boot.img` — First-stage kernel modules ramdisk & vendor boot header
- `vendor.img` — F2FS read-only vendor partition with matching `6.1` `.ko` modules, updated SELinux CIL rules, ZRAM/cpuset tuning, and audio routing

### Steps in TWRP
1. Boot into **TWRP** on your `a23xq`.
2. Back up your current `Boot`, `DTBO`, `Vendor Boot`, and `Vendor` partitions before flashing.
3. Flash the release images to their matching partitions (**Install -> Install Image**):
   - `boot.img` -> **Boot**
   - `dtbo.img` -> **DTBO**
   - `vendor_boot.img` -> **Vendor Boot**
   - `vendor.img` -> **Vendor** (or flash via the TWRP zip installer if provided)
4. Verify `sha256sum` matches the release checksums if transferring over MTP/ADB.
5. Reboot to **System**. (First boot compiles SELinux policy on-device and updates APEX certificate metadata automatically.)
