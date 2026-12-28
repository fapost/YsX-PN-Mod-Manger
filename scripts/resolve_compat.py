"""Read-only rule resolver. Never imports a rules file or accepts write operations."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct

import check_exe

VERSION = 1
MAX_BYTES = 128 * 1024
ROOT = Path(__file__).resolve().parents[1]
DEFAULT = ROOT / "scripts" / "compat_s1.json"


class RuleError(ValueError):
    pass


def catalog():
    """Only source-reviewed inventory entries can be named by the S1 pack."""
    items = json.loads((ROOT / "docs/hook_inventory.json").read_text(encoding="utf8"))["items"]
    kinds = {}
    for row in items:
        if row["method"] == ".text AOB":
            kinds[row["id"]] = "aob"
        elif row["module"] == "save_core":
            if row["method"].startswith("CALL "):
                kinds[row["id"]] = "call"
            elif row["method"].startswith("分发表 "):
                kinds[row["id"]] = "pointer64"
    return kinds


def unique(pairs):
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise RuleError("duplicate_key")
    return obj


def require(condition, reason):
    if not condition:
        raise RuleError(reason)


def parse(raw, kinds):
    require(len(raw) <= MAX_BYTES, "size_limit")
    try:
        doc = json.loads(raw.decode("utf8"), object_pairs_hook=unique)
    except RuleError:
        raise
    except (ValueError, RecursionError):
        raise RuleError("invalid_json") from None
    require(type(doc) is dict and set(doc) == {"format_version", "rule_version", "sha256", "rules"},
            "pack_fields")
    for key in ("format_version", "rule_version"):
        require(type(doc[key]) is int and doc[key] == 1, "unsupported_" + key)
    require(doc["sha256"] == check_exe.KNOWN, "unsupported_sample")
    rules = doc["rules"]
    require(type(rules) is list and 1 <= len(rules) <= 128, "rule_count")
    seen = set()
    for rule in rules:
        require(type(rule) is dict, "rule_object")
        name = rule.get("id")
        require(type(name) is str and name in kinds and name not in seen, "unknown_or_duplicate_id")
        seen.add(name)
        kind = kinds[name]
        require(rule.get("kind") == kind, "kind_mismatch")
        require(set(rule) == {"id", "kind", "rva", "pattern" if kind == "aob" else "target"},
                "rule_fields")
        for key in (("rva",) if kind == "aob" else ("rva", "target")):
            require(type(rule[key]) is int and 0 < rule[key] <= 0xffffffff, "invalid_rva")
        if kind == "aob":
            value = rule["pattern"]
            require(type(value) is str and len(value) <= 767, "pattern_size")
            tokens = value.split(" ")
            require(4 <= len(tokens) <= 256 and sum(t != "??" for t in tokens) >= 4
                    and all(re.fullmatch(r"[0-9A-F]{2}|\?\?", t) for t in tokens), "pattern_syntax")
    require(seen == set(kinds), "incomplete_pack")
    return doc


def resolve(rule, data, pe, code, text):
    result = {"id": rule["id"]}

    def finish(status, reason):
        return dict(result, status=status, reason=reason)

    site = rule["rva"]
    start = code["rva"]
    end = start + len(text)
    if rule["kind"] == "aob":
        tokens = rule["pattern"].split()
        rx = b"".join(b"." if t == "??" else re.escape(bytes.fromhex(t)) for t in tokens)
        # As in ScanTextSection, count overlapping matches and stop at two.
        first = re.search(rx, text, re.S)
        if first is None:
            return finish("missing", "no_match")
        if re.compile(rx, re.S).search(text, first.start() + 1):
            return finish("ambiguous", "multiple_matches")
        if start + first.start() != site:
            return finish("layout_mismatch", "unexpected_rva")
    else:
        width = 5 if rule["kind"] == "call" else 8
        section = next((s for s in pe["sections"] if
                        0 <= site - s["rva"] <= min(s["length"], s["virtual"]) - width), None)
        if section is None:
            return finish("layout_mismatch", "outside_section")
        pos = section["offset"] + site - section["rva"]
        if rule["kind"] == "call":
            if section != code or data[pos] != 0xe8:
                return finish("layout_mismatch", "expected_call")
            target = site + 5 + struct.unpack_from("<i", data, pos + 1)[0]
        else:
            if section == code or site % 8:
                return finish("layout_mismatch", "invalid_slot")
            target = struct.unpack_from("<Q", data, pos)[0] - pe["image_base"]
        if not start <= target < end or target != rule["target"]:
            return finish("layout_mismatch", "unexpected_target")
    result["rva"] = site
    return finish("applicable", "static_match")


def rule_digest(doc):
    canonical = json.dumps(doc, sort_keys=True, separators=(",", ":")).encode()
    return hashlib.sha256(canonical).hexdigest()


def cache_matches(previous, report, doc, data, pe, code, text):
    # Never trust cached positions. Only the reviewed S1 rule table has an
    # independent uniqueness baseline. Recheck the file identity and each site.
    if not previous or len(previous) > MAX_BYTES:
        return False
    try:
        old = json.loads(previous.decode("utf8"), object_pairs_hook=unique)
        if not isinstance(old, dict):
            return False
        old.pop("cache", None)
        if json.dumps(report, sort_keys=True) != json.dumps(old, sort_keys=True):
            return False
        header = (ROOT / "src/compat_rules.h").read_text(encoding="utf8")
        if f'rulesHash[] = "{report["rules_sha256"]}";' not in header:
            return False
        for rule in doc["rules"]:
            if rule["kind"] != "aob":
                if resolve(rule, data, pe, code, text)["status"] != "applicable":
                    return False
                continue
            offset = rule["rva"] - code["rva"]
            tokens = rule["pattern"].split()
            if offset < 0 or offset + len(tokens) > len(text):
                return False
            if any(t != "??" and text[offset+i] != int(t,16) for i,t in enumerate(tokens)):
                return False
        return True
    except (OSError, ValueError, RecursionError):
        return False


def evaluate(data, raw, previous=None):
    identity = check_exe.inspect(data)
    report = dict(resolver_version=VERSION, exe_sha256=identity["sha256"],
                  identity=identity["status"], results=[])
    try:
        doc = parse(raw, catalog())
    except RuleError as error:
        return dict(report, status="invalid_rule", reason=str(error))
    report.update(format_version=doc["format_version"], rule_version=doc["rule_version"],
                  rules_sha256=rule_digest(doc))
    if identity["status"] != "known" or identity["sha256"] != doc["sha256"]:
        return dict(report, status="layout_mismatch", reason=identity.get("reason", "unknown_exe"))
    pe = identity["pe"]
    sections = [s for s in pe["sections"] if s["name"] == ".text"]
    if len(sections) != 1 or pe["architecture"] != "x64":
        return dict(report, status="layout_mismatch", reason="unexpected_image")
    code = sections[0]
    text = data[code["offset"]:code["offset"] + min(code["length"], code["virtual"])]
    if previous is not None:
        expected = dict(report, status="applicable", results=[
            dict(id=r["id"], rva=r["rva"], status="applicable", reason="static_match")
            for r in doc["rules"]])
        if cache_matches(previous, expected, doc, data, pe, code, text):
            return dict(expected, cache="verified")
        report["cache"] = "rescanned"
    items = [resolve(rule, data, pe, code, text) for rule in doc["rules"]]
    # The summary is deterministic even if rules are reordered.
    statuses = {item["status"] for item in items}
    summary = next(s for s in ("layout_mismatch", "ambiguous", "missing", "applicable") if s in statuses)
    return dict(report, status=summary, results=items)


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("exe", type=Path)
    cli.add_argument("--rules", type=Path, default=DEFAULT)
    cli.add_argument("--cache", type=Path, help="previous report to revalidate (read only)")
    args = cli.parse_args()
    previous = None
    if args.cache:
        try:
            with args.cache.open("rb") as stream:
                previous = stream.read(MAX_BYTES + 1)
        except OSError:
            previous = b""
    try:
        with args.rules.open("rb") as stream:
            raw = stream.read(MAX_BYTES + 1)
        report = evaluate(check_exe.load(args.exe), raw, previous)
    except (OSError, check_exe.Invalid):
        report = dict(resolver_version=VERSION, status="error", reason="input_unavailable", results=[])
    print(json.dumps(report, sort_keys=True, indent=2))
    return {"applicable": 0, "invalid_rule": 2, "error": 3}.get(report["status"], 1)


if __name__ == "__main__":
    raise SystemExit(main())
