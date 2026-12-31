"""Offline checks for the desktop source archive and checksums."""
import hashlib
import importlib.util
import io
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch


spec = importlib.util.spec_from_file_location("package", Path(__file__).resolve().parents[1] / "tools/package.py")
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)


class PackageTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def test_streamed_files_and_links(self):
        source = self.root / "tree.tar"
        data = bytes(range(256)) * 8193
        with tarfile.open(source, "w") as tree:
            directory = tarfile.TarInfo("src/")
            directory.type = tarfile.DIRTYPE
            tree.addfile(directory)
            file = tarfile.TarInfo("src/tool")
            file.mode = 0o755
            file.size = len(data)
            tree.addfile(file, io.BytesIO(data))
            link = tarfile.TarInfo("src/link")
            link.type, link.linkname = tarfile.SYMTYPE, "tool"
            tree.addfile(link)
        command = [sys.executable, "-c",
                   "import sys, shutil; shutil.copyfileobj(open(sys.argv[1], 'rb'), sys.stdout.buffer)",
                   str(source)]
        dest = self.root / "bundle.tar"
        with tarfile.open(dest, "w") as bundle:
            package.add_tree(bundle, command)
        with tarfile.open(dest) as result:
            self.assertEqual(result.getnames(), ["src/tool", "src/link"])
            self.assertEqual(result.getmember("src/tool").mode, 0o755)
            self.assertEqual(result.getmember("src/link").linkname, "tool")
            self.assertEqual(result.extractfile("src/tool").read(), data)
        self.assertEqual(package.sha256(dest), hashlib.sha256(dest.read_bytes()).hexdigest())

    def test_failed_producer_after_tar_end(self):
        # More trailing padding than fits in a pipe. A complete tar stream
        # alone does not mean the command succeeded.
        command = [sys.executable, "-c", "import sys; sys.stdout.buffer.write(bytes(1048576)); sys.exit(7)"]
        with tarfile.open(self.root / "out.tar", "w") as bundle:
            with self.assertRaises(subprocess.CalledProcessError) as error:
                package.add_tree(bundle, command)
        self.assertEqual(error.exception.returncode, 7)

    def test_partial_archive_does_not_replace_previous_output(self):
        archive = self.root / "source.tar.gz"
        archive.write_bytes(b"previous")
        with patch.object(package, "DIST", self.root), patch.object(package, "add_tree", side_effect=tarfile.ReadError):
            with self.assertRaises(tarfile.ReadError):
                package.source_bundle("source", {"TT": "commit"})
        self.assertEqual(archive.read_bytes(), b"previous")
        self.assertEqual(list(self.root.iterdir()), [archive])


if __name__ == "__main__":
    unittest.main()
