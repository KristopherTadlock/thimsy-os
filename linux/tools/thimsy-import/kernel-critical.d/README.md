# kernel-critical.d

Thimsy-critical kernel options a package adds: `<name>.conf`, in
`kernel-critical.conf`'s format (`[all]` or a family section such as
`[RK3566]`, then `CONFIG_X=value` lines, a comment line above each saying why).
thimsy-import's conformance check reads `kernel-critical.conf` and then every
`*.conf` here in name order (`kconfig.read_critical_set`). A file may repeat an
option with the same value; another value is an error.

Each option must also be stated by the families' kernel fragments, in the
package's own `board/<family>/linux.d/<name>.fragment`. An `[all]` option needs
one for every family, the QEMU test disk's (`board/qemu-aarch64-virt/linux.d/`)
included, or one in `board/common/linux.d/`, which every board's kernel takes
before its own; `linux/tests/test_defconfig.py` checks both. CU-REG-BUILD,
docs/linux/DECISIONS.md.
