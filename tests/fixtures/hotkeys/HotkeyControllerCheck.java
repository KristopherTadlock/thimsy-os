package com.android.server.policy;

import android.os.Handler;
import android.os.SystemClock;
import android.hardware.input.InputManager;

import org.json.JSONArray;
import org.json.JSONObject;

import java.lang.reflect.Method;

/**
 * Drives ThimsyHotkeyController's drivers on a virtual clock (the stub Handler and SystemClock) and
 * prints what it injected. Reads a script on stdin, {"steps": [{"at": ms, "run": {driver spec},
 * "action": name} | {"at": ms, "reset": true} | {"at": ms, "front": bool, "launch": id, "pkg":
 * name} (the host from then on: the app in front, the launch running, the foreground package) |
 * {"at": ms, "stall": ms} (the handler runs nothing until then), ...], "until": ms}, and prints {"events": [{"at", "key", "down", "meta", "repeat"}, ...],
 * "closes": [{"at", "how": "exit" or "force_stop"}, ...]}.
 */
public final class HotkeyControllerCheck {
    static final class FakeHost implements ThimsyHotkeyController.Host {
        boolean front = true;
        String launch = "1";
        String pkg = "com.example.emu";
        final JSONArray closes = new JSONArray();

        private void close(String how) {
            try {
                closes.put(new JSONObject().put("at", SystemClock.uptimeMillis()).put("how", how));
            } catch (org.json.JSONException e) {
                throw new IllegalStateException(e);
            }
        }

        @Override
        public String foregroundPackage() {
            return pkg;
        }

        @Override
        public void exitApp() {
            close("exit");
        }

        @Override
        public void forceStopApp(String p) {
            close("force_stop");
        }

        @Override
        public boolean appInFront() {
            return front;
        }

        @Override
        public String launchId() {
            return launch;
        }
    }

    public static void main(String[] args) throws Exception {
        java.io.ByteArrayOutputStream in = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[4096];
        for (int n; (n = System.in.read(buf)) > 0; ) in.write(buf, 0, n);
        JSONObject script = new JSONObject(new String(in.toByteArray(), "UTF-8"));
        Handler handler = new Handler();
        FakeHost host = new FakeHost();
        ThimsyHotkeyController c = new ThimsyHotkeyController(null, handler, host);
        Method run = ThimsyHotkeyController.class.getDeclaredMethod("run", JSONObject.class,
                String.class, String.class);
        run.setAccessible(true);
        JSONArray steps = script.getJSONArray("steps");
        for (int i = 0; i < steps.length(); i++) {
            JSONObject step = steps.getJSONObject(i);
            handler.advanceTo(step.getLong("at"));
            if (step.has("front") || step.has("launch") || step.has("pkg")) {
                host.front = step.optBoolean("front", host.front);
                host.launch = step.optString("launch", host.launch);
                host.pkg = step.optString("pkg", host.pkg);
            }
            if (step.has("stall")) handler.stallTo(step.getLong("stall"));
            if (step.optBoolean("reset")) {
                c.reset();
            } else if (step.has("run")) {
                run.invoke(c, step.getJSONObject("run"), step.optString("action", "save_state"),
                        "com.example.emu");
            }
        }
        handler.advanceTo(script.getLong("until"));
        JSONArray events = new JSONArray();
        for (long[] e : InputManager.getInstance().injected) {
            JSONObject o = new JSONObject();
            o.put("at", e[0]);
            o.put("key", e[1]);
            o.put("down", e[2] == 0);
            o.put("meta", e[3]);
            o.put("repeat", e[4]);
            events.put(o);
        }
        JSONObject out = new JSONObject();
        out.put("events", events);
        out.put("closes", host.closes);
        out.put("holding", c.isHolding());
        out.put("now", SystemClock.uptimeMillis());
        System.out.println(out.toString());
    }
}
