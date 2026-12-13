#!/usr/bin/env bash
set -euo pipefail

cd "$(dirname "$0")/.."

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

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
busybox=$(command -v "${BUSYBOX:-busybox}") || fail 'Set BUSYBOX to a BusyBox binary.'
qemu=${QEMU:-qemu-system-x86_64}
babylon=./babylon/source/enuma-elish/babylon-enuma-elish/tex/01-enuma-elish/01.tex
tablet=${BABYLON_TEX:-$babylon}
if [ ! -f "$tablet" ] && [ -z "${BABYLON_TEX:-}" ]; then
    tablet=./ENUMAELISH
fi

[ -r "$kernel" ] || fail "Cannot read $kernel. Set KERNEL_IMAGE to the guest kernel image."
[ -d "$modules" ] || fail "Cannot find $modules. Set KERNEL_MODULES to the guest kernel's module directory."
[ -r "$tablet" ] || fail "Cannot read the test fixture $tablet."
[ -x "$hose" ] || fail "Cannot run $hose. Build hose first."

mkdir -p .build
work=$(mktemp -d .build/vm.XXXXXX)
trap 'rm -rf "$work"' EXIT
root=$work/root
mkdir -p "$root"/{bin,dev,proc,sys,modules}

# Keep the ELF interpreter and its libraries at their original paths. This
# also works with a static BusyBox and with binaries linked into /nix/store.
install_binary() {
    local binary=$1 destination=$2 libraries library interpreter
    cp -L "$binary" "$root/$destination"
    interpreter=$(readelf -lW "$binary" | sed -n 's/.*Requesting program interpreter: \(.*\)].*/\1/p')
    [ -n "$interpreter" ] || return 0
    libraries=$(ldd "$binary")
    [[ $libraries != *'not found'* ]] || fail "Missing runtime libraries for $binary."
    while IFS= read -r library; do
        install -D "$library" "$root$library"
    done < <(printf '%s\n' "$interpreter" "$libraries" | awk '/=> \// { print $3; next } $1 ~ /^\// { print $1 }' | sort -u)
}

install_binary "$busybox" bin/busybox
install_binary "$hose" bin/hose
ln -s busybox "$root/bin/sh"
install -m 0755 scripts/vm-init.sh "$root/init"
cp "$tablet" "$root/tablet"
cp ENUMAELISH "$root/ENUMAELISH"
printf 'QEMU fixture: %s\n' "$tablet"

# modprobe resolves dependencies and built-ins on the host. Load the
# resulting files in that order even with a minimal guest BusyBox.
mkdir -p "$work/kmod/lib/modules" "$work/kmod/usr"
ln -s ../lib "$work/kmod/usr/lib"
ln -s "$(realpath "$modules")" "$work/kmod/lib/modules/$release"
modprobe --show-depends -a -d "$work/kmod" -S "$release" nbd ext4 > "$work/dependencies"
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

status=0
timeout "${QEMU_TIMEOUT:-180}" "$qemu" \
    -accel "${QEMU_ACCEL:-tcg}" -m 512 -display none -serial stdio -monitor none \
    -nic none -no-reboot -kernel "$kernel" -initrd "$work/initramfs.gz" \
    -append 'console=ttyS0 quiet loglevel=3 oops=panic panic=-1' 2>&1 | tee "$work/qemu.log" || status=$?
if [ "$status" = 0 ] && ! grep -Fxq -e 'rubberhose: PASS' -e $'rubberhose: PASS\r' "$work/qemu.log"; then
    status=1
fi
mv "$work/qemu.log" .build/qemu.log
[ "$status" = 0 ] || fail "QEMU test failed ($status). See .build/qemu.log."
