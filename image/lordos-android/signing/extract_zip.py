#!/usr/bin/env python3
"""Extract a zip for sign.sh without trusting the file system around it.

    extract_zip.py <zip> <dest dir>

- The zip itself must be a regular file, opened without following a link.
- dest must not exist yet (it is created here) or be an empty real directory; a link is refused, never resolved.
- Entries become regular files created with O_EXCL | O_NOFOLLOW, never links; no entry may leave dest (absolute
  names, `..`), and no directory on the way may be a link.
"""
import os
import shutil
import stat
import sys
import zipfile


def die(msg):
    sys.exit("extract_zip: " + msg)


def main():
    if len(sys.argv) != 3:
        die("usage: extract_zip.py <zip> <dest dir>")
    src, dest = sys.argv[1], os.path.abspath(sys.argv[2])
    try:
        fd = os.open(src, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
    except OSError as e:
        die(f"{src}: {e.strerror} (a link is refused)")
    if not stat.S_ISREG(os.fstat(fd).st_mode):
        die(f"{src} is not a regular file")
    if os.path.islink(dest):
        die(f"{dest} is a link")
    if os.path.exists(dest):
        if not os.path.isdir(dest) or os.listdir(dest):
            die(f"{dest} exists and is not an empty directory")
    else:
        os.mkdir(dest, 0o700)
    with os.fdopen(fd, "rb") as f, zipfile.ZipFile(f) as z:
        for i in z.infolist():
            name = i.filename
            parts = [p for p in name.split("/") if p not in ("", ".")]
            if name.startswith("/") or ".." in parts or "\\" in name:
                die("unsafe path in zip: " + name)
            if not parts:
                continue
            here = dest
            dirs = parts if i.is_dir() else parts[:-1]
            for p in dirs:
                here = os.path.join(here, p)
                if os.path.islink(here):
                    die("a link on the way: " + name)
                if not os.path.isdir(here):
                    os.mkdir(here, 0o700)
            if i.is_dir():
                continue
            target = os.path.join(here, parts[-1])
            out = os.open(target, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
            with z.open(i) as r, os.fdopen(out, "wb") as w:
                shutil.copyfileobj(r, w, 1 << 20)


if __name__ == "__main__":
    main()
