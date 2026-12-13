#!/usr/bin/env bash
set -euo pipefail

fail() {
    printf '%s\n' "$*" >&2
    exit 1
}

nix_deriver() {
    local store_path
    store_path=$(readlink -f "$1") || return
    [[ $store_path == /nix/store/* ]] || return 1
    store_path=${store_path#/nix/store/}
    nix-store --query --deriver "/nix/store/${store_path%%/*}"
}

repo=$(cd "$(dirname "$0")/.." && pwd)
running_release=$(uname -r)
release=${KERNEL_RELEASE:-$running_release}
kdir=${KDIR:-/lib/modules/$release/build}

# The booted NixOS kernel and its prepared build tree are outputs of
# the same derivation. Find that exact tree, even after a system switch.
if [ -z "${KDIR:-}" ] && [ ! -f "$kdir/Makefile" ] &&
    [ "$release" = "$running_release" ] && [ -e /run/booted-system/kernel ] &&
    command -v nix-store >/dev/null; then
    if drv=$(nix_deriver /run/booted-system/kernel 2>/dev/null) &&
        outputs=$(nix-store --query --outputs "$drv" 2>/dev/null); then
        for output in $outputs; do
            candidate=$output/lib/modules/$release/build
            if [ -f "$candidate/Makefile" ]; then
                kdir=$candidate
                break
            fi
        done
    fi
fi

[ -f "$kdir/Makefile" ] || fail "Cannot find the kernel build tree for $release. Set KDIR to its prepared build directory."
if [ -r "$kdir/include/config/kernel.release" ]; then
    actual=$(cat "$kdir/include/config/kernel.release")
else
    actual=$(make -s --no-print-directory -C "$kdir" kernelrelease) ||
        fail "Cannot determine the kernel release of $kdir."
fi
[ "$actual" = "$release" ] || fail "Kernel build tree has release $actual but KERNEL_RELEASE is $release."

# NixOS keeps kernel build tools out of the system PATH. Use the
# kernel's own pahole for module BTF when the derivation provides it.
pahole=${PAHOLE:-}
if [ -z "$pahole" ] && command -v nix-store >/dev/null; then
    drv=${drv:-$(nix_deriver "$kdir" 2>/dev/null || true)}
    for tool in $(nix-store --query --references "$drv" 2>/dev/null); do
        case $tool in
            *-pahole-*.drv)
                for package in $(nix-store --query --outputs "$tool"); do
                    [ -x "$package/bin/pahole" ] || continue
                    pahole=$package/bin/pahole
                    break 2
                done
                ;;
        esac
    done
fi

output=$repo/.build/module
mkdir -p "$output"
work=$(mktemp -d "$output/build.XXXXXX")
trap 'rm -rf "$work"' EXIT
cp "$repo/kernel/Kbuild" "$repo/kernel/rubberhose.c" "$work/"
for header in "$repo"/kernel/*.h; do
    if [ -f "$header" ]; then
        cp "$header" "$work/"
    fi
done
make -C "$kdir" M="$work" ${pahole:+"PAHOLE=$pahole"} modules
mv -f "$work/rubberhose.ko" "$output/rubberhose.ko"
