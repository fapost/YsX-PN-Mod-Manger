"""Produce a path-free static comparison against one candidate DLL set. No installation."""
import argparse
import hashlib
import json
from pathlib import Path

import check_exe
import resolve_compat
import verify

FOLDERS = ("mod_manager", "core_character", "core_content", "core_lang", "core_system",
           "core_ui", "core_world", "save_core", "dana_karja", "exp_hud", "god_mode",
           "one_hit_999999", "photo_mode")


def hashes(build):
    paths = ["winmm.dll"] + [f"plugins/{folder}/plugin.dll" for folder in FOLDERS]
    result = {}
    for name in paths:
        file = build / name
        exports, imports = verify.parse_pe_imports_exports(file)
        if name == "winmm.dll":
            if imports != {"kernel32.dll"} or not verify.EXPECTED_WINMM_EXPORTS <= exports:
                raise ValueError("proxy_audit")
        elif name == "plugins/mod_manager/plugin.dll":
            if not verify.REQUIRED_CORE_EXPORTS <= exports:
                raise ValueError("host_abi")
        elif not {"YsXMod_Init", "YsXMod_EarlyInit"} & exports:
            raise ValueError("plugin_entry")
        result[name] = hashlib.sha256(file.read_bytes()).hexdigest()
    return result


def compare(build, samples):
    raw = resolve_compat.DEFAULT.read_bytes()
    results = {}
    for sample in samples:
        data = check_exe.load(sample)
        report = resolve_compat.evaluate(data, raw)
        digest = report["exe_sha256"]
        if digest in results:
            continue
        results[digest] = dict(identity=report["identity"], status=report["status"],
                               reason=report.get("reason"), rules_sha256=report["rules_sha256"],
                               matches=sum(row["status"] == "applicable" for row in report["results"]),
                               failures=[dict(id=row["id"], status=row["status"], reason=row["reason"])
                                         for row in report["results"] if row["status"] != "applicable"])
    passed = sum(row["status"] == "applicable" for row in results.values())
    return dict(candidate=hashes(build), samples=results, distinct_static_passes=passed,
                resolver_version=resolve_compat.VERSION, rule_version=json.loads(raw)["rule_version"],
                minimum_builds=2, runtime="pending", release="blocked",
                blockers=(["second_validated_build"] if passed < 2 else []) + ["joint_gameplay_acceptance"])


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("build", type=Path)
    cli.add_argument("samples", type=Path, nargs="+")
    args = cli.parse_args()
    try:
        print(json.dumps(compare(args.build, args.samples), sort_keys=True, indent=2))
    except (ValueError, OSError, IndexError):
        cli.error("cannot verify candidate inputs")
