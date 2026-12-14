#!/usr/bin/env python3
"""Check that a partition image holds exactly the verified target-files tree.

Usage: compare_image_tree.py <extracted image dir> <verified tree dir, e.g. tf/SYSTEM>   (run with python3 -I)
       compare_image_tree.py <extracted image dir> --zip <verified target-files.zip> <PARTITION, e.g. SYSTEM> [--root]

The --zip form reads the tree straight from the verified zip, so a symlink entry is compared as a symlink
(extract_zip.py writes every entry as a regular file, which would hide the difference between a link and a file
holding the same text). sign.sh uses it.

--root (system image only): with system-as-root the image's root holds the zip's ROOT/ tree beside system/
(adb_keys, apex, bin, config, data, init, ...). Those root entries are then compared too, against ROOT/, instead
of failing. A ROOT/ that itself holds system/ entries is refused (ambiguous).

Every regular file must have the same bytes, every symlink the same target, and the two sides the same set of
paths. With system-as-root the image's root holds the tree under system/, so a path is also tried with that
prefix removed, and then any other root-level entry is a difference (fail closed). Only lost+found may exist
in the image alone. Exit status 0 only when they match.
"""
import hashlib
import os
import sys

IMAGE_ONLY = {"lost+found"}


def walk(root):
    out = {}
    for d, dirs, files in os.walk(root, followlinks=False):
        for n in dirs + files:
            p = os.path.join(d, n)
            rel = os.path.relpath(p, root)
            st = os.lstat(p)
            if os.path.islink(p):
                out[rel] = ("l", os.readlink(p))
            elif os.path.isfile(p):
                h = hashlib.sha256()
                with open(p, "rb") as f:
                    while chunk := f.read(1 << 20):
                        h.update(chunk)
                out[rel] = ("f", h.hexdigest())
            elif os.path.isdir(p):
                out[rel] = ("d", "")
            else:
                out[rel] = ("?", oct(st.st_mode))
    return out


def walk_zip(path, part):
    """The tree under <part>/ in a target-files zip, in walk()'s form; parent directories are implied."""
    import zipfile
    out = {}
    prefix = part.rstrip("/") + "/"
    with zipfile.ZipFile(path) as z:
        for i in z.infolist():
            if not i.filename.startswith(prefix):
                continue
            rel = i.filename[len(prefix):].rstrip("/")
            if not rel:
                continue
            parts = rel.split("/")
            if "" in parts or "." in parts or ".." in parts:
                sys.exit(f"compare: unsafe path in zip: {i.filename}")
            for n in range(1, len(parts)):
                out.setdefault("/".join(parts[:n]), ("d", ""))
            mode = (i.external_attr >> 16) & 0o170000
            if i.is_dir():
                out[rel] = ("d", "")
            elif mode == 0o120000:
                out[rel] = ("l", z.read(i).decode("utf-8", "surrogateescape"))
            else:
                h = hashlib.sha256()
                with z.open(i) as r:
                    while chunk := r.read(1 << 20):
                        h.update(chunk)
                out[rel] = ("f", h.hexdigest())
    return out


def main():
    root = None
    if len(sys.argv) in (5, 6) and sys.argv[2] == "--zip":
        if len(sys.argv) == 6 and sys.argv[5] != "--root":
            sys.exit(__doc__)
        img, tree = walk(sys.argv[1]), walk_zip(sys.argv[3], sys.argv[4])
        if len(sys.argv) == 6:
            root = walk_zip(sys.argv[3], "ROOT")
    elif len(sys.argv) == 3:
        img, tree = walk(sys.argv[1]), walk(sys.argv[2])
    else:
        sys.exit(__doc__)
    # system-as-root: the tree may correspond to the image's system/ subtree.
    bad = []
    # (decided by which way more of the tree's paths are found: the root of a system-as-root image shares names
    # such as etc, bin and lib with the system tree, so "no name in common" is not a test)
    sar = sum(("system/" + k) in img for k in tree) > sum(k in img for k in tree)
    if sar and root is not None:
        # The whole image: ROOT/ at the root, the partition tree under system/.
        clash = [k for k in root if k.startswith("system/")]
        if clash:
            sys.exit(f"compare: ROOT/ holds system/ entries ({clash[0]}); refusing")
        if root.get("system", ("d", "")) != ("d", ""):
            sys.exit("compare: ROOT/system is not a directory; refusing")
        whole = dict(root)
        whole["system"] = ("d", "")
        whole.update({"system/" + k: v for k, v in tree.items()})
        tree = whole
    elif sar:
        # Root-level entries outside system/ are not in this tree: fail closed until a reviewed ROOT
        # comparison exists for them.
        bad += [f"only in image (root): {k}" for k in img
                if k != "system" and not k.startswith("system/") and k.split("/")[0] not in IMAGE_ONLY]
        img = {k[len("system/"):]: v for k, v in img.items() if k.startswith("system/")}
    for k, v in tree.items():
        if k not in img:
            bad.append(f"missing in image: {k}")
        elif img[k] != v:
            bad.append(f"differs: {k}")
    for k in img:
        if k not in tree and k.split("/")[0] not in IMAGE_ONLY:
            bad.append(f"only in image: {k}")
    for b in bad[:50]:
        print(b, file=sys.stderr)
    if bad:
        sys.exit(f"compare: {len(bad)} difference(s)")
    print(f"compare: {len(tree)} paths identical")


if __name__ == "__main__":
    main()
