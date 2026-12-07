package org.lordos.home;

import android.app.Activity;
import android.os.Bundle;

/** An empty HOME. In multi-window mode each Android app is its own LordOS window; this one is never shown. */
public final class HomeActivity extends Activity {
    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
    }

    @Override
    public void onBackPressed() {
        // HOME has nowhere to go back to.
    }
}
