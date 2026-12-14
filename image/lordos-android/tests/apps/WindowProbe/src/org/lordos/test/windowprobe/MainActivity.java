package org.lordos.test.windowprobe;

import android.app.Activity;
import android.os.Bundle;

/** TEST — not for release. The app's real (opaque) window; logs its size on every layout. */
public class MainActivity extends Activity {
    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        setContentView(new SizeView(this, "main"));
    }
}
