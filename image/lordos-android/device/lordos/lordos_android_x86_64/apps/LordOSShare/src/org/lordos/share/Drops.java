package org.lordos.share;

import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;

import java.io.File;
import java.io.FileDescriptor;
import java.io.IOException;
import java.util.List;

/**
 * The drop folders on Android's side: /sdcard/LordOS/From LordOS/<drop-id>/ (= ~/Android/From LordOS/<drop-id>/ on
 * the host). Any app with storage access can write there, so everything is checked again on every use, statelessly:
 * the folder is a real folder (not a link), the manifest a regular file read with O_NOFOLLOW and parsed by
 * ShareRules.parseManifest, every named file a regular file directly in the folder (O_NOFOLLOW, canonical path).
 */
final class Drops {
    private Drops() {}

    /** A drop as its manifest lists it. */
    static final class Drop {
        final String id;
        final File dir;
        final List<ShareRules.Entry> entries;

        Drop(String id, File dir, List<ShareRules.Entry> entries) {
            this.id = id;
            this.dir = dir;
            this.entries = entries;
        }
    }

    static String canonicalBase() throws IOException {
        return new File(ShareRules.DROPS).getCanonicalPath();
    }

    /** Opens and checks a drop and every file it lists; IOException for anything wrong (refuses the share). */
    static Drop open(String id) throws IOException {
        Drop d = openManifest(id);
        for (ShareRules.Entry e : d.entries) checkFile(id, d.dir, e.name);
        return d;
    }

    /**
     * The folder and its manifest only (the provider: copies already read and removed must not make the drop's other
     * files unreadable); the caller checks the one file it serves with checkFile.
     */
    static Drop openManifest(String id) throws IOException {
        String d = ShareRules.dropDir(id);
        if (d == null) throw new IOException("bad drop id");
        File dir = new File(d);
        try {
            StructStat st = Os.lstat(d);
            if (!OsConstants.S_ISDIR(st.st_mode)) throw new IOException("drop is not a folder");
        } catch (ErrnoException e) {
            throw new IOException("drop: " + e.getMessage());
        }
        if (!dir.getCanonicalPath().equals(canonicalBase() + "/" + id)) throw new IOException("drop is not in place");
        byte[] m = readSmall(new File(dir, ShareRules.MANIFEST).getPath(), ShareRules.MANIFEST_MAX_BYTES);
        List<ShareRules.Entry> entries;
        try {
            entries = ShareRules.parseManifest(m);
        } catch (IllegalArgumentException e) {
            throw new IOException("bad manifest: " + e.getMessage());
        }
        return new Drop(id, dir, entries);
    }

    /** A listed file: a regular file directly in the drop folder, no link; its lstat. */
    static StructStat checkFile(String id, File dir, String name) throws IOException {
        if (!ShareRules.nameOk(name)) throw new IOException("bad name");
        File f = new File(dir, name);
        try {
            StructStat st = Os.lstat(f.getPath());
            if (!OsConstants.S_ISREG(st.st_mode)) throw new IOException("not a regular file");
            if (st.st_size > ShareRules.FILE_MAX) throw new IOException("file too large");
            if (!ShareRules.canonicalInDrop(canonicalBase(), id, name, f.getCanonicalPath()))
                throw new IOException("file is not in its drop");
            return st;
        } catch (ErrnoException e) {
            throw new IOException(name + ": " + e.getMessage());
        }
    }

    /** A regular file of at most max bytes, opened with O_NOFOLLOW. */
    static byte[] readSmall(String path, int max) throws IOException {
        FileDescriptor fd = null;
        try {
            fd = Os.open(path, OsConstants.O_RDONLY | OsConstants.O_NOFOLLOW | OsConstants.O_CLOEXEC
                    | OsConstants.O_NONBLOCK, 0);
            StructStat st = Os.fstat(fd);
            if (!OsConstants.S_ISREG(st.st_mode) || st.st_size > max) throw new IOException("bad manifest file");
            byte[] b = new byte[(int) st.st_size];
            int n = 0;
            while (n < b.length) {
                int r = Os.read(fd, b, n, b.length - n);
                if (r <= 0) break;
                n += r;
            }
            if (n != b.length) throw new IOException("short manifest");
            return b;
        } catch (ErrnoException e) {
            throw new IOException(path + ": " + e.getMessage());
        } finally {
            if (fd != null) {
                try {
                    Os.close(fd);
                } catch (ErrnoException ignored) {
                }
            }
        }
    }
}
