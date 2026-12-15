# Build lokal — MIKASA kernel untuk Itel S23+ (S681LN) / UMS9230

Script `build-local.sh` melakukan semuanya otomatis: install package yang
dibutuhkan, download toolchain clang-r416183b (sama dengan CI), init
submodule KernelSU-Next (branch legacy untuk kernel 5.4)/nomount,
build kernel, dan membuat flashable ZIP.

## Cara pakai

```bash
git clone https://github.com/nopvi/ums9230.git
cd ums9230
./build-local.sh
```

Hasilnya di root repo:

```
MIKASA-Ums9230-S681LN-Kernel-<kernelrelease>-flashable.zip
```

ZIP ini yang di-flash lewat TWRP/recovery — isinya **hanya kernel
`Image`** (partisi boot). Modul `.ko` dan DTBO tidak ikut ter-flash;
modul tetap ter-build (artifact `kernel-modules-MIKASA-<sha>`) dan
bisa di-load manual via `adb`/`insmod` setelah boot.

## Opsi

| Perintah | Fungsi |
|---|---|
| `./build-local.sh` | build penuh: Image + DTB + modules + flashable ZIP |
| `./build-local.sh -j8` | pakai 8 job paralel (default: sesuai `nproc`) |
| `./build-local.sh --no-zip` | tanpa packaging ZIP |
| `./build-local.sh --image-only` | hanya kernel Image |
| `./build-local.sh --modules-only` | hanya modul `.ko` |
| `./build-local.sh --clean` | `make clean` dulu sebelum build |
| `./build-local.sh --skip-install` | jangan install package (dep sudah ada) |
| `./build-local.sh --dry-run` | tampilkan perintahnya saja, tidak menjalankan apa pun |

## Kebutuhan

- Distro Debian/Ubuntu (apt), Fedora/RHEL (dnf), atau Arch (pacman) —
  script akan auto-install: `flex bison bc cpio libssl-dev xz-utils
  dwarves libc6-dev-arm64-cross kmod zip python3 git curl`
  (`sudo` hanya dipakai untuk langkah install package).
- Disk kosong ±15 GB, RAM ±8 GB untuk build penuh.
- Toolchain clang-r416183b di-download sekali ke `.toolchain/`
  (±1 GB) dan dipakai ulang pada build berikutnya. Override pakai
  env `CLANG_DIR=/path/ke/clang` kalau sudah punya toolchain sendiri.
- Defconfig bisa diganti lewat env, misal `DEFCONFIG=bg6_defconfig`.

Build yang sama juga jalan di GitHub Actions setiap push — artifact
`flashable-zip-MIKASA-<sha>` di halaman run adalah ZIP yang sama.
