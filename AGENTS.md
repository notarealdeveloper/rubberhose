# Rubberhose

The 0.8.3 import is the source for the design. Read `doc/ARCHITECTURE`,
`libmclient/remap_bmap.c`, and `MYTHOLOGY` before changing it. Keep the
historic source, attribution, and `ENUMAELISH` available in the tree.
Keep the full 0.8.3 README under `_end` in `README.md`. Use `_start`
for the current commands and `FAQ` for the longer explanations.
Keep the separate-keymap example in `_start`, `hose --help`, and the
Root workspace's `etc/man/man7/rubberhose.7` in sync. Keep the installed
`rubberhose(8)` manual, help, and completion aligned with the public CLI.
Use the extensionless name `embassy` for example backing files.
Reopen both a single file and a disposable guest partition with each
passphrase and check both texts in the guest.

Keep the kernel side on Linux's standard NBD module and serve it through
an unnamed local socket. Use `rubberhose.ko` for the global sysfs controls
and the NBD block sysfs tree for device state. Keep keys and aspect maps
in userspace. Give each accepted Marduk name a request timeout computed
from its character count. The archive supplies the spellings and order.

An extent holds a single shuffled allocation across independently keyed
aspects. Allocate every aspect at creation so that writing to one never
takes blocks from a closed aspect. Keep the keymap inside the new
`rubberhose` format and derive the layout from the backing size. Preserve
the two-file `hose` format. Document both layouts in `FAQ`.

`make` builds the tools, `make install` installs them, and
`make module` builds the control module. `make babylon` fetches the pinned
Enuma Elish edition into the ignored checkout. Run `make test` with that
checkout to exercise the LaTeX fixture on two real guest block devices.
Use `make shell` for the disposable interactive guest.
