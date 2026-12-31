"""Test the macOS distribution layout without requiring Xcode or an AE host."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from mac_archive import notices, pack, payload


class MacPackage(unittest.TestCase):
    def test_distribution(self):
        with TemporaryDirectory() as folder:
            base = Path(folder)
            root = base / "SpineAE"
            for file in payload(root):
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_bytes(b"signed")
                if file.parent.name in ("MacOS", "Frameworks"):
                    file.chmod(0o755)
            (root / ".DS_Store").touch()
            (root / "SpineAE.plugin/Contents/debug.log").touch()
            (base / "obsolete.txt").write_bytes(b"stale")
            licenses = []
            for label, text in (("SpineAE", b"project"), ("Spine-3.5", b"same notice"),
                                ("Spine-3.6", b"same notice"), ("Spine-3.7", b"other notice"),
                                ("vcpkg-cmake", b"helper"), ("vcpkg-cmake-config", b"helper")):
                file = base / (label + ".txt")
                file.write_bytes(text)
                licenses.append(file)
            archive = base / "test.zip"
            pack(archive, root, licenses, "1.2.3", "Apple-Silicon", "arm64")
            with ZipFile(archive) as package:
                self.assertEqual(len(package.namelist()), 13)
                self.assertIn(b"Apple Silicon (arm64)", package.read("Install.txt"))
                self.assertEqual(package.read("LICENSE.txt"),
                                 b"=== SpineAE ===\nproject\n\n=== Spine-3.5, Spine-3.6 ===\nsame notice"
                                 b"\n\n=== Spine-3.7 ===\nother notice")
                for path in payload(root):
                    name = path.relative_to(base).as_posix()
                    self.assertEqual(package.read(name), b"signed")
                    if sys.platform == "darwin" and path.parent.name in ("MacOS", "Frameworks"):
                        self.assertTrue(package.getinfo(name).external_attr >> 16 & 0o111)
            with self.assertRaises(ValueError):
                notices([])
            with self.assertRaises(ValueError):
                notices([root / ".DS_Store"])
            (root / "SpineAE.plugin/Contents/Frameworks/libSpineAECore.dylib").unlink()
            with self.assertRaises(ValueError):
                pack(base / "incomplete.zip", root, licenses, "1.2.3", "Intel", "x86_64")


if __name__ == "__main__":
    unittest.main()
