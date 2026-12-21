# tests/mk.d: the platform tests' fragments

`../platform.mk` includes every `*.mk` here, in name order, before it makes the test rules
(CU-REG-NANO; `docs/linux/IMPLEMENTATION.md`, "Catch-up registries"). Each work package registers
its Linux platform tests in a file of its own, `<package>.mk`, so packages that run side by side
never edit `platform.mk`:

    PLAT_TESTS += settings_<package>_test
    PLAT_SRCS_settings_<package>_test := Settings.cpp Capabilities.cpp
    PLAT_NANO_SRCS_settings_<package>_test := NanoPlatform.cpp      # files of nano/, if any
    PLAT_SRCS_linuxplatform_test += NewFile.cpp                     # a new platform file

The test sources are `../<name>.cpp`; the files named are relative to `nano/platform/linux/`
(`PLAT_SRCS_`) or `nano/` (`PLAT_NANO_SRCS_`). `tools/nano-tree/tests/test_registries.py` checks
that every `../*_test.cpp` is registered once, here or in `platform.mk`.

A target that links `NanoLaunch.cpp` or `NanoRomSeed.cpp` (nano/ files that call
`nanoseam::storage::names()`) needs no `StorageNames.cpp` line: `platform.mk` adds it after the
fragments (`PLAT_STORAGE_NAMES_USERS`).
