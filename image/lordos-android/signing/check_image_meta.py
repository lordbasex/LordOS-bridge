#!/usr/bin/env python3
"""Check an image's owners, modes and capabilities against the checked fs_config (sign.sh, ANDROID-IMAGE §6).

    check_image_meta.py cmds <extracted image dir> <commands file>
    check_image_meta.py check <debugfs stdout> <debugfs stderr> <checked target-files.zip> <PARTITION>
                                                                              (run with python3 -I)

compare_image_tree.py compares bytes and link targets; `debugfs rdump` as a normal user keeps neither owners
nor capabilities. So sign.sh also has debugfs (sandboxed) list every directory (`ls -p`) and read every regular
file's security.capability (`ea_get -x`), with the commands written here from the extracted tree. Then this
script compares each entry with its line in the zip's META/*filesystem_config.txt, the checked one the image
was built from:
- uid and gid must be equal;
- the permission bits (setuid/setgid/sticky included) must be equal, except for symlinks;
- the capability mask must be equal (no xattr means 0).

Fails closed:
- an entry without an fs_config line;
- a directory in a listing that was not itself listed;
- a regular file whose capability was not read;
- any debugfs error other than "key not found".

With system-as-root (SYSTEM) the root entries beside system/ are checked against
META/root_filesystem_config.txt (the zip's ROOT/ tree), which must then exist.
"""
import re
import struct
import sys
import zipfile

FS_CONFIG = {
    "SYSTEM": ("META/filesystem_config.txt", "system/"),
    "VENDOR": ("META/vendor_filesystem_config.txt", "vendor/"),
    "PRODUCT": ("META/product_filesystem_config.txt", "product/"),
    "SYSTEM_EXT": ("META/system_ext_filesystem_config.txt", "system_ext/"),
    "ODM": ("META/odm_filesystem_config.txt", "odm/"),
}
SAFE = re.compile(r"^[A-Za-z0-9_.@+,:=%~#-]+$")
CMD = re.compile(r"^debugfs: (ls -p|ea_get -x) (\S+)(?: security\.capability)?$")
LS = re.compile(r"^/(\d+)/([0-7]+)/(\d+)/(\d+)/([^/]+)/(\d*)/$")
CAP = re.compile(r"^security\.capability \((\d+)\) = ((?:[0-9a-f]{2} ?)+)$")
FSC = re.compile(r"^(\S+) (\d+) (\d+) ([0-7]+) capabilities=0x([0-9a-fA-F]+)$")
EA_NOT_FOUND = "ea_get: Extended attribute key not found while getting extended attribute"


def cmds(root, out):
    import os
    lines = []
    for d, dirs, files in os.walk(root, followlinks=False):
        rel = os.path.relpath(d, root)
        img = "/" if rel == "." else "/" + rel
        for n in dirs + files:
            if not SAFE.match(n):
                sys.exit(f"check_image_meta: name debugfs cannot be given safely: {os.path.join(img, n)!r}")
        lines.append(f"ls -p {img}")
        for f in files:
            p = os.path.join(d, f)
            if os.path.isfile(p) and not os.path.islink(p):
                lines.append(f"ea_get -x {img.rstrip('/')}/{f} security.capability")
    with open(out, "x") as w:
        w.write("\n".join(lines) + "\n")
    print(f"check_image_meta: {len(lines)} debugfs commands")


def parse(stdout):
    listed, entries, caps, cur = set(), {}, {}, None
    with open(stdout, errors="surrogateescape") as f:
        for line in f:
            line = line.rstrip("\n")
            m = CMD.match(line)
            if m:
                cur = (m.group(1), m.group(2).strip("/"))
                if cur[0] == "ls -p":
                    listed.add(cur[1])
                else:
                    caps.setdefault(cur[1], 0)
                continue
            if not line.strip() or cur is None:
                continue
            if cur[0] == "ls -p":
                if line.startswith("/0/"):
                    continue                  # an unused directory slot (inode 0), not an entry
                e = LS.match(line)
                if not e:
                    sys.exit(f"check_image_meta: unexpected listing line {line!r}")
                name = e.group(5)
                if name in (".", ".."):
                    continue
                path = f"{cur[1]}/{name}" if cur[1] else name
                entries[path] = (int(e.group(2), 8), int(e.group(3)), int(e.group(4)))
            else:
                c = CAP.match(line.strip())
                if not c:
                    sys.exit(f"check_image_meta: unexpected ea_get line {line!r}")
                raw = bytes.fromhex(c.group(2).replace(" ", ""))
                if len(raw) < 20:
                    sys.exit(f"check_image_meta: short capability xattr on {cur[1]}")
                _, p_lo, _, p_hi, _ = struct.unpack("<IIIII", raw[:20])
                caps[cur[1]] = p_lo | (p_hi << 32)
    return listed, entries, caps


def check(stdout, stderr, zpath, part):
    bad = []
    with open(stderr, errors="surrogateescape") as f:
        for line in f:
            line = line.strip()
            if line and line != EA_NOT_FOUND and not line.startswith("debugfs 1."):
                bad.append(f"debugfs: {line}")
    listed, entries, caps = parse(stdout)
    meta, prefix = FS_CONFIG[part]
    sar = part == "SYSTEM" and "system" in entries and any(p.startswith("system/") for p in entries)

    def load(z, name):
        table = {}
        for line in z.read(name).decode().splitlines():
            if not line.strip():
                continue
            m = FSC.match(line)
            if not m:
                bad.append(f"{name}: unparsable line {line!r}")
                continue
            table[m.group(1).rstrip("/")] = (int(m.group(2)), int(m.group(3)), int(m.group(4), 8),
                                             int(m.group(5), 16))
        return table

    with zipfile.ZipFile(zpath) as z:
        fsc = load(z, meta)
        rootfsc = {}
        if sar:
            if "META/root_filesystem_config.txt" not in z.namelist():
                bad.append("system-as-root image but no META/root_filesystem_config.txt")
            else:
                rootfsc = load(z, "META/root_filesystem_config.txt")
    checked = 0
    for path, (mode, uid, gid) in sorted(entries.items()):
        if path == "lost+found":
            continue
        table = fsc
        if sar:
            key = path
            if path != "system" and not path.startswith("system/"):
                table = rootfsc               # a root entry beside system/
        else:
            key = prefix + path
        typ = mode & 0o170000
        if typ == 0o040000 and path not in listed:
            bad.append(f"directory not listed: {path}")
        if typ == 0o100000 and path not in caps:
            bad.append(f"capability not read: {path}")
        want = table.get(key)
        if want is None:
            bad.append(f"no fs_config line: {key}")
            continue
        wuid, wgid, wmode, wcaps = want
        if (uid, gid) != (wuid, wgid):
            bad.append(f"owner {uid}:{gid} instead of {wuid}:{wgid}: {key}")
        if typ != 0o120000 and (mode & 0o7777) != wmode:
            bad.append(f"mode {mode & 0o7777:o} instead of {wmode:o}: {key}")
        if caps.get(path, 0) != wcaps:
            bad.append(f"capabilities {caps.get(path, 0):#x} instead of {wcaps:#x}: {key}")
        checked += 1
    return bad, checked


def main():
    if len(sys.argv) == 4 and sys.argv[1] == "cmds":
        cmds(sys.argv[2], sys.argv[3])
        return
    if len(sys.argv) != 6 or sys.argv[1] != "check" or sys.argv[5] not in FS_CONFIG:
        sys.exit(__doc__)
    bad, n = check(*sys.argv[2:])
    for b in bad[:50]:
        print(b, file=sys.stderr)
    if bad:
        sys.exit(f"check_image_meta: {len(bad)} difference(s)")
    if n == 0:
        sys.exit("check_image_meta: nothing checked")
    print(f"check_image_meta: {n} entries match fs_config (owner, mode, capabilities)")


if __name__ == "__main__":
    main()
