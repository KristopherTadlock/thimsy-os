# Features fragments

One Buildroot fragment per feature package: `<feature>.fragment`, owned by
the package that adds it (CU-REG-BUILD, docs/linux/DECISIONS.md).

- `tools/defconfig.py --build` merges every `*.fragment` here, in name order,
  after a tier target's own fragments; `linux/build.sh` hands that build-time
  defconfig to Buildroot. Hardware packs take none. The committed
  `configs/*_defconfig` files do not change when a fragment is added here.
- A comment line `# tiers: TOKEN ...` before the first setting limits a
  fragment to the tier targets one token matches: a tier (`v8_0`, `v8_2`), a
  target name (`thimsy_v8_0_release`) or a flavour (`dev`, `release`).
  Without it the fragment goes into every tier. A file here that is not
  `<feature>.fragment`, or in a folder below, is refused by `--check`.
- The usual merge rule holds: a value another fragment set may change only on
  a line marked `# override: <why>`; a release target still meets the
  release policy (decision I37).
- Buildroot selects for a feature go here, never in `userland`, `hw-*` or
  `apps-*` fragments. Two named exceptions: `hw-<family>.fragment` for
  hardware-pack settings that cannot be per feature (DEEPSLEEP's BL31), and
  `bluetooth.fragment`, the Bluetooth pack's (OA-15): D-Bus, BlueZ, bluez-alsa
  and anything linking them go there and into `tools/bt_pack.py`'s PACKAGES,
  never here (`defconfig.py --check` refuses them here).
- Kernel options go in `board/<family>/linux.d/<feature>.fragment`, and a
  critical one also in `tools/thimsy-import/kernel-critical.d/<feature>.conf`.
