package org.lordos.test.windowprobe;

import android.app.Activity;
import android.os.Bundle;

/** TEST — not for release. Not resizable and portrait only (manifest); logs its size on every layout. */
public class FixedActivity extends Activity {
    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        setContentView(new SizeView(this, "fixed"));
    }
}
