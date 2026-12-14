package org.lordos.share.target;

import android.app.Activity;
import android.content.ClipData;
import android.content.ContentResolver;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;

import org.lordos.share.OutboxIndex;
import org.lordos.share.ShareRules;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

/**
 * The share target "LordOS" (docs/proto/android-share-dnd.md §9 "Received", hook S5): Share → LordOS in any Android
 * app. Copies what it is given into its own private outbox (files/outbox in this app's data folder; nothing else in
 * Android can read it), from where lord-droid's supervisor moves the files into ~/Android/Received/ on the host as the
 * person (android/launcher/received.c), cleaning their names, never overwriting.
 *
 * This is a separate package (org.lordos.share.target) with no permission at all, on purpose: what it reads is only
 * what the sending app could grant it. LordOSShare itself holds all-files access to /sdcard to serve and remove the
 * drops; a share target in that uid would read files for any app that names them (a confused deputy).
 *
 * Only content:// streams (never file://), never LordOSShare's own URIs; at most 20 files, 2 GiB each, 4 GiB in all,
 * counted while copying. A batch is filled as ".tmp-<id>" and renamed to <id> when complete, so the host never takes
 * half a batch.
 */
public final class ReceiveActivity extends Activity {
    private static final String TAG = "LordOSShareTarget";
    private static final long STALE_MS = 60L * 60 * 1000;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        final Intent in = getIntent();
        final List<Uri> uris = streams(in);
        if (uris.isEmpty()) {
            /* Share -> LordOS of text only (a link, a note): one .txt file in ~/Android/Received, by the same outbox
             * and the same notice as files (LordOS QA 2026-12-13, N-7) */
            final byte[] text = in != null && Intent.ACTION_SEND.equals(in.getAction())
                    ? ShareRules.textBytes(in.getCharSequenceExtra(Intent.EXTRA_TEXT)) : null;
            if (text == null) {
                finish();
                return;
            }
            final String name = ShareRules.textFileName(in.getStringExtra(Intent.EXTRA_SUBJECT));
            new Thread(() -> {
                try {
                    receiveText(text, name);
                } catch (Throwable t) {
                    Log.w(TAG, "receive failed: " + t);
                }
                runOnUiThread(this::finish);
            }, TAG).start();
            return;
        }
        /* the activity stays (invisible) until the copy is done: the read grants live as long as it does */
        new Thread(() -> {
            try {
                receive(uris);
            } catch (Throwable t) {
                Log.w(TAG, "receive failed: " + t);
            }
            runOnUiThread(this::finish);
        }, TAG).start();
    }

    private static List<Uri> streams(Intent in) {
        Set<Uri> out = new LinkedHashSet<>();
        if (in == null) return new ArrayList<>();
        String a = in.getAction();
        if (Intent.ACTION_SEND.equals(a)) {
            Uri u = in.getParcelableExtra(Intent.EXTRA_STREAM, Uri.class);
            if (u != null) out.add(u);
        } else if (Intent.ACTION_SEND_MULTIPLE.equals(a)) {
            ArrayList<Uri> l = in.getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri.class);
            if (l != null) out.addAll(l);
        } else {
            return new ArrayList<>();
        }
        ClipData c = in.getClipData();
        for (int i = 0; c != null && i < c.getItemCount(); i++) if (c.getItemAt(i).getUri() != null) out.add(c.getItemAt(i).getUri());
        List<Uri> ok = new ArrayList<>();
        for (Uri u : out) {
            if (ok.size() >= ShareRules.FILES_MAX) break;
            if (u != null && ShareRules.streamOk(u.getScheme(), u.getAuthority())) ok.add(u);
        }
        return ok;
    }

    private void receive(List<Uri> uris) throws IOException {
        File outbox = new File(getFilesDir(), "outbox");
        if (!outbox.isDirectory() && !outbox.mkdirs()) throw new IOException("no outbox");
        removeStale(outbox);
        String id = OutboxIndex.newId(new SecureRandom());
        File tmp = new File(outbox, ".tmp-" + id);
        if (!tmp.mkdir()) throw new IOException("no batch folder");
        ContentResolver cr = getContentResolver();
        List<String> names = new ArrayList<>();
        long total = 0;
        byte[] buf = new byte[1 << 20];
        for (Uri u : uris) {
            File dst = new File(tmp, Integer.toString(names.size()));
            long n = 0;
            boolean ok = false;
            try (InputStream is = cr.openInputStream(u); FileOutputStream os = new FileOutputStream(dst)) {
                if (is == null) throw new IOException("no stream");
                int r;
                while ((r = is.read(buf)) > 0) {
                    n += r;
                    if (n > ShareRules.FILE_MAX || total + n > ShareRules.TOTAL_MAX) throw new IOException("too large");
                    os.write(buf, 0, r);
                }
                ok = true;
            } catch (IOException | SecurityException | IllegalArgumentException e) {
                Log.w(TAG, "a stream was refused: " + e.getMessage());
            }
            if (!ok) {
                dst.delete();
                continue;
            }
            total += n;
            names.add(displayName(cr, u));
        }
        if (names.isEmpty()) {
            removeTree(tmp);
            return;
        }
        File idx = new File(tmp, OutboxIndex.INDEX);
        try (FileOutputStream os = new FileOutputStream(idx)) {
            os.write(OutboxIndex.render(names).getBytes(StandardCharsets.UTF_8));
            os.getFD().sync();
        }
        try {
            Os.rename(tmp.getPath(), new File(outbox, id).getPath());
        } catch (ErrnoException e) {
            removeTree(tmp);
            throw new IOException("rename: " + e.getMessage());
        }
        Log.i(TAG, "received " + names.size() + " file(s) for LordOS");
    }

    private void receiveText(byte[] text, String name) throws IOException {
        File outbox = new File(getFilesDir(), "outbox");
        if (!outbox.isDirectory() && !outbox.mkdirs()) throw new IOException("no outbox");
        removeStale(outbox);
        String id = OutboxIndex.newId(new SecureRandom());
        File tmp = new File(outbox, ".tmp-" + id);
        if (!tmp.mkdir()) throw new IOException("no batch folder");
        try (FileOutputStream os = new FileOutputStream(new File(tmp, "0"))) {
            os.write(text);
        }
        List<String> names = new ArrayList<>();
        names.add(name);
        File idx = new File(tmp, OutboxIndex.INDEX);
        try (FileOutputStream os = new FileOutputStream(idx)) {
            os.write(OutboxIndex.render(names).getBytes(StandardCharsets.UTF_8));
            os.getFD().sync();
        }
        try {
            Os.rename(tmp.getPath(), new File(outbox, id).getPath());
        } catch (ErrnoException e) {
            removeTree(tmp);
            throw new IOException("rename: " + e.getMessage());
        }
        Log.i(TAG, "received text (" + text.length + " bytes) for LordOS");
    }

    /** What the sending app calls the file (OpenableColumns.DISPLAY_NAME), else the URI's last segment. */
    private static String displayName(ContentResolver cr, Uri u) {
        try (Cursor c = cr.query(u, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) return c.getString(0);
        } catch (RuntimeException ignored) {
        }
        String s = u.getLastPathSegment();
        return s == null ? "" : s;
    }

    /** half-written batches of an earlier run that died */
    private static void removeStale(File outbox) {
        File[] l = outbox.listFiles();
        long now = System.currentTimeMillis();
        for (int i = 0; l != null && i < l.length; i++) {
            if (l[i].getName().startsWith(".tmp-") && now - l[i].lastModified() > STALE_MS) removeTree(l[i]);
        }
    }

    private static void removeTree(File d) {
        File[] l = d.listFiles();
        for (int i = 0; l != null && i < l.length; i++) l[i].delete();
        d.delete();
    }
}
