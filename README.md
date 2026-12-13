Copyright Julian Assange, 2001-03-28 13:26:06 proff.

```text
                        RUBBERHOSE 0.8.3
                        ----------------
```

This is[¹](#note-1) an alpha snap shot. Intended only for testing and
development.[\[2\]](#note-2) DO NOT TRUST THIS CODE.[\[3\]](#note-3)
It wants to run away with your prom date's underpants when you least expect it.[\[4\]](#note-4)
Please send any questions to <rubberhose@rubberhose.org>[\[5\]](#note-5)

1. <a name="note-1"></a>Was.
2. <a name="note-2"></a>Now in production. Or like, our machines at least. Same thing.
3. <a name="note-3"></a>I wouldn't say that, exactly.
4. <a name="note-4"></a>This is definitely still true. Unless he's a dude. In that case he can keep them.
5. <a name="note-5"></a><root@thedynamiclinker.com>

For the rest of the old README:

> [`jmp _end`](#_end)

For the rest of the new README:

> [`jmp _start`](#_start)

Happy Rubberhos'in!

`.text`

<a name="_start"></a>

## `_start:`

Bring a C compiler, `pkg-config`, and OpenSSL 3 headers. The
`rubberhose` command uses Bash, util-linux, e2fsprogs, systemd password
tools, and Linux NBD.

```sh
make
sudo make install
make module                   # uses the running kernel's build tree or KDIR
sudo modprobe nbd
sudo insmod .build/module/rubberhose.ko
```

Set `PREFIX` to install elsewhere, or `DESTDIR` to stage. `make clean` clears
`.build`. `make babylon` fetches the pinned Enuma Elish edition.
`make test` runs the QEMU tests. `make shell` opens a disposable guest.

### One file, two passphrases

Create a 64 MiB container named `embassy`. Choose and confirm two distinct
passphrases when prompted. Each passphrase opens its own ext4 filesystem in
the same file. `rubberhose open` prints the mount point. Use the first
passphrase for the first message and the second passphrase for the second.

```sh
cd "$(mktemp -d)"
rubberhose create embassy 64M
dir=$(rubberhose open embassy) && printf '%s\n' 'First message' > "$dir/message"
rubberhose close embassy
dir=$(rubberhose open embassy) && printf '%s\n' 'Second message' > "$dir/message"
rubberhose close embassy
dir=$(rubberhose open embassy) && cat "$dir/message"  # first, prints First message
rubberhose close embassy
dir=$(rubberhose open embassy) && cat "$dir/message"  # second, prints Second message
rubberhose close embassy
```

Without a size argument, a new file is 1 GiB. Use
`rubberhose open --gui embassy` for a graphical password prompt.
In a fresh directory containing `notes.txt`, use
`rubberhose create --import notes.txt embassy 64M` to copy the document
into the first view at creation.

Use `rubberhose create --force FILE` to format a preallocated file at its
current size. The same form works on an unmounted partition. It erases
the selected partition, so choose a disposable one.

```sh
lsblk -o PATH,TYPE,SIZE,MOUNTPOINTS
read -r -p 'Disposable partition: ' partition
rubberhose create --force "$partition"
rubberhose open "$partition"
rubberhose close "$partition"
```

Run `man 8 rubberhose` or `rubberhose --help` for options. The encrypted
keymap lives inside the container and records each aspect's data key and
block locations. Save the entire container to preserve the maps and data.
See [FAQ](FAQ) for the layout.

### Two passphrases and a separate keymap with `hose`

Load the Linux `nbd` module and choose a free device for `dev`.
Run one line at a time. At `hose init`, choose and confirm two different
passphrases. Both aspects share the same extent and keymap. The passphrase
alone selects which text you get back.

```sh
cd "$(mktemp -d)"
dev=/dev/nbd0
hose init embassy embassy.keymap 64 12 32

sudo hose open --background embassy embassy.keymap "$dev"  # first passphrase
printf 'First message\n' | sudo dd of="$dev" bs=4096 conv=sync,notrunc status=none
sudo hose close "$dev"

sudo hose open --background embassy embassy.keymap "$dev"  # second passphrase
printf 'Second message\n' | sudo dd of="$dev" bs=4096 conv=sync,notrunc status=none
sudo hose close "$dev"

sudo hose open --background embassy embassy.keymap "$dev"  # first passphrase
sudo head -n 1 "$dev"  # prints First message
sudo hose close "$dev"

sudo hose open --background embassy embassy.keymap "$dev"  # second passphrase
sudo head -n 1 "$dev"  # prints Second message
sudo hose close "$dev"
```

### Mount an aspect

For file storage, start with a fresh extent. Format each new aspect once.
The ext4 formatter uses e2fsprogs.

```sh
cd "$(mktemp -d)"
hose init embassy embassy.keymap 64 12 32
sudo hose open --background embassy embassy.keymap /dev/nbd0
sudo hose format /dev/nbd0
sudo mkdir -p /mnt/embassy
sudo mount /dev/nbd0 /mnt/embassy
sudo hose status /dev/nbd0
sudo umount /mnt/embassy
sudo hose close /dev/nbd0
```

The passphrase finds the aspect. To name a slot, put its number before the
device. Use `hose format DEVICE luks2` for LUKS2 and `cryptsetup open` to open it.
`hose --help` has the commands.

```sh
cd /sys/kernel/rubberhose
cat names
echo MARUTUKKU | sudo tee name
cat timeout_seconds
```

A new attachment gets as many seconds as the selected name has characters.

[Enuma Elish](ENUMAELISH) · [MYTHOLOGY](MYTHOLOGY) · [FAQ](FAQ) · [Review](REVIEW) · [Credits](CREDITS)

<a name="_end"></a>

## `_end:`

```text
# $Id: README,v 1.20 2001/03/28 13:26:06 proff Exp $
# $Smallcopyright:$

                        RUBBERHOSE 0.8.3
                        ----------------

This is an alpha snap shot. Intended only for testing and
development. DO NOT TRUST THIS CODE. It wants to run away with your
prom date's underpants when you least expect it.
Please send any questions to <rubberhose@rubberhose.org>

Compile under linux. The NetBSD and FreeBSD kernel modules are out of
sync with the rest of the code. This will be rectified as soon
as the kernel interface has completely stabilised.

You may want to install OpenSSL.  Rubberhose will detect it on
configure and add the (usually faster) OpenSSL ciphers to its
collection)

Configure and compile:
$ ./configure
$ make

If you have docbook utilities installed you may like to
rebuild the Rubberhose documentation:

$ cd doc; make doc

Run the self-test suite. There are several hundred tests. While
this is an optional step, given stated aims of the code, it's
probably foolhardy not to.
$ make check

Become root.

Install binaries etc:
# make install
Install the maru and kue devices:
# hose_makedevs

Install the kue and maru kernel devices into the running kernel:
# hose_modload

Revert back to the user.

You can try 'hose list commands' for a list of client commands and 'hose
help [command]' for help on a specific command.

(Optionally) examine cipher speeds:
$ hose speeds

The default options to the following commands result in a small
(few Mb) test extent.

Create a new keymap. The keymap is is a list of keys, salts and
various other meta data used to describe an extent (file or
partition). It's a little like a pgp private key ring, except
that it's one to one bonded with a particular extent:
$ hose newkeymap

Create an extent. An extent is a file container used for block
storage. You can probably also use a disk partition, although
this hasn't been tested recently:
$ hose newextent

Create an aspect. An aspect is a `view' of some or all of blocks in an
extent. Under some of the remapping schemes, an extent may have multiple
aspects. Some of the remapping schemes are crypto-deniable. You may
need to move the mouse about or type on the keyboard to gather entropy
for key generation. Aspect 0 is created by default.
$ hose newaspect

You now test speed of the full crypto path with your chosen
algorithms:
$ hose speeds -e

Become root again and start up the hosed daemon:
# hosed

Tell hosed to attach itself to your newly created extent file:
# hose attachextent

Tell hosed to key aspect 0 (default). This "primes" the aspect.
# hose keyaspect

Tell hosed to bind aspect 0 (default) to a disk device
# hose bindaspect
# For crypto deniability reasons, the maru device assigned is
# random. In this example, we presume /dev/maru4

Aspect 0 should now appear as one of the /dev/maru* devices. We will
now create a file-system on it. It's important for efficiency to have
the file-system block size the same as the crypto block size (defaults
to 2048 bytes, see newkeymap -b), so we will tell mke2fs to use 2048
byte blocks.
# mke2fs -b 2048 /dev/maru4

Now, mount it!
# mount /dev/maru4 /mnt

Have a look inside:
# ls -la /mnt

Try copying in /bin/sh:
# cp /bin/sh /mnt

Unmount and unbind, dekey
# umount /mnt
# hose unbindaspect
# hose dekeyaspect
# hose detachextent

# hose_modunload

man pages (quite brief at the moment) and other documentation are
in doc.

Happy Rubberhos'in!

-Julian Assange <proff@iq.org>,
 Ralf-P. Weinmann <ralph@iq.org>
```

[`jmp _start`](#_start)
