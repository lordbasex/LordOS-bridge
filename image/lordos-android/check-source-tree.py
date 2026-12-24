#!/usr/bin/env python3
"""check-source-tree.py: the Android source tree is the reviewed pin plus our patches, and nothing else.

A release image is only as good as the sources it was built from, and the tree is a working folder that people and
scripts edit. build.sh build runs this before the build and again after it; any difference stops the release.

  check-source-tree.py --base lineage-24.0 [--jobs N] [--report FILE] <source tree> <recipe folder>

1. What must be there. For every project of <recipe>/manifests/<base>.pinned.xml: the files of the pinned commit, plus
   Waydroid's patches for it (the patch files of vendor/extra's own pinned commit), plus ours (patches/<base>/). The
   result is worked out in a scratch repository that only borrows the project's objects, so the project's index,
   config, attributes, hooks, replace refs and grafts have no say in it. To that come the manifest's links and
   copies, device/lordos as the recipe has it, and the libraries of prebuilts/mesa-tools (joined).
2. What is there. This script walks the whole tree itself and compares every file with that list: raw bytes (as a git
   blob hash; line endings as the pinned commit's .gitattributes asks; a Git LFS file, by the SHA-256 its pointer names), the executable bit, link targets. A file, link or
   empty folder that nothing accounts for fails, wherever it is, and so does a missing one.
Left out of the walk, by exact path: .repo, <project>/.git, and out/ and out-user/ (build-host.sh's TEST and release
builds) when they are Soong output folders, whose .out-dir mark also makes Soong skip them.

Besides, each project's HEAD must be the pin, or for a project Waydroid patches, a commit with exactly those files
(`repo manifest -r` records HEADs), and no project may have replace refs or grafts.

It does not protect against a compromised build user: whoever runs the build can change this script, the objects it
reads, or the files between two runs of it (docs/ANDROID-IMAGE.md section 6, trust assumption 2). It catches what is left
in a working tree by mistake or by a tool.

Nothing is written to the tree. Prints one line per problem and a summary; exits 1 on any problem.
"""
import argparse
import concurrent.futures
import hashlib
import os
import re
import stat
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

OUR_DEVICE = "device/lordos"
WAYDROID = "vendor/extra"
MESA = "prebuilts/mesa-tools"
OUTPUTS = ("out", "out-user")
MARKER = ".lordos-waydroid-patched"         # build.sh patch: empty
ENV = {"PATH": "/usr/bin:/bin", "HOME": "/nonexistent", "GIT_CONFIG_NOSYSTEM": "1", "GIT_CONFIG_GLOBAL": "/dev/null",
       "GIT_ATTR_NOSYSTEM": "1", "GIT_NO_REPLACE_OBJECTS": "1", "GIT_OPTIONAL_LOCKS": "0", "LC_ALL": "C"}
LFS = re.compile(rb"version https://git-lfs\.github\.com/spec/v1\n(?:ext-.*\n)*oid sha256:([0-9a-f]{64})\nsize (\d+)\n\Z")


class Bad(Exception):
    pass


def git(cwd, *args, env=None, ok=(0,)):
    p = subprocess.run(["git", "-c", "safe.directory=*", "-c", "core.fsmonitor=false", *args], cwd=cwd,
                       stdin=subprocess.DEVNULL, capture_output=True, env={**ENV, **(env or {})})
    if p.returncode not in ok:
        raise Bad("git %s: %s" % (args[0], p.stderr.decode("utf-8", "replace").strip()[:300]))
    return p


def out(cwd, *args, **kw):
    return git(cwd, *args, **kw).stdout.decode("utf-8", "surrogateescape").strip()


def blob_id(data):
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def hash_file(path, algo, head=b""):
    h = hashlib.new(algo, head)
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            h.update(chunk)
    return h.hexdigest()


def mode_of(st):
    return "120000" if stat.S_ISLNK(st.st_mode) else "100755" if st.st_mode & 0o100 else "100644"


def compare(items):
    """[(absolute path, mode, blob id)] -> [(path, what differs, blob id)]; runs in worker processes."""
    bad = []
    for p, mode, want in items:
        try:
            st = os.lstat(p)
            if stat.S_ISLNK(st.st_mode):
                have = blob_id(os.fsencode(os.readlink(p)))
            else:
                have = hash_file(p, "sha1", b"blob %d\0" % st.st_size)
        except OSError as e:
            bad.append((p, str(e), want))
            continue
        if have != want:
            bad.append((p, "bytes", want))
        elif mode_of(st) != mode:
            bad.append((p, "mode %s, not %s" % (mode_of(st), mode), want))
    return bad


class Scratch:
    """A bare repository of our own that borrows a project's objects: git reads nothing else of the project."""

    def __init__(self, path):
        self.t = tempfile.TemporaryDirectory(prefix="lordos-tree.")
        g = self.dir = self.t.name + "/g"
        os.makedirs(g + "/objects/info")
        os.makedirs(g + "/refs")
        with open(g + "/HEAD", "w") as f:
            f.write("ref: refs/heads/none\n")
        with open(g + "/config", "w") as f:
            f.write("[core]\n\trepositoryformatversion = 0\n\tbare = true\n")
        objects = os.path.realpath(os.path.join(path, out(path, "rev-parse", "--git-path", "objects")))
        with open(g + "/objects/info/alternates", "w") as f:
            f.write(objects + "\n")
        self.env = {"GIT_DIR": g, "GIT_INDEX_FILE": self.t.name + "/index"}

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.t.cleanup()

    def git(self, *a, **kw):
        return git(self.dir, *a, env=self.env, **kw)

    def tree(self, rev):
        return self.git("rev-parse", "--verify", rev + "^{tree}").stdout.decode().strip()

    def patched(self, tree, files):
        if not files:
            return tree
        self.git("read-tree", tree)
        for f in files:
            # (the second form is what `git am -3`, Waydroid's way, falls back to)
            if self.git("apply", "--cached", f, ok=(0, 1, 128)).returncode \
                    and self.git("apply", "--cached", "--3way", f, ok=(0, 1, 128)).returncode:
                raise Bad("%s does not apply" % os.path.basename(f))
        return self.git("write-tree").stdout.decode().strip()

    def files(self, tree):
        for e in self.git("ls-tree", "-r", "-z", "--full-tree", tree).stdout.split(b"\0"):
            if e:
                meta, name = e.split(b"\t", 1)
                mode, kind, blob = meta.decode().split()
                yield os.fsdecode(name), mode, kind, blob

    def blob(self, i):
        return self.git("cat-file", "blob", i).stdout


def patch_files(folder):
    try:
        return [os.path.join(folder, f) for f in sorted(os.listdir(folder)) if f.lower().endswith(".patch")]
    except FileNotFoundError:
        return []


class Checker:
    def __init__(self, top, recipe, base, jobs):
        self.top, self.recipe, self.base, self.jobs = os.path.realpath(top), os.path.realpath(recipe), base, jobs
        root = ET.parse(os.path.join(recipe, "manifests", base + ".pinned.xml")).getroot()
        self.projects = {(p.get("path") or p.get("name")).rstrip("/"): p for p in root.findall("project")}
        with open(os.path.join(recipe, "manifests", "waydroid.lock")) as f:
            sdk = {l.split()[2] for l in f if l.strip() and not l.startswith("#") and l.split()[0] == base}
        if len(sdk) != 1:
            raise Bad("no single SDK for %s in waydroid.lock" % base)
        self.wrel = "waydroid-patches/base-patches-%s/" % sdk.pop()
        self.ours = os.path.join(self.recipe, "patches", base)
        self.replaced = set()
        if os.path.exists(self.ours + "/waydroid-replaced.txt"):
            with open(self.ours + "/waydroid-replaced.txt") as f:
                self.replaced = {l.strip() for l in f if l.strip() and not l.startswith("#")}
        self.want = {}              # path under the tree -> (mode, blob id)
        self.empty = set()          # folders that are there with nothing in them
        self.bad, self.rows = [], []

    def expect(self, path, mode, blob):
        if self.want.setdefault(path, (mode, blob)) != (mode, blob):
            self.bad.append("%s: two projects want it to be different files" % path)

    # Waydroid's patch files, from vendor/extra's pinned commit (never from its working tree)
    def waydroid(self, dst):
        found = {}
        with Scratch(os.path.join(self.top, WAYDROID)) as s:
            for f, _, kind, blob in s.files(s.tree(self.projects[WAYDROID].get("revision"))):
                if kind == "blob" and f.startswith(self.wrel) and f.lower().endswith(".patch"):
                    rel = f[len(self.wrel):]
                    p = os.path.join(dst, rel)
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    with open(p, "wb") as o:
                        o.write(s.blob(blob))
                    if rel not in self.replaced:
                        found.setdefault(os.path.dirname(rel), []).append(p)
        return {k: sorted(v) for k, v in found.items()}

    def project(self, name, way):
        path, pin = os.path.join(self.top, name), self.projects[name].get("revision", "")
        if not re.fullmatch(r"[0-9a-f]{40}", pin):
            raise Bad("no commit SHA in the pinned manifest")
        if not os.path.lexists(path + "/.git"):
            raise Bad("not checked out")
        common = os.path.join(path, out(path, "rev-parse", "--git-common-dir"))
        if out(path, "for-each-ref", "refs/replace/"):
            raise Bad("it has replace refs (refs/replace/)")
        if os.path.lexists(common + "/info/grafts"):
            raise Bad("it has grafts (info/grafts)")
        head = out(path, "rev-parse", "HEAD")
        ours = patch_files(os.path.join(self.ours, name))
        with Scratch(path) as s:
            base = s.patched(s.tree(pin), way)
            if head != pin and (not way or s.tree(head) != base):
                raise Bad("HEAD is %s, not the pin %s%s" % (head[:12], pin[:12],
                          " plus Waydroid's %d patches" % len(way) if way else ""))
            if way and head == pin and s.tree(pin) != base:
                raise Bad("HEAD is the pin without Waydroid's %d patches" % len(way))
            final = s.patched(base, ours)
            files = list(s.files(final))
        return name, pin, base, final, len(way), len(ours), files

    def links(self):
        for p, e in self.projects.items():
            for kind in ("linkfile", "copyfile"):
                for l in e.findall(kind):
                    yield l.get("dest"), kind, os.path.join(self.top, p, l.get("src"))

    # manifest links and copies: name -> check of what is there
    def check_link(self, rel, kind, src):
        p = os.path.join(self.top, rel)
        if kind == "linkfile":
            if not os.path.islink(p) or os.path.realpath(p) != os.path.realpath(src):
                self.bad.append("%s does not link to %s" % (rel, os.path.relpath(src, self.top)))
        elif os.path.islink(p) or not os.path.isfile(p) or hash_file(p, "sha256") != hash_file(src, "sha256"):
            self.bad.append("%s is not a copy of %s" % (rel, os.path.relpath(src, self.top)))

    # our device folder: the recipe's (build.sh copy-device), plus the boot animation the recipe generated
    def device(self):
        src = os.path.join(self.recipe, OUR_DEVICE)
        pairs = [(os.path.relpath(os.path.join(r, f), src), os.path.join(r, f)) for r, ds, fs in os.walk(src)
                 for f in fs + [d for d in ds if os.path.islink(os.path.join(r, d))]]
        gen = os.path.join(self.recipe, "bootanimation", "out", "bootanimation.zip")
        if os.path.isfile(gen):
            pairs.append(("lordos_android_x86_64/media/bootanimation.zip", gen))
        for rel, p in pairs:
            st = os.lstat(p)
            if stat.S_ISLNK(st.st_mode):
                b = blob_id(os.fsencode(os.readlink(p)))
            else:
                b = hash_file(p, "sha1", b"blob %d\0" % st.st_size)
            self.expect(OUR_DEVICE + "/" + rel, mode_of(st), b)

    # libLLVM, joined from its chunks by build.sh mesa-tools: only the names with a tracked <name>.sha256, only that hash
    def mesa(self):
        joined = {}
        for f in [f for f in self.want if f.startswith(MESA + "/") and f.endswith(".sha256")]:
            lib = f[:-len(".sha256")]
            if lib not in self.want:
                joined[lib] = f
        return joined

    def walk(self, links, joined):
        """Every file that is expected and there; the rest is reported."""
        seen, dotgit = set(), {p + "/.git" for p in self.projects}
        stack = [""]
        while stack:
            d = stack.pop()
            with os.scandir(os.path.join(self.top, d)) as it:
                entries = sorted(it, key=lambda e: e.name)
            entries = [e for e in entries if not (d == "" and (e.name == ".repo" or self.output(e)))]
            if not entries and d not in self.empty:
                self.bad.append("%s/ is an empty folder that nothing accounts for" % (d or "."))
            for e in entries:
                r = d + "/" + e.name if d else e.name
                if r in dotgit:
                    continue
                if r in links:
                    self.check_link(r, *links[r])
                    seen.add(r)
                elif r in self.want:
                    if e.is_symlink() or e.is_file(follow_symlinks=False):
                        seen.add(r)
                    else:
                        self.bad.append("%s is not a file" % r)
                        seen.add(r)
                elif r in joined:
                    with open(os.path.join(self.top, joined[r])) as f:
                        sha = f.read().split()[:1]
                    if e.is_symlink() or not e.is_file() or [hash_file(e.path, "sha256")] != sha:
                        self.bad.append("%s does not match %s" % (r, joined[r]))
                elif r == MARKER and e.is_file(follow_symlinks=False) and e.stat().st_size == 0:
                    pass
                elif e.is_dir(follow_symlinks=False):
                    stack.append(r)
                else:
                    self.bad.append("%s is in the tree and nothing accounts for it" % r)
        return seen

    @staticmethod
    def output(e):
        return e.name in OUTPUTS and e.is_dir(follow_symlinks=False) and os.path.isfile(e.path + "/.out-dir")

    def checked_out(self, rel, blob):
        """Whether a file whose bytes are not its blob's is how git writes that blob to a working tree: with the line
        endings the pinned commit's own .gitattributes asks for (eol=crlf, about 600 Windows files), or, for a Git LFS
        pointer, the file whose size and SHA-256 it names. Worked out in the scratch repository: attributes from the
        pinned commit only, and no filter program exists there."""
        p, owner = os.path.join(self.top, rel), rel
        while owner not in self.projects:
            if "/" not in owner:
                return False
            owner = owner.rsplit("/", 1)[0]
        pin = self.projects[owner].get("revision")
        with Scratch(os.path.join(self.top, owner)) as s:
            r = s.git("--attr-source=" + pin, "cat-file", "--filters", "--path=" + rel[len(owner) + 1:], blob, ok=range(256))
        if r.returncode:                # (a blob our own patches made is not in the project: compared raw only)
            return False
        if len(r.stdout) < 1024 and (m := LFS.match(r.stdout)):
            return os.path.getsize(p) == int(m[2]) and hash_file(p, "sha256") == m[1].decode()
        return hash_file(p, "sha256") == hashlib.sha256(r.stdout).hexdigest()

    def run(self):
        if WAYDROID not in self.projects:
            raise Bad("the pinned manifest has no " + WAYDROID)
        with tempfile.TemporaryDirectory(prefix="lordos-way.") as t, \
                concurrent.futures.ThreadPoolExecutor(self.jobs) as ex:
            way = self.waydroid(t)
            # a patch for a project that is not in the manifest would be silently left out
            for d in {os.path.relpath(r, self.ours) for r, _, fs in os.walk(self.ours) if any(f.endswith(".patch") for f in fs)} | set(way):
                if d not in self.projects:
                    self.bad.append("patches for %s, which is not in the pinned manifest" % d)
            jobs = {n: ex.submit(self.project, n, way.get(n, [])) for n in self.projects}
            for n, j in jobs.items():
                try:
                    *row, files = j.result()
                except (Bad, OSError) as e:
                    self.bad.append("%s: %s" % (n, e))
                    continue
                self.rows.append(row)
                for f, mode, kind, blob in files:
                    if kind == "blob":
                        self.expect(n + "/" + f, mode, blob)
                    else:                           # a submodule: repo leaves an empty folder there
                        self.empty.add(n + "/" + f)
        self.device()
        links = {d: (kind, src) for d, kind, src in self.links()}
        joined = self.mesa()
        seen = self.walk(links, joined)
        missing = [r for r in list(self.want) + list(links) if r not in seen]
        self.bad += ["%s is missing" % r for r in missing]
        lm = os.path.join(self.top, ".repo", "local_manifests")
        if os.path.lexists(lm) and (not os.path.isdir(lm) or os.listdir(lm)):
            self.bad.append(".repo/local_manifests holds manifests")
        todo = [(os.path.join(self.top, r), *self.want[r]) for r in sorted(seen) if r in self.want and r not in links]
        chunks = [todo[i:i + 400] for i in range(0, len(todo), 400)]
        with concurrent.futures.ProcessPoolExecutor(self.jobs) as ex:
            for res in ex.map(compare, chunks):
                for p, why, blob in res:
                    r = os.path.relpath(p, self.top)
                    if why == "bytes" and not os.path.islink(p) and self.checked_out(r, blob):
                        continue
                    self.bad.append("%s is not what it must be (%s)" % (r, why))
        self.count = len(todo)


def main():
    a = argparse.ArgumentParser()
    a.add_argument("--base", required=True)
    a.add_argument("--jobs", type=int, default=6)
    a.add_argument("--report")
    a.add_argument("top")
    a.add_argument("recipe")
    o = a.parse_args()
    try:
        c = Checker(o.top, o.recipe, o.base, o.jobs)
        c.run()
    except (Bad, OSError, ET.ParseError) as e:
        sys.exit("check-source-tree: %s" % e)
    for b in c.bad[:200]:
        print("DIFFERS  " + b)
    s = "source tree: %d files of %d projects compared with the pin plus our patches (%d projects with Waydroid's, %d with ours); %d problems" % (
        c.count, len(c.rows), sum(1 for r in c.rows if r[4]), sum(1 for r in c.rows if r[5]), len(c.bad))
    print(s)
    if o.report:
        with open(o.report, "w") as f:
            f.write("# %s\n# project  pinned commit  tree with Waydroid's patches  tree built  Waydroid patches  our patches\n" % s)
            f.writelines("DIFFERS %s\n" % b for b in c.bad)
            f.writelines("%s %s %s %s %d %d\n" % tuple(r) for r in sorted(c.rows))
    sys.exit(1 if c.bad else 0)


if __name__ == "__main__":
    main()
