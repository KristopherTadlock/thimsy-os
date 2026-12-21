package com.android.server.policy;

import android.os.Handler;
import android.os.SystemClock;
import android.hardware.input.InputManager;
import android.view.InputDevice;

import org.json.JSONArray;
import org.json.JSONObject;

import java.lang.reflect.Method;

/**
 * Drives ThimsyHotkeyController's drivers on a virtual clock (the stub Handler and SystemClock) and
 * prints what it injected. Reads a script on stdin, {"steps": [{"at": ms, "run": {driver spec},
 * "action": name} | {"at": ms, "reset": true} | {"at": ms, "front": bool, "launch": id, "pkg":
 * name} (the host from then on: the app in front, the launch running, the foreground package) |
 * {"at": ms, "devices": [{"id", "name", "descriptor", "vendor", "product"}, ...]} (the input
 * devices present from then on), ...], "until": ms}, and prints {"events": [{"at", "key",
 * "down", "meta", "repeat", "device"}, ...]}. A run step may carry "inject_device": "player1"
 * (the profile's top level, as onAction resolves it before run()).
 */
public final class HotkeyControllerCheck {
    static final class FakeHost implements ThimsyHotkeyController.Host {
        boolean front = true;
        String launch = "1";
        String pkg = "com.example.emu";

        @Override
        public String foregroundPackage() {
            return pkg;
        }

        @Override
        public void exitApp() {
        }

        @Override
        public void forceStopApp(String p) {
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
        Method injectDeviceFor = ThimsyHotkeyController.class.getDeclaredMethod("injectDeviceFor",
                JSONObject.class);
        injectDeviceFor.setAccessible(true);
        java.lang.reflect.Field injectDevice =
                ThimsyHotkeyController.class.getDeclaredField("mInjectDevice");
        injectDevice.setAccessible(true);
        JSONArray steps = script.getJSONArray("steps");
        for (int i = 0; i < steps.length(); i++) {
            JSONObject step = steps.getJSONObject(i);
            handler.advanceTo(step.getLong("at"));
            if (step.has("front") || step.has("launch") || step.has("pkg")) {
                host.front = step.optBoolean("front", host.front);
                host.launch = step.optString("launch", host.launch);
                host.pkg = step.optString("pkg", host.pkg);
            }
            if (step.has("devices")) {
                InputManager.getInstance().devices.clear();
                JSONArray devs = step.getJSONArray("devices");
                for (int j = 0; j < devs.length(); j++) {
                    JSONObject d = devs.getJSONObject(j);
                    InputManager.getInstance().devices.put(d.getInt("id"),
                            new InputDevice(d.getInt("id"), d.optString("name"),
                                    d.optString("descriptor"), d.optInt("vendor"),
                                    d.optInt("product")));
                }
            }
            if (step.optBoolean("reset")) {
                c.reset();
            } else if (step.has("run")) {
                JSONObject profile = new JSONObject();
                if (step.has("inject_device")) {
                    profile.put("inject_device", step.optString("inject_device"));
                }
                injectDevice.setInt(c, (Integer) injectDeviceFor.invoke(c, profile));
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
            o.put("device", e.length > 5 ? e[5] : -1);
            events.put(o);
        }
        JSONObject out = new JSONObject();
        out.put("events", events);
        out.put("holding", c.isHolding());
        out.put("now", SystemClock.uptimeMillis());
        System.out.println(out.toString());
    }
}
