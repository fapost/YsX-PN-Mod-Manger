"""Offline FCV 2 font metrics, in native font units before game scaling."""
from pathlib import Path
import struct
from . import words


def advances(path):
    raw = Path(path).read_bytes()
    if len(raw) < 40 or raw[:8] != b'FCV\0\x02\0 \0' or raw[32:36] != b'FLTI':
        raise ValueError('unsupported FCV header')
    count = struct.unpack_from('<I', raw, 8)[0]
    size = struct.unpack_from('<I', raw, 36)[0]
    if not count or size != count*24 or len(raw) != 40+size:
        raise ValueError('invalid FCV table size')
    result = {}
    for code, width in struct.iter_unpack('<I18xh', raw[40:]):
        if code > 0x10ffff or width < 0 or chr(code) in result:
            raise ValueError('invalid FCV glyph')
        result[chr(code)] = width
    return result


def inspect(catalogue, fonts, limits=None, samples=None):
    """Samples map a word key to literal replacements, in control occurrence order."""
    samples = {} if samples is None else samples
    if not isinstance(samples,dict) or samples.keys()-catalogue.keys():
        raise ValueError('unknown sample key or invalid samples')
    if limits is not None and not isinstance(limits, dict):
        raise ValueError('expected a width budget mapping')
    limits = limits or {}
    for key, value in limits.items():
        if type(value) is not int or value <= 0 or (key not in catalogue and key not in fonts):
            raise ValueError('unknown key or invalid width budget '+key)
    rows = []
    for key, text in sorted(catalogue.items()):
        role = 'ui' if key.startswith(('character.', 'item.', 'event.', 'map.')) or key.endswith('.title') else 'message'
        font = fonts[role]
        limit = limits.get(key, limits.get(role))
        controls_in_key = [c for c in words.CONTROL.findall(text) if c!='\n']
        substitutions = samples.get(key,[None]*len(controls_in_key))
        if not isinstance(substitutions,list) or len(substitutions)!=len(controls_in_key):
            raise ValueError('control count mismatch '+key)
        if any(s is not None and (not isinstance(s,str) or any(c in s for c in '\r\n\0'))
               for s in substitutions):
            raise ValueError('invalid sample text '+key)
        values=iter(substitutions)
        for number, line in enumerate(text.split('\n'), 1):
            controls = words.CONTROL.findall(line)
            unresolved=[]
            def render(match):
                replacement=next(values)
                if replacement is None:
                    unresolved.append(match.group())
                    return ''
                return replacement
            plain = words.CONTROL.sub(render, line)
            missing = sorted(set(plain)-font.keys())
            width = sum(font.get(c, 0) for c in plain)
            rows.append(dict(key=key, line=number, role=role, advance=width,
                             missing=missing, controls=controls, limit=limit, unresolved=unresolved,
                             measured_text=plain, complete=not missing and not unresolved,
                             overflow=(None if limit is None else True if width>limit else
                                       None if missing or unresolved else False)))
    return rows
