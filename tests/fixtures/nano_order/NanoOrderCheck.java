import com.android.internal.gammaos.NanoOrderCodec;
import com.android.internal.gammaos.NanoOrderCodec.Order;
import com.android.internal.gammaos.NanoOrderCodec.Result;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/** The Java side of an order on the lines the C++ side is tested with (order/test/nano_orders.txt). */
public class NanoOrderCheck {
    private static int sSeen;

    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
        sSeen++;
    }

    private static List<String> fields(String line) {
        final List<String> out = new ArrayList<>();
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < line.length(); i++) {
            final char c = line.charAt(i);
            if (c == '\t') {
                out.add(sb.toString());
                sb = new StringBuilder();
            } else if (c == '\\' && i + 1 < line.length()) {
                final char e = line.charAt(++i);
                sb.append(e == 'n' ? '\n' : e == 't' ? '\t' : e);
            } else {
                sb.append(c);
            }
        }
        out.add(sb.toString());
        return out;
    }

    public static void main(String[] args) throws Exception {
        final String all = new String(Files.readAllBytes(Paths.get(args[0])), StandardCharsets.UTF_8);
        for (String line : all.split("\n")) {
            if (line.isEmpty() || line.charAt(0) == '#') continue;
            final List<String> f = fields(line);
            switch (f.get(0)) {
                case "order": {
                    final Order o = NanoOrderCodec.parse(f.get(1));
                    check(o != null, line);
                    check(o.verb.equals(f.get(2)) && o.timeMs == Long.parseLong(f.get(3)), line);
                    check(o.args.equals(f.subList(4, f.size())), line);
                    check(NanoOrderCodec.build(o).equals(f.get(1)), line);
                    break;
                }
                case "bad":
                    check(NanoOrderCodec.parse(f.get(1)) == null, line);
                    break;
                case "value": {
                    final String token = NanoOrderCodec.tokenOf(f.get(1));
                    check(f.get(2).equals(token == null ? "-" : token), line);
                    break;
                }
                case "judge": {
                    final Order o = new Order(f.get(3), Long.parseLong(f.get(4)), Arrays.asList());
                    final Result r = NanoOrderCodec.judge(o, f.get(2), Long.parseLong(f.get(5)));
                    check(r.text.equals(f.get(1)), line);
                    break;
                }
                case "file":
                    check(NanoOrderCodec.fileOk(Integer.parseInt(f.get(2), 8), Integer.parseInt(f.get(3)),
                            Long.parseLong(f.get(4)), Long.parseLong(f.get(5)), 1000)
                            == f.get(1).equals("ok"), line);
                    break;
                default:
                    throw new AssertionError("an unknown line: " + line);
            }
        }
        check(NanoOrderCodec.tokenOf(null) == null, "no value at all");
        final byte[] raw = new byte[16];
        for (int i = 0; i < 16; i++) raw[i] = (byte) (i * 17);
        check(NanoOrderCodec.token(raw).equals("00112233445566778899aabbccddeeff"), "a token");
        System.out.println("all passed (" + sSeen + ")");
    }
}
