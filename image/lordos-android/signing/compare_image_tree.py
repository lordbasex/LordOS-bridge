#!/usr/bin/env python3
"""Check that a partition image holds exactly the verified target-files tree.

Usage: compare_image_tree.py <extracted image dir> <verified tree dir, e.g. tf/SYSTEM>   (run with python3 -I)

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


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    img, tree = walk(sys.argv[1]), walk(sys.argv[2])
    # system-as-root: the tree may correspond to the image's system/ subtree.
    bad = []
    if not set(tree) & set(img) and any(k.startswith("system/") for k in img):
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
