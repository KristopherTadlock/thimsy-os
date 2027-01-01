cmake_minimum_required(VERSION 3.16)
project(thimsy-unlock-t820 C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT MSVC)
  add_compile_options(-Wall -Wextra -Werror)
endif()

add_library(unlock-core STATIC src/protocol.c)
target_include_directories(unlock-core PUBLIC src)

if(WIN32)
  # Identity resources (version-info + asInvoker manifest): see the
  # .rc.in header. Version kept in step with the engine workspace
  # version in installer/engine/Cargo.toml.
  set(THIMSY_VERSION "0.1.0")
  string(REPLACE "." "," THIMSY_VERSION_COMMA "${THIMSY_VERSION},0")
  set(THIMSY_VERSION_DOTTED "${THIMSY_VERSION}.0")
  configure_file(src/thimsy-unlock-t820.rc.in
                 ${CMAKE_CURRENT_BINARY_DIR}/thimsy-unlock-t820.rc @ONLY)
  # The manifest is referenced from the .rc by bare filename; stage
  # it beside the generated .rc so rc.exe and windres both find it.
  configure_file(src/thimsy-unlock-t820.manifest
                 ${CMAKE_CURRENT_BINARY_DIR}/thimsy-unlock-t820.manifest COPYONLY)
  add_executable(thimsy-unlock-t820 src/main.c src/transport_winserial.c
                 ${CMAKE_CURRENT_BINARY_DIR}/thimsy-unlock-t820.rc)
  target_link_libraries(thimsy-unlock-t820 PRIVATE unlock-core setupapi)
  if(MSVC)
    # The .rc already embeds the manifest (RT_MANIFEST 1); MSVC's
    # linker would otherwise add its own default manifest and
    # CVTRES fails with duplicate resource MANIFEST/1 (CI
    # 2026-12-31). windres/MinGW adds none, so this is MSVC-only.
    target_link_options(thimsy-unlock-t820 PRIVATE /MANIFEST:NO)
  endif()
else()
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(LIBUSB REQUIRED libusb-1.0)
  add_executable(thimsy-unlock-t820 src/main.c src/transport_libusb.c)
  target_include_directories(thimsy-unlock-t820 PRIVATE ${LIBUSB_INCLUDE_DIRS})
  target_link_directories(thimsy-unlock-t820 PRIVATE ${LIBUSB_LIBRARY_DIRS})
  target_link_libraries(thimsy-unlock-t820 PRIVATE unlock-core ${LIBUSB_LIBRARIES})
endif()

enable_testing()
add_executable(test_protocol tests/test_protocol.c)
target_link_libraries(test_protocol PRIVATE unlock-core)
add_test(NAME protocol COMMAND test_protocol)

# CLI refusal tests: mistaken selection must fail before device I/O.
set(UNLOCK_ARGS --wait 1 exec_addr 0x65012f48
    fdl fdl1-boot.bin 0x65000800 fdl fdl2-cboot.bin 0xb4fffe00
    fdl trustos_a.bin 0xbd05fe00 fdl teecfg_a.bin 0xbd03fe00
    fdl sml_a.bin 0xbcfffe00 exec)
add_test(NAME cli_non_t820_device_refused
  COMMAND thimsy-unlock-t820 --device anbernic-rg405m
          --confirm-device anbernic-rg405m ${UNLOCK_ARGS})
add_test(NAME cli_missing_confirm_refused
  COMMAND thimsy-unlock-t820 --device anbernic-rg-cube ${UNLOCK_ARGS})
add_test(NAME cli_mismatched_confirm_refused
  COMMAND thimsy-unlock-t820 --device anbernic-rg-cube
          --confirm-device anbernic-rg556 ${UNLOCK_ARGS})
add_test(NAME cli_no_device_refused
  COMMAND thimsy-unlock-t820 ${UNLOCK_ARGS})
set_tests_properties(cli_non_t820_device_refused cli_missing_confirm_refused
                     cli_mismatched_confirm_refused cli_no_device_refused
                     PROPERTIES WILL_FAIL TRUE)

# Probe refusal tests: same selection gates, and a probe carrying the
# unlock sequence (or combined with --dry-run) is usage, never a run.
add_test(NAME cli_probe_non_t820_refused
  COMMAND thimsy-unlock-t820 --probe --device anbernic-rg405m
          --confirm-device anbernic-rg405m --wait 1)
add_test(NAME cli_probe_missing_confirm_refused
  COMMAND thimsy-unlock-t820 --probe --device anbernic-rg-cube --wait 1)
add_test(NAME cli_probe_with_sequence_refused
  COMMAND thimsy-unlock-t820 --probe --device anbernic-rg-cube
          --confirm-device anbernic-rg-cube ${UNLOCK_ARGS})
add_test(NAME cli_probe_dry_run_refused
  COMMAND thimsy-unlock-t820 --probe --dry-run --device anbernic-rg-cube
          --confirm-device anbernic-rg-cube --wait 1)
set_tests_properties(cli_probe_non_t820_refused
                     cli_probe_missing_confirm_refused
                     cli_probe_with_sequence_refused
                     cli_probe_dry_run_refused
                     PROPERTIES WILL_FAIL TRUE)
