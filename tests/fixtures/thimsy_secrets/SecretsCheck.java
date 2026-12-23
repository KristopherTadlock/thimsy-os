package com.android.internal.gammaos;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.nio.file.attribute.PosixFilePermissions;
import java.util.HashMap;
import java.util.Map;

/** ThimsySecrets on real files, case for case as nano_secrets_test.cpp has them. Made-up passwords. */
public class SecretsCheck {
    private static final String SHARE = "persist.gammaos.share.2.pass";
    private static final String SCRAPER = "persist.gammaos.scraper.sspass";
    private static int sSeen;

    private static final Map<String, String> sProps = new HashMap<>();
    private static boolean sPropsFail;

    private static final ThimsySecrets.Old OLD = new ThimsySecrets.Old() {
        @Override
        public String value(String prop) {
            return sProps.getOrDefault(prop, "");
        }

        @Override
        public boolean clear(String prop) {
            if (sPropsFail) return false;
            sProps.remove(prop);
            return true;
        }
    };

    private static void eq(Object want, Object got, String what) {
        if (!want.equals(got)) throw new AssertionError(what + ": wanted " + want + ", got " + got);
        sSeen++;
    }

    private static void mode(Path path, String mode) throws Exception {
        Files.setPosixFilePermissions(path, PosixFilePermissions.fromString(mode));
    }

    private static int files(Path dir) {
        return dir.toFile().list().length;
    }

    public static void main(String[] args) throws Exception {
        final Path root = Paths.get(args[0]);
        final int uid = (Integer) Files.getAttribute(root, "unix:uid");
        final Path dir = root.resolve("store");
        Files.createDirectory(dir);
        mode(dir, "rwx------");
        final ThimsySecrets s = new ThimsySecrets(dir.toString(), uid, OLD);
        final Path share = dir.resolve("share.2.pass");

        for (String name : ThimsySecrets.NAMES) System.out.println("name " + name);
        eq("", ThimsySecrets.fileName("persist.gammaos.share.5.pass"), "an unknown name");
        eq(false, s.write("persist.gammaos.share.1.host", "x"), "is not stored");
        eq(false, s.move("persist.gammaos.share.1.host"), "nor moved");
        eq("", s.read("persist.gammaos.share.1.host"), "nor read");
        eq(0, files(dir), "and leaves no file");

        for (String pw : new String[] {"a", "p\u00e4ssw\u00f6rd \u65e5", "line\n", "x".repeat(200),
                "y".repeat(1024)}) {
            eq(true, s.write(SHARE, pw), "stored");
            eq(pw, s.read(SHARE), "and read");
            eq(pw, new String(Files.readAllBytes(share), StandardCharsets.UTF_8), "as plain text");
            eq(true, s.write(SHARE, pw), "again");
        }
        eq("rw-------", PosixFilePermissions.toString(Files.getPosixFilePermissions(share)), "closed");
        eq(1, files(dir), "one file");
        eq(false, s.write(SHARE, "z".repeat(1025)), "too long");
        eq("y".repeat(1024), s.read(SHARE), "the old one stays");
        sProps.put(SHARE, "older");
        eq("y".repeat(1024), s.read(SHARE), "the file wins");
        eq(true, s.move(SHARE), "nothing to move");
        eq("", OLD.value(SHARE), "the property is cleared");
        eq("y".repeat(1024), s.read(SHARE), "the file stays");
        sProps.put(SHARE, "older");
        eq(true, s.write(SHARE, ""), "empty deletes");
        eq("", s.read(SHARE), "both");
        eq(true, s.write(SHARE, null), "there was none");
        eq(0, files(dir), "no file");

        sProps.put(SHARE, "moved");
        eq("moved", s.read(SHARE), "the property's is used");
        eq(0, files(dir), "reading moves nothing");
        eq(true, s.move(SHARE), "moved");
        eq("", OLD.value(SHARE), "cleared");
        eq("moved", s.read(SHARE), "and read from the file");
        eq(1, files(dir), "one file");

        Files.delete(share);
        sProps.put(SHARE, "kept");
        Files.createDirectories(share.resolve("x"));
        eq(false, s.move(SHARE), "a failed write");
        eq(false, s.write(SHARE, "new"), "either way");
        eq("kept", s.read(SHARE), "keeps the property");
        eq(1, files(dir), "and leaves nothing half-written");
        Files.delete(share.resolve("x"));
        Files.delete(share);

        sProps.put(SHARE, "b".repeat(1025));
        eq(false, s.move(SHARE), "one that does not read back");
        eq("b".repeat(1025), OLD.value(SHARE), "keeps the property");
        sProps.put(SHARE, "older");
        sPropsFail = true;
        eq(false, s.move(SHARE), "a property that stays");
        eq(false, s.write(SHARE, "newer"), "is reported");
        eq("newer", s.read(SHARE), "and the file is used");
        sPropsFail = false;
        sProps.clear();

        Files.write(share, "planted".getBytes(StandardCharsets.UTF_8));
        mode(share, "rw-r--r--");
        eq("", s.read(SHARE), "a file others can open");
        sProps.put(SHARE, "real");
        eq(true, s.move(SHARE), "is replaced");
        eq("real", s.read(SHARE), "by the property's");
        Files.delete(share);
        final Path elsewhere = root.resolve("elsewhere");
        Files.write(elsewhere, "other".getBytes(StandardCharsets.UTF_8));
        mode(elsewhere, "rw-------");
        Files.createSymbolicLink(share, elsewhere);
        eq("", s.read(SHARE), "a link");
        eq(true, s.write(SHARE, "mine"), "is replaced");
        eq("mine", s.read(SHARE), "too");
        eq("other", new String(Files.readAllBytes(elsewhere), StandardCharsets.UTF_8), "not followed");

        mode(dir, "rwxr-x---");
        eq("", s.read(SHARE), "a folder others can open");
        eq(false, s.write(SCRAPER, "x"), "takes nothing");
        mode(dir, "rwx------");
        final ThimsySecrets none = new ThimsySecrets(root.resolve("missing").toString(), uid, OLD);
        sProps.put(SHARE, "kept");
        eq(false, none.move(SHARE), "no folder");
        eq("kept", none.read(SHARE), "keeps the property");
        System.out.println("all passed (" + sSeen + ")");
    }
}
