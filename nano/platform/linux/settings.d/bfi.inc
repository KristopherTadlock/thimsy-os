// Copyright (C) 2026 The Thimsy OS Project
// SPDX-License-Identifier: Apache-2.0
//
// Black Frame Insertion (parity item 15): only Enable, Mode and Black Floor have a Linux backend
// (libthimsy-plane's black refreshes). The other 23 BFI keys stay unsupported until GammaOS's
// SurfaceFlinger source is read; a stored Android value is therefore never half-applied. Every
// row is behind Cap::Bfi alone (the bfi marker): no refresh check, on any output, as on Android.
THIMSY_SETTING_IF(Bfi, Prop, "persist.gammaos.bfi.enable", "", AsIs)
THIMSY_SETTING_IF(Bfi, Prop, "persist.gammaos.bfi.mode", "", AsIs)
THIMSY_SETTING_IF(Bfi, Prop, "persist.gammaos.bfi.black_floor", "", AsIs)
