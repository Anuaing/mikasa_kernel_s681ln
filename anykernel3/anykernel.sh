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
# Image shipped in this zip, repack, and flash boot. Nothing else is
# flashed: no modules are installed and the dtbo partition is untouched
# (this zip intentionally ships no dtbo.img / .ko files).
dump_boot;
write_boot;
## end boot install
