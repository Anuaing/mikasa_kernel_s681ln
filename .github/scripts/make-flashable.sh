#!/bin/bash
# Package the built kernel as an AnyKernel3 flashable zip.
#
# Usage: make-flashable.sh <kernelrelease> [outdir]
#   <kernelrelease>  output of `make kernelrelease` (used for depmod and
#                    for the zip file name, with '/' replaced by '-')
#   [outdir]         kernel O= directory (default: out)
#
# Produces: MIKASA-Ums9230-S681LN-Kernel-<kernelrelease>-flashable.zip in the
# current directory, containing:
#   Image            kernel image (AnyKernel replaces the one in boot.img)
#   dtbo.img         ums9230-s681ln-overlay.dtbo packed with mkdtboimg.py
#                    (page size 2048, matching the stock dtbo partition);
#                    AnyKernel3's write_boot flashes it to the dtbo partition
#   modules/*.ko     every in-tree module built for this kernel (flat)
#   modules/modules.dep.append / modules.alias.append /
#   modules/modules.softdeps.append
#                    generated from modinfo for those modules (depmod
#                    aborts on the charger-manager <-> fuel-gauge cycle),
#                    with a sentinel comment so anykernel.sh appends
#                    them only once
#   modules/modules.load.append
#                    module names to append to vendor_dlkm modules.load
set -eu

KVER_RAW="${1:?usage: make-flashable.sh <kernelrelease> [outdir]}"
OUTDIR="${2:-out}"
KVER_ZIP="$(printf '%s' "$KVER_RAW" | tr '/' '-')"
ZIP_NAME="MIKASA-Ums9230-S681LN-Kernel-${KVER_ZIP}-flashable.zip"
STAGING="flashable-staging"
SENTINEL="# ums9230-s681ln-modules"

IMAGE="$OUTDIR/arch/arm64/boot/Image"
DTBO="$OUTDIR/arch/arm64/boot/dts/sprd/ums9230-s681ln-overlay.dtbo"
[ -f "$IMAGE" ] || { echo "error: $IMAGE not found" >&2; exit 1; }
[ -f "$DTBO" ] || { echo "error: $DTBO not found" >&2; exit 1; }
command -v modinfo >/dev/null || { echo "error: modinfo (kmod) not found" >&2; exit 1; }
command -v zip >/dev/null || { echo "error: zip not found" >&2; exit 1; }

rm -rf "$STAGING"
mkdir -p "$STAGING/modules"
cp -a anykernel3/. "$STAGING/"
cp "$IMAGE" "$STAGING/Image"

# Pack the single S681LN overlay into a dtbo partition image.
python3 tools/mkdtboimg.py create --page_size=2048 "$STAGING/dtbo.img" "$DTBO"

# Flatten all built modules.
find -L "$OUTDIR" -name '*.ko' -print0 |
while IFS= read -r -d '' ko; do
  base="$(basename "$ko")"
  if [ -e "$STAGING/modules/$base" ]; then
    echo "warning: duplicate module name $base, keeping first copy" >&2
  else
    cp "$ko" "$STAGING/modules/$base"
  fi
done
MODCOUNT="$(find "$STAGING/modules" -maxdepth 1 -name '*.ko' | wc -l | tr -d ' ')"
[ "$MODCOUNT" -gt 0 ] || { echo "error: no modules found under $OUTDIR" >&2; exit 1; }

# Generate modules.dep/alias/softdeps + modules.load for exactly this set.
# depmod itself refuses to run here: sprd-charger-manager and
# sc27xx_fuel_gauge reference each other (cm_notify_event vs. a fuel-gauge
# symbol) and oplus_chg self-references, which depmod reports as fatal
# cycles and writes nothing. Generate the files from modinfo instead,
# dropping self edges and the charger-manager -> fuel-gauge edge so the
# load order becomes charger-manager first, then the fuel gauge (which
# hard-depends on cm_notify_event from charger-manager).
MODDIR_ABS="$(cd "$STAGING/modules" && pwd)"
python3 - "$MODDIR_ABS" "$KVER_RAW" <<'PYEOF'
import subprocess, sys, pathlib
moddir = pathlib.Path(sys.argv[1])
kver = sys.argv[2]
sentinel = "# ums9230-s681ln-modules"
drop_edges = {("sprd_charger_manager", "sc27xx_fuel_gauge")}

def norm(name):
    return name.replace("-", "_")

files = {}
for p in sorted(moddir.glob("*.ko")):
    files[norm(p.stem)] = p

deps = {}
aliases = {}
softdeps = {}
for name, p in files.items():
    out = subprocess.run(["modinfo", str(p)], capture_output=True,
                         text=True).stdout
    dlist = []
    alist = []
    slist = []
    for line in out.splitlines():
        if line.startswith("depends:"):
            dlist = [x.strip() for x in line.split(":", 1)[1].split(",")
                     if x.strip()]
        elif line.startswith("alias:"):
            alist.append(line.split(":", 1)[1].strip())
        elif line.startswith("softdep:"):
            slist.append(line.split(":", 1)[1].strip())
    resolved = []
    for d in dlist:
        dn = norm(d)
        if dn == name:
            continue  # self edge (e.g. oplus_chg)
        if (name, dn) in drop_edges:
            continue  # break the charger-manager <-> fuel-gauge cycle
        if dn in files and files[dn].name not in resolved:
            resolved.append(files[dn].name)
    deps[p.name] = resolved
    if alist:
        aliases[p.stem] = alist
    if slist:
        softdeps[p.stem] = slist

def dep_path(fn):
    return "/vendor/lib/modules/" + fn

with open(moddir / "modules.dep.append", "w") as f:
    f.write(sentinel + "\n")
    for fn in sorted(deps):
        f.write(dep_path(fn) + ":")
        for d in deps[fn]:
            f.write(" " + dep_path(d))
        f.write("\n")

with open(moddir / "modules.alias.append", "w") as f:
    f.write(sentinel + "\n")
    for mod in sorted(aliases):
        for a in aliases[mod]:
            f.write("alias %s %s\n" % (a, mod))

if softdeps:
    with open(moddir / "modules.softdeps.append", "w") as f:
        f.write(sentinel + "\n")
        for mod in sorted(softdeps):
            for s in softdeps[mod]:
                f.write("softdep %s\n" % s)

# Topological order (dependencies first) for modules.load.append.
order = []
state = {}
def visit(fn, stack):
    if state.get(fn) == 2:
        return
    if state.get(fn) == 1:
        return  # cycle back-edge; ignore
    state[fn] = 1
    for d in deps.get(fn, []):
        visit(d, stack + [fn])
    state[fn] = 2
    order.append(fn[:-3] if fn.endswith(".ko") else fn)

for fn in sorted(deps):
    visit(fn, [])
with open(moddir / "modules.load.append", "w") as f:
    f.write("\n".join(order) + "\n")
PYEOF

# Banner shown by AnyKernel3 at the start of flashing in TWRP: the ASCII
# art from anykernel3/banner.txt plus the build info below it.
{
  cat anykernel3/banner.txt
  echo
  cat <<EOF
MIKASA kernel $KVER_RAW (Itel S23+ / S681LN, UMS9230)
Flashes: boot (kernel Image), dtbo (S681LN overlay), vendor_dlkm modules.
Back up your stock boot/dtbo first. Recovery (TWRP) recommended.
EOF
} > "$STAGING/banner"

rm -f "$ZIP_NAME"
(cd "$STAGING" && zip -q -r "../$ZIP_NAME" .)
echo "created $ZIP_NAME with $MODCOUNT modules"
ls -lh "$ZIP_NAME"
