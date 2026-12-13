// TEST — not for release. Serves ShareProbe's one picture (assets/probe.png) as content://org.lordos.test.shareprobe/
// probe.png, read only, to the app a share grants it to.
package org.lordos.test.shareprobe;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.provider.OpenableColumns;

import java.io.File;
import java.io.FileNotFoundException;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;

public class ProbeProvider extends ContentProvider {
    static final String AUTHORITY = "org.lordos.test.shareprobe";
    static final String NAME = "probe.png";

    /** the bundled picture, copied once into the app's files */
    static synchronized File picture(Context c) throws IOException {
        File f = new File(c.getFilesDir(), NAME);
        if (f.length() > 0) return f;
        File tmp = new File(c.getFilesDir(), NAME + ".tmp");
        try (InputStream in = c.getAssets().open(NAME); OutputStream out = new FileOutputStream(tmp)) {
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
        }
        if (!tmp.renameTo(f)) throw new IOException("rename " + tmp);
        return f;
    }

    private static boolean ours(Uri u) {
        return u != null && AUTHORITY.equals(u.getAuthority()) && ("/" + NAME).equals(u.getPath());
    }

    @Override public boolean onCreate() { return true; }

    @Override
    public ParcelFileDescriptor openFile(Uri u, String mode) throws FileNotFoundException {
        if (!ours(u) || !"r".equals(mode)) throw new FileNotFoundException(String.valueOf(u));
        try {
            return ParcelFileDescriptor.open(picture(getContext()), ParcelFileDescriptor.MODE_READ_ONLY);
        } catch (IOException e) {
            throw new FileNotFoundException(e.toString());
        }
    }

    @Override
    public Cursor query(Uri u, String[] proj, String sel, String[] args, String order) {
        if (!ours(u)) return null;
        long size;
        try { size = picture(getContext()).length(); } catch (IOException e) { return null; }
        MatrixCursor c = new MatrixCursor(new String[] { OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE });
        c.addRow(new Object[] { NAME, size });
        return c;
    }

    @Override public String getType(Uri u) { return ours(u) ? "image/png" : null; }
    @Override public Uri insert(Uri u, ContentValues v) { throw new UnsupportedOperationException(); }
    @Override public int delete(Uri u, String s, String[] a) { throw new UnsupportedOperationException(); }
    @Override public int update(Uri u, ContentValues v, String s, String[] a) { throw new UnsupportedOperationException(); }
}
