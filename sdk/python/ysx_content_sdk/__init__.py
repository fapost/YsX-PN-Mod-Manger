"""
Ys X: Proud Nordics — Content, Native UI & Custom Map SDK (Python)
Zero-overwrite authoring toolkit for VFS mods:
  - scp:         #scp v2 bytecode assembler, zero-offset patcher, native dialog/menu UI, camera & cutscene API
  - tbl:         #TBL zero-pointer-shift relocating patcher (t_event.tbl, t_map_info.tbl)
  - scene:       Scene JSON authoring, Look Point UI, trigger/boundary boxes, standalone map copy builder
  - mod_builder: VFS mod packaging (mod.ini, mods.cfg, multi-locale override layout)
"""

from .scp import (
    CHR_PLAYER,
    MOVE_DASH,
    MOVE_RUN,
    MOVE_WALK,
    ScpBuilder,
    append_funcs_to_scp,
    build_scpp_patch,
    detect_hash_fn,
)
from .tbl import (
    TblPatcher,
    register_event_in_tbl,
    register_map_in_tbl,
)
from .scene import (
    SceneBuilder,
    make_entry_box,
    make_lookpoint_locator,
    make_trigger_box,
)
from .mod_builder import ModPackageBuilder

__all__ = [
    "CHR_PLAYER",
    "MOVE_WALK",
    "MOVE_RUN",
    "MOVE_DASH",
    "ScpBuilder",
    "append_funcs_to_scp",
    "build_scpp_patch",
    "detect_hash_fn",
    "TblPatcher",
    "register_event_in_tbl",
    "register_map_in_tbl",
    "SceneBuilder",
    "make_lookpoint_locator",
    "make_entry_box",
    "make_trigger_box",
    "ModPackageBuilder",
]
