package org.thimsy.gpulocktest;

/**
 * What the GL thread's silence means, from the time its last frame began. No Android classes, so a
 * plain JVM can test it (tests/unit/test_gpu_lock_test.py).
 *
 * HANG: when the GPU really is stuck, the GL thread is held in its frame or swap and can log nothing,
 * and the screen no longer changes. Main's watch thread, which neither the GPU nor the UI thread can
 * hold, calls tick() once a second and logs what it answers. It counts its own ticks, not the clock, so
 * the time the overlay kept the whole app suspended is not taken for a lock.
 */
final class GlThreadWatch {
    /** The first report, then one each EVERY_SECONDS; from LOCK_SECONDS on it is a real lock, as in PROBE. */
    static final int FIRST_SECONDS = 2, EVERY_SECONDS = 5, LOCK_SECONDS = 30;

    private long frame;
    private int seconds;

    /**
     * Once a second. WATCHING: a hang runs and the app is not paused. FRAMEBEGAN: when the last frame
     * began. Returns the seconds the GL thread has been in that frame when they are to be logged, else 0.
     */
    int tick(boolean watching, long frameBegan) {
        if (!watching || frameBegan == 0 || frameBegan != frame) {
            frame = watching ? frameBegan : 0;
            seconds = 0;
            return 0;
        }
        seconds++;
        return seconds == FIRST_SECONDS || seconds % EVERY_SECONDS == 0 ? seconds : 0;
    }

    /** After a lost context: nothing to do any more, look again in a second, or force a new context. */
    static final int DONE = 0, WAIT = 1, FORCE = 2;

    /**
     * Forcing a new context pauses the GLSurfaceView, which waits for the GL thread. So never while that
     * thread is still in the frame that found the loss (LOSTIN, its beginning; LASTFRAME is the newest
     * one's): it may be stuck in the swap, and the UI thread would be stuck with it. Nor while the app is
     * paused: the forced resume would draw behind its back.
     */
    static int afterLoss(boolean newContext, boolean gone, boolean paused, long lostIn, long lastFrame) {
        if (newContext || gone) {
            return DONE;
        }
        return paused || lastFrame == lostIn ? WAIT : FORCE;
    }
}
