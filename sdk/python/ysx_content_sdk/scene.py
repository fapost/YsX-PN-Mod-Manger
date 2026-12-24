"""Scene JSON authoring, native Look Point UI, trigger/boundary boxes, and standalone map copy builder."""

from __future__ import annotations

import copy
import json
from pathlib import Path
from typing import Any, Callable


def make_lookpoint_locator(
    name: str,
    actor_id: int | str,
    pos: tuple[float, float, float],
    rot_y: float,
    script_name: str,
    lp_range: float = 2.5,
    help_text: str = "TXT_LOOKPOINT_CHECK",
    marker_type: int = 0,
    marker_show: bool = True,
) -> dict[str, Any]:
    """Create a native Ys X Look Point LocatorActor (interactive icon + button prompt)."""
    return {
        "name": name,
        "tag": "",
        "type": "LocatorActor",
        "id": actor_id,
        "node_hash": 0,
        "outline_order": 0,
        "translation": {"x": pos[0], "y": pos[1], "z": pos[2]},
        "rotation": {"x": 0.0, "y": rot_y, "z": 0.0},
        "scale": {"x": 1.0, "y": 1.0, "z": 1.0},
        "model_path": "",
        "template_scene_name": "",
        "template_actor_name": "",
        "template_actor_id": 0,
        "template_actor_plugin_num": 0,
        "base_flag": 5,
        "base_near_fade_start": 0.1,
        "base_near_fade_end": 1,
        "base_far_fade_start": 150,
        "base_far_fade_end": 200,
        "base_far_clip_dist": 100,
        "mana_sense_res_type_str": "MANA_SENSE_RES_TYPE_NONE",
        "base_randblend_min": 0,
        "base_randblend_max": 1,
        "base_randblend_bias": 0,
        "base_randblend_value": 0.0,
        "base_color_r": 1,
        "base_color_g": 1,
        "base_color_b": 1,
        "YsXActorPlugin": {
            "Plugin": [
                {
                    "plugin_name": "Look Point",
                    "ID_Name": "",
                    "LP_NodeName": "",
                    "LP_Offset": [0, 0, 0],
                    "LP_Range": lp_range,
                    "LP_Button": 4100,
                    "LP_HoldTime": 0,
                    "LP_ReduceSpeed": 0,
                    "LP_HelpTextID": help_text,
                    "LP_MoveTime": 8,
                    "LP_MoveNum": 0,
                    "LP_MoveRotMode": 0,
                    "LP_MoveRotOnly": False,
                    "LP_AniFuncNameList": [
                        {"LP_DoingAniFuncName": "", "LP_DoneAniFuncName": "", "LP_CancelAniFuncName": "", "LP_MovePos": [0, 0, 2]},
                        {"LP_DoingAniFuncName": "", "LP_DoneAniFuncName": "", "LP_CancelAniFuncName": "", "LP_MovePos": [0, 0, 2]},
                    ],
                    "LP_ScriptName": script_name,
                    "LP_Param01": "",
                    "LP_RelaseScriptName": "",
                    "LP_RelaseParam01": "",
                    "LP_Enable": True,
                    "LP_EnableOnlyManaSensing": False,
                    "LP_TutorialMode": False,
                    "LP_Monocle": False,
                    "LP_HideOnMap": False,
                    "LP_Type": 1,
                    "LP_MarkerType": marker_type,
                    "LP_MarkerID": -1,
                    "LP_MarkerOffset": [0, 1.4, 0],
                    "LP_MarkerMinDisp": 10,
                    "LP_MarkerMaxDisp": 1000,
                    "LP_MarkerMinDispDistance": 10,
                    "LP_MarkerMaxDispDistance": 1000,
                    "LP_MarkerShow": marker_show,
                    "LP_MarkerShowDistance": False,
                    "LP_MarkerMove": False,
                }
            ]
        },
        "FLAG_RANGE": {"START_FLAG": [], "END_FLAG": []},
        "locator_type": 0,
    }


def make_entry_box(
    name: str,
    actor_id: int | str,
    pos: tuple[float, float, float],
    scale: tuple[float, float, float] = (4.0, 6.0, 1.0),
    entry_offset: tuple[float, float, float] = (0.0, 0.0, 1.0),
    node_hash: int = 0,
    hidden: bool = True,
) -> dict[str, Any]:
    """Create a spawn/return entry point EventBox (event_type=1)."""
    return {
        "name": name,
        "tag": "",
        "type": "EventBox",
        "id": actor_id,
        "node_hash": node_hash,
        "outline_order": 0,
        "translation": {"x": pos[0], "y": pos[1], "z": pos[2]},
        "rotation": {"x": 0.0, "y": 0.0, "z": 0.0},
        "scale": {"x": scale[0], "y": scale[1], "z": scale[2]},
        "FLAG_RANGE": {"START_FLAG": [], "END_FLAG": []},
        "event_type": 1,
        "shape_type": 0,
        "flag": 16 if hidden else 0,
        "entry_map": "",
        "entry_layer_map": "",
        "entry_name": "",
        "place": 0,
        "entry_x": entry_offset[0],
        "entry_y": entry_offset[1],
        "entry_z": entry_offset[2],
        "entry_render_height": 0,
    }


def make_trigger_box(
    name: str,
    actor_id: int | str,
    pos: tuple[float, float, float],
    scale: tuple[float, float, float],
    enter_script_name: str,
    onetime: bool = False,
    node_hash: int = 0,
    outline_order: int = 7,
) -> dict[str, Any]:
    """Create an active EventBox trigger (event_type=0, flag=0) for cutscenes or boundary walls."""
    return {
        "name": name,
        "tag": "",
        "type": "EventBox",
        "id": actor_id,
        "node_hash": node_hash,
        "outline_order": outline_order,
        "translation": {"x": pos[0], "y": pos[1], "z": pos[2]},
        "rotation": {"x": 0.0, "y": 0.0, "z": 0.0},
        "scale": {"x": scale[0], "y": scale[1], "z": scale[2]},
        "FLAG_RANGE": {"START_FLAG": [], "END_FLAG": []},
        "event_type": 0,
        "shape_type": 0,
        "flag": 0,
        "enter_script_name": enter_script_name,
        "exit_script_name": "",
        "manaclock_ignore": False,
        "onetime_box": onetime,
    }


class SceneBuilder:
    """High-level scene JSON editor for patching vanilla maps or building standalone map copies."""

    def __init__(self, src_json: Path):
        self.data: dict[str, Any] = json.loads(src_json.read_text(encoding="utf-8"))

    @property
    def actors(self) -> list[dict[str, Any]]:
        return self.data["Actor"]

    def next_actor_id(self, actor_type: str, default_base=None) -> int:
        bases = {"Enemy": 0x2F000000, "LocatorActor": 0x21000000, "EventBox": 0x22000000}
        base = bases[actor_type] if default_base is None else default_base
        counter = next((row for row in self.data.get("ActorIDs", []) if row["name"] == actor_type), None)
        next_id = max((a["id"] + 1 for a in self.actors if a.get("type") == actor_type), default=base)
        if counter is not None:
            next_id = max(next_id, base + counter["id"])
        if not base <= next_id < base + 0xFFFFFF:
            raise ValueError("Scene actor ID range exhausted")
        if counter is not None:
            counter["id"] = next_id - base + 1
        return next_id

    def disable_actor(self, name: str) -> bool:
        """Neutralize a vanilla barrier/actor by moving it far underground."""
        for a in self.actors:
            if a.get("name") == name:
                a["translation"] = {"x": 0.0, "y": -500.0, "z": 0.0}
                a["scale"] = {"x": 0.1, "y": 0.1, "z": 0.1}
                return True
        return False

    def filter_actors(self, keep_fn: Callable[[dict[str, Any]], bool]) -> None:
        self.data["Actor"] = [copy.deepcopy(a) for a in self.actors if keep_fn(a)]

    def configure_standalone_copy(
        self,
        map_name: str,
        warp_pos: tuple[float, float, float] | None = None,
        minimap_name: str | None = None,
        clear_hide_nodes: bool = True,
    ) -> None:
        """
        Convert a cloned vanilla scene JSON into a standalone custom map copy:
        - Sets Scene.MiniMap.filename to a unique name so MapAreaTable matches the new map banner.
        - Renames TerrainActor.name to map_name while preserving model_path (3D mesh + CM_ collision).
        """
        if clear_hide_nodes and self.data.get("Scene", {}).get("Environment"):
            self.data["Scene"]["Environment"][0]["HideNodes"]["names"] = []
        if warp_pos is not None:
            self.data["Scene"]["WarpPointList"] = [
                {"WarpPointPos": list(warp_pos), "WarpPointRot": 0.0, "WarpPointName": "Start"}
            ]
        if "MiniMap" in self.data.get("Scene", {}):
            self.data["Scene"]["MiniMap"]["filename"] = minimap_name or f"{map_name}_minimap"
        for a in self.actors:
            if a.get("type") == "TerrainActor":
                a["name"] = map_name

    def add_lookpoint(
        self,
        name: str,
        pos: tuple[float, float, float],
        rot_y: float,
        script_name: str,
        lp_range: float = 2.5,
        help_text: str = "TXT_LOOKPOINT_CHECK",
    ) -> dict[str, Any]:
        actor = make_lookpoint_locator(
            name=name,
            actor_id=self.next_actor_id("LocatorActor", 553648128),
            pos=pos,
            rot_y=rot_y,
            script_name=script_name,
            lp_range=lp_range,
            help_text=help_text,
        )
        self.actors.append(actor)
        return actor

    def add_entry_point(
        self,
        name: str,
        pos: tuple[float, float, float],
        scale: tuple[float, float, float] = (4.0, 6.0, 1.0),
        entry_offset: tuple[float, float, float] = (0.0, 0.0, 1.0),
        node_hash: int = 0,
        hidden: bool = True,
    ) -> dict[str, Any]:
        actor = make_entry_box(
            name=name,
            actor_id=self.next_actor_id("EventBox", 570425344),
            pos=pos,
            scale=scale,
            entry_offset=entry_offset,
            node_hash=node_hash,
            hidden=hidden,
        )
        self.actors.append(actor)
        return actor

    def add_trigger_box(
        self,
        name: str,
        pos: tuple[float, float, float],
        scale: tuple[float, float, float],
        enter_script_name: str,
        onetime: bool = False,
        node_hash: int = 0,
        outline_order: int = 7,
    ) -> dict[str, Any]:
        actor = make_trigger_box(
            name=name,
            actor_id=self.next_actor_id("EventBox", 570425344),
            pos=pos,
            scale=scale,
            enter_script_name=enter_script_name,
            onetime=onetime,
            node_hash=node_hash,
            outline_order=outline_order,
        )
        self.actors.append(actor)
        return actor

    def save(self, dst_json: Path, write_bin_whiteout: bool = False) -> None:
        """
        Save scene JSON. Set write_bin_whiteout=True when overriding a vanilla map whose
        scene/<map>.bin exists in .p3a; set False for brand-new standalone map copies.
        """
        dst_json.parent.mkdir(parents=True, exist_ok=True)
        dst_json.write_text(json.dumps(self.data, ensure_ascii=False, indent=4), encoding="utf-8")
        bin_path = dst_json.with_suffix(".bin")
        if write_bin_whiteout:
            bin_path.write_bytes(b"")
        elif bin_path.exists():
            bin_path.unlink()
