#!/bin/bash
# Package the built kernel as an AnyKernel3 flashable zip.
#
# Usage: make-flashable.sh <kernelrelease> [outdir]
#   <kernelrelease>  output of `make kernelrelease` (used for the zip
#                    file name, with '/' replaced by '-')
#   [outdir]         kernel O= directory (default: out)
#
# Produces: MIKASA-Ums9230-S681LN-Kernel-<kernelrelease>-flashable.zip in the
# current directory, containing only:
#   Image            kernel image (AnyKernel replaces the one in boot.img)
#   banner           ASCII art (anykernel3/banner.txt) + build info, shown
#                    by AnyKernel3 at the start of flashing in TWRP
#   anykernel.sh, META-INF/, tools/   (AnyKernel3 template)
#
# The zip intentionally flashes ONLY the kernel Image into the boot
# partition: no .ko modules are shipped or installed into vendor_dlkm,
# and the dtbo partition is not touched. Load modules manually with
# adb/insmod if needed (they are still built and uploaded as the
# kernel-modules artifact).
set -eu

KVER_RAW="${1:?usage: make-flashable.sh <kernelrelease> [outdir]}"
OUTDIR="${2:-out}"
KVER_ZIP="$(printf '%s' "$KVER_RAW" | tr '/' '-')"
ZIP_NAME="MIKASA-Ums9230-S681LN-Kernel-${KVER_ZIP}-flashable.zip"
STAGING="flashable-staging"

IMAGE="$OUTDIR/arch/arm64/boot/Image"
[ -f "$IMAGE" ] || { echo "error: $IMAGE not found" >&2; exit 1; }
command -v zip >/dev/null || { echo "error: zip not found" >&2; exit 1; }

rm -rf "$STAGING"
mkdir -p "$STAGING"
cp -a anykernel3/. "$STAGING/"
# The template ships an empty modules/ placeholder dir; the zip is
# Image-only now, so drop it (and the placeholder dirs) from staging.
rm -rf "$STAGING/modules"
cp "$IMAGE" "$STAGING/Image"

# Banner shown by AnyKernel3 at the start of flashing in TWRP: the ASCII
# art from anykernel3/banner.txt plus the build info below it.
{
  cat anykernel3/banner.txt
  echo
  cat <<EOF
MIKASA kernel $KVER_RAW (Itel S23+ / S681LN, UMS9230)
Flashes: boot (kernel Image) only - modules and dtbo are not touched.
Back up your stock boot first. Recovery (TWRP) recommended.
EOF
} > "$STAGING/banner"

rm -f "$ZIP_NAME"
(cd "$STAGING" && zip -q -r "../$ZIP_NAME" .)
echo "created $ZIP_NAME (kernel Image only)"
ls -lh "$ZIP_NAME"
