package org.thimsy.gpulocktest;

import android.opengl.GLES30;
import android.opengl.GLES32;
import android.opengl.GLSurfaceView;
import android.util.Log;

import javax.microedition.khronos.egl.EGL10;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.egl.EGLContext;
import javax.microedition.khronos.egl.EGLDisplay;
import javax.microedition.khronos.opengles.GL10;

/**
 * The GL thread's side of the test. Every method here except the setters runs on GLSurfaceView's
 * GL thread; the UI thread only writes requestedMode and resumes, and reads the volatile counters
 * for the status line.
 *
 * One fragment shader serves every mode: a loop of uIters steps whose exit test (a < uExit) reads
 * a uniform, so the compiler can neither unroll nor drop it. uExit is always -1 and a stays in
 * [0, 1) (or NaN), so the exit is never taken: the loop runs uIters times.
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

    static final int IDLE = 0, HOG = 1, HANG = 2, STALL = 3;
    static final String[] MODE_NAMES = {"idle", "hog", "hang", "stall"};

    /** HANG and STALL: the loop bound, 2^31 - 1. */
    static final int HANG_ITERATIONS = 0x7fffffff;
    /** HOG: N is tuned until one draw takes about this long. */
    static final double TARGET_MS = 300;
    static final int FIRST_ITERATIONS = 256;
    static final int MAX_ITERATIONS = 1 << 30;
    /** The exit bound: never reached (the shader's value stays in [0, 1)). */
    static final float NEVER = -1f;
    static final int GL_CONTEXT_LOST = 0x0507;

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
            + "uniform int uIters;\n"
            + "uniform float uExit;\n"
            + "uniform float uSeed;\n"
            + "out vec4 color;\n"
            + "void main() {\n"
            + "  float a = fract(gl_FragCoord.x * 0.00731 + uSeed);\n"
            + "  float b = fract(gl_FragCoord.y * 0.00577 + uSeed * 0.5);\n"
            + "  for (int i = 0; i < uIters; i++) {\n"
            + "    a = fract(sin(a * 12.9898 + b * 78.233) * 43758.5453);\n"
            + "    b = fract(b + a * 0.6180339);\n"
            + "    if (a < uExit) break;\n"
            + "  }\n"
            + "  color = vec4(a, b, fract(a + b), 1.0);\n"
            + "}\n";

    private final Listener listener;
    final ContextFactory contextFactory = new ContextFactory();

    // Written by the UI thread.
    volatile int requestedMode = IDLE;
    /** Main.onResume counts these: a new context right after a resume is not a context loss. */
    volatile int resumes;

    // Read by the UI thread for the status line.
    volatile long frames;
    volatile double lastDrawMs;
    volatile int iterations = FIRST_ITERATIONS;
    volatile boolean tuning;
    volatile int contexts;
    volatile int contextLosses;
    volatile int glErrors;
    volatile long lastFrameNanos;
    volatile int mode = IDLE;

    // GL thread only.
    private int resumesSeen;
    private int program, uIters, uExit, uSeed;
    private boolean warmup;
    private boolean resetStatusUsable;
    private boolean lossReported;
    private long prevFrameNanos;
    private long lastLogNanos;
    private long lastErrorLogNanos;

    GpuRenderer(Listener listener) {
        this.listener = listener;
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
        program = buildProgram();
        if (program != 0) {
            uIters = GLES30.glGetUniformLocation(program, "uIters");
            uExit = GLES30.glGetUniformLocation(program, "uExit");
            uSeed = GLES30.glGetUniformLocation(program, "uSeed");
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
        Log.i(TAG, "surface " + width + "x" + height);
    }

    @Override
    public void onDrawFrame(GL10 unused) {
        long now = System.nanoTime();
        lastFrameNanos = now;
        resumesSeen = resumes;
        int want = requestedMode;
        if (want != mode) {
            enter(want);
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
        if (newMode == HOG) {
            iterations = FIRST_ITERATIONS;
            tuning = true;
            warmup = true;
        } else if (newMode == HANG || newMode == STALL) {
            iterations = HANG_ITERATIONS;
            tuning = false;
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
        if (slow || now - lastLogNanos >= 1_000_000_000L) {
            lastLogNanos = now;
            Log.i(TAG, String.format("hang: draw #%d submitted (loop bound 0x%x); previous frame %.1f ms",
                    frames, HANG_ITERATIONS, lastDrawMs));
        }
    }

    /**
     * STALL: one hang draw, then glClientWaitSync on its fence with GL_TIMEOUT_IGNORED. This
     * never returns to GLSurfaceView, so events queued to the GL thread never run: the UI thread
     * is told (onStallSubmitted) and waits on one. If the driver ends the job and the wait
     * returns, it submits another hang draw and waits again.
     */
    private void stallForever() {
        draw(HANG_ITERATIONS);
        frames++;
        long fence = GLES30.glFenceSync(GLES30.GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        GLES30.glFlush();
        Log.i(TAG, "stall: hang draw submitted; the GL thread now waits on its fence with "
                + "GL_TIMEOUT_IGNORED");
        listener.onStallSubmitted();
        while (true) {
            long t0 = System.nanoTime();
            int result = GLES30.glClientWaitSync(fence, GLES30.GL_SYNC_FLUSH_COMMANDS_BIT,
                    GLES30.GL_TIMEOUT_IGNORED);
            double ms = (System.nanoTime() - t0) / 1e6;
            lastDrawMs = ms;
            Log.w(TAG, String.format("stall: glClientWaitSync returned 0x%x after %.1f ms "
                    + "(glGetError 0x%x); submitting another hang draw", result, ms,
                    GLES30.glGetError()));
            if (fence != 0) {
                GLES30.glDeleteSync(fence);
            }
            if (ms < 100) {
                // A lost context makes every call return at once: don't spin.
                sleep(1000);
            }
            draw(HANG_ITERATIONS);
            frames++;
            fence = GLES30.glFenceSync(GLES30.GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        }
    }

    private void draw(int n) {
        GLES30.glUseProgram(program);
        GLES30.glUniform1i(uIters, n);
        GLES30.glUniform1f(uExit, NEVER);
        GLES30.glUniform1f(uSeed, (frames % 1000) * 0.001f);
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
