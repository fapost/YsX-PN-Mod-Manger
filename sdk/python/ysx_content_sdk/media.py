"""Checks performed before registering a package-local media asset."""
import struct
from pathlib import Path

KINDS = ('sfx', 'bgm', 'icon')


def validate(directory: Path, kind: str, rel: str):
    parts = rel.split('/')
    if (kind not in KINDS or len(rel.encode()) > 240 or any(c in rel for c in '\\:\0\r\n')
            or any(not p or p.endswith(('.', ' ')) for p in parts)):
        raise ValueError('invalid media path ' + rel)
    path = directory.resolve()
    for part in parts:
        path /= part
        if path.is_symlink() or getattr(path.lstat(), 'st_file_attributes', 0) & 0x400:
            raise ValueError('linked media ' + rel)
    size = path.stat().st_size
    if not path.is_file() or not 32 <= size <= (512 if kind == 'bgm' else 32) * 1024**2:
        raise ValueError('invalid media size ' + rel)
    with path.open('rb') as stream:
        h = stream.read(128)
    ext = path.suffix.lower()
    def u32(pos):
        return struct.unpack_from('<I', h, pos)[0]
    if kind == 'icon':
        if ext == '.png' and h.startswith(b'\x89PNG\r\n\x1a\n\0\0\0\rIHDR'):
            w, height = struct.unpack_from('>II', h, 16)
        elif ext == '.dds' and size > 128 and h[:4] == b'DDS ' and u32(4) == 124 and u32(76) == 32:
            w, height = u32(16), u32(12)
        else:
            raise ValueError('invalid icon ' + rel)
        if not 1 <= w <= 4096 or not 1 <= height <= 4096:
            raise ValueError('invalid icon dimensions ' + rel)
    else:
        wav = (ext == '.wav' and size > 44 and h[:4] == b'RIFF' and h[8:16] == b'WAVEfmt '
               and u32(4)+8 == size and 16 <= u32(16) <= size-28)
        ogg = (ext == '.ogg' and size > 35 and h.startswith(b'OggS\0')
               and h[26] == 1 and h[28:35] == b'\x01vorbis')
        if not (wav or ogg):
            raise ValueError('invalid audio ' + rel)
    return path
