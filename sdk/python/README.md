# Ys X: Proud Nordics — Python Content & Native UI SDK

Zero-overwrite authoring SDK for building custom maps, native dialogs/menus, Look Point prompts, boundary/trigger boxes, and skip-safe cutscenes for *Ys X: Proud Nordics* via the Core MOD Manager VFS (`index_override=1`).

## Modules

| Module | Key APIs | Purpose |
| :--- | :--- | :--- |
| `ysx_content_sdk.scp` | `ScpBuilder`, `append_funcs_to_scp`, `CHR_PLAYER`, `MOVE_WALK` / `MOVE_RUN` / `MOVE_DASH` | Assemble Falcom `#scp` v2 bytecode, patch scripts with zero offset shifts, show native N-choice/Yes-No dialogs (`emit_choice_menu`, `emit_yesno_dialog`), control actors/camera, and run skip-safe cutscenes (`emit_event_begin`, `emit_standard_event_end`). |
| `ysx_content_sdk.tbl` | `TblPatcher`, `register_event_in_tbl`, `register_map_in_tbl` | Relocate `#TBL` sub-tables to EOF with zero existing-pointer shifts; register custom cutscenes in `t_event.tbl` (for native Pause/Skip `_END` callbacks) and brand-new standalone maps in `t_map_info.tbl` (with custom area banner names). |
| `ysx_content_sdk.scene` | `SceneBuilder`, `make_lookpoint_locator`, `make_entry_box`, `make_trigger_box` | Build standalone map copies (`configure_standalone_copy`), add native Look Point UI prompts, spawn/return entry points, one-shot cutscene triggers, and repeatable doorway boundary walls. |
| `ysx_content_sdk.mod_builder` | `ModPackageBuilder` | Package `override/` assets for both `script`/`script_eng` and `table`/`table_eng`, write `mod.ini`, and register in `mods.cfg`. |

## Quick Example

```python
from pathlib import Path
from ysx_content_sdk import (
    CHR_PLAYER,
    MOVE_WALK,
    ModPackageBuilder,
    SceneBuilder,
    ScpBuilder,
)

pkg = ModPackageBuilder(
    game_root=Path(r"C:\Games\Ys X Proud Nordics"),
    mod_id="my_custom_arena",
    name="My Custom Arena",
    desc="Standalone custom map copy with native dialog UI and skip-safe cutscene.",
)

# 1. Create a brand-new standalone map copy (does not exist in vanilla .p3a)
scene = SceneBuilder(Path("extracted/scene/mp_m1230_ta.json"))
scene.configure_standalone_copy("mp_my_arena", warp_pos=(25.0, -3.5, 203.0))
scene.add_lookpoint("LP_RETURN", pos=(25.0, -4.15, 197.2), rot_y=180.0, script_name="LP_RETURN")
scene.add_trigger_box("EV_ENTER", pos=(25.0, -3.5, 198.5), scale=(8.0, 8.0, 5.0),
                      enter_script_name="mp_my_arena.EV_ENTER", onetime=True)
scene.save(pkg.override_path("scene/mp_my_arena.json"), write_bin_whiteout=False)

# 2. Emit native Yes/No dialog + skip-safe cutscene
def build_funcs(b: ScpBuilder, return_offsets=False):
    offs = {"LP_RETURN": b.pc}
    b.emit_talk_begin()
    b.emit_yesno_dialog("Leave Map", "Return to ship?", "Yes", "Stay")
    b.push_reg(0); b.push_int(0); b.eq(); b.jz("stay")
    b.emit_talk_end()
    b.emit_scene_jump("mp_s0001", "entry_mod_return")
    b.ret()
    b.label("stay")
    b.emit_talk_end()
    b.ret()

    offs["EV_ENTER"] = b.pc
    b.emit_event_begin(10010, flag=1)
    b.emit_event_pause_enable(1)
    b.emit_event_skip_enable(1)
    b.emit_chr_move_to(CHR_PLAYER, 25.2, -4.15, 200.4, speed=1.0, move_type=MOVE_WALK)
    b.emit_wait_sec(2.4)
    offs["EV_ENTER_END"] = b.pc
    b.emit_standard_event_end(CHR_PLAYER, (25.2, -4.15, 200.4), end_rot_y=0.0)
    return offs if return_offsets else list(offs.keys())
```
