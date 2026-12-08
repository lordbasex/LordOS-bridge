#!/usr/bin/env python3
"""flatten-apex.py: unpack every pre-installed APEX payload into <partition>/apex/<apex name>/ in $OUT.

lordos-android runs in lord-droid's unprivileged user namespace, where apexd cannot set up the loop (and
device-mapper) devices it needs to mount an APEX payload image. With ro.lordos.apex.flattened=true, our apexd
patch (patches/<base>/system/apex/0001-apexd-flattened-payloads.patch) bind-mounts these directories instead
(docs/ANDROID-IMAGE.md §3.5). The .apex files stay where they are: apexd still opens and checks them.

Each directory also gets `lordos-apex-file` (the .apex file name), which apexd uses to tie a bind mount back
to its package when it rebuilds its database from /proc/mounts.

The build packs only the files named in obj/PACKAGING/<image>_intermediates/file_list.txt (build_image.py
--input-directory-filter-file), so every unpacked file and directory is also added to the file list of the
image that holds it (system or vendor). The lines are added once; make writes the list again only when the
image's module set changes, and the next run of this script adds them again.

  flatten-apex.py <PRODUCT_OUT> <HOST_OUT>

Idempotent: a directory newer than its .apex is kept. Prints the number of APEXes and the bytes added.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

# APEX folders in the staging tree. system_ext and product sit inside the system image in this product
# (out/system/system_ext), and in their own image in others (out/system_ext).
PARTITIONS = ("system", "system/system_ext", "system/product", "system_ext", "product", "vendor")
# The images that are built, by their root in the staging tree
IMAGES = ("system", "vendor")


def tree_size(path):
    total = 0
    for root, _dirs, files in os.walk(path):
        for f in files:
            p = os.path.join(root, f)
            if not os.path.islink(p):
                total += os.path.getsize(p)
    return total


def tree_entries(path):
    """Every directory and file under path (itself included), sorted, as absolute paths."""
    entries = [path]
    for root, dirs, files in os.walk(path):
        dirs.sort()
        entries += [os.path.join(root, d) for d in dirs]
        entries += [os.path.join(root, f) for f in sorted(files)]
    return entries


def add_to_file_lists(out, dests):
    """Name every unpacked entry in the file list of the image whose root holds it."""
    for image in IMAGES:
        root = os.path.join(out, image)
        lst = os.path.join(out, "obj", "PACKAGING", f"{image}_intermediates", "file_list.txt")
        mine = []
        for dest in dests:
            if os.path.commonpath([root, dest]) == root:
                mine += [os.path.relpath(e, root) for e in tree_entries(dest)]
        if not mine:
            continue
        if not os.path.isfile(lst):
            sys.exit(f"{lst}: missing (build the {image} image first)")
        with open(lst) as f:
            # build_image.py stops at the first empty line, so none may come before ours
            have = [line.rstrip("\n") for line in f if line.strip()]
        known = set(have)
        new = [e for e in mine if e not in known]
        with open(lst + ".tmp", "w") as f:
            f.writelines(line + "\n" for line in have + new)
        os.replace(lst + ".tmp", lst)
        print(f"flatten-apex: {image} file list +{len(new)} entries ({len(mine)} unpacked)")


def main(out, host_out):
    deapexer = [os.path.join(host_out, "bin", "deapexer"),
                "--debugfs_path", os.path.join(host_out, "bin", "debugfs_static"),
                "--fsckerofs_path", os.path.join(host_out, "bin", "fsck.erofs")]
    env = dict(os.environ, ANDROID_HOST_OUT=host_out)
    count = added = 0
    dests = []
    for part in PARTITIONS:
        apex_dir = os.path.join(out, part, "apex")
        if not os.path.isdir(apex_dir) or os.path.islink(os.path.join(out, part)):
            continue
        for fname in sorted(os.listdir(apex_dir)):
            if not fname.endswith((".apex", ".capex")):
                continue
            apex = os.path.join(apex_dir, fname)
            info = subprocess.run(deapexer + ["info", apex], env=env, check=True,
                                  capture_output=True, text=True).stdout
            name = json.loads(info)["name"]
            if not name or "/" in name or name.startswith("."):
                sys.exit(f"{apex}: bad manifest name {name!r}")
            dest = os.path.join(apex_dir, name)
            stamp = os.path.join(dest, "lordos-apex-file")
            dests.append(dest)
            if os.path.isfile(stamp) and os.path.getmtime(stamp) >= os.path.getmtime(apex):
                count += 1
                added += tree_size(dest)
                continue
            with tempfile.TemporaryDirectory(dir=apex_dir, prefix=".flatten-") as tmp:
                payload = os.path.join(tmp, "payload")
                subprocess.run(deapexer + ["extract", apex, payload], env=env, check=True)
                if not os.path.isfile(os.path.join(payload, "apex_manifest.pb")):
                    sys.exit(f"{apex}: no apex_manifest.pb in the payload")
                with open(os.path.join(payload, "lordos-apex-file"), "w") as f:
                    f.write(fname + "\n")
                if os.path.lexists(dest):
                    shutil.rmtree(dest)
                os.rename(payload, dest)
            count += 1
            added += tree_size(dest)
            print(f"flattened {part}/apex/{fname} -> {part}/apex/{name}/")
    add_to_file_lists(out, dests)
    print(f"flatten-apex: {count} APEXes, {added / 1048576:.0f} MiB of unpacked payloads")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
