"""Read-only parity checks for the dynamic language probes on the known S1 file."""
import re
import struct


def probe(src, text, start, image_base, read, relative):
    def string_at(ptr, size):
        return read(ptr - image_base, size)

    def table(begin, end, mess):
        count, partial = divmod(end - begin, 16)
        if partial or not ((200 <= count <= 4096) if mess else (2 <= count <= 32)):
            return False
        try:
            entries = list(struct.iter_unpack("<i4xQ", read(begin, end - begin)))
            if mess:
                key = b"MESS_SETTINGS_OPTION_text_language_English\0"
                return string_at(entries[0][1], 10) == b"MESS_TEST\0" and any(
                    string_at(ptr, len(key)) == key for _, ptr in entries)
            return (all(i == value and string_at(ptr, 2)[0] for i, (value, ptr) in enumerate(entries))
                    and string_at(entries[0][1], 5) == b"Auto\0"
                    and string_at(entries[1][1], 8) == b"English\0")
        except ValueError:
            return False

    results = {}

    def pair(name, first, second, tail=b"", reverse=False):
        rx = b"\x48\x8d" + bytes([first]) + b".{4}\x48\x8d" + bytes([second]) + b".{4}" + re.escape(tail)
        hits = []
        for match in re.finditer(b"(?=" + rx + b")", text, re.S):
            pos = start + match.start()
            bounds = relative(pos + 7), relative(pos + 14)
            if reverse:
                bounds = bounds[::-1]
            if table(*bounds, name.startswith("mess")):
                hits.append((pos, bounds))
        if len(hits) != 1:
            raise ValueError(f"{name}: {len(hits)} tables")
        site, (begin, end) = hits[0]
        results[name] = site
        return begin, end, (end - begin) // 16

    def tail(index):
        raw = re.search(r"kScan" + str(index) + r"Tail\[\] = \{([^}]+)\}", src)[1]
        return bytes(int(x, 0) for x in raw.split(","))

    langs = pair("lang_enum_scan_1", 5, 21, tail(1))
    messages = pair("mess_ref_1", 5, 21)
    if langs != pair("lang_enum_scan_3", 5, 13, tail(3)) or messages != pair("mess_ref_3", 13, 5, reverse=True):
        raise ValueError("inconsistent table bounds")
    count, n = messages[2], langs[2]
    if n * 16 > 127:
        raise ValueError("enum span")
    stride = 32 * count
    substitutions = dict(hx_count=count.to_bytes(4,"little"), hx_stride=stride.to_bytes(4,"little"),
                         hx_total=(stride*n).to_bytes(4,"little"), hx_langs=bytes([n]), span=bytes([16*n]))

    def unique(name, expr):
        expr = expr.replace("HexByteU8(static_cast<uint8_t>(orig_tbl_bytes))", "span")
        pieces = re.findall(r'"([^"]*)"|\b(hx_\w+|span)\b', expr)
        tokens = "".join(substitutions[key].hex(" ") if key else literal for literal, key in pieces).split()
        if not tokens:
            raise ValueError(name)
        pattern = b"".join(b"." if t == "??" else re.escape(bytes.fromhex(t)) for t in tokens)
        rx = re.compile(pattern, re.S)
        match = rx.search(text)
        if not match or rx.search(text, match.start()+1):
            raise ValueError(name)
        results[name] = start + match.start()

    for name in ("lang_enum_call_2", "lang_enum_from_str_end", "localizer_outer_cmp", "mess_ref_2"):
        before = src.split('CheckUniqueTarget("' + name + '"')[0]
        unique(name, before.rsplit("const std::string pat =",1)[1].split(";")[0])
    if relative(results["lang_enum_call_2"] + 17) != langs[0]:
        raise ValueError("enum reference")
    ref = results["mess_ref_2"] + 3
    if relative(ref+7) != messages[1] or relative(ref+0x2e+7) != messages[0]:
        raise ValueError("MESS reference")
    for name, expr in re.findall(r'\{"(loc_(?:total|stride|cnt)_\d+)",\s*([^,]+),', src):
        unique(name, expr)
    if len(results) != 23:
        raise ValueError("dynamic probe count")
    return results, n, count
