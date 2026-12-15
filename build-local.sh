#!/bin/bash
# ============================================================================
# build-local.sh - Build the MIKASA kernel (Itel S23+ / S681LN, UMS9230) locally.
#
# What it does, in order:
#   1. Installs the build packages your distro needs (apt/dnf/pacman),
#      skipping anything already present.
#   2. Downloads the reference toolchain (Android clang-r416183b, the same
#      one CI uses) into .toolchain/ if there is no suitable clang yet.
#   3. Initialises the KernelSU-Next + nomount git submodules.
#   4. Runs s681ln_defconfig, then builds Image + dtbs + modules.
#   5. Packages MIKASA-Ums9230-S681LN-Kernel-<kernelrelease>-flashable.zip
#      (AnyKernel3 zip: boot Image + dtbo + vendor_dlkm modules).
#
# Usage:
#   ./build-local.sh                  full build (Image + dtbs + modules + zip)
#   ./build-local.sh -j8              build with 8 jobs (default: nproc)
#   ./build-local.sh --no-zip         skip the flashable zip packaging
#   ./build-local.sh --image-only     only build the kernel Image
#   ./build-local.sh --modules-only   only build the modules
#   ./build-local.sh --clean          make clean in out/ before building
#   ./build-local.sh --skip-install   don't touch packages (deps already ok)
#   ./build-local.sh --dry-run        print what would run, change nothing
#   ./build-local.sh --help
#
# Environment overrides:
#   DEFCONFIG   defconfig name        (default: s681ln_defconfig)
#   OUTDIR      output directory      (default: out)
#   CLANG_DIR   existing clang dir    (default: .toolchain/clang-r416183b,
#               downloaded if missing; a clang 12 already in PATH is used)
#   JOBS        parallel jobs         (default: $(nproc))
#
# Notes:
#   - You need ~15 GB free disk and ~8 GB RAM for a full build.
#   - sudo is only used for the package install step.
# ============================================================================
set -euo pipefail

cd "$(dirname "$0")"

DEFCONFIG="${DEFCONFIG:-s681ln_defconfig}"
OUTDIR="${OUTDIR:-out}"
CLANG_DIR="${CLANG_DIR:-$PWD/.toolchain/clang-r416183b}"
JOBS="${JOBS:-$(nproc 2>/dev/null || echo 4)}"
CLANG_TARBALL_URL="https://codeload.github.com/LineageOS/android_prebuilts_clang_kernel_linux-x86_clang-r416183b/tar.gz/refs/heads/lineage-20.0"

DO_INSTALL=1
DO_CLEAN=0
DO_ZIP=1
DRY_RUN=0
TARGETS="Image dtbs modules"

log()  { printf '\033[1;34m==>\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33mPeringatan:\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31mError:\033[0m %s\n' "$*" >&2; exit 1; }
run() {
  if [ "$DRY_RUN" = 1 ]; then
    printf '[dry-run] %s\n' "$*"
  else
    printf '\033[0;36m+ %s\033[0m\n' "$*"
    "$@"
  fi
}

usage() {
  sed -n '2,45p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
  case "$1" in
    -j) JOBS="${2:?missing value for -j}"; shift 2 ;;
    -j*) JOBS="${1#-j}"; shift ;;
    --jobs) JOBS="${2:?missing value for --jobs}"; shift 2 ;;
    --jobs=*) JOBS="${1#--jobs=}"; shift ;;
    --clean) DO_CLEAN=1; shift ;;
    --no-zip) DO_ZIP=0; shift ;;
    --image-only) TARGETS="Image"; DO_ZIP=0; shift ;;
    --modules-only) TARGETS="modules"; DO_ZIP=0; shift ;;
    --skip-install|--no-install) DO_INSTALL=0; shift ;;
    --dry-run) DRY_RUN=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "unknown option: $1 (try --help)" >&2; exit 2 ;;
  esac
done

MAKE_ARGS="LLVM=1 LLVM_IAS=1 ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- O=$OUTDIR"
# BSP_BUILD_* switches the sprd Makefile to the qogirl6 dtbo set (which
# includes ums9230-s681ln-overlay.dtbo), same as CI.
BSP_ARGS="BSP_BUILD_FAMILY=qogirl6 BSP_BUILD_DT_OVERLAY=y BSP_BUILD_ANDROID_OS=y"

# ----------------------------------------------------------------------------
# 1. Packages
# ----------------------------------------------------------------------------
# host tools   : compiler drivers, kconfig, initramfs, pahole (BTF), depmod
# libc6-dev-arm64-cross : UAPI header self-test needs aarch64 glibc headers
# zip/python3  : flashable zip packaging (.github/scripts/make-flashable.sh)
APT_PKGS="flex bison bc cpio libssl-dev xz-utils dwarves libc6-dev-arm64-cross kmod zip python3 git curl ca-certificates"
DNF_PKGS="flex bison bc cpio openssl-devel xz dwarves glibc-devel kmod zip python3 git curl ca-certificates tar gzip"
PAC_PKGS="flex bison bc cpio openssl xz dwarves python git curl ca-certificates tar gzip kmod zip"

SUDO=""
if [ "$DO_INSTALL" = 1 ] && [ "$(id -u)" != 0 ]; then
  command -v sudo >/dev/null && SUDO=sudo || warn "no sudo found; package install may fail"
fi

install_packages() {
  [ "$DO_INSTALL" = 1 ] || { log "Skipping package install (--skip-install)"; return; }
  if command -v apt-get >/dev/null; then
    log "Installing packages with apt: $APT_PKGS"
    run $SUDO apt-get update -qq
    run $SUDO apt-get install -y $APT_PKGS
  elif command -v dnf >/dev/null; then
    log "Installing packages with dnf: $DNF_PKGS"
    run $SUDO dnf install -y $DNF_PKGS
  elif command -v pacman >/dev/null; then
    log "Installing packages with pacman: $PAC_PKGS"
    run $SUDO pacman -S --needed --noconfirm $PAC_PKGS
  else
    warn "no supported package manager (apt/dnf/pacman) found, skipping install"
    warn "required packages (Debian/Ubuntu names): $APT_PKGS"
  fi
}

check_tools() {
  local missing="" t
  for t in flex bison bc cpio python3 zip modinfo; do
    command -v "$t" >/dev/null || missing="$missing $t"
  done
  [ -z "$missing" ] || warn "these tools are still missing:$missing (installing packages should provide them)"
}

# ----------------------------------------------------------------------------
# 2. Toolchain (clang-r416183b)
# ----------------------------------------------------------------------------
setup_toolchain() {
  if [ -x "$CLANG_DIR/bin/clang" ]; then
    log "Using existing toolchain: $CLANG_DIR"
  elif command -v clang >/dev/null && clang --version 2>/dev/null | grep -q "clang version 12\."; then
    CLANG_DIR="$(dirname "$(dirname "$(command -v clang)")")"
    log "Using clang 12 from PATH: $CLANG_DIR"
    return
  else
    log "Downloading clang-r416183b toolchain ..."
    run mkdir -p "$CLANG_DIR"
    if [ "$DRY_RUN" = 1 ]; then
      printf '[dry-run] curl -sSL %s | tar xz -C %s --strip-components=1\n' "$CLANG_TARBALL_URL" "$CLANG_DIR"
    else
      curl -sSL -o /tmp/clang-r416183b.tar.gz "$CLANG_TARBALL_URL"
      tar xzf /tmp/clang-r416183b.tar.gz -C "$CLANG_DIR" --strip-components=1
      rm -f /tmp/clang-r416183b.tar.gz
    fi
  fi
  export PATH="$CLANG_DIR/bin:$PATH"
  run clang --version
}

# ----------------------------------------------------------------------------
# 3. Submodules (KernelSU-Next kernel driver + nomount)
# ----------------------------------------------------------------------------
setup_submodules() {
  [ -d .git ] || { warn "no .git here, skipping submodule init"; return; }
  log "Initialising git submodules ..."
  run git submodule update --init --recursive
  if [ -d KernelSU-Next/.git ] && git -C KernelSU-Next rev-parse --is-shallow-repository 2>/dev/null | grep -q true; then
    log "Expanding KernelSU-Next history/tags (needed for its version string) ..."
    run git -C KernelSU-Next fetch --unshallow --tags
  fi
}

# ----------------------------------------------------------------------------
# 4. Build
# ----------------------------------------------------------------------------
build() {
  run make $MAKE_ARGS $DEFCONFIG
  local kver
  kver=$(make --no-print-directory $MAKE_ARGS -s kernelrelease 2>/dev/null || echo "?")
  log "kernelrelease: $kver"

  if [ "$DO_CLEAN" = 1 ]; then
    log "Cleaning $OUTDIR ..."
    run make $MAKE_ARGS clean
  fi

  log "Building ($TARGETS) with $JOBS jobs ..."
  # shellcheck disable=SC2086
  run make $MAKE_ARGS $BSP_ARGS -j"$JOBS" $TARGETS

  log "Outputs:"
  ls -lh "$OUTDIR/arch/arm64/boot/Image" 2>/dev/null || true
  ls -lh "$OUTDIR/arch/arm64/boot/dts/sprd/ums9230-s681ln-overlay.dtbo" 2>/dev/null || true
}

# ----------------------------------------------------------------------------
# 5. Flashable zip
# ----------------------------------------------------------------------------
package_zip() {
  [ "$DO_ZIP" = 1 ] || { log "Skipping flashable zip packaging (--no-zip)"; return; }
  local kver
  kver=$(make --no-print-directory $MAKE_ARGS -s kernelrelease)
  log "Packaging flashable zip for $kver ..."
  run bash .github/scripts/make-flashable.sh "$kver" "$OUTDIR"
  local zipname="MIKASA-Ums9230-S681LN-Kernel-$(printf '%s' "$kver" | tr '/' '-')-flashable.zip"
  if [ "$DRY_RUN" = 0 ] && [ -f "$zipname" ]; then
    log "Flashable zip ready: $zipname"
    if command -v sha256sum >/dev/null; then sha256sum "$zipname"; fi
  fi
}

main() {
  log "MIKASA kernel local build: defconfig=$DEFCONFIG out=$OUTDIR jobs=$JOBS targets=$TARGETS"
  install_packages
  check_tools
  setup_toolchain
  setup_submodules
  build
  package_zip
  log "Done. Flash the zip with TWRP/recovery, or use the files in $OUTDIR/arch/arm64/boot/."
}

main "$@"
