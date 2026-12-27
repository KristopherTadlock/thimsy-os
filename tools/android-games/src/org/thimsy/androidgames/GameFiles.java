package org.thimsy.androidgames;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.function.Predicate;

/**
 * The folder of game files, "<game name>.app", each holding a package name. Nano, ES-DE and the player
 * write there too, so a file goes only when its app was seen installed at an earlier sync and is
 * uninstalled now. No Android types, so the host test runs it (tools/android-games/test/GameFilesCheck.java).
 */
final class GameFiles {
    static final String EXT = ".app";
    private final File dir;

    GameFiles(File dir) {
        this.dir = dir;
    }

    /** What a sync found and did. */
    static final class Result {
        final Map<String, String> names = new HashMap<>();   // the installed apps' files without .app -> package
        final Set<String> seen = new HashSet<>();            // the packages to give the next sync
        final List<String> problems = new ArrayList<>();
        boolean complete = true;                             // every file was read; if not, none was added
        int added;
    }

    /**
     * Gives each of these games (package -> label) a file unless it has one, and deletes the files of
     * uninstalled apps. seen is the last sync's: a file for an app that was never here (put back from a
     * backup, or made before its app is installed) is not this app's to delete.
     */
    Result sync(Map<String, String> games, Set<String> seen, Predicate<String> installed) {
        Result out = new Result();
        Set<String> listed = new HashSet<>();
        File[] files = dir.listFiles();
        if (files == null) {
            files = new File[0];
            out.complete = false;
        }
        for (File f : files) {
            if (!f.getName().endsWith(EXT) || f.isDirectory()) continue;   // a folder is never a game file
            String pkg = packageOf(f);
            if (pkg == null) {
                out.complete = false;
                continue;
            }
            if (pkg.isEmpty()) continue;
            if (!installed.test(pkg)) {
                if (seen.contains(pkg) && !f.delete()) {
                    out.problems.add("can't delete " + f);
                    out.seen.add(pkg);   // the next sync tries again
                }
                continue;
            }
            listed.add(pkg);
            out.seen.add(pkg);
            String name = f.getName().substring(0, f.getName().length() - EXT.length());
            // Nano skips dot files, so a name from an older version that starts
            // with a dot never showed up: give it the current one.
            if (games.containsKey(pkg) && name.startsWith(".")) {
                String renamed = free(fileName(games.get(pkg)));
                if (f.renameTo(file(renamed))) name = renamed;
            }
            out.names.put(name, pkg);
        }
        // A game missing from listed gets a new file, so add none unless every existing file was
        // read: an unreadable folder or file (storage still mounting) would otherwise duplicate
        // games. The next sync tries again.
        if (!out.complete) {
            out.seen.addAll(seen);
            return out;
        }
        for (Map.Entry<String, String> game : games.entrySet()) {
            String pkg = game.getKey();
            if (listed.contains(pkg)) continue;
            try {
                out.names.put(add(fileName(game.getValue()), pkg), pkg);
                out.seen.add(pkg);
                out.added++;
            } catch (IOException e) {
                out.problems.add("can't write a file for " + pkg + ": " + e);
            }
        }
        return out;
    }

    /**
     * The package a game file names, "" for an empty file, or null if it can't be read. Nano reads it the
     * same way (appFilePackage, NanoScrapePlan.h): the first line, without the byte order mark a Windows
     * editor puts first, and without the activity that may follow the package after a slash.
     */
    static String packageOf(File game) {
        try (BufferedReader r = new BufferedReader(
                new InputStreamReader(new FileInputStream(game), StandardCharsets.UTF_8))) {
            String line = r.readLine();
            if (line == null) return "";
            if (line.startsWith("\uFEFF")) line = line.substring(1);
            int slash = line.indexOf('/');
            return (slash < 0 ? line : line.substring(0, slash)).trim();
        } catch (IOException e) {
            return null;
        }
    }

    /** The label as a file name. Nano's androidGameToggle makes the same one. */
    static String fileName(String label) {
        String name = label.replaceAll("[\\\\/:*?\"<>|\\p{Cntrl}]", " ").replaceAll("\\s+", " ").trim();
        // Nano skips files whose names start with a dot.
        name = name.replaceFirst("^[.\\s]+", "");
        return name.isEmpty() ? "Game" : name;
    }

    /** Writes the game's file, under a name no other file has, and returns that name. */
    private String add(String label, String pkg) throws IOException {
        for (int i = 1; ; i++) {
            File f = file(numbered(label, i));
            // createNewFile() leaves alone a file Nano makes at the same moment.
            if (!f.createNewFile() && !isEmpty(f)) continue;
            try (FileOutputStream out = new FileOutputStream(f)) {
                out.write((pkg + "\n").getBytes(StandardCharsets.UTF_8));
                out.getFD().sync();   // or a power cut leaves it empty
            }
            return numbered(label, i);
        }
    }

    /** The first of "<name>", "<name> (2)", "<name> (3)" ... that no file has. */
    private String free(String name) {
        int i = 1;
        while (file(numbered(name, i)).exists() && !isEmpty(file(numbered(name, i)))) i++;
        return numbered(name, i);
    }

    private static String numbered(String name, int i) {
        return i == 1 ? name : name + " (" + i + ")";
    }

    // What a power cut left of a file whose write was not synced. Nano does not show it, so its name is free.
    private static boolean isEmpty(File f) {
        return f.isFile() && f.length() == 0;
    }

    private File file(String name) {
        return new File(dir, name + EXT);
    }
}
