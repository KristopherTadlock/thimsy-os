package org.thimsy.gpulocktest;

import android.opengl.GLES30;
import android.opengl.GLES32;
import android.opengl.GLSurfaceView;
import android.util.Log;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayDeque;

import javax.microedition.khronos.egl.EGL10;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.egl.EGLContext;
import javax.microedition.khronos.egl.EGLDisplay;
import javax.microedition.khronos.opengles.GL10;

/**
 * The GL thread's side of the test. Every method here except the setters runs on GLSurfaceView's
 * GL thread; the UI thread only calls request() and writes resumes and pausing, and reads the
 * volatile counters for the status line.
 *
 * One fragment shader serves every mode: a loop of uIters steps whose exit test (a < uExit) reads
 * a uniform, so the compiler can neither unroll nor drop it. uExit is always -1 and a stays in
 * [0, 1) (or NaN), so the exit is never taken: the loop runs uIters times. The integers are highp:
 * ES 3's fragment default is mediump, which may be 16 bits, where 2^31 - 1 is no longer 2^31 - 1.
 *
 * Whether the GPU really runs a draw to its end is measured, not assumed: HANG logs when the GPU
 * finished each draw (a fence per draw), STALL reads back a pixel to see whether its draw wrote,
 * and PROBE times draws of growing length offscreen and says where the driver stops them.
 */
final class GpuRenderer implements GLSurfaceView.Renderer {
    static final String TAG = Main.TAG;

    /** Called on the GL thread. */
    interface Listener {
        /** STALL: the hang draw is submitted and the GL thread is about to wait on its fence. */
        void onStallSubmitted();

        /** The context reports a reset (GL_CONTEXT_LOST, glGetGraphicsResetStatus). */
        void onContextLost();
    }

    static final int IDLE = 0, HOG = 1, HANG = 2, STALL = 3, PROBE = 4;
    static final String[] MODE_NAMES = {"idle", "hog", "hang", "stall", "probe"};

    /** HANG and STALL: the loop bound, 2^31 - 1. */
    static final int HANG_ITERATIONS = 0x7fffffff;
    /** HOG: N is tuned until one draw takes about this long. */
    static final double TARGET_MS = 300;
    static final int FIRST_ITERATIONS = 256;
    static final int MAX_ITERATIONS = 1 << 30;
    /** The exit bound: never reached (the shader's value stays in [0, 1)). */
    static final float NEVER = -1f;
    static final int GL_CONTEXT_LOST = 0x0507;

    /** PROBE: the offscreen target's side, small so that long draws stay affordable. */
    static final int PROBE_SIZE = 64;
    /** PROBE: the first loop bound; each draw doubles it, up to HANG_ITERATIONS. */
    static final int PROBE_FIRST = 1 << 10;
    /** PROBE: a complete draw this much faster than the smaller draws' rate predicts is noted. */
    static final double PROBE_CUT_RATIO = 0.5;
    /** PROBE: a draw still running after this long is reported as a lock (and waited on). */
    static final long PROBE_LOCK_MS = 30_000;
    /** HANG: draws whose completion is still watched; older ones are dropped unwatched. */
    static final int HANG_MAX_PENDING = 64;
    /** STALL: the colour cleared to before each draw (magenta), to see whether the draw wrote. */
    static final float[] MARKER = {1f, 0f, 1f, 1f};

    private static final String VERTEX =
            "#version 300 es\n"
            // One triangle that covers the screen, from gl_VertexID alone (no buffers).
            + "void main() {\n"
            + "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
            + "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
            + "}\n";

    private static final String FRAGMENT =
            "#version 300 es\n"
            + "precision highp float;\n"
            + "precision highp int;\n"
            + "uniform int uIters;\n"
            + "uniform float uExit;\n"
            + "uniform float uSeed;\n"
            + "uniform float uTag;\n"
            + "out vec4 color;\n"
            + "void main() {\n"
            + "  float a = fract(gl_FragCoord.x * 0.00731 + uSeed);\n"
            + "  float b = fract(gl_FragCoord.y * 0.00577 + uSeed * 0.5);\n"
            + "  for (int i = 0; i < uIters; i++) {\n"
            + "    a = fract(sin(a * 12.9898 + b * 78.233) * 43758.5453);\n"
            + "    b = fract(b + a * 0.6180339);\n"
            + "    if (a < uExit) break;\n"
            + "  }\n"
            // Blue is the draw's tag: a pixel left over from an earlier draw has another one.
            + "  color = vec4(a, b, uTag, 1.0);\n"
            + "}\n";

    private final Listener listener;
    final ContextFactory contextFactory = new ContextFactory();

    // Written by the UI thread.
    /** The mode asked for, in a new array for each request, so asking for the same one again shows. */
    private volatile int[] request = {IDLE};
    /** Main.onResume counts these: a new context right after a resume is not a context loss. */
    volatile int resumes;

    // Read by the UI thread for the status line, some by Main's watch thread.
    /** The request the running mode came from; the GL thread takes a new one when it begins a frame. */
    private volatile int[] requestSeen = request;
    volatile long frames;
    volatile double lastDrawMs;
    volatile int iterations = FIRST_ITERATIONS;
    volatile boolean tuning;
    volatile int contexts;
    volatile int contextLosses;
    volatile int glErrors;
    volatile long lastFrameNanos;
    volatile int mode = IDLE;
    /** PROBE: the result so far, for the status line. */
    volatile String probeResult = "";
    /** HANG: how long after its submit the GPU finished the last draw it finished (-1: none yet). */
    volatile double lastGpuDoneMs = -1;
    /** HANG: draws submitted that the GPU has not been seen to finish. */
    volatile int pendingDraws;
    /** HANG: when the oldest of those was submitted (System.nanoTime), 0 if none; the UI thread ages it. */
    volatile long oldestPendingNanos;

    // GL thread only.
    private int resumesSeen;
    private int program, uIters, uExit, uSeed, uTag;
    /** The tag (1 to 250) the last draw wrote in blue; a pixel with another one is not its. */
    private int tag = 1;
    private boolean warmup;
    private boolean resetStatusUsable;
    private boolean lossReported;
    private long prevFrameNanos;
    private long lastLogNanos;
    private long lastErrorLogNanos;
    private int surfaceWidth = 1, surfaceHeight = 1;
    /** HANG: {fence, draw number, submit time in ns} per draw not yet seen finished. */
    private final ArrayDeque<long[]> hangFences = new ArrayDeque<>();
    private long hangFinished;
    private boolean hangStuckLogged;
    private int probeFbo, probeTex;
    private int probeN;
    private boolean probeDone;
    /** PROBE: ms per loop step, from the largest draw so far that wrote every pixel in 20 ms or more. */
    private double probeMsPerStep;

    GpuRenderer(Listener listener) {
        this.listener = listener;
    }

    /** UI thread: starts a mode; the one running starts afresh (a finished probe runs again). */
    void request(int newMode) {
        request = new int[] {newMode};
    }

    /** Whether the GL thread has yet to take the last request: it is still in a frame of `mode`. */
    boolean requestWaits() {
        return request != requestSeen;
    }

    @Override
    public void onSurfaceCreated(GL10 unused, EGLConfig config) {
        // A new EGL context: the first one, one after a pause, or one GLSurfaceView made because
        // eglSwapBuffers said EGL_CONTEXT_LOST. The old programs went with the old context.
        int n = ++contexts;
        if (n > 1) {
            if (resumes != resumesSeen) {
                Log.i(TAG, "new EGL context #" + n + " after a pause");
            } else {
                if (!lossReported) {
                    contextLosses++;
                }
                Log.w(TAG, "context loss: new EGL context #" + n + " without a pause (losses: "
                        + contextLosses + "); recreating the programs");
            }
        }
        resumesSeen = resumes;
        lossReported = false;
        // The old context's fences and offscreen target went with it (so no fence is deleted here).
        hangFences.clear();
        resetHangWatch();
        probeFbo = 0;
        probeTex = 0;
        program = buildProgram();
        if (program != 0) {
            uIters = GLES30.glGetUniformLocation(program, "uIters");
            uExit = GLES30.glGetUniformLocation(program, "uExit");
            uSeed = GLES30.glGetUniformLocation(program, "uSeed");
            uTag = GLES30.glGetUniformLocation(program, "uTag");
        }
        int[] version = new int[2];
        GLES30.glGetIntegerv(GLES30.GL_MAJOR_VERSION, version, 0);
        GLES30.glGetIntegerv(GLES30.GL_MINOR_VERSION, version, 1);
        resetStatusUsable = contextFactory.robust
                && (version[0] > 3 || (version[0] == 3 && version[1] >= 2));
        Log.i(TAG, "context #" + n + ": " + GLES30.glGetString(GLES30.GL_RENDERER) + ", "
                + GLES30.glGetString(GLES30.GL_VERSION) + (contextFactory.robust
                ? ", lose-context-on-reset" : ", no reset notification"));
        drainErrors();
        prevFrameNanos = 0;
        // A tuning draw timed on this new context would include the compile: skip one.
        warmup = true;
    }

    @Override
    public void onSurfaceChanged(GL10 unused, int width, int height) {
        GLES30.glViewport(0, 0, width, height);
        surfaceWidth = Math.max(1, width);
        surfaceHeight = Math.max(1, height);
        Log.i(TAG, "surface " + width + "x" + height);
    }

    @Override
    public void onDrawFrame(GL10 unused) {
        long now = System.nanoTime();
        lastFrameNanos = now;
        resumesSeen = resumes;
        int[] want = request;
        if (want != requestSeen) {
            requestSeen = want;
            enter(want[0]);
        }
        if (lossReported) {
            // A dead context ends every draw at once: nothing measured on it means anything. The swap
            // after this frame (or Main, a second after the loss) brings a new one.
            logEverySecond(now, "the context is lost: nothing is drawn until there is a new one");
            return;
        }
        if (program == 0 || mode == IDLE) {
            GLES30.glClearColor(0.05f, 0.05f, 0.12f, 1f);
            GLES30.glClear(GLES30.GL_COLOR_BUFFER_BIT);
            if (mode == IDLE) {
                return;
            }
            logEverySecond(now, "no program (see the shader log above)");
            return;
        }
        switch (mode) {
            case HOG:
                hog(now);
                break;
            case HANG:
                hang(now);
                break;
            case STALL:
                stallForever();
                break;
            case PROBE:
                probe(now);
                break;
            default:
                break;
        }
        checkErrors(now);
    }

    private void enter(int newMode) {
        mode = newMode;
        prevFrameNanos = 0;
        lastDrawMs = 0;
        Log.i(TAG, "GL thread: mode " + MODE_NAMES[newMode]);
        resetHangWatch();
        if (newMode == HOG) {
            iterations = FIRST_ITERATIONS;
            tuning = true;
            warmup = true;
        } else if (newMode == HANG || newMode == STALL) {
            iterations = HANG_ITERATIONS;
            tuning = false;
        } else if (newMode == PROBE) {
            probeN = PROBE_FIRST;
            probeDone = false;
            probeMsPerStep = 0;
            iterations = PROBE_FIRST;
            tuning = false;
            probeResult = "probing...";
        }
    }

    /**
     * HOG: while tuning, one draw per frame timed with glFinish, doubling N until a draw takes
     * about TARGET_MS (then one proportional step). After that no glFinish: each frame submits a
     * draw and swaps, so the GPU queue stays full and the GL thread only waits on the buffer queue.
     */
    private void hog(long now) {
        if (tuning) {
            long t0 = System.nanoTime();
            draw(iterations);
            GLES30.glFinish();
            double ms = (System.nanoTime() - t0) / 1e6;
            lastDrawMs = ms;
            frames++;
            if (warmup) {
                warmup = false;
                return;
            }
            int n = iterations;
            if (ms < TARGET_MS / 2 && n <= MAX_ITERATIONS / 2) {
                iterations = n * 2;
                Log.i(TAG, String.format("hog: tuning: N=%d took %.1f ms; trying N=%d", n, ms, n * 2));
            } else {
                long scaled = ms > 0 ? Math.round(n * TARGET_MS / ms) : n;
                iterations = (int) Math.max(1, Math.min(MAX_ITERATIONS, scaled));
                tuning = false;
                Log.i(TAG, String.format("hog: tuned N=%d (N=%d took %.1f ms; target %.0f ms)",
                        iterations, n, ms, TARGET_MS));
            }
            return;
        }
        draw(iterations);
        frames++;
        if (prevFrameNanos != 0) {
            // With the queue full, the time between frames is the time the GPU takes per draw.
            lastDrawMs = (now - prevFrameNanos) / 1e6;
        }
        prevFrameNanos = now;
        logEverySecond(now, "");
    }

    /**
     * HANG: every frame submits a draw that loops 2^31 - 1 times. The GL thread blocks wherever
     * the driver makes it wait (the swap, the next dequeue); when the driver hard-stops or resets
     * the job, the next frame submits another. On a lost context GLSurfaceView makes a new one
     * and onSurfaceCreated rebuilds the program, so it goes on.
     */
    private void hang(long now) {
        boolean slow = false;
        if (prevFrameNanos != 0) {
            // How long the previous hang frame held the GL thread.
            lastDrawMs = (now - prevFrameNanos) / 1e6;
            slow = lastDrawMs > 1000;
        }
        prevFrameNanos = now;
        draw(HANG_ITERATIONS);
        frames++;
        watchHangDraw(now);
        if (slow || now - lastLogNanos >= 1_000_000_000L) {
            lastLogNanos = now;
            Log.i(TAG, String.format("hang: draw #%d submitted (loop bound 0x%x); previous frame %.1f ms; %s",
                    frames, HANG_ITERATIONS, lastDrawMs, hangGpuNote()));
        }
    }

    /** HANG: forgets the draws watched so far, so a new run or context does not report them as its own. */
    private void resetHangWatch() {
        for (long[] f : hangFences) {
            GLES30.glDeleteSync(f[0]);
        }
        hangFences.clear();
        pendingDraws = 0;
        oldestPendingNanos = 0;
        lastGpuDoneMs = -1;
        hangFinished = 0;
        hangStuckLogged = false;
    }

    /** Whether glClientWaitSync's answer says the draw has ended; a wait that failed says nothing. */
    private static boolean signalled(int result) {
        return result == GLES30.GL_ALREADY_SIGNALED || result == GLES30.GL_CONDITION_SATISFIED;
    }

    /**
     * HANG: puts a fence after the draw just submitted and polls the earlier ones without waiting,
     * so the log says whether (and how soon) each "endless" draw was seen finished. A fence signals
     * when its job ends for any reason, a stop or a fault too, so "finished" doesn't mean the loop
     * ran; the time is an upper bound (the next frame's poll sees it). A stuck GPU holds the GL
     * thread in the swap, so the UI thread shows the age of the oldest draw not seen finished.
     */
    private void watchHangDraw(long now) {
        long fence = GLES30.glFenceSync(GLES30.GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        if (fence != 0) {
            hangFences.addLast(new long[] {fence, frames, now});
        }
        while (!hangFences.isEmpty()) {
            long[] f = hangFences.peekFirst();
            if (!signalled(GLES30.glClientWaitSync(f[0], 0, 0))) {
                break;
            }
            hangFences.removeFirst();
            GLES30.glDeleteSync(f[0]);
            hangFinished = f[1];
            lastGpuDoneMs = (System.nanoTime() - f[2]) / 1e6;
        }
        while (hangFences.size() > HANG_MAX_PENDING) {
            GLES30.glDeleteSync(hangFences.removeFirst()[0]);
        }
        pendingDraws = hangFences.size();
        long[] oldest = hangFences.peekFirst();
        oldestPendingNanos = oldest == null ? 0 : oldest[2];
        if (oldest != null && now - oldest[2] > 2_000_000_000L && !hangStuckLogged) {
            hangStuckLogged = true;
            Log.w(TAG, String.format("hang: draw #%d not seen finished %.1f s after its submit", oldest[1],
                    (now - oldest[2]) / 1e9));
        }
    }

    private String hangGpuNote() {
        if (hangFinished == 0) {
            long[] f = hangFences.peekFirst();
            return f == null ? "no draw finished yet"
                    : String.format("no draw finished yet (the oldest, #%d, %.1f s ago)",
                            f[1], (System.nanoTime() - f[2]) / 1e9);
        }
        return String.format("draw #%d was seen finished within %.1f ms of its submit%s; %d draws pending",
                hangFinished, lastGpuDoneMs, lastGpuDoneMs < 60_000
                        ? " (its loop alone would take hours: its job ended early)" : "",
                pendingDraws);
    }

    /**
     * STALL: one hang draw, then glClientWaitSync on its fence with GL_TIMEOUT_IGNORED. The GL
     * thread does not go back to GLSurfaceView, so events queued to it never run: the UI thread
     * is told (onStallSubmitted) and waits on one. If the driver ends the job and the wait
     * returns, it submits another hang draw and waits again. Only a lost context makes it return:
     * nothing hangs the GPU on one, and GLSurfaceView makes the next, whose first frame stalls again
     * (the UI thread's event may run in between; Main then waits on another).
     */
    private void stallForever() {
        boolean told = false;
        while (true) {
            clearToMarker();
            draw(HANG_ITERATIONS);
            frames++;
            long fence = GLES30.glFenceSync(GLES30.GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
            GLES30.glFlush();
            if (!told) {
                told = true;
                Log.i(TAG, "stall: hang draw submitted; the GL thread now waits on its fence with "
                        + "GL_TIMEOUT_IGNORED");
                listener.onStallSubmitted();
            }
            long t0 = System.nanoTime();
            int result = fence == 0 ? GLES30.GL_WAIT_FAILED : GLES30.glClientWaitSync(fence,
                    GLES30.GL_SYNC_FLUSH_COMMANDS_BIT, GLES30.GL_TIMEOUT_IGNORED);
            if (!signalled(result)) {
                GLES30.glFinish();   // the fence cannot be waited on: this waits for the draw too
            }
            double ms = (System.nanoTime() - t0) / 1e6;
            lastDrawMs = ms;
            if (fence != 0) {
                GLES30.glDeleteSync(fence);
            }
            // The driver may report a reset only once, so it is noted here, not left to checkErrors.
            int error = GLES30.glGetError();
            int reset = resetStatus();
            String centre = centreNote();
            if (reset != GLES30.GL_NO_ERROR || error == GL_CONTEXT_LOST) {
                contextLost(String.format("reset status 0x%x, GL error 0x%x after the stall draw", reset, error));
            }
            Log.w(TAG, String.format("stall: glClientWaitSync returned 0x%x after %.1f ms "
                    + "(glGetError 0x%x, reset status 0x%x); %s; %s", result, ms, error, reset, centre,
                    lossReported ? "stalling again on the next context" : "submitting another hang draw"));
            if (ms < 100) {
                // A draw that ends at once: don't spin.
                sleep(1000);
            }
            if (lossReported) {
                return;
            }
        }
    }

    private void clearToMarker() {
        GLES30.glClearColor(MARKER[0], MARKER[1], MARKER[2], MARKER[3]);
        GLES30.glClear(GLES30.GL_COLOR_BUFFER_BIT);
    }

    /**
     * STALL: whether the draw wrote the centre pixel. Blue holds each draw's own tag, so a pixel left
     * by an earlier draw (or the clear) is never taken for this one's: on a tiler a stopped job
     * leaves the tiles it never reached as they were.
     */
    private String centreNote() {
        ByteBuffer px = ByteBuffer.allocateDirect(4).order(ByteOrder.nativeOrder());
        GLES30.glReadPixels(surfaceWidth / 2, surfaceHeight / 2, 1, 1, GLES30.GL_RGBA,
                GLES30.GL_UNSIGNED_BYTE, px);
        int error = GLES30.glGetError();
        if (error != GLES30.GL_NO_ERROR) {
            if (error == GL_CONTEXT_LOST) {
                contextLost("glReadPixels after the stall draw says GL_CONTEXT_LOST");
            }
            return String.format("centre pixel not read (GL error 0x%x)", error);
        }
        int r = px.get(0) & 0xff, g = px.get(1) & 0xff, b = px.get(2) & 0xff;
        return String.format("centre pixel (%d, %d, %d): %s", r, g, b, b == tag
                ? "this draw's tag, so it wrote there"
                : "not this draw's tag (" + tag + "), so it never wrote there");
    }

    /**
     * PROBE: one draw per frame into a PROBE_SIZE square offscreen target cleared to transparent
     * black, its loop bound doubling from PROBE_FIRST to 2^31 - 1. Each draw is waited on (a fence)
     * and read back: how long it took, and how many pixels it wrote (the shader writes alpha 1).
     * The smaller draws give the GPU's rate; a draw that writes fewer pixels, or a context reset,
     * means the driver cut it short, and the log says at what length (a complete draw that ends
     * sooner than the rate predicts is only logged as quicker). Fewer pixels with a GL error and no
     * reset are no answer: the draw or the readback may have been refused. A
     * draw still running after PROBE_LOCK_MS is a real lock: the GL thread keeps waiting on it.
     */
    private void probe(long now) {
        if (probeDone) {
            GLES30.glClearColor(0.05f, 0.05f, 0.12f, 1f);
            GLES30.glClear(GLES30.GL_COLOR_BUFFER_BIT);
            return;
        }
        // Draws submitted before (hang's, hog's, or a probe draw a pause left) may still run, or have
        // lost the context: neither may count as this draw's time or reset.
        if (!waitForEarlierDraws()) {
            return;
        }
        checkErrors(now);
        if (lossReported) {
            return;
        }
        if (probeFbo == 0 && !makeProbeTarget()) {
            probeDone = true;
            probeResult = "no offscreen target (see the log)";
            return;
        }
        final int n = probeN;
        final int total = PROBE_SIZE * PROBE_SIZE;
        iterations = n;
        GLES30.glBindFramebuffer(GLES30.GL_FRAMEBUFFER, probeFbo);
        GLES30.glViewport(0, 0, PROBE_SIZE, PROBE_SIZE);
        GLES30.glClearColor(0f, 0f, 0f, 0f);
        GLES30.glClear(GLES30.GL_COLOR_BUFFER_BIT);
        long t0 = System.nanoTime();
        draw(n);
        long fence = GLES30.glFenceSync(GLES30.GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        GLES30.glFlush();
        int result = waitProbe(fence, n, t0);
        double ms = (System.nanoTime() - t0) / 1e6;
        if (fence != 0) {
            GLES30.glDeleteSync(fence);
        }
        if (result == ABANDONED) {
            // Paused mid-draw: this length is tried again, once the draw left here has ended.
            GLES30.glBindFramebuffer(GLES30.GL_FRAMEBUFFER, 0);
            GLES30.glViewport(0, 0, surfaceWidth, surfaceHeight);
            Log.i(TAG, String.format("probe: N=%d left after %.0f ms (the app is pausing); tried again", n, ms));
            return;
        }
        int written = countWritten();
        int reset = resetStatus();
        int error = GLES30.glGetError();
        if (error != GLES30.GL_NO_ERROR) {
            glErrors++;
        }
        if (reset == GLES30.GL_NO_ERROR && error == GL_CONTEXT_LOST) {
            reset = error;   // lost, though no status says why
        }
        if (reset != GLES30.GL_NO_ERROR) {
            contextLost(String.format("reset status 0x%x after the probe draw of N=%d", reset, n));
        }
        GLES30.glBindFramebuffer(GLES30.GL_FRAMEBUFFER, 0);
        GLES30.glViewport(0, 0, surfaceWidth, surfaceHeight);
        GLES30.glClearColor(0.05f, 0.05f, 0.12f, 1f);
        GLES30.glClear(GLES30.GL_COLOR_BUFFER_BIT);
        lastDrawMs = ms;
        frames++;
        double expected = probeMsPerStep > 0 ? probeMsPerStep * n : -1;
        boolean short_ = expected > 50 && ms < expected * PROBE_CUT_RATIO;
        Log.i(TAG, String.format("probe: N=%d took %.1f ms%s, wrote %d of %d pixels (fence 0x%x, "
                + "reset status 0x%x, GL error 0x%x)%s", n, ms,
                expected > 0 ? String.format(" (the smaller draws' rate predicts %.0f ms)", expected) : "",
                written, total, result, reset, error,
                short_ && written == total ? "; quicker than predicted but complete (the GPU clock may have risen)" : ""));
        if (written < total && error != GLES30.GL_NO_ERROR && reset == GLES30.GL_NO_ERROR) {
            probeDone = true;
            probeResult = String.format("no answer: the draw of N=%d ended in GL error 0x%x after %.0f ms, "
                    + "with %d of %d pixels read back", n, error, ms, written, total);
            Log.w(TAG, "probe: " + probeResult);
            return;
        }
        if (written < total || reset != GLES30.GL_NO_ERROR) {
            probeDone = true;
            probeResult = String.format("the draw of N=%d stopped after %.0f ms with %d of %d pixels "
                    + "written%s (the rate of smaller draws predicts %s)", n, ms, written, total,
                    reset != GLES30.GL_NO_ERROR ? String.format(", reset status 0x%x", reset) : "",
                    expected > 0 ? String.format("%.0f ms", expected) : "nothing yet");
            Log.w(TAG, "probe: " + probeResult);
            return;
        }
        if (ms >= 20) {
            probeMsPerStep = ms / n;
        }
        if (n == HANG_ITERATIONS) {
            probeDone = true;
            probeResult = String.format("every draw ran to its end, up to N=2^31-1 (%.1f s)", ms / 1000);
            Log.w(TAG, "probe: " + probeResult);
            return;
        }
        probeN = n >= (1 << 30) ? HANG_ITERATIONS : n * 2;
        probeResult = String.format("N=%d ran to its end in %.0f ms; next N=%d", n, ms, probeN);
    }

    /** PROBE: waits on the draw's fence, logging every 5 s, and once as a lock after PROBE_LOCK_MS. */
    static final int ABANDONED = -1;
    /** Main sets this before GLSurfaceView.onPause, so a long probe draw does not hold the pause. */
    volatile boolean pausing;

    /**
     * PROBE: waits until the GPU has ended everything submitted so far. False: the app is pausing, so
     * it did not wait to the end.
     */
    private boolean waitForEarlierDraws() {
        long t0 = System.nanoTime();
        long fence = GLES30.glFenceSync(GLES30.GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        int r = GLES30.GL_WAIT_FAILED;
        boolean logged = false;
        while (fence != 0) {
            r = GLES30.glClientWaitSync(fence, GLES30.GL_SYNC_FLUSH_COMMANDS_BIT, 100_000_000L);
            if (r != GLES30.GL_TIMEOUT_EXPIRED || pausing) {
                break;
            }
            if (!logged && System.nanoTime() - t0 > 2_000_000_000L) {
                logged = true;
                probeResult = "waiting for earlier draws, which still hold the GPU";
                Log.i(TAG, "probe: " + probeResult);
            }
        }
        if (fence != 0) {
            GLES30.glDeleteSync(fence);
        }
        if (r == GLES30.GL_TIMEOUT_EXPIRED) {
            return false;
        }
        if (!signalled(r)) {
            GLES30.glFinish();
        }
        if (logged) {
            probeResult = "probing...";
        }
        return true;
    }

    private int waitProbe(long fence, int n, long t0) {
        long nextLog = 5_000;
        boolean lockLogged = false;
        while (true) {
            int r = fence == 0 ? GLES30.GL_WAIT_FAILED
                    : GLES30.glClientWaitSync(fence, GLES30.GL_SYNC_FLUSH_COMMANDS_BIT, 100_000_000L);
            if (r != GLES30.GL_TIMEOUT_EXPIRED) {
                if (!signalled(r)) {
                    // The time is still the draw's, but nothing is logged meanwhile.
                    Log.w(TAG, String.format("probe: N=%d has no fence to wait on (0x%x): glFinish waits", n, r));
                    GLES30.glFinish();
                }
                return r;
            }
            if (pausing) {
                return ABANDONED;
            }
            long ms = (System.nanoTime() - t0) / 1_000_000L;
            lastDrawMs = ms;
            if (ms >= PROBE_LOCK_MS && !lockLogged) {
                lockLogged = true;
                probeResult = String.format("the draw of N=%d has held the GPU for %d s and is still "
                        + "running: a real lock (waiting on it)", n, ms / 1000);
                Log.w(TAG, "probe: " + probeResult);
            } else if (ms >= nextLog) {
                Log.i(TAG, String.format("probe: N=%d still running after %.0f s", n, ms / 1000.0));
            }
            while (nextLog <= ms) {
                nextLog += 5_000;
            }
        }
    }

    private boolean makeProbeTarget() {
        int[] id = new int[1];
        GLES30.glGenTextures(1, id, 0);
        probeTex = id[0];
        GLES30.glBindTexture(GLES30.GL_TEXTURE_2D, probeTex);
        GLES30.glTexStorage2D(GLES30.GL_TEXTURE_2D, 1, GLES30.GL_RGBA8, PROBE_SIZE, PROBE_SIZE);
        GLES30.glGenFramebuffers(1, id, 0);
        probeFbo = id[0];
        GLES30.glBindFramebuffer(GLES30.GL_FRAMEBUFFER, probeFbo);
        GLES30.glFramebufferTexture2D(GLES30.GL_FRAMEBUFFER, GLES30.GL_COLOR_ATTACHMENT0,
                GLES30.GL_TEXTURE_2D, probeTex, 0);
        int status = GLES30.glCheckFramebufferStatus(GLES30.GL_FRAMEBUFFER);
        GLES30.glBindFramebuffer(GLES30.GL_FRAMEBUFFER, 0);
        if (status != GLES30.GL_FRAMEBUFFER_COMPLETE) {
            Log.e(TAG, String.format("probe: offscreen target incomplete (0x%x)", status));
            probeFbo = 0;
            return false;
        }
        return true;
    }

    /**
     * PROBE: the pixels of the offscreen target this draw wrote: alpha 255 (the clear left 0) and
     * blue this draw's tag (a tile the draw never reached may keep an earlier draw's pixels).
     */
    private int countWritten() {
        ByteBuffer px = ByteBuffer.allocateDirect(PROBE_SIZE * PROBE_SIZE * 4).order(ByteOrder.nativeOrder());
        GLES30.glReadPixels(0, 0, PROBE_SIZE, PROBE_SIZE, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, px);
        int written = 0;
        for (int i = 3; i < PROBE_SIZE * PROBE_SIZE * 4; i += 4) {
            if ((px.get(i) & 0xff) == 255 && (px.get(i - 1) & 0xff) == tag) {
                written++;
            }
        }
        return written;
    }

    private int resetStatus() {
        return resetStatusUsable ? GLES32.glGetGraphicsResetStatus() : GLES30.GL_NO_ERROR;
    }

    private void draw(int n) {
        GLES30.glUseProgram(program);
        GLES30.glUniform1i(uIters, n);
        GLES30.glUniform1f(uExit, NEVER);
        GLES30.glUniform1f(uSeed, (frames % 1000) * 0.001f);
        tag = tag % 250 + 1;
        GLES30.glUniform1f(uTag, tag / 255f);
        GLES30.glDrawArrays(GLES30.GL_TRIANGLES, 0, 3);
    }

    private void logEverySecond(long now, String note) {
        if (now - lastLogNanos < 1_000_000_000L) {
            return;
        }
        lastLogNanos = now;
        Log.i(TAG, String.format("%s: frame %d, per-draw %.1f ms, N=%d%s", MODE_NAMES[mode], frames,
                lastDrawMs, iterations, note.isEmpty() ? "" : "; " + note));
    }

    private void checkErrors(long now) {
        for (int i = 0; i < 16; i++) {
            int error = GLES30.glGetError();
            if (error == GLES30.GL_NO_ERROR) {
                break;
            }
            glErrors++;
            if (error == GL_CONTEXT_LOST) {
                contextLost("glGetError says GL_CONTEXT_LOST");
                break;
            }
            if (now - lastErrorLogNanos >= 1_000_000_000L) {
                lastErrorLogNanos = now;
                Log.w(TAG, String.format("GL error 0x%x (errors so far: %d)", error, glErrors));
            }
        }
        if (resetStatusUsable) {
            int status = GLES32.glGetGraphicsResetStatus();
            if (status != GLES30.GL_NO_ERROR) {
                contextLost(String.format("glGetGraphicsResetStatus 0x%x", status));
            }
        }
    }

    private void contextLost(String why) {
        if (lossReported) {
            return;
        }
        lossReported = true;
        contextLosses++;
        Log.w(TAG, "context loss: " + why + " (losses: " + contextLosses
                + "); waiting for a new context");
        listener.onContextLost();
    }

    private void drainErrors() {
        for (int i = 0; i < 16 && GLES30.glGetError() != GLES30.GL_NO_ERROR; i++) {
            // Errors from before this context's first frame are not the test's.
        }
    }

    private static int buildProgram() {
        int vs = compile(GLES30.GL_VERTEX_SHADER, VERTEX);
        int fs = compile(GLES30.GL_FRAGMENT_SHADER, FRAGMENT);
        if (vs == 0 || fs == 0) {
            return 0;
        }
        int p = GLES30.glCreateProgram();
        GLES30.glAttachShader(p, vs);
        GLES30.glAttachShader(p, fs);
        GLES30.glLinkProgram(p);
        GLES30.glDeleteShader(vs);
        GLES30.glDeleteShader(fs);
        int[] ok = new int[1];
        GLES30.glGetProgramiv(p, GLES30.GL_LINK_STATUS, ok, 0);
        if (ok[0] == 0) {
            Log.e(TAG, "link failed: " + GLES30.glGetProgramInfoLog(p));
            GLES30.glDeleteProgram(p);
            return 0;
        }
        return p;
    }

    private static int compile(int type, String source) {
        int s = GLES30.glCreateShader(type);
        GLES30.glShaderSource(s, source);
        GLES30.glCompileShader(s);
        int[] ok = new int[1];
        GLES30.glGetShaderiv(s, GLES30.GL_COMPILE_STATUS, ok, 0);
        if (ok[0] == 0) {
            Log.e(TAG, (type == GLES30.GL_VERTEX_SHADER ? "vertex" : "fragment")
                    + " shader failed: " + GLES30.glGetShaderInfoLog(s));
            GLES30.glDeleteShader(s);
            return 0;
        }
        return s;
    }

    private static void sleep(long ms) {
        try {
            Thread.sleep(ms);
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
        }
    }

    /**
     * An ES 3 context that asks to be lost on a GPU reset (EGL_EXT_create_context_robustness)
     * when the driver offers it, so eglSwapBuffers says EGL_CONTEXT_LOST and GLSurfaceView makes
     * a new one; a plain ES 3 context otherwise. Destroying a dead context may fail: that is
     * logged, not thrown (GLSurfaceView's default factory would crash the app there).
     */
    static final class ContextFactory implements GLSurfaceView.EGLContextFactory {
        private static final int EGL_CONTEXT_CLIENT_VERSION = 0x3098;
        private static final int EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT = 0x3138;
        private static final int EGL_LOSE_CONTEXT_ON_RESET_EXT = 0x31BF;

        volatile boolean robust;

        @Override
        public EGLContext createContext(EGL10 egl, EGLDisplay display, EGLConfig config) {
            String extensions = egl.eglQueryString(display, EGL10.EGL_EXTENSIONS);
            if (extensions != null && extensions.contains("EGL_EXT_create_context_robustness")) {
                int[] attrs = {EGL_CONTEXT_CLIENT_VERSION, 3,
                        EGL_CONTEXT_OPENGL_RESET_NOTIFICATION_STRATEGY_EXT,
                        EGL_LOSE_CONTEXT_ON_RESET_EXT, EGL10.EGL_NONE};
                EGLContext context = egl.eglCreateContext(display, config, EGL10.EGL_NO_CONTEXT, attrs);
                if (context != null && context != EGL10.EGL_NO_CONTEXT) {
                    robust = true;
                    return context;
                }
                Log.w(TAG, String.format("no robust context (EGL error 0x%x); using a plain one",
                        egl.eglGetError()));
            }
            robust = false;
            int[] attrs = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL10.EGL_NONE};
            return egl.eglCreateContext(display, config, EGL10.EGL_NO_CONTEXT, attrs);
        }

        @Override
        public void destroyContext(EGL10 egl, EGLDisplay display, EGLContext context) {
            if (!egl.eglDestroyContext(display, context)) {
                Log.w(TAG, String.format("eglDestroyContext failed (EGL error 0x%x)", egl.eglGetError()));
            }
        }
    }
}
