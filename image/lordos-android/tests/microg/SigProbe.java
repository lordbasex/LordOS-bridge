// SigProbe: what PackageManager reports as a package's signing certificate, as any app would see it
// (docs/proto/microg-eval.md, M1 tests). TEST images only: run with
//   CLASSPATH=/data/local/tmp/sigprobe.dex app_process /system/bin SigProbe <package>...
// Prints "<package> <sha256 of signatures[0]> <sha256 of signingInfo's first signer>" or "<package> missing".
// Reflection only, so it builds with a plain JDK and d8 (no Android SDK).
import java.lang.reflect.Method;
import java.security.MessageDigest;

public final class SigProbe {
    private static String sha256(byte[] b) throws Exception {
        StringBuilder s = new StringBuilder();
        for (byte x : MessageDigest.getInstance("SHA-256").digest(b)) s.append(String.format("%02x", x));
        return s.toString();
    }

    private static String first(Object sigs) throws Exception {
        if (sigs == null || java.lang.reflect.Array.getLength(sigs) == 0) return "none";
        Object s = java.lang.reflect.Array.get(sigs, 0);
        return sha256((byte[]) s.getClass().getMethod("toByteArray").invoke(s));
    }

    public static void main(String[] args) throws Exception {
        Object pm = Class.forName("android.app.ActivityThread").getMethod("getPackageManager").invoke(null);
        Method get = pm.getClass().getMethod("getPackageInfo", String.class, long.class, int.class);
        final long GET_SIGNATURES = 0x40L, GET_SIGNING_CERTIFICATES = 0x08000000L;
        for (String pkg : args) {
            Object pi = get.invoke(pm, pkg, GET_SIGNATURES | GET_SIGNING_CERTIFICATES, 0);
            if (pi == null) { System.out.println(pkg + " missing"); continue; }
            Object legacy = pi.getClass().getField("signatures").get(pi);
            Object si = pi.getClass().getField("signingInfo").get(pi);
            Object signers = si == null ? null : si.getClass().getMethod("getApkContentsSigners").invoke(si);
            System.out.println(pkg + " " + first(legacy) + " " + first(signers));
        }
    }
}
