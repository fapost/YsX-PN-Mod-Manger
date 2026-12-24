"""Falcom #scp v2 bytecode assembler, zero-offset patcher, and verified Ys X syscall/UI helpers."""

from __future__ import annotations

import functools
import struct
import zlib
from pathlib import Path
from typing import Callable, Iterable, Sequence

# Verified character & movement constants (from Ys X vanilla scena scripts)
CHR_PLAYER = 268435453  # 0x0FFFFFFD (active player character)
MOVE_WALK = 1           # Verified from mp_s0001.dat EV_00_01_00 / EV_00_02_00 (speed=1.0, flag=4)
MOVE_RUN = 2            # Verified from mp_s0001.dat M_CHR_MOVE_TURN_RUN / mp_m1230.dat EV_01_20_01
MOVE_DASH = 3           # Verified from mp_m1230.dat M_CHR_MOVE_TURN_DASH / EV_01_20_00


def fnv1a_32(s: bytes) -> int:
    h = 0x811C9DC5
    for b in s:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h


def crc32_std(s: bytes) -> int:
    return zlib.crc32(s) & 0xFFFFFFFF


def detect_hash_fn(scp_path: Path) -> Callable[[bytes], int]:
    """Auto-detect the function-name hash algorithm used by a #scp v2 file."""
    data = scp_path.read_bytes()
    _, func_off, func_cnt, *_ = struct.unpack_from("<4s6I", data, 0)
    samples = []
    for i in range(min(func_cnt, 5)):
        _, _, _, _, _, _, name_hash, name_raw = struct.unpack_from("<8I", data, func_off + i * 32)
        off = name_raw & 0x3FFFFFFF
        end = data.find(b"\x00", off)
        samples.append((data[off:end], name_hash))
    candidates = [
        ("crc32", crc32_std),
        ("crc32_inv", lambda b: (~zlib.crc32(b)) & 0xFFFFFFFF),
        ("fnv1a_32", fnv1a_32),
        ("fnv1a_lower", lambda b: fnv1a_32(b.lower())),
        ("djb2", lambda b: functools.reduce(lambda h, c: ((h * 33) + c) & 0xFFFFFFFF, b, 5381)),
    ]
    for _, fn in candidates:
        if all(fn(n) == h for n, h in samples):
            return fn
    return crc32_std


class ScpBuilder:
    """Minimal Falcom #scp v2 assembler with verified Ys X native UI, camera, actor, and event APIs."""

    def __init__(self, base_offset: int, str_pool_start: int):
        self.base_offset = base_offset
        self.str_pool_start = str_pool_start
        self.strings: list[bytes] = []
        self.str_map: dict[bytes, int] = {}
        self.str_cursor = str_pool_start
        self.code = bytearray()
        self.labels: dict[str, int] = {}
        self.fixups: list[tuple[int, str]] = []
        self.relocs: list[tuple[int, int]] = []  # (code_offset, kind: 1=CODE_ABS32, 2=STR_TAGGED32)

    def add_str(self, text: str) -> int:
        raw = text.encode("utf-8") + b"\x00"
        if raw not in self.str_map:
            self.str_map[raw] = self.str_cursor
            self.strings.append(raw)
            self.str_cursor += len(raw)
        return self.str_map[raw]

    @property
    def pc(self) -> int:
        return self.base_offset + len(self.code)

    def label(self, name: str) -> None:
        self.labels[name] = self.pc

    # ---- Low-level VM instructions ----
    def push_raw(self, val: int) -> None:
        self.code += struct.pack("<BBI", 0x00, 0x04, val & 0xFFFFFFFF)

    def push_int(self, val: int) -> None:
        # @id: keys are linked by core_world against the current content registry.
        if isinstance(val, str) and val.startswith("@id:"):
            self.relocs.append((len(self.code)+2, 4))
            self.push_raw(0x40000000 | self.add_str(val[4:]))
            return
        self.push_raw(0x40000000 | (val & 0x3FFFFFFF))

    def push_flt(self, val: float) -> None:
        bits = struct.unpack("<I", struct.pack("<f", val))[0]
        self.push_raw(0x80000000 | ((bits >> 2) & 0x3FFFFFFF))

    def push_str(self, text: str) -> None:
        off = self.add_str(text)
        self.relocs.append((len(self.code) + 2, 2))
        self.push_raw(0xC0000000 | (off & 0x3FFFFFFF))

    def pop(self, nbytes: int) -> None:
        self.code += struct.pack("<BB", 0x01, nbytes)

    def load_local(self, off: int) -> None:
        self.code += struct.pack("<Bi", 0x02, off)

    def assign_local(self, off: int) -> None:
        self.code += struct.pack("<Bi", 0x05, off)

    def push_reg(self, reg: int = 0) -> None:
        self.code += struct.pack("<BB", 0x09, reg)

    def pop_reg(self, reg: int = 0) -> None:
        self.code += struct.pack("<BB", 0x0A, reg)

    def eq(self) -> None:
        self.code.append(0x15)

    def jmp(self, target_label: str) -> None:
        self.code.append(0x0B)
        self.relocs.append((len(self.code), 1))
        self.fixups.append((len(self.code), target_label))
        self.code += b"\x00\x00\x00\x00"

    def jnz(self, target_label: str) -> None:
        self.code.append(0x0E)
        self.relocs.append((len(self.code), 1))
        self.fixups.append((len(self.code), target_label))
        self.code += b"\x00\x00\x00\x00"

    def jz(self, target_label: str) -> None:
        self.code.append(0x0F)
        self.relocs.append((len(self.code), 1))
        self.fixups.append((len(self.code), target_label))
        self.code += b"\x00\x00\x00\x00"

    def call_ext(self, module: str, func: str, args_emit_fn: Callable[[], None], argc: int) -> None:
        self.code.append(0x25)
        ret_fixup = len(self.code)
        self.relocs.append((ret_fixup, 1))
        self.code += b"\x00\x00\x00\x00"
        args_emit_fn()
        mod_off = self.add_str(module)
        fn_off = self.add_str(func)
        self.relocs.append((len(self.code) + 1, 2))
        self.relocs.append((len(self.code) + 5, 2))
        self.code += struct.pack(
            "<BIIB",
            0x22,
            0xC0000000 | (mod_off & 0x3FFFFFFF),
            0xC0000000 | (fn_off & 0x3FFFFFFF),
            argc,
        )
        struct.pack_into("<I", self.code, ret_fixup, self.pc)

    def syscall(self, sub: int, cmd: int, argc: int) -> None:
        self.code += struct.pack("<BBBB", 0x24, sub, cmd, argc)
        if argc > 0:
            self.pop(argc * 4)

    def ret(self) -> None:
        self.push_raw(0)
        self.pop_reg(0)
        self.code.append(0x0D)

    def finalize(self) -> tuple[bytes, bytes]:
        for pos, lbl in self.fixups:
            struct.pack_into("<I", self.code, pos, self.labels[lbl])
        return b"".join(self.strings), bytes(self.code)

    # ---- Native UI & Dialog API ----
    def emit_talk_begin(self, flag: int = 1) -> None:
        """Lock player movement/input for a native dialog or menu interaction."""
        self.call_ext("system", "OnTalkBegin", lambda: self.push_int(flag), 1)

    def emit_talk_end(self, flag: int = 1) -> None:
        """Restore player movement/input after a native dialog or menu interaction."""
        self.call_ext("system", "OnTalkEnd", lambda: self.push_int(flag), 1)

    def emit_choice_menu(
        self,
        title: str,
        body: str,
        options: Sequence[str],
        menu_id: int = 2,
    ) -> None:
        """
        Display a native Ys X modal message + N-choice menu (verified SYSCALL 0x0F sequence).
        Leaves selected item index in r0 (0..len(options)-1, or -1 if canceled).
        """
        # 1. menu_create(menu_id, 0, 0, 1, 0, 42, 1, 0.0, 5)
        self.push_int(5)
        self.push_flt(0.0)
        self.push_int(1)
        self.push_int(42)
        self.push_int(0)
        self.push_int(1)
        self.push_int(0)
        self.push_int(0)
        self.push_int(menu_id)
        self.syscall(0x0F, 0x00, 9)

        # 2. menu_set_flag
        self.push_int(1); self.push_int(1); self.push_int(menu_id)
        self.syscall(0x0F, 0x0D, 3)
        self.push_int(0); self.push_int(16); self.push_int(menu_id)
        self.syscall(0x0F, 0x0D, 3)

        # 3. menu_add_item(menu_id, idx, "", label)
        for idx, opt_text in enumerate(options):
            self.push_str(opt_text); self.push_str(""); self.push_int(idx); self.push_int(menu_id)
            self.syscall(0x0F, 0x02, 4)

        # 4. menu_open + message box
        self.push_str(""); self.push_str(""); self.push_flt(-1.0); self.push_flt(-1.0); self.push_int(menu_id)
        self.syscall(0x0F, 0x0F, 5)
        self.push_str(body); self.push_int(10); self.push_str(title); self.push_int(menu_id)
        self.syscall(0x0F, 0x25, 4)
        self.push_flt(-1.0); self.push_flt(-1.0); self.push_flt(-1.0); self.push_flt(-1.0); self.push_int(menu_id)
        self.syscall(0x0F, 0x26, 5)

        # 5. Wait for user selection -> save r0 across close calls
        self.push_int(menu_id)
        self.syscall(0x0F, 0x11, 1)
        self.push_reg(0)

        # 6. Close message + menu + reset decide flag
        self.push_int(menu_id)
        self.syscall(0x0F, 0x27, 1)
        self.push_str(""); self.push_int(0); self.push_int(menu_id)
        self.syscall(0x0F, 0x10, 3)
        self.push_int(0)
        self.syscall(0x0F, 0x19, 1)

        self.pop_reg(0)

    def emit_yesno_dialog(
        self,
        title: str,
        body: str,
        opt0: str,
        opt1: str,
        menu_id: int = 2,
    ) -> None:
        """Convenience wrapper for a 2-option native Yes/No confirmation dialog."""
        self.emit_choice_menu(title, body, [opt0, opt1], menu_id=menu_id)

    # ---- Scene Transition, Fade & Timing API ----
    def emit_fade_out(self, dur: float = 0.5, color: int = 0) -> None:
        self.push_int(0); self.push_flt(1.0); self.push_int(color); self.push_flt(dur)
        self.syscall(0x04, 0x00, 4)

    def emit_fade_in(self, dur: float = 0.5, color: int = 0) -> None:
        self.push_int(0); self.push_flt(0.0); self.push_int(color); self.push_flt(dur)
        self.syscall(0x04, 0x00, 4)

    def emit_fade_wait(self, flag: int = 0) -> None:
        self.push_int(flag)
        self.syscall(0x04, 0x01, 1)

    def emit_wait_sec(self, sec: float) -> None:
        self.push_flt(sec)
        self.syscall(0x00, 0x06, 1)

    def emit_ui_show(self, flag: int, show: int) -> None:
        """Show (1) or hide (0) a specific HUD widget bitmask (e.g. 0x08/0x10/0x80) via SYSCALL(0x00, 0x51)."""
        self.push_int(show)
        self.push_int(flag)
        self.syscall(0x00, 0x51, 2)

    def emit_actor_get_id_from_name(self, actor_name: str) -> None:
        """Resolve a scene actor's runtime actor_id by name into r0 via SYSCALL(0x10, 0x08)."""
        self.push_str(actor_name)
        self.syscall(0x10, 0x08, 1)

    def emit_actor_set_flag(self, actor_name: str, flag: int) -> None:
        """Set a scene actor flag bit (e.g. flag=56 to disable/hide a LocatorActor/LookPoint) via SYSCALL(0x10, 0x06)."""
        self.push_int(flag)
        self.emit_actor_get_id_from_name(actor_name)
        self.push_reg(0)
        self.syscall(0x10, 0x06, 2)

    def emit_actor_reset_flag(self, actor_name: str, flag: int) -> None:
        """Clear a scene actor flag bit (e.g. flag=56 to re-enable/show a LocatorActor/LookPoint) via SYSCALL(0x10, 0x07)."""
        self.push_int(flag)
        self.emit_actor_get_id_from_name(actor_name)
        self.push_reg(0)
        self.syscall(0x10, 0x07, 2)

    def emit_chr_set_chr_id(self, actor_name: str, chr_id: int) -> None:
        """Bind a scene actor (resolved by name) to a scriptable chr_id via SYSCALL(0x01, 0x61)."""
        self.push_int(chr_id)
        self.emit_actor_get_id_from_name(actor_name)
        self.push_reg(0)
        self.syscall(0x01, 0x61, 2)

    def emit_chr_set_flag(self, chr_id: int, flag: int) -> None:
        """Set a character flag bit via SYSCALL(0x01, 0x02)."""
        self.push_int(flag)
        self.push_int(chr_id)
        self.syscall(0x01, 0x02, 2)

    def emit_chr_reset_flag(self, chr_id: int, flag: int) -> None:
        """Clear a character flag bit via SYSCALL(0x01, 0x03)."""
        self.push_int(flag)
        self.push_int(chr_id)
        self.syscall(0x01, 0x03, 2)

    def emit_chr_set_status(self, chr_id: int, status_id: int, value: int) -> None:
        """Set a character status parameter (e.g. status_id=1 for level) via SYSCALL(0x0B, 0x61)."""
        self.push_int(value)
        self.push_int(status_id)
        self.push_int(chr_id)
        self.syscall(0x0B, 0x61, 3)

    def emit_chr_set_unittype(self, chr_id: int, unit_type: int) -> None:
        """Switch a character's unit type (1=Peaceful NPC, 2=Battle Enemy) via SYSCALL(0x01, 0x65)."""
        self.push_int(unit_type)
        self.push_int(chr_id)
        self.syscall(0x01, 0x65, 2)

    def emit_chr_attach_model(self, chr_id: int, model_name: str, node_name: str, child_node: str = "world") -> None:
        """Attach a weapon/prop model to a character's bone node via SYSCALL(0x01, 0x1E, argc=4).
        Verified from Ys X c0010.dat: (chr_id, model_name, parent_node, child_node='world')."""
        self.push_str(child_node)
        self.push_str(node_name)
        self.push_str(model_name)
        self.push_int(chr_id)
        self.syscall(0x01, 0x1E, 4)

    def emit_chr_detach_model(self, chr_id: int, model_name: str) -> None:
        """Detach an attached weapon/prop model via SYSCALL(0x01, 0x1F)."""
        self.push_str(model_name)
        self.push_int(chr_id)
        self.syscall(0x01, 0x1F, 2)

    def emit_chr_change_anime(self, chr_id: int, ani_name: str, blend: float = 5.0, slot: int = 0) -> None:
        """Trigger an animation state function (e.g. 'AniAtk1', 'AniWait') via SYSCALL(0x0B, 0x02).
        NOTE: arg4 (slot) is used directly as an array index at ysx_pn.exe + 0x23DD7D
        (stride 0x90 into [r12+0xF90] and stride 8 into [r12+0x1258]); passing -99999999
        crashes with WRITE AV at -14.4 GB offset."""
        self.push_int(0)
        self.push_int(slot)
        self.push_int(1)
        self.push_flt(blend)
        self.push_str(ani_name)
        self.push_int(chr_id)
        self.syscall(0x0B, 0x02, 6)

    def emit_scene_jump(self, map_name: str, entry_name: str = "") -> None:
        self.emit_fade_out(0.0)
        self.emit_fade_wait(0)
        self.push_str(entry_name)
        self.push_str(map_name)
        self.syscall(0x0C, 0x0C, 2)

    # ---- Actor Control API ----
    def emit_chr_set_pos(self, chr_id: int, x: float, y: float, z: float, rot_y: float) -> None:
        self.push_flt(rot_y)
        self.push_flt(z)
        self.push_flt(y)
        self.push_flt(x)
        self.push_int(chr_id)
        self.syscall(0x01, 0x00, 5)

    def emit_chr_move_to(
        self,
        chr_id: int,
        x: float,
        y: float,
        z: float,
        speed: float = 1.0,
        move_type: int = MOVE_WALK,
        flag: int = 4,
    ) -> None:
        self.push_int(flag)
        self.push_int(move_type)
        self.push_flt(speed)
        self.push_flt(z)
        self.push_flt(y)
        self.push_flt(x)
        self.push_int(chr_id)
        self.syscall(0x01, 0x09, 7)

    def emit_chr_look_dir(self, chr_id: int, pitch: float, yaw: float, dur: float = 0.35) -> None:
        """Turn character head/gaze to (pitch, yaw) degrees over dur seconds (SYSCALL 0x01, 0x04)."""
        self.push_flt(dur)
        self.push_flt(yaw)
        self.push_flt(pitch)
        self.push_int(chr_id)
        self.syscall(0x01, 0x04, 4)

    def emit_chr_look_reset(self, chr_id: int, dur: float = 0.25) -> None:
        """Reset character head/gaze back to forward over dur seconds (SYSCALL 0x01, 0x08)."""
        self.push_flt(dur)
        self.push_int(chr_id)
        self.syscall(0x01, 0x08, 2)

    def emit_chr_emotion_play(
        self,
        chr_id: int,
        emo_name: str,
        node_name: str = "",
        x: float = 0.0,
        y: float = 0.0,
        z: float = 0.0,
    ) -> None:
        """Play a native emotion bubble (e.g. 'emo_bikkuri' = '!', 'emo_pa', 'emo_ten') (SYSCALL 0x01, 0x6D)."""
        self.push_flt(z)
        self.push_flt(y)
        self.push_flt(x)
        self.push_str(node_name)
        self.push_str(emo_name)
        self.push_int(chr_id)
        self.syscall(0x01, 0x6D, 6)

    # ---- Cutscene Subtitle Talk Box & Dialogue Selection Bar ----
    def emit_subtitle_talk(
        self,
        lines: Sequence[str],
        chr_id: int = 65535,
        keep_open: bool = False,
    ) -> None:
        """
        Display a native cutscene bottom subtitle bar (SYSCALL 0x05, 0x0B).
        Pass keep_open=True when immediately followed by emit_dialogue_selection().
        """
        argc = 1
        for i in range(len(lines) - 1, -1, -1):
            self.push_str(lines[i])
            argc += 1
            if i > 0:
                self.push_int(10)  # newline token
                argc += 1
        self.push_int(chr_id)
        self.syscall(0x05, 0x0B, argc)
        if keep_open:
            # wait_prompt_no_close_mes -> leaves subtitle visible behind dialogue choices
            self.syscall(0x05, 0x21, 0)
        else:
            # wait_prompt -> mes_subtitle_close -> mes_subtitle_close_wait
            self.syscall(0x05, 0x01, 0)
            self.push_int(0)
            self.push_int(65535)
            self.syscall(0x05, 0x0C, 2)
            self.push_int(65535)
            self.syscall(0x05, 0x0D, 1)

    def emit_dialogue_selection(
        self,
        options: Sequence[str],
        x: int = 1100,
        base_y: int = 790,
        close_subtitle: bool = True,
    ) -> None:
        """
        Display the native cutscene dialogue choice bar with Adol portrait (verbatim from M_SELECTION_CHR).
        Leaves 1-based selected index in r0 (1 for first option, 2 for second, etc.).
        """
        # 1. menu_create(0, 1, 200, 8, 0, 38, 1, 0.0, 5)
        self.push_int(5)
        self.push_flt(0.0)
        self.push_int(1)
        self.push_int(38)
        self.push_int(0)
        self.push_int(8)
        self.push_int(200)
        self.push_int(1)
        self.push_int(0)
        self.syscall(0x0F, 0x00, 9)

        # 2. menu_set_flag(0, 8 | 512, 1) & menu_item_set_space(0, -10)
        self.push_int(1)
        self.push_int(520)
        self.push_int(0)
        self.syscall(0x0F, 0x0D, 3)

        self.push_int(-10)
        self.push_int(0)
        self.syscall(0x0F, 0x06, 2)

        # 3. menu_add_item(0, 1..N, "", opt_text)
        for idx, opt_text in enumerate(options, start=1):
            self.push_str(opt_text)
            self.push_str("")
            self.push_int(idx)
            self.push_int(0)
            self.syscall(0x0F, 0x02, 4)

        # 4. menu_open(0, x, y, "", "")
        y = base_y - 62 * len(options)
        self.push_str("")
        self.push_str("")
        self.push_int(y)
        self.push_int(x)
        self.push_int(0)
        self.syscall(0x0F, 0x0F, 5)

        # 5. Wait for open animation, enable input, wait for selection -> save r0
        self.push_int(0); self.push_int(128); self.push_int(0)
        self.syscall(0x0F, 0x0D, 3)
        self.push_int(0)
        self.syscall(0x0F, 0x37, 1)
        self.push_int(1); self.push_int(128); self.push_int(0)
        self.syscall(0x0F, 0x0D, 3)

        self.push_int(0)
        self.syscall(0x0F, 0x11, 1)
        self.push_reg(0)

        # 6. Close menu & optional subtitle cleanly, then restore r0
        self.push_str(""); self.push_int(0); self.push_int(0)
        self.syscall(0x0F, 0x10, 3)
        if close_subtitle:
            self.push_int(0); self.push_int(65535)
            self.syscall(0x05, 0x03, 2)
            self.push_int(65535)
            self.syscall(0x05, 0x0D, 1)
        self.push_int(0)
        self.syscall(0x0F, 0x12, 1)

        self.pop_reg(0)

    # ---- Camera API ----
    def emit_camera_lookat(self, x: float, y: float, z: float, dur: float, interp: int = 0, flag: int = -1) -> None:
        self.push_int(flag); self.push_int(interp); self.push_flt(dur)
        self.push_flt(z); self.push_flt(y); self.push_flt(x)
        self.syscall(0x02, 0x00, 6)

    def emit_camera_rotate(self, pitch: float, yaw: float, roll: float, dur: float, interp: int = 0, flag: int = -1) -> None:
        self.push_int(flag); self.push_int(interp); self.push_flt(dur)
        self.push_flt(roll); self.push_flt(yaw); self.push_flt(pitch)
        self.syscall(0x02, 0x02, 6)

    def emit_camera_distance(self, dist: float, dur: float, interp: int = 0, flag: int = -1) -> None:
        self.push_int(flag); self.push_int(interp); self.push_flt(dur); self.push_flt(dist)
        self.syscall(0x02, 0x03, 4)

    def emit_camera_fov(self, fov: float, dur: float, interp: int = 0, flag: int = -1) -> None:
        self.push_int(flag); self.push_int(interp); self.push_flt(dur); self.push_flt(fov)
        self.syscall(0x02, 0x04, 4)

    def emit_camera_reset(self, dur: float = 0.5) -> None:
        self.push_flt(dur)
        self.syscall(0x02, 0x3A, 1)

    def emit_camera_wait_change(self) -> None:
        self.syscall(0x02, 0x3B, 0)

    # ---- Cutscene Event & Skip Lifecycle API ----
    def emit_event_begin(self, event_id: int, flag: int = 1) -> None:
        """Start a cutscene registered in t_event.tbl (enables native Skip -> _END callback)."""
        self.call_ext("system", "OnEventBegin", lambda: (self.push_int(flag), self.push_int(event_id)), 2)

    def emit_event_pause_enable(self, enable: int) -> None:
        self.push_int(enable)
        self.syscall(0x03, 0x4C, 1)

    def emit_event_skip_enable(self, enable: int) -> None:
        self.push_int(enable)
        self.syscall(0x03, 0x27, 1)

    def emit_event_skip_stop(self) -> None:
        self.syscall(0x03, 0x28, 0)

    def emit_event_is_skipped(self) -> None:
        self.syscall(0x03, 0x35, 0)

    def emit_event_finalize(self, flag: int = 0) -> None:
        self.call_ext("system", "OnEventFinalize", lambda: self.push_int(flag), 1)

    def emit_event_end(self, flag: int = 1) -> None:
        """End a cutscene and restore gameplay/HUD (flag=1 matches all vanilla _END handlers)."""
        self.call_ext("system", "OnEventEnd", lambda: self.push_int(flag), 1)

    def emit_standard_event_end(
        self,
        chr_id: int,
        end_pos: tuple[float, float, float],
        end_rot_y: float = 0.0,
        cam_reset_dur: float = 0.5,
        fade_in_dur: float = 0.5,
    ) -> None:
        """Emit the verified skip-safe vanilla teardown sequence for an _END callback."""
        self.emit_event_skip_stop()
        self.emit_event_skip_enable(0)
        self.emit_event_pause_enable(0)
        self.emit_chr_set_pos(chr_id, end_pos[0], end_pos[1], end_pos[2], end_rot_y)
        self.emit_camera_reset(cam_reset_dur)
        self.emit_camera_wait_change()
        self.emit_fade_in(fade_in_dur)
        self.emit_fade_wait(0)
        self.emit_event_end(1)
        self.ret()


def append_funcs_to_scp(
    src_path: Path,
    dst_path: Path,
    build_funcs_cb: Callable[..., dict[str, int] | Iterable[str]],
    hash_fn: Callable[[bytes], int] | None = None,
    nop_all_orig_funcs: bool = False,
) -> int:
    """
    Append custom functions to an existing #scp v2 script without shifting any original offsets.
    Returns the new total function count.
    """
    if hash_fn is None:
        hash_fn = detect_hash_fn(src_path)

    orig = bytearray(src_path.read_bytes())
    magic, func_off, func_cnt, *_ = struct.unpack_from("<4s6I", orig, 0)
    if magic != b"#scp":
        raise ValueError(f"Not a #scp file: {src_path}")

    while len(orig) % 4 != 0:
        orig.append(0)

    str_start = len(orig)
    dummy = ScpBuilder(base_offset=0, str_pool_start=str_start)
    func_names = build_funcs_cb(dummy, return_offsets=False)
    for fn in func_names:
        dummy.add_str(fn)
    str_blob = b"".join(dummy.strings)
    while len(str_blob) % 4 != 0:
        str_blob += b"\x00"

    code_start = str_start + len(str_blob)
    real = ScpBuilder(base_offset=code_start, str_pool_start=str_start)
    func_offsets = build_funcs_cb(real, return_offsets=True)
    nop_stub_off = real.pc
    real.ret()
    for fn in func_offsets.keys():
        real.add_str(fn)
    str_blob2, code_blob = real.finalize()
    while len(str_blob2) % 4 != 0:
        str_blob2 += b"\x00"
    if len(str_blob2) != len(str_blob):
        raise RuntimeError("String pool length mismatch between pass 1 and pass 2")

    out = bytearray(orig)
    out += str_blob2
    out += code_blob
    while len(out) % 4 != 0:
        out.append(0)

    new_func_off = len(out)
    orig_table = bytearray(orig[func_off : func_off + func_cnt * 32])
    orig_name_to_idx: dict[str, int] = {}
    for i in range(func_cnt):
        name_raw = struct.unpack_from("<I", orig_table, i * 32 + 28)[0] & 0x3FFFFFFF
        if name_raw < len(orig):
            ez = orig.find(b"\x00", name_raw)
            nm = orig[name_raw:ez].decode("utf-8", errors="replace") if ez >= 0 else ""
            if nm and nm not in orig_name_to_idx:
                orig_name_to_idx[nm] = i
        if nop_all_orig_funcs:
            struct.pack_into("<I", orig_table, i * 32, nop_stub_off)

    appended_cnt = 0
    _, _, sample_def, sample_dbg, _, sample_stack, _, _ = struct.unpack_from("<8I", orig, func_off)
    appended_entries = bytearray()
    for fn_name, fn_code_off in func_offsets.items():
        if fn_name in orig_name_to_idx:
            # Override existing function entry in-place (e.g. Init / Reinit)
            struct.pack_into("<I", orig_table, orig_name_to_idx[fn_name] * 32, fn_code_off)
        else:
            name_off = real.str_map[fn_name.encode("utf-8") + b"\x00"]
            appended_entries += struct.pack(
                "<8I",
                fn_code_off,
                0x00000000,
                sample_def,
                sample_dbg,
                0,
                sample_stack,
                hash_fn(fn_name.encode("utf-8")),
                0xC0000000 | (name_off & 0x3FFFFFFF),
            )
            appended_cnt += 1

    out += orig_table
    out += appended_entries
    total_funcs = func_cnt + appended_cnt
    struct.pack_into("<II", out, 4, new_func_off, total_funcs)
    dst_path.parent.mkdir(parents=True, exist_ok=True)
    dst_path.write_bytes(out)
    return total_funcs


def build_scpp_patch(
    build_funcs_cb: Callable[..., dict[str, int] | Iterable[str]],
    dst_path: Path,
    hash_fn: Callable[[bytes], int] = crc32_std,
) -> int:
    """
    Emit a relocatable 'SCPP' v1 patch consumed by core_world at runtime so multiple MODs
    can append functions onto the same shared script (e.g. mp_s0001.dat) with zero VFS conflicts.
    """
    b = ScpBuilder(base_offset=0, str_pool_start=0)
    func_offsets = build_funcs_cb(b, return_offsets=True)
    for fn in func_offsets.keys():
        b.add_str(fn)
    str_blob, code_blob = b.finalize()

    out = bytearray()
    out += struct.pack(
        "<4s5I",
        b"SCPP",
        1,
        len(func_offsets),
        len(str_blob),
        len(code_blob),
        len(b.relocs),
    )
    for fn_name, fn_code_off in func_offsets.items():
        name_off = b.str_map[fn_name.encode("utf-8") + b"\x00"]
        out += struct.pack("<3I", name_off, fn_code_off, hash_fn(fn_name.encode("utf-8")))
    for roff, rkind in b.relocs:
        out += struct.pack("<2I", roff, rkind)
    out += str_blob
    out += code_blob

    dst_path.parent.mkdir(parents=True, exist_ok=True)
    dst_path.write_bytes(out)
    return len(func_offsets)
