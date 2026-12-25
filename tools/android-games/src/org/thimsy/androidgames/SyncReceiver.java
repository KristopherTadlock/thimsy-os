package org.thimsy.androidgames;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/**
 * Re-lists the games after boot, whenever an app is installed or removed, when a card or drive comes
 * in, which may be the one the games' art is on (Art), and when Nano asks: a game was added there, or
 * its ES-DE or media folder changed (syncAndroidGames, nano/platform/seams/Apps.h).
 */
public class SyncReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        // The internal storage is mounted before the boot broadcast, which lists the games.
        if (Intent.ACTION_MEDIA_MOUNTED.equals(intent.getAction()) && intent.getData() != null
                && "/storage/emulated/0".equals(intent.getData().getPath())) {
            return;
        }
        PendingResult result = goAsync();
        Context app = context.getApplicationContext();
        new Thread(() -> {
            try {
                Games.sync(app);
            } finally {
                result.finish();
            }
        }).start();
    }
}
