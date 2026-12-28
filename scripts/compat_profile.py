"""Emit a data-only supplemental rule profile. Redirect binary stdout to compat.rules."""
import argparse
import sys
import resolve_compat as resolver


def render(deny=()):
    doc = resolver.parse(resolver.DEFAULT.read_bytes(), resolver.catalog())
    digest = resolver.rule_digest(doc)
    ids = [r["id"] for r in doc["rules"]]
    if set(deny) - set(ids) or len(deny) != len(set(deny)):
        raise ValueError("unknown or repeated rule id")
    rows = ["YSX-COMPAT 1 1 " + doc["sha256"] + " " + digest]
    rows.extend(name + (" deny" if name in deny else " test") for name in ids)
    return ("\n".join(rows) + "\n").encode("ascii")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("--deny", action="append", default=[])
    args = cli.parse_args()
    try:
        sys.stdout.buffer.write(render(args.deny))
    except ValueError as exc:
        cli.error(str(exc))
