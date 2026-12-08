package org.lordos.share;

import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.List;

/**
 * The outbox of "Share → LordOS" (LordOSShareTarget), read on the host by lord-droid's supervisor
 * (android/launcher/received.c, share_outbox_index in share.c). A batch is a folder of the outbox named by 32 lowercase
 * hex characters, filled as ".tmp-<id>" and renamed only when complete; in it, the files "0".."19" and, last, "index":
 *
 *   lordos-share-out 1
 *   <i>\t<display name>        one line per file, i without leading zeros
 *
 * The display name is what the sending app called the file; here only the characters that would break the line
 * format go (tab, CR, LF, NUL) and it is cut to RAW_NAME_MAX bytes. The host cleans it fully (share_name_clean), and is
 * the only place that decides the final name.
 */
public final class OutboxIndex {
    private OutboxIndex() {}

    public static final String MAGIC = "lordos-share-out 1";
    public static final String INDEX = "index";
    public static final int RAW_NAME_MAX = 1024;

    /** A display name safe for one index line. */
    public static String lineSafe(String name) {
        if (name == null) return "";
        StringBuilder b = new StringBuilder();
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (c != '\t' && c != '\n' && c != '\r' && c != 0) b.append(c);
        }
        String s = b.toString();
        byte[] u = s.getBytes(StandardCharsets.UTF_8);
        if (u.length <= RAW_NAME_MAX) return s;
        int cut = RAW_NAME_MAX;
        while (cut > 0 && (u[cut] & 0xC0) == 0x80) cut--;   /* never inside a UTF-8 sequence */
        return new String(u, 0, cut, StandardCharsets.UTF_8);
    }

    /** The index text for the files 0..names.size()-1 (at most ShareRules.FILES_MAX). */
    public static String render(List<String> names) {
        if (names.size() > ShareRules.FILES_MAX) throw new IllegalArgumentException("too many files");
        StringBuilder b = new StringBuilder(MAGIC).append('\n');
        for (int i = 0; i < names.size(); i++) b.append(i).append('\t').append(lineSafe(names.get(i))).append('\n');
        return b.toString();
    }

    /** A new batch id: 128 random bits as 32 lowercase hex characters. */
    public static String newId(SecureRandom r) {
        byte[] b = new byte[16];
        r.nextBytes(b);
        StringBuilder s = new StringBuilder();
        for (byte x : b) s.append(Character.forDigit((x >> 4) & 15, 16)).append(Character.forDigit(x & 15, 16));
        return s.toString();
    }
}
