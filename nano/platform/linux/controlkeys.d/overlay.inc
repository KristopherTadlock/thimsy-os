// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// OVERLAY-NANO's control keys (CU-OVERLAY-NANO-10): rows of ControlKeys.cpp's table (README.md). Each
// is also a row of tools/nano-tree/control-keys.d/overlay.json.

// The summon keys (docs/linux/overlay.md 4.2): padd mirrors them, and `nano --overlay`'s overlayPoll
// reads them as Android's overlay does. They are state the overlay process acts on itself, not a
// message to init, so they are accepted (no action, no log) instead of refused. Android's rc starts
// the overlay service on them; on Linux thimsy-stage has started it already for every launch. These
// replace kControlRows' two Refuse rows.
{"sys.gammaos.nano.qs_summon", "1", Action::Reset, "", ""},
{"sys.gammaos.nano.show_overlay", "1", Action::Reset, "", ""},
