package org.thimsy.androidgames;

import java.io.ByteArrayOutputStream;
import java.io.DataOutputStream;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.Collections;

/** Host checks of Icons (tests/unit/test_android_games.py runs it in an empty folder it gives). */
public final class IconsCheck {
    private static final String NOW = "org.thimsy.androidgames";
    private static final String BEFORE = "org.gammaosnextimproved.androidgames";
    private static File work;
    private static File dir;
    private static File media;
    private static int drawn;

    public static void main(String[] args) throws IOException {
        for (Check c : new Check[] {
                IconsCheck::savesAnIconOnce, IconsCheck::anUpdatedGameGetsItsNewIcon,
                IconsCheck::aGameWithoutAnIconIsNoFailure, IconsCheck::aFailedWriteLeavesWhatWasThere,
                IconsCheck::sweepsWhatIsNotListed, IconsCheck::removesOnlyMarkedArt,
                IconsCheck::nothingToRemove, IconsCheck::anUnreadableFolderIsTriedAgain}) {
            work = Files.createTempDirectory(new File(args[0]).toPath(), "c").toFile();
            dir = new File(work, "files/icons");
            media = new File(work, "media/androidgames");
            drawn = 0;
            c.run();
        }
        System.out.println("IconsCheck: all passed");
    }

    private interface Check { void run() throws IOException; }

    private static void savesAnIconOnce() throws IOException {
        Icons icons = new Icons(dir);
        String name = "Dungeons & Dragons v1.5 (2)";
        check(icons.update(name, 1000, () -> draw("one")), "saved, making the folder");
        check(text(new File(dir, name + ".png")).equals("one"), "under the game file's name");
        check(icons.update(name, 1000, () -> draw("two")) && drawn == 1, "not drawn again");
        check(dir.list().length == 1, "no temporary file left");
    }

    private static void anUpdatedGameGetsItsNewIcon() throws IOException {
        Icons icons = new Icons(dir);
        icons.update("G", 1000, () -> draw("old"));
        check(icons.file("G").setLastModified(50_000), "an icon from before");
        check(icons.update("G", 50_000, () -> draw("new")) && text(icons.file("G")).equals("old"), "the same version keeps it");
        check(icons.update("G", 60_000, () -> draw("new")) && text(icons.file("G")).equals("new"), "an update's icon replaces it");
    }

    private static void aGameWithoutAnIconIsNoFailure() throws IOException {
        check(new Icons(dir).update("G", 0, () -> null), "no failure");
        check(!dir.exists(), "and nothing written");
    }

    private static void aFailedWriteLeavesWhatWasThere() throws IOException {
        Icons icons = new Icons(dir);
        icons.update("G", 0, () -> draw("old"));
        check(icons.file("G").setLastModified(50_000), "an icon from before");
        write(new File(dir, ".tmp/x"), bytes("x"));   // a folder where the temporary file goes
        check(!icons.update("G", 60_000, () -> draw("new")), "the failure is reported");
        check(text(icons.file("G")).equals("old"), "the icon there stays");
    }

    private static void sweepsWhatIsNotListed() throws IOException {
        Icons icons = new Icons(dir);
        icons.sweep(Collections.singleton("G"));   // no folder yet
        for (String name : new String[] {"Kept", "Gone"}) icons.update(name, 0, () -> draw(name));
        write(new File(dir, ".tmp"), bytes("half"));
        icons.sweep(Arrays.asList("Kept", "Never had one"));
        check(Arrays.equals(dir.list(), new String[] {"Kept.png"}), "only the listed game's icon is left");
        icons.sweep(Collections.emptyList());
        check(dir.list().length == 0, "none without games");
    }

    private static void removesOnlyMarkedArt() throws IOException {
        byte[] now = png(NOW), before = png(BEFORE), other = png(NOW + ".other"), plain = png(null);
        for (String folder : new String[] {"covers", "miximages"}) {
            write(new File(media, folder + "/Now.png"), now);
            write(new File(media, folder + "/Before.png"), before);
            write(new File(media, folder + "/.Half.png.tmp"), Arrays.copyOf(now, 100));
            write(new File(media, folder + "/Scraped.png"), plain);
            write(new File(media, folder + "/Other.png"), other);
            write(new File(media, folder + "/Empty.png"), new byte[0]);
            write(new File(media, folder + "/Short.png"), Arrays.copyOf(now, 50));
            write(new File(media, folder + "/Now.jpg"), now);
            write(new File(media, folder + "/Folder.png/Now.png"), now);
        }
        write(new File(media, "screenshots/Now.png"), now);   // the helper never wrote here
        check(Icons.removeOld(media), "all read and deleted");
        for (String folder : new String[] {"covers", "miximages"}) {
            String[] left = new File(media, folder).list();
            Arrays.sort(left);
            check(Arrays.equals(left, new String[] {
                    "Empty.png", "Folder.png", "Now.jpg", "Other.png", "Scraped.png", "Short.png"}),
                    "only the marked icons go from " + folder + ": " + Arrays.toString(left));
            check(Arrays.equals(Files.readAllBytes(new File(media, folder + "/Scraped.png").toPath()), plain), "a cover as it was");
        }
        check(new File(media, "screenshots/Now.png").exists(), "no other folder is touched");
    }

    private static void nothingToRemove() throws IOException {
        check(Icons.removeOld(media), "a folder that is not there is done");
        check(!media.exists(), "and is not made");
    }

    private static void anUnreadableFolderIsTriedAgain() throws IOException {
        write(new File(media, "covers"), bytes("not a folder"));   // listFiles() gives null
        write(new File(media, "miximages/Now.png"), png(NOW));
        check(!Icons.removeOld(media), "not done");
        check(!new File(media, "miximages/Now.png").exists(), "the other folder is cleared all the same");
    }

    /** A PNG's start as the older helper wrote it: signature, IHDR, then the mark (none for null). */
    private static byte[] png(String pkg) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        DataOutputStream out = new DataOutputStream(bytes);
        out.write(new byte[] {(byte) 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'});
        out.writeInt(13);
        out.write(bytes("IHDR"));
        out.write(new byte[13 + 4]);
        if (pkg != null) {
            byte[] data = bytes("Software\0" + pkg);
            out.writeInt(data.length);
            out.write(bytes("tEXt"));
            out.write(data);
            out.writeInt(0);   // the CRC, which nothing here reads
        }
        out.write(new byte[200]);
        return bytes.toByteArray();
    }

    private static byte[] draw(String what) {
        drawn++;
        return bytes(what);
    }

    private static byte[] bytes(String s) {
        return s.getBytes(StandardCharsets.ISO_8859_1);
    }

    private static String text(File f) throws IOException {
        return new String(Files.readAllBytes(f.toPath()), StandardCharsets.ISO_8859_1);
    }

    private static void write(File f, byte[] data) throws IOException {
        Files.createDirectories(f.getParentFile().toPath());
        Files.write(f.toPath(), data);
    }

    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }
}
