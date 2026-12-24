"""Zero-overwrite VFS mod package builder (mod.ini, mods.cfg, dual-locale override layout)."""

from __future__ import annotations

import re
from tempfile import NamedTemporaryFile
from pathlib import Path
from uuid import UUID, uuid4
from typing import Callable, Iterable

from . import media
from .scp import append_funcs_to_scp
from .tbl import register_event_in_tbl, register_map_in_tbl


class ModPackageBuilder:
    """Packages a zero-overwrite Ys X VFS content mod under <game_root>/YsX PN Mod/mods/<mod_id>/."""

    def __init__(
        self,
        game_root: Path,
        mod_id: str,
        name: str,
        desc: str,
        name_en: str | None = None,
        desc_en: str | None = None,
        name_ja: str | None = None,
        priority: int = 20,
        default_enabled: bool = True,
        requires: list[str] | None = None,
        version: str = "0.1.0-dev",
        author: str = "",
        save_uuid: str | None = None,
    ):
        self.game_root = Path(game_root)
        self.mod_id = mod_id
        self.version, self.author = version, author
        self.save_uuid = save_uuid
        self.name = name
        self.desc = desc
        self.name_en = name_en or name
        self.desc_en = desc_en or desc
        self.name_ja = name_ja or name
        self.priority = priority
        self.default_enabled = default_enabled
        self.requires = list(requires) if requires else []

        self.mods_root = self.game_root / "YsX PN Mod"
        self.mod_dir = self.mods_root / "mods" / mod_id
        self.override_dir = self.mod_dir / "override"
        self.mods_cfg = self.mods_root / "mods.cfg"

    def override_path(self, rel: str) -> Path:
        return self.override_dir / rel

    def clean_override_files(self, rel_paths: Iterable[str]) -> None:
        for rel in rel_paths:
            p = self.override_path(rel)
            if p.exists():
                p.unlink()

    def write_script_dual_locale(
        self,
        src_scp: Path,
        script_stem: str,
        build_funcs_cb: Callable,
        hash_fn: Callable[[bytes], int] | None = None,
        nop_all_orig_funcs: bool = False,
        locales: tuple[str, ...] = ("script", "script_eng"),
    ) -> list[Path]:
        written = []
        for loc in locales:
            dst = self.override_path(f"{loc}/scena/{script_stem}.dat")
            append_funcs_to_scp(
                src_scp,
                dst,
                build_funcs_cb=build_funcs_cb,
                hash_fn=hash_fn,
                nop_all_orig_funcs=nop_all_orig_funcs,
            )
            written.append(dst)
        return written

    def register_event_dual_locale(
        self,
        src_tbl_main: Path,
        src_tbl_eng: Path | None,
        event_id: int,
        title: str,
        map_name: str,
        main_func: str,
        end_func: str,
    ) -> list[Path]:
        dst_main = self.override_path("table/t_event.tbl")
        dst_eng = self.override_path("table_eng/t_event.tbl")
        register_event_in_tbl(src_tbl_main, dst_main, event_id, title, map_name, main_func, end_func)
        register_event_in_tbl(src_tbl_eng or src_tbl_main, dst_eng, event_id, title, map_name, main_func, end_func)
        return [dst_main, dst_eng]

    def register_map_dual_locale(
        self,
        src_tbl_main: Path,
        src_tbl_eng: Path | None,
        map_name: str,
        display_name: str,
        area_id: int,
        template_map: str = "mp_m1230",
        minimap_name: str | None = None,
    ) -> list[Path]:
        dst_main = self.override_path("table/t_map_info.tbl")
        dst_eng = self.override_path("table_eng/t_map_info.tbl")
        register_map_in_tbl(src_tbl_main, dst_main, map_name, display_name, area_id, template_map, minimap_name)
        register_map_in_tbl(src_tbl_eng or src_tbl_main, dst_eng, map_name, display_name, area_id, template_map, minimap_name)
        return [dst_main, dst_eng]

    @staticmethod
    def _symbol(key: str) -> str:
        if not re.fullmatch(r"[a-z0-9_-]+(?:\.[a-z0-9_-]+)*", key):
            raise ValueError(f"Invalid local symbol {key!r}")
        return key

    @staticmethod
    def _write_decl(path: Path, data: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        with NamedTemporaryFile("w", dir=path.parent, delete=False, encoding="utf-8") as tmp:
            tmp.write(data)
        Path(tmp.name).replace(path)

    def _section(self, section: str, fields: dict[str, str], filename: str) -> str:
        path = self.mod_dir / filename
        data = path.read_text("utf-8-sig") if path.exists() else ""
        for value in fields.values():
            if any(c in value for c in "\r\n\0"):
                raise ValueError("Multiline declaration")
        block = f"[{section}]\n" + "".join(f"{k}={v}\n" for k,v in fields.items() if v)
        pattern = re.compile(r"(?ims)^\["+re.escape(section)+r"\][ \t]*\n.*?(?=^\[|\Z)")
        if len(pattern.findall(data)) > 1:
            raise ValueError(f"Duplicate section {section}")
        updated, count = pattern.subn(lambda _: block+"\n", data)
        return updated if count else (data.rstrip()+"\n\n"+block).lstrip()

    def _world(self, section: str, fields: dict[str, str]) -> str:
        self._write_decl(self.mod_dir/"world_patch.ini", self._section(section, fields, "world_patch.ini"))
        if "world_core" not in self.requires:
            self.requires.append("world_core")
        return self.mod_id+"/"+section

    def declare_map(self, key: str, display_name: str, *, template_map: str = "mp_m1230",
                    fallback_base: str = "", map_name: str | None = None) -> str:
        symbol = self._symbol(key)
        name = map_name or "mp_mod_"+self.mod_id+"_"+symbol.replace(".", "_")
        if not re.fullmatch(r"mp_[a-z0-9_-]{1,52}", name):
            raise ValueError("Invalid scene name")
        self._world("map."+symbol, dict(map_name=name, display_name=display_name,
            template_map=template_map, fallback_base=fallback_base))
        return name

    def declare_event(self, key: str, title: str, map_name: str, main_func: str, *,
                      end_func: str = "", fallback_base: str = "") -> str:
        if not main_func or not map_name:
            raise ValueError("Missing scene or function")
        return self._world("event."+self._symbol(key), dict(title=title, map_name=map_name,
            main_func=main_func, end_func=end_func, fallback_base=fallback_base))

    def declare_action(self, key: str, clip: str) -> str:
        symbol = "action."+self._symbol(key)
        if not clip or any(c in clip for c in "\r\n\0"):
            raise ValueError("Invalid clip")
        return self._content(symbol, clip)

    def declare_media(self, kind: str, key: str, relative_file: str) -> str:
        media.validate(self.mod_dir, kind, relative_file)
        return self._content(kind+"."+self._symbol(key), relative_file)

    def declare_wall_policy(self, map_key: str, mode: str, provider: str, *,
                            zone: str = "", bounds=()) -> str:
        """One of inherit, puzzle, training, deny_external. Parent maps come first."""
        from .wall_policy import validate
        from tempfile import TemporaryDirectory
        import configparser
        if mode not in ("inherit", "puzzle", "training", "deny_external"):
            raise ValueError("Unknown mode")
        if not re.fullmatch(r"[a-z0-9_.-]+/system\.wall_run", provider):
            raise ValueError("Expected a qualified wall provider")
        key = self._symbol(map_key)
        target = "map."+key
        fields = {}
        if zone:
            target = "zone."+self._symbol(zone)
            fields.update(map=key, bounds=",".join(str(float(c)) for c in bounds))
        elif bounds:
            raise ValueError("Only zones have bounds")
        fields["policy"] = "allow_list" if mode in ("training", "puzzle") else mode
        if mode == "training":
            fields.update(allow=provider, temporary_grant=provider, require=provider)
        cfg = configparser.ConfigParser(interpolation=None)
        cfg.read(self.mod_dir/"world_patch.ini", encoding="utf-8-sig")
        maps = {s:cfg[s].get("map_name", "") for s in cfg if s.startswith("map.")}
        data = self._section(target, fields, "systems.ini")
        with TemporaryDirectory() as temp:
            trial = Path(temp)/"systems.ini"
            trial.write_text(data, encoding="utf8")
            if validate(self.mod_id, trial, maps, {provider:"flag.bell|movement.vertical"}) > 64:
                raise ValueError("Too many wall rules")
        self._write_decl(self.mod_dir/"systems.ini", data)
        for dep in ("world_core", "save_core", provider.split("/")[0]):
            if dep != self.mod_id and dep not in self.requires:
                self.requires.append(dep)
        return self.mod_id+"/"+target

    def _content(self, symbol: str, clip: str) -> str:
        path = self.mod_dir / "content.ini"
        lines = path.read_text("utf-8-sig").splitlines() if path.exists() else []
        hits = [i for i, line in enumerate(lines) if line.partition("=")[0].lower()==symbol]
        if len(hits)>1:
            raise ValueError("Duplicate "+symbol)
        if hits:
            lines[hits[0]]=symbol+"="+clip
        else:
            lines.append(symbol+"="+clip)
        self._write_decl(path,"\n".join(lines)+"\n")
        if "content_core" not in self.requires:
            self.requires.append("content_core")
        return self.mod_id+"/"+symbol



    def write_metadata(self, enable_in_cfg: bool = True) -> None:
        self.mod_dir.mkdir(parents=True, exist_ok=True)
        metadata = self.mod_dir / "mod.ini"
        existing = {}
        if metadata.exists():
            for line in metadata.read_text(encoding="utf-8-sig").splitlines():
                key, _, value = line.partition("=")
                existing[key.strip().lower()] = value.strip()
        previous = existing.get("save_uuid")
        self.save_uuid = str(UUID(self.save_uuid or previous)) if self.save_uuid or previous else str(uuid4())
        if previous and UUID(previous) != UUID(self.save_uuid):
            raise ValueError("Package UUID changed in an existing mod directory")
        if any(c in self.version + self.author for c in "\r\n\0"):
            raise ValueError("Invalid package metadata")
        ini = (
            f"save_uuid={self.save_uuid}\nversion={self.version}\nauthor={self.author}\n"
            f"name={self.name}\n"
            f"name_en={self.name_en}\n"
            f"name_ja={self.name_ja}\n"
            f"desc={self.desc}\n"
            f"desc_en={self.desc_en}\n"
            f"default_enabled={1 if self.default_enabled else 0}\n"
            "early_init=0\n"
            "hot_toggle=0\n"
            "index_override=1\n"
            f"priority={self.priority}\n"
            "min_host_version=1.2\n"
            "requires_vfs=1\n"
            + (f"requires={','.join(self.requires)}\n" if self.requires else "")
        )
        (self.mod_dir / "mod.ini").write_text(ini, encoding="utf-8")
        if enable_in_cfg and self.mods_cfg.exists():
            cfg = self.mods_cfg.read_text(encoding="utf-8")
            if f"{self.mod_id}=" not in cfg:
                if cfg and not cfg.endswith("\n"):
                    cfg += "\n"
                cfg += f"{self.mod_id}={1 if self.default_enabled else 0}\n"
                self.mods_cfg.write_text(cfg, encoding="utf-8")
