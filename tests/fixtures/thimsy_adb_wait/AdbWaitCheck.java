import com.android.server.gammaos.ThimsyAdbWait;
import com.android.server.gammaos.ThimsyAdbWait.Step;

/** How a computer's adb key is allowed in Nano mode with the volume keys, beside the pop-up. */
public class AdbWaitCheck {
    private static final String KEY = "AA:BB", OTHER = "CC:DD";
    private static int sSeen;

    private static void eq(Object want, Object got, String what) {
        if (!want.equals(got)) throw new AssertionError(what + ": wanted " + want + ", got " + got);
        sSeen++;
    }

    public static void main(String[] args) {
        ThimsyAdbWait w = new ThimsyAdbWait(KEY, 1000);
        eq(Step.ASK, w.next(1000, true, true, null), "the pop-up is asked for at once");
        eq(KEY, w.offered(1000), "and the key is offered to the volume keys");
        eq(Step.WAIT, w.next(1500, true, true, null), "once");
        eq(Step.APPROVE, w.next(2000, true, true, KEY), "the same key is allowed");
        eq("", w.offered(2000), "and not offered any more");
        eq(false, w.end(), "the pop-up's later answer says nothing");
        eq(Step.DONE, w.next(2500, true, true, KEY), "nor does a second order");

        w = new ThimsyAdbWait(KEY, 0);
        eq(Step.ASK, w.next(0, true, true, null), "ask");
        eq(Step.WAIT, w.next(500, true, true, OTHER), "another key's order allows nothing");
        eq(true, w.end(), "the pop-up answers first");
        eq(Step.DONE, w.next(1000, true, true, KEY), "then the keys allow nothing");

        w = new ThimsyAdbWait(KEY, 0);
        eq(Step.ASK, w.next(0, false, true, KEY), "a network key: the pop-up only, whatever is ordered");
        eq("", w.offered(0), "never offered");
        eq(Step.DONE, w.next(3000, false, true, KEY), "nothing to look for; the pop-up answers");
        eq(true, w.end(), "and its answer counts");

        w = new ThimsyAdbWait(KEY, 0);
        eq(Step.WAIT, w.next(0, false, false, null), "the cable's news may be late");
        eq(Step.WAIT, w.next(1000, true, false, null), "it came");
        eq(KEY, w.offered(1000), "offered now");

        w = new ThimsyAdbWait(KEY, 0);
        eq(Step.WAIT, w.next(0, false, false, null), "a network key without pop-ups");
        eq(Step.REFUSE, w.next(3000, false, false, null), "is refused");
        eq(Step.DONE, w.next(3500, false, false, null), "once");

        w = new ThimsyAdbWait(KEY, 0);
        eq(Step.WAIT, w.next(0, true, false, null), "no pop-ups yet: the key waits");
        eq(Step.ASK, w.next(20000, true, true, null), "and is asked about when they come");
        eq(Step.DONE, w.next(60000, true, true, KEY), "expired: an order is too late");
        eq("", w.offered(60000), "and it is not offered");

        w = new ThimsyAdbWait(KEY, 0);
        eq(Step.WAIT, w.next(59999, true, false, null), "no pop-ups at all: up to the limit");
        eq(Step.REFUSE, w.next(60000, true, false, null), "then refused");

        w = new ThimsyAdbWait(KEY, 0);
        eq(Step.ASK, w.next(0, true, true, null), "ask");
        eq(Step.DONE, w.next(500, false, true, KEY), "the cable went: an order allows nothing");
        eq(Step.DONE, w.next(1000, true, true, KEY), "nor after another cable came");
        eq("", w.offered(1000), "not offered either");

        eq(true, ThimsyAdbWait.onCable(true, true, "", "", ""), "no port");
        eq(true, ThimsyAdbWait.onCable(true, true, "", "0", "-1"), "ports that are off");
        eq(false, ThimsyAdbWait.onCable(true, true, "", "5555", ""), "adb tcpip");
        eq(false, ThimsyAdbWait.onCable(true, true, "", "", "5555"), "a kept port");
        eq(false, ThimsyAdbWait.onCable(true, true, "tcp:5555", "", ""), "listen_addrs");
        eq(false, ThimsyAdbWait.onCable(false, true, "", "", ""), "no cable");
        eq(false, ThimsyAdbWait.onCable(true, false, "", "", ""), "adb not on USB");
        System.out.println("all passed (" + sSeen + ")");
    }
}
