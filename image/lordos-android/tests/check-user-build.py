#!/usr/bin/env python3
"""check-user-build.py: what an unsigned lordos-android user build must be, before anyone signs it.

build-host.sh release runs it on the target-files zip. sign.sh checks who signed what; this checks what was built:
  - every partition's build.prop says type user, none turns debugging or adb root on, adb asks for authorization;
  - no property says who or what machine built it (ro.build.user, ro.build.host, eng.<user> build numbers);
  - ro.lordos.image.build is the number asked for (LordOS's Settings show it), Android's flags for our flattened APEXes;
  - none of the files only userdebug/eng images have: su, remount, the userdebug policy, our TEST log buffer;
  - nothing that target-files packs and the tested images never had (the PC feature's file, Mesa's VA-API links);
  - no boot-check probe (check-no-test-apps.py);
  - every APK and APEX gets one of our keys in sign.sh: a presigned APK, an APK with another certificate or an APEX
    missing from META/apexkeys.txt would stop it after the maintainer typed the passphrase.

  check-user-build.py [--build N] target-files.zip      prints one line per check, exits 1 if any fails
  check-user-build.py --self-test
Pure Python, reads only.
"""
import argparse
import importlib.util
import os
import re
import sys
import tempfile
import zipfile

PARTS = ("SYSTEM", "VENDOR", "PRODUCT", "SYSTEM_EXT", "ODM", "SYSTEM_DLKM", "VENDOR_DLKM", "ODM_DLKM")
# files only a debuggable build installs
DEBUG_FILES = re.compile(r"(/xbin/su|/bin/su|/bin/remount|/bin/set-verity-state|userdebug_plat_sepolicy\.cil|"
                         r"lordos-test-logd\.rc|/bin/procmem)$")
# made in the staging folder outside the build's file list: target-files packs them, the TEST images (built from that
# list) never had them, so nobody tested them (patches vendor/extra 0001 and external/mesa3d 0002)
UNLISTED = re.compile(r"(^SYSTEM/etc/permissions/pc\.xml|^VENDOR/lib64/(radeonsi|virtio_gpu)_drv_video\.so|/\.[^/]+)$")
# certificates sign.sh maps to our keys: the releasetools' -d set, nfc (-k), and the modules' own (keys/apk/<name>)
BASE_CERTS = {"testkey", "devkey", "releasekey", "platform", "shared", "media", "networkstack", "sdk_sandbox",
              "bluetooth", "nfc"}
BASE_DIR = "build/make/target/product/security/"


def props(z):
    """{file: {key: value}} for every *.prop of the partitions; the last value of a key wins, as in init for ours."""
    out = {}
    for n in z.namelist():
        if n.split("/")[0] in PARTS and n.endswith(".prop"):
            d = {}
            for line in z.read(n).decode("utf-8", "replace").splitlines():
                line = line.strip()
                if line and not line.startswith("#") and "=" in line:
                    k, v = line.split("=", 1)
                    d[k.strip()] = v.strip()
            out[n] = d
    return out


def installed_names(z):
    return {os.path.basename(n) for n in z.namelist() if n.split("/")[0] in PARTS}


def attrs(line):
    return dict(re.findall(r'(\w+)="([^"]*)"', line))


def cert_problems(z):
    bad, names = [], installed_names(z)
    for line in z.read("META/apkcerts.txt").decode().splitlines():
        a = attrs(line)
        if not a or a["name"] not in names:
            continue                                # listed, not in this image: sign.sh never meets it
        c = a.get("certificate", "")
        if c.startswith("packages/modules/") and "/test/" not in c and "/tests/" not in c:
            continue
        d, b = os.path.split(c.removesuffix(".x509.pem"))
        if d + "/" == BASE_DIR and b in BASE_CERTS:
            continue
        bad.append("%s: %s" % (a["name"], c or "no certificate"))
    # sign.sh gives a container and a payload key to every APEX listed here, a presigned one included
    # (com.android.apex.cts.shim: sign_target_files_apks lets our explicit keys override PRESIGNED)
    listed = {attrs(line).get("name") for line in z.read("META/apexkeys.txt").decode().splitlines()}
    bad += [n + ": not in META/apexkeys.txt" for n in sorted(names) if n.endswith((".apex", ".capex")) and n not in listed]
    return bad


def test_apps(path):
    f = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check-no-test-apps.py")
    spec = importlib.util.spec_from_file_location("check_no_test_apps", f)
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return [str(x[0]) for x in m.scan(path)]


def check(path, build=None):
    res = []

    def add(name, bad, note=""):
        res.append((not bad, name, "; ".join(map(str, bad)) if bad else note))

    with zipfile.ZipFile(path) as z:
        pr = props(z)
        every = [(f, k, v) for f, d in pr.items() for k, v in d.items()]

        def values(key):
            return [(f, v) for f, k, v in every if k == key]

        types = [(f, k, v) for f, k, v in every if re.fullmatch(r"ro\.(\w+\.)?build\.type", k)]
        add("build type is user", [x for x in types if x[2] != "user"] or ([] if types else ["no build type"]),
            "%d properties" % len(types))
        add("not debuggable", [x for x in values("ro.debuggable") if x[1] != "0"]
            + [(f, k, v) for f, k, v in every if k in ("ro.force.debuggable", "service.adb.root") and v != "0"],
            "ro.debuggable " + (values("ro.debuggable")[0][1] if values("ro.debuggable") else "not set (init: 0)"))
        sec = values("ro.adb.secure")
        add("adb asks for authorization", [x for x in sec if x[1] != "1"] or ([] if sec else ["ro.adb.secure not set"]))
        add("adb is off by default", [(f, k, v) for f, k, v in every
                                      if k in ("persist.sys.usb.config", "sys.usb.config", "persist.adb.tcp.port",
                                               "service.adb.tcp.port") and ("adb" in v or k.endswith("port"))])
        add("no builder's name", [(f, k, v) for f, k, v in every
                                  if (k == "ro.build.user" and v != "lordos")
                                  or (k == "ro.build.host" and v != "lordos-android") or re.search(r"\beng\.", v)])
        n = values("ro.lordos.image.build")
        ok = len(n) == 1 and (build is None or n[0][1] == build)
        add("image build number", [] if ok else ["ro.lordos.image.build=%s, wanted %s" % (n, build)], n[0][1] if n else "")
        fl = values("ro.lordos.apex.flattened")
        add("flattened-APEX switch", [] if fl and all(v == "true" for _, v in fl) else ["ro.lordos.apex.flattened: %s" % fl])
        # the image says what it is: a preset microG gate would turn the spoofing on for everybody (lord-droid sets it)
        add("microG gate not preset", values("ro.lordos.microg"))
        add("no debug-only file", [x for x in z.namelist() if x.split("/")[0] in PARTS + ("ROOT",) and DEBUG_FILES.search(x)])
        add("nothing the TEST images don't have", [x for x in z.namelist()
                                                  if x.split("/")[0] in PARTS and UNLISTED.search(x)])
        add("every signer is one sign.sh replaces", cert_problems(z))
    add("no test probe", test_apps(path))
    return res


def report(res):
    for ok, name, note in res:
        print("%s  %s%s" % ("PASS" if ok else "FAIL", name, (": " + note) if note else ""))
    return all(r[0] for r in res)


def self_test():
    good = {
        "SYSTEM/build.prop": "ro.build.type=user\nro.debuggable=0\nro.build.user=lordos\nro.build.host=lordos-android\n",
        "SYSTEM_EXT/etc/build.prop": "ro.adb.secure=1\n",
        "PRODUCT/etc/build.prop": "ro.lordos.image.build=26\nro.product.build.type=user\n",
        "VENDOR/build.prop": "ro.lordos.apex.flattened=true\n",
        "SYSTEM/app/A/A.apk": "", "SYSTEM/apex/com.android.x.apex": "",
        "META/apkcerts.txt": 'name="A.apk" certificate="%splatform.x509.pem" private_key="k"\n'
                             'name="NotInstalled.apk" certificate="vendor/x/other.x509.pem" private_key="k"\n' % BASE_DIR,
        "META/apexkeys.txt": 'name="com.android.x.apex" public_key="a" private_key="b" container_certificate="c"\n',
    }

    def failed(**change):
        d = dict(good)
        d.update({k.replace("__", "/").replace("_dot_", "."): v for k, v in change.items()})
        return failed_files(d)

    def failed_files(d):
        with tempfile.TemporaryDirectory() as t:
            p = os.path.join(t, "tf.zip")
            with zipfile.ZipFile(p, "w") as z:
                for k, v in d.items():
                    z.writestr(k, v)
            return [n for ok, n, _ in check(p, "26") if not ok]

    def w(k, v):
        return failed_files({**good, k: v})

    sysp = good["SYSTEM/build.prop"]
    assert failed() == [], failed()
    assert w("SYSTEM/build.prop", sysp.replace("type=user", "type=userdebug")) == ["build type is user"]
    assert w("SYSTEM/build.prop", sysp.replace("debuggable=0", "debuggable=1")) == ["not debuggable"]
    assert w("SYSTEM/build.prop", sysp + "ro.build.version.incremental=eng.me\n") == ["no builder's name"]
    assert w("SYSTEM/build.prop", sysp + "persist.sys.usb.config=adb\n") == ["adb is off by default"]
    assert w("SYSTEM_EXT/etc/build.prop", "ro.adb.secure=0\n") == ["adb asks for authorization"]
    assert w("PRODUCT/etc/build.prop", "ro.lordos.image.build=25b\n") == ["image build number"]
    assert w("VENDOR/build.prop", "ro.lordos.apex.flattened=true\nro.lordos.microg=1\n") == ["microG gate not preset"]
    assert w("SYSTEM/xbin/su", "") == ["no debug-only file"]
    assert w("SYSTEM/etc/init/lordos-test-logd.rc", "") == ["no debug-only file"]
    for f in ("SYSTEM/etc/permissions/pc.xml", "VENDOR/lib64/radeonsi_drv_video.so", "VENDOR/lib64/.symlinks.va.timestamp"):
        assert w(f, "") == ["nothing the TEST images don't have"], f
    assert w("META/apkcerts.txt", 'name="A.apk" certificate="PRESIGNED" private_key=""\n') == ["every signer is one sign.sh replaces"]
    assert w("META/apexkeys.txt", 'name="com.android.x.apex" public_key="PRESIGNED" container_certificate="PRESIGNED"\n') == []
    assert w("SYSTEM/apex/com.android.y.apex", "") == ["every signer is one sign.sh replaces"]
    assert w("SYSTEM/app/CrashProbe/CrashProbe.apk", "") == ["no test probe"]
    print("check-user-build self-test: ok")


if __name__ == "__main__":
    a = argparse.ArgumentParser()
    a.add_argument("--build")
    a.add_argument("--self-test", action="store_true")
    a.add_argument("zip", nargs="?")
    o = a.parse_args()
    if o.self_test:
        self_test()
        sys.exit(0)
    if not o.zip:
        a.error("name the target-files zip")
    sys.exit(0 if report(check(o.zip, o.build)) else 1)
