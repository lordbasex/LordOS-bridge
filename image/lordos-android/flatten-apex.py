#!/usr/bin/env python3
"""flatten-apex.py: unpack every pre-installed APEX payload into <partition>/apex/<apex name>/ in $OUT.

lordos-android runs in lord-droid's unprivileged user namespace, where apexd cannot set up the loop (and
device-mapper) devices it needs to mount an APEX payload image. With ro.lordos.apex.flattened=true, our apexd
patch (patches/<base>/system/apex/0001-apexd-flattened-payloads.patch) bind-mounts these directories instead
(docs/ANDROID-IMAGE.md §3.5). The .apex files stay where they are: apexd still opens and checks them.

Each directory also gets `lordos-apex-file` (the .apex file name), which apexd uses to tie a bind mount back
to its package when it rebuilds its database from /proc/mounts.

  flatten-apex.py <PRODUCT_OUT> <HOST_OUT>

Idempotent: a directory newer than its .apex is kept. Prints the number of APEXes and the bytes added.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

PARTITIONS = ("system", "system_ext", "product", "vendor")


def tree_size(path):
    total = 0
    for root, _dirs, files in os.walk(path):
        for f in files:
            p = os.path.join(root, f)
            if not os.path.islink(p):
                total += os.path.getsize(p)
    return total


def main(out, host_out):
    deapexer = [os.path.join(host_out, "bin", "deapexer"),
                "--debugfs_path", os.path.join(host_out, "bin", "debugfs_static"),
                "--fsckerofs_path", os.path.join(host_out, "bin", "fsck.erofs")]
    env = dict(os.environ, ANDROID_HOST_OUT=host_out)
    count = added = 0
    for part in PARTITIONS:
        apex_dir = os.path.join(out, part, "apex")
        if not os.path.isdir(apex_dir):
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
    print(f"flatten-apex: {count} APEXes, {added / 1048576:.0f} MiB of unpacked payloads")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
