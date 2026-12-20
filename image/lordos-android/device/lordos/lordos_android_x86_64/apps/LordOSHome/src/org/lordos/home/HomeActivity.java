package org.lordos.home;

import android.app.Activity;
import android.app.UiModeManager;
import android.content.ContentResolver;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.provider.Settings;
import android.util.Log;

/**
 * An empty HOME. In multi-window mode each Android app is its own LordOS window; this one is never shown.
 * At every start it turns Android's crash and ANR dialogs off (LordOS tells the person itself). On its first start it
 * marks the device set up (there is no setup wizard) and gives Android LordOS's look: the dark theme and LordOS's
 * accent (#0A84FF) as the Material You seed, so dialogs, permission prompts and notifications match LordOS instead of following the
 * wallpaper's colours. Applied once; a choice made afterwards is kept.
 * It also disables, once per TRIM_VERSION, the Mainline apps a desktop container does not use (they live inside
 * APEXes, so the image cannot leave them out); disabled they no longer start at boot (docs/ANDROID-IMAGE.md §4.1).
 */
public final class HomeActivity extends Activity {
    private static final String TAG = "LordOSHome";
    private static final String THEME_KEY = "theme_customization_overlay_packages";
    private static final String LOOK_DONE = "lordos_look_applied";
    private static final String TRIM_DONE = "lordos_trim_applied";
    private static final int TRIM_VERSION = 1;
    private static final String[] TRIM_PACKAGES = {
        "com.android.healthconnect.controller",
        "com.android.rkpdapp",
        "com.android.adservices.api",
        "com.android.ondevicepersonalization.services",
        "com.android.federatedcompute.services",
    };
    private static final String LORDOS_THEME = "{\"android.theme.customization.color_source\":\"preset\","
            + "\"android.theme.customization.system_palette\":\"0A84FF\","
            + "\"android.theme.customization.accent_color\":\"0A84FF\","
            + "\"android.theme.customization.theme_style\":\"TONAL_SPOT\"}";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        applyLordOSLook();
        new Thread(this::trimUnusedApps, "lordos-trim").start();
    }

    private void trimUnusedApps() {
        ContentResolver cr = getContentResolver();
        if (Settings.Secure.getInt(cr, TRIM_DONE, 0) >= TRIM_VERSION) return;
        PackageManager pm = getPackageManager();
        for (String p : TRIM_PACKAGES) {
            try {
                pm.setApplicationEnabledSetting(p, PackageManager.COMPONENT_ENABLED_STATE_DISABLED, 0);
                Log.i(TAG, "disabled " + p);
            } catch (IllegalArgumentException | SecurityException e) {
                Log.w(TAG, "could not disable " + p + ": " + e.getMessage());
            }
        }
        Settings.Secure.putInt(cr, TRIM_DONE, TRIM_VERSION);
    }

    private void applyLordOSLook() {
        try {
            ContentResolver cr = getContentResolver();
            // No setup wizard in the container: LordOS sets the device up, so Android is set up from the start
            // (notifications, heads-up and app starts behave as on a set-up device).
            if (Settings.Global.getInt(cr, Settings.Global.DEVICE_PROVISIONED, 0) == 0) {
                Settings.Global.putInt(cr, Settings.Global.DEVICE_PROVISIONED, 1);
            }
            if (Settings.Secure.getInt(cr, "user_setup_complete", 0) == 0) {
                Settings.Secure.putInt(cr, "user_setup_complete", 1);
            }
            // No crash or ANR dialogs of Android's own, at every start: they are system windows with no task of their
            // own, so the composer drew "X keeps stopping" inside another app's LordOS window and raised that app over
            // LordOS's notice (Store e2e of C-1, 2026-12-14). LordOS tells the person itself (launch_failed: a notice
            // with Retry). With the setting on, a crash closes the app as "Close app" would, and an app that stops
            // responding is closed by Android when its dialog would have appeared (AppErrors: no dialog, kill).
            if (Settings.Global.getInt(cr, Settings.Global.HIDE_ERROR_DIALOGS, 0) != 1) {
                Settings.Global.putInt(cr, Settings.Global.HIDE_ERROR_DIALOGS, 1);
            }
            // LordOS's look, once: SystemUI writes its own default (colours from the wallpaper) before HOME runs,
            // so "unset" cannot be the test. A choice made afterwards is kept.
            if (Settings.Secure.getInt(cr, LOOK_DONE, 0) == 0) {
                Settings.Secure.putString(cr, THEME_KEY, LORDOS_THEME);
                UiModeManager ui = getSystemService(UiModeManager.class);
                if (ui != null) ui.setNightMode(UiModeManager.MODE_NIGHT_YES);
                Settings.Secure.putInt(cr, LOOK_DONE, 1);
            }
        } catch (RuntimeException e) {
            Log.w(TAG, "could not apply LordOS's set-up state or theme", e);
        }
    }

    @Override
    public void onBackPressed() {
        // HOME has nowhere to go back to.
    }
}
