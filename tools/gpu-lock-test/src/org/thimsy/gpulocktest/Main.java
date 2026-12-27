package org.thimsy.gpulocktest;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.util.concurrent.CountDownLatch;

/**
 * GPU Lock Test: locks up the graphics on purpose, to test Nano's overlay suspend and the CPU
 * Quick Menu fallback (PLAN.md sections 4 to 6). Pick a mode with the buttons (D-pad and A, or
 * touch), the number keys 1 to 5, or `am start -n org.thimsy.gpulocktest/.Main --es mode hog`.
 * The activity is the launcher's, so it is exported and anyone may start it: a mode named in the
 * intent only starts after Start is chosen on the device (Cancel has the focus), never by itself.
 *
 * <ul>
 * <li>hog: full-screen draws tuned to about 300 ms each, submitted back to back;
 * <li>hang: draws whose loop never ends until the driver stops or resets the GPU, again and again;
 * <li>stall: one such draw, the GL thread waits on its fence forever, the UI thread on the GL thread;
 * <li>ui-freeze: the UI thread sleeps forever, no GPU work;
 * <li>probe: offscreen draws of growing length, to measure how long the driver lets one run.
 * </ul>
 */
public class Main extends Activity implements GpuRenderer.Listener {
    static final String TAG = "GpuLockTest";
    static final String[] MODES = {"hog", "hang", "stall", "ui-freeze", "probe"};
    static final String WARNING =
            "Test app: locks up the graphics. Press the function button for the Quick Menu (the CPU Quick Menu when the graphics are stuck) and choose Close App.";
    private static final long REFRESH_MS = 250;
    private static final int FREEZE_LOOK_MS = 50;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private GLSurfaceView glView;
    private GpuRenderer renderer;
    private TextView status;
    private final Button[] buttons = new Button[MODES.length];
    private String mode = "none";
    private String note = "Pick a mode: D-pad and A, touch, or the keys 1 to 5.";
    /** stall's draw is submitted, or ui-freeze was picked: the UI thread is about to block for good. */
    private boolean blocking;
    /** The window has drawn once; until then afterFirstDraw waits for it. */
    private boolean drawn;
    private Runnable afterFirstDraw;
    /** A mode the intent asked for, waiting for Start on the device. */
    private String pendingMode;
    private LinearLayout confirmPanel;
    private TextView confirmText;
    private Button startButton;
    private Button cancelButton;
    private int swallowUp = -1;
    /** The GLSurfaceView has taken the pause (not merely been asked to: a stuck GL thread holds that). */
    private volatile boolean paused;

    private final Runnable refresh = new Runnable() {
        @Override
        public void run() {
            showStatus();
            ui.postDelayed(this, REFRESH_MS);
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);

        renderer = new GpuRenderer(this);
        glView = new GLSurfaceView(this);
        glView.setEGLContextClientVersion(3);   // the config chooser asks for ES 3 configs
        // Eight bits of blue: stall compares a pixel's blue with its draw's tag. (The chooser of
        // setEGLConfigChooser(false) asks for the same; its documentation still speaks of 16-bit RGB.)
        glView.setEGLConfigChooser(8, 8, 8, 0, 0, 0);
        glView.setEGLContextFactory(renderer.contextFactory);
        glView.setPreserveEGLContextOnPause(true);
        glView.setRenderer(renderer);
        glView.setRenderMode(GLSurfaceView.RENDERMODE_WHEN_DIRTY);

        FrameLayout root = new FrameLayout(this);
        root.addView(glView, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xCC000000);
        int pad = dp(12);
        panel.setPadding(pad, pad, pad, pad);

        TextView warning = text(16, Color.YELLOW);
        warning.setTypeface(Typeface.DEFAULT_BOLD);
        warning.setText(WARNING);
        panel.addView(warning);

        status = text(14, Color.WHITE);
        status.setTypeface(Typeface.MONOSPACE);
        status.setPadding(0, dp(8), 0, dp(8));
        panel.addView(status);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        for (int i = 0; i < MODES.length; i++) {
            final String name = MODES[i];
            Button b = new Button(this);
            b.setText((i + 1) + "  " + name);
            b.setAllCaps(false);
            b.setOnClickListener(v -> {
                if (pendingMode != null) {
                    hidePending();   // as the number keys do: a later Start would switch modes
                }
                choose(name);
            });
            row.addView(b, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            buttons[i] = b;
        }
        panel.addView(row);

        // The intent's mode asks first (anyone can start an exported activity).
        confirmPanel = new LinearLayout(this);
        confirmPanel.setOrientation(LinearLayout.VERTICAL);
        confirmPanel.setPadding(0, dp(8), 0, 0);
        confirmText = text(16, Color.WHITE);
        confirmPanel.addView(confirmText);
        LinearLayout confirmRow = new LinearLayout(this);
        confirmRow.setOrientation(LinearLayout.HORIZONTAL);
        cancelButton = new Button(this);
        cancelButton.setText("Cancel");
        cancelButton.setAllCaps(false);
        cancelButton.setOnClickListener(v -> cancelPending());
        confirmRow.addView(cancelButton, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        startButton = new Button(this);
        startButton.setAllCaps(false);
        startButton.setOnClickListener(v -> startPending());
        confirmRow.addView(startButton, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        confirmPanel.addView(confirmRow);
        confirmPanel.setVisibility(View.GONE);
        panel.addView(confirmPanel);

        root.addView(panel, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.TOP));
        setContentView(root);
        root.getViewTreeObserver().addOnDrawListener(() -> {
            if (!drawn) {
                drawn = true;
                if (afterFirstDraw != null) {
                    ui.postDelayed(afterFirstDraw, 300);
                    afterFirstDraw = null;
                }
            }
        });
        buttons[0].requestFocus();
        showStatus();
        Thread watch = new Thread(this::watchHang, "hang-watch");
        watch.setDaemon(true);
        watch.start();
        // A recreated activity (the process came back) does not ask again for the intent it had.
        if (state == null) {
            askFromIntent(getIntent());
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        askFromIntent(intent);
    }

    @Override
    protected void onResume() {
        super.onResume();
        renderer.resumes++;
        renderer.pausing = false;
        paused = false;
        glView.onResume();
        ui.removeCallbacks(refresh);
        ui.post(refresh);
    }

    @Override
    protected void onPause() {
        super.onPause();
        ui.removeCallbacks(refresh);
        // In hang mode this can block until the driver lets the GL thread go: GLSurfaceView waits
        // for the GL thread to take the pause. A probe draw is left (and tried again on resume).
        renderer.pausing = true;
        glView.onPause();
        paused = true;
    }

    /** Watch thread: HANG's result when the GPU is stuck and neither the screen nor the GL thread can tell it. */
    private void watchHang() {
        GlThreadWatch watch = new GlThreadWatch();
        while (!isDestroyed()) {
            try {
                Thread.sleep(1000);
            } catch (InterruptedException e) {
                return;
            }
            int s = watch.tick(renderer.mode == GpuRenderer.HANG && !paused, renderer.lastFrameNanos);
            if (s > 0) {
                Log.w(TAG, "hang: the GL thread has been held in frame #" + renderer.frames + " for " + s
                        + " s; " + renderer.pendingDraws + " draws not seen finished"
                        + (s >= GlThreadWatch.LOCK_SECONDS ? ": a real lock" : ""));
            }
        }
    }

    /**
     * A mode named in the intent (`--es mode`): asked on the device, never started by itself. The
     * activity is exported (it is the launcher's), so any app or adb can send one; the lock-ups it
     * starts take the whole device down until it is closed, so only someone at the device may say yes.
     */
    private void askFromIntent(Intent intent) {
        String m = intent == null ? null : intent.getStringExtra("mode");
        if (m == null) {
            return;
        }
        intent.removeExtra("mode");   // asked once, not again on a later look at the intent
        Log.i(TAG, "mode from the intent: " + m + " (waiting for Start on the device)");
        if (blocking) {
            return;
        }
        if (java.util.Arrays.asList(MODES).indexOf(m) < 0) {
            choose(m);   // only reports the unknown mode
            return;
        }
        pendingMode = m;
        confirmText.setText("Something asked for mode '" + m + "', which locks up the graphics until"
                + " the app is closed. Start it?");
        startButton.setText("Start " + m);
        confirmPanel.setVisibility(View.VISIBLE);
        cancelButton.requestFocus();
    }

    private void startPending() {
        String m = pendingMode;
        hidePending();
        if (m != null) {
            Log.i(TAG, "mode " + m + " confirmed on the device");
            choose(m);
        }
    }

    private void cancelPending() {
        if (pendingMode != null) {
            Log.i(TAG, "mode " + pendingMode + " cancelled on the device");
            note = "Cancelled mode '" + pendingMode + "'.";
        }
        hidePending();
        showStatus();
    }

    private void hidePending() {
        pendingMode = null;
        confirmPanel.setVisibility(View.GONE);
        buttons[0].requestFocus();
    }

    void choose(String name) {
        if (blocking) {
            return;   // only reachable before the UI thread blocks
        }
        int index = java.util.Arrays.asList(MODES).indexOf(name);
        if (index < 0) {
            Log.w(TAG, "unknown mode '" + name + "' (hog, hang, stall, ui-freeze or probe)");
            note = "Unknown mode '" + name + "': use hog, hang, stall, ui-freeze or probe.";
            showStatus();
            return;
        }
        mode = name;
        Log.i(TAG, "mode " + name);
        switch (name) {
            case "hog":
                note = "Full-screen draws of about 300 ms each, back to back.";
                startRendering(GpuRenderer.HOG);
                break;
            case "hang":
                note = "Draws that never end until the driver stops or resets the GPU.";
                startRendering(GpuRenderer.HANG);
                break;
            case "stall":
                note = "One endless draw; the GL thread waits on it, the UI thread on the GL thread.";
                // The UI thread blocks in onStallSubmitted, once the GL thread is in its wait: not
                // before, since the GL thread needs a surface and the UI thread makes it. Until then
                // (a hang may hold the GL thread, or the shader not compile) another mode can be chosen.
                startRendering(GpuRenderer.STALL);
                break;
            case "probe":
                note = "Offscreen draws that double in length until the driver stops one or one "
                        + "holds the GPU for 30 s. The log says which.";
                startRendering(GpuRenderer.PROBE);
                break;
            default:   // ui-freeze
                blocking = true;
                note = "The UI thread sleeps forever. No GPU work.";
                renderer.request(GpuRenderer.IDLE);
                glView.setRenderMode(GLSurfaceView.RENDERMODE_WHEN_DIRTY);
                glView.requestRender();   // the frame in which the GL thread leaves the mode before
                freezeOnceBegun(0);
                break;
        }
        showBlocking();
    }

    private void showBlocking() {
        for (Button b : buttons) {
            b.setEnabled(!blocking);
        }
        showStatus();
    }

    private void startRendering(int glMode) {
        renderer.request(glMode);
        glView.setRenderMode(GLSurfaceView.RENDERMODE_CONTINUOUSLY);
        glView.requestRender();
    }

    /** GL thread (STALL): its fence wait starts now; it goes back to GLSurfaceView only for a new context. */
    @Override
    public void onStallSubmitted() {
        ui.post(() -> {
            mode = "stall";   // whatever was chosen since: the GL thread is in stall for good
            blocking = true;
            showBlocking();
            afterDrawn(this::waitOnGlThread);
        });
    }

    /** Runs R on the UI thread 300 ms after the window's first draw (or 300 ms from now). */
    private void afterDrawn(Runnable r) {
        if (drawn) {
            ui.postDelayed(r, 300);
        } else {
            afterFirstDraw = r;
        }
    }

    /** UI thread (STALL): waits for an event the stuck GL thread never runs. */
    private void waitOnGlThread() {
        CountDownLatch latch = new CountDownLatch(1);
        glView.queueEvent(latch::countDown);
        Log.i(TAG, "stall: the UI thread now waits on the GL thread (no timeout)");
        while (true) {
            try {
                latch.await();
                // Only if the GL thread ever came back to its event queue.
                Log.w(TAG, "stall: the GL thread ran the event; the UI thread waits again");
                latch = new CountDownLatch(1);
                glView.queueEvent(latch::countDown);
            } catch (InterruptedException e) {
                // keep waiting
            }
        }
    }

    /** UI thread (ui-freeze): freezes when the GL thread has left the mode before, or WAITED too long for it. */
    private void freezeOnceBegun(int waited) {
        if (!GlThreadWatch.mayFreeze(renderer.requestWaits(), waited)) {
            ui.postDelayed(() -> freezeOnceBegun(waited + FREEZE_LOOK_MS), FREEZE_LOOK_MS);
            return;
        }
        showStatus();
        // Late enough for a frame with this status to reach the screen.
        afterDrawn(this::freezeForever);
    }

    /** UI thread (ui-freeze). */
    private void freezeForever() {
        Log.i(TAG, "ui-freeze: the UI thread now sleeps forever");
        while (true) {
            try {
                Thread.sleep(60_000);
            } catch (InterruptedException e) {
                // keep sleeping
            }
        }
    }

    /**
     * GL thread: the context says it was reset. With a robust context eglSwapBuffers reports
     * EGL_CONTEXT_LOST and GLSurfaceView makes a new context by itself; if none came within a
     * second, drop the context with a pause and a resume that don't keep it (GlThreadWatch.afterLoss
     * says when that is safe).
     */
    @Override
    public void onContextLost() {
        lookAfterLoss(renderer.contexts);
    }

    private void lookAfterLoss(int contexts) {
        ui.postDelayed(() -> {
            int todo = GlThreadWatch.afterLoss(renderer.contexts != contexts,
                    blocking || isFinishing() || isDestroyed(), paused,
                    System.nanoTime() - renderer.lastFrameNanos);
            if (todo == GlThreadWatch.WAIT) {
                lookAfterLoss(contexts);
            } else if (todo == GlThreadWatch.FORCE) {
                Log.w(TAG, "no new context a second after the loss: forcing one");
                glView.setPreserveEGLContextOnPause(false);
                glView.onPause();
                renderer.resumes++;
                glView.onResume();
                glView.setPreserveEGLContextOnPause(true);
            }
        }, 1000);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent event) {
        int code = event.getKeyCode();
        if (event.getAction() == KeyEvent.ACTION_UP && code == swallowUp) {
            swallowUp = -1;   // the release of the key that only moved the focus to Cancel
            return true;
        }
        if (pendingMode != null && event.getAction() == KeyEvent.ACTION_DOWN
                && getCurrentFocus() != cancelButton && getCurrentFocus() != startButton
                && isPadNavigation(code)) {
            // In touch mode nothing holds the focus (cancelButton.requestFocus() did nothing), and the
            // first key would leave touch mode onto "1 hog": the first pad key while asking puts the
            // focus on Cancel and does nothing else, so a press never starts a mode it didn't show.
            cancelButton.requestFocus();
            swallowUp = code;
            return true;
        }
        int pick = -1;
        if (code >= KeyEvent.KEYCODE_1 && code <= KeyEvent.KEYCODE_5) {
            pick = code - KeyEvent.KEYCODE_1;
        } else if (code >= KeyEvent.KEYCODE_NUMPAD_1 && code <= KeyEvent.KEYCODE_NUMPAD_5) {
            pick = code - KeyEvent.KEYCODE_NUMPAD_1;
        }
        if (pick >= 0) {
            if (event.getAction() == KeyEvent.ACTION_UP) {
                hidePending();
                choose(MODES[pick]);
            }
            return true;
        }
        if (code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_ENTER
                || code == KeyEvent.KEYCODE_NUMPAD_ENTER || code == KeyEvent.KEYCODE_DPAD_CENTER) {
            // Gamepad A isn't a click key for Views: click the focused button here.
            if (event.getAction() == KeyEvent.ACTION_UP) {
                View focused = getCurrentFocus();
                if (focused instanceof Button) {
                    focused.performClick();
                } else {
                    buttons[0].requestFocus();
                }
            }
            return true;
        }
        return super.dispatchKeyEvent(event);
    }

    private static boolean isPadNavigation(int code) {
        return code == KeyEvent.KEYCODE_DPAD_UP || code == KeyEvent.KEYCODE_DPAD_DOWN
                || code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT
                || code == KeyEvent.KEYCODE_BUTTON_A || code == KeyEvent.KEYCODE_ENTER
                || code == KeyEvent.KEYCODE_NUMPAD_ENTER || code == KeyEvent.KEYCODE_DPAD_CENTER;
    }

    private void showStatus() {
        StringBuilder s = new StringBuilder();
        s.append("mode: ").append(mode);
        int glMode = renderer.mode;
        if (renderer.requestWaits()) {
            // What follows is still the mode before's.
            s.append(" (not begun: the GL thread is still in ").append(GpuRenderer.MODE_NAMES[glMode]).append(')');
        }
        if (glMode == GpuRenderer.HOG) {
            s.append(renderer.tuning ? " (tuning)" : " (tuned)");
        }
        if (glMode == GpuRenderer.HANG) {
            double done = renderer.lastGpuDoneMs;
            s.append(done < 0 ? "   GPU: no draw seen finished yet"
                    : String.format("   a draw seen finished within %.1f ms", done));
            s.append("   pending: ").append(renderer.pendingDraws);
            long oldest = renderer.oldestPendingNanos;
            if (oldest != 0) {
                s.append(String.format(" (oldest %.1f s)", (System.nanoTime() - oldest) / 1e9));
            }
        }
        s.append("   frames: ").append(renderer.frames);
        s.append(String.format("   last draw: %.1f ms", renderer.lastDrawMs));
        if (glMode != GpuRenderer.IDLE) {
            s.append("   N: ").append(renderer.iterations);
        }
        s.append("   contexts: ").append(renderer.contexts);
        s.append("   context losses: ").append(renderer.contextLosses);
        s.append("   GL errors: ").append(renderer.glErrors);
        long last = renderer.lastFrameNanos;
        if (glMode != GpuRenderer.IDLE && last != 0) {
            // Grows while the GL thread is stuck in a frame (or the driver holds its swap).
            s.append(String.format("%nsince the last frame began: %.1f s", (System.nanoTime() - last) / 1e9));
        }
        if (glMode == GpuRenderer.PROBE) {
            s.append(String.format("%nprobe: %s", renderer.probeResult));
        }
        s.append('\n');
        s.append(note);
        status.setText(s);
    }

    private TextView text(float sp, int color) {
        TextView t = new TextView(this);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        return t;
    }

    private int dp(int v) {
        return Math.round(v * getResources().getDisplayMetrics().density);
    }
}
