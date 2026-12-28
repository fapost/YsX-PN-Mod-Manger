"""Falcom #TBL zero-pointer-shift relocating patcher for t_event.tbl, t_map_info.tbl, and custom tables."""

from __future__ import annotations

import struct
from dataclasses import dataclass
from pathlib import Path


@dataclass
class TblHeader:
    name: str
    header_pos: int
    name_hash: int
    data_off: int
    entry_size: int
    entry_cnt: int


def inspect_shop(path: Path, items: Path | None = None) -> dict:
    """Read S1 candidate references only. No inferred prices, grants or contiguous product ranges."""
    def load(source, layout):
        try:
            table = TblPatcher(source)
        except struct.error as exc:
            raise ValueError(f'{source}: truncated TBL header') from exc
        count = struct.unpack_from('<I', table.orig, 4)[0]
        if count != len(layout) or set(table.headers) != layout.keys():
            raise ValueError(f'{source}: unsupported subtable layout')
        end = 8 + 80 * count
        for header in sorted(table.headers.values(), key=lambda h: h.data_off):
            start = header.data_off
            if header.entry_size != layout[header.name] or start < end:
                raise ValueError(f'{source}: {header.name} unexpected stride or overlapping data')
            end = start + header.entry_size * header.entry_cnt
            if end > len(table.orig):
                row = max(0, (len(table.orig) - start) // header.entry_size)
                raise ValueError(f'{source}: {header.name}[{row}] outside file')
        return table

    def column(table, name, offset):
        header = table.headers[name]
        for row in range(header.entry_cnt):
            pos = header.data_off + row * header.entry_size + offset
            yield struct.unpack_from('<I', table.orig, pos)[0]

    shop = load(path, {'ShopInfo': 32, 'ProductInfo': 96, 'ShopNameInfo': 24})
    shops = set()
    issues = []
    for row, key in enumerate(column(shop, 'ShopInfo', 0)):
        if key in shops:
            issues.append(dict(table='ShopInfo', row=row, offset=0, value=key, reason='duplicate_candidate'))
        shops.add(key)
    referenced = set()
    for row, key in enumerate(column(shop, 'ProductInfo', 4)):
        if key not in shops:
            issues.append(dict(table='ProductInfo', row=row, offset=4, value=key, reason='unresolved_shop'))
        referenced.add(key)
    checked = None
    if items is not None:
        item_table = load(items, {'ItemTableData': 176})
        ids = set(column(item_table, 'ItemTableData', 0))
        checked = 0
        for row, key in enumerate(column(shop, 'ProductInfo', 72)):
            if key == 0xffffffff:
                continue
            checked += 1
            if key not in ids:
                issues.append(dict(table='ProductInfo', row=row, offset=72, value=key, reason='unresolved_candidate'))
    return dict(source=str(path), items=str(items) if items is not None else None, evidence='S1_candidates',
                counts={name: h.entry_cnt for name, h in shop.headers.items()},
                unreferenced_shops=sorted(shops - referenced), item_candidates_checked=checked, issues=issues)


class TblPatcher:
    """
    Zero-pointer-shift #TBL editor.
    All original bytes [0..orig_len] stay at their exact original file offsets so every
    existing string or subdata pointer across all sub-tables remains 100% valid.
    Modified tables are relocated to EOF with appended entries and new UTF-8 strings.
    """

    def __init__(self, src_path: Path):
        self.src_path = src_path
        self.orig = bytearray(src_path.read_bytes())
        magic, hdr_cnt = struct.unpack_from("<4sI", self.orig, 0)
        if magic != b"#TBL":
            raise ValueError(f"Not a Falcom #TBL file: {src_path}")
        self.out = bytearray(self.orig)
        self.headers: dict[str, TblHeader] = {}
        for i in range(hdr_cnt):
            hpos = 8 + i * 80
            name = self.orig[hpos : hpos + 64].split(b"\x00", 1)[0].decode("utf-8", errors="replace")
            h, off, esz, cnt = struct.unpack_from("<4I", self.orig, hpos + 64)
            self.headers[name] = TblHeader(name, hpos, h, off, esz, cnt)

    def align(self, alignment: int = 8) -> None:
        while len(self.out) % alignment != 0:
            self.out.append(0)

    def append_str(self, text: str) -> int:
        off = len(self.out)
        self.out.extend(text.encode("utf-8") + b"\x00")
        return off

    def read_str(self, off: int) -> str:
        end = self.orig.find(b"\x00", off)
        return self.orig[off:end].decode("utf-8", errors="replace")

    def get_entry_bytes(self, table_name: str, index: int) -> bytearray:
        hdr = self.headers[table_name]
        start = hdr.data_off + index * hdr.entry_size
        return bytearray(self.orig[start : start + hdr.entry_size])

    def append_entries(self, table_name: str, new_entries: list[bytes | bytearray]) -> int:
        """Relocate table_name to EOF and append new_entries. Returns new entry_cnt."""
        hdr = self.headers[table_name]
        for e in new_entries:
            if len(e) != hdr.entry_size:
                raise ValueError(f"Entry size mismatch for {table_name}: {len(e)} != {hdr.entry_size}")
        self.align(8)
        new_off = len(self.out)
        self.out.extend(self.orig[hdr.data_off : hdr.data_off + hdr.entry_cnt * hdr.entry_size])
        for e in new_entries:
            self.out.extend(e)
        new_cnt = hdr.entry_cnt + len(new_entries)
        struct.pack_into("<4I", self.out, hdr.header_pos + 64, hdr.name_hash, new_off, hdr.entry_size, new_cnt)
        hdr.data_off = new_off
        hdr.entry_cnt = new_cnt
        return new_cnt

    def save(self, dst_path: Path) -> int:
        dst_path.parent.mkdir(parents=True, exist_ok=True)
        dst_path.write_bytes(self.out)
        return len(self.out)


def register_event_in_tbl(
    src_tbl: Path,
    dst_tbl: Path,
    event_id: int,
    title: str,
    map_name: str,
    main_func: str,
    end_func: str,
    group_id: int = 1100,
    next_event_id: int = 0,
) -> int:
    """
    Append a custom cutscene entry to t_event.tbl (EventTable, 176-byte stride).
    Clones EventTable[0] (clean test event with zero story-flag side effects) so native
    Pause / Skip Cutscene cleanly invokes end_func.
    """
    tbl = TblPatcher(src_tbl)
    tbl.align(8)
    title_off = tbl.append_str(title)
    map_off = tbl.append_str(map_name)
    main_off = tbl.append_str(main_func)
    end_off = tbl.append_str(end_func)

    entry = tbl.get_entry_bytes("EventTable", 0)
    struct.pack_into("<I", entry, 0x00, event_id)
    struct.pack_into("<I", entry, 0x04, next_event_id)
    struct.pack_into("<I", entry, 0x08, group_id)
    struct.pack_into("<Q", entry, 0x10, title_off)
    struct.pack_into("<Q", entry, 0x18, map_off)
    struct.pack_into("<Q", entry, 0x50, main_off)
    struct.pack_into("<Q", entry, 0x58, end_off)

    tbl.append_entries("EventTable", [entry])
    return tbl.save(dst_tbl)


def register_map_in_tbl(
    src_tbl: Path,
    dst_tbl: Path,
    map_name: str,
    display_name: str,
    area_id: int,
    template_map: str = "mp_m1230",
    minimap_name: str | None = None,
) -> int:
    """
    Register a brand-new standalone map copy in t_map_info.tbl (MapAreaTable + MapInfoTable).
    Use a unique minimap_name (default: f'{map_name}_minimap') matching Scene.MiniMap.filename
    so the engine displays display_name on the area banner instead of matching the template map.
    """
    if minimap_name is None:
        minimap_name = f"{map_name}_minimap"

    tbl = TblPatcher(src_tbl)
    ma_hdr = tbl.headers["MapAreaTable"]
    mi_hdr = tbl.headers["MapInfoTable"]

    tmpl_area_id = None
    tmpl_ma = None
    for idx in range(ma_hdr.entry_cnt):
        e = tbl.get_entry_bytes("MapAreaTable", idx)
        str_off = struct.unpack_from("<Q", e, 0x08)[0]
        if tbl.read_str(str_off) == template_map:
            tmpl_area_id = struct.unpack_from("<I", e, 0x00)[0]
            tmpl_ma = e
            break
    if tmpl_ma is None:
        raise ValueError(f"Template map {template_map!r} not found in MapAreaTable")

    tmpl_mi = tbl.get_entry_bytes("MapInfoTable", 0)
    for idx in range(mi_hdr.entry_cnt):
        e = tbl.get_entry_bytes("MapInfoTable", idx)
        if struct.unpack_from("<I", e, 0x08)[0] == tmpl_area_id:
            tmpl_mi = e
            break

    tbl.align(8)
    map_off = tbl.append_str(map_name)
    minimap_off = tbl.append_str(minimap_name)
    disp_off = tbl.append_str(display_name)

    struct.pack_into("<I", tmpl_ma, 0x00, area_id)
    struct.pack_into("<Q", tmpl_ma, 0x08, map_off)
    struct.pack_into("<Q", tmpl_ma, 0x10, minimap_off)
    struct.pack_into("<Q", tmpl_ma, 0x18, disp_off)
    tbl.append_entries("MapAreaTable", [tmpl_ma])

    struct.pack_into("<I", tmpl_mi, 0x08, area_id)
    tbl.append_entries("MapInfoTable", [tmpl_mi])
    return tbl.save(dst_tbl)
