"""Run from the repository root. YSX_SAMPLE_EXE optionally enables the local baseline."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "scripts"
sys.path.insert(0, str(SCRIPTS))
import check_exe as checker


def fixture():
    data = bytearray(1024)
    struct.pack_into("<2s58xI", data, 0, b"MZ", 64)
    struct.pack_into("<4sHHI8xHH", data, 64, b"PE\0\0", 0x8664, 1, 0x6a1fcd81, 240, 2)
    struct.pack_into("<H54xII", data, 88, 0x20b, 0xf06000, 512)
    struct.pack_into("<8sIIII", data, 328, b".text", 512, 4096, 512, 512)
    return data


def run(script, *args):
    return subprocess.run([sys.executable, "-B", "-X", "utf8", SCRIPTS / script, *args],
                          cwd=ROOT, capture_output=True, encoding="utf8")


class Offline(unittest.TestCase):
    def test_matching_stamp_and_image_size_are_insufficient(self):
        result = checker.inspect(fixture())
        self.assertEqual(result["status"], "unknown")
        self.assertEqual(result["pe"]["architecture"], "x64")

    def test_all_short_prefixes(self):
        data = fixture()
        for i in range(len(data)):
            self.assertEqual(checker.inspect(data[:i])["status"], "invalid", i)

    def test_bad_fields(self):
        for offset, fmt, value, reason in [
                (0, "H", 0, "dos_signature"), (64, "I", 0, "pe_signature"),
                (70, "H", 97, "invalid_headers"), (88, "H", 0x10b, "machine_mismatch"),
                (196, "I", 17, "directory_bounds"), (348, "I", 1, "section_bounds"),
                (340, "I", 0xfffffffe, "section_bounds")]:
            data = fixture()
            struct.pack_into("<" + fmt, data, offset, value)
            self.assertEqual(checker.inspect(data)["reason"], reason)

    def test_certificate_tail(self):
        data = fixture()
        struct.pack_into("<I", data, 196, 5)
        struct.pack_into("<II", data, 232, 1024, 8)
        self.assertEqual(checker.inspect(data + bytes(7))["reason"], "truncated")

    def test_cli(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "sample.exe"
            for content, code in [(None, 3), (b"bad", 2), (fixture(), 1)]:
                if content is not None:
                    path.write_bytes(content)
                result = run("check_exe.py", path)
                self.assertEqual(result.returncode, code, result.stderr)
                self.assertNotIn(temp, result.stdout)
                self.assertEqual(result.stdout, run("check_exe.py", path).stdout)
                if content is not None:
                    self.assertEqual(path.read_bytes(), content)
            self.assertEqual(list(path.parent.iterdir()), [path])
            self.assertNotEqual(run("hook_inventory.py", path).returncode, 0)

    @unittest.skipUnless(os.getenv("YSX_SAMPLE_EXE"), "local EXE not supplied")
    def test_baseline(self):
        path = Path(os.environ["YSX_SAMPLE_EXE"])
        result = run("check_exe.py", path)
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertEqual(json.loads(result.stdout)["status"], "known")
        data = checker.load(path)
        self.assertEqual(checker.inspect(data[:-1])["reason"], "truncated")
        self.assertEqual(checker.inspect(data + b"x")["status"], "unknown")
        for args, name in [((), "hook_inventory.json"), (("--markdown",), "HOOK_INVENTORY.md")]:
            result = run("hook_inventory.py", path, *args)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(result.stdout, (ROOT / "docs" / name).read_text(encoding="utf8"))


if __name__ == "__main__":
    unittest.main()
