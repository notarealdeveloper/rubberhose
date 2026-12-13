# Rubberhose

The 0.8.3 import is the source for the design. Read `doc/ARCHITECTURE`,
`libmclient/remap_bmap.c`, and `MYTHOLOGY` before changing it. Keep the
historic source, attribution, and `ENUMAELISH` available in the tree.

Keep the kernel side on Linux's standard NBD module and serve it through
an unnamed local socket. Keep keys and aspect maps in userspace. An
extent holds a single shuffled allocation across independently keyed
aspects. Allocate every aspect at creation so that writing to one never
takes blocks from a closed aspect. Keep the on-disk layout documented.

`make` builds the modern hose. `make babylon` fetches the pinned Enuma
Elish edition into the ignored checkout. Run `make test` with that
checkout to exercise the LaTeX fixture on two real guest block devices.
