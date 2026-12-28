"""P0-03. Synthetic tests always run. Set YSX_SAMPLE_EXE for the S1 comparison."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPTS = ROOT / "scripts"
sys.path.insert(0, str(SCRIPTS))
import resolve_compat as resolver

PACK = resolver.DEFAULT.read_bytes()


def change(**fields):
    doc = json.loads(PACK)
    doc.update(fields)
    return json.dumps(doc).encode()


def alter(index, **fields):
    doc = json.loads(PACK)
    doc["rules"][index].update(fields)
    return json.dumps(doc).encode()


def run(script, *args):
    return subprocess.run([sys.executable, "-B", "-X", "utf8", SCRIPTS / script, *args],
                          cwd=ROOT, capture_output=True, encoding="utf8")


class Rules(unittest.TestCase):
    def test_catalog(self):
        doc = resolver.parse(PACK, resolver.catalog())
        self.assertEqual(len(doc["rules"]), 49)
        self.assertEqual([sum(r["kind"] == k for r in doc["rules"])
                          for k in ("pointer64", "call", "aob")], [9, 10, 30])

    def test_atomic_rejection(self):
        rules = json.loads(PACK)["rules"]
        invalid = [
            b"{}", b"\xff", b'{"x":1,"x":2}', b"[" * 2000, b" " * (resolver.MAX_BYTES + 1),
            change(format_version=True), change(rule_version=1.0), change(rule_version=2),
            change(sha256="0"*64), change(cache={"resolver_version": 0}),
            change(rules=rules[:-1]), change(rules=rules+[rules[0]]),
            change(rules=[None]), change(rules=[]), alter(0, rva=-1), alter(0, rva=2**32),
            alter(0, target=False), alter(0, kind="call"), alter(0, id="unknown"),
            alter(-1, pattern="?? ?? ?? ??"), alter(-1, pattern="AA BB CC DD .*"),
            alter(-1, pattern="00 11 22 33 " * 300), alter(-1, pattern="AA BB CC DD\n"),
            alter(-1, code="ignored"), alter(-1, write=[1]), alter(-1, replacement="FF"),
            alter(-1, path="relative"), alter(-1, callback="arbitrary"), alter(-1, cache=1)]
        for i, raw in enumerate(invalid):
            with self.subTest(index=i):
                report = resolver.evaluate(b"bad", raw)
                self.assertEqual(report["status"], "invalid_rule")
                self.assertEqual(report["results"], [])

    def test_pattern_states(self):
        rule = dict(kind="aob", pattern="41 41 ?? 41 41", id="fixture", rva=4096)
        for text, status in [(b"AA\nAA", "applicable"), (b"AAAA", "missing"),
                             (b"AAAAAA", "ambiguous"), (b"BAAAAA", "layout_mismatch")]:
            result = resolver.resolve(rule, text, {}, {"rva": 4096}, text)
            self.assertEqual(result["status"], status)
            self.assertEqual("rva" in result, status == "applicable")

    def test_section_and_target_bounds(self):
        code = dict(rva=4096, length=10, virtual=9, offset=0)
        pe = dict(sections=[code])
        data = bytes.fromhex("E8 FB FF FF FF E8 00 00 00 00")
        for site, target, status in [(4096,4096,"applicable"), (4096,4097,"layout_mismatch"),
                                     (4097,4096,"layout_mismatch"), (4101,4106,"layout_mismatch")]:
            rule = dict(id="fixture", kind="call", rva=site, target=target)
            self.assertEqual(resolver.resolve(rule, data, pe, code, data[:9])["status"], status)

    def test_cli_no_cache_or_writes(self):
        with tempfile.TemporaryDirectory() as temp:
            exe = Path(temp) / "sample.exe"
            exe.write_bytes(b"invalid")
            cache = Path(temp) / "cache.json"
            cache.write_text('{"resolver_version":0,"status":"applicable"}')
            before = {p:p.read_bytes() for p in Path(temp).iterdir()}
            for args, code in [((),1), (("--rules",cache),2), (("--rules",Path(temp)/"missing"),3)]:
                result = run("resolve_compat.py", exe, *args)
                self.assertEqual(result.returncode, code, result.stderr)
                self.assertEqual(json.loads(result.stdout)["results"], [])
                self.assertNotIn(temp, result.stdout)
            self.assertEqual(before, {p:p.read_bytes() for p in Path(temp).iterdir()})

    @unittest.skipUnless(os.getenv("YSX_SAMPLE_EXE"), "local EXE not supplied")
    def test_s1_and_regeneration(self):
        path = Path(os.environ["YSX_SAMPLE_EXE"])
        source = run("hook_inventory.py", path, "--rules")
        self.assertEqual(source.returncode, 0, source.stderr)
        self.assertEqual(json.loads(source.stdout), json.loads(PACK))
        result = run("resolve_compat.py", path)
        self.assertEqual(result.returncode, 0, result.stderr)
        report = json.loads(result.stdout)
        self.assertEqual(report["status"], "applicable")
        self.assertEqual(len(report["results"]), 49)
        self.assertEqual(result.stdout, run("resolve_compat.py", path).stdout)
        data = resolver.check_exe.load(path)
        for blob in [data+b"x", data[:-1]]:
            blocked = resolver.evaluate(blob, PACK)
            self.assertEqual(blocked["status"], "layout_mismatch")
            self.assertFalse(blocked["results"])
        for raw, status in [(alter(0,target=1),"layout_mismatch"),
                            (alter(9,rva=0xffffffff),"layout_mismatch"),
                            (alter(-1,pattern="AA "*31+"AA"),"missing"),
                            (alter(-1,pattern="00 00 00 00"),"ambiguous")]:
            report = resolver.evaluate(data, raw)
            self.assertEqual(report["status"], status)
            self.assertEqual(sum(r["status"] != "applicable" for r in report["results"]), 1)


if __name__ == "__main__":
    unittest.main()
