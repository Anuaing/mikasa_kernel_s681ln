# Mainline Linux bring-up: itel S23+ (S681LN)

This branch carries an early mainline-oriented bring-up of the itel S23+
(S681LN). It is deliberately separate from `mikasa`, which remains the working
downstream 5.4.302 Android kernel with its AnyKernel3 and CI pipeline.

Work is currently build-only. No device, serial console, rooted system, or
stock dumps were available, so nothing here is claimed as boot-tested.

## Decisions

- Deliver the port on a new `mainline` branch; do not rewrite `mikasa`.
- Use offline verification only: defconfig, DTS, Image, and modules.
- Base the tree on the existing same-SoC mainline fork instead of starting
  from an upstream tree with no UMS9230 support.
- Use the cross GCC toolchain with ccache. This kernel requires Clang 17.0.1
  or newer, which is not available in the build environment.
- Treat the downstream `mikasa` device tree as the evidence for this exact
  board. Values taken from it are marked `[vendor]` in the board DTS. Values
  inferred from the closest working mainline board are marked `[ref]`.

## Source baseline

| Source | Pinned commit | Use |
| --- | --- | --- |
| `nopvi/mikasa_kernel_s681ln` branch `mikasa` | `e8b8458f076ff4825d2bdcc8519e94852d2592c7` | Stock vendor evidence for S681LN |
| `Logisite/linux-ums9230-kl4-mainline` branch `kl4-bringup` | `473a5abea815007eef4a783f001b18459921fee3` | Mainline kernel base, `ums9230.dtsi`, `sc2730.dtsi`, defconfig |
| `Logisite/kl4-bringup` | `a768873b5ce3a9658135c5bd92b73e83fb4ba257` | Same-SoC bring-up sequence and boot notes |
| `nopvi/pmOS`, `nopvi/Droidian`, `nopvi/drodians681LN` | local working copies | Device ownership, firmware and adaptation cross-checks |

The base already contains working UMS9230 board files for KL4, Realme C71,
Teclast Z3D1, and Reeder S19 Max Pro S. S681LN is added as one more board in
that family.

## Hardware inventory and reuse status

| Area | S681LN evidence | Mainline state in this tree | Status / next step |
| --- | --- | --- | --- |
| SoC | Unisoc UMS9230 / Tiger T616, `sprd,ums9230` | `ums9230.dtsi`, clocks, pinctrl, interrupt controller | Reused from same-SoC fork |
| RAM | Retail variants with 4 GB and 8 GB RAM | Board DTS starts at the 4 GB base variant | Confirm `ro.boot.ddr_size` or firmware memory node on device |
| Storage | eMMC on `sdio3`, 8-bit, non-removable | `CONFIG_MMC_SDHCI_SPRD`, `&sdio3` enabled | Build-verified; runtime untested |
| Display | NT37705 TM 6.78 inch AMOLED, 1080x2400, 4 lanes | No NT37705 panel driver; simple framebuffer from firmware is enabled | First-light path only; native takeover needs a panel driver |
| Touch | FocalTech FT3681 at i2c0 `0x38`; reset `ap_gpio 145`, IRQ `eic_async 16`, AVDD `ap_gpio 112`, 1080x2400 | No matching mainline FT3681 driver | Touch node intentionally omitted; do not map it to a different FocalTech compatible |
| Charging | SGM41516 at i2c5 `0x6b`, ETA6937 at i2c5 `0x6a`, up to 18 W | Base fork adds bq256xx/SC76930 for another board, but neither S681LN charger has a mainline driver | Nodes intentionally omitted; SC2730 fuel gauge still reports capacity |
| Battery | 5000 mAh, 4.4 V charge limit, 200 mA termination, 3.45 V minimum | `simple-battery` and `sc2730_fgu` enabled | Build-verified; calibration needs device data |
| PMIC | SC2730 with EIC, regulators, fuel gauge, Type-C PD | `sc2730.dtsi` reused from same-SoC fork | Build-verified |
| Keys | Power `pmic_eic 1` active low, volume up `pmic_eic 4` active high, volume down `ap_gpio 124` active low | `gpio-keys` enabled | Build-verified |
| USB | USB-C with SC2730 PD, `hsphy`, dual data/power role | `&usb`, `&hsphy`, `&pmic_typec_pd` enabled | Build-verified; role switching untested |
| Wireless | Vendor WCN firmware and calibration | `ums9230.dtsi` already declares the split WCN reserved regions; firmware/calibration not present | Deferred until runtime WLAN bring-up |
| Audio, camera, sensors | Vendor-only drivers and HAL data | Unconfigured in this board DTS | Deferred; no fake nodes added |
| Debug | Stock `console=ttyS1,115200n8` in board config | `stdout-path` set to `serial1`; ramoops declared | Build-verified; serial capture untested |

Reserved memory from the stock overlay:

- `wcn_reserved`, 8 MiB at `0x87000000`. `ums9230.dtsi` already splits this
  range into btwf, smem, wifi-dma, gnss, and sync regions, so the board DTS
  does not add a second node.
- `logobuffer@9e000000`, 0x00ab0000 bytes. The mainline board uses the same
  base with a 1080x2400x4 simple-framebuffer size.
- `ramoops@fff80000`, 256 KiB, following the KL4 bring-up layout.

Temporary keep-alive boot arguments in the board DTS are for the first RAM
boot only: `maxcpus=1`, `clk_ignore_unused`, `pd_ignore_unused`, and
`regulator_ignore_unused`. Remove them one at a time once the serial log and
clock/power dependencies are captured on hardware.

## Build

The build helper uses every available CPU through `nproc`, keeps output in
`out-s681ln`, and uses a 16 GiB ccache with a stable base directory.

```sh
scripts/build-s681ln.sh defconfig
scripts/build-s681ln.sh kernelrelease
scripts/build-s681ln.sh dtbs
scripts/build-s681ln.sh all
```

Set `JOBS`, `OUT`, `CROSS`, `CCACHE_DIR`, or `CCACHE_MAXSIZE` in the
environment when a different build layout is needed.

## CI

`.github/workflows/mainline.yml` builds on pushes and pull requests targeting
`mainline`, and can also be started manually. It installs the cross GCC
toolchain, restores ccache, runs the same build helper with `-j$(nproc)`, and
uploads a checksummed archive containing:

- `Image`
- `ums9230-s681ln.dtb`
- all loadable modules

The downstream SourceForge flashable-zip upload is intentionally not part of
this branch.

## Verification performed

- `s681ln_defconfig` generates cleanly with the cross GCC toolchain.
- `scripts/build-s681ln.sh all` completed with `-j$(nproc)` (24 jobs) and
  ccache enabled. It produced `Image`, all SPRD DTBs including
  `ums9230-s681ln.dtb`, and loadable modules.
- A final `dtbs` rebuild is clean. `ums9230-s681ln.dtb` emits exactly the same
  dtc warnings as `ums9230-kl4.dtb`, all inherited from the shared
  `ums9230.dtsi`.
- The full build reported one non-fatal unused-function warning in the base
  fork's `omnivision_tcm_touch.c`; it does not affect the S681LN board file.
- `checkpatch.pl` reports 0 errors and only the generic new-file MAINTAINERS
  notice.
- No boot, display, touch, charging, or wireless testing has been performed.

## Required before on-device use

1. Back up the stock boot, vendor_boot, dtbo, vbmeta, and GPT as appropriate
   for the active slot, and verify hashes on the host.
2. Capture the stock runtime FDT from `/sys/firmware/fdt` and the real DDR
   size; update the `memory@80000000` node.
3. Confirm the bootloader image format, cmdline source, and forced DTBO
   overlay behavior.
4. Build an initramfs with a timed return path and serial/network shell before
   touching storage.
5. Bring up display and input with a real serial log, then remove the
   temporary keep-alive boot arguments one at a time.
6. Add the NT37705 panel, FT3681 touch, and charger drivers only after their
   bus behavior and power sequences are captured from the stock system.
