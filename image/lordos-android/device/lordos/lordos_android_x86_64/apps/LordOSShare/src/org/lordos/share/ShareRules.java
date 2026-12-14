package org.lordos.share;

import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;
import java.util.TreeSet;

/**
 * The pure parts of LordOSShare and LordOSShareTarget, with no Android classes so they are unit tested on the host
 * (tests/src/.../ShareRulesTest.java). The wire contract is docs/proto/android-share-dnd.md §9; the host's side of
 * the same rules is android/launcher/share.c (lord-droid) and lord-server. Neither side trusts the other's checks.
 */
public final class ShareRules {
    private ShareRules() {}

    /** Our provider's authority: content://org.lordos.share/<drop-id>/<name>. */
    public static final String AUTHORITY = "org.lordos.share";
    /** The drop folders, as Android sees ~/Android/From LordOS/ (the person's shared folder is /sdcard/LordOS). */
    public static final String DROPS = "/storage/emulated/0/LordOS/From LordOS";
    public static final String MANIFEST = ".lordos-share";
    public static final String MANIFEST_MAGIC = "lordos-share 1";
    public static final int MANIFEST_MAX_BYTES = 64 * 1024;

    /** Broadcast interface (ShareReceiver, not exported: only root and the system uid reach it). */
    public static final String ACTION_SHARE = "org.lordos.share.action.SHARE";
    public static final String ACTION_TARGETS = "org.lordos.share.action.TARGETS";
    public static final String EXTRA_PACKAGE = "PACKAGE";
    public static final String EXTRA_DROP = "DROP";
    public static final String EXTRA_TYPES = "TYPES";
    /** The result data lord-droid needs before it trusts the result code (share.h SHARE_RESULT_MAGIC). */
    public static final String RESULT_MAGIC = "lordos-share 1";
    public static final String TARGETS_MAGIC = "lordos-share-targets 1";

    /** Result codes = `share`'s exit codes (§9). */
    public static final int RESULT_OK = 0;
    public static final int RESULT_FAILED = 1;
    public static final int RESULT_ARGS = 2;
    public static final int RESULT_NO_HANDLER = 4;

    public static final int PKG_MAX = 200;
    public static final int DROP_ID_LEN = 32;
    public static final int FILES_MAX = 20;
    public static final int TYPES_MAX = 8;
    public static final int TARGETS_MAX = 64;
    public static final int NAME_MAX_BYTES = 255;
    public static final long FILE_MAX = 2L << 30;
    public static final long TOTAL_MAX = 4L << 30;

    /** Shared text (Share -> LordOS with EXTRA_TEXT and no stream) becomes one .txt file in ~/Android/Received. */
    public static final int TEXT_MAX_BYTES = 1 << 20;
    public static final String TEXT_DEFAULT_NAME = "Shared text";
    private static final int TEXT_NAME_MAX_CHARS = 60;

    /**
     * The file name for shared text: the share's subject (EXTRA_SUBJECT) when it has one, on one line, at most 60
     * characters, else "Shared text"; always ending in ".txt". The host cleans every name again (share_name_clean).
     */
    public static String textFileName(String subject) {
        String n = subject == null ? "" : subject;
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < n.length() && b.length() < TEXT_NAME_MAX_CHARS; ) {
            int c = n.codePointAt(i);
            i += Character.charCount(c);
            if (c < 0x20 || c == 0x7f || c == '/' || c == '\\' || (c >= 0x80 && c < 0xa0)) c = ' ';
            if (c == ' ' && (b.length() == 0 || b.charAt(b.length() - 1) == ' ')) continue;
            b.appendCodePoint(c);
        }
        String t = b.toString().trim();
        while (t.startsWith(".")) t = t.substring(1).trim();
        if (t.isEmpty()) t = TEXT_DEFAULT_NAME;
        if (!t.toLowerCase(java.util.Locale.ROOT).endsWith(".txt")) t = t + ".txt";
        return t;
    }

    /** The text as UTF-8, cut at TEXT_MAX_BYTES on a character boundary; null when there is no text. */
    public static byte[] textBytes(CharSequence text) {
        if (text == null || text.length() == 0) return null;
        byte[] all = text.toString().getBytes(StandardCharsets.UTF_8);
        if (all.length <= TEXT_MAX_BYTES) return all;
        int n = TEXT_MAX_BYTES;
        while (n > 0 && (all[n] & 0xC0) == 0x80) n--;
        return java.util.Arrays.copyOf(all, n);
    }

    /** Our own packages: never offered as a share target of a LordOS drop. */
    public static final String SELF = "org.lordos.share";
    public static final String TARGET_SELF = "org.lordos.share.target";

    /** Intent constants this class needs (Intent's values; the Android code checks they match). */
    public static final String ACTION_SEND = "android.intent.action.SEND";
    public static final String ACTION_SEND_MULTIPLE = "android.intent.action.SEND_MULTIPLE";
    public static final int FLAG_GRANT_READ_URI_PERMISSION = 0x00000001;
    public static final int FLAG_ACTIVITY_NEW_TASK = 0x10000000;

    /** The host's package grammar (share_pkg_ok): two or more dot-separated [A-Za-z][A-Za-z0-9_]*, 3..PKG_MAX. */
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

    /** Exactly 32 lowercase hex characters (lord-server's random id), never a path. */
    public static boolean dropIdOk(String s) {
        if (s == null || s.length() != DROP_ID_LEN) return false;
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
        }
        return true;
    }

    private static boolean mimeFirst(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
    private static boolean mimeRest(char c) { return mimeFirst(c) || "!#$&^_.+-".indexOf(c) >= 0; }

    /** [a-z0-9][a-z0-9!#$&^_.+-]{0,126}/[a-z0-9][a-z0-9!#$&^_.+-]{0,126} (§9). */
    public static boolean mimeOk(String s) {
        if (s == null) return false;
        int slash = s.indexOf('/');
        if (slash < 1 || slash > 127 || s.length() - slash - 1 < 1 || s.length() - slash - 1 > 127) return false;
        for (int i = 0; i < s.length(); i++) {
            char c = s.charAt(i);
            if (i == slash) continue;
            boolean first = i == 0 || i == slash + 1;
            if (first ? !mimeFirst(c) : !mimeRest(c)) return false;
        }
        return true;
    }

    /**
     * A name of the manifest: a file directly in the drop folder. Not empty, at most NAME_MAX_BYTES of UTF-8, no '/',
     * no NUL or other control character, not starting with '.' (so never "." or ".." or the manifest itself).
     */
    public static boolean nameOk(String n) {
        if (n == null || n.isEmpty() || n.charAt(0) == '.') return false;
        if (n.getBytes(StandardCharsets.UTF_8).length > NAME_MAX_BYTES) return false;
        for (int i = 0; i < n.length(); i++) {
            char c = n.charAt(i);
            if (c == '/' || c < 0x20 || c == 0x7f || (c >= 0x80 && c <= 0x9f)) return false;
            if (Character.isSurrogate(c)) {                 /* only well-formed pairs */
                if (!Character.isHighSurrogate(c) || i + 1 >= n.length() || !Character.isLowSurrogate(n.charAt(i + 1)))
                    return false;
                i++;
            }
        }
        return true;
    }

    /** One line of the manifest. */
    public static final class Entry {
        public final String mime, name;

        public Entry(String mime, String name) {
            this.mime = mime;
            this.name = name;
        }
    }

    /**
     * The untrusted `.lordos-share` manifest (§9): "lordos-share 1", then 1 to FILES_MAX lines "<mime>\t<name>", each
     * ending with '\n'; MIME grammar, name rules, each name once. Throws IllegalArgumentException when anything is off:
     * a bad manifest refuses the whole share.
     */
    public static List<Entry> parseManifest(byte[] b) {
        if (b == null || b.length > MANIFEST_MAX_BYTES) throw new IllegalArgumentException("manifest size");
        String s = decodeStrict(b);
        if (!s.endsWith("\n")) throw new IllegalArgumentException("manifest not ended");
        String[] lines = s.substring(0, s.length() - 1).split("\n", -1);
        if (lines.length < 2 || !MANIFEST_MAGIC.equals(lines[0])) throw new IllegalArgumentException("manifest header");
        if (lines.length - 1 > FILES_MAX) throw new IllegalArgumentException("too many files");
        List<Entry> out = new ArrayList<>();
        Set<String> seen = new LinkedHashSet<>();
        for (int i = 1; i < lines.length; i++) {
            String l = lines[i];
            int tab = l.indexOf('\t');
            if (tab < 0) throw new IllegalArgumentException("manifest line");
            String mime = l.substring(0, tab), name = l.substring(tab + 1);
            if (!mimeOk(mime) || !nameOk(name) || !seen.add(name)) throw new IllegalArgumentException("manifest entry");
            out.add(new Entry(mime, name));
        }
        return Collections.unmodifiableList(out);
    }

    private static String decodeStrict(byte[] b) {
        try {
            return StandardCharsets.UTF_8.newDecoder()
                    .onMalformedInput(java.nio.charset.CodingErrorAction.REPORT)
                    .onUnmappableCharacter(java.nio.charset.CodingErrorAction.REPORT)
                    .decode(java.nio.ByteBuffer.wrap(b)).toString();
        } catch (java.nio.charset.CharacterCodingException e) {
            throw new IllegalArgumentException("manifest not UTF-8");
        }
    }

    /** The entry of the manifest with that name, or null. */
    public static Entry find(List<Entry> entries, String name) {
        for (Entry e : entries) if (e.name.equals(name)) return e;
        return null;
    }

    /**
     * The provider's path check. path segments of content://org.lordos.share/<drop>/<name> → {drop, name}, or null.
     * Exactly two segments, a drop id and a name that passes nameOk (so no "..", no '/', no leading dot).
     */
    public static String[] parseUriPath(List<String> segments) {
        if (segments == null || segments.size() != 2) return null;
        String drop = segments.get(0), name = segments.get(1);
        return dropIdOk(drop) && nameOk(name) ? new String[] { drop, name } : null;
    }

    /** The folder of a drop: DROPS/<drop>; null for a bad id. */
    public static String dropDir(String drop) {
        return dropIdOk(drop) ? DROPS + "/" + drop : null;
    }

    /**
     * A file's canonical path (links and ".." resolved by the filesystem) must be exactly base/drop/name, with base the
     * canonical form of DROPS: a link anywhere on the way, or a name that resolves elsewhere, refuses it.
     */
    public static boolean canonicalInDrop(String canonicalBase, String drop, String name, String canonical) {
        if (canonicalBase == null || canonical == null || !dropIdOk(drop) || !nameOk(name)) return false;
        return canonical.equals(canonicalBase + "/" + drop + "/" + name);
    }

    /** The Intent's type for those MIME types: the one type, "major/*" when the majors agree, else "*\/*". */
    public static String commonType(List<String> mimes) {
        if (mimes == null || mimes.isEmpty()) return "*/*";
        String first = mimes.get(0);
        boolean same = true, sameMajor = true;
        String major = first.substring(0, first.indexOf('/'));
        for (String m : mimes) {
            same &= m.equals(first);
            sameMajor &= m.startsWith(major + "/");
        }
        return same ? first : sameMajor ? major + "/*" : "*/*";
    }

    /** What ShareReceiver starts: a SEND (one file) or SEND_MULTIPLE, for exactly one package, read grants only. */
    public static final class Plan {
        public final String action, type, targetPackage;
        public final List<String> names;
        public final int flags;

        Plan(String action, String type, String targetPackage, List<String> names, int flags) {
            this.action = action;
            this.type = type;
            this.targetPackage = targetPackage;
            this.names = names;
            this.flags = flags;
        }
    }

    /** The plan for a drop, or null when the package is ours or bad, or the manifest is empty. */
    public static Plan plan(String pkg, List<Entry> entries) {
        if (!packageOk(pkg) || SELF.equals(pkg) || TARGET_SELF.equals(pkg) || entries == null || entries.isEmpty()
                || entries.size() > FILES_MAX) return null;
        List<String> mimes = new ArrayList<>(), names = new ArrayList<>();
        for (Entry e : entries) {
            mimes.add(e.mime);
            names.add(e.name);
        }
        String action = entries.size() == 1 ? ACTION_SEND : ACTION_SEND_MULTIPLE;
        /* never WRITE, never PERSISTABLE or PREFIX grants: read access to these URIs, for this package, while its
         * activity lives */
        return new Plan(action, commonType(mimes), pkg, Collections.unmodifiableList(names),
                FLAG_GRANT_READ_URI_PERMISSION | FLAG_ACTIVITY_NEW_TASK);
    }

    /** The share-targets types: 1 to TYPES_MAX, each by the grammar; null otherwise. */
    public static List<String> types(String[] t) {
        if (t == null || t.length < 1 || t.length > TYPES_MAX) return null;
        List<String> out = new ArrayList<>();
        for (String s : t) {
            if (!mimeOk(s)) return null;
            out.add(s);
        }
        return out;
    }

    /** share-targets: the packages in every set (one set a type), ours removed, grammar-checked, sorted, ≤ TARGETS_MAX. */
    public static List<String> intersect(List<Set<String>> perType) {
        List<String> out = new ArrayList<>();
        if (perType == null || perType.isEmpty()) return out;
        TreeSet<String> all = new TreeSet<>(perType.get(0));
        for (Set<String> s : perType) all.retainAll(s);
        for (String p : all) {
            if (out.size() >= TARGETS_MAX) break;
            if (packageOk(p) && !SELF.equals(p) && !TARGET_SELF.equals(p)) out.add(p);
        }
        return out;
    }

    /** The result data of share-targets: TARGETS_MAGIC, then one package a line. */
    public static String targetsData(List<String> pkgs) {
        StringBuilder b = new StringBuilder(TARGETS_MAGIC);
        for (String p : pkgs) b.append('\n').append(p);
        return b.toString();
    }

    /** The provider removes a copy on close only when the app read at least size bytes and reached the last one. */
    public static boolean readToEnd(long size, long served, boolean reachedEnd) {
        return size >= 0 && served >= size && (reachedEnd || size == 0);
    }

    /** A stream "Share → LordOS" accepts: content:// only (never file://), never our own provider. */
    public static boolean streamOk(String scheme, String authority) {
        return "content".equals(scheme) && authority != null && !authority.isEmpty() && !AUTHORITY.equals(authority);
    }
}
