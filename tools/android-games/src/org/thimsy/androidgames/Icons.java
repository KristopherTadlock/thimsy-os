package org.thimsy.androidgames;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Collection;
import java.util.HashSet;
import java.util.Set;
import java.util.function.Supplier;

/**
 * The games' app icons, "<game file's name>.png" in a folder of this app's own. Nano reads them
 * there (androidGamesIconDir, platform/firmware/Apps.cpp) for a game that has no picture. No
 * Android types, so the host test runs it (tools/android-games/test/IconsCheck.java).
 */
final class Icons {
    private final File dir;

    Icons(File dir) {
        this.dir = dir;
    }

    File file(String name) {
        return new File(dir, name + ".png");
    }

    /**
     * Saves the game's icon unless it is there from the installed version of the game (an update can
     * change it), through a temporary file, so a broken PNG is never in its place. False if it
     * could not be written; a game without an icon (null) is no failure.
     */
    boolean update(String name, long updated, Supplier<byte[]> icon) {
        File f = file(name);
        if (f.exists() && f.lastModified() >= updated) return true;
        byte[] png = icon.get();
        if (png == null) return true;
        if (!dir.isDirectory() && !dir.mkdirs()) return false;
        File tmp = new File(dir, ".tmp");
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(png);
            out.getFD().sync();
        } catch (IOException e) {
            tmp.delete();
            return false;
        }
        if (tmp.renameTo(f)) return true;
        tmp.delete();
        return false;
    }

    /** Deletes every icon but those of the games in names, and what an interrupted write left. */
    void sweep(Collection<String> names) {
        File[] files = dir.listFiles();
        if (files == null) return;
        Set<String> keep = new HashSet<>();
        for (String name : names) keep.add(file(name).getName());
        for (File f : files) {
            if (!keep.contains(f.getName())) f.delete();
        }
    }

    // Until 2026-12 the icons were saved as the games' art in ES-DE's media folder, each with a tEXt
    // chunk ("Software" = this app's package, which had another name until 2026-11-11) right after the
    // PNG signature (8 bytes) and IHDR (25 bytes). The chunk's length comes first (4 bytes).
    private static final String[] OLD_FOLDERS = {"covers", "miximages"};
    private static final String[] MARKS = {
        "tEXtSoftware\0org.thimsy.androidgames", "tEXtSoftware\0org.gammaosnextimproved.androidgames"};
    private static final int MARK_AT = 8 + 25 + 4;

    /**
     * Deletes the icons older versions saved in the androidgames folder of ES-DE's media, told by their
     * mark; every other file there is the user's or scraped, and stays. False if one could not be read
     * or deleted, so it is tried again.
     */
    static boolean removeOld(File media) {
        boolean done = true;
        for (String folder : OLD_FOLDERS) {
            File old = new File(media, folder);
            if (!old.exists()) continue;
            File[] files = old.listFiles();
            if (files == null) {
                done = false;
                continue;
            }
            for (File f : files) {
                // ".<name>.png.tmp" is one whose write was interrupted.
                if (!f.isFile() || !(f.getName().endsWith(".png") || f.getName().endsWith(".png.tmp"))) continue;
                try {
                    if (isMarked(f) && !f.delete()) done = false;
                } catch (IOException e) {
                    done = false;
                }
            }
        }
        return done;
    }

    /** The PNG carries this app's mark: an older version of this app wrote it. */
    static boolean isMarked(File png) throws IOException {
        byte[] head = new byte[128];
        int n = 0;
        try (InputStream in = new FileInputStream(png)) {
            for (int r; n < head.length && (r = in.read(head, n, head.length - n)) > 0; ) n += r;
        }
        for (String m : MARKS) {
            byte[] mark = m.getBytes(StandardCharsets.ISO_8859_1);
            // The chunk's length is checked too, so a longer name than the package's is another program's.
            if (n >= MARK_AT + mark.length && head[MARK_AT - 1] == mark.length - 4
                    && Arrays.equals(Arrays.copyOfRange(head, MARK_AT, MARK_AT + mark.length), mark)) {
                return true;
            }
        }
        return false;
    }
}
