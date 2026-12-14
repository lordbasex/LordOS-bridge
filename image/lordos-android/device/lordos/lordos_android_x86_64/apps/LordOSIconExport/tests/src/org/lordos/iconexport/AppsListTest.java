package org.lordos.iconexport;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import java.util.Arrays;

import org.junit.Test;

/** The list text must stay what lord-droid-wm parses (tests/droidwm_test.c, t_export_list, holds the host's side). */
public class AppsListTest {
    @Test
    public void packages() {
        assertTrue(AppsList.packageOk("org.fdroid.fdroid"));
        assertTrue(AppsList.packageOk("com.Example_1.app"));
        assertFalse(AppsList.packageOk("single"));
        assertFalse(AppsList.packageOk("a..b"));
        assertFalse(AppsList.packageOk("a.b."));
        assertFalse(AppsList.packageOk("a.1b"));
        assertFalse(AppsList.packageOk("a.b/../x"));
        assertFalse(AppsList.packageOk(null));
        char[] big = new char[201];
        Arrays.fill(big, 'a');
        big[1] = '.';
        assertFalse(AppsList.packageOk(new String(big)));
        assertEquals("a.b.png", AppsList.iconFileName("a.b"));
        assertNull(AppsList.iconFileName("../x"));
        assertEquals("a.b", AppsList.packageOfIconFile("a.b.png"));
        assertNull(AppsList.packageOfIconFile("apps.list"));
        assertNull(AppsList.packageOfIconFile(".a.b.png.tmp"));
    }

    @Test
    public void labels() {
        assertEquals("F-Droid", AppsList.cleanLabel("  F-Droid \n", "org.fdroid.fdroid"));
        assertEquals("abpackageName: x.y", AppsList.cleanLabel("a\nb\rpackageName: x.y", "p.q"));
        assertEquals("evilgnp.exe", AppsList.cleanLabel("evil‮gnp.exe", "x.y"));
        assertEquals("ab", AppsList.cleanLabel("a b", "x.y"));
        assertEquals("fdroid", AppsList.cleanLabel("", "org.fdroid.fdroid"));
        assertEquals("Café ✓", AppsList.cleanLabel("Café ✓", "x.y"));
        StringBuilder sb = new StringBuilder();
        for (int i = 0; i < 200; i++) sb.append('✓');
        String l = AppsList.cleanLabel(sb, "x.y");
        assertTrue(l.getBytes(java.nio.charset.StandardCharsets.UTF_8).length <= AppsList.LABEL_MAX_BYTES);
        assertEquals(0, l.getBytes(java.nio.charset.StandardCharsets.UTF_8).length % 3);
    }

    @Test
    public void list() {
        String t = AppsList.render(Arrays.asList(
                new AppsList.Entry("org.fossify.notes", "org.fossify.notes.MainActivity", "Notes\nName: x",
                        AppsList.SHAPE_LEGACY, 7, 0x1234L),
                new AppsList.Entry("org.fdroid.fdroid", "org.fdroid.fdroid.views.main.MainActivity", "F-Droid",
                        AppsList.SHAPE_ADAPTIVE, 1021050, 0xdeadbeefL),
                new AppsList.Entry("bad name", "x", "Bad", null, 0, 0),
                new AppsList.Entry("org.fdroid.fdroid", "Other", "Dup", null, 0, 0)));
        assertTrue(t.startsWith(AppsList.MAGIC));
        assertEquals(AppsList.MAGIC
                + "Name: F-Droid\npackageName: org.fdroid.fdroid\nactivity: org.fdroid.fdroid.views.main.MainActivity\n"
                + "iconShape: adaptive\nversionCode: 1021050\niconCrc: deadbeef\n"
                + "categories:\n\tandroid.intent.category.LAUNCHER\n\n"
                + "Name: NotesName: x\npackageName: org.fossify.notes\nactivity: org.fossify.notes.MainActivity\n"
                + "iconShape: legacy\nversionCode: 7\niconCrc: 00001234\n"
                + "categories:\n\tandroid.intent.category.LAUNCHER\n\n", t);
    }

    @Test
    public void notificationsAndPush() {
        String t = AppsList.render(Arrays.asList(
                new AppsList.Entry("org.thoughtcrime.securesms", "x.Main", "Signal", AppsList.SHAPE_ADAPTIVE, 5, 1,
                        true, true),
                new AppsList.Entry("org.videolan.vlc", "x.Main", "VLC", AppsList.SHAPE_LEGACY, 6, 2, false, false),
                new AppsList.Entry("com.unknown.app", "x.Main", "U", AppsList.SHAPE_NONE, 7, 3, null, null)));
        assertTrue(t.contains("packageName: org.thoughtcrime.securesms\nactivity: x.Main\niconShape: adaptive\n"
                + "versionCode: 5\niconCrc: 00000001\nnotifications: granted\npush: yes\ncategories:\n"));
        assertTrue(t.contains("packageName: org.videolan.vlc\nactivity: x.Main\niconShape: legacy\nversionCode: 6\n"
                + "iconCrc: 00000002\nnotifications: denied\npush: no\ncategories:\n"));
        assertTrue(t.contains("packageName: com.unknown.app\nactivity: x.Main\niconShape: none\nversionCode: 7\n"
                + "iconCrc: 00000003\ncategories:\n"));
    }

    @Test
    public void geometry() {
        assertArrayEquals(new int[] { -64, -64, 320, 320 }, AppsList.adaptiveLayerBounds(256));
        assertArrayEquals(new int[] { 0, 0, 256, 256 }, AppsList.legacyBounds(192, 192, 256));
        assertArrayEquals(new int[] { 0, 64, 256, 192 }, AppsList.legacyBounds(200, 100, 256));
        assertArrayEquals(new int[] { 0, 0, 256, 256 }, AppsList.legacyBounds(0, 10, 256));
    }
}
