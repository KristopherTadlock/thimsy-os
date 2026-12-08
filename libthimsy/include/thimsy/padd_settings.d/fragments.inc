// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Thimsy OS contributors
//
// The padd settings fragments, each taken in when it exists (CU-REG-BUILD). padd_protocol.h includes
// this file three times, with THIMSY_PADD_KEY, THIMSY_PADD_SETTING and THIMSY_PADD_WATCH defined
// differently each time, so it has no include guard. Each fragment is owned by one package:
//   xform.inc    PADD-XFORM    output transforms (stick inversion, sensitivity, remaps, ...)
//   chords.inc   PADD-CHORDS   chords, the function button, Back rules
//   router.inc   PADD-ROUTER   routing
//   mouse.inc    PADD-MOUSE    mouse mode
//   actions.inc  PADD-ACTIONS  actions (slide, dock wake)
//   display.inc  DUAL-2        display-mode keys
//   leds.inc     RGB-LED       Start+Select LED
// A package adds lines to its own file only; a new fragment name is added here (REG-BUILD's file).
// The names carry their thimsy/ path (found through the include path every user of
// thimsy/padd_protocol.h has), so no other project's file of the same name is taken in.
#if __has_include("thimsy/padd_settings.d/xform.inc")
#include "thimsy/padd_settings.d/xform.inc"
#endif
#if __has_include("thimsy/padd_settings.d/chords.inc")
#include "thimsy/padd_settings.d/chords.inc"
#endif
#if __has_include("thimsy/padd_settings.d/router.inc")
#include "thimsy/padd_settings.d/router.inc"
#endif
#if __has_include("thimsy/padd_settings.d/mouse.inc")
#include "thimsy/padd_settings.d/mouse.inc"
#endif
#if __has_include("thimsy/padd_settings.d/actions.inc")
#include "thimsy/padd_settings.d/actions.inc"
#endif
#if __has_include("thimsy/padd_settings.d/display.inc")
#include "thimsy/padd_settings.d/display.inc"
#endif
#if __has_include("thimsy/padd_settings.d/leds.inc")
#include "thimsy/padd_settings.d/leds.inc"
#endif
