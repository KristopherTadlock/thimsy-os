package org.thimsy.androidgames;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.Collection;
import java.util.LinkedHashSet;
import java.util.Set;
import java.util.TreeSet;
import java.util.function.BooleanSupplier;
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
    // The image types the ES-DE app shows for a game, best first. An icon in miximages would hide a
    // picture in any of the others; one in covers, the last, hides none.
    static final String[] ESDE_ORDER = {"miximages", "screenshots", "titlescreens", "covers"};
    private static final String TEMP = ".png.tmp";   // .<name>.png.tmp: an icon being written

    /**
     * The media folder icons are written to: the ES-DE folder's when Nano uses one, else the default
     * one. Never the one the user chose, which may be on a card that is out, or not for apps to
     * write: Nano reads the default one after it.
     */
    final File media;
    // The folder that must be there before anything is written, or null: the ES-DE folder Nano uses.
    // It is never made here, since a card may be out.
    private final File mustExist;
    private final File[] read;    // the media folders Nano reads
    private final File[] known;   // and the default one, where older versions always wrote

    /**
     * Nano's own order (esdeMediaRoots, NanoThemeEngine.cpp): the ES-DE folder's media when Nano
     * uses one (persist.gammaos.nano.esde.dir), and nothing else; else the chosen media folder
     * (persist.gammaos.nano.esde.mediadir), then the default one, which the icons go to.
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
        } else {
            mustExist = null;
            media = defaultMedia;
            read = chosen != null ? new File[] {new File(chosen), media} : new File[] {media};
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
     * A picture from anywhere else, of any type, is kept, also one that comes while the icon is
     * drawn, and an icon beside it goes, since it could be shown first. False if an icon could not
     * be written.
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
                // Drawing it took a while, and Nano's scraper saves its covers under this name.
                Published done = publish(art, mark(png), () -> !hasPicture(folder, name));
                if (done == Published.FAILED) {
                    ok = false;
                    continue;
                }
                if (done == Published.UNWANTED) {
                    deleteIcons(folder, name, null);
                    continue;
                }
            }
            deleteIcons(folder, name, art);   // the copy an older version wrote to another folder
        }
        return ok;
    }

    /** Deletes the game's icons that this app wrote. */
    void delete(String name) {
        for (String folder : FOLDERS) deleteIcons(folder, name, null);
    }

    /**
     * Deletes the icons of games that are not among names (the game files' names without .app): a
     * game removed or renamed while the card with its icon was out. Temporary files go too when they
     * carry the mark. Nothing while the card is out. The number of files deleted.
     */
    int sweep(Collection<String> names) {
        if (!ready()) return 0;
        // A card's file system may take two spellings for one name.
        Set<String> games = new TreeSet<>(String.CASE_INSENSITIVE_ORDER);
        games.addAll(names);
        int deleted = 0;
        for (File root : known) {
            for (String folder : FOLDERS) {
                File[] files = new File(new File(root, SYSTEM), folder).listFiles();
                if (files == null) continue;
                for (File f : files) {
                    String name = f.getName();
                    if (name.startsWith(".") && name.endsWith(TEMP)) {
                        name = name.substring(1, name.length() - TEMP.length());
                    } else if (name.endsWith(".png")) {
                        name = name.substring(0, name.length() - ".png".length());
                    } else {
                        continue;
                    }
                    if (!games.contains(name) && isOurs(f) && f.delete()) deleted++;
                }
            }
        }
        return deleted;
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
                    if (sameFile(art, png)) {
                        long modified = art.lastModified();
                        Published marked = publish(art, mark(png), () -> isImage(art, png));
                        if (marked == Published.DONE) {
                            art.setLastModified(modified);   // still as old as the icon it shows
                        } else if (marked == Published.FAILED) {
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

    private static boolean sameFile(File f, byte[] data) throws IOException {
        return f.isFile() && f.length() == data.length && Arrays.equals(readAll(f, data.length), data);
    }

    /** sameFile, and no for a file that can't be read. */
    private static boolean isImage(File f, byte[] data) {
        try {
            return sameFile(f, data);
        } catch (IOException e) {
            return false;
        }
    }

    /**
     * The game has a picture this app did not make, which an icon in folder could hide: one in that
     * folder, and for miximages one of any type the ES-DE app shows after it.
     */
    private boolean hasPicture(String folder, String name) {
        for (String shown : "miximages".equals(folder) ? ESDE_ORDER : new String[] {folder}) {
            for (File root : read) {
                for (String type : TYPES) {
                    File art = file(root, shown, name, type);
                    if (art.exists() && !isOurs(art)) return true;
                }
            }
        }
        return false;
    }

    /** Deletes this app's icons of the game in folder but keep, and what an interrupted write left. */
    private void deleteIcons(String folder, String name, File keep) {
        for (File root : known) {
            File art = file(root, folder, name, ".png");
            if (!art.equals(keep) && isOurs(art)) art.delete();
            temp(art).delete();
        }
    }

    static File file(File root, String folder, String name, String type) {
        return new File(new File(new File(root, SYSTEM), folder), name + type);
    }

    private static File temp(File art) {
        return new File(art.getParentFile(), "." + art.getName() + ".tmp");
    }

    private enum Published { DONE, UNWANTED, FAILED }

    /**
     * Writes data to f through a temporary file, so a failed write never leaves a broken PNG in its
     * place. wanted is asked last, right before f is replaced: UNWANTED, and f as it is, when it says
     * no. FAILED, and f as it is, when f could not be written.
     */
    private static Published publish(File f, byte[] data, BooleanSupplier wanted) {
        File folder = f.getParentFile();
        if (!folder.isDirectory() && !folder.mkdirs()) return Published.FAILED;
        File tmp = temp(f);
        boolean ok;
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(data);
            out.getFD().sync();
            ok = true;
        } catch (IOException e) {
            ok = false;
        }
        boolean write = ok && wanted.getAsBoolean();
        if (write && tmp.renameTo(f)) return Published.DONE;
        tmp.delete();
        return ok && !write ? Published.UNWANTED : Published.FAILED;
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
