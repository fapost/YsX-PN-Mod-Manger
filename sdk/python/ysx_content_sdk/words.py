"""Word catalogues. The input package map must already exclude disabled mods."""
from pathlib import Path
import re

TOKEN = re.compile(r'[a-z0-9_.-]{1,128}')
CONTROL = re.compile(r'\{[^}]*\}|[#%][0-9.]*[a-zA-Z]|\n')


def read(path, source=False):
    raw = Path(path).read_bytes()
    if not raw or len(raw)>4194304 or b'\0' in raw:
        raise ValueError(f'invalid catalogue {path}')
    result = {}
    header = False
    for n,line in enumerate(raw.decode('utf-8-sig').splitlines(),1):
        line=line.strip()
        if not line or line.startswith(('#',';')):
            continue
        if source and not header and line=='[default]':
            header=True
            continue
        key,_,value=line.partition('=')
        key=key.strip()
        value=value.strip().replace(r'\n','\n')
        if (not TOKEN.fullmatch(key) or key in ('.','..') or not value
                or len(value.encode())>4096 or key in result):
            raise ValueError(f'{path}:{n} invalid or duplicate {key}')
        result[key]=value
    if not result:
        raise ValueError(f'{path} empty')
    return result


def resolve(packages, target, locale):
    if not TOKEN.fullmatch(locale) or locale in ('.','..'):
        raise ValueError('invalid locale')
    root=packages[target]
    source=read(root/'dialogue.ini',True)
    options=read(root/'words.ini') if (root/'words.ini').is_file() else {}
    selected=options.get('prefer.'+locale)
    default=options.get('default')
    result=dict(source)
    def apply(data, owner):
        for k,v in data.items():
            if k not in source or CONTROL.findall(v)!=CONTROL.findall(source[k]):
                raise ValueError(f'{owner}: invalid translation {target}/{k}')
            result[k]=v
    if default:
        if not TOKEN.fullmatch(default) or default in ('.','..'):
            raise ValueError('invalid default locale')
        apply(read(root/'locales'/(default+'.ini')),target)
    local=root/'locales'/(locale+'.ini')
    if local.is_file():
        apply(read(local),target)
    authors={}
    for owner,folder in sorted(packages.items()):
        manifest=folder/'translation.ini'
        if not manifest.is_file():
            continue
        meta=read(manifest)
        if meta.get('target')!=target or meta.get('locale')!=locale or selected and selected!=owner:
            continue
        words=read(folder/'locales'/(locale+'.ini'))
        for k,v in words.items():
            if k in authors and result[k]!=v:
                raise ValueError(f'{target}/{k} conflict {authors[k]} / {owner}')
            authors[k]=owner
        apply(words,owner)
    if selected and not authors:
        raise ValueError('missing selected translation '+selected)
    return result


def check(packages):
    locales={}
    for owner,path in packages.items():
        if (path/'dialogue.ini').is_file():
            opts=read(path/'words.ini') if (path/'words.ini').is_file() else {}
            keys={p.stem for p in (path/'locales').glob('*.ini')}
            keys.update(k[7:] for k in opts if k.startswith('prefer.'))
            keys.update(v for k,v in opts.items() if k.startswith('language.'))
            locales.setdefault(owner,set()).update(keys or {'default'})
        if (path/'translation.ini').is_file():
            meta=read(path/'translation.ini')
            target=meta.get('target')
            if target not in packages or not (packages[target]/'dialogue.ini').is_file():
                raise ValueError('missing translation target '+owner)
            locales.setdefault(target,set()).add(meta.get('locale',''))
    return {owner:{locale:len(resolve(packages,owner,locale)) for locale in sorted(keys)}
            for owner,keys in sorted(locales.items())}
