#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

mode=${1:-test}
case $mode in
    test|shell) ;;
    *) fail "Usage: $0 [test|shell]" ;;
esac
[ "$#" -le 1 ] || fail "Usage: $0 [test|shell]"

running_release=$(uname -r)
release=${KERNEL_RELEASE:-$running_release}
kernel=${KERNEL_IMAGE:-/boot/vmlinuz-$release}
modules=${KERNEL_MODULES:-/lib/modules/$release}
if [ -z "${KERNEL_IMAGE:-}" ] && [ "$release" = "$running_release" ] && [ -e /run/booted-system/kernel ]; then
    kernel=/run/booted-system/kernel
fi
if [ -z "${KERNEL_MODULES:-}" ] && [ -d "/run/booted-system/kernel-modules/lib/modules/$release" ]; then
    modules=/run/booted-system/kernel-modules/lib/modules/$release
fi

hose=${HOSE:-.build/hose}
rubberhose=${RUBBERHOSE:-.build/rubberhose}
rubberhose_module=${RUBBERHOSE_MODULE:-.build/module/rubberhose.ko}
busybox=$(command -v "${BUSYBOX:-busybox}") || fail 'Set BUSYBOX to a BusyBox binary.'
qemu=${QEMU:-qemu-system-x86_64}
babylon=./babylon/source/enuma-elish/babylon-enuma-elish/tex/01-enuma-elish/01.tex
fixture=${BABYLON_TEX:-$babylon}
if [ ! -f "$fixture" ] && [ -z "${BABYLON_TEX:-}" ]; then
    fixture=./ENUMAELISH
fi

[ -r "$kernel" ] || fail "Cannot read $kernel. Set KERNEL_IMAGE to the guest kernel image."
[ -d "$modules" ] || fail "Cannot find $modules. Set KERNEL_MODULES to the guest kernel's module directory."
[ -r "$fixture" ] || fail "Cannot read the test fixture $fixture."
[ -x "$hose" ] || fail "Cannot run $hose. Build hose first."
[ -x "$rubberhose" ] || fail "Cannot run $rubberhose. Build rubberhose first."

mkdir -p .build
work=$(mktemp -d .build/vm.XXXXXX)
trap 'rm -rf "$work"' EXIT
root=$work/root
mkdir -p "$root"/{bin,dev,etc,proc,sys,modules,lab,mnt,run,tmp}
printf 'root:x:0:0:root:/lab:/bin/sh\n' > "$root/etc/passwd"
printf 'root:x:0:\n' > "$root/etc/group"

# Keep the ELF interpreter and its libraries at their original paths. This
# also works with a static BusyBox and with binaries linked into /nix/store.
install_binary() {
    local binary=$1 destination=$2 libraries library interpreter
    cp -L "$binary" "$root/$destination"
    interpreter=$(readelf -lW "$binary" | sed -n 's/.*Requesting program interpreter: \(.*\)].*/\1/p')
    [ -n "$interpreter" ] || return 0
    libraries=$(env -u LD_LIBRARY_PATH ldd "$binary")
    [[ $libraries != *'not found'* ]] || fail "Missing runtime libraries for $binary."
    while IFS= read -r library; do
        install -D "$library" "$root$library"
    done < <(printf '%s\n' "$interpreter" "$libraries" | awk '/=> \// { print $3; next } $1 ~ /^\// { print $1 }' | sort -u)
}

install_binary "$busybox" bin/busybox
install_binary "$hose" bin/hose
mkfs=$(command -v "${MKFS_EXT4:-mkfs.ext4}") || fail 'Install mkfs.ext4 to run the tests.'
install_binary "$mkfs" bin/mkfs.ext4
for tool in bash blkid blockdev findmnt flock id install losetup lsblk mount mv realpath sfdisk stat umount; do
    # Skip the NixOS setuid launchers. The guest runs as root.
    binary=$(type -P -a "$tool" | sed -n '\|^/run/wrappers/|!{p;q;}' || true)
    [ -n "$binary" ] || fail "Install $tool to run the tests."
    install_binary "$binary" "bin/$tool"
done
sed '1c#!/bin/bash' "$rubberhose" > "$root/bin/rubberhose"
chmod 755 "$root/bin/rubberhose"
ln -s busybox "$root/bin/sh"
install -m 0755 scripts/vm-init.sh "$root/init"
install -m 0755 scripts/vm-containers.sh "$root/test-containers"
cp "$fixture" "$root/fixture"
cp ENUMAELISH "$root/ENUMAELISH"
printf 'QEMU fixture: %s\n' "$fixture"

if [ -n "${RUBBERHOSE_MODULE:-}" ] || [ -f "$rubberhose_module" ]; then
    cp "$rubberhose_module" "$root/modules/rubberhose.ko"
fi

# modprobe resolves dependencies and built-ins on the host. Load the
# resulting files in that order even with a minimal guest BusyBox.
mkdir -p "$work/kmod/lib/modules" "$work/kmod/usr"
ln -s ../lib "$work/kmod/usr/lib"
ln -s "$(realpath "$modules")" "$work/kmod/lib/modules/$release"
modprobe --show-depends -a -d "$work/kmod" -S "$release" nbd ext4 loop > "$work/dependencies"
if cryptsetup=$(command -v "${CRYPTSETUP:-cryptsetup}"); then
    if modprobe --show-depends -a -d "$work/kmod" -S "$release" \
            aes cbc xts algif_skcipher loop dm_crypt > "$work/crypt-dependencies"; then
        cat "$work/crypt-dependencies" >> "$work/dependencies"
        install_binary "$cryptsetup" bin/cryptsetup
    else
        printf 'QEMU: skipping cryptsetup because the guest lacks its kernel modules.\n' >&2
    fi
fi
while read -r action path _; do
    [ "$action" = insmod ] || continue
    name=${path##*/}
    name=${name%%.ko*}.ko
    [ ! -e "$root/modules/$name" ] || continue
    case $path in
        *.ko) cp "$path" "$root/modules/$name" ;;
        *.xz) xz -dc "$path" > "$root/modules/$name" ;;
        *.zst) zstd -dc "$path" > "$root/modules/$name" ;;
        *.gz) gzip -dc "$path" > "$root/modules/$name" ;;
        *) fail "Unsupported kernel module compression: $path" ;;
    esac
    printf '%s\n' "/modules/$name" >> "$root/modules/load"
done < "$work/dependencies"
touch "$root/modules/load"

(
    cd "$root"
    find . -print0 | LC_ALL=C sort -z | cpio --null --quiet --owner 0:0 -o -H newc
) | gzip -n > "$work/initramfs.gz"

boot='console=ttyS0 quiet loglevel=3 oops=panic panic=-1'
qemu_args=(-accel "${QEMU_ACCEL:-tcg}" -m 512 -display none -monitor none -nic none
    -no-reboot -kernel "$kernel" -initrd "$work/initramfs.gz")
if [ "$mode" = shell ]; then
    "$qemu" "${qemu_args[@]}" -chardev stdio,id=console,signal=off -serial chardev:console \
        -append "$boot rubberhose.shell"
    exit
fi

status=0
timeout "${QEMU_TIMEOUT:-180}" "$qemu" "${qemu_args[@]}" -serial stdio \
    -append "$boot" 2>&1 | tee "$work/qemu.log" || status=$?
if [ "$status" = 0 ] && ! grep -Fxq -e 'rubberhose: PASS' -e $'rubberhose: PASS\r' "$work/qemu.log"; then
    status=1
fi
mv "$work/qemu.log" .build/qemu.log
[ "$status" = 0 ] || fail "QEMU test failed ($status). See .build/qemu.log."
