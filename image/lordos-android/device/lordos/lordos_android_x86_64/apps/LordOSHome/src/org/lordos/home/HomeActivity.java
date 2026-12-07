package org.lordos.home;

import android.app.Activity;
import android.app.UiModeManager;
import android.content.ContentResolver;
import android.os.Bundle;
import android.provider.Settings;
import android.util.Log;

/**
 * An empty HOME. In multi-window mode each Android app is its own LordOS window; this one is never shown.
 * On its first start it marks the device set up (there is no setup wizard) and gives Android LordOS's look: the dark theme and LordOS's accent (#0A84FF) as the
 * Material You seed, so dialogs, permission prompts and notifications match LordOS instead of following the
 * wallpaper's colours. A choice already saved is never overwritten.
 */
public final class HomeActivity extends Activity {
    private static final String TAG = "LordOSHome";
    private static final String THEME_KEY = "theme_customization_overlay_packages";
    private static final String LORDOS_THEME = "{\"android.theme.customization.color_source\":\"preset\","
            + "\"android.theme.customization.system_palette\":\"0A84FF\","
            + "\"android.theme.customization.accent_color\":\"0A84FF\","
            + "\"android.theme.customization.theme_style\":\"TONAL_SPOT\"}";

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        applyLordOSLook();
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
            if (Settings.Secure.getString(cr, THEME_KEY) == null) {
                Settings.Secure.putString(cr, THEME_KEY, LORDOS_THEME);
            }
            UiModeManager ui = getSystemService(UiModeManager.class);
            if (ui != null && ui.getNightMode() != UiModeManager.MODE_NIGHT_YES
                    && Settings.Secure.getInt(cr, "lordos_look_applied", 0) == 0) {
                ui.setNightMode(UiModeManager.MODE_NIGHT_YES);
            }
            Settings.Secure.putInt(cr, "lordos_look_applied", 1);
        } catch (RuntimeException e) {
            Log.w(TAG, "could not apply LordOS's theme", e);
        }
    }

    @Override
    public void onBackPressed() {
        // HOME has nowhere to go back to.
    }
}
