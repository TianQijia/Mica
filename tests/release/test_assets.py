"""Check release assembly with small, synthetic inputs and no publication."""
from hashlib import sha256
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
from release_assets import assemble, expected, notes_for, version_at


class Release(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.version = version_at(ROOT)
        self.artifacts = self.root / "artifacts"
        self.out = self.root / "output"
        self.root.joinpath("VERSION").write_text(self.version)
        self.changes = self.root / "CHANGELOG.md"
        self.changes.write_text("# Changes\n\n## v" + self.version + "\nImages / 图像\n", "utf-8")
        self.downloads = {}
        for group, files in expected(self.version).items():
            folder = self.artifacts / group
            if group == "mica-macos":
                folder /= self.version
            folder.mkdir(parents=True)
            for name in sorted(files):
                data = name.encode()
                (folder / name).write_bytes(data)
                digest = self.downloads[name] = sha256(data).hexdigest()
                manifest = name + ".sha256" if name.endswith(".tar.gz") else "SHA256SUMS.txt"
                with (folder / manifest).open("a", encoding="ascii") as f:
                    print(f"{digest}  {name}", file=f)
        self.win = self.artifacts / "mica-windows"

    def stage(self):
        return assemble(self.root, self.artifacts, self.out, "v" + self.version)

    def reject(self):
        with self.assertRaises(ValueError):
            self.stage()
        self.assertFalse(self.out.exists())

    def test_release_and_manual_results(self):
        self.assertIn("Mica", notes_for(ROOT, self.version))
        self.assertEqual(len(self.downloads), 8)
        self.assertEqual(self.stage(), self.downloads)
        second = self.root / "manual"
        assemble(self.root, self.artifacts, second)
        checks = (self.out / "SHA256SUMS.txt").read_text("ascii").splitlines()
        self.assertEqual(checks, [f"{self.downloads[k]}  {k}" for k in sorted(self.downloads)])
        self.assertEqual({p.name for p in self.out.iterdir()},
                         set(self.downloads) | {"SHA256SUMS.txt", "NOTES.md"})
        for p in self.out.iterdir():
            self.assertEqual(p.read_bytes(), (second / p.name).read_bytes())
        with self.assertRaises(FileExistsError):
            self.stage()

    def test_bad_tag(self):
        with self.assertRaises(ValueError):
            assemble(self.root, self.artifacts, self.out, "v0.0.0")
        self.assertFalse(self.out.exists())

    def test_stale_version(self):
        f = next(self.win.glob("*.zip"))
        f.rename(f.with_name("Mica-0.0.1-Windows-x64.zip"))
        self.reject()

    def test_missing_download(self):
        next(self.win.glob("*.zip")).unlink()
        self.reject()

    def test_unexpected_asset(self):
        (self.win / "extra.zip").write_bytes(b"extra")
        self.reject()

    def test_duplicate_asset(self):
        f = self.win / "SHA256SUMS.txt"
        f.write_text((f.read_text("ascii").splitlines()[0] + "\n") * 2)
        self.reject()

    def test_bad_checksum(self):
        next(self.win.glob("*.zip")).write_bytes(b"damaged")
        self.reject()

    def test_missing_linux_sidecar(self):
        next((self.artifacts / "mica-linux-cuda").glob("*.sha256")).unlink()
        self.reject()

    def test_invalid_notes(self):
        self.changes.write_text(self.changes.read_text("utf-8") * 2, "utf-8")
        self.reject()

    def test_non_bilingual_notes(self):
        self.changes.write_text("# Changes\n\n## v" + self.version + "\nEnglish only\n")
        self.reject()


if __name__ == "__main__":
    unittest.main()
