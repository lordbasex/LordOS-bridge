package org.lordos.test.windowprobe;

import android.content.Context;
import android.graphics.Color;
import android.util.Log;
import android.widget.TextView;

/** TEST — not for release. Shows and logs the window's size: "size <which> <w>x<h>". */
class SizeView extends TextView {
    static final String TAG = "WindowProbe";
    private final String which;

    SizeView(Context c, String which) {
        super(c);
        this.which = which;
        setBackgroundColor(Color.rgb(32, 96, 160));
        setTextColor(Color.WHITE);
        setTextSize(24);
    }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) {
        super.onSizeChanged(w, h, ow, oh);
        String s = "size " + which + " " + w + "x" + h;
        setText(s);
        Log.i(TAG, s);
    }
}
