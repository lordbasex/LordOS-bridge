package org.lordos.test.windowprobe;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.util.Log;

/** TEST — not for release. A transparent trampoline: opens the app's real window and finishes. */
public class StartActivity extends Activity {
    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        Log.i(SizeView.TAG, "start: trampoline, opening MainActivity");
        startActivity(new Intent(this, MainActivity.class));
        finish();
    }
}
