package org.lordos.test.mediaprobe;

import android.app.Activity;
import android.content.Intent;
import android.media.AudioAttributes;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaRecorder;
import android.media.SoundPool;
import android.os.Bundle;
import android.util.Log;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * TEST — not for release. am start -n org.lordos.test.mediaprobe/.ProbeActivity --es org.lordos.test.mediaprobe.CASE
 * record|soundpool|avc. Each case logs "MediaProbe: <case> ok ..." or "MediaProbe: <case> fail ...".
 * - record: MediaRecorder, microphone to AAC in MPEG-4 (.m4a) for 3 s; then the file is decoded back (MediaExtractor
 *   and MediaCodec): it must hold an audio track that decodes to PCM.
 * - soundpool: a 0.4 s WAV tone made here, loaded and played by SoundPool.
 * - avc: 30 frames encoded to H.264 by MediaCodec, then decoded by MediaCodec.
 */
public class ProbeActivity extends Activity {
    static final String TAG = "MediaProbe";
    static final String EXTRA_CASE = "org.lordos.test.mediaprobe.CASE";

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        if (b == null) handle(getIntent());
    }

    @Override
    protected void onNewIntent(Intent i) {
        super.onNewIntent(i);
        setIntent(i);
        handle(i);
    }

    private void handle(Intent i) {
        final String c = i == null ? null : i.getStringExtra(EXTRA_CASE);
        if (c == null) return;
        new Thread(() -> {
            String r;
            try {
                if ("record".equals(c)) r = record();
                else if ("soundpool".equals(c)) r = soundPool();
                else if ("avc".equals(c)) r = avc();
                else r = "fail unknown case";
            } catch (Exception e) {
                r = "fail " + e;
            }
            Log.i(TAG, c + " " + r.replace('\n', ' '));
        }, "mediaprobe").start();
    }

    /* the file's audio duration in ms (the container's track duration), -1 if unknown */
    private static long durationMs(String path) {
        MediaExtractor ex = new MediaExtractor();
        try {
            ex.setDataSource(path);
            for (int i = 0; i < ex.getTrackCount(); i++) {
                MediaFormat f = ex.getTrackFormat(i);
                if (f.containsKey(MediaFormat.KEY_DURATION)) return f.getLong(MediaFormat.KEY_DURATION) / 1000;
            }
        } catch (IOException e) {
            return -1;
        } finally {
            ex.release();
        }
        return -1;
    }

    private String record() throws IOException, InterruptedException {
        File f = new File(getFilesDir(), "rec.m4a");
        if (f.exists() && !f.delete()) return "fail cannot remove the old file";
        MediaRecorder r = new MediaRecorder(this);
        try {
            r.setAudioSource(MediaRecorder.AudioSource.MIC);
            r.setOutputFormat(MediaRecorder.OutputFormat.MPEG_4);
            r.setAudioEncoder(MediaRecorder.AudioEncoder.AAC);
            r.setAudioSamplingRate(44100);
            r.setAudioEncodingBitRate(96000);
            r.setOutputFile(f);
            r.prepare();
            r.start();
            Thread.sleep(3000);
            r.stop();
        } catch (RuntimeException e) {
            return "fail recorder: " + e;
        } finally {
            r.release();
        }
        long size = f.length();
        if (size == 0) return "fail empty file";
        long pcm = decodeAll(f.getPath(), "audio/");
        long ms = durationMs(f.getPath());
        return (pcm > 0 ? "ok" : "fail") + " bytes=" + size + " decoded=" + pcm + " ms=" + ms;
    }

    /** Decodes the first track of that kind to the end; returns the decoded bytes (or -1 without such a track). */
    private static long decodeAll(String path, String kind) throws IOException {
        MediaExtractor ex = new MediaExtractor();
        ex.setDataSource(path);
        try {
            int track = -1;
            MediaFormat fmt = null;
            for (int t = 0; t < ex.getTrackCount(); t++) {
                MediaFormat m = ex.getTrackFormat(t);
                String mime = m.getString(MediaFormat.KEY_MIME);
                if (mime != null && mime.startsWith(kind)) { track = t; fmt = m; break; }
            }
            if (track < 0) return -1;
            ex.selectTrack(track);
            MediaCodec dec = MediaCodec.createDecoderByType(fmt.getString(MediaFormat.KEY_MIME));
            try {
                dec.configure(fmt, null, null, 0);
                dec.start();
                return drain(dec, ex, null);
            } finally {
                dec.release();
            }
        } finally {
            ex.release();
        }
    }

    /** Feeds a decoder from an extractor, or from the encoded frames, to the end; returns the output bytes. */
    private static long drain(MediaCodec dec, MediaExtractor ex, List<byte[]> frames) {
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        boolean inDone = false;
        long out = 0;
        int next = 0;
        long deadline = System.currentTimeMillis() + 20000;
        while (System.currentTimeMillis() < deadline) {
            if (!inDone) {
                int in = dec.dequeueInputBuffer(10000);
                if (in >= 0) {
                    ByteBuffer bb = dec.getInputBuffer(in);
                    int n = -1;
                    long ts = 0;
                    if (ex != null) {
                        n = ex.readSampleData(bb, 0);
                        ts = ex.getSampleTime();
                        ex.advance();
                    } else if (next < frames.size()) {
                        byte[] fr = frames.get(next);
                        bb.put(fr);
                        n = fr.length;
                        ts = next * 66666L;
                        next++;
                    }
                    if (n < 0) {
                        dec.queueInputBuffer(in, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                        inDone = true;
                    } else {
                        dec.queueInputBuffer(in, 0, n, ts, 0);
                    }
                }
            }
            int o = dec.dequeueOutputBuffer(info, 10000);
            if (o >= 0) {
                out += Math.max(info.size, 1);
                dec.releaseOutputBuffer(o, false);
                if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break;
            }
        }
        return out;
    }

    private String soundPool() throws IOException, InterruptedException {
        File wav = new File(getFilesDir(), "tone.wav");
        writeTone(wav, 44100, 0.4);
        SoundPool sp = new SoundPool.Builder().setMaxStreams(1).setAudioAttributes(new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build())
                .build();
        try {
            final int[] status = { Integer.MIN_VALUE };
            final CountDownLatch loaded = new CountDownLatch(1);
            sp.setOnLoadCompleteListener((pool, id, st) -> { status[0] = st; loaded.countDown(); });
            int id = sp.load(wav.getPath(), 1);
            if (!loaded.await(10, TimeUnit.SECONDS)) return "fail no load callback (id " + id + ")";
            if (status[0] != 0) return "fail load status " + status[0];
            int stream = sp.play(id, 1f, 1f, 1, 0, 1f);
            Thread.sleep(600);
            return stream != 0 ? "ok loaded=1 stream=" + stream : "fail play returned 0";
        } finally {
            sp.release();
        }
    }

    private static void writeTone(File f, int rate, double sec) throws IOException {
        int n = (int) (rate * sec);
        ByteBuffer b = ByteBuffer.allocate(44 + n * 2).order(ByteOrder.LITTLE_ENDIAN);
        b.put(new byte[] { 'R', 'I', 'F', 'F' }).putInt(36 + n * 2).put(new byte[] { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' })
                .putInt(16).putShort((short) 1).putShort((short) 1).putInt(rate).putInt(rate * 2).putShort((short) 2)
                .putShort((short) 16).put(new byte[] { 'd', 'a', 't', 'a' }).putInt(n * 2);
        for (int i = 0; i < n; i++) b.putShort((short) (Math.sin(2 * Math.PI * 660 * i / rate) * 12000));
        try (FileOutputStream os = new FileOutputStream(f)) {
            os.write(b.array());
        }
    }

    private String avc() throws IOException {
        final int w = 320, h = 240, frames = 30;
        MediaFormat f = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h);
        f.setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatYUV420Flexible);
        f.setInteger(MediaFormat.KEY_BIT_RATE, 400000);
        f.setInteger(MediaFormat.KEY_FRAME_RATE, 15);
        f.setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 1);
        MediaCodec enc = MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_VIDEO_AVC);
        List<byte[]> out = new ArrayList<>();
        MediaFormat outFmt = null;
        try {
            enc.configure(f, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE);
            enc.start();
            MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
            int fed = 0;
            boolean inDone = false;
            long deadline = System.currentTimeMillis() + 20000;
            while (System.currentTimeMillis() < deadline) {
                if (!inDone) {
                    int in = enc.dequeueInputBuffer(10000);
                    if (in >= 0) {
                        if (fed < frames) {
                            ByteBuffer bb = enc.getInputBuffer(in);
                            int size = w * h * 3 / 2;
                            byte[] yuv = new byte[size];
                            for (int i = 0; i < w * h; i++) yuv[i] = (byte) ((i % w + fed * 8) & 0xff);
                            for (int i = w * h; i < size; i++) yuv[i] = (byte) 128;
                            bb.put(yuv, 0, Math.min(size, bb.remaining()));
                            enc.queueInputBuffer(in, 0, size, fed * 66666L, 0);
                            fed++;
                        } else {
                            enc.queueInputBuffer(in, 0, 0, fed * 66666L, MediaCodec.BUFFER_FLAG_END_OF_STREAM);
                            inDone = true;
                        }
                    }
                }
                int o = enc.dequeueOutputBuffer(info, 10000);
                if (o == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                    outFmt = enc.getOutputFormat();
                } else if (o >= 0) {
                    ByteBuffer ob = enc.getOutputBuffer(o);
                    if (info.size > 0 && (info.flags & MediaCodec.BUFFER_FLAG_CODEC_CONFIG) == 0) {
                        byte[] fr = new byte[info.size];
                        ob.position(info.offset);
                        ob.get(fr);
                        out.add(fr);
                    }
                    enc.releaseOutputBuffer(o, false);
                    if ((info.flags & MediaCodec.BUFFER_FLAG_END_OF_STREAM) != 0) break;
                }
            }
        } finally {
            enc.release();
        }
        if (out.isEmpty() || outFmt == null) return "fail encoded=" + out.size();
        MediaFormat df = MediaFormat.createVideoFormat(MediaFormat.MIMETYPE_VIDEO_AVC, w, h);
        if (outFmt.containsKey("csd-0")) df.setByteBuffer("csd-0", outFmt.getByteBuffer("csd-0"));
        if (outFmt.containsKey("csd-1")) df.setByteBuffer("csd-1", outFmt.getByteBuffer("csd-1"));
        /* the default decoder for the type: what apps get (the image ships the FFmpeg Codec2 decoders) */
        String r = decodeAvc(null, df, out);
        return (r.startsWith("ok") ? "ok" : "fail") + " encoded=" + out.size() + " " + r;
    }

    private static String decodeAvc(String name, MediaFormat df, List<byte[]> frames) {
        MediaCodec dec = null;
        try {
            dec = name == null ? MediaCodec.createDecoderByType(MediaFormat.MIMETYPE_VIDEO_AVC) : MediaCodec.createByCodecName(name);
            String n = dec.getName();
            dec.configure(df, null, null, 0);
            dec.start();
            long decoded = drain(dec, null, frames);
            return (decoded > 0 ? "ok " : "fail ") + n + " decoded=" + decoded;
        } catch (IOException | RuntimeException e) {
            return "fail " + e;
        } finally {
            if (dec != null) dec.release();
        }
    }
}
