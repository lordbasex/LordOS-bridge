package org.lordos.iconexport;

import android.Manifest;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.content.res.Resources;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.drawable.AdaptiveIconDrawable;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.Drawable;
import android.os.Handler;
import android.os.HandlerThread;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.util.DisplayMetrics;
import android.util.Log;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.zip.CRC32;

/**
 * Lists Android's launchable apps (MAIN/LAUNCHER, one entry per package, the first activity as Lineage's
 * WayDroidService launches it) and writes into /data/lordos/icons:
 *   <package>.png  the app's icon drawn LordOS's way, AppsList.SIZE square, 8-bit RGBA (docs/ANDROID.md §3.2)
 *   apps.list      AppsList.render(): labels, packages, activities, written last
 * Every file goes through a temporary name and a rename, mode 0644, so the host never reads half a file. Icons of
 * apps that are gone are removed. A full export runs at start, on every package change, on a locale change (labels)
 * and on a runtime permission change (the "notifications:" line), debounced by a second; unchanged files are not
 * rewritten.
 *
 * Apps' resources are untrusted: each app's icon is loaded and drawn inside its own try block, an app whose icon
 * fails gets "iconShape: none" and no file, and the host checks every PNG again (dw_png_check_export).
 */
final class Exporter {
    static final String TAG = "LordOSIconExport";
    private static final String BASE = "/data/lordos";
    private static final String DIR = BASE + "/icons";
    private static final String LIST = "apps.list";
    private static final long DEBOUNCE_MS = 1000;
    /* FCM's (and microG's) delivery action: an app that declares a receiver for it gets push messages */
    private static final String C2DM_RECEIVE = "com.google.android.c2dm.intent.RECEIVE";
    /* load icons at xxxhdpi: a 48dp legacy icon is 192 px there, an adaptive 108dp layer 432 px */
    private static final int DENSITY = DisplayMetrics.DENSITY_XXXHIGH;

    private final Context mContext;
    private final PackageManager mPm;
    private final Handler mHandler;
    private final Runnable mExport = this::exportSafely;

    Exporter(Context context) {
        mContext = context.getApplicationContext();
        mPm = mContext.getPackageManager();
        HandlerThread t = new HandlerThread(TAG);
        t.start();
        mHandler = new Handler(t.getLooper());
    }

    void start() {
        BroadcastReceiver r = new BroadcastReceiver() {
            @Override
            public void onReceive(Context c, Intent i) {
                schedule();
            }
        };
        IntentFilter pkgs = new IntentFilter();
        pkgs.addAction(Intent.ACTION_PACKAGE_ADDED);
        pkgs.addAction(Intent.ACTION_PACKAGE_REMOVED);
        pkgs.addAction(Intent.ACTION_PACKAGE_CHANGED);       /* components enabled/disabled */
        pkgs.addAction(Intent.ACTION_PACKAGE_REPLACED);
        pkgs.addDataScheme("package");
        mContext.registerReceiver(r, pkgs, null, mHandler, Context.RECEIVER_NOT_EXPORTED);
        IntentFilter other = new IntentFilter();
        other.addAction(Intent.ACTION_LOCALE_CHANGED);
        other.addAction(Intent.ACTION_USER_UNLOCKED);
        other.addAction(Intent.ACTION_EXTERNAL_APPLICATIONS_AVAILABLE);
        other.addAction(Intent.ACTION_EXTERNAL_APPLICATIONS_UNAVAILABLE);
        mContext.registerReceiver(r, other, null, mHandler, Context.RECEIVER_NOT_EXPORTED);
        /* the person granting or revoking an app's notifications sends no package broadcast. We run as the system uid,
         * which the permission check always passes; if the listener is refused anyway, the line is refreshed on the
         * next package or locale change */
        try {
            mPm.addOnPermissionsChangeListener(uid -> schedule());
        } catch (Throwable t) {
            Log.w(TAG, "no permission listener: " + t);
        }
        schedule();
    }

    private void schedule() {
        mHandler.removeCallbacks(mExport);
        mHandler.postDelayed(mExport, DEBOUNCE_MS);
    }

    private void exportSafely() {
        try {
            exportAll();
        } catch (Throwable t) {
            Log.e(TAG, "export failed", t);
        }
    }

    private void exportAll() throws IOException {
        File dir = prepareDir();
        Intent main = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER);
        List<ResolveInfo> ris = mPm.queryIntentActivities(main, 0);
        List<AppsList.Entry> entries = new ArrayList<>();
        Set<String> seen = new HashSet<>();
        Set<String> push = pushPackages();
        int icons = 0;
        for (ResolveInfo ri : ris) {
            ActivityInfo ai = ri.activityInfo;
            if (ai == null || !AppsList.packageOk(ai.packageName) || !seen.add(ai.packageName)) continue;
            if (mContext.getPackageName().equals(ai.packageName)) continue;
            if (entries.size() >= AppsList.APPS_MAX) break;
            String label;
            try {
                label = AppsList.cleanLabel(ri.loadLabel(mPm), ai.packageName);
            } catch (Throwable t) {
                label = AppsList.cleanLabel("", ai.packageName);
            }
            long version = 0;
            try {
                PackageInfo pi = mPm.getPackageInfo(ai.packageName, 0);
                version = pi.getLongVersionCode();
            } catch (Throwable ignored) {
            }
            String shape = AppsList.SHAPE_NONE;
            long crc = 0;
            try {
                Drawable d = loadIcon(ri);
                boolean adaptive = d instanceof AdaptiveIconDrawable;
                Bitmap bm = d == null ? null : render(d);
                byte[] png = bm == null ? null : encode(bm);
                if (png != null) {
                    writeIfChanged(dir, AppsList.iconFileName(ai.packageName), png);
                    CRC32 c = new CRC32();
                    c.update(png);
                    crc = c.getValue();
                    shape = adaptive ? AppsList.SHAPE_ADAPTIVE : AppsList.SHAPE_LEGACY;
                    icons++;
                }
            } catch (Throwable t) {
                Log.w(TAG, "no icon for " + ai.packageName + ": " + t);
            }
            if (AppsList.SHAPE_NONE.equals(shape)) deleteQuietly(new File(dir, AppsList.iconFileName(ai.packageName)));
            Boolean notifications = null;
            try {
                notifications = mPm.checkPermission(Manifest.permission.POST_NOTIFICATIONS, ai.packageName)
                        == PackageManager.PERMISSION_GRANTED;
            } catch (Throwable ignored) {
            }
            entries.add(new AppsList.Entry(ai.packageName, ai.name, label, shape, version, crc, notifications,
                    push == null ? null : push.contains(ai.packageName)));
        }
        removeStale(dir, seen);
        writeIfChanged(dir, LIST, AppsList.render(entries).getBytes(StandardCharsets.UTF_8));
        Log.i(TAG, "exported " + entries.size() + " apps, " + icons + " icons");
    }

    /** The packages declaring a receiver for C2DM_RECEIVE (FCM push), or null when the query failed. */
    private Set<String> pushPackages() {
        try {
            Set<String> out = new HashSet<>();
            for (ResolveInfo ri : mPm.queryBroadcastReceivers(new Intent(C2DM_RECEIVE), 0))
                if (ri.activityInfo != null && ri.activityInfo.packageName != null) out.add(ri.activityInfo.packageName);
            return out;
        } catch (Throwable t) {
            Log.w(TAG, "push receivers: " + t);
            return null;
        }
    }

    /** The activity's icon (or the app's), from the app's own resources at DENSITY; Android's own path otherwise. */
    private Drawable loadIcon(ResolveInfo ri) {
        ActivityInfo ai = ri.activityInfo;
        int res = ai.getIconResource();
        if (res != 0) {
            try {
                Resources r = mPm.getResourcesForApplication(ai.applicationInfo);
                Drawable d = r.getDrawableForDensity(res, DENSITY, null);
                if (d != null) return d;
            } catch (Throwable ignored) {
            }
        }
        /* no icon of its own: Android's default icon would only be a generic robot; the host draws a letter tile */
        return res == 0 && ai.applicationInfo.icon == 0 ? null : ri.loadIcon(mPm);
    }

    /** §3.2: adaptive → background and foreground full-bleed, no mask, monochrome ignored; legacy → fitted. */
    static Bitmap render(Drawable d) {
        final int s = AppsList.SIZE;
        Bitmap bm = Bitmap.createBitmap(s, s, Bitmap.Config.ARGB_8888);
        bm.setHasAlpha(true);                              /* always written as RGBA (dw_png_check_export) */
        Canvas c = new Canvas(bm);
        if (d instanceof AdaptiveIconDrawable) {
            AdaptiveIconDrawable a = (AdaptiveIconDrawable) d;
            Drawable bg = a.getBackground(), fg = a.getForeground();
            if (bg == null && fg == null) return null;
            int[] b = AppsList.adaptiveLayerBounds(s);
            for (Drawable layer : new Drawable[] { bg, fg }) {
                if (layer == null) continue;
                layer.setBounds(b[0], b[1], b[2], b[3]);
                layer.draw(c);
            }
            return bm;
        }
        if (d instanceof BitmapDrawable) ((BitmapDrawable) d).setFilterBitmap(true);
        int[] b = AppsList.legacyBounds(d.getIntrinsicWidth(), d.getIntrinsicHeight(), s);
        d.setBounds(b[0], b[1], b[2], b[3]);
        d.draw(c);
        return bm;
    }

    private static byte[] encode(Bitmap bm) {
        ByteArrayOutputStream out = new ByteArrayOutputStream(64 * 1024);
        if (!bm.compress(Bitmap.CompressFormat.PNG, 100, out)) return null;
        byte[] b = out.toByteArray();
        return b.length <= AppsList.ICON_MAX_BYTES ? b : null;
    }

    /** /data/lordos and /data/lordos/icons, system:system 0755 (the host reads them; nothing else in Android may write) */
    private static File prepareDir() throws IOException {
        for (String p : new String[] { BASE, DIR }) {
            try {
                Os.mkdir(p, 0755);
            } catch (ErrnoException e) {
                if (e.errno != OsConstants.EEXIST) throw new IOException("mkdir " + p + ": " + e);
            }
            try {
                if (!OsConstants.S_ISDIR(Os.lstat(p).st_mode)) throw new IOException(p + " is not a folder");
                Os.chmod(p, 0755);
            } catch (ErrnoException e) {
                throw new IOException("chmod " + p + ": " + e);
            }
        }
        return new File(DIR);
    }

    private static void writeIfChanged(File dir, String name, byte[] data) throws IOException {
        if (name == null) return;
        File dst = new File(dir, name);
        if (sameContent(dst, data)) return;
        File tmp = new File(dir, "." + name + ".tmp");
        deleteQuietly(tmp);
        try (FileOutputStream o = new FileOutputStream(tmp)) {
            o.write(data);
            o.getFD().sync();
        }
        try {
            Os.chmod(tmp.getPath(), 0644);
            Os.rename(tmp.getPath(), dst.getPath());
        } catch (ErrnoException e) {
            deleteQuietly(tmp);
            throw new IOException("write " + dst + ": " + e);
        }
    }

    private static boolean sameContent(File f, byte[] data) {
        if (!f.isFile() || f.length() != data.length) return false;
        byte[] b = new byte[data.length];
        try (FileInputStream in = new FileInputStream(f)) {
            int n = 0;
            while (n < b.length) {
                int r = in.read(b, n, b.length - n);
                if (r <= 0) return false;
                n += r;
            }
        } catch (IOException e) {
            return false;
        }
        return Arrays.equals(b, data);
    }

    /** icons of packages no longer listed, and temporary files left by a crash */
    private static void removeStale(File dir, Set<String> listed) {
        String[] names = dir.list();
        if (names == null) return;
        for (String n : names) {
            String p = AppsList.packageOfIconFile(n);
            if ((p != null && !listed.contains(p)) || (n.startsWith(".") && n.endsWith(".tmp"))) {
                deleteQuietly(new File(dir, n));
            }
        }
    }

    private static void deleteQuietly(File f) {
        if (f != null && f.exists() && !f.delete()) Log.w(TAG, "cannot delete " + f);
    }
}
