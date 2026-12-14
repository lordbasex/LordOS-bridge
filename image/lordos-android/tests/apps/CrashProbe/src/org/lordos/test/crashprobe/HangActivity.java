/* TEST — not for release. Shows a window, then blocks its main thread for 30 s from 1 s after the first frame: input sent
 * to it then gets no answer and Android declares it not responding (ANR). */
package org.lordos.test.crashprobe;

import android.app.Activity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.util.Log;
import android.widget.TextView;

public class HangActivity extends Activity {
    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        TextView t = new TextView(this);
        t.setText("CrashProbe hang");
        setContentView(t);
    }

    @Override
    protected void onResume() {
        super.onResume();
        new Handler(Looper.getMainLooper()).postDelayed(() -> {
            Log.i("CrashProbe", "hanging on purpose");
            SystemClock.sleep(30000);
            Log.i("CrashProbe", "hang over");
        }, 1000);
    }
}
