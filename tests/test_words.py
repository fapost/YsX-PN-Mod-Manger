from pathlib import Path
from tempfile import TemporaryDirectory
import shutil,sys
sdk=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(sdk/'sdk/python'),str(sdk/'scripts')]
from ysx_content_sdk import words
from combat_report import report

def exercise(game,root):
    main=root/'mod_test_arena'
    extra=root/'arena_en_extra'
    other=root/'other'
    for dest in (main,extra):
        shutil.copytree(sdk/'sdk/examples/l1'/dest.name,dest)
    if game is not None:
        shutil.copy2(game/'YsX PN Mod/mods/mod_test_arena/dialogue.ini',main)
    packages={main.name:main,extra.name:extra}
    assert words.check(packages)[main.name]['en']==32
    zh=words.resolve(packages,main.name,'zh_cn')
    en=words.resolve(packages,main.name,'en')
    for locale in ('ru_ru','zh_tw','ko_kr'):
        assert zh==words.resolve(packages,main.name,locale)
    assert words.resolve({main.name:main},main.name,'en')['challenge.yes']!=en['challenge.yes']
    assert words.resolve(packages,main.name,'en')==en
    assert en['challenge.yes']=='Count me in!' and en['door.cancel']=='Not now'
    shutil.copytree(extra,other)
    packages['other']=other
    assert words.resolve(dict(reversed(list(packages.items()))),main.name,'en')==en
    (other/'locales/en.ini').write_text('door.title=Different',encoding='utf8')
    try:
        words.check(packages)
    except ValueError as e:
        assert 'conflict' in str(e)
    else:
        raise AssertionError()
    with (main/'words.ini').open('a') as f:
        f.write('\nprefer.en=arena_en_extra\n')
    assert words.resolve(packages,main.name,'en')==en
    (extra/'locales/en.ini').write_text('door.prompt=Invalid {bad}',encoding='utf8')
    try:
        words.check(packages)
    except ValueError as e:
        assert 'door.prompt' in str(e)
    else:
        raise AssertionError()
    log='[WC_FLASH] [P3] epoch=1 tick=2 cast=1 arm=1 owner=1 hero=1 event='
    assert report([])['status']=='no_contacts'
    assert report([log+'arm',log+'contact live=3 shadow=3'])['status']=='captured'
    assert report([log+'arm',log+'contact live=4 shadow=3'])['differences'][0]['line']==2
    assert report([log+'contact live=3 shadow=3'])['status']=='review'
    print('PASS partial words, language isolation, conflicts, controls and observer report')

if __name__=='__main__':
    with TemporaryDirectory() as temp:
        exercise(Path(sys.argv[1]),Path(temp))
