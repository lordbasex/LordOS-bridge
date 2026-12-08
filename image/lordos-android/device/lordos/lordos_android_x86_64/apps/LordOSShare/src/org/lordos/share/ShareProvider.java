package org.lordos.share;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.ParcelFileDescriptor;
import android.os.ProxyFileDescriptorCallback;
import android.os.storage.StorageManager;
import android.provider.OpenableColumns;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;
import android.util.Log;

import java.io.File;
import java.io.FileDescriptor;
import java.io.FileNotFoundException;
import java.io.IOException;

/**
 * content://org.lordos.share/<drop-id>/<name>: the files of one drop, read-only. Not exported, grantUriPermissions:
 * only the package ShareReceiver named in its intent gets a (read) grant, for exactly the URIs it was sent.
 *
 * Every call checks again, statelessly: the path is exactly a drop id and a name (ShareRules.parseUriPath), the drop's
 * manifest still lists that name, and the file is a regular file directly in its drop folder (O_NOFOLLOW, canonical
 * path, same inode as the one opened). Nothing is ever served by a path the caller made up.
 *
 * Once the receiving app has read a copy to its end and closed it, the copy is removed, so lord-server sees the drop
 * emptied and removes the folder (§9 "Clean-up"). The app gets a seekable proxy fd (StorageManager
 * .openProxyFileDescriptor) so every read is seen (Copy); an app that only peeks (a preview, then a later full read)
 * keeps it, and where no proxy fd can be made the plain file is served and lord-server's 24 h clean-up removes it.
 */
public final class ShareProvider extends ContentProvider {
    private static final String[] COLUMNS = { OpenableColumns.DISPLAY_NAME, OpenableColumns.SIZE };
    private static Handler sHandler;

    @Override
    public boolean onCreate() {
        return true;
    }

    private static synchronized Handler handler() {
        if (sHandler == null) {
            HandlerThread t = new HandlerThread("LordOSShareClose");
            t.start();
            sHandler = new Handler(t.getLooper());
        }
        return sHandler;
    }

    /** {drop, name, mime} for a URI, re-checked against the drop's manifest; FileNotFoundException otherwise. */
    private static String[] resolve(Uri uri) throws FileNotFoundException {
        if (uri == null || !"content".equals(uri.getScheme()) || !ShareRules.AUTHORITY.equals(uri.getAuthority()))
            throw new FileNotFoundException("not ours");
        String[] p = ShareRules.parseUriPath(uri.getPathSegments());
        if (p == null) throw new FileNotFoundException("bad path");
        try {
            Drops.Drop d = Drops.openManifest(p[0]);
            ShareRules.Entry e = ShareRules.find(d.entries, p[1]);
            if (e == null) throw new FileNotFoundException("not in the drop");
            return new String[] { p[0], p[1], e.mime };
        } catch (IOException e) {
            throw new FileNotFoundException(e.getMessage());
        }
    }

    @Override
    public String getType(Uri uri) {
        try {
            return resolve(uri)[2];
        } catch (FileNotFoundException e) {
            return null;
        }
    }

    @Override
    public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
        String[] r;
        StructStat st;
        try {
            r = resolve(uri);
            st = Drops.checkFile(r[0], new File(ShareRules.dropDir(r[0])), r[1]);
        } catch (IOException e) {
            return new MatrixCursor(COLUMNS, 0);
        }
        String[] cols = projection == null ? COLUMNS : projection;
        MatrixCursor c = new MatrixCursor(cols, 1);
        Object[] row = new Object[cols.length];
        for (int i = 0; i < cols.length; i++) {
            if (OpenableColumns.DISPLAY_NAME.equals(cols[i])) row[i] = r[1];
            else if (OpenableColumns.SIZE.equals(cols[i])) row[i] = st.st_size;
        }
        c.addRow(row);
        return c;
    }

    @Override
    public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
        if (!"r".equals(mode)) throw new SecurityException("read-only");
        String[] r = resolve(uri);
        final File f = new File(ShareRules.dropDir(r[0]), r[1]);
        FileDescriptor fd = null;
        try {
            StructStat listed = Drops.checkFile(r[0], f.getParentFile(), r[1]);
            fd = Os.open(f.getPath(), OsConstants.O_RDONLY | OsConstants.O_NOFOLLOW | OsConstants.O_CLOEXEC
                    | OsConstants.O_NONBLOCK, 0);
            StructStat st = Os.fstat(fd);
            if (!OsConstants.S_ISREG(st.st_mode) || st.st_dev != listed.st_dev || st.st_ino != listed.st_ino)
                throw new FileNotFoundException("changed while opened");
            try {
                /* a seekable proxy fd whose reads come through Copy: it sees what was read and when it is closed */
                StorageManager sm = getContext().getSystemService(StorageManager.class);
                ParcelFileDescriptor pfd = sm.openProxyFileDescriptor(ParcelFileDescriptor.MODE_READ_ONLY,
                        new Copy(f, fd, st), handler());
                fd = null;                              /* Copy owns it now */
                return pfd;
            } catch (IOException | RuntimeException e) {
                /* no proxy (appfuse) here: the plain file, and lord-server's 24 h clean-up removes the copy */
                Log.w(ShareReceiver.TAG, "no proxy fd: " + e.getMessage());
                return ParcelFileDescriptor.dup(fd);
            }
        } catch (ErrnoException | IOException e) {
            throw new FileNotFoundException(e.getMessage());
        } finally {
            closeQuietly(fd);
        }
    }

    private static void closeQuietly(FileDescriptor fd) {
        if (fd == null) return;
        try {
            Os.close(fd);
        } catch (ErrnoException ignored) {
        }
    }

    /**
     * Serves one opened copy and removes it once the app read it to its end and closed it: every byte counted, the
     * last one read at least once. Apps read through pread (Android's own InputStream does), so the file offset says
     * nothing; the proxy sees each read.
     */
    private static final class Copy extends ProxyFileDescriptorCallback {
        private final File mFile;
        private final FileDescriptor mFd;
        private final StructStat mSt;
        private long mServed;
        private boolean mEnd;

        Copy(File f, FileDescriptor fd, StructStat st) {
            mFile = f;
            mFd = fd;
            mSt = st;
        }

        @Override
        public long onGetSize() {
            return mSt.st_size;
        }

        @Override
        public int onRead(long offset, int size, byte[] data) throws ErrnoException {
            int n = 0;
            while (n < size) {
                int r;
                try {
                    r = Os.pread(mFd, data, n, size - n, offset + n);
                } catch (java.io.InterruptedIOException e) {
                    throw new ErrnoException("pread", OsConstants.EINTR);
                }
                if (r <= 0) break;
                n += r;
            }
            mServed += n;
            if (offset + n >= mSt.st_size) mEnd = true;
            return n;
        }

        @Override
        public void onRelease() {
            closeQuietly(mFd);
            if (!ShareRules.readToEnd(mSt.st_size, mServed, mEnd)) return;
            try {
                StructStat now = Os.lstat(mFile.getPath());
                if (OsConstants.S_ISREG(now.st_mode) && now.st_dev == mSt.st_dev && now.st_ino == mSt.st_ino) {
                    Os.remove(mFile.getPath());
                    Log.i(ShareReceiver.TAG, "a shared copy was read and removed");
                }
            } catch (ErrnoException e) {
                Log.w(ShareReceiver.TAG, "clean-up: " + e.getMessage());
            }
        }
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException("read-only");
    }

    @Override
    public int delete(Uri uri, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException("read-only");
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
        throw new UnsupportedOperationException("read-only");
    }
}
