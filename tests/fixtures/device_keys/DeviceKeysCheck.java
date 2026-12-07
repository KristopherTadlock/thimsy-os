package com.android.server.policy;

import org.json.JSONArray;
import org.json.JSONObject;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;

/**
 * Runs ThimsyDeviceKeys.resolve over a cases file ({"table": path relative to it, "cases": [{"props":
 * {...}}, ...], "back_release": [{"shared", "used", "held"}, ...], "function_release": [{"home",
 * "hotkeys", "used", "held"}, ...], "function_hold": [{"home", "hotkeys"}, ...], "button_map":
 * [{"setting", "vendor", "product", "gammapad", "swap", "gammapad_vendor", "gammapad_product",
 * "remap"}, ...], "hotkey_combo": [{"combo", "legacy", "stick_clicks"}, ...], "combo_step": [{"combo",
 * "steps": [...]}, ...], "combo_other_buttons": [{"combo"}, ...]}) and prints {"resolved": [...],
 * "back_release": [...], "function_release": [...], "function_hold": [...], "button_map": [keycode,
 * ...], "hotkey_combo": [{"value", "window", "label"}, ...], "combo_step": [[{"act", "armed"}, ...],
 * ...], "combo_other_buttons": [[keycode, ...], ...]}, in the cases' order. "table": null resolves
 * with no table.
 */
public final class DeviceKeysCheck {
    public static void main(String[] args) throws Exception {
        Path casesPath = Paths.get(args[0]);
        JSONObject doc = new JSONObject(read(casesPath));
        String table = doc.isNull("table") ? null
                : read(casesPath.resolveSibling(doc.getString("table")));
        JSONArray cases = doc.getJSONArray("cases");
        JSONArray out = new JSONArray();
        for (int i = 0; i < cases.length(); i++) {
            JSONObject props = cases.getJSONObject(i).optJSONObject("props");
            final JSONObject p = props == null ? new JSONObject() : props;
            ThimsyDeviceKeys k = table == null ? ThimsyDeviceKeys.builtin()
                    : ThimsyDeviceKeys.resolve(table, name -> p.optString(name));
            JSONObject r = new JSONObject();
            r.put("id", k.id);
            JSONArray fl = new JSONArray(), fa = new JSONArray(), gp = new JSONArray(), bl = new JSONArray(),
                    ba = new JSONArray();
            for (ThimsyDeviceKeys.Key key : k.function) {
                fl.put(key.linux);
                fa.put(key.android);
                gp.put(key.gamepadOnly);
            }
            for (ThimsyDeviceKeys.Key key : k.back) {
                bl.put(key.linux);
                ba.put(key.android);
            }
            r.put("function_linux", fl);
            r.put("function_android", fa);
            r.put("gamepad_only", gp);
            r.put("back_linux", bl);
            r.put("back_android", ba);
            r.put("shared_back", k.sharedBack);
            r.put("home_function", k.hasHomeFunction());
            r.put("function_prompt", k.functionPrompt());
            r.put("stick_clicks", k.stickClicks);
            out.put(r);
        }
        JSONArray release = new JSONArray();
        JSONArray rc = doc.optJSONArray("back_release");
        for (int i = 0; rc != null && i < rc.length(); i++) {
            JSONObject c = rc.getJSONObject(i);
            int r = ThimsyDeviceKeys.backRelease(c.getBoolean("shared"), c.getBoolean("used"),
                    c.getLong("held"));
            release.put(r == ThimsyDeviceKeys.BACK_RELEASE_BACK ? "back"
                    : r == ThimsyDeviceKeys.BACK_RELEASE_QUICK_MENU ? "quick_menu" : "nothing");
        }
        JSONArray fnRelease = new JSONArray();
        JSONArray fr = doc.optJSONArray("function_release");
        for (int i = 0; fr != null && i < fr.length(); i++) {
            JSONObject c = fr.getJSONObject(i);
            int r = ThimsyDeviceKeys.functionRelease(c.getBoolean("home"), c.getBoolean("hotkeys"),
                    c.getBoolean("used"), c.getLong("held"));
            fnRelease.put(r == ThimsyDeviceKeys.FUNCTION_RELEASE_QUICK_MENU ? "quick_menu" : "nothing");
        }
        JSONArray fnHold = new JSONArray();
        JSONArray fh = doc.optJSONArray("function_hold");
        for (int i = 0; fh != null && i < fh.length(); i++) {
            JSONObject c = fh.getJSONObject(i);
            int h = ThimsyDeviceKeys.functionHold(c.getBoolean("home"), c.getBoolean("hotkeys"));
            fnHold.put(h == ThimsyDeviceKeys.FUNCTION_HOLD_HOME ? "home"
                    : h == ThimsyDeviceKeys.FUNCTION_HOLD_QUIT ? "quit" : "nothing");
        }
        JSONArray buttonMap = new JSONArray();
        JSONArray bm = doc.optJSONArray("button_map");
        for (int i = 0; bm != null && i < bm.length(); i++) {
            JSONObject c = bm.getJSONObject(i);
            buttonMap.put(ThimsyDeviceKeys.buttonMapKeycode(c.getString("setting"),
                    Integer.parseInt(c.getString("vendor"), 16), Integer.parseInt(c.getString("product"), 16),
                    c.getBoolean("gammapad"), c.getBoolean("swap"),
                    Integer.parseInt(c.getString("gammapad_vendor"), 16),
                    Integer.parseInt(c.getString("gammapad_product"), 16), c.getString("remap")));
        }
        JSONArray combos = new JSONArray();
        JSONArray hc = doc.optJSONArray("hotkey_combo");
        for (int i = 0; hc != null && i < hc.length(); i++) {
            JSONObject c = hc.getJSONObject(i);
            int[] pair = ThimsyDeviceKeys.hotkeyCombo(c.getString("combo"), c.getString("legacy"),
                    c.optBoolean("stick_clicks", true));
            JSONObject r = new JSONObject();
            r.put("value", ThimsyDeviceKeys.comboValue(pair));
            r.put("window", ThimsyDeviceKeys.comboWindow(pair));
            r.put("label", ThimsyDeviceKeys.comboLabel(pair));
            combos.put(r);
        }
        JSONArray chords = new JSONArray();
        JSONArray cs = doc.optJSONArray("combo_step");
        for (int i = 0; cs != null && i < cs.length(); i++) {
            JSONObject seq = cs.getJSONObject(i);
            ThimsyDeviceKeys.ComboState s = new ThimsyDeviceKeys.ComboState();
            String combo = seq.getString("combo");
            JSONArray steps = seq.getJSONArray("steps");
            JSONArray got = new JSONArray();
            for (int j = 0; j < steps.length(); j++) {
                JSONObject st = steps.getJSONObject(j);
                if (st.has("combo")) combo = st.getString("combo");
                int[] pair = ThimsyDeviceKeys.hotkeyCombo(combo, "", true);
                int slot = ThimsyDeviceKeys.comboSlot(pair, keycodeOf(st.getString("key")));
                boolean down = st.getBoolean("down");
                boolean same = ThimsyDeviceKeys.comboValue(pair).equals(s.pair);
                boolean[] held = {slot == 0 ? down : same && s.down[0], slot == 1 ? down : same && s.down[1]};
                JSONArray h = st.optJSONArray("held");
                if (h != null) {
                    held[0] = h.getBoolean(0);
                    held[1] = h.getBoolean(1);
                }
                int act = ThimsyDeviceKeys.comboStep(s, pair, slot, down, st.optBoolean("fresh", down),
                        st.getLong("t"), st.optInt("dev", 0), st.optBoolean("can_arm", true),
                        st.optBoolean("other_held", false), held[0], held[1], st.optBoolean("hotkey", false));
                JSONArray acts = new JSONArray();
                if ((act & ThimsyDeviceKeys.COMBO_STOP_HOLD) != 0) acts.put("stop_hold");
                if ((act & ThimsyDeviceKeys.COMBO_START_HOLD) != 0) acts.put("start_hold");
                if ((act & ThimsyDeviceKeys.COMBO_HOTKEY) != 0) acts.put("hotkey");
                JSONObject r = new JSONObject();
                r.put("act", acts);
                r.put("armed", s.armed);
                got.put(r);
            }
            chords.put(got);
        }
        JSONArray others = new JSONArray();
        JSONArray ob = doc.optJSONArray("combo_other_buttons");
        for (int i = 0; ob != null && i < ob.length(); i++) {
            int[] pair = ThimsyDeviceKeys.hotkeyCombo(ob.getJSONObject(i).getString("combo"), "", true);
            JSONArray keys = new JSONArray();
            for (int key : ThimsyDeviceKeys.comboOtherButtons(pair)) keys.put(key);
            others.put(keys);
        }
        JSONObject result = new JSONObject();
        result.put("hotkey_combo", combos);
        result.put("combo_step", chords);
        result.put("combo_other_buttons", others);
        result.put("button_map", buttonMap);
        result.put("resolved", out);
        result.put("back_release", release);
        result.put("function_release", fnRelease);
        result.put("function_hold", fnHold);
        System.out.println(result.toString());
    }

    // A combo_step key as an Android keycode.
    private static int keycodeOf(String key) {
        switch (key) {
            case "start": return 108;
            case "select": return 109;
            case "l3": return 106;
            case "r3": return 107;
            case "a": return 96;
            case "r1": return 103;
            default: return -1;
        }
    }

    private static String read(Path p) throws Exception {
        return new String(Files.readAllBytes(p), StandardCharsets.UTF_8);
    }
}
