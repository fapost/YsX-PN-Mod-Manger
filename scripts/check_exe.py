"""Offline identity check. No loader, process access, cache or output files."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

RULE_VERSION = 1
KNOWN = "4022a33c289c19b3eac79356db6718ed0a962e4781f80d6b549dad384a7d285b"
LIMIT = 256 * 1024 * 1024


class Invalid(ValueError):
    pass


def parse_pe(data):
    def read(fmt, pos):
        if pos < 0 or pos + struct.calcsize("<" + fmt) > len(data):
            raise Invalid("truncated")
        return struct.unpack_from("<" + fmt, data, pos)

    if read("2s", 0)[0] != b"MZ":
        raise Invalid("dos_signature")
    pe, = read("I", 60)
    if pe < 64 or read("4s", pe)[0] != b"PE\0\0":
        raise Invalid("pe_signature")
    machine, count, stamp, size, flags = read("HHI8xHH", pe + 4)
    opt = pe + 24
    magic, = read("H", opt)
    if not 1 <= count <= 96 or magic not in (0x10b, 0x20b):
        raise Invalid("invalid_headers")
    plus = magic == 0x20b
    minimum = 112 if plus else 96
    if size < minimum or not flags & 2 or flags & 0x2000:
        raise Invalid("invalid_executable")
    if (machine == 0x8664 and not plus) or (machine == 0x14c and plus):
        raise Invalid("machine_mismatch")
    image_base, = read("Q" if plus else "I", opt + (24 if plus else 28))
    image_size, headers = read("II", opt + 56)
    table = opt + size
    if headers > len(data):
        raise Invalid("truncated")
    if headers < table + count * 40 or headers > image_size:
        raise Invalid("header_bounds")
    directories, = read("I", opt + minimum - 4)
    if minimum + 8 * directories > size:
        raise Invalid("directory_bounds")
    # The security directory uses a file offset, unlike RVA-based entries.
    if directories > 4:
        cert, length = read("II", opt + minimum + 32)
        if length and (cert < headers or cert % 8 or length < 8):
            raise Invalid("certificate_bounds")
        if length and cert + length > len(data):
            raise Invalid("truncated")
    sections = []
    for i in range(count):
        name, virtual, rva, length, offset = read("8sIIII", table + i * 40)
        span = max(virtual, length)
        if length and offset + length > len(data):
            raise Invalid("truncated")
        if (length and offset < headers) or rva < headers or rva + span > image_size:
            raise Invalid("section_bounds")
        for s in sections:
            if (max(rva, s["rva"]) < min(rva + span, s["rva"] + max(s["virtual"], s["length"]))
                    or max(offset, s["offset"]) < min(offset + length, s["offset"] + s["length"])):
                raise Invalid("section_overlap")
        sections.append(dict(name=name.rstrip(b"\0").decode("ascii", "replace"),
                             rva=rva, virtual=virtual, length=length, offset=offset))
    arch = {0x8664: "x64", 0x14c: "x86", 0xaa64: "arm64"}.get(machine, "other")
    return dict(architecture=arch, machine=machine, magic=magic, timestamp=stamp,
                image_size=image_size, image_base=image_base, sections=sections)


def inspect(data):
    digest = hashlib.sha256(data).hexdigest()
    result = dict(rule_version=RULE_VERSION, sha256=digest, size=len(data))
    try:
        result["pe"] = parse_pe(data)
    except Invalid as exc:
        return dict(result, status="invalid", reason=str(exc))
    return dict(result, status="known" if digest == KNOWN else "unknown")


def load(path):
    with path.open("rb") as file:
        data = file.read(LIMIT + 1)
    if len(data) > LIMIT:
        raise Invalid("size_limit")
    return data


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    try:
        report = inspect(load(parser.parse_args().exe))
    except (OSError, Invalid) as exc:
        report = dict(rule_version=RULE_VERSION, status="error",
                      reason=str(exc) if isinstance(exc, Invalid) else "io_error")
    print(json.dumps(report, sort_keys=True, indent=2))
    raise SystemExit({"known": 0, "unknown": 1, "invalid": 2, "error": 3}[report["status"]])
