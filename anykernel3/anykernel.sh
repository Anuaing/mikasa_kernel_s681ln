### AnyKernel3 Ramdisk Mod Script
## osm0sis @ xda-developers (template: https://github.com/osm0sis/AnyKernel3)
## MIKASA kernel for Itel S23+ (S681LN) / Unisoc UMS9230 by anothernop

# global properties
properties() { '
kernel.string=MIKASA Kernel for Itel S23+ (S681LN) UMS9230 by anothernop
do.devicecheck=0
do.modules=0
do.systemless=0
do.cleanup=1
do.cleanuponabort=0
device.name1=
device.name2=
device.name3=
device.name4=
device.name5=
supported.versions=
supported.patchlevels=
supported.vendorpatchlevels=
'; } # end properties

# boot shell variables
BLOCK=boot;
IS_SLOT_DEVICE=auto;
RAMDISK_COMPRESSION=auto;
PATCH_VBMETA_FLAG=auto;

# import functions/variables and setup patching - see for reference (DO NOT REMOVE)
. tools/ak3-core.sh;

# boot install: unpack the existing boot image, replace the kernel with the
# Image shipped in this zip, repack, flash boot, then flash dtbo.img from the
# zip root to the dtbo partition (handled by flash_generic in write_boot).
dump_boot;
write_boot;
## end boot install

## kernel modules install
## The zip ships the in-tree .ko modules (built for exactly this kernel) in
## modules/ at the zip root, plus modules.dep/alias/load append files
## generated with depmod in CI. Copy them into vendor_dlkm so Android's
## first-stage init loads them on every boot. Appending (instead of
## replacing) keeps any stock entries that are still present intact.
ui_print " ";
ui_print "Installing kernel modules to vendor_dlkm...";

VDLK="";
for p in /dev/block/mapper/vendor_dlkm$SLOT /dev/block/by-name/vendor_dlkm$SLOT /dev/block/bootdevice/by-name/vendor_dlkm$SLOT; do
  if [ -e "$p" ]; then VDLK=$p; break; fi;
done;
if [ -z "$VDLK" ] && [ -e /dev/block/mapper ]; then
  lptools_static map vendor_dlkm$SLOT >/dev/null 2>&1;
  [ -e /dev/block/mapper/vendor_dlkm$SLOT ] && VDLK=/dev/block/mapper/vendor_dlkm$SLOT;
fi;

if [ -z "$VDLK" ]; then
  ui_print " vendor_dlkm partition not found; modules NOT installed.";
  ui_print " Load them manually after boot, see README in the release zip.";
else
  MODMNT=$AKHOME/vdlkm_mnt;
  mkdir -p $MODMNT;
  mount -t auto -o rw "$VDLK" $MODMNT 2>/dev/null;
  if grep -qs " $MODMNT " /proc/mounts; then
    mkdir -p $MODMNT/lib/modules;
    cp -f $AKHOME/modules/*.ko $MODMNT/lib/modules/ 2>/dev/null;
    for f in modules.dep modules.alias modules.softdeps; do
      if [ -f $AKHOME/modules/$f.append ] && ! grep -qs "ums9230-s681ln-modules" $MODMNT/lib/modules/$f 2>/dev/null; then
        cat $AKHOME/modules/$f.append >> $MODMNT/lib/modules/$f 2>/dev/null;
      fi;
    done;
    if [ -f $AKHOME/modules/modules.load.append ]; then
      touch $MODMNT/lib/modules/modules.load;
      while read -r modname; do
        [ "$modname" ] || continue;
        grep -qx "$modname" $MODMNT/lib/modules/modules.load 2>/dev/null || echo "$modname" >> $MODMNT/lib/modules/modules.load;
      done < $AKHOME/modules/modules.load.append;
    fi;
    chown -R 0:0 $MODMNT/lib/modules 2>/dev/null;
    chmod 644 $MODMNT/lib/modules/*.ko 2>/dev/null;
    umount $MODMNT;
    ui_print " vendor_dlkm modules updated.";
  else
    ui_print " Warning: could not mount vendor_dlkm read-write";
    ui_print " (read-only/erofs?). Modules were NOT installed.";
    ui_print " Load them manually after boot with insmod/modprobe.";
  fi;
  rmdir $MODMNT 2>/dev/null;
fi;
## end modules install
