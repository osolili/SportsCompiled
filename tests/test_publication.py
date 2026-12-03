import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
CHECKER = ROOT / "scripts" / "check_publication.py"
NOREPLY = "1234+example@users.noreply.github.com"


class PublicationTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.repo = Path(directory.name)
        self.env = {
            key: value for key, value in os.environ.items() if not key.startswith("GIT_")
        }
        self.env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
        self.git("init", "--initial-branch=main")
        self.git("config", "core.hooksPath", os.devnull)
        self.git("config", "user.name", "example")
        self.git("config", "user.email", NOREPLY)
        (self.repo / ".gitignore").write_bytes((ROOT / ".gitignore").read_bytes())
        self.git("add", ".gitignore")
        self.base = self.commit("Start")

    def git(self, *args):
        result = subprocess.run(
            ["git", *args], cwd=self.repo, env=self.env, capture_output=True, check=True
        )
        return result.stdout.strip()

    def commit(self, message):
        self.git("commit", "--allow-empty", "-m", message)
        return self.git("rev-parse", "HEAD")

    def check(self, phase, data=None):
        return subprocess.run(
            [sys.executable, CHECKER, phase], cwd=self.repo, env=self.env,
            input=data, capture_output=True,
        )

    def push(self, head, *, ref=b"refs/heads/main", base=None):
        if base is None:
            base = self.base
        return self.check("push", b" ".join((b"refs/heads/main", head, ref, base)) + b"\n")

    def assert_blocked(self, result, reason):
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(reason, result.stderr)

    def test_allows_normal_staged_source_and_branch(self):
        (self.repo / "source.py").write_text("print('synthetic source')\n")
        self.git("add", "source.py")
        self.assertEqual(self.check("staged").returncode, 0)
        self.assertEqual(self.push(self.commit("Add synthetic source")).returncode, 0)

    def test_blocks_force_added_uppercase_disc(self):
        fake = self.repo / "synthetic.WBFS"
        fake.write_text("test data; not a disc image\n")
        self.git("check-ignore", str(fake))
        self.git("add", "-f", str(fake))
        self.assert_blocked(self.check("staged"), b"ignored path is tracked")

    def test_detects_ignored_file_deleted_in_later_commit(self):
        local = self.repo / "work"
        local.mkdir()
        (local / "fake.txt").write_text("test data")
        self.git("add", "-f", "work/fake.txt")
        self.commit("Add ignored file")
        self.git("rm", "work/fake.txt")
        self.assert_blocked(self.push(self.commit("Remove ignored file")), b"ignored path is tracked")

    def test_checks_every_ancestor_on_new_branch(self):
        self.git("config", "user.email", "person@example.invalid")
        self.commit("Old commit with non-noreply email")
        self.git("config", "user.email", NOREPLY)
        clean_tip = self.commit("Restore noreply email")
        self.assert_blocked(self.push(clean_tip, base=b"0" * 40), b"noreply address")

    def test_blocks_private_commit_email_at_commit_and_push(self):
        self.git("config", "user.email", "person@example.invalid")
        self.assert_blocked(self.check("staged"), b"noreply address")
        self.assert_blocked(self.push(self.commit("Private email")), b"noreply address")

    def test_blocks_identity_override_at_commit(self):
        self.env["GIT_AUTHOR_NAME"] = "Different Name"
        self.assert_blocked(self.check("staged"), b"must match the repository's local Git identity")

    def test_blocks_coauthor_trailer_and_tags(self):
        commit = self.commit("Synthetic\n\nco-authored-by: Example <person@example.invalid>")
        self.assert_blocked(self.push(commit), b"Co-Authored-By")
        self.assert_blocked(self.push(commit, ref=b"refs/tags/example"), b"only branch pushes")

    def test_blocks_large_files_and_symlinks(self):
        large = self.repo / "large.txt"
        large.write_bytes(b"x" * (2 * 1024 * 1024 + 1))
        self.git("add", "large.txt")
        self.assert_blocked(self.check("staged"), b"file exceeds the 2 MiB limit")
        self.git("rm", "-f", "large.txt")
        (self.repo / "link").symlink_to("source.py")
        self.git("add", "link")
        self.assert_blocked(self.check("staged"), b"not a regular Git file")


if __name__ == "__main__":
    unittest.main()
