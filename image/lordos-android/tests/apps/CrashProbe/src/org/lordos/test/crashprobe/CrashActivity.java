/* TEST — not for release. Shows a window, then the process dies 300 ms after the first frame (an uncaught exception
 * on the main thread), so the launcher sees an app that closed as it opened. */
package org.lordos.test.crashprobe;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.widget.TextView;

public class CrashActivity extends Activity {
    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        TextView t = new TextView(this);
        t.setText("CrashProbe");
        setContentView(t);
    }

    @Override
    protected void onResume() {
        super.onResume();
        new Handler(Looper.getMainLooper()).postDelayed(() -> {
            Log.i("CrashProbe", "crashing on purpose");
            throw new IllegalStateException("CrashProbe: closing as it opens, on purpose");
        }, 300);
    }
}
