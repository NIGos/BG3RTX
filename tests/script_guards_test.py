"""Guards of the maintenance scripts: remove-worktree.ps1 refuses to run anywhere but the main checkout (and never
removes test-main), and app-control.ps1 names Smart App Control when it is the reason a fresh executable cannot start.
Nothing is removed and no registry value is changed: the scripts run against a throwaway folder."""
import pathlib
import shutil
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
PS = shutil.which("powershell") or shutil.which("pwsh")


def run(*args):
    return subprocess.run([PS, "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", *args],
                          capture_output=True, text=True, timeout=120)


class RemoveWorktreeGuards(unittest.TestCase):
    def tree(self, tmp, git_is_dir):
        root = pathlib.Path(tmp) / "checkout"
        (root / "scripts").mkdir(parents=True)
        shutil.copy(ROOT / "scripts/remove-worktree.ps1", root / "scripts/remove-worktree.ps1")
        if git_is_dir:
            (root / ".git").mkdir()
        else:
            (root / ".git").write_text("gitdir: elsewhere\n", encoding="utf-8")   # what a linked worktree has
        (root / ".claude/worktrees/victim").mkdir(parents=True)
        (root / ".claude/worktrees/victim/keep.txt").write_text("x", encoding="utf-8")
        return root

    def test_a_worktree_copy_refuses(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = self.tree(tmp, git_is_dir=False)
            r = run("-File", str(root / "scripts/remove-worktree.ps1"), "-Name", "victim")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("must be run from the main checkout", r.stdout + r.stderr)
            self.assertTrue((root / ".claude/worktrees/victim/keep.txt").is_file())

    def test_test_main_and_paths_are_refused(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = self.tree(tmp, git_is_dir=True)
            r = run("-File", str(root / "scripts/remove-worktree.ps1"), "-Name", "test-main")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("never removed", r.stdout + r.stderr)
            r = run("-File", str(root / "scripts/remove-worktree.ps1"), "-Name", "..\\victim")
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("without path separators", r.stdout + r.stderr)
            # A main checkout without its shared folders stops before touching anything.
            r = run("-File", str(root / "scripts/remove-worktree.ps1"), "-Name", "victim")
            self.assertNotEqual(r.returncode, 0)
            self.assertTrue((root / ".claude/worktrees/victim/keep.txt").is_file())


def git(cwd, *args):
    r = subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-C", str(cwd), *args],
                       capture_output=True, text=True, timeout=60)
    if r.returncode:
        raise AssertionError(f"git {args}: {r.stderr}")
    return r.stdout.strip()


def commit(cwd, name, text):
    (pathlib.Path(cwd) / name).parent.mkdir(parents=True, exist_ok=True)
    (pathlib.Path(cwd) / name).write_text(text, encoding="utf-8")
    git(cwd, "add", "-A")
    git(cwd, "commit", "-qm", name)
    return git(cwd, "rev-parse", "HEAD")


class RemoveWorktreeKeepsWork(unittest.TestCase):
    """hunt 3 T4, on a throwaway repository with its own remote and shared folder."""
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="bg3rtx-rmwt-")
        self.addCleanup(self.tmp.cleanup)
        base = pathlib.Path(self.tmp.name)
        git(base, "init", "-q", "--bare", "remote.git")
        self.root = base / "checkout"
        git(base, "init", "-q", "-b", "main", str(self.root))
        (self.root / "scripts").mkdir()
        shutil.copy(ROOT / "scripts/remove-worktree.ps1", self.root / "scripts/remove-worktree.ps1")
        commit(self.root, ".gitignore", "external/\ndata/assetdb\n.claude/\n")
        git(self.root, "remote", "add", "origin", str(base / "remote.git"))
        git(self.root, "push", "-q", "origin", "main")
        deep = self.root / "data/assetdb/vt_alpha"
        deep.mkdir(parents=True)
        (self.root / "external").mkdir()
        for i in range(500):
            (deep / f"{i}.vtalpha").write_text("x")
            (self.root / f"external/{i}.h").write_text("x")
        self.wt = self.root / ".claude/worktrees/victim"
        git(self.root, "worktree", "add", "-q", "-b", "feature", str(self.wt))
        (self.wt / "data").mkdir()
        link = subprocess.run(["cmd", "/c", "mklink", "/J", str(self.wt / "data/assetdb"), str(self.root / "data/assetdb")],
                              capture_output=True, text=True)
        self.assertEqual(link.returncode, 0, link.stderr)
        # Unlink in any case: a recursive cleanup of the temporary folder must not meet the junction.
        self.addCleanup(lambda: (self.wt / "data/assetdb").is_junction() and (self.wt / "data/assetdb").rmdir()
                        if hasattr(pathlib.Path, "is_junction") else None)

    def remove(self, *args):
        r = run("-File", str(self.root / "scripts/remove-worktree.ps1"), "-Name", "victim", *args)
        self.assertEqual(len(list((self.root / "data/assetdb/vt_alpha").iterdir())), 500, "shared files lost")
        return r.returncode, " ".join((r.stdout + r.stderr).split())

    def test_uncommitted_and_unpushed_work_is_refused(self):
        (self.wt / "new.txt").write_text("work", encoding="utf-8")
        code, said = self.remove()
        self.assertNotEqual(code, 0)
        self.assertIn("uncommitted or untracked", said)
        commit(self.wt, "new.txt", "work")
        code, said = self.remove()
        self.assertNotEqual(code, 0)
        self.assertIn("1 commit(s) on no remote branch", said)
        self.assertTrue((self.wt / "data/assetdb/vt_alpha/0.vtalpha").is_file(), "a refusal must not unlink anything")
        git(self.wt, "push", "-q", "origin", "feature")
        code, said = self.remove()
        self.assertEqual(code, 0, said)
        self.assertIn("1 links unlinked", said)
        self.assertFalse(self.wt.exists())

    def test_discard_removes_and_keeps_the_shared_folder(self):
        (self.wt / "new.txt").write_text("work", encoding="utf-8")
        code, said = self.remove("-Discard")
        self.assertEqual(code, 0, said)
        self.assertFalse(self.wt.exists())


class TestTreeBuildRecord(unittest.TestCase):
    """hunt 3 T3: a tooling merge (-SkipBuild) after a failed build must not leave old DLLs under the new commit."""
    def test_skip_build_builds_when_the_sources_differ(self):
        with tempfile.TemporaryDirectory(prefix="bg3rtx-tt-") as tmp:
            root = pathlib.Path(tmp) / "checkout"
            git(tmp, "init", "-q", "-b", "main", str(root))
            (root / "scripts").mkdir()
            shutil.copy(ROOT / "scripts/test-tree.ps1", root / "scripts/test-tree.ps1")
            (root / "scripts/build.ps1").write_text(
                "$t = Split-Path $PSScriptRoot; New-Item -ItemType Directory -Force \"$t/build\" | Out-Null\n"
                "if (Test-Path \"$t/../fail\") { exit 1 }\nAdd-Content \"$t/build/count.txt\" built\nexit 0\n", encoding="utf-8")
            commit(root, ".gitignore", ".claude/\nbuild/\n")
            tree = root / ".claude/worktrees/test-main"

            def sync(*args):
                r = run("-File", str(root / "scripts/test-tree.ps1"), *args)
                count = tree / "build/count.txt"
                return r.returncode, len(count.read_text().split()) if count.is_file() else 0

            self.assertEqual(sync("-SkipBuild"), (0, 1))   # nothing built yet
            self.assertEqual(sync("-SkipBuild"), (0, 1))
            commit(root, "docs/a.md", "docs")
            self.assertEqual(sync("-SkipBuild"), (0, 1))
            commit(root, "core/a.cpp", "code")
            (tree.parent / "fail").write_text("")
            self.assertEqual(sync(), (1, 1))                # the code merge's build fails
            (tree.parent / "fail").unlink()
            commit(root, "docs/b.md", "docs")
            self.assertEqual(sync("-SkipBuild"), (0, 2))   # so the next docs merge builds
            (tree / "docs/a.md").write_text("local edit", encoding="utf-8")
            commit(root, "docs/a.md", "changed in main")
            self.assertEqual(sync("-SkipBuild")[0], 1)      # git refuses the checkout: not "synced"


class PackageSmokeTree(unittest.TestCase):
    def test_refuses_an_output_inside_a_checkout(self):
        with tempfile.TemporaryDirectory(prefix="bg3rtx-pk-") as tmp:
            zip_file = pathlib.Path(tmp) / "x.zip"
            zip_file.write_bytes(b"")
            r = run("-File", str(ROOT / "scripts/package-smoke-tree.ps1"), "-Zip", str(zip_file), "-Out", str(ROOT / ".scratch/pk"))
            self.assertNotEqual(r.returncode, 0)
            self.assertIn("is inside the checkout", " ".join((r.stdout + r.stderr).split()))
            self.assertFalse((ROOT / ".scratch/pk").exists())


class SmartAppControlHint(unittest.TestCase):
    def hint(self, state):
        script = ". '%s'; Get-SmartAppControlHint 'the Setup' %s" % (ROOT / "scripts/app-control.ps1", state)
        r = run("-Command", script)
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip()

    def test_only_the_blocking_state_is_named(self):
        on = self.hint("1")
        self.assertIn("Smart App Control is ON", on)
        self.assertIn("the Setup will not start", on)
        for state in ("0", "2", "$null"):   # off, evaluation, no such policy
            self.assertEqual(self.hint(state), "")

    def test_the_scripts_that_start_fresh_executables_use_it(self):
        for rel in ("scripts/build.ps1", "scripts/release/verify_setup.ps1"):
            text = (ROOT / rel).read_text(encoding="utf-8")
            self.assertIn("app-control.ps1", text, rel)
            self.assertIn("Get-SmartAppControlHint", text, rel)


class SetupRowWithAnInstall(unittest.TestCase):
    """verify_rc.ps1: where a BG3RTX Setup is installed for this user (its HKCU Apps entry exists), the compiled Setup
    route is not run and its row is SKIPPED with the install named, never FAIL (RC 2026-11-15 failed only for this) and
    never PASS. The entries are fakes: the registry is not read or written."""
    def ps(self, body):
        r = run("-Command", ". '%s'; %s" % (ROOT / "scripts/release/setup_presence.ps1", body))
        self.assertEqual(r.returncode, 0, r.stderr)
        return r.stdout.strip()

    def test_an_install_skips_the_row_and_names_it(self):
        fake = "[pscustomobject]@{Location='C:\\Users\\x\\AppData\\Local\\Programs\\BG3RTX';Version='0.9.6-hairtest18'}"
        reason = self.ps("Get-SetupSkipReason @(%s)" % fake)
        self.assertTrue(reason.startswith("skipped: another BG3RTX install present"), reason)
        self.assertIn("0.9.6-hairtest18", reason)
        self.assertIn("Programs\\BG3RTX", reason)
        self.assertEqual(self.ps("Get-SetupSkipReason @()"), "")
        self.assertEqual(self.ps("Get-SetupSkipReason $null"), "")

    def test_installed_version_txt_wins_over_a_stale_apps_entry(self):
        # RC 2026-11-20: the Apps entry said 0.9.6-hairtest10 (written by an old Setup), VERSION.txt hairtest18.
        with tempfile.TemporaryDirectory() as tmp:
            (pathlib.Path(tmp) / "VERSION.txt").write_text("BG3RTX 0.9.6-hairtest18\ncommit 1c09e039\nlayer lean\n",
                                                           encoding="utf-8")
            self.assertEqual(self.ps("Get-InstalledVersion '%s'" % tmp), "0.9.6-hairtest18")
            fake = "[pscustomobject]@{Location='%s';Version='0.9.6-hairtest10';Installed=(Get-InstalledVersion '%s')}" % (tmp, tmp)
            reason = self.ps("Get-SetupSkipReason @(%s)" % fake)
            self.assertIn("0.9.6-hairtest18 from VERSION.txt; Apps entry says 0.9.6-hairtest10", reason)
            same = "[pscustomobject]@{Location='%s';Version='0.9.6-hairtest18';Installed='0.9.6-hairtest18'}" % tmp
            self.assertIn("(%s, 0.9.6-hairtest18)" % tmp, self.ps("Get-SetupSkipReason @(%s)" % same))
        # No folder or no VERSION.txt: the Apps entry's version, as before.
        self.assertEqual(self.ps("Get-InstalledVersion ''"), "")
        self.assertEqual(self.ps(r"Get-InstalledVersion 'C:\no\such\folder'"), "")

    def test_result_and_exit_code(self):
        self.assertEqual(self.ps("Get-RcResult @('PASS','PASS')"), "PASS")
        self.assertEqual(self.ps("Get-RcResult @('PASS','SKIPPED','PASS')"), "PASS with 1 skipped row")
        self.assertEqual(self.ps("Get-RcResult @('PASS','SKIPPED','FAIL')"), "FAIL")
        rc = (ROOT / "scripts/release/verify_rc.ps1").read_text(encoding="utf-8")
        # The check comes before the Setup route runs, and a skip is its own status (exit 2), not a pass.
        self.assertLess(rc.index("Get-SetupSkipReason (Get-BG3RTXAppsEntries)"), rc.index("Run 'verify compiled Setup'"))
        self.assertIn("elseif ($verdict -ne 'FAIL') { exit 2 }", rc)
        setup = (ROOT / "scripts/release/verify_setup.ps1").read_text(encoding="utf-8")
        self.assertIn("refusing to modify an existing installation", setup)   # the route itself still refuses


if __name__ == "__main__":
    unittest.main()
