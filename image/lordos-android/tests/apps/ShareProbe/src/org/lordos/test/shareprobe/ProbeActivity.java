// TEST — not for release. ShareProbe's one screen (see AndroidManifest.xml).
package org.lordos.test.shareprobe;

import android.app.Activity;
import android.content.ClipData;
import android.content.Intent;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.util.Log;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.List;

public class ProbeActivity extends Activity {
    static final String TAG = "ShareProbe";
    /** am start ... --es org.lordos.test.shareprobe.SHARE <package>|chooser: share the picture right away */
    static final String EXTRA_SHARE = "org.lordos.test.shareprobe.SHARE";
    /** am start ... --es org.lordos.test.shareprobe.SHARE_TEXT <package>: share a line of text (no stream) */
    static final String EXTRA_SHARE_TEXT = "org.lordos.test.shareprobe.SHARE_TEXT";
    /** --es ...READ <name> / --es ...WRITE <name>: read (SHA-256) or write a file in /sdcard/LordOS as this app */
    static final String EXTRA_READ = "org.lordos.test.shareprobe.READ";
    static final String EXTRA_WRITE = "org.lordos.test.shareprobe.WRITE";
    static final String SHARED = "/storage/emulated/0/LordOS";
    /** --ei ...TONE <seconds>: play a 440 Hz tone through AudioTrack (boot-check's sound case) */
    static final String EXTRA_TONE = "org.lordos.test.shareprobe.TONE";
    /** --ei ...RECORD <seconds>: record from the microphone through AudioRecord and log what came */
    static final String EXTRA_RECORD = "org.lordos.test.shareprobe.RECORD";
    private TextView status;

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setPadding(48, 48, 48, 48);
        status = new TextView(this);
        status.setText("ShareProbe (TEST)");
        status.setTextSize(20);
        Button share = new Button(this);
        share.setText("Share picture");
        share.setOnClickListener(v -> share(null));
        l.addView(status);
        l.addView(share);
        setContentView(l);
        /* b != null: Android recreated this activity (a window-mode or size change relaunches it, and getIntent() is
         * still the last intent); that intent was handled when it came, and handling it again would count as a
         * second delivery in the share e2e (and read a shared copy that LordOSShare already removed) */
        if (b == null) handle(getIntent());
        else Log.i(TAG, "recreated; the last intent was already handled");
    }

    @Override
    protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        setIntent(i);
        handle(i);
    }

    private void handle(Intent i) {
        if (i == null) return;
        String a = i.getAction();
        if (Intent.ACTION_SEND.equals(a) || Intent.ACTION_SEND_MULTIPLE.equals(a)) {
            List<Uri> uris = new ArrayList<>();
            if (Intent.ACTION_SEND.equals(a)) {
                Uri u = i.getParcelableExtra(Intent.EXTRA_STREAM, Uri.class);
                if (u != null) uris.add(u);
            } else {
                ArrayList<Uri> l = i.getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri.class);
                if (l != null) uris.addAll(l);
            }
            ClipData clip = i.getClipData();
            Log.i(TAG, "received " + a + " type=" + i.getType() + " streams=" + uris.size()
                    + " clip=" + (clip == null ? 0 : clip.getItemCount()) + " from=" + getReferrer());
            new Thread(() -> readAll(uris), "probe-read").start();
        } else if (plain(i.getStringExtra(EXTRA_READ)) || plain(i.getStringExtra(EXTRA_WRITE))) {
            String r = i.getStringExtra(EXTRA_READ), w = i.getStringExtra(EXTRA_WRITE);
            new Thread(() -> { if (plain(w)) write(w); if (plain(r)) read(r); }, "probe-fs").start();
        } else if (i.getIntExtra(EXTRA_TONE, 0) > 0) {
            int sec = Math.min(i.getIntExtra(EXTRA_TONE, 0), 30);
            new Thread(() -> tone(sec), "probe-tone").start();
        } else if (i.getIntExtra(EXTRA_RECORD, 0) > 0) {
            int sec = Math.min(i.getIntExtra(EXTRA_RECORD, 0), 30);
            new Thread(() -> record(sec), "probe-record").start();
        } else if (i.getStringExtra(EXTRA_SHARE_TEXT) != null) {
            shareText(i.getStringExtra(EXTRA_SHARE_TEXT));
        } else if (i.getStringExtra(EXTRA_SHARE) != null) {
            String to = i.getStringExtra(EXTRA_SHARE);
            share("chooser".equals(to) ? null : to);
        }
    }

    private void tone(int sec) {
        final int rate = 48000;
        android.media.AudioTrack t = null;
        try {
            t = new android.media.AudioTrack.Builder()
                    .setAudioAttributes(new android.media.AudioAttributes.Builder()
                            .setUsage(android.media.AudioAttributes.USAGE_MEDIA)
                            .setContentType(android.media.AudioAttributes.CONTENT_TYPE_MUSIC).build())
                    .setAudioFormat(new android.media.AudioFormat.Builder().setSampleRate(rate)
                            .setEncoding(android.media.AudioFormat.ENCODING_PCM_16BIT)
                            .setChannelMask(android.media.AudioFormat.CHANNEL_OUT_MONO).build())
                    .setTransferMode(android.media.AudioTrack.MODE_STREAM).build();
            short[] b = new short[rate / 10];
            t.play();
            long frames = 0;
            for (int k = 0; k < sec * 10; k++) {
                for (int j = 0; j < b.length; j++)
                    b[j] = (short) (Math.sin(2 * Math.PI * 440 * (frames + j) / rate) * 8000);
                int n = t.write(b, 0, b.length);
                if (n < 0) { Log.w(TAG, "tone write error=" + n); break; }
                frames += n;
            }
            Thread.sleep(300);                          // the tail of what was written
            int played = t.getPlaybackHeadPosition();   // before stop(), which may reset it
            t.stop();
            Log.i(TAG, "tone done frames=" + frames + " played=" + played);
        } catch (RuntimeException | InterruptedException e) {
            Log.w(TAG, "tone error=" + e);
        } finally {
            if (t != null) t.release();
        }
    }

    private void record(int sec) {
        final int rate = 48000;
        android.media.AudioRecord r = null;
        try {
            int min = android.media.AudioRecord.getMinBufferSize(rate, android.media.AudioFormat.CHANNEL_IN_MONO,
                    android.media.AudioFormat.ENCODING_PCM_16BIT);
            r = new android.media.AudioRecord(android.media.MediaRecorder.AudioSource.MIC, rate,
                    android.media.AudioFormat.CHANNEL_IN_MONO, android.media.AudioFormat.ENCODING_PCM_16BIT,
                    Math.max(min, rate / 5));
            short[] b = new short[rate / 10];
            long got = 0;
            int peak = 0;
            r.startRecording();
            for (int k = 0; k < sec * 10; k++) {
                int n = r.read(b, 0, b.length);
                if (n < 0) { Log.w(TAG, "record read error=" + n); break; }
                got += n;
                for (int j = 0; j < n; j++) peak = Math.max(peak, Math.abs((int) b[j]));
            }
            r.stop();
            Log.i(TAG, "record done frames=" + got + " peak=" + peak);
        } catch (RuntimeException e) {
            Log.w(TAG, "record error=" + e);
        } finally {
            if (r != null) r.release();
        }
    }

    private static boolean plain(String n) {
        return n != null && !n.isEmpty() && n.length() <= 100 && !n.contains("/") && !n.equals(".") && !n.equals("..");
    }

    private void read(String name) {
        File f = new File(SHARED, name);
        try (InputStream in = new FileInputStream(f)) {
            long[] size = new long[1];
            Log.i(TAG, "fs read name=" + name + " size=" + size(in, size) + " sha256=" + lastHash);
        } catch (IOException | NoSuchAlgorithmException | SecurityException e) {
            Log.w(TAG, "fs read name=" + name + " error=" + e);
        }
    }

    private String lastHash;

    private long size(InputStream in, long[] size) throws IOException, NoSuchAlgorithmException {
        lastHash = sha256(in, size);
        return size[0];
    }

    private void write(String name) {
        File f = new File(SHARED, name);
        byte[] b = ("written by ShareProbe as uid " + android.os.Process.myUid() + "\n").getBytes();
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(f)) {
            out.write(b);
            Log.i(TAG, "fs write name=" + name + " size=" + b.length + " ok");
        } catch (IOException | SecurityException e) {
            Log.w(TAG, "fs write name=" + name + " error=" + e);
        }
    }

    private void readAll(List<Uri> uris) {
        int ok = 0;
        StringBuilder shown = new StringBuilder();
        for (int k = 0; k < uris.size(); k++) {
            Uri u = uris.get(k);
            String name = displayName(u);
            try (InputStream in = getContentResolver().openInputStream(u)) {
                if (in == null) throw new IOException("no stream");
                long[] size = new long[1];
                String h = sha256(in, size);
                Log.i(TAG, "stream " + (k + 1) + "/" + uris.size() + " name=" + name + " type="
                        + getContentResolver().getType(u) + " size=" + size[0] + " sha256=" + h + " uri=" + u);
                shown.append(name).append(' ').append(h, 0, 16).append('\n');
                ok++;
            } catch (IOException | SecurityException | NoSuchAlgorithmException e) {
                Log.w(TAG, "stream " + (k + 1) + "/" + uris.size() + " name=" + name + " error=" + e + " uri=" + u);
                shown.append(name).append(" error\n");
            }
        }
        Log.i(TAG, "done ok=" + ok + " of " + uris.size());
        String text = "Received " + ok + " of " + uris.size() + "\n" + shown;
        runOnUiThread(() -> status.setText(text));
    }

    private String displayName(Uri u) {
        try (Cursor c = getContentResolver().query(u, new String[] { OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) return c.getString(0);
        } catch (RuntimeException e) {
            Log.w(TAG, "no display name for " + u + ": " + e);
        }
        return "?";
    }

    static String sha256(InputStream in, long[] size) throws IOException, NoSuchAlgorithmException {
        MessageDigest md = MessageDigest.getInstance("SHA-256");
        byte[] buf = new byte[65536];
        for (int n; (n = in.read(buf)) > 0; ) { md.update(buf, 0, n); size[0] += n; }
        StringBuilder s = new StringBuilder();
        for (byte x : md.digest()) s.append(String.format("%02x", x));
        return s.toString();
    }

    /** to: a package, or null for the chooser */
    private void shareText(String to) {
        String text = "LordOS share e2e text " + Long.toHexString(System.nanoTime()) + "\nsecond line, \u00e9\u00f1";
        try {
            long[] size = new long[1];
            Log.i(TAG, "sharing text sha256=" + sha256(new java.io.ByteArrayInputStream(
                    text.getBytes(java.nio.charset.StandardCharsets.UTF_8)), size) + " to=" + to);
        } catch (IOException | NoSuchAlgorithmException e) {
            Log.w(TAG, "sharing text: " + e);
            return;
        }
        Intent send = new Intent(Intent.ACTION_SEND)
                .setType("text/plain")
                .putExtra(Intent.EXTRA_TEXT, text)
                .putExtra(Intent.EXTRA_SUBJECT, "e2e note")
                .setPackage(to);
        startActivity(send);
    }

    private void share(String to) {
        File f;
        try {
            f = ProbeProvider.picture(this);
            long[] size = new long[1];
            try (InputStream in = new FileInputStream(f)) {
                Log.i(TAG, "sharing name=" + ProbeProvider.NAME + " size=" + f.length() + " sha256=" + sha256(in, size)
                        + " to=" + (to == null ? "chooser" : to));
            }
        } catch (IOException | NoSuchAlgorithmException e) {
            Log.w(TAG, "sharing: " + e);
            return;
        }
        Uri u = Uri.parse("content://" + ProbeProvider.AUTHORITY + "/" + ProbeProvider.NAME);
        Intent send = new Intent(Intent.ACTION_SEND)
                .setType("image/png")
                .putExtra(Intent.EXTRA_STREAM, u)
                .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        send.setClipData(ClipData.newRawUri(ProbeProvider.NAME, u));
        if (to != null) {
            send.setPackage(to);
            startActivity(send);
        } else {
            startActivity(Intent.createChooser(send, "Share picture"));
        }
    }
}
