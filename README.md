# Rubberhose

One extent can hold several filesystems. Each passphrase opens an aspect
with its own encrypted block map. Mount the aspect as an ordinary Linux disk.

The 0.8.3 archive includes the original manual, architecture sketch,
mythology, and Enuma Elish. [Manual](README) · [Architecture](doc/ARCHITECTURE) · [Mythology](MYTHOLOGY) · [Enuma Elish](ENUMAELISH)

The commit attribution in this revival is fictional. [Original credits](AUTHORS)

## Run it

Build with a C compiler, Linux userspace headers, Make, pkg-config and
the OpenSSL 3 development files. On NixOS, `nix-shell -p pkg-config openssl`
provides the OpenSSL build inputs.

```sh
make
make module
.build/hose init maru.extent maru.keymap 64 12 32
sudo modprobe nbd
sudo insmod .build/module/rubberhose.ko
sudo .build/hose open --background maru.extent maru.keymap 0 /dev/nbd0
sudo .build/hose status /dev/nbd0
```

`init` creates two new files and asks for one passphrase per aspect. Sizes
are in MiB. Leave room in the extent for the authentication data on each
block. Choose a free NBD device for each aspect. Slots are numbered from
zero. `--background` prompts first and returns once the device is ready.
Plain `open` serves the device in the foreground until it disconnects.

Format the new aspect once, then mount it. `hose format` uses `mkfs.ext4`
from e2fsprogs on an active Rubberhose device.

```sh
sudo .build/hose format /dev/nbd0
sudo mkdir -p /mnt/maru
sudo mount /dev/nbd0 /mnt/maru
sudo umount /mnt/maru
sudo .build/hose close /dev/nbd0
```

On subsequent opens, go straight to `mount`. With noninteractive stdin,
`hose` reads one passphrase per line. Keep both `maru.extent` and
`maru.keymap`.

## Kernel controls

`make module` uses the prepared build tree for the running kernel. Set
`KDIR` and `KERNEL_RELEASE` when building for a separate guest kernel.
`nbd.ko` handles the block devices. `rubberhose.ko` supplies the controls.

| File under `/sys/kernel/rubberhose` | Meaning |
| --- | --- |
| `names` | The 50 names of Marduk, one per line. |
| `name` | The current name. Root can write any exact line from `names`. Defaults to `MARDUK`. |
| `timeout_seconds` | The length of the current name, including spaces. `hose` sets this kernel I/O timeout when it opens an aspect. |

```sh
cat /sys/kernel/rubberhose/names
printf '%s\n' MARUTUKKU | sudo tee /sys/kernel/rubberhose/name
cat /sys/kernel/rubberhose/timeout_seconds
.build/hose status
```

Open attachments keep the timeout they started with. Device state lives
in Linux's usual `/sys/block/nbdN` tree. The names use the archive's
spellings and Helle's numbering for the duplicate passage. [Enuma Elish](ENUMAELISH#L866) · [Tablet VII, p. 89](https://oa-fund.ub.uni-muenchen.de/id/eprint/1536/1/b-9781350297425.pdf#page=102)

## Put LUKS2 inside an aspect

A Rubberhose aspect is a Linux block device. This example uses the
second, 32 MiB aspect created above. LUKS has its own passphrase.

```sh
sudo .build/hose open --background maru.extent maru.keymap 1 /dev/nbd1
sudo .build/hose format /dev/nbd1 luks2
sudo cryptsetup open /dev/nbd1 tablet
sudo mkfs.ext4 -b 4096 /dev/mapper/tablet
sudo mkdir -p /mnt/maru
sudo mount /dev/mapper/tablet /mnt/maru
sudo umount /mnt/maru
sudo cryptsetup close tablet
sudo .build/hose close /dev/nbd1
```

LUKS2 uses `cryptsetup` and `dm-crypt` above the aspect. To choose its
cipher, use `cryptsetup luksFormat --type luks2 --sector-size 4096 --cipher CIPHER DEVICE`.
Rubberhose's own extent format uses AES-256-GCM. [Cryptsetup manual](https://gitlab.com/cryptsetup/cryptsetup/-/blob/main/man/cryptsetup.8.adoc)

## Test and explore in QEMU

```sh
make babylon
make test
make shell
```

`make babylon` checks out a pinned edition of the Enuma Elish under
`babylon/`. The test uses Tablet I from that checkout and the archived
`ENUMAELISH`. Without the checkout, it uses the archived text for both
fixtures.

By default, the test boots an image of the running kernel in an x86-64
QEMU guest with an initramfs. `make shell` boots that guest to a root
shell with the modules loaded, the tools on `PATH`, and a disposable
workspace in `/lab`. Type `exit` to power it off.
It needs Bash, BusyBox with the ext2 tools, QEMU, GNU cpio and coreutils,
`readelf`, `modprobe`, gzip, and the decompressor for your kernel modules.
The guest kernel needs NBD and ext4. With e2fsprogs and `cryptsetup`
installed on the host and `dm-crypt` available in the guest, the tools
are also available in the VM. Set `KERNEL_IMAGE`, `KERNEL_RELEASE`
and `KERNEL_MODULES` to use a different matching image and module tree.
`BUSYBOX` selects a BusyBox binary, and `QEMU_ACCEL=kvm` enables KVM.
The guest transcript is in `.build/qemu.log`.

## Follow a block

The old Marutukku and KUE drivers relayed I/O to `hosed`. The Linux NBD
driver now relays it over an unnamed Unix socket to `hose`.
`extent.c` handles mapping and encryption. [Linux NBD driver](https://github.com/torvalds/linux/blob/master/drivers/block/nbd.c) · [Hose](modern/hose.c) · [Extent](modern/extent.c)

At creation, one shuffle assigns disjoint physical records to every
aspect. A write uses that aspect's existing map, so another aspect can
stay locked. The keymap always has eight equal-sized slots. Each used
slot has its own scrypt salt and AES-256-GCM envelope for the aspect's
data key, length, and padded map. Unused slots and unallocated extent
records contain random bytes. The random ID at the start of the extent
binds it to its keymap.

| File | Layout |
| --- | --- |
| Extent | 32-byte ID, then records of 12-byte nonce, 16-byte tag, and 4096-byte ciphertext. The tail is random padding to the requested MiB. |
| Keymap | Eight slots of 16-byte salt, 12-byte nonce, 16-byte tag, and encrypted payload. Each plaintext payload has a 32-byte data key, a 32-bit block count, and one 32-bit entry per physical record, padded with zeros. Integers are little-endian. |

Each data record authenticates its logical block number. The kernel sends
flush and forced-unit-access requests through to the extent file.

The revival requires fresh extents in a new format. Aspect
sizes are fixed at creation. This is experimental storage. A torn write
can make a block unreadable, previous ciphertext can be replayed, and
snapshots and host logs can reveal activity. Deniability against forensic
analysis is unverified.
