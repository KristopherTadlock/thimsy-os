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
 * "<game name>.app" file per game, holding its package name, and the game's app
 * icon in this app's own files (Icons), which Nano shows for a game that has no
 * picture. A game's file keeps its name once made, since Nano keys favourites,
 * recents and collections by it. Nano also writes a file for an app added by
 * hand, which is kept, with its icon, while the app is installed and has a
 * launcher activity.
 */
final class Games {
    static final String TAG = "AndroidGames";
    static final File ROMS = new File("/storage/emulated/0/ROMs/androidgames");
    // Where older versions saved the icons, as the games' art. Only this folder is ever cleared of them.
    static final File OLD_MEDIA = new File("/storage/emulated/0/ES-DE/downloaded_media/androidgames");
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
        Map<String, String> names = new HashMap<>();   // the game files' names without .app -> package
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
                    f.delete();
                    continue;
                }
                String label = games.get(pkg);
                if (label == null && !hasLauncher(pm, pkg)) {
                    f.delete();   // an earlier version listed it, but Nano cannot start it
                    continue;
                }
                listed.add(pkg);
                String name = baseName(f);
                // Nano skips dot files, so a name from an older version that starts
                // with a dot never showed up: give it the current one.
                if (label != null && name.startsWith(".")) {
                    String renamed = unique(label);
                    if (f.renameTo(new File(ROMS, renamed + EXT))) name = renamed;
                }
                names.put(name, pkg);
            }
        }
        if (!complete) {
            saveIcons(context, names, false);
            Log.w(TAG, "can't read every file in " + ROMS + "; adding no games until the next sync");
            return;
        }
        int added = 0;
        for (Map.Entry<String, String> g : games.entrySet()) {
            if (listed.contains(g.getKey())) continue;
            String name = unique(g.getValue());
            if (write(new File(ROMS, name + EXT), g.getKey())) {
                names.put(name, g.getKey());
                added++;
            }
        }
        Log.i(TAG, games.size() + " games, " + added + " added");
        saveIcons(context, names, true);
    }

    /**
     * Saves the icons of these games (the game files' names without .app, and their packages) that are
     * not there yet or are from before an update. all: they are every game there is, so any other icon
     * goes, and once each has its icon here, the ones older versions saved as art go too.
     */
    private static void saveIcons(Context context, Map<String, String> names, boolean all) {
        File folder = context.getExternalFilesDir("icons");
        if (folder == null) {
            Log.w(TAG, "no folder for the icons");
            return;
        }
        PackageManager pm = context.getPackageManager();
        Icons icons = new Icons(folder);
        if (all) icons.sweep(names.keySet());   // first: storage takes two spellings of a name for one
        boolean saved = true;
        for (Map.Entry<String, String> game : names.entrySet()) {
            String pkg = game.getValue();
            try {
                long updated = pm.getPackageInfo(pkg, 0).lastUpdateTime;
                if (!icons.update(game.getKey(), updated, () -> iconPng(pm, pkg))) {
                    Log.w(TAG, "can't write " + icons.file(game.getKey()));
                    saved = false;
                }
            } catch (PackageManager.NameNotFoundException e) {
                // Uninstalled meanwhile: the sync its removal starts deletes the icon.
            }
        }
        SharedPreferences state = context.getSharedPreferences("art", Context.MODE_PRIVATE);
        if (all && saved && !state.getBoolean("old_icons_removed", false) && Icons.removeOld(OLD_MEDIA)) {
            state.edit().putBoolean("old_icons_removed", true).apply();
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

    /** The game's icon at 512px as a PNG, or null. */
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

    private static String baseName(File game) {
        return game.getName().substring(0, game.getName().length() - EXT.length());
    }
}
