"""Additional offline regression for native metadata, profiles and validated caches."""
import json
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
import compat_header
import compat_profile
import resolve_compat as resolver


class Release(unittest.TestCase):
    def test_native_table(self):
        self.assertEqual(compat_header.render(), (ROOT / "src/compat_rules.h").read_text(encoding="utf8"))

    def test_external_policy(self):
        baseline = compat_profile.render()
        self.assertEqual(baseline.decode(), (ROOT / "scripts/compat.rules").read_text(encoding="ascii"))
        identifier = "save_core.openFile"
        narrowed = compat_profile.render([identifier])
        self.assertEqual(narrowed.count(b" deny\n"), 1)
        self.assertEqual(narrowed.replace(b" deny\n", b" test\n"), baseline)
        for illegal in [[identifier]*2, ["write"], ["../../file"], [identifier+"\n"]]:
            with self.assertRaises(ValueError):
                compat_profile.render(illegal)

    @unittest.skipUnless(os.getenv("YSX_SAMPLE_EXE"), "local EXE not supplied")
    def test_cache_and_fallback(self):
        data = resolver.check_exe.load(Path(os.environ["YSX_SAMPLE_EXE"]))
        raw = resolver.DEFAULT.read_bytes()
        current = resolver.evaluate(data, raw)
        self.assertEqual(current["status"], "applicable")
        cache = json.dumps(current).encode()
        with patch.object(resolver, "resolve", wraps=resolver.resolve) as calls:
            hit = resolver.evaluate(data, raw, cache)
            self.assertEqual(hit["cache"], "verified")
            self.assertEqual(calls.call_count, 19)
        self.assertEqual(hit["results"], current["results"])
        def stale(**changes):
            return json.dumps(dict(current, **changes)).encode()
        for bad in [b"\xff", b'{"x":1,"x":2}', b"{}",
                    stale(rule_version=2), stale(resolver_version=0), stale(exe_sha256="0"*64),
                    stale(rules_sha256="1"*64), cache.replace(b'"rva": ', b'"rva": 1', 1)]:
            fresh = resolver.evaluate(data, raw, bad)
            self.assertEqual(fresh.pop("cache"), "rescanned")
            self.assertEqual(current, fresh)
        self.assertFalse(resolver.evaluate(data + b"x", raw, cache)["results"])
        modified = json.loads(raw)
        modified["rules"][0]["target"] += 1
        mismatch = resolver.evaluate(data, json.dumps(modified).encode(), cache)
        self.assertEqual(mismatch["cache"], "rescanned")
        self.assertEqual(mismatch["status"], "layout_mismatch")


if __name__ == "__main__":
    unittest.main()
