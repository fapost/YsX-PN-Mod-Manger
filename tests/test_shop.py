"""Read-only S1 shop diagnostics using synthetic tables."""
import struct
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "sdk/python"))
from ysx_content_sdk.tbl import inspect_shop


def fixture(*parts):
    header = bytearray(struct.pack("<4sI", b"#TBL", len(parts)))
    rows = bytearray()
    for name, stride, records in parts:
        start = 8 + 80 * len(parts) + len(rows)
        header.extend(struct.pack("<64s4I", name, 0, start, stride, len(records)))
        for record in records:
            rows.extend(record.ljust(stride, bytes(1)))
    return header + rows


def exercise(root):
    shop = root / "t_shop.tbl"
    items = root / "t_item.tbl"
    key = struct.Struct("<I").pack
    product = struct.Struct("<4xI64xI").pack
    data = fixture((b"ShopInfo", 32, [key(1), key(2), key(1)]),
                   (b"ProductInfo", 96, [product(1, 3), product(9, 0xffffffff), product(1, 4)]),
                   (b"ShopNameInfo", 24, []))
    shop.write_bytes(data)
    items.write_bytes(fixture((b"ItemTableData", 176, [key(3)])))
    assert inspect_shop(shop)["item_candidates_checked"] is None
    result = inspect_shop(shop, items)
    assert result["item_candidates_checked"] == 2 and result["unreferenced_shops"] == [2]
    assert [(i["row"], i["offset"]) for i in result["issues"]] == [(2, 0), (1, 4), (2, 72)]
    assert shop.read_bytes() == data
    empty = fixture((b"ShopInfo", 32, [key(0)]), (b"ProductInfo", 96, []), (b"ShopNameInfo", 24, []))
    shop.write_bytes(empty)
    assert inspect_shop(shop)["unreferenced_shops"] == [0]
    for invalid in (data[:7], data[:-1], data.replace(b"ShopInfo", b"OtherTbl"),
                    data[:80] + key(8) + data[84:], data[:76] + key(0) + data[80:]):
        shop.write_bytes(invalid)
        try:
            inspect_shop(shop)
        except ValueError:
            assert shop.read_bytes() == invalid
        else:
            raise AssertionError("accepted invalid shop table")
    print("PASS shop candidates, gaps, sentinel, empty, bounds, stride, unknown schema and no writes")


if __name__ == "__main__":
    with TemporaryDirectory() as tmp:
        exercise(Path(tmp))
