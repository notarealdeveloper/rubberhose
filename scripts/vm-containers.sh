#!/usr/bin/env bash
set -euo pipefail

fail() {
    printf 'rubberhose container: %s\n' "$*" >&2
    exit 1
}

first='First aspect passphrase'
second='Second aspect passphrase'

create() {
    printf '%s\n' "$first" "$second" | rubberhose create --stdin "$@"
}

open_view() {
    local passphrase=$1
    shift
    printf '%s\n' "$passphrase" | rubberhose open --stdin "$@"
}

check_views() {
    local target=$1 mountpoint
    mountpoint=$(open_view "$first" "$target")
    [[ $mountpoint == /run/media/root/* ]] || fail 'unexpected mount point'
    [[ $(stat -c %a "$mountpoint") == 700 ]] || fail 'mount is not private'
    if [[ -n ${2:-} ]]; then
        cmp "$2" "$mountpoint/$2" || fail 'import did not reach the first view'
    fi
    printf 'First message\n' > "$mountpoint/message"
    rubberhose close "$target"
    if findmnt -n --mountpoint "$mountpoint" >/dev/null; then
        fail 'close left the first filesystem mounted'
    fi

    mountpoint=$(open_view "$second" "$target")
    [[ ! -e $mountpoint/message ]] || fail 'second view sees the first view'
    [[ ! -e $mountpoint/${2:-message} ]] || fail 'second view sees the imported file'
    printf 'Second message\n' > "$mountpoint/message"
    rubberhose close "$target"

    if open_view 'Wrong passphrase' "$target"; then
        fail 'wrong passphrase opened the volume'
    fi
    mountpoint=$(open_view "$first" "$target")
    [[ $(cat "$mountpoint/message") == 'First message' ]] || fail 'first view changed'
    rubberhose close "$target"
    mountpoint=$(open_view "$second" "$target")
    [[ $(cat "$mountpoint/message") == 'Second message' ]] || fail 'second view changed'
    rubberhose close "$target"
}

cd "$(mktemp -d)"
if printf '%s\n' "$first" "$first" | rubberhose create --stdin embassy 48M; then
    fail 'accepted duplicate passphrases'
fi
[[ ! -e embassy ]] || fail 'failed creation left a file'

dd if=/dev/zero of=too-big.txt bs=1M count=13 status=none
if create --aspect-size 12 --aspect-size 16 --import too-big.txt embassy 40M; then
    fail 'import wrote a file bigger than the first view'
fi
[[ -s too-big.txt && ! -e embassy ]] || fail 'failed import left an incomplete file'
rm -- too-big.txt

printf 'For the first view\n' > original.txt
mkdir 'with spaces'
target='with spaces/embassy'
create --aspect-size 12 --aspect-size 24 --import original.txt "$target" 48M
[[ -f $target && ! -e ${target}.keymap ]] || fail 'unexpected container files'
check_views "$target" original.txt
rm -- "$target"

dd if=/dev/zero of=embassy bs=1M count=48 status=none
if create embassy; then
    fail 'initialized an existing file without --force'
fi
create --force embassy
device=$(open_view "$second" --no-mount embassy)
[[ $device == /dev/nbd* ]] || fail 'open --no-mount did not return a block device'
rubberhose status embassy | grep -Fx "device $device"
rubberhose close embassy
rm -- embassy

dd if=/dev/zero of=disk.img bs=1M count=48 status=none
printf 'label: gpt\nsize=40MiB\n' | sfdisk disk.img
loop=$(losetup --find --show --partscan disk.img)
partition=${loop}p1
[[ -b $partition ]] || fail "missing partition $partition"
create --force "$partition"
check_views "$partition"
losetup --detach "$loop"

echo 'rubberhose container: PASS'
