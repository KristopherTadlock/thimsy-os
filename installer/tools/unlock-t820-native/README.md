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
without touching a device.
