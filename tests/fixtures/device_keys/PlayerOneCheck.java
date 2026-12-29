package com.android.server.policy;

import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.List;

/**
 * Runs ThimsyDeviceKeys.FirstPad and playerOneDevices over the states test_device_keys writes from
 * player_one.json, one line each, the fields apart by tabs: "case running merge goes-on", then its
 * devices, "device id name vendor product sources external number" or "gone id"; "merge new old" is one
 * question to mergeControllers. Each case prints a line, 1 or 0 for each device; each merge 1 or 0. A
 * plain text file, so that this needs a JDK and nothing of Android's.
 */
public final class PlayerOneCheck {
    private static ThimsyDeviceKeys.FirstPad pads;
    private static boolean open, running, merge;
    private static final List<Integer> ids = new ArrayList<>();
    private static final List<ThimsyDeviceKeys.Device> devices = new ArrayList<>();

    public static void main(String[] args) throws Exception {
        for (String line : Files.readAllLines(Paths.get(args[0]))) {
            final String[] f = line.split("\t", -1);
            switch (f[0]) {
                case "case":
                    answer();
                    open = true;
                    running = f[1].equals("1");
                    merge = f[2].equals("1");
                    if (!f[3].equals("1")) pads = new ThimsyDeviceKeys.FirstPad();
                    break;
                case "device":
                    ids.add(Integer.valueOf(f[1]));
                    devices.add(new ThimsyDeviceKeys.Device(f[2], Integer.parseInt(f[3], 16),
                            Integer.parseInt(f[4], 16), Integer.decode(f[5]), f[6].equals("1"),
                            Integer.parseInt(f[7])));
                    break;
                case "gone":
                    ids.add(Integer.valueOf(f[1]));
                    devices.add(null);
                    break;
                case "merge":
                    answer();
                    System.out.println(ThimsyDeviceKeys.mergeControllers(f[1], f[2]) ? "1" : "0");
                    break;
                default:
                    throw new IllegalArgumentException(line);
            }
        }
        answer();
    }

    private static void answer() {
        if (!open) return;
        final int[] id = new int[ids.size()];
        for (int i = 0; i < id.length; i++) id[i] = ids.get(i);
        final ThimsyDeviceKeys.Device[] list = devices.toArray(new ThimsyDeviceKeys.Device[0]);
        final StringBuilder out = new StringBuilder();
        for (boolean one : ThimsyDeviceKeys.playerOneDevices(running, merge, list, pads.choose(running, id, list))) {
            out.append(one ? '1' : '0');
        }
        System.out.println(out);
        open = false;
        ids.clear();
        devices.clear();
    }
}
