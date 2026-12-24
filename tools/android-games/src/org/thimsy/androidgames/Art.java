package org.thimsy.androidgames;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.LinkedHashSet;
import java.util.Set;
import java.util.function.Supplier;
import java.util.zip.CRC32;

/**
 * The games' art: where Nano reads it, and which of it this app made. The
 * images this app writes (a game's icon) carry a PNG text chunk naming it, and
 * only marked images are ever replaced or deleted. No Android types, so the
 * host tests run it (tools/android-games/test/ArtCheck.java).
 */
final class Art {
    static final String DEFAULT_MEDIA = "/storage/emulated/0/ES-DE/downloaded_media";
    static final String SYSTEM = "androidgames";
    static final String[] FOLDERS = {"covers", "miximages"};
    // The image types Nano looks for, best first (esdeMediaExts, NanoThemeEngine.cpp).
    static final String[] TYPES = {".png", ".jpg", ".jpeg", ".webp"};

    /** The media folder icons are written to: the first one Nano reads. */
    final File media;
    // The folder that must be there before anything is written, or null: the ES-DE folder on a card
    // or the media folder the user chose. It is never made here, since a card may be out.
    private final File mustExist;
    private final File[] read;    // the media folders Nano reads
    private final File[] known;   // and the default one, where older versions always wrote

    /**
     * Nano's own order (esdeMediaRoots, NanoThemeEngine.cpp): the ES-DE folder's media when Nano
     * uses one (persist.gammaos.nano.esde.dir), and nothing else; else the chosen media folder
     * (persist.gammaos.nano.esde.mediadir), then the default one.
     */
    Art(String esdeDir, String mediaDir) {
        this(esdeDir, mediaDir, new File(DEFAULT_MEDIA));
    }

    Art(String esdeDir, String mediaDir, File defaultMedia) {
        String store = folder(esdeDir);
        String chosen = folder(mediaDir);
        if (store != null) {
            mustExist = new File(store);
            media = new File(store, "downloaded_media");
            read = new File[] {media};
        } else if (chosen != null) {
            mustExist = new File(chosen);
            media = mustExist;
            read = new File[] {media, defaultMedia};
        } else {
            mustExist = null;
            media = defaultMedia;
            read = new File[] {media};
        }
        Set<File> all = new LinkedHashSet<>(Arrays.asList(read));
        all.add(defaultMedia);
        known = all.toArray(new File[0]);
    }

    /** A folder setting as Nano takes it, by the path an app opens it with; null when unset. */
    private static String folder(String path) {
        if (path == null) return null;
        while (path.length() > 1 && path.endsWith("/")) path = path.substring(0, path.length() - 1);
        if (path.length() < 2 || path.charAt(0) != '/') return null;
        path += "/";
        for (String[] p : new String[][] {{"/mnt/media_rw/", "/storage/"},
                {"/data/media/0/", "/storage/emulated/0/"}, {"/sdcard/", "/storage/emulated/0/"}}) {
            if (path.startsWith(p[0])) {
                path = p[1] + path.substring(p[0].length());
                break;
            }
        }
        return path.substring(0, path.length() - 1);
    }

    /** The folder the art goes in is there (its card is in). */
    boolean ready() {
        return mustExist == null || mustExist.isDirectory();
    }

    /**
     * Gives a game its icon as its art in each folder where Nano finds no picture for it, or finds
     * this app's own from before the installed version of the game (an update can change the icon).
     * A picture from anywhere else, of any type, is kept, and an icon beside it goes, since Nano
     * could show the icon first. False if an icon could not be written.
     */
    boolean update(String name, long updated, Supplier<byte[]> icon) {
        if (!ready()) return true;
        byte[] png = null;
        boolean ok = true;
        for (String folder : FOLDERS) {
            if (hasPicture(folder, name)) {
                deleteIcons(folder, name, null);
                continue;
            }
            File art = file(media, folder, name, ".png");
            if (!art.exists() || art.lastModified() < updated) {
                if (png == null && (png = icon.get()) == null) return ok;
                if (!publish(art, mark(png))) {
                    ok = false;
                    continue;
                }
            }
            deleteIcons(folder, name, art);   // the copy an older version wrote to the default folder
        }
        return ok;
    }

    /** Deletes the game's icons that this app wrote. */
    void delete(String name) {
        for (String folder : FOLDERS) deleteIcons(folder, name, null);
    }

    /**
     * The first test build wrote unmarked art. Its art is exactly the game's icon, so a file that
     * is that image gets the mark; any other file (a scraped or chosen cover) is left as the
     * user's. False if a file could not be marked, so it is tried again.
     */
    boolean adopt(String name, byte[] png) {
        boolean done = true;
        for (File root : known) {
            for (String folder : FOLDERS) {
                File art = file(root, folder, name, ".png");
                try {
                    if (art.isFile() && art.length() == png.length
                            && Arrays.equals(readAll(art, png.length), png)) {
                        long modified = art.lastModified();
                        if (publish(art, mark(png))) {
                            art.setLastModified(modified);   // still as old as the icon it shows
                        } else {
                            done = false;
                        }
                    }
                } catch (IOException e) {
                    done = false;
                }
            }
        }
        return done;
    }

    /** Nano finds a picture for the game that this app did not make. */
    private boolean hasPicture(String folder, String name) {
        for (File root : read) {
            for (String type : TYPES) {
                File art = file(root, folder, name, type);
                if (art.exists() && !isOurs(art)) return true;
            }
        }
        return false;
    }

    private void deleteIcons(String folder, String name, File keep) {
        for (File root : known) {
            File art = file(root, folder, name, ".png");
            if (!art.equals(keep) && isOurs(art)) art.delete();
        }
    }

    static File file(File root, String folder, String name, String type) {
        return new File(new File(new File(root, SYSTEM), folder), name + type);
    }

    /**
     * Writes data to f through a temporary file, so a failed write never leaves
     * a broken PNG in its place. False if f was not written.
     */
    private static boolean publish(File f, byte[] data) {
        File folder = f.getParentFile();
        if (!folder.isDirectory() && !folder.mkdirs()) return false;
        File tmp = new File(folder, "." + f.getName() + ".tmp");
        boolean ok;
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(data);
            out.getFD().sync();
            ok = true;
        } catch (IOException e) {
            ok = false;
        }
        if (!ok || !tmp.renameTo(f)) {
            tmp.delete();
            return false;
        }
        return true;
    }

    // A tEXt chunk ("Software" = this package) right after the PNG signature (8
    // bytes) and IHDR, which is always the first chunk and 25 bytes long. Nano
    // knows the icons by it too (androidGamesMark, NanoScrapePlan.h). The second
    // package is this app's name before it was renamed, on icons it wrote then.
    static final String[] PACKAGES = {"org.thimsy.androidgames", "org.gammaosnextimproved.androidgames"};
    private static final int MARK_AT = 8 + 25;

    private static byte[] markChunk(String pkg) {
        byte[] data = ("Software\0" + pkg).getBytes(StandardCharsets.ISO_8859_1);
        ByteBuffer chunk = ByteBuffer.allocate(12 + data.length);
        chunk.putInt(data.length).put("tEXt".getBytes(StandardCharsets.ISO_8859_1)).put(data);
        CRC32 crc = new CRC32();
        crc.update(chunk.array(), 4, 4 + data.length);
        chunk.putInt((int) crc.getValue());
        return chunk.array();
    }

    static byte[] mark(byte[] png) {
        return mark(png, PACKAGES[0]);
    }

    static byte[] mark(byte[] png, String pkg) {
        byte[] chunk = markChunk(pkg);
        byte[] marked = new byte[png.length + chunk.length];
        System.arraycopy(png, 0, marked, 0, MARK_AT);
        System.arraycopy(chunk, 0, marked, MARK_AT, chunk.length);
        System.arraycopy(png, MARK_AT, marked, MARK_AT + chunk.length, png.length - MARK_AT);
        return marked;
    }

    /** The art carries this app's mark: this app wrote it. */
    static boolean isOurs(File art) {
        for (String pkg : PACKAGES) {
            byte[] chunk = markChunk(pkg);
            try {
                byte[] head = readAll(art, MARK_AT + chunk.length);
                if (head != null && Arrays.equals(Arrays.copyOfRange(head, MARK_AT, head.length), chunk)) {
                    return true;
                }
            } catch (IOException e) {
                return false;
            }
        }
        return false;
    }

    /** The first length bytes of f, or null if it is shorter. */
    private static byte[] readAll(File f, int length) throws IOException {
        byte[] data = new byte[length];
        try (FileInputStream in = new FileInputStream(f)) {
            int n = 0;
            for (int r; n < length && (r = in.read(data, n, length - n)) > 0; ) n += r;
            return n == length ? data : null;
        }
    }
}
