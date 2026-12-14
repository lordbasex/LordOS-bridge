#!/usr/bin/env python3
"""Flatten the APEXes of a signed target-files zip, for lord-droid (docs/ANDROID-IMAGE.md §3.5, §6).

    flatten_target_files.py <signed target-files.zip> <out.zip> <otatools dir>   (run with python3 -I)

lord-droid's unprivileged container cannot loop-mount an APEX payload, so the image carries each pre-installed
APEX's payload unpacked next to the .apex, and our apexd patch bind-mounts it (ro.lordos.apex.flattened). The
TEST build does this in $OUT (flatten-apex.py); this is the same step for a release, run by sign.sh on the
SIGNED target-files, so the unpacked payloads are the signed ones:

- every <PARTITION>/.../apex/<file>.apex or .capex is unpacked with the otatools' deapexer into
  <same dir>/<manifest name>/, plus lordos-apex-file (the .apex file name), as flatten-apex.py does;
- each new path gets its fs_config line, from the otatools' fs_config reading the image's own
  etc/fs_config_{dirs,files} (as the build makes META/filesystem_config.txt);
- every input entry is copied unchanged and in order, except IMAGES/ (images of the unflattened tree, which
  sign_target_files_apks packs; dropped so they are built again); only the new entries and the new fs_config
  lines are added. sign.sh checks that with check_flattened.py before any image is built from out.zip.

Runs in a no-key sandbox (sign.sh). Fails on anything unexpected; writes out.zip only when everything worked.
"""
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile

# Partition trees in target-files and the fs_config file and path prefix the build uses for each.
FS_CONFIG = {
    "SYSTEM": ("META/filesystem_config.txt", "system/"),
    "VENDOR": ("META/vendor_filesystem_config.txt", "vendor/"),
    "PRODUCT": ("META/product_filesystem_config.txt", "product/"),
    "SYSTEM_EXT": ("META/system_ext_filesystem_config.txt", "system_ext/"),
    "ODM": ("META/odm_filesystem_config.txt", "odm/"),
}
APEX = re.compile(r"^(SYSTEM|VENDOR|PRODUCT|SYSTEM_EXT|ODM)/((?:system_ext/|product/)?apex)/([A-Za-z0-9_.@+-]+\.c?apex)$")
NAME = re.compile(r"^[A-Za-z0-9_.@+-]+$")
STAMP = "lordos-apex-file"


def die(msg):
    sys.exit("flatten_target_files: " + msg)


def is_symlink(info):
    return (info.external_attr >> 16) & 0o170000 == 0o120000


def run(cmd, **kw):
    p = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if p.returncode != 0:
        die(f"{os.path.basename(cmd[0])} failed: {p.stderr.strip()[-400:]}")
    return p.stdout


def payload_entries(root):
    """(relative path, kind, data path or link target) for everything under root, dirs first, sorted."""
    out = []
    for d, dirs, files in os.walk(root, followlinks=False):
        dirs.sort()
        rel_d = os.path.relpath(d, root)
        for n in sorted(dirs) + sorted(files):
            p = os.path.join(d, n)
            rel = os.path.normpath(os.path.join(rel_d, n))
            st = os.lstat(p)
            if stat.S_ISLNK(st.st_mode):
                out.append((rel, "l", os.readlink(p)))
            elif stat.S_ISDIR(st.st_mode):
                out.append((rel, "d", None))
            elif stat.S_ISREG(st.st_mode):
                out.append((rel, "f", p))
            else:
                die(f"unexpected file type in a payload: {rel}")
    return out


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    src, dst, tools = sys.argv[1], sys.argv[2], os.path.abspath(sys.argv[3])
    if os.path.lexists(dst):
        die(f"{dst} exists")
    bindir = os.path.join(tools, "bin")
    deapexer = [os.path.join(bindir, "deapexer"),
                "--debugfs_path", os.path.join(bindir, "debugfs_static"),
                "--fsckerofs_path", os.path.join(bindir, "fsck.erofs")]
    env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "ANDROID_HOST_OUT": tools,
           "TMPDIR": os.environ.get("TMPDIR", "/tmp"), "HOME": os.environ.get("HOME", "/tmp")}
    work = tempfile.mkdtemp(prefix="flatten-")
    try:
        with zipfile.ZipFile(src) as zin:
            infos = zin.infolist()
            names = {i.filename for i in infos}
            apexes = [(i, APEX.match(i.filename)) for i in infos]
            apexes = [(i, m) for i, m in apexes if m and not is_symlink(i)]
            if not apexes:
                die("no APEX in the target-files")
            # The image's own fs_config files, laid out as fs_config -D expects (<root>/system plus siblings)
            confroot = os.path.join(work, "conf")
            for part, sub in (("SYSTEM", "system"), ("VENDOR", "vendor"), ("PRODUCT", "product"),
                              ("SYSTEM_EXT", "system_ext"), ("ODM", "odm")):
                for f in ("fs_config_dirs", "fs_config_files"):
                    n = f"{part}/etc/{f}"
                    if n in names:
                        os.makedirs(os.path.join(confroot, sub, "etc"), exist_ok=True)
                        with open(os.path.join(confroot, sub, "etc", f), "wb") as w:
                            w.write(zin.read(n))
            os.makedirs(os.path.join(confroot, "system"), exist_ok=True)
            new = []          # (zip name, kind, data path or link target)
            fsc = {}          # META fs_config file -> new lines
            for info, m in apexes:
                part, apex_dir, fname = m.group(1), m.group(2), m.group(3)
                tmp = tempfile.mkdtemp(dir=work)
                apex = os.path.join(tmp, fname)
                with zin.open(info) as r, open(apex, "wb") as w:
                    shutil.copyfileobj(r, w, 1 << 20)
                name = json.loads(run(deapexer + ["info", apex], env=env)).get("name", "")
                if not NAME.match(name) or name.startswith("."):
                    die(f"{info.filename}: bad manifest name {name!r}")
                base = f"{part}/{apex_dir}/{name}"
                if any(n == base or n.startswith(base + "/") for n in names):
                    die(f"{base} already exists in the input (the sanitizer drops build-side payload trees)")
                payload = os.path.join(tmp, "payload")
                run(deapexer + ["extract", apex, payload], env=env)
                os.unlink(apex)
                if not os.path.isfile(os.path.join(payload, "apex_manifest.pb")):
                    die(f"{info.filename}: no apex_manifest.pb in the payload")
                if os.path.lexists(os.path.join(payload, STAMP)):
                    die(f"{info.filename}: the payload already has a {STAMP}")
                with open(os.path.join(payload, STAMP), "w") as f:
                    f.write(fname + "\n")
                ents = [(base, "d", None)] + [(f"{base}/{rel}", k, v) for rel, k, v in payload_entries(payload)]
                new += ents
                meta, prefix = FS_CONFIG[part]
                if meta not in names:
                    die(f"{meta} missing for {part}")
                # fs_config reads "<path>" lines (dirs end in /) and prints "<path> uid gid mode caps"
                lines = [prefix + n[len(part) + 1:] + ("/" if k == "d" else "") for n, k, _ in ents]
                outp = run([os.path.join(bindir, "fs_config"), "-C", "-D", os.path.join(confroot, "system"),
                            "-R", prefix], input="\n".join(lines) + "\n", env=env)
                got = [l for l in outp.splitlines() if l.strip()]
                if len(got) != len(lines):
                    die(f"fs_config gave {len(got)} lines for {len(lines)} paths ({info.filename})")
                fsc.setdefault(meta, []).extend(got)
                print(f"flattened {info.filename} -> {base}/ ({len(ents)} entries)")
            tmpzip = dst + ".part"
            with zipfile.ZipFile(tmpzip, "w", zipfile.ZIP_DEFLATED, allowZip64=True) as zout:
                for i in infos:
                    # sign_target_files_apks packs images of the unflattened tree into IMAGES/; they are dropped so
                    # add_img_to_target_files builds them again from the flattened one (with -a it keeps existing ones)
                    if i.filename.startswith("IMAGES/"):
                        continue
                    if i.filename in fsc:
                        data = zin.read(i).decode()
                        if data and not data.endswith("\n"):
                            data += "\n"
                        zout.writestr(i, (data + "\n".join(fsc[i.filename]) + "\n").encode())
                        continue
                    with zin.open(i) as r, zout.open(i, "w") as w:
                        shutil.copyfileobj(r, w, 1 << 20)
                for n, k, v in new:
                    if k == "d":
                        # a directory mode in the entry: the releasetools extract with the entry's mode, and a
                        # directory entry without one became a 0000 directory nothing could be written into
                        zi = zipfile.ZipInfo(n + "/")
                        zi.external_attr = (0o040755 << 16) | 0x10
                        zout.writestr(zi, b"")
                    elif k == "l":
                        zi = zipfile.ZipInfo(n)
                        zi.external_attr = 0o120777 << 16
                        zout.writestr(zi, v.encode())
                    else:
                        zi = zipfile.ZipInfo(n)
                        zi.external_attr = 0o100644 << 16
                        zi.compress_type = zipfile.ZIP_DEFLATED
                        with open(v, "rb") as r, zout.open(zi, "w", force_zip64=True) as w:
                            shutil.copyfileobj(r, w, 1 << 20)
            os.rename(tmpzip, dst)
            print(f"flatten_target_files: {len(apexes)} APEXes, {len(new)} new entries")
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
