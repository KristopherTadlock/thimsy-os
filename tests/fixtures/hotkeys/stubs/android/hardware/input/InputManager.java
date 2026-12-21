package android.hardware.input;

import android.os.SystemClock;
import android.view.InputDevice;
import android.view.KeyEvent;

import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Records each injected key as {uptime ms, keycode, action, meta, repeat
 *  count, device id, source}. Tests register input devices in `devices`
 *  (inject_device: Thimsy Player 1's slot device). */
public final class InputManager {
    public static final int INJECT_INPUT_EVENT_MODE_ASYNC = 0;
    private static final InputManager sInstance = new InputManager();
    public final List<long[]> injected = new ArrayList<>();
    public final Map<Integer, InputDevice> devices = new LinkedHashMap<>();

    public static InputManager getInstance() {
        return sInstance;
    }

    public int[] getInputDeviceIds() {
        int[] ids = new int[devices.size()];
        int i = 0;
        for (Integer id : devices.keySet()) ids[i++] = id;
        return ids;
    }

    public InputDevice getInputDevice(int id) {
        return devices.get(id);
    }

    public boolean injectInputEvent(KeyEvent ev, int mode) {
        injected.add(new long[] {SystemClock.uptimeMillis(), ev.getKeyCode(), ev.getAction(), ev.getMetaState(),
                ev.getRepeatCount(), ev.getDeviceId(), ev.getSource()});
        return true;
    }
}
