package org.thimsy.androidgames;

import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.Drawable;
import android.os.storage.StorageManager;
import android.util.Log;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileReader;
import java.io.IOException;
import java.util.Collections;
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
 * hand, which is kept, with its icon, while the app is installed (GameFiles).
 */
final class Games {
    static final String TAG = "AndroidGames";
    static final File ROMS = new File("/storage/emulated/0/ROMs/androidgames");
    // Where older versions saved the icons, as the games' art. Only this folder is ever cleared of them.
    static final File OLD_MEDIA = new File("/storage/emulated/0/ES-DE/downloaded_media/androidgames");
    // The apps first-boot setup installs (emulators and tools), which are not games here.
    static final File EXCLUDE = new File("/system/etc/gammaos/android-games-exclude.txt");

    private Games() {}

    /** Syncs. Whatever another app's package or icon throws is logged: uncaught, it is a crash dialog over a game. */
    static synchronized void sync(Context context) {
        try {
            syncFiles(context);
        } catch (RuntimeException e) {
            Log.e(TAG, "sync failed", e);
        }
    }

    private static void syncFiles(Context context) {
        PackageManager pm = context.getPackageManager();
        Set<String> exclude = readExclude();
        exclude.add(context.getPackageName());

        Map<String, String> games = new HashMap<>();   // package -> label
        for (ApplicationInfo app : pm.getInstalledApplications(0)) {
            boolean game = app.category == ApplicationInfo.CATEGORY_GAME
                    || (app.flags & ApplicationInfo.FLAG_IS_GAME) != 0;
            if (!game || exclude.contains(app.packageName) || !hasLauncher(pm, app.packageName)) {
                continue;
            }
            games.put(app.packageName, pm.getApplicationLabel(app).toString());
        }

        if (!ROMS.isDirectory() && !ROMS.mkdirs()) {
            Log.w(TAG, "can't create " + ROMS);
            return;
        }
        SharedPreferences state = context.getSharedPreferences("games", Context.MODE_PRIVATE);
        Set<String> seen = state.getStringSet("seen", Collections.emptySet());
        GameFiles.Result done = new GameFiles(ROMS).sync(games, seen, pkg -> isInstalled(pm, pkg));
        if (!done.seen.equals(seen)) state.edit().putStringSet("seen", done.seen).commit();
        for (String problem : done.problems) Log.w(TAG, problem);
        if (done.complete) {
            Log.i(TAG, games.size() + " games, " + done.added + " added");
        } else {
            Log.w(TAG, "can't read every file in " + ROMS + "; adding no games until the next sync");
        }
        saveIcons(context, done.names, done.complete);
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
        try {
            context.startActivity(intent);
        } catch (RuntimeException e) {
            Log.w(TAG, "can't start " + pkg, e);   // its activity went meanwhile, or is not for other apps
        }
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
            return isOnAbsentStorage(pm, pkg);
        }
    }

    /** An app moved to a card or drive used as internal storage, which is out or not mounted yet. */
    private static boolean isOnAbsentStorage(PackageManager pm, String pkg) {
        try {
            ApplicationInfo app = pm.getApplicationInfo(pkg, PackageManager.MATCH_UNINSTALLED_PACKAGES);
            return (app.flags & ApplicationInfo.FLAG_INSTALLED) != 0
                    && !StorageManager.UUID_DEFAULT.equals(app.storageUuid);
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

    /** The game's icon at 512px as a PNG, or null. */
    private static byte[] iconPng(PackageManager pm, String pkg) {
        int size = 512;
        Bitmap bitmap = Bitmap.createBitmap(size, size, Bitmap.Config.ARGB_8888);
        try {
            Drawable icon = pm.getApplicationIcon(pkg);
            icon.setBounds(0, 0, size, size);
            icon.draw(new Canvas(bitmap));
        } catch (PackageManager.NameNotFoundException | RuntimeException | OutOfMemoryError e) {
            Log.w(TAG, "no icon for " + pkg, e);
            bitmap.recycle();
            return null;
        }
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        boolean ok = bitmap.compress(Bitmap.CompressFormat.PNG, 100, out);
        bitmap.recycle();
        return ok ? out.toByteArray() : null;
    }
}
