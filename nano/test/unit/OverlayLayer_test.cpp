// The overlay layer seam's rules (platform/seams/OverlayLayer.h, CU-OVERLAY-SEAM): the Book that Linux's
// layer and the host's fake keep. One layer per process; nothing reaches a compositor before create or
// after destroy; a show over a buffer no frame of this raise has reached is counted as stale (the
// deferred show, overlay.md 2A.4 step 4); a hide always leaves the game ungated (2A.6); the gate needs
// a layer to be sent through.

#include <gtest/gtest.h>

#include <type_traits>

#include "platform/seams/OverlayLayer.h"

using nanoseam::overlaylayer::Book;
using nanoseam::overlaylayer::Created;
using nanoseam::overlaylayer::Gate;
using nanoseam::overlaylayer::Spec;

TEST(OverlayLayer, NothingHappensWithoutALayer) {
    Book b;
    EXPECT_FALSE(b.created());
    EXPECT_FALSE(b.show());
    EXPECT_FALSE(b.hide());
    EXPECT_FALSE(b.setOpaque(true));
    EXPECT_FALSE(b.present());
    EXPECT_FALSE(b.gate(true));
    EXPECT_FALSE(b.destroy());
    EXPECT_FALSE(b.shown());
    EXPECT_FALSE(b.opaque());
    EXPECT_FALSE(b.gateClosed());
    EXPECT_EQ(b.frames(), 0u);
    EXPECT_EQ(b.staleShows(), 0u);
}

TEST(OverlayLayer, ALayerStartsHiddenTranslucentAndUngated) {
    Book b;
    ASSERT_TRUE(b.create());
    EXPECT_TRUE(b.created());
    EXPECT_FALSE(b.shown());
    EXPECT_FALSE(b.opaque());
    EXPECT_FALSE(b.gateClosed());
    EXPECT_EQ(b.frames(), 0u);
    EXPECT_EQ(b.framesSinceHide(), 0u);
}

TEST(OverlayLayer, OneLayerPerProcess) {
    Book b;
    ASSERT_TRUE(b.create());
    ASSERT_TRUE(b.present());
    ASSERT_TRUE(b.show());
    EXPECT_FALSE(b.create());   // refused, and the layer it has is kept as it is
    EXPECT_TRUE(b.shown());
    EXPECT_EQ(b.frames(), 1u);
    ASSERT_TRUE(b.destroy());
    EXPECT_FALSE(b.created());
    EXPECT_TRUE(b.create());    // a new one after destroy, from the start
    EXPECT_FALSE(b.shown());
    EXPECT_EQ(b.frames(), 0u);
}

TEST(OverlayLayer, TheRaiseShowsAfterItsFirstFrame) {
    // overlayShow presents the entrance frame first and render() shows the layer after it.
    Book b;
    ASSERT_TRUE(b.create());
    EXPECT_TRUE(b.present());   // the first frame goes out while the layer is hidden
    EXPECT_FALSE(b.shown());
    EXPECT_TRUE(b.show());
    EXPECT_TRUE(b.shown());
    EXPECT_EQ(b.staleShows(), 0u);
    EXPECT_TRUE(b.present());
    EXPECT_TRUE(b.present());
    EXPECT_EQ(b.frames(), 3u);
}

TEST(OverlayLayer, AShowBeforeAnyFrameOfTheRaiseIsStale) {
    Book b;
    ASSERT_TRUE(b.create());
    EXPECT_TRUE(b.show());           // carried out (the caller asked), but over an old buffer
    EXPECT_EQ(b.staleShows(), 1u);
    ASSERT_TRUE(b.present());
    ASSERT_TRUE(b.hide());
    EXPECT_EQ(b.framesSinceHide(), 0u);
    EXPECT_TRUE(b.show());           // the next raise, again before its first frame
    EXPECT_EQ(b.staleShows(), 2u);
    ASSERT_TRUE(b.hide());
    ASSERT_TRUE(b.present());
    EXPECT_TRUE(b.show());           // after a frame of this raise: not stale
    EXPECT_EQ(b.staleShows(), 2u);
    EXPECT_EQ(b.frames(), 2u);       // frames count since create, not since the hide
}

TEST(OverlayLayer, ShowAndHideTellTheCompositorOnlyOnAChange) {
    Book b;
    ASSERT_TRUE(b.create());
    ASSERT_TRUE(b.present());
    EXPECT_FALSE(b.hide());          // already hidden, gate open: nothing to tell
    EXPECT_TRUE(b.show());
    EXPECT_FALSE(b.show());          // already shown
    EXPECT_TRUE(b.hide());
    EXPECT_FALSE(b.hide());
    EXPECT_FALSE(b.shown());
}

TEST(OverlayLayer, AHideAlwaysLeavesTheGameUngated) {
    Book b;
    ASSERT_TRUE(b.create());
    ASSERT_TRUE(b.present());
    ASSERT_TRUE(b.show());
    EXPECT_TRUE(b.gate(true));
    EXPECT_TRUE(b.hide());
    EXPECT_FALSE(b.gateClosed());

    // Gated while still hidden (the pause comes before the raise's first frame, overlayShow), then
    // closed before it showed (a map with nothing to map): the hide still tells the hook.
    EXPECT_TRUE(b.gate(true));
    EXPECT_FALSE(b.shown());
    EXPECT_TRUE(b.hide());
    EXPECT_FALSE(b.gateClosed());
}

TEST(OverlayLayer, TheGateNeedsALayerAndAChange) {
    Book b;
    EXPECT_FALSE(b.gate(true));      // no layer: no connection to send `pause on` through
    EXPECT_FALSE(b.gateClosed());
    ASSERT_TRUE(b.create());
    EXPECT_TRUE(b.gate(true));
    EXPECT_FALSE(b.gate(true));      // already closed: one `pause on` per pause
    EXPECT_TRUE(b.gateClosed());
    EXPECT_TRUE(b.gate(false));
    EXPECT_FALSE(b.gate(false));
    EXPECT_FALSE(b.gateClosed());
    EXPECT_TRUE(b.gate(true));
    EXPECT_TRUE(b.destroy());        // destroy opens it with the layer
    EXPECT_FALSE(b.gateClosed());
}

TEST(OverlayLayer, OpacityChangesOnlyOnALayer) {
    Book b;
    ASSERT_TRUE(b.create());
    EXPECT_FALSE(b.setOpaque(false));   // made translucent
    EXPECT_TRUE(b.setOpaque(true));     // the overlay as the launcher (wallpaper)
    EXPECT_TRUE(b.opaque());
    EXPECT_FALSE(b.setOpaque(true));
    EXPECT_TRUE(b.setOpaque(false));    // the scrim over a game
    EXPECT_FALSE(b.opaque());
    ASSERT_TRUE(b.destroy());
    ASSERT_TRUE(b.create());
    EXPECT_FALSE(b.opaque());           // a new layer is translucent again
}

TEST(OverlayLayer, TheSeamCarriesNoPlatformType) {
    // Plain values and void* only: shared code and every platform include the header unchanged.
    EXPECT_TRUE(std::is_standard_layout<Spec>::value);
    EXPECT_TRUE(std::is_standard_layout<Created>::value);
    const Spec spec;
    EXPECT_EQ(spec.width, 0);
    EXPECT_EQ(spec.composer, nullptr);
    EXPECT_FALSE(spec.voteFrameRate);
    const Created made;
    EXPECT_EQ(made.window, nullptr);
    EXPECT_EQ(made.native, nullptr);
    const Gate none;
    EXPECT_FALSE(static_cast<bool>(none));   // an empty Gate: no gate (Android, or no layer)
}
