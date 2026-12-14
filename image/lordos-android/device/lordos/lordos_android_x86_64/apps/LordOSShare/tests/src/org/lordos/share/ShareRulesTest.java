package org.lordos.share;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

import org.junit.Test;

/** The rules must stay those of docs/proto/android-share-dnd.md §9 and of the host (tests/share_test.c). */
public class ShareRulesTest {
    private static final String ID = "0123456789abcdef0123456789abcdef";

    private static byte[] b(String s) {
        return s.getBytes(StandardCharsets.UTF_8);
    }

    private static void refused(String manifest) {
        try {
            ShareRules.parseManifest(b(manifest));
            fail("accepted: " + manifest);
        } catch (IllegalArgumentException expected) {
        }
    }

    @Test
    public void sharedText() {
        assertEquals("Shared text.txt", ShareRules.textFileName(null));
        assertEquals("Shared text.txt", ShareRules.textFileName("  \n\t "));
        assertEquals("Meeting notes.txt", ShareRules.textFileName("Meeting\nnotes"));
        assertEquals("a b.txt", ShareRules.textFileName("a/b"));
        assertEquals("hidden.txt", ShareRules.textFileName("..hidden"));
        assertEquals("list.TXT", ShareRules.textFileName("list.TXT"));
        String longName = ShareRules.textFileName("x".repeat(300));
        assertEquals(64, longName.length());
        assertNull(ShareRules.textBytes(null));
        assertNull(ShareRules.textBytes(""));
        assertArrayEquals(b("https://lordos.org/"), ShareRules.textBytes("https://lordos.org/"));
        /* cut on a character boundary: never half of a two-byte character */
        String big = "\u00e9".repeat(ShareRules.TEXT_MAX_BYTES);
        byte[] cut = ShareRules.textBytes(big);
        assertTrue(cut.length <= ShareRules.TEXT_MAX_BYTES);
        assertEquals(0, cut.length % 2);
    }

    @Test
    public void packages() {
        assertTrue(ShareRules.packageOk("org.telegram.messenger"));
        assertTrue(ShareRules.packageOk("com.Example_1.app"));
        assertFalse(ShareRules.packageOk("single"));
        assertFalse(ShareRules.packageOk("a..b"));
        assertFalse(ShareRules.packageOk("a.b."));
        assertFalse(ShareRules.packageOk("a.1b"));
        assertFalse(ShareRules.packageOk("a.b;reboot"));
        assertFalse(ShareRules.packageOk(null));
        char[] big = new char[201];
        Arrays.fill(big, 'a');
        big[1] = '.';
        assertFalse(ShareRules.packageOk(new String(big)));
        assertTrue(ShareRules.packageOk(new String(big, 0, 200)));
    }

    @Test
    public void dropIds() {
        assertTrue(ShareRules.dropIdOk(ID));
        assertFalse(ShareRules.dropIdOk(ID.toUpperCase()));
        assertFalse(ShareRules.dropIdOk(ID.substring(1)));
        assertFalse(ShareRules.dropIdOk(ID + "0"));
        assertFalse(ShareRules.dropIdOk("../../../../../../../../data/x"));
        assertFalse(ShareRules.dropIdOk(null));
        assertEquals(ShareRules.DROPS + "/" + ID, ShareRules.dropDir(ID));
        assertNull(ShareRules.dropDir(".."));
    }

    @Test
    public void mimes() {
        assertTrue(ShareRules.mimeOk("image/png"));
        assertTrue(ShareRules.mimeOk("application/vnd.oasis.opendocument.text"));
        assertTrue(ShareRules.mimeOk("text/x-c++src"));
        assertFalse(ShareRules.mimeOk("image/*"));
        assertFalse(ShareRules.mimeOk("*/*"));
        assertFalse(ShareRules.mimeOk("Image/png"));
        assertFalse(ShareRules.mimeOk("image"));
        assertFalse(ShareRules.mimeOk("image/"));
        assertFalse(ShareRules.mimeOk("/png"));
        assertFalse(ShareRules.mimeOk("image/png/x"));
        assertFalse(ShareRules.mimeOk("image/png,text/plain"));
        assertFalse(ShareRules.mimeOk("-image/png"));
        assertFalse(ShareRules.mimeOk(null));
        char[] a = new char[127];
        Arrays.fill(a, 'a');
        String p = new String(a);
        assertTrue(ShareRules.mimeOk(p + "/" + p));
        assertFalse(ShareRules.mimeOk(p + "a/" + p));
        assertFalse(ShareRules.mimeOk(p + "/" + p + "a"));
    }

    @Test
    public void names() {
        assertTrue(ShareRules.nameOk("photo.jpg"));
        assertTrue(ShareRules.nameOk("Résumé – 日本語 🎉.pdf"));
        assertTrue(ShareRules.nameOk("a..b"));
        assertFalse(ShareRules.nameOk(""));
        assertFalse(ShareRules.nameOk("."));
        assertFalse(ShareRules.nameOk(".."));
        assertFalse(ShareRules.nameOk("../x"));
        assertFalse(ShareRules.nameOk("a/b"));
        assertFalse(ShareRules.nameOk(".lordos-share"));
        assertFalse(ShareRules.nameOk(".hidden"));
        assertFalse(ShareRules.nameOk("a\nb"));
        assertFalse(ShareRules.nameOk("a\u0000b"));
        assertFalse(ShareRules.nameOk("a\u0085b"));
        assertFalse(ShareRules.nameOk("bad\uD800"));
        assertFalse(ShareRules.nameOk(null));
        char[] big = new char[256];
        Arrays.fill(big, 'x');
        assertFalse(ShareRules.nameOk(new String(big)));
        assertTrue(ShareRules.nameOk(new String(big, 0, 255)));
        char[] wide = new char[86];
        Arrays.fill(wide, '語');                         /* 3 bytes each: 258 bytes */
        assertFalse(ShareRules.nameOk(new String(wide)));
    }

    @Test
    public void manifest() {
        List<ShareRules.Entry> e = ShareRules.parseManifest(b("lordos-share 1\nimage/png\tphoto 1.png\napplication/pdf\tdoc.pdf\n"));
        assertEquals(2, e.size());
        assertEquals("image/png", e.get(0).mime);
        assertEquals("photo 1.png", e.get(0).name);
        assertEquals("doc.pdf", ShareRules.find(e, "doc.pdf").name);
        assertNull(ShareRules.find(e, "other"));
        StringBuilder twenty = new StringBuilder("lordos-share 1\n");
        for (int i = 0; i < 20; i++) twenty.append("text/plain\tf").append(i).append('\n');
        assertEquals(20, ShareRules.parseManifest(b(twenty.toString())).size());
        refused(twenty + "text/plain\tf20\n");             /* 21 */
        refused("lordos-share 1\n");                         /* no file */
        refused("lordos-share 2\nimage/png\ta\n");
        refused("lordos-share 1\nimage/png\ta");             /* cut */
        refused("lordos-share 1\nimage/png a\n");            /* no tab */
        refused("lordos-share 1\nimage/*\ta\n");
        refused("lordos-share 1\nimage/png\t../a\n");
        refused("lordos-share 1\nimage/png\t.lordos-share\n");
        refused("lordos-share 1\nimage/png\ta/b\n");
        refused("lordos-share 1\nimage/png\ta\nimage/png\ta\n");   /* twice */
        refused("lordos-share 1\nimage/png\ta\n\n");
        refused("lordos-share 1\r\nimage/png\ta\n");
        try {
            ShareRules.parseManifest(new byte[] { 'l', (byte) 0xff, '\n' });
            fail("bad UTF-8 accepted");
        } catch (IllegalArgumentException expected) {
        }
        try {
            ShareRules.parseManifest(new byte[ShareRules.MANIFEST_MAX_BYTES + 1]);
            fail("too large accepted");
        } catch (IllegalArgumentException expected) {
        }
        try {
            ShareRules.parseManifest(null);
            fail("null accepted");
        } catch (IllegalArgumentException expected) {
        }
    }

    @Test
    public void providerPaths() {
        assertArrayEquals(new String[] { ID, "photo.jpg" }, ShareRules.parseUriPath(Arrays.asList(ID, "photo.jpg")));
        assertNull(ShareRules.parseUriPath(Arrays.asList(ID)));
        assertNull(ShareRules.parseUriPath(Arrays.asList(ID, "a", "b")));
        assertNull(ShareRules.parseUriPath(Arrays.asList("..", "etc")));
        assertNull(ShareRules.parseUriPath(Arrays.asList(ID, "..")));
        assertNull(ShareRules.parseUriPath(Arrays.asList(ID, "../../../../data/system/x")));
        assertNull(ShareRules.parseUriPath(Arrays.asList(ID, ".lordos-share")));
        assertNull(ShareRules.parseUriPath(Arrays.asList("0123456789abcdef0123456789abcde/", "a")));
        assertNull(ShareRules.parseUriPath(null));

        String base = "/storage/emulated/0/LordOS/From LordOS";
        assertTrue(ShareRules.canonicalInDrop(base, ID, "a.png", base + "/" + ID + "/a.png"));
        /* a link in the drop (or the drop itself a link) resolves elsewhere: refused */
        assertFalse(ShareRules.canonicalInDrop(base, ID, "a.png", "/data/system/users/0.xml"));
        assertFalse(ShareRules.canonicalInDrop(base, ID, "a.png", base + "/" + ID + "/b.png"));
        assertFalse(ShareRules.canonicalInDrop(base, ID, "a.png", base + "/ffffffffffffffffffffffffffffffff/a.png"));
        assertFalse(ShareRules.canonicalInDrop(base, ID, "../a.png", base + "/a.png"));
        assertFalse(ShareRules.canonicalInDrop(base, "x", "a.png", base + "/x/a.png"));
        assertFalse(ShareRules.canonicalInDrop(null, ID, "a.png", base + "/" + ID + "/a.png"));
        assertFalse(ShareRules.canonicalInDrop(base, ID, "a.png", null));
    }

    @Test
    public void planGrantsOnlyToTheTarget() {
        List<ShareRules.Entry> one = ShareRules.parseManifest(b("lordos-share 1\nimage/png\ta.png\n"));
        ShareRules.Plan p = ShareRules.plan("org.telegram.messenger", one);
        assertNotNull(p);
        assertEquals("org.telegram.messenger", p.targetPackage);
        assertEquals(ShareRules.ACTION_SEND, p.action);
        assertEquals("image/png", p.type);
        assertEquals(Collections.singletonList("a.png"), p.names);
        /* read only: no write (0x2), persistable (0x40) or prefix (0x80) grant */
        assertEquals(ShareRules.FLAG_GRANT_READ_URI_PERMISSION | ShareRules.FLAG_ACTIVITY_NEW_TASK, p.flags);
        assertEquals(0, p.flags & (0x2 | 0x40 | 0x80));

        List<ShareRules.Entry> two = ShareRules.parseManifest(b("lordos-share 1\nimage/png\ta.png\nimage/jpeg\tb.jpg\n"));
        ShareRules.Plan m = ShareRules.plan("com.example.mail", two);
        assertEquals(ShareRules.ACTION_SEND_MULTIPLE, m.action);
        assertEquals("image/*", m.type);
        assertEquals(Arrays.asList("a.png", "b.jpg"), m.names);
        assertEquals("com.example.mail", m.targetPackage);

        assertNull(ShareRules.plan("bad pkg", one));
        assertNull(ShareRules.plan(null, one));
        assertNull(ShareRules.plan(ShareRules.SELF, one));
        assertNull(ShareRules.plan(ShareRules.TARGET_SELF, one));
        assertNull(ShareRules.plan("a.b", new ArrayList<>()));
        assertNull(ShareRules.plan("a.b", null));
    }

    @Test
    public void commonTypes() {
        assertEquals("image/png", ShareRules.commonType(Arrays.asList("image/png", "image/png")));
        assertEquals("image/*", ShareRules.commonType(Arrays.asList("image/png", "image/jpeg")));
        assertEquals("*/*", ShareRules.commonType(Arrays.asList("image/png", "application/pdf")));
        assertEquals("*/*", ShareRules.commonType(Arrays.asList("image/png", "imagex/png")));
        assertEquals("*/*", ShareRules.commonType(new ArrayList<>()));
    }

    @Test
    public void targets() {
        assertEquals(Collections.singletonList("image/png"), ShareRules.types(new String[] { "image/png" }));
        assertNull(ShareRules.types(new String[0]));
        assertNull(ShareRules.types(null));
        assertNull(ShareRules.types(new String[] { "image/png", "*/*" }));
        String[] nine = new String[9];
        Arrays.fill(nine, "text/plain");
        assertNull(ShareRules.types(nine));
        assertEquals(8, ShareRules.types(Arrays.copyOf(nine, 8)).size());

        Set<String> a = new HashSet<>(Arrays.asList("org.telegram.messenger", "com.example.mail", ShareRules.TARGET_SELF,
                "bad pkg", "com.k9"));
        Set<String> b = new HashSet<>(Arrays.asList("com.example.mail", "org.telegram.messenger", ShareRules.TARGET_SELF,
                "bad pkg"));
        List<String> both = ShareRules.intersect(Arrays.asList(a, b));
        assertEquals(Arrays.asList("com.example.mail", "org.telegram.messenger"), both);
        assertEquals("lordos-share-targets 1\ncom.example.mail\norg.telegram.messenger", ShareRules.targetsData(both));
        assertEquals("lordos-share-targets 1", ShareRules.targetsData(new ArrayList<>()));
        assertTrue(ShareRules.intersect(new ArrayList<>()).isEmpty());
        Set<String> many = new HashSet<>();
        for (int i = 0; i < 100; i++) many.add("org.app" + i + ".x");
        assertEquals(ShareRules.TARGETS_MAX, ShareRules.intersect(Collections.singletonList(many)).size());
    }

    @Test
    public void removeAfterRead() {
        assertTrue(ShareRules.readToEnd(100, 100, true));
        assertTrue(ShareRules.readToEnd(100, 140, true));     /* some bytes twice */
        assertFalse(ShareRules.readToEnd(100, 40, true));     /* a peek at the end only */
        assertFalse(ShareRules.readToEnd(100, 100, false));   /* never reached the last byte */
        assertFalse(ShareRules.readToEnd(100, 0, false));     /* opened and closed (a preview's size check) */
        assertTrue(ShareRules.readToEnd(0, 0, false));
    }

    @Test
    public void streams() {
        assertTrue(ShareRules.streamOk("content", "com.whatsapp.provider.media"));
        assertFalse(ShareRules.streamOk("file", ""));
        assertFalse(ShareRules.streamOk("file", null));
        assertFalse(ShareRules.streamOk("content", ShareRules.AUTHORITY));
        assertFalse(ShareRules.streamOk("content", null));
        assertFalse(ShareRules.streamOk("http", "example.org"));
        assertFalse(ShareRules.streamOk(null, "x"));
    }

    @Test
    public void outboxIndex() {
        assertEquals("lordos-share-out 1\n0\tphoto.jpg\n1\tab\n", OutboxIndex.render(Arrays.asList("photo.jpg", "a\tb\n\r")));
        assertEquals("lordos-share-out 1\n", OutboxIndex.render(new ArrayList<>()));
        assertEquals("", OutboxIndex.lineSafe(null));
        StringBuilder big = new StringBuilder();
        for (int i = 0; i < 400; i++) big.append('語');
        String cut = OutboxIndex.lineSafe(big.toString());
        assertTrue(cut.getBytes(StandardCharsets.UTF_8).length <= OutboxIndex.RAW_NAME_MAX);
        assertEquals(341, cut.length());                   /* cut at a character, never inside one */
        List<String> many = new ArrayList<>();
        for (int i = 0; i < 21; i++) many.add("f");
        try {
            OutboxIndex.render(many);
            fail("21 files accepted");
        } catch (IllegalArgumentException expected) {
        }
        String id = OutboxIndex.newId(new SecureRandom());
        assertTrue(ShareRules.dropIdOk(id));               /* the host takes batches by the drop-id grammar */
    }
}
