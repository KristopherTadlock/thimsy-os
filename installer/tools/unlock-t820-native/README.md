# thimsy-unlock-t820

Native C unlock tool for the six Anbernic Unisoc T820 devices (RG Cube,
RG Slide, RG406H, RG406V, RG476H, RG556) on Linux, macOS and Windows.
Design, protocol, source basis and validation gates:
`installer/docs/native-unlock-tool.md`.

Build:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

Unix needs libusb-1.0 development files; Windows needs only the SDK
(SetupAPI). The tool consumes the payload files beside it
(`custom_exec_no_verify_65012f48.bin`, `fdl1-boot.bin`, …); it contains
no payload bytes. `--dry-run` validates the plan and payload presence
without touching a device. `--probe` (with `--device`,
`--confirm-device`, `--wait`, and no sequence) captures exactly one
download-mode device, sends only the sync byte, requires the BootROM
`VER` to be exactly `"SPRD3"`, logs the connection description, VER
and timing, and exits — capture rehearsal that leaves the device
untouched (`installer/docs/unlock-test-plan.md` §1.5). A probe
carrying `exec_addr`/`fdl`/`exec` is refused as usage.

Mistaken-selection safety: `--device` must be one of the six T820
catalog ids and `--confirm-device` must repeat it exactly, or the tool
refuses before device I/O. Exactly one download-mode device may be
present. Before the exec stub, the BootROM version reply must be
exactly `"SPRD3"` or the tool aborts (exit 10) having sent nothing but
the sync byte. That string is generic across Unisoc chips, so it
cannot prove the plugged device is a T820 — the confirmed selection
carries that risk, and the tool logs the limit rather than proceeding
silently. See `installer/docs/native-unlock-tool.md` section 1.
