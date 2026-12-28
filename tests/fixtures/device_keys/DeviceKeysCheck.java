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
 * "steps": [...]}, ...], "combo_other_buttons": [{"combo"}, ...], "trigger_pad_button": [{"key", "vendor",
 * "product", "injected"}, ...], "fn_hold": [{"steps": [{"fn": "down"|"up"|"repeat", "nano_answers"} or
 * {"chord": true, "raises", "drop_input", "t", "fence"}, ...]}, ...], "armed_press": [{"hotkeys", "held",
 * "over_app", "nano_holds_input"}, ...], "fn_hold_home": [{"steps": [{"fn": "down"|"up"|"repeat", "home"},
 * ...]}, ...], "wait_may_run": [{"over_app", "drop_input", "fence_at_press", "fence_now"}, ...]}) and
 * prints {"resolved": [...],
 * "back_release": [...], "function_release": [...], "function_hold": [...], "button_map": [keycode,
 * ...], "hotkey_combo": [{"value", "window", "label"}, ...], "combo_step": [[{"act", "armed", "run", "give"}, ...],
 * ...], "combo_other_buttons": [[keycode, ...], ...], "trigger_pad_button": [keycode, ...],
 * "trigger_held_keycodes": [keycode, ...], "fn_hold": [[owned after a function key event, or "summon" /
 * "swallow" for a chord, ...], ...], "armed_press": ["app" | "hotkey" | "disarm" | "nano" | "swallow", ...],
 * "fn_hold_home": [[a HOME hold after each function key event, ...], ...], "wait_may_run": [bool, ...]}, in the
 * cases' order. "table": null resolves with no table.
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
            boolean[] shoulder = new boolean[2];   // L1 and R1, as the steps hold them
            JSONArray steps = seq.getJSONArray("steps");
            JSONArray got = new JSONArray();
            for (int j = 0; j < steps.length(); j++) {
                JSONObject st = steps.getJSONObject(j);
                if (st.has("combo")) combo = st.getString("combo");
                int[] pair = ThimsyDeviceKeys.hotkeyCombo(combo, "", true);
                int key = keycodeOf(st.getString("key"));
                int slot = ThimsyDeviceKeys.comboSlot(pair, key);
                boolean down = st.getBoolean("down");
                boolean same = ThimsyDeviceKeys.comboValue(pair).equals(s.pair);
                boolean[] held = {slot == 0 ? down : same && s.down[0], slot == 1 ? down : same && s.down[1]};
                JSONArray h = st.optJSONArray("held");
                if (h != null) {
                    held[0] = h.getBoolean(0);
                    held[1] = h.getBoolean(1);
                }
                int which = ThimsyDeviceKeys.shoulderOf(key);
                if (which >= 0) shoulder[which] = down;
                // Each key's hotkey is told by the key's own code, so the one a release runs is its own.
                int act = ThimsyDeviceKeys.comboStep(s, pair, slot, down, st.optBoolean("fresh", down),
                        st.getLong("t"), st.optInt("dev", 0), st.optBoolean("can_arm", true),
                        st.optBoolean("other_held", false), held[0], held[1], key,
                        st.optBoolean("hotkey", false) ? key : ThimsyDeviceKeys.HOTKEY_NONE, which,
                        shoulder[0], shoulder[1], seq.optBoolean("menu", false),
                        ThimsyDeviceKeys.comboSlot(pair, keycodeOf(seq.optString("menu_button"))));
                JSONArray acts = new JSONArray();
                if ((act & ThimsyDeviceKeys.COMBO_STOP_HOLD) != 0) acts.put("stop_hold");
                if ((act & ThimsyDeviceKeys.COMBO_START_HOLD) != 0) acts.put("start_hold");
                if ((act & ThimsyDeviceKeys.COMBO_HOTKEY) != 0) {
                    acts.put(s.run == ThimsyDeviceKeys.HOTKEY_MENU ? "menu" : "hotkey");
                }
                if ((act & ThimsyDeviceKeys.COMBO_WAIT) != 0) acts.put("wait");
                if ((act & ThimsyDeviceKeys.COMBO_GIVE_BACK) != 0) acts.put("give");
                JSONObject r = new JSONObject();
                r.put("act", acts);
                r.put("run", s.run == key ? st.getString("key")
                        : s.run == 0 || s.run == ThimsyDeviceKeys.HOTKEY_MENU ? "" : "another key's");
                r.put("give", (act & ThimsyDeviceKeys.COMBO_GIVE_BACK) == 0 ? ""
                        : s.give.key == 102 ? "l1" : s.give.key == 103 ? "r1" : "another key");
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
        JSONArray triggers = new JSONArray();
        JSONArray tp = doc.optJSONArray("trigger_pad_button");
        for (int i = 0; tp != null && i < tp.length(); i++) {
            JSONObject c = tp.getJSONObject(i);
            triggers.put(ThimsyDeviceKeys.triggerPadButton(c.getInt("key"),
                    Integer.parseInt(c.getString("vendor"), 16), Integer.parseInt(c.getString("product"), 16),
                    c.optBoolean("injected", false)));
        }
        JSONArray held = new JSONArray();
        if (tp != null) {
            for (int k : ThimsyDeviceKeys.TRIGGER_HELD_KEYCODES) held.put(k);
        }
        // One hold of the function button through PhoneWindowManager's press-time chords: the owner
        // after each function key event, and what each chord does (nanoPressChordMaySummon).
        JSONArray holds = new JSONArray();
        JSONArray fhs = doc.optJSONArray("fn_hold");
        for (int i = 0; fhs != null && i < fhs.length(); i++) {
            JSONArray steps = fhs.getJSONObject(i).getJSONArray("steps");
            boolean owned = false;
            JSONArray got = new JSONArray();
            for (int j = 0; j < steps.length(); j++) {
                JSONObject st = steps.getJSONObject(j);
                if (st.has("fn")) {
                    String fn = st.getString("fn");
                    boolean down = !fn.equals("up"), fresh = fn.equals("down");
                    owned = ThimsyDeviceKeys.functionHoldOwnedByNano(owned, down, fresh,
                            fresh && st.optBoolean("nano_answers", false));
                    got.put(owned);
                } else {
                    boolean act = ThimsyDeviceKeys.pressChordSummons(owned, st.optBoolean("drop_input", false),
                            st.optLong("t", 1000), st.optLong("fence", 0));
                    if (act && st.optBoolean("raises", true)) owned = true;
                    got.put(act ? "summon" : "swallow");
                }
            }
            holds.put(got);
        }
        JSONArray armed = new JSONArray();
        JSONArray ap = doc.optJSONArray("armed_press");
        for (int i = 0; ap != null && i < ap.length(); i++) {
            JSONObject c = ap.getJSONObject(i);
            int a = ThimsyDeviceKeys.armedPress(c.getBoolean("hotkeys"), c.getBoolean("held"), c.getBoolean("over_app"),
                    c.optBoolean("nano_holds_input", false));
            armed.put(a == ThimsyDeviceKeys.ARMED_PRESS_HOTKEY ? "hotkey"
                    : a == ThimsyDeviceKeys.ARMED_PRESS_APP ? "app"
                    : a == ThimsyDeviceKeys.ARMED_PRESS_NANO ? "nano"
                    : a == ThimsyDeviceKeys.ARMED_PRESS_SWALLOW ? "swallow" : "disarm");
        }
        // The function button's hold is a HOME key's (functionHoldHome): after each of its key events.
        JSONArray homes = new JSONArray();
        JSONArray hh = doc.optJSONArray("fn_hold_home");
        for (int i = 0; hh != null && i < hh.length(); i++) {
            JSONArray steps = hh.getJSONObject(i).getJSONArray("steps");
            boolean home = false;
            JSONArray got = new JSONArray();
            for (int j = 0; j < steps.length(); j++) {
                JSONObject st = steps.getJSONObject(j);
                String fn = st.getString("fn");
                home = ThimsyDeviceKeys.functionHoldHome(home, !fn.equals("up"), fn.equals("down"),
                        st.optBoolean("home", false));
                got.put(home);
            }
            homes.put(got);
        }
        JSONArray waits = new JSONArray();
        JSONArray wr = doc.optJSONArray("wait_may_run");
        for (int i = 0; wr != null && i < wr.length(); i++) {
            JSONObject c = wr.getJSONObject(i);
            waits.put(ThimsyDeviceKeys.waitMayRun(c.optBoolean("over_app", true), c.optBoolean("drop_input", false),
                    c.optLong("fence_at_press", 0), c.optLong("fence_now", 0)));
        }
        // Whether the key's device is another controller than the hotkey combo's; combo null: that one is gone.
        JSONArray controllers = new JSONArray();
        JSONArray oc = doc.optJSONArray("other_controller");
        for (int i = 0; oc != null && i < oc.length(); i++) {
            JSONObject c = oc.getJSONObject(i);
            JSONObject k = c.getJSONObject("key"), on = c.optJSONObject("combo");
            controllers.put(ThimsyDeviceKeys.otherController(Integer.decode(c.getString("sources")),
                    k.getBoolean("external"), Integer.parseInt(k.getString("vendor"), 16),
                    Integer.parseInt(k.getString("product"), 16), k.getString("name"),
                    on == null || on.getBoolean("external"),
                    on == null ? 0 : Integer.parseInt(on.getString("vendor"), 16),
                    on == null ? 0 : Integer.parseInt(on.getString("product"), 16),
                    on == null ? null : on.getString("name")));
        }
        // Which devices are player 1's, with gammapad ("running") or without it.
        JSONArray playerOne = new JSONArray();
        JSONArray po = doc.optJSONArray("player_one");
        for (int i = 0; po != null && i < po.length(); i++) {
            JSONObject c = po.getJSONObject(i);
            JSONArray list = c.getJSONArray("devices");
            ThimsyDeviceKeys.Device[] devices = new ThimsyDeviceKeys.Device[list.length()];
            for (int j = 0; j < devices.length; j++) {
                JSONArray d = list.optJSONArray(j);
                devices[j] = d == null ? null : new ThimsyDeviceKeys.Device(d.getString(0),
                        Integer.parseInt(d.getString(1), 16), Integer.parseInt(d.getString(2), 16),
                        Integer.decode(d.getString(3)), d.getBoolean(4), d.getInt(5));
            }
            JSONArray got = new JSONArray();
            for (boolean one : ThimsyDeviceKeys.playerOneDevices(c.optBoolean("running", false),
                    c.optBoolean("merge", true), devices)) {
                got.put(one ? 1 : 0);
            }
            playerOne.put(got);
        }
        JSONArray merged = new JSONArray();
        JSONArray mc = doc.optJSONArray("merge_controllers");
        for (int i = 0; mc != null && i < mc.length(); i++) {
            merged.put(ThimsyDeviceKeys.mergeControllers(mc.getJSONArray(i).getString(0),
                    mc.getJSONArray(i).getString(1)) ? 1 : 0);
        }
        JSONObject result = new JSONObject();
        result.put("player_one", playerOne);
        result.put("merge_controllers", merged);
        result.put("wait_may_run", waits);
        result.put("other_controller", controllers);
        result.put("fn_hold", holds);
        result.put("armed_press", armed);
        result.put("fn_hold_home", homes);
        result.put("trigger_pad_button", triggers);
        result.put("trigger_held_keycodes", held);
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
            case "l1": return 102;
            case "r1": return 103;
            case "l2": return 104;
            default: return -1;
        }
    }

    private static String read(Path p) throws Exception {
        return new String(Files.readAllBytes(p), StandardCharsets.UTF_8);
    }
}
