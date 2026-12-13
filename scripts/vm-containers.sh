#!/usr/bin/env bash
set -euo pipefail

fail() {
    printf 'rubberhose container: %s\n' "$*" >&2
    exit 1
}

first='First tablet passphrase'
second='Second tablet passphrase'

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
    printf 'Tablet I\n' > "$mountpoint/message"
    rubberhose close "$target"
    if findmnt -n --mountpoint "$mountpoint" >/dev/null; then
        fail 'close left the first filesystem mounted'
    fi

    mountpoint=$(open_view "$second" "$target")
    [[ ! -e $mountpoint/message ]] || fail 'second view sees the first view'
    [[ ! -e $mountpoint/${2:-message} ]] || fail 'second view sees the imported file'
    printf 'Tablet II\n' > "$mountpoint/message"
    rubberhose close "$target"

    if open_view 'Wrong passphrase' "$target"; then
        fail 'wrong passphrase opened the volume'
    fi
    mountpoint=$(open_view "$first" "$target")
    [[ $(cat "$mountpoint/message") == 'Tablet I' ]] || fail 'first view changed'
    rubberhose close "$target"
    mountpoint=$(open_view "$second" "$target")
    [[ $(cat "$mountpoint/message") == 'Tablet II' ]] || fail 'second view changed'
    rubberhose close "$target"
}

cd "$(mktemp -d)"
if printf '%s\n' "$first" "$first" | rubberhose create --stdin duplicate.rh 48M; then
    fail 'accepted duplicate passphrases'
fi
[[ ! -e duplicate.rh ]] || fail 'failed creation left a file'

dd if=/dev/zero of=too-big.txt bs=1M count=13 status=none
if create --aspect-size 12 --aspect-size 16 --import too-big.txt incomplete.rh 40M; then
    fail 'import wrote a file bigger than the first view'
fi
[[ -s too-big.txt && ! -e incomplete.rh ]] || fail 'failed import left an incomplete file'
rm -- too-big.txt

printf 'For the first view\n' > original.txt
create --aspect-size 12 --aspect-size 24 --import original.txt 'new tablets.rh' 48M
[[ -f 'new tablets.rh' && ! -e 'new tablets.rh.keymap' ]] || fail 'unexpected container files'
check_views 'new tablets.rh' original.txt
rm -- 'new tablets.rh'

dd if=/dev/zero of=existing.rh bs=1M count=48 status=none
if create existing.rh; then
    fail 'initialized an existing file without --force'
fi
create --force existing.rh
device=$(open_view "$second" --no-mount existing.rh)
[[ $device == /dev/nbd* ]] || fail 'open --no-mount did not return a block device'
rubberhose status existing.rh | grep -Fx "device $device"
rubberhose close existing.rh
rm -- existing.rh

dd if=/dev/zero of=disk.img bs=1M count=48 status=none
printf 'label: gpt\nsize=40MiB\n' | sfdisk disk.img
loop=$(losetup --find --show --partscan disk.img)
partition=${loop}p1
[[ -b $partition ]] || fail "missing partition $partition"
create --force "$partition"
check_views "$partition"
losetup --detach "$loop"

echo 'rubberhose container: PASS'
