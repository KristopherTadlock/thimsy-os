package org.thimsy.androidgames;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.util.Log;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/**
 * Keeps /sdcard/ROMs/androidgames in step with the installed games: one
 * "<game name>.app" file per game, holding its package name, and its icon as
 * the art of a game without any, in an ES-DE media folder Nano reads. A game's
 * file keeps its name once made, since Nano keys favourites, recents and
 * collections by it. Nano also writes a file for an app added by hand, which
 * is kept, with its icon, while the app is installed and has a launcher
 * activity. Art the user put there (scraped covers) is left alone (Art).
 */
final class Games {
    static final String TAG = "AndroidGames";
    static final File ROMS = new File("/storage/emulated/0/ROMs/androidgames");
    static final String EXT = ".app";
    // The apps first-boot setup installs (emulators and tools), which are not games here.
    static final File EXCLUDE = new File("/system/etc/gammaos/android-games-exclude.txt");

    private Games() {}

    /** The package a game file names, "" for an empty file, or null if it can't be read. */
    static String packageOf(File game) {
        try (BufferedReader r = new BufferedReader(new FileReader(game))) {
            String line = r.readLine();
            return line == null ? "" : line.trim();
        } catch (IOException e) {
            return null;
        }
    }

    static synchronized void sync(Context context) {
        PackageManager pm = context.getPackageManager();
        Art art = new Art(property("persist.gammaos.nano.esde.dir"), property("persist.gammaos.nano.esde.mediadir"));
        Log.i(TAG, "art in " + art.media + (art.ready() ? "" : ", which is not there: no icons until it is"));
        // Marking the first test build's art; retried on the next sync until every file is done.
        SharedPreferences state = context.getSharedPreferences("art", Context.MODE_PRIVATE);
        if (!state.getBoolean("marked_v1", false) && adoptArt(pm, art)) {
            state.edit().putBoolean("marked_v1", true).apply();
        }
        Set<String> exclude = readExclude();
        exclude.add(context.getPackageName());

        Map<String, String> games = new HashMap<>();   // package -> file name
        for (ApplicationInfo app : pm.getInstalledApplications(0)) {
            boolean game = app.category == ApplicationInfo.CATEGORY_GAME
                    || (app.flags & ApplicationInfo.FLAG_IS_GAME) != 0;
            if (!game || exclude.contains(app.packageName) || !hasLauncher(pm, app.packageName)) {
                continue;
            }
            games.put(app.packageName, fileName(pm.getApplicationLabel(app).toString()));
        }

        if (!ROMS.isDirectory() && !ROMS.mkdirs()) {
            Log.w(TAG, "can't create " + ROMS);
            return;
        }
        // A game missing from listed gets a new file, so add none unless every existing file was
        // read: an unreadable folder or file (storage still mounting) would otherwise duplicate
        // games. The next sync tries again.
        Set<String> listed = new HashSet<>();
        boolean complete = true;
        File[] files = ROMS.listFiles();
        if (files == null) {
            complete = false;
        } else {
            for (File f : files) {
                if (!f.getName().endsWith(EXT) || f.isDirectory()) continue;   // a folder is never a game file
                String pkg = packageOf(f);
                if (pkg == null) { complete = false; continue; }
                if (pkg.isEmpty()) continue;
                if (!isInstalled(pm, pkg)) {
                    delete(art, f);
                    continue;
                }
                String label = games.get(pkg);
                if (label == null && !hasLauncher(pm, pkg)) {
                    delete(art, f);   // an earlier version listed it, but Nano cannot start it
                    continue;
                }
                listed.add(pkg);
                String name = baseName(f);
                // Nano skips dot files, so a name from an older version that starts
                // with a dot never showed up: give it the current one.
                if (label != null && name.startsWith(".")) {
                    String renamed = unique(label);
                    if (f.renameTo(new File(ROMS, renamed + EXT))) {
                        art.delete(name);
                        name = renamed;
                    }
                }
                writeArt(pm, art, pkg, name);   // also for an app added by hand in Nano
            }
        }
        if (!complete) {
            Log.w(TAG, "can't read every file in " + ROMS + "; adding no games until the next sync");
            return;
        }
        int added = 0;
        for (Map.Entry<String, String> g : games.entrySet()) {
            if (listed.contains(g.getKey())) continue;
            String name = unique(g.getValue());
            if (write(new File(ROMS, name + EXT), g.getKey())) {
                writeArt(pm, art, g.getKey(), name);
                added++;
            }
        }
        int swept = sweepArt(art);
        Log.i(TAG, games.size() + " games, " + added + " added, " + swept + " old icons deleted");
    }

    /** Deletes the icons of games that have no file any more (Art.sweep). Only once every file was read. */
    private static int sweepArt(Art art) {
        File[] files = ROMS.listFiles();
        if (files == null) return 0;
        Set<String> names = new HashSet<>();
        for (File f : files) {
            if (f.getName().endsWith(EXT)) names.add(baseName(f));
        }
        return art.sweep(names);
    }

    /** A system property, "" when it is not set. Apps may read persist.gammaos.* (sepolicy: appdomain). */
    private static String property(String key) {
        try {
            return (String) Class.forName("android.os.SystemProperties")
                    .getMethod("get", String.class, String.class).invoke(null, key, "");
        } catch (ReflectiveOperationException e) {
            Log.w(TAG, "can't read " + key, e);
            return "";
        }
    }

    static void launch(Context context, String pkg) {
        Intent intent = context.getPackageManager().getLaunchIntentForPackage(pkg);
        if (intent == null) {
            Log.w(TAG, "no launcher activity in " + pkg);
            return;
        }
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        context.startActivity(intent);
    }

    /**
     * The game has a launcher activity, which is what Nano starts. An app whose
     * only entry is CATEGORY_INFO (which getLaunchIntentForPackage also accepts)
     * is not listed, since Nano could not start it.
     */
    private static boolean hasLauncher(PackageManager pm, String pkg) {
        Intent main = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setPackage(pkg);
        return !pm.queryIntentActivities(main, 0).isEmpty();
    }

    private static boolean isInstalled(PackageManager pm, String pkg) {
        try {
            pm.getApplicationInfo(pkg, 0);
            return true;
        } catch (PackageManager.NameNotFoundException e) {
            return false;
        }
    }

    private static Set<String> readExclude() {
        Set<String> out = new HashSet<>();
        try (BufferedReader r = new BufferedReader(new FileReader(EXCLUDE))) {
            for (String line; (line = r.readLine()) != null; ) {
                line = line.trim();
                if (!line.isEmpty() && !line.startsWith("#")) out.add(line);
            }
        } catch (IOException e) {
            Log.w(TAG, "can't read " + EXCLUDE);
        }
        return out;
    }

    private static String fileName(String label) {
        String name = label.replaceAll("[\\\\/:*?\"<>|\\p{Cntrl}]", " ").replaceAll("\\s+", " ").trim();
        // Nano skips files whose names start with a dot.
        name = name.replaceFirst("^[.\\s]+", "");
        return name.isEmpty() ? "Game" : name;
    }

    private static String unique(String name) {
        String candidate = name;
        for (int i = 2; new File(ROMS, candidate + EXT).exists(); i++) {
            candidate = name + " (" + i + ")";
        }
        return candidate;
    }

    private static boolean write(File f, String text) {
        try (FileOutputStream out = new FileOutputStream(f)) {
            out.write((text + "\n").getBytes(StandardCharsets.UTF_8));
            return true;
        } catch (IOException e) {
            Log.w(TAG, "can't write " + f, e);
            return false;
        }
    }

    /** Gives the game its icon as its art where it has none (Art.update). */
    private static void writeArt(PackageManager pm, Art art, String pkg, String name) {
        long updated;
        try {
            updated = pm.getPackageInfo(pkg, 0).lastUpdateTime;
        } catch (PackageManager.NameNotFoundException e) {
            return;
        }
        if (!art.update(name, updated, () -> iconPng(pm, pkg))) {
            Log.w(TAG, "can't write the icon of " + name + " in " + art.media);
        }
    }

    /** The game's icon at 512px as a PNG, the way the first test build wrote it. */
    private static byte[] iconPng(PackageManager pm, String pkg) {
        Drawable icon;
        try {
            icon = pm.getApplicationIcon(pkg);
        } catch (PackageManager.NameNotFoundException e) {
            return null;
        }
        int size = 512;
        Bitmap bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        icon.setBounds(0, 0, size, size);
        icon.draw(new Canvas(bitmap));
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        boolean ok = bitmap.compress(Bitmap.CompressFormat.PNG, 100, out);
        bitmap.recycle();
        return ok ? out.toByteArray() : null;
    }

    /** Marks the first test build's art (Art.adopt). False if not all of it was looked at or marked. */
    private static boolean adoptArt(PackageManager pm, Art art) {
        if (!art.ready()) return false;    // its card is out: try again
        File[] files = ROMS.listFiles();
        if (files == null) return false;   // not readable yet (storage not mounted): try again
        boolean done = true;
        for (File f : files) {
            if (!f.getName().endsWith(EXT)) continue;
            String pkg = packageOf(f);
            if (pkg == null || pkg.isEmpty()) {
                if (!f.canRead()) done = false;   // try again; an empty file names no game
                continue;
            }
            byte[] png = iconPng(pm, pkg);
            if (png == null) continue;   // not installed: nothing to compare against
            if (!art.adopt(baseName(f), png)) {
                Log.w(TAG, "can't read or mark the art of " + f.getName());
                done = false;
            }
        }
        return done;
    }

    private static String baseName(File game) {
        return game.getName().substring(0, game.getName().length() - EXT.length());
    }

    private static void delete(Art art, File game) {
        game.delete();
        art.delete(baseName(game));
    }
}
