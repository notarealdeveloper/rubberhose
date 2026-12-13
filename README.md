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
.build/hose init maru.extent maru.keymap 48 12 20
sudo modprobe nbd
sudo .build/hose open maru.extent maru.keymap 0 /dev/nbd0
```

`init` creates two new files and asks for one passphrase per aspect. Sizes
are in MiB. Leave room in the extent for the authentication data on each
block. `open` runs in the foreground until the device disconnects. Choose
a free NBD device for each aspect. The slots are numbered from zero.

From a second terminal, format the new aspect once, then mount it.

```sh
sudo mkfs.ext4 -b 4096 /dev/nbd0
sudo mkdir -p /mnt/maru
sudo mount /dev/nbd0 /mnt/maru
sudo umount /mnt/maru
sudo .build/hose close /dev/nbd0
```

Wait for `open` to exit before reusing the device. On subsequent opens,
go straight to `mount`. With noninteractive stdin, `hose` reads one
passphrase per line. Keep both `maru.extent` and `maru.keymap`.

## Test with the tablets

```sh
make babylon
make test
```

`make babylon` checks out a pinned edition of the Enuma Elish under
`babylon/`. The test uses Tablet I from that checkout and the archived
`ENUMAELISH`. Without the checkout, it uses the archived text for both
fixtures.

By default, the test boots an image of the running kernel in an x86-64
QEMU guest with an initramfs.
It needs Bash, BusyBox with the ext2 tools, QEMU, GNU cpio and coreutils,
`readelf`, `modprobe`, gzip, and the decompressor for your kernel modules.
The guest kernel needs NBD and ext4. Set `KERNEL_IMAGE`, `KERNEL_RELEASE`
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
