package org.lordos.iconexport;

import android.app.Application;
import android.util.Log;

/** The persistent process: starts the exporter once, nothing else. */
public final class ExportApp extends Application {
    @Override
    public void onCreate() {
        super.onCreate();
        try {
            new Exporter(this).start();
        } catch (Throwable t) {
            // never take the persistent process down in a loop; the next start tries again
            Log.e(Exporter.TAG, "cannot start the icon export", t);
        }
    }
}
