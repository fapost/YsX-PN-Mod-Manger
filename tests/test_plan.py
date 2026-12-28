"""Run against a local installation. All writes go to temporary copies."""
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from unittest.mock import patch

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'sdk/python'))
from ysx_content_sdk import planner
from ysx_content_sdk.mod_builder import ModPackageBuilder


def registry_tests(work):
    root=work/'YsX PN Mod'
    cfg=root/'config'
    cfg.mkdir(parents=True)
    reg=cfg/'registration.ini'
    for name,priority in [('alpha',1),('zulu',20)]:
        folder=root/'mods'/name
        folder.mkdir(parents=True)
        (folder/'mod.ini').write_text(f'name={name}\npriority={priority}\n')
        (folder/'content.ini').write_text('action.test=clip\nmodel.body=c1234\n')
    def retail(*args):
        used={k:set() for k in ('model','character','action','item','event','map','bgm','sfx','icon')}
        used['model'].add(9010)
        return used,set(),1800
    canonical=b'# ysx registry v1\n[content]\nalpha/action.test=9\nalpha/model.body=9010\n[event]\n[area]\n# end\n'
    with patch.object(planner,'retail',retail):
        for mid, flag in [('alpha', ''), ('zulu', 'index_override=0')]:
            folder = root/'mods'/mid
            with (folder/'mod.ini').open('a') as stream:
                stream.write(flag)
            (folder/'override/table').mkdir(parents=True)
            (folder/'override/table/t_text.tbl').touch()
        (root/'mods/zulu/lang.ini').write_text('name=test')
        exact = planner.explain(work, 'table/t_text.tbl')
        assert [m['winner'] for m in exact['matches'] if m['match_type']=='vfs_override'] == ['alpha']
        assert any(m.get('route')=='exact' for m in exact['matches'])
        fallback = planner.explain(work, 'table_eng/t_text.tbl')
        assert [m.get('route') for m in fallback['matches']] == ['locale_fallback']
        assert fallback['evidence']['actual_read'] is None
        assert not planner.explain(work, 'asset/metafile/table/t_text.tbl')['found']
        assert planner._indexed('alpha', {'index_override':'ON'})
        cold=planner.plan(work)
        assert cold['active']['zulu/action.test']==1 and cold['active']['alpha/action.test']==2
        reg.write_bytes(canonical)
        a=planner.plan(work)
        preflight=planner.check(work)
        assert preflight['ok'] and planner.publish(work,expected=preflight['plan'])==a
        assert a['active']['alpha/action.test']==9 and a['active']['alpha/model.body']!=9010
        (root/'mods/alpha/mod.ini').write_text('priority=50\n')
        assert planner.plan(work)['active']['alpha/action.test']==9
        (root/'mods/alpha/mod.ini').rename(root/'mods/alpha/mod.ini.off')
        removed=planner.plan(work)
        assert removed['ids']['alpha/action.test']==9 and 'alpha/action.test' not in removed['active']
        (root/'mods/alpha/mod.ini.off').rename(root/'mods/alpha/mod.ini')
        assert planner.plan(work)['active']['alpha/action.test']==9
        for bad in (canonical[:-1],canonical.replace(b'[area]\n',b''),canonical.replace(b'=9\n',b'=09\n'),
                    canonical.replace(b'alpha/action.test',b'alpha/event.test'),
                    canonical.replace(b'[event]',b'zulu/action.test=9\n[event]')):
            reg.write_bytes(bad)
            r=planner.check(work)
            assert not r['ok'] and r['plan'] is None and reg.read_bytes()==bad
        reg.unlink()
        def full(*args):
            ids,maps,dummy=retail()
            ids['model'].update(range(9010,10000))
            return ids,maps,dummy
        with patch.object(planner,'retail',full):
            exhausted=planner.check(work)
            assert not exhausted['ok'] and not exhausted['active_packages']
            assert {row['package'] for row in exhausted['quarantined']}=={'alpha','zulu'}
    print('PASS priority, reorder, removal, reserved IDs, retirement, exhaustion and damaged registry')


def exercise(game):
    with TemporaryDirectory() as tmp:
        registry_tests(Path(tmp))
    base=planner.plan(game)
    for key,record in base['media'].items():
        assert base['active'][key]==record['id']
        assert record['owner']==key.split('/')[0]
    if 'whitecat_ys9/sfx.flash' in base['active']:
        assert base['media']['whitecat_ys9/sfx.flash']['id'] != base['media']['whitecat_ys9/sfx.crush']['id']
    assert base==planner.plan(game)
    with TemporaryDirectory() as tmp:
        work=Path(tmp)
        policy = work/'systems.ini'
        example = Path(__file__).resolve().parents[1]/'sdk/examples/p21/arena/systems.ini'
        rules = example.read_text('utf-8-sig')
        def validate(text):
            policy.write_text(text, encoding='utf8')
            return planner.validate_wall('mod_test_arena', policy, {'map.mod_arena':'mp_mod_arena'},
                                         {'mod_test_arena/system.wall_run':'flag.bell|movement.vertical'})
        assert validate(rules) == 4
        assert validate('[map.mod_arena]\npolicy=allow_list') == 1
        for bad in (('movement.vertical','movement.typo'), ('map.mod_arena','map.stolen'),
                    ('23,80','23,nan'), ('23,80','-50,80'), ('inherit','allow_list'),
                    ('temporary_grant','invalid'), ('system.wall_run','system.unknown')):
            try:
                validate(rules.replace(*bad))
            except ValueError:
                continue
            raise AssertionError(bad)
        print('PASS map and zone preflight')
        dest=work/'YsX PN Mod'
        (dest/'config').mkdir(parents=True)
        for i in range(2):
            pkg=ModPackageBuilder(work,'test','演示','SDK',version='0.2.0',author='demo')
            scene=pkg.declare_map('training','训练场')
            assert pkg.declare_event('intro','入场',scene,'EV_ENTER')=='test/event.intro'
            assert pkg.declare_action('run','dash')=='test/action.run'
            pkg.write_metadata()
            if i==0:
                uid=pkg.save_uuid
            assert uid==pkg.save_uuid
        assert len(planner.sections(pkg.mod_dir/'world_patch.ini'))==3
        assert list(planner.pairs(pkg.mod_dir/'content.ini'))==[('action.run','dash')]
        root=game/'YsX PN Mod'
        original=planner.pairs
        def fixtures(path):
            if path.parent==root/'config' and path.name in ('world_id_registry.ini','content_ids.ini','registration.ini'):
                return []
            return original(path)
        with patch.object(planner,'pairs',fixtures),patch.object(planner,'_registry_entries',return_value=[]):
            cold=planner.plan(game)
        if 'whitecat_ys9/model.whitecat' in base['active']:
            assert cold['active']['whitecat_ys9/model.whitecat']!=9010
        # Historical IDs are pinned. A new registry only needs deterministic priority allocation.
        with patch.object(planner,'pairs',fixtures),patch.object(planner,'_registry_entries',return_value=[]):
            assert cold==planner.plan(game)
        print('PASS stable cold allocation and persisted allocation')
        def duplicate(path):
            if path.name=='content.ini' and path.parent.name=='mod_test_arena':
                return list(original(path))+[('item.bell','duplicate')]
            return original(path)
        with patch.object(planner,'pairs',duplicate):
            try:
                planner.plan(game)
            except ValueError as err:
                assert 'item.bell' in str(err)
            else:
                raise AssertionError('accepted duplicate')
        def cycle(path):
            if path.name=='mod.ini' and path.parent.name=='content_core':
                return list(original(path))+[('requires','content_core')]
            return original(path)
        with patch.object(planner,'pairs',cycle):
            try:
                planner.plan(game)
            except ValueError as err:
                assert 'cycle' in str(err)
            else:
                raise AssertionError('accepted dependency cycle')
        with patch.object(planner,'plan',return_value=base):
            planner.publish(work)
        report=dest/'config/load_plan.json'
        before=report.read_bytes()
        with patch.object(planner,'plan',side_effect=[base,{}]):
            try:
                planner.publish(work)
            except ValueError:
                pass
            else:
                raise AssertionError('unstable plan published')
        old_files=set(report.parent.iterdir())
        with patch.object(planner,'plan',return_value=base):
            for expected in ({},base):
                with patch.object(Path,'replace',side_effect=PermissionError('busy')):
                    try:
                        planner.publish(work,expected=expected)
                    except (PermissionError,ValueError) as err:
                        assert isinstance(err,PermissionError)==(expected==base)
                    else:
                        raise AssertionError('stale or blocked publication')
                assert before==report.read_bytes() and set(report.parent.iterdir())==old_files
        assert before==report.read_bytes()
        assert planner.plan(game)==base
        print('PASS stable plan, conflict, rollback, symbols and UUID')


if __name__=='__main__':
    exercise(Path(sys.argv[1]))
