#!/usr/bin/env python3
"""check-no-test-apps.py: no boot-check probe may be part of a lordos-android image, TEST or release.

The probes (tests/apps: CrashProbe, MediaProbe, ShareProbe, WindowProbe, package org.lordos.test.*) are built apart
by tests/apps/build-test-apks.sh and installed into the test /data by boot-check.sh only. Inside an image they would
show in LordOS's launcher and could not be removed (lord-droid refuses to remove org.lordos.* packages as part of
the system image). build.sh (the release path: user build, target-files for sign.sh) and build-host.sh (TEST images)
run this on what they built and stop when a probe is there.

  check-no-test-apps.py PATH...   a staging dir ($OUT/system, ...) or a target-files zip; missing dirs are skipped
  check-no-test-apps.py --self-test

Pure Python, reads only: every .apk (also inside a target-files zip) is opened as a zip and its binary
AndroidManifest.xml searched for the package prefix, in UTF-8 and UTF-16 (aapt and aapt2 string pools).
"""
import io
import os
import sys
import tempfile
import zipfile

PREFIX = "org.lordos.test."
NEEDLES = (PREFIX.encode("utf-8"), PREFIX.encode("utf-16-le"))
NAME_MARKS = ("Probe.apk",)
MAX_MANIFEST = 8 << 20


def apk_is_test(name, data_or_path):
    base = os.path.basename(name)
    if any(base.endswith(m) for m in NAME_MARKS):
        return "file name " + base
    try:
        with zipfile.ZipFile(data_or_path) as z:
            info = z.getinfo("AndroidManifest.xml")
            if info.file_size > MAX_MANIFEST:
                return None
            m = z.read(info)
    except (KeyError, zipfile.BadZipFile, OSError):
        return None
    for n in NEEDLES:
        if n in m:
            return "package " + PREFIX + "*"
    return None


def scan(path):
    found = []
    if os.path.isdir(path):
        for root, _dirs, files in os.walk(path):
            for f in files:
                if f.endswith(".apk"):
                    p = os.path.join(root, f)
                    if os.path.islink(p) or not os.path.isfile(p):
                        continue
                    why = apk_is_test(p, p)
                    if why:
                        found.append((p, why))
    elif os.path.isfile(path) and zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as tf:
            for info in tf.infolist():
                if info.filename.endswith(".apk"):
                    why = apk_is_test(info.filename, io.BytesIO(tf.read(info)))
                    if why:
                        found.append((path + "!" + info.filename, why))
    elif os.path.exists(path):
        raise SystemExit("check-no-test-apps: %s is neither a directory nor a zip" % path)
    return found


def fake_apk(path, package, utf16):
    s = package.encode("utf-16-le" if utf16 else "utf-8")
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("AndroidManifest.xml", b"\x03\x00\x08\x00" + b"\x00" * 16 + s + b"\x00\x00")
        z.writestr("classes.dex", b"dex\n")


def self_test():
    fails = 0
    with tempfile.TemporaryDirectory() as d:
        img = os.path.join(d, "system", "app")
        os.makedirs(os.path.join(img, "LordOSHome"))
        fake_apk(os.path.join(img, "LordOSHome", "LordOSHome.apk"), "org.lordos.home", True)
        if scan(os.path.join(d, "system")):
            print("FAIL a clean tree was flagged"); fails += 1
        os.makedirs(os.path.join(img, "X"))
        fake_apk(os.path.join(img, "X", "X.apk"), "org.lordos.test.crashprobe", True)
        if len(scan(os.path.join(d, "system"))) != 1:
            print("FAIL a UTF-16 test package was not found"); fails += 1
        os.remove(os.path.join(img, "X", "X.apk"))
        fake_apk(os.path.join(img, "X", "X.apk"), "org.lordos.test.mediaprobe", False)
        if len(scan(os.path.join(d, "system"))) != 1:
            print("FAIL a UTF-8 test package was not found"); fails += 1
        os.remove(os.path.join(img, "X", "X.apk"))
        fake_apk(os.path.join(img, "X", "WindowProbe.apk"), "org.example.other", True)
        if len(scan(os.path.join(d, "system"))) != 1:
            print("FAIL a probe file name was not found"); fails += 1
        os.remove(os.path.join(img, "X", "WindowProbe.apk"))
        # a target-files zip with a probe inside SYSTEM/
        inner = os.path.join(d, "inner.apk")
        fake_apk(inner, "org.lordos.test.shareprobe", True)
        tfz = os.path.join(d, "target_files.zip")
        with zipfile.ZipFile(tfz, "w") as z:
            z.write(inner, "SYSTEM/app/Share/Share.apk")
            z.write(os.path.join(img, "LordOSHome", "LordOSHome.apk"), "SYSTEM/priv-app/LordOSHome/LordOSHome.apk")
        if len(scan(tfz)) != 1:
            print("FAIL a probe inside target-files was not found"); fails += 1
        if scan(os.path.join(d, "missing")):
            print("FAIL a missing dir was flagged"); fails += 1
    print("check-no-test-apps self-test: %d failed" % fails)
    return 1 if fails else 0


def main(argv):
    if argv[1:] == ["--self-test"]:
        return self_test()
    if len(argv) < 2:
        print(__doc__.strip().splitlines()[0], file=sys.stderr)
        return 2
    found = []
    for p in argv[1:]:
        found += scan(p)
    for p, why in found:
        print("check-no-test-apps: a boot-check probe is in the image: %s (%s)" % (p, why), file=sys.stderr)
    if found:
        return 1
    print("check-no-test-apps: no test probe in %s" % " ".join(argv[1:]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
