# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Thimsy OS contributors
#
# thimsy::rust, the Rust library that thimsy::thimsy's C++ calls: THIMSY_RUST_LIBRARY, a file or a target, or else
# libthimsy_ffi.a (rust/build.sh; Buildroot's package thimsy-rust). For libthimsy's own build and for its package file.
if(NOT TARGET thimsy::rust)
    if(NOT THIMSY_RUST_LIBRARY)
        find_library(THIMSY_RUST_LIBRARY thimsy_ffi HINTS "${CMAKE_CURRENT_LIST_DIR}/../..")
        if(NOT THIMSY_RUST_LIBRARY)
            message(FATAL_ERROR "thimsy: libthimsy_ffi.a not found; rust/build.sh builds it (CMAKE_LIBRARY_PATH, or "
                                "THIMSY_RUST_LIBRARY)")
        endif()
    endif()
    add_library(thimsy::rust INTERFACE IMPORTED GLOBAL)
    # --gc-sections: a program keeps what it calls of the library and of Rust's standard library, not all of both
    # (400 KB instead of a megabyte).
    set_target_properties(thimsy::rust PROPERTIES
        INTERFACE_LINK_LIBRARIES "${THIMSY_RUST_LIBRARY}"
        INTERFACE_LINK_OPTIONS "LINKER:--gc-sections")
endif()
