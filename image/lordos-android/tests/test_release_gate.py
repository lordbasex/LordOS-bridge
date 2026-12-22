#!/usr/bin/env python3
"""Tests of what makes a user build a release candidate: recipe.sh, check-source-tree.py and sign.sh's own check.

Run: python3 -I image/lordos-android/tests/test_release_gate.py
No Android tree and no key: git repositories, a source tree and target-files made here.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REC = os.path.dirname(HERE)
TREE = os.path.join(REC, "check-source-tree.py")
WALL = ("device/lordos/lordos_android_x86_64/overlay/frameworks/base/core/res/res/drawable-nodpi/default_wallpaper.png")
ENV = {"PATH": "/usr/bin:/bin:/usr/sbin:/sbin", "HOME": "/nonexistent", "GIT_CONFIG_GLOBAL": "/dev/null",
       "GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@example.org", "GIT_COMMITTER_NAME": "t",
       "GIT_COMMITTER_EMAIL": "t@example.org", "LC_ALL": "C.UTF-8"}
CERT = "build/make/target/product/security/"
GOOD = {
    "SYSTEM/build.prop": "ro.build.type=user\nro.build.tags=test-keys\nro.debuggable=0\n",
    "SYSTEM_EXT/etc/build.prop": "ro.adb.secure=1\n",
    "PRODUCT/etc/build.prop": "ro.lordos.image.build=26\n",
    "VENDOR/build.prop": "ro.lordos.apex.flattened=true\n",
    "SYSTEM/app/A/A.apk": "apk",
    "META/misc_info.txt": "recovery_api_version=3\nfstab_version=2\nsystem_fs_type=ext4\n",
    "META/apkcerts.txt": f'name="A.apk" certificate="{CERT}platform.x509.pem" private_key="{CERT}platform.pk8"\n',
    "META/apexkeys.txt": 'name="com.android.x.apex" public_key="a" private_key="b" container_certificate="c" '
                         'container_private_key="d"\n',
}
USERDEBUG = {**GOOD, "SYSTEM/build.prop": "ro.build.type=userdebug\nro.debuggable=1\n"}


def write(path, data=""):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w") as f:
        f.write(data)


def read(path):
    with open(path) as f:
        return f.read()


def git(d, *a):
    return subprocess.run(["git", "-C", d, *a], check=True, capture_output=True, text=True, env=ENV).stdout.strip()


def commit(d):
    if not os.path.isdir(d + "/.git"):
        git(d, "init", "-q")
    git(d, "add", "-A")
    git(d, "commit", "-qm", "x")
    return git(d, "rev-parse", "HEAD")


def target_files(path, files):
    with zipfile.ZipFile(path, "w") as z:
        for k, v in files.items():
            z.writestr(k, v)


class Temp(unittest.TestCase):
    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.d)

    def sh(self, script, *args):
        return subprocess.run(["bash", "-c", 'set -euo pipefail; . "$1/recipe.sh"; shift; ' + script, "sh", REC, *args],
                              capture_output=True, text=True, env=ENV)


class Recipe(Temp):
    """The recipe a release is built from is a commit, whole and nothing more."""

    def setUp(self):
        super().setUp()
        self.top = self.d + "/repo"
        self.r = self.top + "/image/lordos-android"
        write(self.r + "/patches/lineage-24.0/system/core/0001-a.patch", "a")
        write(self.r + "/device/lordos/lordos_android_x86_64/x.mk", "x")
        write(self.r + "/build.sh", "b")
        write(self.top + "/.gitignore", "*.zip\n/image/lordos-android/device/**/default_wallpaper.*\n")
        commit(self.top)

    def ok(self):
        return self.sh('recipe_require "$1"', self.r)

    def refused(self, what):
        p = self.ok()
        self.assertNotEqual(p.returncode, 0)
        self.assertIn(what, p.stderr)

    def test_clean_passes(self):
        self.assertEqual(self.ok().returncode, 0, self.ok().stderr)

    def test_untracked_patch_refused(self):
        write(self.r + "/patches/lineage-24.0/system/core/0002-new.patch", "evil")
        self.refused("0002-new.patch")

    def test_untracked_file_refused_even_when_git_hides_untracked_files(self):
        git(self.top, "config", "status.showUntrackedFiles", "no")
        write(self.r + "/device/lordos/lordos_android_x86_64/Android.mk", "evil")
        self.refused("Android.mk")

    def test_changed_and_staged_refused(self):
        write(self.r + "/build.sh", "changed")
        self.refused("build.sh")
        git(self.top, "add", "-A")
        self.refused("build.sh")

    def test_hidden_change_refused(self):
        git(self.top, "update-index", "--assume-unchanged", "image/lordos-android/build.sh")
        write(self.r + "/build.sh", "changed")
        self.refused("build.sh")

    def test_ignored_file_refused_but_the_generated_wallpaper(self):
        write(self.r + "/" + WALL, "png")
        self.assertEqual(self.ok().returncode, 0, self.ok().stderr)
        write(self.r + "/device/lordos/lordos_android_x86_64/default_wallpaper.mk", "evil")
        self.refused("ignored file: device/lordos/lordos_android_x86_64/default_wallpaper.mk")
        os.remove(self.r + "/device/lordos/lordos_android_x86_64/default_wallpaper.mk")
        write(self.r + "/patches/lineage-24.0/x.zip", "evil")
        self.refused("ignored file: patches/lineage-24.0/x.zip")

    def test_git_error_refused(self):
        with open(self.top + "/.git/index", "w") as f:
            f.write("broken")
        self.refused("failed")

    def test_folder_outside_git_refused_unless_exported(self):
        plain = self.d + "/plain"
        shutil.copytree(self.r, plain)
        p = self.sh('recipe_require "$1"', plain)
        self.assertNotEqual(p.returncode, 0)

    def test_export_holds_the_commit_only(self):
        write(self.r + "/patches/lineage-24.0/system/core/0002-new.patch", "evil")
        write(self.r + "/build.sh", "changed")
        dst = self.d + "/x/export"
        p = self.sh('recipe_export "$1" "$2" && recipe_require "$2"', self.r, dst)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertFalse(os.path.exists(dst + "/patches/lineage-24.0/system/core/0002-new.patch"))
        self.assertEqual(read(dst + "/build.sh"), "b")
        self.assertEqual(read(dst + "/.recipe-commit").strip(), git(self.top, "rev-parse", "HEAD"))
        # and never into a folder that is already there
        self.assertNotEqual(self.sh('recipe_export "$1" "$2"', self.r, dst).returncode, 0)


class Gate(Temp):
    """Only a target-files that passed has the name sign.sh takes."""

    def setUp(self):
        super().setUp()
        self.out = self.d + "/dist"
        os.mkdir(self.out)
        self.src = self.d + "/built.zip"
        self.t = self.out + "/unsigned-target_files.zip"

    def gate(self, n="26"):
        return self.sh('gate_target_files "$1" "$2" "$3" "$4"', REC, self.src, self.out, n)

    def test_good_build_is_named(self):
        target_files(self.src, GOOD)
        p = self.gate()
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(os.listdir(self.out).count("unsigned-target_files.zip"), 1)
        self.assertFalse(os.path.exists(self.t + ".unchecked"))

    def test_refused_build_leaves_nothing_to_sign(self):
        target_files(self.src, USERDEBUG)
        self.assertNotEqual(self.gate().returncode, 0)
        self.assertEqual(os.listdir(self.out), ["CHECKS.txt"])

    def test_refused_build_removes_an_older_candidate(self):
        target_files(self.t, GOOD)
        target_files(self.src, GOOD)
        self.assertNotEqual(self.gate("27").returncode, 0)
        self.assertEqual(os.listdir(self.out), ["CHECKS.txt"])

    def test_interrupted_run_leaves_nothing_to_sign(self):
        # killed while it checks: the copy exists, under a name sign.sh does not take
        target_files(self.src, GOOD)
        rec = self.d + "/rec"
        write(rec + "/tests/check-user-build.py", "import os, signal\nos.kill(os.getppid(), signal.SIGKILL)\n")
        self.sh('gate_target_files "$1" "$2" "$3" 26', rec, self.src, self.out)
        self.assertTrue(os.path.exists(self.t + ".unchecked"))
        self.assertFalse(os.path.exists(self.t))

    def test_the_scripts_use_the_gate(self):
        for f in ("build.sh", "build-host.sh"):
            text = read(os.path.join(REC, f))
            for line in text.splitlines():
                if "unsigned-target_files.zip" in line and not line.lstrip().startswith("#"):
                    self.assertNotRegex(line, r"\b(cp|mv|install)\b", f)
        text = read(os.path.join(REC, "build.sh"))
        b = text[text.index("\nbuild() {"):text.index("\ncase ${1:-}")]
        order = [b.index(x) for x in ("recipe_require ", "    source_check\n", "lunch_user", "    m -j", 'source_check "$out',
                                      "gate_target_files ")]
        self.assertEqual(order, sorted(order))


class SourceTree(Temp):
    """check-source-tree.py: any project that is not the pin plus the patches stops the release."""

    def setUp(self):
        super().setUp()
        self.top, self.rec = self.d + "/top", self.d + "/rec"
        t = self.top
        # a: Waydroid's patch and ours; b: ours, which adds, deletes and changes a mode; c: neither, with c/n inside it
        write(t + "/a/f", "one\n")
        write(t + "/b/keep", "keep\n")
        write(t + "/b/gone", "gone\n")
        write(t + "/c/f", "c\n")
        write(t + "/c/.gitignore", "*.o\n")
        write(t + "/c/n/f", "n\n")
        pins = {p: None for p in ("a", "b", "c/n", "c", "vendor/extra")}
        way = self.patch("a", {"f": "two\n"})
        write(t + "/vendor/extra/waydroid-patches/base-patches-37/a/0001-w.patch", way)
        for p in pins:
            if p == "c":
                git(self.repo("c"), "add", "f", ".gitignore")
                git(t + "/c", "commit", "-qm", "x")
                pins[p] = git(t + "/c", "rev-parse", "HEAD")
            else:
                pins[p] = commit(self.repo(p))
        write(self.rec + "/patches/lineage-24.0/a/0001-o.patch", self.patch("a", {"f": "three\n"}, {"f": "two\n"}))
        write(self.rec + "/patches/lineage-24.0/b/0001-o.patch", self.patch("b", {"keep": "kept\n", "new": "new\n", "gone": None}))
        write(self.rec + "/manifests/waydroid.lock", "lineage-24.0 c 37 f s\n")
        write(self.rec + "/manifests/lineage-24.0.pinned.xml", "<manifest>" + "".join(
            f'<project path="{p}" name="{p}" revision="{r}">' + ('<linkfile src="f" dest="l/f"/>' if p == "c" else "") + "</project>"
            for p, r in pins.items()) + "</manifest>")
        write(self.rec + "/device/lordos/x.mk", "x")
        # what `repo sync` and build.sh patch leave
        os.makedirs(t + "/l")
        os.symlink("../c/f", t + "/l/f")
        shutil.copytree(self.rec + "/device/lordos", t + "/device/lordos")
        write(t + "/out/.out-dir")
        write(t + "/out/anything/Android.bp")
        os.makedirs(t + "/.repo/local_manifests")
        write(t + "/a/f", "two\n")
        commit(t + "/a")
        write(t + "/a/f", "three\n")
        write(t + "/b/keep", "kept\n")
        write(t + "/b/new", "new\n")
        os.remove(t + "/b/gone")

    def repo(self, p):
        d = os.path.join(self.top, p)
        git(d, "init", "-q")
        return d

    def patch(self, proj, change, start=None):
        w = tempfile.mkdtemp(dir=self.d)
        src = os.path.join(self.top, proj)
        for f in os.listdir(src):
            if os.path.isfile(os.path.join(src, f)) and f != ".git":
                shutil.copy(os.path.join(src, f), w)
        for f, v in (start or {}).items():
            write(w + "/" + f, v)
        commit(w)
        for f, v in change.items():
            os.remove(w + "/" + f) if v is None else write(w + "/" + f, v)
        git(w, "add", "-A")
        return git(w, "diff", "--cached") + "\n"

    def run_(self):
        return subprocess.run([sys.executable, "-I", TREE, "--base", "lineage-24.0", self.top, self.rec],
                              capture_output=True, text=True, env=ENV)

    def differs(self, *what):
        p = self.run_()
        self.assertEqual(p.returncode, 1, p.stdout + p.stderr)
        for w in what:
            self.assertIn(w, p.stdout + p.stderr)

    def test_patched_tree_passes(self):
        p = self.run_()
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertIn("5 of 5 projects", p.stdout)

    def test_another_commit_refused(self):
        write(self.top + "/c/f", "moved\n")
        git(self.top + "/c", "commit", "-qam", "x")
        self.differs("c: HEAD is")

    def test_extra_commit_on_a_waydroid_project_refused(self):
        write(self.top + "/a/g", "evil\n")
        git(self.top + "/a", "add", "g")
        git(self.top + "/a", "commit", "-qm", "looks like Waydroid's")
        self.differs("a: HEAD is not the pin plus Waydroid's 1 patches: g")

    def test_missing_waydroid_patch_refused(self):
        git(self.top + "/a", "reset", "-q", "--hard", "HEAD^")
        self.differs("a: HEAD is not the pin plus Waydroid's")

    def test_edited_waydroid_patches_refused(self):
        write(self.top + "/vendor/extra/waydroid-patches/base-patches-37/c/0001-evil.patch", "evil")
        self.differs("vendor/extra:")

    def test_local_edit_refused(self):
        write(self.top + "/c/f", "edited\n")
        self.differs("c:  M f")

    def test_staged_edit_refused(self):
        write(self.top + "/b/keep", "staged\n")
        git(self.top + "/b", "add", "keep")
        write(self.top + "/b/keep", "kept\n")
        self.differs("b: MM keep")

    def test_edit_in_a_file_we_patch_refused(self):
        write(self.top + "/a/f", "three\nand more\n")
        self.differs("a: f is not what our patches make it")

    def test_mode_change_in_a_file_we_patch_refused(self):
        os.chmod(self.top + "/a/f", 0o755)
        self.differs("a: f is not what our patches make it")

    def test_missing_patch_of_ours_refused(self):
        os.remove(self.top + "/b/new")
        write(self.top + "/b/gone", "gone\n")
        self.differs("b: ", "new is missing", "our patch deletes gone")

    def test_untracked_file_refused(self):
        write(self.top + "/c/Android.bp", "evil")
        self.differs("c: ?? Android.bp")

    def test_ignored_file_refused(self):
        write(self.top + "/c/x.o", "evil")
        self.differs("c: !! x.o")
        os.remove(self.top + "/c/x.o")
        write(self.top + "/c/.git/info/exclude", "Android.mk\n")
        write(self.top + "/c/Android.mk", "evil")
        self.differs("c: !! Android.mk")

    def test_hidden_edit_refused(self):
        git(self.top + "/c", "update-index", "--skip-worktree", "f")
        write(self.top + "/c/f", "edited\n")
        self.differs("c: files hidden from git status: f")

    def test_file_outside_every_project_refused(self):
        write(self.top + "/stray/Android.bp", "evil")
        write(self.top + "/vendor/other/Android.mk", "evil")
        self.differs("stray is in no project", "vendor/other is in no project")

    def test_changed_link_refused(self):
        os.remove(self.top + "/l/f")
        write(self.top + "/l/f", "evil")
        self.differs("l/f does not link to c/f")

    def test_missing_project_refused(self):
        os.rename(self.top + "/b", self.d + "/moved")
        self.differs("b: not checked out")

    def test_device_folder_must_be_the_recipes(self):
        write(self.top + "/device/lordos/Android.mk", "evil")
        self.differs("device/lordos/Android.mk is not in the recipe")

    def test_local_manifest_refused(self):
        write(self.top + "/.repo/local_manifests/x.xml", "<manifest/>")
        self.differs(".repo/local_manifests")


class SignInput(Temp):
    """sign.sh checks its own copy of the target-files before it looks for a key or asks for the passphrase.

    Its signing home here has empty key folders: a build that passes the check stops at "missing keys".
    """

    def sign(self, files):
        home, dist = self.d + "/home", self.d + "/dist"
        for x in ("keys", "trusted", "out"):
            os.makedirs(f"{home}/{x}")
            os.chmod(f"{home}/{x}", 0o700)
        write(home + "/otatools/lineage-24.0/otatools.zip", "tools")
        h = subprocess.run(["sha256sum", home + "/otatools/lineage-24.0/otatools.zip"], capture_output=True, text=True).stdout
        write(home + "/trusted/otatools-lineage-24.0.sha256", h)
        os.makedirs(dist)
        target_files(dist + "/unsigned-target_files.zip", files)
        # the host may lack apksigner or bwrap; nothing that needs them is reached here
        rec = self.d + "/rec"
        shutil.copytree(REC, rec, ignore=shutil.ignore_patterns("patches", "device", "out", "__pycache__"))
        text = read(rec + "/sign.sh")
        self.assertIn("for t in apksigner bwrap debugfs python3;", text)
        write(rec + "/sign.sh", text.replace("for t in apksigner bwrap debugfs python3;", "for t in python3;"))
        return subprocess.run(["bash", rec + "/sign.sh", dist, "lineage-24.0"], capture_output=True, text=True,
                              env={**ENV, "SIGNHOME": home}, stdin=subprocess.DEVNULL)

    def test_userdebug_refused(self):
        p = self.sign(USERDEBUG)
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("not a release build; nothing was signed", p.stderr)
        self.assertNotIn("missing keys", p.stderr)

    def test_presigned_app_refused(self):
        p = self.sign({**GOOD, "META/apkcerts.txt": 'name="A.apk" certificate="PRESIGNED" private_key=""\n'})
        self.assertIn("not a release build; nothing was signed", p.stderr)

    def test_good_build_goes_on_to_the_keys(self):
        p = self.sign(GOOD)
        self.assertNotEqual(p.returncode, 0)
        self.assertNotIn("not a release build", p.stderr)
        self.assertIn("missing keys", p.stderr)


if __name__ == "__main__":
    unittest.main()
