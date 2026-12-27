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

    /** A lost context's frames take milliseconds, so a GL thread this long in one is held in its swap. */
    static final long FREE_NANOS = 250_000_000L;

    /**
     * Forcing a new context pauses the GLSurfaceView, which waits for the GL thread with no limit. So only
     * while that thread is coming round: its last frame began less than FREE_NANOS ago (SINCEFRAME). That it
     * has begun one since the loss is not enough: the swap lets a frame or two through while the window has
     * free buffers, then holds the thread, and the UI thread would be stuck with it. Nor while the app is
     * paused: the forced resume would draw behind its back.
     */
    static int afterLoss(boolean newContext, boolean gone, boolean paused, long sinceFrame) {
        if (newContext || gone) {
            return DONE;
        }
        return paused || sinceFrame >= FREE_NANOS ? WAIT : FORCE;
    }

    /** ui-freeze: how long the GL thread gets to leave the mode before; a hang may hold it for good. */
    static final int FREEZE_WAIT_MS = 10_000;

    /**
     * Whether the UI thread may freeze now, WAITED ms after ui-freeze was picked. The screen keeps its last
     * status for good, so not while that still says the GL thread is in the mode before (REQUESTWAITS).
     */
    static boolean mayFreeze(boolean requestWaits, int waited) {
        return !requestWaits || waited >= FREEZE_WAIT_MS;
    }
}
