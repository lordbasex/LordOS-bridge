package org.lordos.share;

import android.app.ActivityOptions;
import android.content.BroadcastReceiver;
import android.content.ClipData;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.net.Uri;
import android.os.Bundle;
import android.util.Log;

import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * LordOSShare's only entry point (docs/proto/android-share-dnd.md §9), a receiver that is NOT exported: Android
 * delivers a broadcast to it only from root or the system uid (ActivityManager.checkComponentPermission), so apps and
 * the shell uid can't reach it. lord-droid sends it as Android's root with `cmd activity broadcast` and reads the
 * result code and data back from what `cmd` prints:
 *
 *   org.lordos.share.action.SHARE   PACKAGE=<package> DROP=<drop-id>
 *       → starts <package>'s SEND / SEND_MULTIPLE activity with the drop's files as content://org.lordos.share/…
 *         URIs, read grant for that package only. Result 0 started, 2 bad arguments, 4 not installed or no
 *         handler for those types, 1 anything else; data RESULT_MAGIC.
 *   org.lordos.share.action.TARGETS TYPES=<mime>[,<mime>…]
 *       → result 0, data TARGETS_MAGIC then the packages whose SEND (one type) or SEND_MULTIPLE (several) handlers
 *         take every type (at most 64); 2 for bad types.
 *
 * Without RESULT_MAGIC (no LordOSShare in the image, or it crashed) lord-droid counts the share as failed.
 */
public final class ShareReceiver extends BroadcastReceiver {
    static final String TAG = "LordOSShare";
    /** WindowConfiguration.WINDOWING_MODE_FREEFORM: the app opens as a normal-size LordOS window (like `app launch`) */
    private static final int WINDOWING_MODE_FREEFORM = 5;

    @Override
    public void onReceive(Context context, Intent intent) {
        if (!isOrderedBroadcast()) return;
        String action = intent.getAction();
        try {
            if (ShareRules.ACTION_SHARE.equals(action)) {
                setResult(share(context, intent.getStringExtra(ShareRules.EXTRA_PACKAGE),
                        intent.getStringExtra(ShareRules.EXTRA_DROP)), ShareRules.RESULT_MAGIC, null);
            } else if (ShareRules.ACTION_TARGETS.equals(action)) {
                List<String> types = ShareRules.types(intent.getStringArrayExtra(ShareRules.EXTRA_TYPES));
                if (types == null) setResult(ShareRules.RESULT_ARGS, ShareRules.RESULT_MAGIC, null);
                else setResult(ShareRules.RESULT_OK, ShareRules.targetsData(targets(context, types)), null);
            }
        } catch (Throwable t) {
            Log.w(TAG, "refused: " + t);
            setResult(ShareRules.RESULT_FAILED, ShareRules.RESULT_MAGIC, null);
        }
    }

    private static int share(Context context, String pkg, String drop) {
        if (!ShareRules.packageOk(pkg) || !ShareRules.dropIdOk(drop)) return ShareRules.RESULT_ARGS;
        Drops.Drop d;
        try {
            d = Drops.open(drop);
        } catch (java.io.IOException e) {
            Log.w(TAG, "drop refused: " + e.getMessage());
            return ShareRules.RESULT_FAILED;
        }
        ShareRules.Plan plan = ShareRules.plan(pkg, d.entries);
        if (plan == null) return ShareRules.RESULT_NO_HANDLER;
        PackageManager pm = context.getPackageManager();
        try {
            pm.getPackageInfo(pkg, 0);
        } catch (PackageManager.NameNotFoundException e) {
            return ShareRules.RESULT_NO_HANDLER;
        }
        if (!Intent.ACTION_SEND.equals(ShareRules.ACTION_SEND)
                || Intent.FLAG_GRANT_READ_URI_PERMISSION != ShareRules.FLAG_GRANT_READ_URI_PERMISSION
                || Intent.FLAG_ACTIVITY_NEW_TASK != ShareRules.FLAG_ACTIVITY_NEW_TASK) return ShareRules.RESULT_FAILED;

        ArrayList<Uri> uris = new ArrayList<>();
        for (String name : plan.names) {
            uris.add(new Uri.Builder().scheme("content").authority(ShareRules.AUTHORITY).appendPath(d.id)
                    .appendPath(name).build());
        }
        Intent it = new Intent(plan.action);
        it.setPackage(plan.targetPackage);             /* only that app; never a chooser */
        it.setType(plan.type);
        if (uris.size() == 1) it.putExtra(Intent.EXTRA_STREAM, uris.get(0));
        else it.putParcelableArrayListExtra(Intent.EXTRA_STREAM, uris);
        /* the grant travels with the ClipData: read, for these URIs, to the activity the intent resolves to — which
         * setPackage limits to plan.targetPackage */
        ClipData clip = ClipData.newRawUri(null, uris.get(0));
        for (int i = 1; i < uris.size(); i++) clip.addItem(new ClipData.Item(uris.get(i)));
        it.setClipData(clip);
        it.addFlags(plan.flags);
        List<ResolveInfo> handlers = pm.queryIntentActivities(it, 0);
        if (handlers == null || handlers.isEmpty()) return ShareRules.RESULT_NO_HANDLER;
        for (ResolveInfo ri : handlers) {
            if (ri.activityInfo == null || !plan.targetPackage.equals(ri.activityInfo.packageName))
                return ShareRules.RESULT_FAILED;       /* setPackage must have held */
        }
        context.startActivity(it, freeform());
        Log.i(TAG, "shared " + uris.size() + " file(s) with " + plan.targetPackage);
        return ShareRules.RESULT_OK;
    }

    /** ActivityOptions with the freeform windowing mode (a hidden API; without it, Android's default). */
    private static Bundle freeform() {
        ActivityOptions o = ActivityOptions.makeBasic();
        try {
            ActivityOptions.class.getMethod("setLaunchWindowingMode", int.class).invoke(o, WINDOWING_MODE_FREEFORM);
        } catch (ReflectiveOperationException | RuntimeException ignored) {
        }
        return o.toBundle();
    }

    private static List<String> targets(Context context, List<String> types) {
        PackageManager pm = context.getPackageManager();
        String action = types.size() == 1 ? Intent.ACTION_SEND : Intent.ACTION_SEND_MULTIPLE;
        List<Set<String>> perType = new ArrayList<>();
        for (String t : types) {
            Set<String> pkgs = new HashSet<>();
            for (ResolveInfo ri : pm.queryIntentActivities(new Intent(action).setType(t), 0)) {
                if (ri.activityInfo != null) pkgs.add(ri.activityInfo.packageName);
            }
            perType.add(pkgs);
        }
        return ShareRules.intersect(perType);
    }
}
