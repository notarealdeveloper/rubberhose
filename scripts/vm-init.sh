#!/bin/sh
set -eu

bb=/bin/busybox
export PATH=/bin
$bb mount -t devtmpfs devtmpfs /dev
exec </dev/console >/dev/console 2>&1

finish() {
    status=$?
    if [ "$status" != 0 ]; then
        echo "rubberhose: FAIL ($status)"
        $bb dmesg | $bb tail -50
    fi
    $bb poweroff -f
}
trap finish EXIT

fail() {
    printf 'rubberhose: %s\n' "$*" >&2
    exit 1
}

$bb mount -t proc proc /proc
$bb mount -t sysfs sysfs /sys
$bb ln -s /proc/self/fd /dev/fd
while IFS= read -r module; do
    $bb insmod "$module"
done </modules/load
if [ -f /modules/rubberhose.ko ]; then
    $bb insmod /modules/rubberhose.ko
fi

case " $($bb cat /proc/cmdline) " in
    *' rubberhose.shell '*)
        export HOME=/lab PS1='rubberhose# '
        $bb --install -s /bin
        cd /lab
        echo "Rubberhose laboratory on Linux $($bb uname -r)"
        echo 'This workspace lives in guest RAM. Exit to shut down the VM.'
        echo 'Run rubberhose --help for commands. The test fixture is at /fixture.'
        if [ -d /sys/kernel/rubberhose ]; then
            echo 'The kernel controls are in /sys/kernel/rubberhose.'
        fi
        $bb setsid -c /bin/sh -i </dev/ttyS0 >/dev/ttyS0 2>&1
        exit
        ;;
esac

hose=/bin/hose
extent=/embassy
keymap=/embassy.keymap
first=/dev/nbd0
second=/dev/nbd1
extent_mib=64
first_mib=12
second_mib=32
$bb mkdir /a /b
printf 'First aspect passphrase\n' >/pass0
printf 'Second aspect passphrase\n' >/pass1
printf 'Wrong passphrase\n' >/wrong

open_aspect() {
    slot=$1
    device=$2
    bytes=$(( $3 * 1024 * 1024 ))
    "$hose" open "$extent" "$keymap" "$slot" "$device" <"/pass$slot" &
    server=$!
    attempts=0
    until [ "$($bb blockdev --getsize64 "$device" 2>/dev/null || true)" = "$bytes" ]; do
        kill -0 "$server" 2>/dev/null || fail "aspect $slot failed to open"
        attempts=$((attempts + 1))
        [ "$attempts" -lt 100 ] || fail "timed out waiting for $device"
        $bb sleep 0.1
    done
}

close_aspect() {
    "$hose" close "$1"
    wait "$2"
}

check_timeout() {
    queue=/sys/block/${1##*/}/queue/io_timeout
    [ -r "$queue" ] || return 0
    [ "$($bb cat "$queue")" = "$((${#2} * 1000))" ] || fail "incorrect NBD timeout for $2"
}

echo "rubberhose: Linux $($bb uname -r)"
controls=/sys/kernel/rubberhose
first_name=ASARUALIMNUNNA
second_name=MARUTUKKU
if [ -f /modules/rubberhose.ko ]; then
    echo 'rubberhose: exercising the kernel control module'
    name=MARDUK
    [ "$($bb cat "$controls/name")" = "$name" ] || fail 'unexpected default kernel name'
    [ "$($bb cat "$controls/timeout_seconds")" = "${#name}" ] || fail 'unexpected default timeout'
    [ "$($bb sort -u "$controls/names" | $bb wc -l)" -eq 50 ] || fail 'expected 50 distinct kernel names'
    while IFS= read -r name; do
        [ -n "$name" ] || fail 'empty kernel name'
        printf '%s\n' "$name" >"$controls/name"
        [ "$($bb cat "$controls/name")" = "$name" ] || fail "could not select $name"
        [ "$($bb cat "$controls/timeout_seconds")" = "${#name}" ] || fail "timeout differs from the length of $name"
    done <"$controls/names"
    printf '%s\n' "$first_name" >"$controls/name"
    if (printf 'INVALID\n' >"$controls/name") 2>/dev/null; then
        fail 'kernel accepted an invalid name'
    fi
    [ "$($bb cat "$controls/name")" = "$first_name" ] || fail 'rejecting a name changed the selection'
fi
"$hose" init "$extent" "$keymap" "$extent_mib" "$first_mib" "$second_mib" </pass0 2>/dev/null && fail 'init accepted a missing passphrase'
if [ -e "$extent" ] || [ -e "$keymap" ]; then
    fail 'failed init left an extent or a keymap'
fi
$bb cat /pass0 /pass1 | "$hose" init "$extent" "$keymap" "$extent_mib" "$first_mib" "$second_mib"

"$hose" open "$extent" "$keymap" 0 "$first" </wrong && fail 'wrong passphrase opened an aspect'

echo 'rubberhose: checking the first and last aspect blocks'
open_aspect 0 "$first" "$first_mib"
aspect_block_bytes=$($bb blockdev --getss "$first")
last_block=$((bytes / aspect_block_bytes - 1))
$bb dd if=/ENUMAELISH of="$first" bs="$aspect_block_bytes" count=1 conv=notrunc status=none
$bb dd if=/ENUMAELISH of="$first" bs="$aspect_block_bytes" count=1 skip=1 seek="$last_block" conv=notrunc status=none
close_aspect "$first" "$server"

open_aspect 0 "$first" "$first_mib"
server0=$server
$bb dd if=/ENUMAELISH of=/tmp/aspect-ends bs="$aspect_block_bytes" count=2 status=none
{
    $bb dd if="$first" bs="$aspect_block_bytes" count=1 status=none
    $bb dd if="$first" bs="$aspect_block_bytes" count=1 skip="$last_block" status=none
} >/tmp/aspect-readback
$bb cmp /tmp/aspect-ends /tmp/aspect-readback || fail 'first or last aspect block changed after reopening'

echo 'rubberhose: writing two independent filesystems'
if [ -d "$controls" ]; then
    printf '%s\n' "$second_name" >"$controls/name"
fi
open_aspect 1 "$second" "$second_mib"
server1=$server
if [ -d "$controls" ]; then
    check_timeout "$first" "$first_name"
    check_timeout "$second" "$second_name"
fi
if [ -x /bin/mkfs.ext4 ]; then
    "$hose" format "$first"
    "$hose" format "$second" ext4
else
    $bb mkfs.ext2 -b 4096 "$first"
    $bb mkfs.ext2 -b 4096 "$second"
fi
$bb mount -t ext4 "$first" /a
$bb mount -t ext4 "$second" /b
$bb cp /fixture /a/fixture
$bb cp /ENUMAELISH /b/ENUMAELISH
$bb umount /b
close_aspect "$second" "$server1"
printf 'Where the waters mingled\n' >/a/second-write
$bb umount /a
close_aspect "$first" "$server0"

echo 'rubberhose: reopening both aspects and comparing their files'
open_aspect 0 "$first" "$first_mib"
server0=$server
open_aspect 1 "$second" "$second_mib"
server1=$server
$bb mount -t ext4 -o ro "$first" /a
$bb mount -t ext4 -o ro "$second" /b
$bb cmp /fixture /a/fixture
printf 'Where the waters mingled\n' | $bb cmp - /a/second-write
$bb cmp /ENUMAELISH /b/ENUMAELISH
[ ! -e /a/ENUMAELISH ] || fail 'aspect 0 sees a file from aspect 1'
[ ! -e /b/fixture ] || fail 'aspect 1 sees a file from aspect 0'
$bb umount /a
$bb umount /b
close_aspect "$first" "$server0"
close_aspect "$second" "$server1"

if [ -x /bin/cryptsetup ] && [ -x /bin/mkfs.ext4 ]; then
    echo 'rubberhose: finding the LUKS2 aspect by passphrase in a background NBD session'
    "$hose" open --background "$extent" "$keymap" "$second" </pass1
    "$hose" status "$second" | $bb grep -Fx 'service rubberhose'
    [ "$($bb blockdev --getsize64 "$second")" -eq "$((second_mib * 1024 * 1024))" ] ||
        fail 'background attach returned before the device was ready'
    if [ -d "$controls" ]; then
        check_timeout "$second" "$second_name"
    fi
    $bb dd if=/dev/zero of="$second" bs=4096 count=1
    printf '%s\n' 'LUKS test passphrase' | "$hose" format "$second" luks2
    cryptsetup isLuks --type luks2 "$second"
    printf '%s' 'LUKS test passphrase' >/luks-pass
    cryptsetup open --key-file /luks-pass "$second" rubberhose-test
    mkfs.ext4 -q -b 4096 /dev/mapper/rubberhose-test
    $bb mount -t ext4 /dev/mapper/rubberhose-test /b
    $bb cp /fixture /b/fixture
    $bb umount /b
    cryptsetup close rubberhose-test
    cryptsetup open --key-file /luks-pass "$second" rubberhose-test
    $bb mount -t ext4 -o ro /dev/mapper/rubberhose-test /b
    $bb cmp /fixture /b/fixture
    $bb umount /b
    cryptsetup close rubberhose-test
    "$hose" close "$second"
else
    echo 'rubberhose: skipped LUKS2 round trip (requires guest cryptsetup and mkfs.ext4)'
fi

echo 'rubberhose: checking authenticated I/O after backing data is damaged'
# Preserve the 32-byte extent identifier and overwrite the first data
# record onward, regardless of where an aspect received its blocks.
id_bytes=32
block_bytes=4096
$bb dd if=/dev/zero of="$extent" bs=$id_bytes count=$((block_bytes / id_bytes - 1)) seek=1 conv=notrunc
$bb dd if=/dev/zero of="$extent" bs=$block_bytes count=$((extent_mib * 1024 * 1024 / block_bytes - 1)) seek=1 conv=notrunc
open_aspect 0 "$first" "$first_mib"
server0=$server
if $bb dd if="$first" of=/dev/null bs=4096 count=1; then
    fail 'damaged ciphertext was readable'
fi
close_aspect "$first" "$server0"

echo 'rubberhose: testing the one-target command on files and a partition'
$bb --install -s /bin
/bin/bash /test-containers

echo 'rubberhose: PASS'
