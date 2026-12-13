#!/usr/bin/env python3
"""Check that APEXes are flattened, and nothing else changed (sign.sh; docs/ANDROID-IMAGE.md §6).

    check_flattened.py zip <signed target-files.zip> <flattened.zip>   (run with python3 -I)
    check_flattened.py tree <extracted image dir>

zip: flattened.zip (from flatten_target_files.py, which ran in a no-key sandbox) must hold every entry of the
     verified signed zip with the same bytes and type, IMAGES/ excepted (dropped, built again from it). The only additions allowed are:
     - payload trees <PART>/.../apex/<name>/ next to an .apex or .capex whose lordos-apex-file names it;
     - fs_config lines appended to the META/*filesystem_config.txt files for exactly those paths, owned by
       root, group root or shell, with no capabilities.
     Every .apex and .capex must have such a tree, with an apex_manifest.pb.
tree: in an image's extracted tree, every .apex and .capex in an apex directory must have exactly one sibling
     directory whose lordos-apex-file names it and which holds apex_manifest.pb. A release image with an
     unflattened APEX would not boot in lord-droid (§3.5), so sign.sh stops on it.

Exit status 0 only when everything holds.
"""
import hashlib
import os
import re
import sys
import zipfile

APEX = re.compile(r"^(SYSTEM|VENDOR|PRODUCT|SYSTEM_EXT|ODM)/((?:system_ext/|product/)?apex)/([A-Za-z0-9_.@+-]+\.c?apex)$")
FS_CONFIG = {
    "SYSTEM": ("META/filesystem_config.txt", "system/"),
    "VENDOR": ("META/vendor_filesystem_config.txt", "vendor/"),
    "PRODUCT": ("META/product_filesystem_config.txt", "product/"),
    "SYSTEM_EXT": ("META/system_ext_filesystem_config.txt", "system_ext/"),
    "ODM": ("META/odm_filesystem_config.txt", "odm/"),
}
META_FSC = {v[0]: k for k, v in FS_CONFIG.items()}
STAMP = "lordos-apex-file"
# The payload tree's directory is the APEX manifest name: a plain name, never "." or "..".
TREE_NAME = re.compile(r"^[A-Za-z0-9_@+-][A-Za-z0-9_.@+-]*$")
TYPES = {0: None, 0o100000: "f", 0o040000: "d", 0o120000: "l"}
FSC_LINE = re.compile(r"^(\S+) 0 (0|2000) (0?755|0?644) capabilities=0x0$")


def kind(info):
    t = (info.external_attr >> 16) & 0o170000
    return "l" if t == 0o120000 else ("d" if info.is_dir() else "f")


def digest(z, info):
    h = hashlib.sha256()
    with z.open(info) as r:
        while chunk := r.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def check_zip(signed, flat):
    bad = []
    with zipfile.ZipFile(signed) as zs, zipfile.ZipFile(flat) as zf:
        si = {i.filename: i for i in zs.infolist()}
        fi = {}
        for i in zf.infolist():
            if i.filename in fi:
                bad.append(f"duplicate entry: {i.filename}")
            fi[i.filename] = i
        # 1. every signed entry is there, unchanged (fs_config files: unchanged prefix)
        added_fsc = {}
        for n, i in si.items():
            if n not in fi:
                if not n.startswith("IMAGES/"):    # images of the unflattened tree: rebuilt from this zip
                    bad.append(f"missing: {n}")
                continue
            if kind(i) != kind(fi[n]):
                bad.append(f"type changed: {n}")
                continue
            if kind(i) == "d":
                continue
            if n in META_FSC:
                old, new = zs.read(i).decode(), zf.read(fi[n]).decode()
                if not new.startswith(old):
                    bad.append(f"{n}: original lines changed")
                    continue
                added_fsc[n] = [l for l in new[len(old):].splitlines() if l.strip()]
            elif digest(zs, i) != digest(zf, fi[n]):
                bad.append(f"changed: {n}")
        # 2. every APEX has its payload tree; additions are only those trees
        trees = {}
        for n in si:
            m = APEX.match(n)
            if not m or kind(si[n]) != "f":
                continue
            part, apex_dir, fname = m.groups()
            stamps = [s for s in fi if s not in si and s.startswith(f"{part}/{apex_dir}/")
                      and s.count("/") == f"{part}/{apex_dir}/".count("/") + 1 and s.endswith("/" + STAMP)
                      and zf.read(fi[s]).decode().strip() == fname]
            if len(stamps) != 1:
                bad.append(f"not flattened (or flattened twice): {n}")
                continue
            base = stamps[0][: -len("/" + STAMP)]
            tree_name = base.rsplit("/", 1)[1]
            if not TREE_NAME.match(tree_name) or tree_name in (".", ".."):
                bad.append(f"bad payload tree name: {base}")
                continue
            if base + "/apex_manifest.pb" not in fi:
                bad.append(f"{base}: no apex_manifest.pb")
            trees[base] = part
        links = {n.rstrip("/") for n, i in fi.items() if kind(i) == "l"}
        for n, i in fi.items():
            if n in si:
                continue
            parts = n.rstrip("/").split("/")
            if n.startswith("/") or "\\" in n or any(p in ("", ".", "..") for p in parts):
                bad.append(f"unsafe added entry: {n!r}")
                continue
            t = (i.external_attr >> 16) & 0o170000
            if t not in TYPES or (TYPES[t] == "d" and not i.is_dir()) or (i.is_dir() and TYPES[t] not in (None, "d")):
                bad.append(f"added entry of a type other than file, directory or symlink: {n!r}")
                continue
            if any("/".join(parts[:k]) in links for k in range(1, len(parts))):
                bad.append(f"added entry beneath a symlink: {n}")
                continue
            base = next((b for b in trees if n == b + "/" or n.startswith(b + "/")), None)
            if base is None:
                bad.append(f"added outside an APEX payload tree: {n}")
        # 3. the added fs_config lines name exactly the added paths, with safe owners and modes
        for meta, lines in added_fsc.items():
            part = META_FSC[meta]
            prefix = FS_CONFIG[part][1]
            want = {prefix + n[len(part) + 1:].rstrip("/") for n in fi
                    if n not in si and n.startswith(part + "/")}
            got = set()
            orig = {l.split(" ", 1)[0].rstrip("/") for l in zs.read(si[meta]).decode().splitlines() if l.strip()}
            for l in lines:
                m = FSC_LINE.match(l)
                if not m:
                    bad.append(f"{meta}: line not allowed: {l!r}")
                    continue
                path = m.group(1).rstrip("/")
                if path in got or path in orig:
                    bad.append(f"{meta}: a second line for {path}")
                got.add(path)
            if got != want:
                bad.append(f"{meta}: fs_config lines do not match the added paths "
                           f"({len(got - want)} extra, {len(want - got)} missing)")
        for part in {p for p in trees.values()}:
            if FS_CONFIG[part][0] not in added_fsc:
                bad.append(f"{FS_CONFIG[part][0]}: no fs_config lines for the payload trees")
    return bad, len(trees)


def check_tree(root):
    bad, count = [], 0
    for d, dirs, files in os.walk(root, followlinks=False):
        if os.path.basename(d) != "apex":
            continue
        for f in files:
            if not f.endswith((".apex", ".capex")) or os.path.islink(os.path.join(d, f)):
                continue
            count += 1
            hits = []
            for sub in dirs:
                s = os.path.join(d, sub, STAMP)
                if os.path.isfile(s) and not os.path.islink(s):
                    with open(s) as fh:
                        if fh.read().strip() == f:
                            hits.append(sub)
            if len(hits) != 1:
                bad.append(f"not flattened: {os.path.relpath(os.path.join(d, f), root)}")
            elif not os.path.isfile(os.path.join(d, hits[0], "apex_manifest.pb")):
                bad.append(f"no apex_manifest.pb: {os.path.relpath(os.path.join(d, hits[0]), root)}")
    return bad, count


def main():
    if len(sys.argv) == 4 and sys.argv[1] == "zip":
        bad, n = check_zip(sys.argv[2], sys.argv[3])
    elif len(sys.argv) == 3 and sys.argv[1] == "tree":
        bad, n = check_tree(sys.argv[2])
    else:
        sys.exit(__doc__)
    for b in bad[:50]:
        print(b, file=sys.stderr)
    if bad:
        sys.exit(f"check_flattened: {len(bad)} problem(s)")
    print(f"check_flattened: {n} APEXes flattened")


if __name__ == "__main__":
    main()
