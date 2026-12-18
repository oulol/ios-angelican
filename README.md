# ios-angelican

**iOS 16 on the Xiaomi Redmi 9C NFC (ANGELICAN).**

This project ports Apple's XNU kernel (`xnu-8796.141.3`, the iOS 16 generation) to the Xiaomi Redmi 9C NFC, powered by the MediaTek MT6765G / Helio G35.

The goal is to run the **unmodified iOS 16.7.16 (20H392) iPhone X (`iPhone10,3`) userland** on the device, including `launchd`, system daemons, `backboardd`, SpringBoard, and stock applications.

XNU boots on the physical device, and the iOS userland starts. This is experimental hardware bring-up, not a usable phone OS.

> **Warning:** Many hardware components and kernel subsystems are incomplete. GPU acceleration is not working, Wi-Fi is still being developed, and the device is not suitable as a daily driver.

## Project status

| Component | Status |
|---|---|
| ARM64 boot shim | Working on the physical device |
| EL2 → EL1 transition | Working |
| XNU | Boots on the physical device |
| CPU | Cortex-A53 |
| SMP | Four cores working; five or more currently panic |
| Memory | 3 GiB runtime configuration, 4 KiB pages |
| eMMC | Native driver, read/write working; slow |
| iOS userland | iOS 16.7.16 userland starts |
| Display | Framebuffer output and display power requests |
| Touchscreen | Working with the Dijing NT36525B panel variant |
| Power / volume keys | Working |
| Wi-Fi | CONNSYS and firmware bring-up working; RX data path under development |
| GPU | PowerVR GE8320 bring-up in progress; no acceleration yet |
| Bluetooth, cellular, audio, camera, sensors, GPS | Not implemented |
| SEP / Face ID | Not implemented |

## Hardware

| Property | Value |
|---|---|
| Device | Xiaomi Redmi 9C NFC |
| Board name | `angelican` |
| SoC | MediaTek MT6765G |
| Platform | Helio G35 |
| CPU | ARM Cortex-A53 |
| CPU topology | 2 clusters × 4 cores |
| Working CPU count | 4 |
| Runtime RAM base | `0x40000000` |
| Runtime RAM size | `0xC0000000` (3 GiB) |
| XNU page size | 4 KiB |
| Display | 720 × 1600 |
| Framebuffer PA | `0x7EC50000` |
| Framebuffer stride | 2944 bytes (736 pixels) |
| eMMC controller | MSDC0, `0x11230000` |
| SD controller | MSDC1, `0x11240000` |
| DSI controller | `0x14014000` |
| Touchscreen | Novatek NT36525B, Dijing panel variant |
| Wi-Fi | MediaTek Gen4m CONNAC AXI |
| GPU | PowerVR Rogue GE8320 |
| GPU BVNC | `22.87.104.18` |

## Boot architecture

The boot shim is packaged as an Android boot image and temporarily booted through Fastboot. It prepares the platform and transfers control to XNU.

```text
Xiaomi bootloader
       |
       v
ARM64 boot shim
       |
       +-- Bootloader handoff
       +-- Platform initialization
       +-- Memory and MMU setup
       +-- Watchdog handling
       +-- Device initialization
       +-- Load ANGELXNU payload
       +-- EL2 -> EL1 transition
       |
       v
XNU (xnu-8796.141.3)
       |
       +-- ANGELICAN platform support
       +-- CPU and memory initialization
       +-- Interrupt controller and timer
       +-- Platform drivers
       +-- eMMC or SD root device
       |
       v
Case-sensitive HFS+ iOS root
       |
       +-- OS filesystem
       +-- SystemOS cryptex
       +-- AppOS cryptex
       |
       v
launchd
       |
       v
iOS system daemons
       |
       v
backboardd / SpringBoard
```

## Requirements

Build and preparation environment:

- Linux or WSL2.
- Git.
- Python 3.
- AArch64 cross-compilation toolchain.
- Android boot image tools, including `mkbootimg`.
- Fastboot.
- `img2simg` if converting a raw root image to Android sparse format.
- An iPhone X iOS 16.7.16 (20H392) IPSW.
- A GitHub account and GitHub CLI (`gh`) for the XNU Actions build.

For root filesystem creation:

- `apfs-fuse`
- `hfsprogs` / `mkfs.hfsplus`
- `rsync`

Install root filesystem dependencies:

**Ubuntu / Debian**
```bash
sudo apt install apfs-fuse hfsprogs rsync
```

**Arch Linux**
```bash
sudo pacman -S apfs-fuse hfsprogs rsync
```

## 1. Get the repository

```bash
git clone https://github.com/oulol/ios-angelican.git
cd ios-angelican
```

## 2. Unpack the stock Android boot image

The shim uses the stock Android DTB as its hardware input.

Obtain the stock `boot.img` for the Redmi 9C NFC and unpack it:

```bash
mkdir -p backup
cp /path/to/stock/boot.img backup/boot.img

python3 tools/unpack_bootv2.py backup/boot.img
```

`unpack_bootv2.py` writes the extracted files into `./unpacked/`.

The relevant output is:

```text
unpacked/
├── kernel
├── ramdisk
├── dtb
└── header.txt
```

The exact files present depend on the boot image header and its contents.

The shim build script expects the DTB at:

```text
unpacked/dtb
```

Keep a copy of the stock boot image and DTB. They are useful for recovery and hardware reference.

## 3. Build XNU

The project targets:

```text
xnu-8796.141.3
```

The GitHub Actions workflow fetches the pinned `blacktop/darwin-xnu-build` revision, applies the ANGELICAN patches, and builds XNU.

Run the workflow:

```bash
gh workflow run xnu.yml \
    -R oulol/ios-angelican \
    -f macos_version=13.5 \
    -f kernel_config=DEVELOPMENT \
    -f machine_config=ANGELICAN \
    -f keep_going=true
```

Run xnu-intel if macos-15 runners never start.

The workflow configuration:

| Input | Value |
|---|---|
| `macos_version` | `13.5` |
| `kernel_config` | `DEVELOPMENT` |
| `machine_config` | `ANGELICAN` |
| `keep_going` | `true` |

The build uses the pinned DXB revision:

```text
663906528d1cd5ea8fde7de6f16de73db9511549
```

Check the run:

```bash
gh run list \
    -R oulol/ios-angelican \
    --workflow xnu-intel.yml \
    --limit 5
```

Download the kernel artifact from a successful run:

```bash
gh run download RUN_ID \
    -R oulol/ios-angelican \
    -n xnu-kernel \
    -D xnu/out
```

Replace `RUN_ID` with the actual run ID.

The workflow also uploads an `xnu-buildtree` artifact containing build outputs useful for local compilation and debugging.

Or you could use a prebuilt kernel from this repo's actions.

Find the downloaded kernel:

```bash
find xnu/out -maxdepth 1 -type f -name 'kernel.*' -print
```

Use the actual kernel filename in the next steps.

## 4. Extract the iOS IPSW images

Download the iPhone X (`iPhone10,3`) iOS 16.7.16 (20H392) IPSW.

Use the existing `extractiosroot.py` tool:

```bash
python3 extractiosroot.py \
    /path/to/iPhone10,3_16.7.16_20H392_Restore.ipsw \
    out/ipsw
```

The script reads `BuildManifest.plist`, finds the `OS`, `SystemOS`, and `AppOS` components across the build identities, and extracts the corresponding images.

It also checks the `Cryptex1,` component names when necessary.

Expected output:

```text
out/ipsw/
├── BuildManifest.plist
├── OS.dmg
├── SystemOS.dmg
└── AppOS.dmg
```

The output directory is created automatically. Existing DMG files are skipped rather than overwritten, so use a clean output directory when extracting a new IPSW.

## 5. Build the iOS root filesystem

ANGELICAN uses one case-sensitive, non-journaled HFS+ volume containing the iOS OS filesystem and both cryptexes.

Build it using `tools/mkiosroot.sh`:

```bash
mkdir -p out

tools/mkiosroot.sh \
    out/ipsw/OS.dmg \
    out/ipsw/SystemOS.dmg \
    out/ipsw/AppOS.dmg \
    out/iosroot.img \
    16G
```

The final argument is the output volume size. The default is `16G`.

The script uses `apfs-fuse` to access the IPSW images and copies their contents into the HFS+ volume while preserving owners, permissions, symlinks, and hard links.

The resulting filesystem contains:

- The OS root filesystem.
- The SystemOS cryptex under `/private/preboot/Cryptexes/OS`.
- The AppOS cryptex under `/private/preboot/Cryptexes/App`.
- The shared dyld cache hard links required for `ignition_level=1`.
- Root-level hard links for cryptex files that dyld needs at ignition level 1.
- The system keybag at `/private/var/keybags/systembag.kb`.
- The log directories and markers expected by the iOS userland.

The keybag is prepared for the ANGELICAN no-effaceable-storage configuration.

The filesystem is deliberately **non-journaled HFS+**. The ANGELICAN XNU patches provide the root read/write behavior needed by this setup.

The output is a raw image:

```text
out/iosroot.img
```

To convert it to Android sparse format:

```bash
img2simg out/iosroot.img out/iosroot.simg
```

Use the raw image when writing directly to an SD-card block device.

**Important:** Writing the root image to the internal `userdata` partition destroys its existing contents. Back up anything important first.

## 6. Select the root device

Two root-device implementations are available.

### Internal eMMC

The eMMC driver creates the `emmcroot0` block device and selects a GPT partition named `userdata` by default.

The root arguments are:

```text
rd=emmcroot0 emmcroot=userdata
```

The `emmcroot` argument can be changed to select a differently named GPT partition.

The root image must be written to the selected eMMC partition. Do not write it to the Android boot partition.

### SD card

The SD-card driver creates the `sdroot0` block device and selects a GPT partition named `iosroot` by default.

The root arguments are:

```text
rd=sdroot0 sdroot=iosroot
```

Prepare a GPT partition named exactly `iosroot`, large enough for the root image. Write the raw `out/iosroot.img` image to that partition, not to the entire card.

For example, after verifying the target partition:

```bash
sudo dd \
    if=out/iosroot.img \
    of=/dev/SD_CARD_PARTITION \
    bs=4M \
    conv=fsync \
    status=progress
```

Replace `/dev/SD_CARD_PARTITION` with the actual SD-card partition device. Verify it carefully before writing.

The eMMC and SD-card root arguments are alternatives. Use the pair matching the location of your root filesystem.

## 7. Generate the ANGELICAN Apple Device Tree

Generate the ADT from the stock Android DTB:

```bash
mkdir -p out

python3 tools/mkadt.py \
    unpacked/dtb \
    out/angelican.adt
```

**Do not pass custom RAM base or RAM size overrides.** The ADT generator should extract the memory information from the stock DTB. The runtime memory configuration used by the kernel is a separate matter; it should not be forced into the generated ADT by adding `--ram-base` or `--ram-size`.

Other optional generator arguments include:

| Argument | Purpose |
|---|---|
| `--panic-log-size` | Configure panic-log memory size |
| `--soc-base` | Set the SoC base |
| `--fb-base` | Set framebuffer physical base |
| `--fb-size` | Set framebuffer size |
| `--fb-width` | Set framebuffer width |
| `--fb-height` | Set framebuffer height |
| `--fb-stride` | Set framebuffer stride |
| `--display-scale` | Set display scale |
| `--ecid` | Set ECID |
| `--chip-id` | Set chip ID |
| `--dump` | Dump ADT information |

The generator extracts hardware information from the stock DTB and builds the ANGELICAN Apple Device Tree. It also adds ANGELICAN device nodes and metadata.

If `research/ipsw-x/d22ap.adt` exists locally, the generator can reuse the iPhone X D22AP `/product` node as userland compatibility metadata.

## 8. Build the ANGELXNU payload

`tools/mkpayload.py` packages:

- The XNU Mach-O kernel.
- The Apple Device Tree.
- The XNU boot command line.
- Optional Android kernel and ramdisk data for the boot menu.

ANGELICAN uses **4 KiB pages**.

Set the kernel path to the actual downloaded kernel:

```bash
KERNEL="xnu/out/ACTUAL_KERNEL_FILENAME"
```

Build the payload for the internal eMMC root:

```bash
python3 tools/mkpayload.py \
    "$KERNEL" \
    out/angelican.adt \
    out/angelican.payload \
    --page-size 0x1000 \
    --cmdline 'serial=1 debug=0xc keepsyms=1 cpus=4 rd=emmcroot0 emmcroot=userdata rootrw=1 launchd_unsecure_cache=1 unentitled_ios_sim_launch=1 ignition_level=1 -enable_kprintf_spam wdt=-1 wdt_test=no_user_checkin angelicankpd=1 angelicanfb_noconsole=1'
```

### Exact ANGELICAN boot arguments

The command line above is the project's established ANGELICAN configuration:

```text
serial=1 debug=0xc keepsyms=1 cpus=4 rd=emmcroot0 emmcroot=userdata rootrw=1 launchd_unsecure_cache=1 unentitled_ios_sim_launch=1 ignition_level=1 -enable_kprintf_spam wdt=-1 wdt_test=no_user_checkin angelicankpd=1 angelicanfb_noconsole=1
```

Do not replace it with a shortened generic command line.

| Argument | Value | Description |
|---|---|---|
| `serial` | `1` | Enables serial console output. |
| `debug` | `0xc` | Sets XNU kernel debug flags. |
| `keepsyms` | `1` | Preserves kernel symbols for readable panic logs and backtraces. |
| `cpus` | `4` | Limits XNU to four logical CPUs. |
| `rd` | `emmcroot0` | Specifies the root device. |
| `emmcroot` | `userdata` | Selects the `userdata` eMMC partition as the root filesystem source. |
| `rootrw` | `1` | Enables read-write root filesystem mounting. |
| `launchd_unsecure_cache` | `1` | Allows launchd to use an untrusted/custom system cache. |
| `unentitled_ios_sim_launch` | `1` | Relaxes entitlement restrictions for iOS Simulator-related process launching. |
| `ignition_level` | `1` | Sets the system ignition/initialization level. |
| `-enable_kprintf_spam` | Flag | Enables verbose kernel `kprintf` output. |
| `wdt` | `-1` | Disables the watchdog timeout. |
| `wdt_test` | `no_user_checkin` | Selects the watchdog test mode that does not require user-space check-ins. |
| `angelicankpd` | `1` | Enables the ANGELICAN kernel power/display functionality. |
| `angelicanfb_noconsole` | `1` | Prevents the framebuffer console from overwriting the display. |
| `angelicanfb_cpucopy` | `1` | Uses CPU-based framebuffer copying. |

For an SD-card root, change only the root-device pair:

```text
rd=sdroot0 sdroot=iosroot
```

Keep the other arguments intact.

### Optional Android kernel and ramdisk: `--android`

The `--android` option embeds Android boot data into the ANGELXNU payload.

This is used when building a payload for the shim's boot menu, allowing it to offer an Android/Linux boot entry alongside iOS.

The option expects an **unpacked Android boot-image directory**, not the original `boot.img` file.

The directory should contain:

- `kernel` or `Image` — the Android kernel image (gzip-compressed in the stock boot-image workflow).
- `ramdisk`, `ramdisk.cpio`, or `ramdisk.img` — the Android ramdisk.

For example, if the stock boot image was unpacked into `unpacked/`:

```bash
python3 tools/mkpayload.py \
    "$KERNEL" \
    out/angelican.adt \
    out/angelican.payload \
    --android unpacked \
    --page-size 0x1000 \
    --cmdline 'serial=1 debug=0xc keepsyms=1 cpus=4 rd=emmcroot0 emmcroot=userdata rootrw=1 launchd_unsecure_cache=1 unentitled_ios_sim_launch=1 ignition_level=1 -enable_kprintf_spam wdt=-1 wdt_test=no_user_checkin angelicankpd=1 angelicanfb_noconsole=1 angelicanfb_cpucopy=1'
```

The Android boot data is included in the payload alongside XNU and the ADT. The shim can then use that embedded data for its Android/Linux boot path.

Without `--android`, the payload does not contain Android boot data, so the boot menu does not offer Android/Linux.

## 9. Build the boot shim

The shim is built using the AArch64 cross-compiler and Android boot-image tools.

The build script expects the stock DTB at `../unpacked/dtb` relative to the `shim/` directory.

Build with the payload:

```bash
./shim/build.sh out/angelican.payload
```

The script produces:

```text
shim/out/shim-boot.img
```

The build uses:

- `aarch64-linux-gnu-gcc` by default.
- `objcopy`, `nm`, and `readelf`.
- `mkbootimg`.
- `gzip`.
- `cpio`.

The boot image uses the Redmi 9C stock boot-image parameters, including the 2048-byte page size and header version 2.

### Optional boot menu: `--bootmenu`

Enable the interactive boot menu:

```bash
./shim/build.sh --bootmenu out/angelican.payload
```

This compiles the shim with `BOOTMENU` enabled.

The menu can show:

- **Android/Linux** — only when the payload contains embedded Android boot data.
- **iOS** — when a payload is present.
- **Restart**
- **Fastboot**
- **Power off**

If no payload is supplied, the iOS and Android/Linux entries are not available.

Controls:

| Button | Action |
|---|---|
| Volume Up | Move selection up |
| Volume Down | Move selection down |
| Power | Select the highlighted entry |

The menu starts with the first available entry selected and has an 8-second autoboot countdown. Pressing either volume button to navigate cancels the countdown.

The menu services the watchdog while it is active.

### Optional debug input pauses: `--inputwait`

Enable the input-wait debug pauses:

```bash
./shim/build.sh --inputwait out/angelican.payload
```

This compiles the shim with `INPUTWAIT` enabled.

There are two pauses in the EL1 boot path:

1. Immediately after entering EL1, before the rest of early EL1 initialization and watchdog initialization.
2. After watchdog initialization and the boot-information dump, immediately before `loader_xnu_boot`.

At each pause:

| Button | Action |
|---|---|
| Volume Up | Trigger a software reset |
| Volume Down | Resume execution |

The shim continues servicing the watchdog while waiting for input.

This is useful for stopping at early boot checkpoints when debugging the EL1 transition and XNU handoff.

### Enable both options

The two build options can be combined:

```bash
./shim/build.sh \
    --bootmenu \
    --inputwait \
    out/angelican.payload
```

`--bootmenu` and `--inputwait` are independent compile-time options. Neither changes the XNU boot arguments stored in the payload.

## 10. Boot the device

Reboot the Redmi 9C NFC into Fastboot mode.

Check that the device is detected:

```bash
fastboot devices
```

Temporarily boot the shim:

```bash
fastboot boot shim/out/shim-boot.img
```

This boots the image without permanently replacing the Android boot partition.

If the boot menu is enabled, select iOS. Otherwise, the shim follows the normal XNU boot path.

XNU then initializes the ANGELICAN platform, finds the selected root device, mounts the HFS+ root filesystem, and proceeds with iOS startup.

## Root filesystem and XNU patches

The ANGELICAN-specific XNU patch series is in:

```text
xnu/patches/
```

The root-device and root-filesystem patches include:

| Patch | Function |
|---|---|
| `0032-angelican-emmc-root.patch` | Internal eMMC root device |
| `0033-angelican-sdcard-root.patch` | SD-card root device |
| `0034-angelican-unsealed-root-volume.patch` | Unsealed root-volume support |
| `0035-angelican-read-write-root.patch` | Read/write root support |

The root filesystem is a single non-journaled HFS+ volume. It contains the OS filesystem and the SystemOS and AppOS cryptex contents.

The `rootrw=1` boot argument is part of the ANGELICAN read/write root configuration. Do not assume the standard sealed iOS APFS volume layout is being used.

## Hardware bring-up notes

### CPU and memory

The device uses a dual-cluster Cortex-A53 configuration. The project currently runs with four working cores; enabling more currently causes a panic.

The XNU build is configured for Cortex-A53 and ordinary ARM64 rather than arm64e. The platform uses 4 KiB pages.

### Display

The bootloader framebuffer is located at:

```text
PA:       0x7EC50000
Visible:  720 × 1600
Stride:   2944 bytes
Format:   32-bit ARGB/BGRA
```

The physical panel is driven through the MediaTek DSI controller at `0x14014000`.

The current implementation supports framebuffer output and display power requests. Full hardware-accelerated display composition is not implemented.

### Touch

Touch input works with the Dijing NT36525B panel variant. The firmware for it is uploaded while XNU boots.

### eMMC and SD

The native eMMC controller is MSDC0 at `0x11230000`. The driver exposes `emmcroot0` and supports read/write operations, although performance remains slow.

The SD controller is at `0x11240000` and exposes `sdroot0`.

## Development priorities

1. Finish the MT6765 Gen4m Wi-Fi receive path.
2. Bring up the PowerVR GE8320 GPU.
3. Improve eMMC read/write performance.
4. Complete the display and graphics stack.
5. Continue implementing missing platform drivers and hardware support.

## Credits and licensing

This project builds on Apple's open-source XNU sources, the `blacktop/darwin-xnu-build` project, MediaTek and Xiaomi kernel sources, and the wider hardware reverse-engineering community.
Majority of patches were taken and modified from `dipa-studio/ios-sweet` repo.

iOS, its userland, and proprietary Apple components are Apple's intellectual property. This repository does not distribute Apple's iOS IPSW or proprietary system images.