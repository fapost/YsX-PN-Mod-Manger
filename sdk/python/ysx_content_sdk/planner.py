"""Read-only preflight, failure quarantine, symbol explanation, and clean packaging."""
import argparse
import configparser
import json
import os
import re
import struct
import tempfile
import zipfile
from pathlib import Path
from uuid import UUID
from . import font_metrics
from . import media
from . import words
from .tbl import TblPatcher
from .wall_policy import validate as validate_wall

HOST_VERSION = (1, 9)
CORE_SERVICES = frozenset({
    'mod_manager', 'ui_core', 'save_core', 'system_core', 'content_core',
    'world_core', 'character_core', 'lang_core',
})
CORE_ALIASES = {
    'core_ui': 'ui_core',
    'core_lang': 'lang_core',
    'core_content': 'content_core',
    'core_character': 'character_core',
    'core_world': 'world_core',
    'core_system': 'system_core',
}


def _canon_dep(dep: str) -> str:
    k = dep.strip().lower()
    return CORE_ALIASES.get(k, k)
PACK_EXCLUDED_DIRS = frozenset({
    'cache', 'logs', 'saves', 'backups', '__pycache__', '.git', '.vscode', 'save', 'backup',
})
PACK_EXCLUDED_NAMES = frozenset({
    'registration.ini', 'load_plan.json', 'content_ids.ini', 'world_id_registry.ini',
    'mods.cfg', 'resource_trace.ini', 'fixture.only', 'media.only', 'audio.only',
    'ysx_pn.exe', 'winmm.dll', 'user.dat', 'detail.json', 'save.dat',
})
PACK_EXCLUDED_SUFFIXES = frozenset({
    '.modsave', '.earned', '.log', '.tmp', '.bak', '.pyc', '.pyo',
    '.pdb', '.exp', '.lib', '.obj', '.p3a', '.zip', '.7z', '.rar',
})


def pairs(path):
    if path.is_file():
        for line in path.read_text('utf-8-sig').splitlines():
            if not line.strip() or line.strip().startswith(('#', ';', '[')):
                continue
            key, sep, value = line.partition('=')
            if not sep:
                raise ValueError(f'{path}: {line}')
            yield key.lower().strip(), value.strip()


def sections(path):
    cfg = configparser.ConfigParser(interpolation=None, delimiters=('=',))
    if path.is_file():
        cfg.read(path, encoding='utf-8-sig')
    return cfg


def u32(buf, off=0):
    return struct.unpack_from('<I', buf, off)[0]


def rows(path, table):
    t = TblPatcher(path)
    h = t.headers[table]
    if h.data_off + h.entry_cnt*h.entry_size > len(t.orig):
        raise ValueError(f'truncated table {path}')
    for i in range(h.entry_cnt):
        yield t, t.get_entry_bytes(table, i)


def stem(name, used):
    match = re.match(r'(?:w_)?c(\d{4})(?:$|[._])', name.lower())
    if match:
        used.add(int(match[1]))


def _safe_child(root, rel):
    if not rel or '\\' in rel or ':' in rel or rel.startswith('/'):
        raise ValueError(f'invalid relative path {rel!r}')
    cur = Path(root)
    for part in rel.split('/'):
        if part in ('', '.', '..'):
            raise ValueError(f'unsafe relative path {rel!r}')
        cur = cur / part
        if cur.is_symlink():
            raise ValueError(f'symlink not allowed {rel!r}')
    resolved = cur.resolve()
    if not resolved.is_relative_to(Path(root).resolve()):
        raise ValueError(f'outside package {rel!r}')
    return resolved


def _load_profile(profile):
    if profile is None:
        return {}
    raw = profile
    if not isinstance(raw,dict):
        path = Path(profile)
        text = path.read_text('utf-8-sig').strip()
        if not text:
            return {}
        if path.suffix.lower()=='.json' or text.startswith('{'):
            raw=json.loads(text)
        else:
            raw=dict(pairs(path))
    if not isinstance(raw,dict):
        raise ValueError('profile must be a JSON object or key=value file')
    if isinstance(raw.get('mods'),dict):
        raw=raw['mods']
    result={}
    for key,value in raw.items():
        flag=str(value).strip().lower()
        if not isinstance(key,str) or not key.strip() or flag not in ('1','0','true','false','yes','no','on','off'):
            raise ValueError('invalid profile toggle '+str(key))
        result[key.strip().lower()]='1' if flag in ('1','true','yes','on') else '0'
    return result


def _discover_mods(root, profile=None):
    config = dict(pairs(root/'mods.cfg'))
    if profile is not None:
        config.update(_load_profile(profile))
    mods = {}
    duplicates = []
    for folder in ('mods', 'core_mod'):
        for ini in sorted((root/folder).glob('*/mod.ini')):
            key = ini.parent.name.lower()
            try:
                meta = dict(pairs(ini))
            except Exception as err:
                mods[key] = (ini.parent, {'__parse_error__': str(err)})
                continue
            is_service = meta.get('type', meta.get('role', '')).lower() == 'service' or key in CORE_SERVICES
            enabled = is_service or config.get(key, meta.get('default_enabled', '1')).lower() in ('1', 'true')
            if enabled:
                if key in mods:
                    duplicates.append(key)
                else:
                    mods[key] = (ini.parent, meta)
    return mods, duplicates


def _validate_single_package(mid, d, meta, *, check_word_locales=False):
    """Validate one package's internal declarations and extract structured metadata."""
    if '__parse_error__' in meta:
        raise ValueError(meta['__parse_error__'])
    if tuple(map(int, meta.get('min_host_version', '0.0').split('.')[:2])) > HOST_VERSION:
        raise ValueError('host too old for ' + mid)
    save_uuid = str(UUID(meta['save_uuid'])) if meta.get('save_uuid') else ''
    requires = [_canon_dep(dep) for dep in meta.get('requires', '').split(',') if dep.strip()]

    declarations = {}
    local_bindings = []
    char_claims = []
    char_required = []
    world_symbols = []
    local_maps = {}
    map_claims = []
    minimap_claims = []
    bases = {'map': set(), 'event': set()}
    scpp_refs = {}
    scene_patches = []
    override_files = []

    for key, value in pairs(d/'content.ini'):
        full = mid + '/' + key
        if not re.fullmatch(r'(character|item|model|action|flag|system|bgm|sfx|icon)\.[a-z0-9_.-]+', key) or not value:
            raise ValueError(full)
        if full in declarations:
            raise ValueError(f'symbol:{full} duplicate in {mid}')
        if key.startswith('character.') and value.startswith('@'):
            ref = value[1:].lower()
            ref = ref if '/' in ref else mid + '/' + ref
            if not ref.split('/', 1)[1].startswith('model.'):
                raise ValueError('expected model ' + ref)
            local_bindings.append((ref, 'content.ini', key))
        if key.startswith('flag.') and value != 'save':
            raise ValueError('invalid flag ' + full)
        if key.startswith('system.'):
            flag, sep, category = value.partition('|')
            if not sep or not flag.startswith('flag.') or not category:
                raise ValueError('invalid system ' + full)
            local_bindings.append((mid + '/' + flag, 'content.ini', key))
        if key.startswith('item.') and (len(value.split('|')) < 4 or not value.partition('|')[0].isdigit()):
            raise ValueError('invalid item ' + full)
        kind = key.partition('.')[0]
        if kind in media.KINDS:
            media.validate(d, kind, value)
        declarations[full] = value

    for key, value in pairs(d/'character.ini'):
        if key in ('slot', 'alias'):
            asset_rel = value.split('|')[0]
            char_claims.append((asset_rel.lower().replace('\\', '/'), key, value))
        if key == 'required':
            req_path = _safe_child(d/'override', value.replace('\\', '/'))
            if not req_path.is_file():
                raise ValueError(f'{mid} missing {value}')
            char_required.append(value.replace('\\', '/'))

    for fn in ('bindings.ini', 'animation_bindings.ini'):
        for target_file, value in pairs(d/fn):
            sym = value.split('|')[0].lower()
            full_sym = sym if '/' in sym else mid + '/' + sym
            local_bindings.append((full_sym, fn, target_file))

    cfg = sections(d/'world_patch.ini')
    for section in cfg.sections():
        low_sec = section.lower()
        if low_sec.startswith('scp_append.'):
            patch = cfg[section]
            if patch.get('patch_scpp'):
                file = _safe_child(d, patch['patch_scpp'].replace('\\', '/'))
                if not file.is_file():
                    raise ValueError(f'{mid}/{section} missing {patch["patch_scpp"]}')
                references = sorted({
                    k.decode() for k in re.findall(rb'@(?:dialogue|text):([a-z0-9_.-]+)\x00', file.read_bytes())
                })
                if references:
                    if patch.get('dialogue') != 'dialogue.ini':
                        raise ValueError(mid + '/' + section + ' needs dialogue.ini')
                    declared = words.read(d/'dialogue.ini', True)
                    missing = [k for k in references if k not in declared]
                    if missing:
                        raise ValueError(mid + '/' + section + ' unresolved words ' + str(missing))
                scpp_refs[section] = dict(
                    target_script=patch.get('target_script', ''),
                    patch_scpp=patch['patch_scpp'],
                    words=references,
                )
        elif low_sec.startswith('scene_patch.'):
            patch = cfg[section]
            if patch.get('append_actors_json'):
                jf = _safe_child(d, patch['append_actors_json'].replace('\\', '/'))
                if not jf.is_file():
                    raise ValueError(f'{mid}/{section} missing {patch["append_actors_json"]}')
            scene_patches.append(dict(
                section=section,
                target_scene=patch.get('target_scene', ''),
                disable_actors=patch.get('disable_actors', ''),
                append_actors_json=patch.get('append_actors_json', ''),
            ))

    for sec in sorted(cfg.sections()):
        kind = sec.split('.')[0].lower()
        if kind not in bases:
            continue
        part = cfg[sec]
        full = mid + '/' + sec.lower()
        if part.get('area_id') or part.get('event_id') or not part.get('map_name'):
            raise ValueError(full + ' needs map_name and automatic ID')
        if kind == 'map':
            local_maps[sec.lower()] = part['map_name']
            map_claims.append((part['map_name'].lower(), full))
            minimap_claims.append((part.get('minimap_name', part['map_name'] + '_minimap').lower(), full))
        elif not part.get('main_func'):
            raise ValueError(full + ' missing main_func')
        if part.get('fallback_base'):
            fallback = _safe_child(d, part['fallback_base'].replace('\\', '/'))
            if not fallback.is_file():
                raise ValueError(f'{full} missing fallback_base {part["fallback_base"]}')
            bases[kind].add(fallback)
        world_symbols.append(full)

    translation_meta = None
    if (d/'translation.ini').is_file():
        translation_meta = words.read(d/'translation.ini')
        loc = translation_meta.get('locale', '')
        if not translation_meta.get('target') or not loc:
            raise ValueError(f'{mid}/translation.ini requires target and locale')
        words.read(d/'locales'/(loc + '.ini'))

    locales_info = {}
    if (d/'dialogue.ini').is_file():
        words.read(d/'dialogue.ini', True)
        if check_word_locales:
            locales_info = words.check({mid: d}).get(mid, {})

    override_root = d / 'override'
    if override_root.is_dir():
        for f in sorted(override_root.rglob('*')):
            if f.is_file() and not f.is_symlink():
                override_files.append(f.relative_to(override_root).as_posix().lower())

    return dict(
        mod_id=mid,
        path=d,
        meta=meta,
        version=meta.get('version', ''),
        author=meta.get('author', ''),
        save_uuid=save_uuid,
        is_service=meta.get('type', meta.get('role', '')).lower() == 'service' or mid in CORE_SERVICES,
        priority=int(meta.get('priority', 0)),
        requires=requires,
        declarations=declarations,
        bindings=local_bindings,
        char_claims=char_claims,
        char_required=char_required,
        world_symbols=world_symbols,
        local_maps=local_maps,
        map_claims=map_claims,
        minimap_claims=minimap_claims,
        bases=bases,
        scpp_refs=scpp_refs,
        scene_patches=scene_patches,
        locales=locales_info,
        translation=translation_meta,
        override_files=override_files,
        has_systems=(d/'systems.ini').is_file(),
    )


def validate_package(mod_dir, *, mod_id=None, ui_font=None, msg_font=None, limits=None, samples=None, strict_text=False):
    """Standalone author-side validation for `ysx build` and `ysx pack`."""
    d = Path(mod_dir)
    if not d.is_dir():
        raise ValueError(f'package directory not found: {d}')
    mid = (mod_id or d.name).lower()
    if not re.fullmatch(r'[a-z0-9_.-]{1,64}', mid) or mid in ('.', '..'):
        raise ValueError(f'invalid mod_id {mid!r}')
    ini = d / 'mod.ini'
    if not ini.is_file():
        raise ValueError(f'missing mod.ini in {d}')
    meta = dict(pairs(ini))
    info = _validate_single_package(mid, d, meta, check_word_locales=True)

    # Validate systems.ini against local + referenced providers when present.
    wall_rules = 0
    if info['has_systems']:
        cfg = sections(d/'systems.ini')
        known_systems = {k: v for k, v in info['declarations'].items() if k.split('/', 1)[1].startswith('system.')}
        for sec in cfg.sections():
            for field in ('allow', 'deny', 'require', 'temporary_grant'):
                for sym in cfg[sec].get(field, '').split(','):
                    sym = sym.strip().lower()
                    if sym and re.fullmatch(r'[a-z0-9_.-]+/system\.wall_run', sym):
                        owner = sym.split('/', 1)[0]
                        if owner != mid and owner in info['requires']:
                            known_systems.setdefault(sym, 'flag.external|movement.vertical')
        wall_rules = validate_wall(mid, d/'systems.ini', info['local_maps'], known_systems)
        if wall_rules > 64:
            raise ValueError('too many wall rules')

    # Verify local (same-mod) bindings resolve within this package.
    for full_sym, source_file, target in info['bindings']:
        owner = full_sym.split('/', 1)[0]
        if owner == mid and full_sym not in info['declarations']:
            raise ValueError(f'unresolved local symbol {full_sym} in {source_file} ({target})')
        if owner != mid and owner not in info['requires']:
            raise ValueError(f'cross-package reference {full_sym} in {source_file} missing requires={owner}')

    # Optional FCV font metrics audit for each declared locale.
    font_audits = {}
    if bool(ui_font)!=bool(msg_font) or ((strict_text or samples is not None or limits is not None)
                                       and not (ui_font and msg_font and info['locales'])):
        raise ValueError('text audit requires both fonts and an owner catalogue')
    if ui_font and msg_font and (d/'dialogue.ini').is_file():
        fonts = dict(ui=font_metrics.advances(Path(ui_font)), message=font_metrics.advances(Path(msg_font)))
        for loc in sorted(info['locales']):
            cat = words.resolve({mid: d}, mid, loc)
            rows_out = font_metrics.inspect(cat, fonts, limits, samples)
            missing = sum(bool(r['missing']) for r in rows_out)
            overflow = sum(r['overflow'] is True for r in rows_out)
            incomplete = sum(not r['complete'] for r in rows_out)
            unbounded = sum(r['limit'] is None for r in rows_out)
            font_audits[loc] = dict(keys=len(cat), lines=len(rows_out), missing=missing, overflow=overflow,
                                    incomplete=incomplete, unbounded=unbounded)
            if missing or overflow or (strict_text and (incomplete or unbounded)):
                failed = next(r for r in rows_out if r['missing'] or r['overflow'] or
                              (strict_text and (not r['complete'] or r['limit'] is None)))
                raise ValueError(f"font audit failed for {mid}/{loc}/{failed['key']} line {failed['line']}: "
                                 f"missing={missing} overflow={overflow} incomplete={incomplete} unbounded={unbounded}")

    return dict(
        mod_id=mid,
        version=info['version'],
        author=info['author'],
        save_uuid=info['save_uuid'],
        is_service=info['is_service'],
        priority=info['priority'],
        requires=info['requires'],
        symbols=sorted(list(info['declarations']) + info['world_symbols']),
        media={k: v for k, v in sorted(info['declarations'].items()) if k.split('/', 1)[1].split('.')[0] in media.KINDS},
        maps=info['local_maps'],
        scpp=info['scpp_refs'],
        scene_patches=info['scene_patches'],
        wall_rules=wall_rules,
        character_claims=[c[0] for c in info['char_claims']],
        character_required=info['char_required'],
        locales=info['locales'],
        translation=info['translation'],
        override_count=len(info['override_files']),
        font_audits=font_audits,
    )


def retail(game, locales, bases):
    used = {key: set() for key in ('model','character','action','item','event','map',*media.KINDS)}
    names = set()
    for archive in ('asset_common_model','asset_common_model_info','script','misc'):
        with (game / (archive+'.p3a')).open('rb') as f:
            header = f.read(48)
            count, ext, stride = (u32(header,i) for i in (16,40,44))
            if (header[:7]!=b'PH3ARCV' or u32(header,12)!=1200 or u32(header,20)
                    or count>500000 or not 288<=stride<=1024 or not 16<=ext<=4096):
                raise ValueError(archive)
            f.seek(32+ext)
            for _ in range(count):
                entry = f.read(stride)
                if len(entry)!=stride:
                    raise ValueError(archive)
                stem(entry[:256].split(b'\0')[0].decode('ascii','replace').replace('\\','/').split('/')[-1],used['model'])
    dummy = None
    for d in locales:
        for fn, table in [('name','SNameTable'),('item','ItemTableData'),('status','Status')]:
            src = d/f't_{fn}.tbl'
            if not src.exists() and d!=locales[0]:
                continue
            for t, row in rows(src, table):
                if fn=='item':
                    if t.read_str(u32(row,72))=='TEST_MENU_ITEM_WITH_MES':
                        if d==locales[0]:
                            dummy=u32(row)
                    else:
                        used['item'].add(u32(row))
                elif fn=='name':
                    used['character'].add(u32(row))
                    used['model'].add(u32(row))
                    for off in (32,40):
                        if u32(row,off):
                            stem(t.read_str(u32(row,off)),used['model'])
                else:
                    used['character'].add(u32(row,8))
                    stem(t.read_str(u32(row)),used['model'])
    for kind, paths in bases.items():
        for path in sorted(paths):
            for t, row in rows(path,'EventTable' if kind=='event' else 'MapAreaTable'):
                used[kind].add(u32(row))
                if kind=='map':
                    names.add(t.read_str(u32(row,8)).lower())
    if dummy is None:
        raise ValueError('missing item template')
    return used, names, dummy


def _registry_entries(data):
    """Mirror sdk/registry.h canonical layout. Refuse partial or reordered generations."""
    groups={'content':{'item','character','action','model','bgm','sfx','icon'},
            'event':{'event'},'area':{'map'}}
    sections={k:{} for k in groups}
    current=None
    occupied=set()
    for line in data.decode('utf8').splitlines():
        if line in ('# ysx registry v1','# end'):
            continue
        if line.startswith('[') and line.endswith(']') and line[1:-1] in groups:
            current=line[1:-1]
            continue
        key,_,value=line.partition('=')
        owner,_,symbol=key.partition('/')
        kind,_,local=symbol.partition('.')
        if (not owner or not local or current is None or kind not in groups[current]
                or not re.fullmatch('[1-9][0-9]{0,9}',value) or int(value)>=0xfffffffe
                or key in sections[current] or (kind,value) in occupied):
            raise ValueError('invalid registration.ini entry '+key)
        occupied.add((kind,value))
        sections[current][key]=int(value)
    canonical='# ysx registry v1\n'
    for group,entries in sections.items():
        canonical+='['+group+']\n'
        canonical+=''.join(f'{k}={v}\n' for k,v in sorted(entries.items()))
    if data!=(canonical+'# end\n').encode():
        raise ValueError('incomplete or noncanonical registration.ini')
    return [(k,v) for entries in sections.values() for k,v in entries.items()]


def _assemble_plan(game, root, mods):
    claims, declarations, world, bindings = {}, {}, [], []
    bases={'map':set(),'event':set()}
    locales=[root/'core_mod/content_core/base'/lang for lang in ('table','table_eng','table_fre','table_spa','table_ger')]
    def claim(kind,key,owner):
        token=kind+':'+key.lower().replace('\\','/')
        if token in claims:
            raise ValueError(f'{token} claimed by {claims[token]} and {owner}')
        claims[token]=owner
    order=sorted(mods,key=lambda k:(-int(mods[k][1].get('priority',0)),k))
    stack, ready = [], set()
    def visit(key):
        if key in stack:
            raise ValueError('dependency cycle '+' -> '.join(stack+[key]))
        if key in ready:
            return
        stack.append(key)
        meta=mods[key][1]
        if tuple(map(int,meta.get('min_host_version','0.0').split('.')[:2])) > HOST_VERSION:
            raise ValueError('host too old for '+key)
        for dep in meta.get('requires','').split(','):
            dep=_canon_dep(dep)
            if not dep:
                continue
            if dep not in mods:
                raise ValueError(f'{key} requires {dep}')
            visit(dep)
        stack.pop()
        ready.add(key)
    policies = []
    for mid in order:
        visit(mid)
        d, meta=mods[mid]
        if meta.get('save_uuid'):
            claim('uuid',str(UUID(meta['save_uuid'])),mid)
        if (d/'lang.ini').exists():
            locales.extend(sorted((d/'override').glob('table*')))
        for kind, file in [('map','t_map_info.tbl'),('event','t_event.tbl')]:
            bases[kind].update((d/'override').glob('table*/'+file))
        for key,value in pairs(d/'content.ini'):
            full=mid+'/'+key
            if not re.fullmatch(r'(character|item|model|action|flag|system|bgm|sfx|icon)\.[a-z0-9_.-]+',key) or not value:
                raise ValueError(full)
            claim('symbol',full,mid)
            if key.startswith('character.') and value.startswith('@'):
                ref=value[1:].lower()
                ref=ref if '/' in ref else mid+'/'+ref
                if not ref.split('/',1)[1].startswith('model.'):
                    raise ValueError('expected model '+ref)
                bindings.append(ref)
            if key.startswith('flag.') and value!='save':
                raise ValueError('invalid flag '+full)
            if key.startswith('system.'):
                flag,sep,category=value.partition('|')
                if not sep or not flag.startswith('flag.') or not category:
                    raise ValueError('invalid system '+full)
                bindings.append(mid+'/'+flag)
            if key.startswith('item.') and (len(value.split('|'))<4 or not value.partition('|')[0].isdigit()):
                raise ValueError('invalid item '+full)
            kind = key.partition('.')[0]
            if kind in media.KINDS:
                media.validate(d, kind, value)
            declarations[full]=value
        for key,value in pairs(d/'character.ini'):
            if key in ('slot','alias'):
                claim('asset',value.split('|')[0],mid)
            if key=='required' and not (d/'override'/value).is_file():
                raise ValueError(f'{mid} missing {value}')
        for fn in ('bindings.ini','animation_bindings.ini'):
            for _,value in pairs(d/fn):
                sym=value.split('|')[0].lower()
                bindings.append(sym if '/' in sym else mid+'/'+sym)
        cfg=sections(d/'world_patch.ini')
        for section in cfg.sections():
            if not section.startswith("scp_append."):
                continue
            patch = cfg[section]
            if not patch.get("patch_scpp"):
                continue
            file = (d/patch["patch_scpp"]).resolve()
            if not file.is_relative_to(d.resolve()):
                raise ValueError("outside package "+str(file))
            references = set(re.findall(rb"@(?:dialogue|text):([a-z0-9_.-]+)\x00", file.read_bytes()))
            if references:
                if patch.get("dialogue")!="dialogue.ini":
                    raise ValueError(mid+"/"+section+" needs dialogue.ini")
                declared = words.read(d/"dialogue.ini", True)
                missing = sorted(k.decode() for k in references if k.decode() not in declared)
                if missing:
                    raise ValueError(mid+"/"+section+" unresolved words "+str(missing))
        local_maps = {}
        policies.append((mid, d/'systems.ini', local_maps))
        for sec in sorted(cfg.sections()):
            kind=sec.split('.')[0].lower()
            if kind not in bases:
                continue
            part=cfg[sec]
            full=mid+'/'+sec.lower()
            claim('symbol',full,mid)
            if part.get('area_id') or part.get('event_id') or not part.get('map_name'):
                raise ValueError(full+' needs map_name and automatic ID')
            if kind=='map':
                local_maps[sec.lower()] = part['map_name']
                claim('map',part['map_name'],full)
                claim('minimap',part.get('minimap_name',part['map_name']+'_minimap'),full)
            elif not part.get('main_func'):
                raise ValueError(full+' missing main_func')
            if part.get('fallback_base'):
                fallback=(d/part['fallback_base']).resolve()
                if not fallback.is_relative_to(d.resolve()):
                    raise ValueError('outside package '+str(fallback))
                bases[kind].add(fallback)
            world.append(full)
    catalogues=words.check({mid:mods[mid][0] for mid in order})
    if sum(validate_wall(*entry, declarations) for entry in policies) > 64:
        raise ValueError('too many wall rules')
    for key in bindings:
        if key not in declarations:
            raise ValueError('unresolved '+key)
    used, maps, dummy=retail(Path(game),locales,bases)
    for name in maps:
        if 'map:'+name in claims:
            raise ValueError('retail map '+name)
    retail_counts={k:len(v) for k,v in used.items()}
    bounds={'character':(5201,8999),'model':(9010,9999),'item':(dummy,1999),
            'action':(1,999999),'map':(250,0xfffffffd),'event':(10000,0xfffffffd)}
    bounds.update({key:(1,999999) for key in media.KINDS})
    ids={}
    def assign(key,number=None):
        kind=key.partition('/')[2].partition('.')[0]
        if kind not in bounds and kind not in ('flag','system'):
            raise ValueError('invalid registry key '+key)
        if kind in ('flag','system'):
            return
        lo,hi=bounds[kind]
        if number is None:
            number=lo
            while number in used[kind] and number<=hi:
                number+=1
        if not lo<=number<=hi or number in used[kind] or key in ids:
            raise ValueError(f'collision {key}={number}')
        ids[key]=number
        used[kind].add(number)
    unified=root/'config/registration.ini'
    if unified.exists():
        prior=_registry_entries(unified.read_bytes())
    else:
        prior=[(k,int(v)) for file in ('content_ids.ini','world_id_registry.ini')
               for k,v in pairs(root/'config'/file)]
    retail_models=used['model'].copy()
    for key,number in prior:
        # content_core retires an old custom model ID if retail now owns it.
        if key.partition('/')[2].startswith('model.') and number in retail_models:
            continue
        assign(key,number)
    rank={mid:i for i,mid in enumerate(order)}
    for full in sorted(declarations,key=lambda key:(rank[key.split('/',1)[0]],key))+world:
        kind=full.split('/')[1].split('.')[0]
        if kind in bases and not bases[kind]:
            raise ValueError('no retail table for '+full)
        if full not in ids:
            assign(full)
    assets = {}
    for full, relative in sorted(declarations.items()):
        owner, key = full.split('/',1)
        kind, _, symbol = key.partition('.')
        if kind not in media.KINDS:
            continue
        record = dict(owner=owner, kind=kind, id=ids[full], path=relative)
        if kind == 'icon' and owner+'/item.'+symbol in declarations:
            record['item'] = owner+'/item.'+symbol
        assets[full] = record
    return dict(packages=order,media=assets,catalogues=catalogues,retail=retail_counts,owners=claims,ids=ids,
                active={k:ids.get(k,'session') for k in sorted(list(declarations)+world)})


def plan(game):
    root = Path(game)/'YsX PN Mod'
    mods, duplicates = _discover_mods(root)
    if duplicates:
        raise ValueError('duplicate package ' + duplicates[0])
    return _assemble_plan(game, root, mods)


def _indexed(mid, meta):
    return mid != 'mod_manager' and meta.get('index_override', '').lower() in ('', '1', 'true', 'on')


def check(game, *, profile=None):
    """Read-only preflight with automatic failure quarantine and recalculation.

    Removes failing/conflicting packages and their required dependents,
    recomputes a deterministic plan on the surviving packages, and never writes
    to registration.ini, load_plan.json, mods.cfg, or saves/.
    """
    game_path = Path(game)
    root = game_path / 'YsX PN Mod'
    mods, duplicate_ids = _discover_mods(root, profile=profile)
    quarantined = []
    warnings = []
    infos = {}

    def _dependents_of(dropped):
        removed = set(dropped)
        changed = True
        while changed:
            changed = False
            for mid, (_, meta) in list(mods.items()):
                if mid in removed:
                    continue
                reqs = [_canon_dep(r) for r in meta.get('requires', '').split(',') if r.strip()]
                if any(r in removed for r in reqs):
                    removed.add(mid)
                    changed = True
        return sorted(removed - set(dropped))

    def quarantine(culprits, stage, reason, fix=''):
        culprits = [c for c in culprits if c in mods]
        if not culprits:
            return
        deps = _dependents_of(culprits)
        for mid in culprits + deps:
            mods.pop(mid, None)
            infos.pop(mid, None)
        for mid in culprits:
            quarantined.append(dict(
                severity='error',
                package=mid,
                stage=stage,
                reason=reason,
                excluded_dependents=deps,
                fix=fix,
            ))

    for dup in duplicate_ids:
        quarantine([dup], 'discovery', f'duplicate package directory {dup}',
                   'Remove the duplicate folder so only one package owns this mod_id.')

    # Stage 1: Per-package standalone validation.
    for mid in sorted(list(mods)):
        if mid not in mods:
            continue
        d, meta = mods[mid]
        try:
            infos[mid] = _validate_single_package(mid, d, meta, check_word_locales=False)
        except Exception as err:
            quarantine([mid], 'package', str(err),
                       f'Fix the invalid declaration or missing file in {mid}.')

    # Stage 2-4: Iterative dependency, claim, word, wall, and retail-conflict convergence.
    for _ in range(max(4, len(mods) + 2)):
        progressed = False
        order = sorted(mods, key=lambda k: (-infos[k]['priority'], k))

        # 2a. Missing dependencies & dependency cycles.
        for mid in order:
            if mid not in mods:
                continue
            missing = [dep for dep in infos[mid]['requires'] if dep not in mods]
            if missing:
                quarantine([mid], 'dependency', f'{mid} requires missing/excluded {",".join(missing)}',
                           f'Enable or repair {", ".join(missing)} before enabling {mid}.')
                progressed = True
                break
        if progressed:
            continue

        stack, done = [], set()
        cycle = None
        def find_cycle(k):
            nonlocal cycle
            if cycle is not None or k in done:
                return
            if k in stack:
                cycle = stack[stack.index(k):]
                return
            stack.append(k)
            for dep in infos[k]['requires']:
                if dep in mods:
                    find_cycle(dep)
            stack.pop()
            done.add(k)
        for mid in order:
            find_cycle(mid)
            if cycle:
                break
        if cycle:
            quarantine(cycle, 'dependency', 'dependency cycle ' + ' -> '.join(cycle + [cycle[0]]),
                       'Break the circular requires chain between these packages.')
            continue

        # 2b. Cross-package exclusive claims in priority DESC order (winner keeps claim, loser quarantined).
        claims = {}
        def try_claim(token, owner, mod_id, hint):
            if token in claims:
                quarantine([mod_id], 'conflict',
                           f'{token} claimed by {claims[token]} and {owner}',
                           hint)
                return False
            claims[token] = owner
            return True

        for mid in order:
            info = infos[mid]
            if info['save_uuid'] and not try_claim(
                    'uuid:' + info['save_uuid'].lower(), mid, mid,
                    'Generate a fresh unique save_uuid for the conflicting package.'):
                progressed = True; break
            for full in sorted(info['declarations']):
                if not try_claim('symbol:' + full, mid, mid, 'Rename the duplicate symbol.'):
                    progressed = True; break
            if progressed:
                break
            for full in info['world_symbols']:
                if not try_claim('symbol:' + full, mid, mid, 'Rename the duplicate world section.'):
                    progressed = True; break
            if progressed:
                break
            for asset, _, _ in info['char_claims']:
                if not try_claim('asset:' + asset, mid, mid,
                                 f'Disable one of the packages replacing {asset}.'):
                    progressed = True; break
            if progressed:
                break
            for mname, full in info['map_claims']:
                if not try_claim('map:' + mname, full, mid,
                                 f'Use a unique mod-prefixed map_name instead of {mname}.'):
                    progressed = True; break
            if progressed:
                break
            for mm, full in info['minimap_claims']:
                if not try_claim('minimap:' + mm, full, mid,
                                 f'Use a unique minimap_name instead of {mm}.'):
                    progressed = True; break
            if progressed:
                break
        if progressed:
            continue

        # 2c. Cross-package symbol bindings.
        all_decls = {}
        for mid in order:
            all_decls.update(infos[mid]['declarations'])
        for mid in order:
            for full_sym, src_file, target in infos[mid]['bindings']:
                if full_sym not in all_decls:
                    quarantine([mid], 'binding', f'unresolved {full_sym} in {src_file} ({target})',
                               f'Declare {full_sym} or enable its owning package.')
                    progressed = True
                    break
            if progressed:
                break
        if progressed:
            continue

        # 2d. Word catalogues and third-party translation conflicts.
        pkg_dirs = {mid: mods[mid][0] for mid in order}
        for mid in order:
            trans = infos[mid]['translation']
            if trans:
                target = trans.get('target', '').lower()
                if target not in mods or not (mods[target][0]/'dialogue.ini').is_file():
                    quarantine([mid], 'words', f'missing translation target {target}',
                               f'Enable target package {target} or disable translation {mid}.')
                    progressed = True
                    break
        if progressed:
            continue

        # Check each main package's resolved catalogues; if an external translation conflicts, quarantine the external pack.
        for mid in order:
            d = mods[mid][0]
            if not (d/'dialogue.ini').is_file():
                continue
            try:
                words.check({k: v for k, v in pkg_dirs.items()
                             if k == mid or (infos[k]['translation'] and infos[k]['translation'].get('target') == mid)})
            except ValueError as err:
                msg = str(err)
                # Prefer quarantining conflicting external translation pack over the main package.
                culprit = mid
                for ext in reversed(order):
                    if ext != mid and infos[ext]['translation'] and infos[ext]['translation'].get('target') == mid:
                        if ext in msg:
                            culprit = ext
                            break
                quarantine([culprit], 'words', msg,
                           f'Fix translation keys/controls or set prefer.<locale> in {mid}/words.ini.')
                progressed = True
                break
        if progressed:
            continue

        # 2e. Wall policies per package and global 64-rule cap.
        total_rules = 0
        for mid in order:
            d = mods[mid][0]
            if not infos[mid]['has_systems']:
                continue
            try:
                cnt = validate_wall(mid, d/'systems.ini', infos[mid]['local_maps'], all_decls)
                if total_rules + cnt > 64:
                    raise ValueError('too many wall rules (>64)')
                total_rules += cnt
            except ValueError as err:
                quarantine([mid], 'wall_policy', str(err),
                           f'Fix {mid}/systems.ini bounds, map keys, or provider declarations.')
                progressed = True
                break
        if progressed:
            continue

        # 2f. Trial-merge against vanilla retail tables/archives (twice for determinism).
        try:
            first = _assemble_plan(game_path, root, mods)
            second = _assemble_plan(game_path, root, mods)
            if first != second:
                raise ValueError('unstable load plan')
        except (ValueError,OSError,struct.error) as err:
            msg = str(err)
            culprit = None
            if msg.startswith('retail map '):
                bad_map = msg[len('retail map '):].strip().lower()
                owner = claims.get('map:' + bad_map, '')
                culprit = owner.split('/', 1)[0] if '/' in owner else owner
            elif msg.startswith('no retail table for '):
                sym = msg[len('no retail table for '):].strip()
                culprit = sym.split('/', 1)[0] if '/' in sym else None
            elif msg.startswith('collision '):
                sym = msg[len('collision '):].split('=', 1)[0].strip()
                culprit = sym.split('/', 1)[0] if '/' in sym else None
            if culprit and culprit in mods:
                quarantine([culprit], 'retail', msg,
                           f'Update {culprit} so it does not collide with vanilla data or ID limits.')
                continue
            # Unrecoverable installation-wide error (e.g. corrupt registration.ini or missing vanilla p3a).
            quarantined.append(dict(
                severity='error',
                package='<installation>',
                stage='retail',
                reason=msg,
                excluded_dependents=[],
                fix='Verify game archives, content_core base tables, and config/registration.ini.',
            ))
            return dict(
                ok=False,
                game=str(game_path),
                profile=str(profile) if profile else None,
                active_packages=sorted(mods),
                quarantined=quarantined,
                warnings=warnings,
                plan=None,
            )

        # Record non-fatal override overlap notices (index_override=1 files across active mods).
        override_owners = {}
        for mid in order:
            if not _indexed(mid, mods[mid][1]):
                continue
            for rel in infos[mid]['override_files']:
                if rel in override_owners:
                    warnings.append(dict(
                        severity='warning',
                        resource=rel,
                        winner=override_owners[rel],
                        shadowed=mid,
                        reason=f'override/{rel} provided by both {override_owners[rel]} (higher priority) and {mid}',
                    ))
                else:
                    override_owners[rel] = mid

        return dict(
            ok=len(quarantined) == 0,
            game=str(game_path),
            profile=str(profile) if profile else None,
            active_packages=first['packages'],
            quarantined=quarantined,
            warnings=warnings,
            plan=first,
        )

    raise RuntimeError('quarantine loop did not converge')


def explain(game, query, *, profile=None):
    """Explain symbol/resource ownership, assigned ID, references, and override precedence."""
    report = check(game, profile=profile)
    load_plan = report['plan'] or {}
    game_path = Path(game)
    root = game_path / 'YsX PN Mod'
    mods, _ = _discover_mods(root, profile=profile)
    q_raw = str(query).strip()
    q_low = q_raw.lower().replace('\\', '/')
    matches = []

    active_ids = load_plan.get('active', {})
    all_ids = load_plan.get('ids', {})
    media_map = load_plan.get('media', {})
    owners = load_plan.get('owners', {})

    # Collect per-package metadata for active packages so we can report exact references.
    pkg_infos = {}
    for mid in report['active_packages']:
        if mid in mods:
            pkg_infos[mid] = _validate_single_package(mid, mods[mid][0], mods[mid][1])

    def refs_for_symbol(full_sym):
        refs = []
        owner, local = full_sym.split('/', 1)
        for mid, info in pkg_infos.items():
            for sym, src_file, target in info['bindings']:
                if sym == full_sym:
                    refs.append(dict(package=mid, source=src_file, target=target))
            if info['has_systems']:
                txt = (info['path']/'systems.ini').read_text('utf-8-sig')
                if full_sym in txt.lower():
                    refs.append(dict(package=mid, source='systems.ini', target=mid))
            for sec, scpp in info['scpp_refs'].items():
                if local in scpp['words'] and mid == owner:
                    refs.append(dict(package=mid, source=scpp['patch_scpp'], target=scpp['target_script']))
        return refs

    # 1. Match declared/world symbols (exact, short suffix, or allocated numeric/cNNNN stem).
    for full_sym, assigned in sorted(active_ids.items()):
        owner, local = full_sym.split('/', 1)
        kind = local.split('.')[0]
        stem_alias = f'c{assigned}' if kind == 'model' and isinstance(assigned, int) else ''
        if (q_low == full_sym or q_low == local or (stem_alias and q_low == stem_alias)
                or (q_low.isdigit() and isinstance(assigned, int) and int(q_low) == assigned)):
            decl = pkg_infos.get(owner, {}).get('declarations', {}).get(full_sym, '')
            entry = dict(
                match_type='symbol',
                key=full_sym,
                kind=kind,
                owner=owner,
                assigned_id=assigned,
                declaration=decl,
                references=refs_for_symbol(full_sym),
            )
            if full_sym in media_map:
                entry['media_path'] = media_map[full_sym]['path']
                if 'item' in media_map[full_sym]:
                    entry['bound_item'] = media_map[full_sym]['item']
            if kind == 'map' and owner in pkg_infos:
                entry['map_name'] = pkg_infos[owner]['local_maps'].get(local, '')
            if kind == 'model' and isinstance(assigned, int):
                entry['runtime_stem'] = f'c{assigned}'
            matches.append(entry)

    # 2. Match map_name / minimap_name directly.
    for prefix in ('map:', 'minimap:'):
        tok = prefix + q_low
        if tok in owners:
            full_sym = owners[tok]
            owner = full_sym.split('/', 1)[0]
            matches.append(dict(
                match_type=prefix[:-1],
                key=q_low,
                symbol=full_sym,
                owner=owner,
                assigned_id=active_ids.get(full_sym),
                references=refs_for_symbol(full_sym),
            ))

    # 3. Match character slot/alias or VFS override paths.
    if 'asset:' + q_low in owners:
        owner = owners['asset:' + q_low]
        matches.append(dict(
            match_type='character_asset',
            key=q_low,
            owner=owner,
            claims=[c for c in pkg_infos.get(owner, {}).get('char_claims', []) if c[0] == q_low],
        ))
    override_providers = []
    base = re.sub(r'^(script|table|ui)_(eng|jp|fre|ger|spa)/', r'\1/', q_low)
    for mid, info in pkg_infos.items():
        files = info['override_files']
        exact = q_low in files
        indexed = _indexed(mid, mods[mid][1])
        if exact and indexed and load_plan:
            override_providers.append(mid)
        if exact and not indexed:
            matches.append(dict(match_type='unindexed_file', key=q_low, owner=mid))
        if (exact or base in files) and (info['path']/'lang.ini').is_file():
            matches.append(dict(match_type='language_candidate', key=q_low, owner=mid,
                                source=q_low if exact else base, route='exact' if exact else 'locale_fallback'))
    if override_providers:
        matches.append(dict(
            match_type='vfs_override',
            key=q_low,
            winner=override_providers[0],
            shadowed=override_providers[1:],
            resolved_path=str(mods[override_providers[0]][0]/'override'/q_low),
        ))

    # 4. Match dialogue/word keys (exact "<owner>/<word_key>" or bare "<word_key>").
    pkg_dirs = {mid: mods[mid][0] for mid in report['active_packages'] if mid in mods}
    for mid, info in pkg_infos.items():
        if not (info['path']/'dialogue.ini').is_file():
            continue
        source_words = words.read(info['path']/'dialogue.ini', True)
        wkey = q_low.split('/', 1)[1] if q_low.startswith(mid + '/') else q_low
        if wkey in source_words:
            translations = {}
            for loc in sorted(load_plan.get('catalogues', {}).get(mid, {})):
                translations[loc] = words.resolve(pkg_dirs, mid, loc).get(wkey)
            scpp_hits = [dict(package=mid, source=s['patch_scpp'], target=s['target_script'])
                         for s in info['scpp_refs'].values() if wkey in s['words']]
            matches.append(dict(
                match_type='word',
                key=f'{mid}/{wkey}',
                owner=mid,
                default=source_words[wkey],
                locales=translations,
                references=scpp_hits,
            ))

    # 5. Match package ID directly (active or quarantined).
    if q_low in pkg_infos:
        info = pkg_infos[q_low]
        matches.append(dict(
            match_type='package',
            key=q_low,
            status='active',
            version=info['version'],
            save_uuid=info['save_uuid'],
            priority=info['priority'],
            requires=info['requires'],
            symbols=sorted(list(info['declarations']) + info['world_symbols']),
        ))
    for q_entry in report['quarantined']:
        if q_low == q_entry['package'] or q_low in q_entry['excluded_dependents']:
            matches.append(dict(match_type='quarantined', key=q_low, detail=q_entry))

    return dict(
        query=q_raw,
        evidence=dict(scope='offline', plan_available=bool(load_plan), published_generation=None, actual_read=None),
        found=len(matches) > 0,
        matches=matches,
        quarantined_count=len(report['quarantined']),
    )


def pack_mod(mod_dir, out_zip, *, mod_id=None, ui_font=None, msg_font=None, limits=None, samples=None, strict_text=False):
    """Validate and package ONLY author declarations and assets into a clean ZIP."""
    d = Path(mod_dir)
    manifest = validate_package(d, mod_id=mod_id, ui_font=ui_font, msg_font=msg_font, limits=limits,
                                samples=samples, strict_text=strict_text)
    mid = manifest['mod_id']
    included = []
    excluded = []

    for root_str, dirnames, filenames in os.walk(d, followlinks=False):
        cur = Path(root_str)
        kept_dirs = []
        for dn in sorted(dirnames):
            sub = cur / dn
            rel_dir = sub.relative_to(d).as_posix()
            if sub.is_symlink():
                raise ValueError(f'symlink not allowed in package: {rel_dir}')
            if dn.lower() in PACK_EXCLUDED_DIRS or re.fullmatch(r'(?:save|sdmem)\d+',dn.lower()):
                excluded.append(rel_dir + '/')
                continue
            kept_dirs.append(dn)
        dirnames[:] = kept_dirs

        for fn in sorted(filenames):
            file_path = cur / fn
            rel = file_path.relative_to(d).as_posix()
            if file_path.is_symlink():
                raise ValueError(f'symlink not allowed in package: {rel}')
            low = fn.lower()
            if low in PACK_EXCLUDED_NAMES or file_path.suffix.lower() in PACK_EXCLUDED_SUFFIXES:
                excluded.append(rel)
                continue
            included.append((rel, file_path))

    out_path = Path(out_zip)
    if out_path.suffix.lower() != '.zip':
        raise ValueError('package output must be a .zip file')
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=out_path.parent, suffix='.zip.tmp', delete=False) as tmp:
        tmp_path = Path(tmp.name)
    try:
        with zipfile.ZipFile(tmp_path, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for rel, file_path in included:
                zf.write(file_path, arcname=f'{mid}/{rel}')
        tmp_path.replace(out_path)
    except Exception:
        if tmp_path.exists():
            tmp_path.unlink()
        raise

    return dict(
        mod_id=mid,
        out=str(out_path),
        included_count=len(included),
        included=[rel for rel, _ in included],
        excluded=excluded,
        manifest=manifest,
    )


def publish(game, *, expected=None):
    first=plan(game)
    second=plan(game)
    if first!=second:
        raise ValueError('unstable load plan')
    if expected is not None and first!=expected:
        raise ValueError('load plan changed after preflight')
    dest=Path(game)/'YsX PN Mod/config/load_plan.json'
    staged=None
    try:
        with tempfile.NamedTemporaryFile('w',dir=dest.parent,encoding='utf8',delete=False) as tmp:
            staged=Path(tmp.name)
            json.dump(first,tmp,ensure_ascii=False,sort_keys=True,indent=2)
            tmp.flush()
            os.fsync(tmp.fileno())
        staged.replace(dest)
    finally:
        if staged is not None:
            staged.unlink(missing_ok=True)
    return first


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('game',type=Path)
    parser.add_argument('--publish',action='store_true')
    args=parser.parse_args()
    print(json.dumps((publish if args.publish else plan)(args.game),ensure_ascii=False,sort_keys=True,indent=2))
