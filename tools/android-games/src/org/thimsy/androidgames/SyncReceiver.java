package org.thimsy.androidgames;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;

/** Re-lists the games after boot and whenever an app is installed, updated or removed. */
public class SyncReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        // An update is announced as removed, added and replaced: the last one is enough.
        if (intent.getBooleanExtra(Intent.EXTRA_REPLACING, false)
                && !Intent.ACTION_PACKAGE_REPLACED.equals(intent.getAction())) {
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
