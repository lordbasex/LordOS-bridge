package org.lordos.iconexport;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Locale;

/**
 * The pure parts of the export, with no Android classes so they are unit tested on the host
 * (tests/src/.../AppsListTest.java): the apps.list text, the checks on names and labels, and the icon geometry.
 *
 * apps.list is the text of `waydroid app list`, which lord-droid-wm already parses (android/wm/droidwm.c,
 * dw_applist_parse), after a first line MAGIC that tells lord-droid-wm to hold the icons to the exporter's stricter
 * check (dw_png_check_export). Per app, the lines the host reads (Name, packageName, categories) come first; the
 * others (activity, iconShape, versionCode, iconCrc) are skipped by today's parser and make the file change whenever
 * an app is updated or its icon changes, which is what `lord-droid-wm watch --list` looks at.
 * "notifications: granted|denied" (POST_NOTIFICATIONS) and "push: yes|no" (the app declares a receiver for FCM's
 * com.google.android.c2dm.intent.RECEIVE) let LordOS keep apps that may notify running when their window closes
 * (lord-droid-wm: X-LordOS-Android-Notifications / -Push); a host without them reads their absence as "may notify".
 */
public final class AppsList {
    /** Must equal DW_EXPORT_MAGIC in android/wm/droidwm.h. */
    public static final String MAGIC = "# lordos-icon-export 1\n";
    /** Must equal DW_EXPORT_DIM: every icon is SIZE x SIZE. */
    public static final int SIZE = 256;
    /** The host's limits (DW_PKG_MAX, DW_LABEL_MAX, DW_ICON_MAX, DW_APPS_MAX); larger values are never written. */
    public static final int PKG_MAX = 200;
    public static final int LABEL_MAX_BYTES = 128;
    public static final int ICON_MAX_BYTES = 512 * 1024;
    public static final int APPS_MAX = 2048;
    private static final int ACTIVITY_MAX = 255;

    public static final String SHAPE_ADAPTIVE = "adaptive";
    public static final String SHAPE_LEGACY = "legacy";
    public static final String SHAPE_NONE = "none";

    private AppsList() {}

    /** One launchable app. notifications and push: null when unknown (the line is then not written). */
    public static final class Entry {
        public final String pkg, activity, label, shape;
        public final long versionCode, iconCrc;
        public final Boolean notifications, push;

        public Entry(String pkg, String activity, String label, String shape, long versionCode, long iconCrc) {
            this(pkg, activity, label, shape, versionCode, iconCrc, null, null);
        }

        public Entry(String pkg, String activity, String label, String shape, long versionCode, long iconCrc,
                Boolean notifications, Boolean push) {
            this.pkg = pkg;
            this.activity = activity;
            this.label = label;
            this.shape = shape;
            this.versionCode = versionCode;
            this.iconCrc = iconCrc;
            this.notifications = notifications;
            this.push = push;
        }
    }

    /** The host's package grammar (dw_pkg_ok): two or more dot-separated [A-Za-z][A-Za-z0-9_]*, at most PKG_MAX. */
    public static boolean packageOk(String p) {
        if (p == null || p.length() < 3 || p.length() > PKG_MAX) return false;
        int segs = 0;
        boolean start = true;
        for (int i = 0; i < p.length(); i++) {
            char c = p.charAt(i);
            if (start) {
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return false;
                start = false;
                segs++;
            } else if (c == '.') {
                start = true;
            } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) {
                return false;
            }
        }
        return !start && segs >= 2;
    }

    /** A Java class name as Android stores an activity's: [A-Za-z0-9_$.], at most 255. Informational only. */
    public static boolean activityOk(String a) {
        if (a == null || a.isEmpty() || a.length() > ACTIVITY_MAX) return false;
        for (int i = 0; i < a.length(); i++) {
            char c = a.charAt(i);
            if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '$'
                    || c == '.')) return false;
        }
        return true;
    }

    private static boolean badCodePoint(int cp) {
        return cp < 0x20 || cp == 0x7F || (cp >= 0x80 && cp < 0xA0)
                || (cp >= 0x2028 && cp <= 0x202E) || (cp >= 0x2066 && cp <= 0x2069)
                || (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0xFEFF;
    }

    private static int utf8Len(int cp) {
        return cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    }

    /**
     * A label that can only be one line of the list: control characters, line and paragraph separators, bidi
     * controls, lone surrogates and BOMs dropped, spaces trimmed, cut to LABEL_MAX_BYTES of UTF-8 at a character
     * boundary. Empty → the package's last segment. The host cleans it again (dw_label_clean).
     */
    public static String cleanLabel(CharSequence in, String pkg) {
        StringBuilder o = new StringBuilder();
        int bytes = 0;
        String s = in == null ? "" : in.toString();
        for (int i = 0; i < s.length(); ) {
            int cp = s.codePointAt(i);
            i += Character.charCount(cp);
            if (badCodePoint(cp)) continue;
            int l = utf8Len(cp);
            if (bytes + l > LABEL_MAX_BYTES) break;
            o.appendCodePoint(cp);
            bytes += l;
        }
        String r = o.toString().trim();
        if (r.isEmpty() && pkg != null) r = pkg.substring(pkg.lastIndexOf('.') + 1);
        return r;
    }

    /** apps.list for these entries: sorted by package, one entry per package, at most APPS_MAX. */
    public static String render(List<Entry> entries) {
        List<Entry> l = new ArrayList<>(entries);
        Collections.sort(l, (a, b) -> a.pkg.compareTo(b.pkg));
        StringBuilder sb = new StringBuilder(MAGIC);
        String last = null;
        int n = 0;
        for (Entry e : l) {
            if (n >= APPS_MAX) break;
            if (!packageOk(e.pkg) || e.pkg.equals(last)) continue;
            last = e.pkg;
            n++;
            sb.append("Name: ").append(cleanLabel(e.label, e.pkg)).append('\n');
            sb.append("packageName: ").append(e.pkg).append('\n');
            if (activityOk(e.activity)) sb.append("activity: ").append(e.activity).append('\n');
            sb.append("iconShape: ").append(e.shape == null ? SHAPE_NONE : e.shape).append('\n');
            sb.append("versionCode: ").append(e.versionCode).append('\n');
            sb.append("iconCrc: ").append(String.format(Locale.ROOT, "%08x", e.iconCrc & 0xffffffffL)).append('\n');
            if (e.notifications != null) sb.append("notifications: ").append(e.notifications ? "granted" : "denied").append('\n');
            if (e.push != null) sb.append("push: ").append(e.push ? "yes" : "no").append('\n');
            sb.append("categories:\n\tandroid.intent.category.LAUNCHER\n\n");
        }
        return sb.toString();
    }

    /**
     * Where an adaptive icon's layers are drawn on a size x size canvas: each layer is 108dp, of which Android shows
     * the inner 72dp through its mask, so the 72dp viewport fills the canvas and the layer overhangs by a quarter of
     * the size on every side. No mask is applied: LordOS draws its own squircle over the full-bleed square, and the
     * logo keeps the proportion it has on Android (approved mockup docs/mockups/android-ux-5-icons.png).
     * Returns {left, top, right, bottom}.
     */
    public static int[] adaptiveLayerBounds(int size) {
        int inset = size / 4;
        return new int[] { -inset, -inset, size + inset, size + inset };
    }

    /**
     * Where a legacy icon of w x h goes on a size x size canvas: scaled to fit, centred, aspect kept, transparent
     * around it (LordOS puts it on its plate inside the safe zone). w or h ≤ 0 → the whole canvas.
     * Returns {left, top, right, bottom}.
     */
    public static int[] legacyBounds(int w, int h, int size) {
        if (w <= 0 || h <= 0) return new int[] { 0, 0, size, size };
        double s = Math.min((double) size / w, (double) size / h);
        int dw = Math.max(1, (int) Math.round(w * s)), dh = Math.max(1, (int) Math.round(h * s));
        int x = (size - dw) / 2, y = (size - dh) / 2;
        return new int[] { x, y, x + dw, y + dh };
    }

    /** A file in the export folder that the exporter owns: "<package>.png" for a valid package. */
    public static String iconFileName(String pkg) {
        return packageOk(pkg) ? pkg + ".png" : null;
    }

    /** The package of an icon file name, or null if it is not one of ours. */
    public static String packageOfIconFile(String name) {
        if (name == null || !name.endsWith(".png")) return null;
        String p = name.substring(0, name.length() - 4);
        return packageOk(p) ? p : null;
    }
}
