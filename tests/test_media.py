"""SDK and P2 package regression. Optional argument is a fresh publication fixture."""
import base64
from pathlib import Path
import sys
import tempfile
import wave

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'sdk/python'))
from ysx_content_sdk import planner
from ysx_content_sdk.mod_builder import ModPackageBuilder

# One transparent test pixel, no game assets.
pixel = base64.b64decode('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=')


def sample(folder):
    folder.mkdir(exist_ok=True,parents=True)
    (folder/'bell.png').write_bytes(pixel)
    with wave.open(str(folder/'tone.wav'),'wb') as f:
        f.setparams((1,2,48000,0,'NONE',''))
        f.writeframes(bytes(256))


def exercise(work):
    pkg=ModPackageBuilder(work,'test','test','demo')
    sample(pkg.mod_dir/'media')
    for i in range(2):
        for kind,name,file in [('bgm','demo','tone.wav'),('sfx','flash','tone.wav'),('icon','bell','bell.png')]:
            assert pkg.declare_media(kind,name,'media/'+file)=='test/'+kind+'.'+name
    content=pkg.mod_dir/'content.ini'
    assert len(list(planner.pairs(content)))==3
    original=content.read_bytes()
    (pkg.mod_dir/'media/bad.png').write_bytes(bytes(64))
    for kind,path in [('icon','media/tone.wav'),('sfx','media/bell.png'),('icon','media/bad.png'),
                      ('icon','media/../media/bell.png'),('bgm','C:/tone.wav'),('video','media/tone.wav'),
                      ('icon','media/gone.png')]:
        try:
            pkg.declare_media(kind,'bad',path)
        except (ValueError,OSError):
            continue
        raise AssertionError(path)
    assert original==content.read_bytes()
    grant='mod_test_arena/system.wall_run'
    for i in range(2):
        for mode in ('inherit','puzzle','training'):
            pkg.declare_map(mode,mode)
            pkg.declare_wall_policy(mode,mode,grant)
        pkg.declare_wall_policy('inherit','training',grant,zone='field',bounds=(-10,-1,0,10,2,8))
    path=pkg.mod_dir/'systems.ini'
    original=path.read_bytes()
    assert len(planner.sections(path).sections())==4
    try:
        pkg.declare_wall_policy('inherit','training',grant,zone='field',bounds=(1,2,3,1,2,3))
    except ValueError:
        pass
    else:
        raise AssertionError('empty zone accepted')
    assert path.read_bytes()==original
    print('PASS media, map presets, zone, repeat build, rejection before writes')


def inject(folder):
    assert (folder/'fixture.only').exists() and not (folder/'ysx_pn.exe').exists()
    arena=folder/'YsX PN Mod/mods/mod_test_arena'
    sample(arena/'media')
    with (arena/'content.ini').open('a',encoding='utf8') as f:
        f.write('\nbgm.demo=media/tone.wav\nicon.bell=media/bell.png\n')
    (folder/'media.only').touch()


if __name__=='__main__':
    with tempfile.TemporaryDirectory() as tmp:
        exercise(Path(tmp))
    if len(sys.argv)>1:
        inject(Path(sys.argv[1]))
