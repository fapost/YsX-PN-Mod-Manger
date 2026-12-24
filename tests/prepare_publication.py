"""Current arena fixture: python prepare_publication.py GAME NEW_DIR [--migrate]."""
from pathlib import Path
import shutil,struct,sys
g=Path(sys.argv[1]);d=Path(sys.argv[2])
if d.exists():raise ValueError('use a fresh scratch directory')
d.mkdir(parents=True)
(d/'fixture.only').touch()
src=g/'YsX PN Mod'
dest=d/'YsX PN Mod'
(dest/'config').mkdir(parents=True)
for archive in ['asset_common_model','asset_common_model_info','script','misc']:
 path=archive+'.p3a'
 with (g/path).open('rb') as f:
  data=f.read(48)
  n=struct.unpack_from('<I',data,16)[0]
  ext,stride=struct.unpack_from('<II',data,40)
  (d/path).write_bytes(data+f.read(32+ext+stride*n-48))
for rel in ['core_mod/content_core/base','mods/mod_test_arena/patches','mods/whitecat_ys9/patches']:
 if (src/rel).is_dir():shutil.copytree(src/rel,dest/rel)
for mid in ('whitecat_ys9','mod_test_arena','zh_cn'):
 p=src/'mods'/mid
 if (p/'locales').is_dir():shutil.copytree(p/'locales',dest/f'mods/{mid}/locales')
 for f in list(p.glob('*.ini'))+list((p/'override/script/ani').glob('*.dat'))+list((p/'override/script_eng/ani').glob('*.dat'))+list((p/'override/table').glob('*.tbl'))+list((p/'override/script/scena').glob('mp_s0001.dat')):
  to=dest/f.relative_to(src)
  to.parent.mkdir(exist_ok=True,parents=True)
  shutil.copy2(f,to)

for f in (src/'mods/whitecat_ys9/feedback').glob('*.wav'):
 to=dest/f.relative_to(src)
 to.parent.mkdir(exist_ok=True,parents=True)
 shutil.copy2(f,to)

if '--migrate' in sys.argv:
 for name in ('content_ids.ini','world_id_registry.ini'):
  shutil.copy2(src/'config'/name,dest/'config'/name)
