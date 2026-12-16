#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build the mainline kernel for the itel S23+ (S681LN).
#
# Uses the full machine by default: one job per CPU and ccache with a
# per-project base_dir so cache hits survive tree moves. It builds with the
# cross GCC toolchain because this kernel requires Clang 17.0.1 or newer.
# Set JOBS or CCACHE_DIR to override.
#
# Usage:
#   $0 defconfig
#   $0 Image
#   $0 dtbs
#   $0 modules
#   $0 kernelrelease
#   $0 all
#   $0 clean

set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${OUT:-"$ROOT/out-s681ln"}
JOBS=${JOBS:-$(nproc)}
CROSS=${CROSS:-aarch64-linux-gnu-}
CCACHE_DIR=${CCACHE_DIR:-"$OUT/ccache"}
CCACHE_MAXSIZE=${CCACHE_MAXSIZE:-16G}

mkdir -p "$OUT" "$CCACHE_DIR"
ccache -M "$CCACHE_MAXSIZE" >/dev/null

export CCACHE_DIR
export CCACHE_BASEDIR="$ROOT"
export CCACHE_COMPILERCHECK=content
export CCACHE_NOHASHDIR=1
export CCACHE_MAXSIZE

QUIET=0

case "${1:-}" in
	defconfig)
		set -- s681ln_defconfig
		;;
	kernelrelease)
		set -- kernelrelease
		QUIET=1
		;;
	all)
		set -- Image dtbs modules
		;;
	clean)
		set -- clean
		;;
	"")
		echo "usage: $0 {defconfig|Image|dtbs|modules|kernelrelease|all|clean}" >&2
		exit 2
		;;
esac

if [ "$QUIET" -eq 0 ]; then
	echo "out:   $OUT"
	echo "jobs:  $JOBS"
	echo "cache: $CCACHE_DIR ($(ccache -s 2>/dev/null | sed -n 's/^cache size  *//p' | head -1))"
fi
cd "$ROOT"
make -s O="$OUT" ARCH=arm64 CROSS_COMPILE="$CROSS" \
	CC="ccache ${CROSS}gcc" HOSTCC="ccache gcc" -j"$JOBS" "$@"
