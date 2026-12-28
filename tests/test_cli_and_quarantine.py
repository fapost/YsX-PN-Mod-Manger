"""Tests for P1.3 failure quarantine recalculation and the unified `ysx` SDK CLI."""
import json
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / 'sdk/python'))
from ysx_content_sdk import planner
from ysx_content_sdk.mod_builder import ModPackageBuilder


def run_cli(*args):
    return subprocess.run(
        [sys.executable, str(REPO / 'scripts/ysx.py'), *map(str, args)],
        capture_output=True, text=True, encoding='utf-8', errors='replace',
    )


def exercise(game):
    sys.path.insert(0, str(REPO / "scripts"))
    from verify import core_initializations, latest_session, service_records
    core = "[MODMGR] [CORE_INIT]\n"
    service = "[MODMGR] [CORE_SERVICE] ysx.world owner=world_core version=2\n"
    assert service_records(core+service+core)==[]
    assert service_records(core+service*2)==[("ysx.world","world_core","2")]*2
    start = "[MODMGR] [CORE_INIT]\n"
    early = "[PLUGIN] [EARLY_INIT_OK] lang_core\\plugin.dll initialized\n"
    normal = "[PLUGIN] [INIT_OK] system_core\\plugin.dll initialized\n"
    assert core_initializations(start + normal + start + early) == {"lang_core": 1}
    assert core_initializations(start + normal*2)["system_core"] == 2
    assert not core_initializations(normal)
    assert "SUCCESS" not in latest_session("[BOOT_BEGIN] SUCCESS\n[BOOT_BEGIN] pending", "[BOOT_BEGIN]")
    game = Path(game)
    root = game / 'YsX PN Mod'
    reg_before = (root / 'config/registration.ini').read_bytes()
    plan_before = (root / 'config/load_plan.json').read_bytes()

    # 1. Read-only `ysx check` on live installation must pass with 0 quarantined and 0 writes.
    res = run_cli('check', '--game', game, '--strict')
    assert res.returncode == 0, res.stdout + res.stderr
    report = json.loads(res.stdout)
    assert report['ok'] is True and not report['quarantined']
    assert 'whitecat_ys9' in report['active_packages']
    assert 'mod_test_arena' in report['active_packages']
    assert (root / 'config/registration.ini').read_bytes() == reg_before
    assert (root / 'config/load_plan.json').read_bytes() == plan_before

    # 2. Profile override: disable whitecat_ys9 -> mod_test_arena must be quarantined as a dependent,
    #    while unrelated healthy packages (dana_karja, zh_cn, exp_hud, etc.) survive cleanly!
    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        prof = tmp / 'no_wc.json'
        prof.write_text('{"mods":{"whitecat_ys9":"off","dana_karja":"yes"}}')
        toggles=planner._load_profile(prof)
        ini=tmp/'toggle.ini'
        ini.write_text('whitecat_ys9=off\ndana_karja=yes')
        assert toggles==planner._load_profile(ini)==planner._load_profile({'whitecat_ys9':False,'dana_karja':True})
        prof.write_text('{"whitecat_ys9":"typo"}')
        invalid=run_cli('check','--game',game,'--profile',prof)
        assert invalid.returncode==1 and not json.loads(invalid.stdout)['ok']
        prof.write_text(json.dumps({'whitecat_ys9': False, 'dana_karja': True}), encoding='utf-8')
        res = run_cli('check', '--game', game, '--profile', prof)
        assert res.returncode == 0, res.stdout + res.stderr
        rep = json.loads(res.stdout)
        assert rep['ok'] is False
        assert 'whitecat_ys9' not in rep['active_packages']
        assert 'mod_test_arena' not in rep['active_packages']
        assert 'dana_karja' in rep['active_packages']
        assert any(q['package'] == 'mod_test_arena' and q['stage'] == 'dependency' for q in rep['quarantined'])
        assert rep['plan'] is not None

        # Strict mode returns exit code 1 when quarantine occurred.
        res_strict = run_cli('check', '--game', game, '--profile', prof, '--strict')
        assert res_strict.returncode == 1

    # 3. Failure quarantine cascade: corrupt whitecat_ys9 content.ini in memory ->
    #    both whitecat_ys9 AND dependent mod_test_arena are excluded, healthy mods survive and plan deterministically.
    orig_pairs = planner.pairs
    def broken_wc(path):
        if path.name == 'content.ini' and path.parent.name == 'whitecat_ys9':
            return list(orig_pairs(path)) + [('badkind.broken', 'oops')]
        return orig_pairs(path)
    with patch.object(planner, 'pairs', broken_wc):
        qrep = planner.check(game, profile={'dana_karja': True})
        assert qrep['ok'] is False
        assert 'whitecat_ys9' not in qrep['active_packages']
        assert 'mod_test_arena' not in qrep['active_packages']
        assert 'dana_karja' in qrep['active_packages']
        wc_q = [q for q in qrep['quarantined'] if q['package'] == 'whitecat_ys9']
        assert len(wc_q) == 1 and 'mod_test_arena' in wc_q[0]['excluded_dependents']
        assert qrep['plan'] is not None

    # 4. Cross-package asset claim conflict: two mods claim the same Karja model ->
    #    higher-priority winner keeps the slot, lower-priority loser is quarantined.
    def dup_asset(path):
        if path.name == 'character.ini' and path.parent.name == 'whitecat_ys9':
            return list(orig_pairs(path)) + [('slot', 'asset/common/model/c0010.mdl')]
        return orig_pairs(path)
    with patch.object(planner, 'pairs', dup_asset):
        crep = planner.check(game, profile={'dana_karja': True})
        assert crep['ok'] is False
        assert 'dana_karja' in crep['active_packages']
        assert 'whitecat_ys9' not in crep['active_packages']
        assert 'mod_test_arena' not in crep['active_packages']
        assert any(q['package'] == 'whitecat_ys9' and q['stage'] == 'conflict' for q in crep['quarantined'])

    # 5. `ysx explain` resolves symbols, model stems, maps, word keys, character assets, and packages.
    with tempfile.TemporaryDirectory() as directory:
        profile = Path(directory)/'with_dana.json'
        profile.write_text('{"dana_karja":true}')
        for key, expected_type in [
            ('mod_test_arena/item.bell', 'symbol'),
            ('c9011', 'symbol'),
            ('mp_mod_arena', 'map'),
            ('door.title', 'word'),
            ('asset/common/model/c0010.mdl', 'character_asset'),
            ('whitecat_ys9', 'package'),
        ]:
            er = run_cli('explain', key, '--game', game, '--profile', profile)
            assert er.returncode == 0, f'explain failed for {key}: {er.stdout} {er.stderr}'
            payload = json.loads(er.stdout)
            assert payload['found'] is True
            assert any(m['match_type'] == expected_type for m in payload['matches']), f'{key}: {payload}'

    miss = run_cli('explain', 'nonexistent_symbol_xyz', '--game', game)
    assert miss.returncode == 1

    # 6. `ysx build` + `ysx pack`: validate real mod_test_arena with FCV fonts, and test clean ZIP exclusion.
    ui_font = root / 'mods/zh_cn/font/font_chs.fnt'
    msg_font = root / 'mods/zh_cn/font/font_mes_chs.fnt'
    br = run_cli('build', root / 'mods/mod_test_arena', '--ui-font', ui_font, '--msg-font', msg_font)
    assert br.returncode == 0, br.stdout + br.stderr
    bdata = json.loads(br.stdout)
    assert bdata['ok'] is True
    assert bdata['manifest']['font_audits']['zh_cn']['missing'] == 0
    assert bdata['manifest']['font_audits']['en']['missing'] == 0

    with tempfile.TemporaryDirectory() as tmp:
        tmp = Path(tmp)
        dynamic = ModPackageBuilder(tmp, 'sample_text', '动态', 'SDK text')
        dynamic.write_metadata(enable_in_cfg=False)
        (dynamic.mod_dir/'dialogue.ini').write_text('[default]\ntalk=A{actor}\n',encoding='utf8')
        limits, samples = tmp/'limits.json',tmp/'samples.json'
        limits.write_text('{"message":1000}')
        samples.write_text('{"talk":["Bob"]}')
        opts=['--ui-font',ui_font,'--msg-font',msg_font,'--limits',limits,'--strict-text']
        assert run_cli('build',dynamic.mod_dir,*opts).returncode==1
        ok=run_cli('build',dynamic.mod_dir,*opts,'--samples',samples)
        assert ok.returncode==0,ok.stdout+ok.stderr
        assert json.loads(ok.stdout)['manifest']['font_audits']['default']['incomplete']==0
        limits.write_text('{"message":1}')
        failed=run_cli('pack',dynamic.mod_dir,*opts,'--samples',samples,'--out',tmp/'overflow.zip')
        assert failed.returncode==1 and 'talk line 1' in failed.stdout and not (tmp/'overflow.zip').exists()
        # Build a synthetic author package containing dirty local artifacts that `ysx pack` MUST strip.
        pkg = ModPackageBuilder(tmp, 'sample_pkg', '样例', 'SDK test', version='1.0.0', author='sdk')
        scene = pkg.declare_map('hall', '大厅')
        pkg.declare_event('intro', '入场', scene, 'EV_HALL_INTRO')
        pkg.declare_action('wave', 'wave')
        pkg.write_metadata(enable_in_cfg=False)
        mod_dir = pkg.mod_dir
        (mod_dir / 'silver_bell.earned').write_bytes(b'')
        (mod_dir / 'registration.ini').write_text('# junk\n', encoding='utf-8')
        (mod_dir / 'plugin.pdb').write_bytes(b'pdb')
        (mod_dir / 'cache').mkdir()
        (mod_dir / 'cache/temp.bin').write_bytes(b'x')
        (mod_dir / 'logs').mkdir()
        (mod_dir / 'logs/dev.log').write_text('log', encoding='utf-8')
        (mod_dir / 'saves').mkdir()
        (mod_dir / 'saves/slot.modsave').write_text('save', encoding='utf-8')
        (mod_dir / '__pycache__').mkdir()
        (mod_dir / '__pycache__/x.pyc').write_bytes(b'pyc')

        for folder in ('save013','sdmem000','backup'):
            (mod_dir/folder).mkdir()
            (mod_dir/folder/'slot.bin').write_bytes(b'local')
        for name in ('user.dat','detail.json','old.zip'):
            (mod_dir/name).write_bytes(b'local')
        out_zip = tmp / 'dist/sample_pkg.zip'
        pr = run_cli('pack', mod_dir, '--out', out_zip)
        assert pr.returncode == 0, pr.stdout + pr.stderr
        pdata = json.loads(pr.stdout)
        assert pdata['ok'] is True and out_zip.is_file()
        with zipfile.ZipFile(out_zip) as zf:
            names = set(zf.namelist())
        assert 'sample_pkg/mod.ini' in names
        assert 'sample_pkg/world_patch.ini' in names
        assert 'sample_pkg/content.ini' in names
        for forbidden in ('slot.bin','user.dat','detail.json','old.zip','earned', 'registration.ini', '.pdb', 'cache/', 'logs/', 'saves/', '__pycache__', '.modsave'):
            assert not any(forbidden in n for n in names), f'leaked {forbidden} into {names}'

        # Verify legacy core_* aliases in requires= resolve cleanly in planner.check().
        def with_legacy_alias(path):
            if path.name == 'mod.ini' and path.parent.name == 'dana_karja':
                return [(k, v) for k, v in orig_pairs(path) if k != 'requires'] + [
                    ('requires', 'core_content,core_world,core_lang,core_system,core_character,core_ui')
                ]
            return orig_pairs(path)
        with patch.object(planner, 'pairs', with_legacy_alias):
            alias_rep = planner.check(game, profile={'dana_karja': True})
            assert alias_rep['ok'] and 'dana_karja' in alias_rep['active_packages'], alias_rep

        # Manual event_id must be rejected by both `ysx build` and `ysx pack`.
        wp = mod_dir / 'world_patch.ini'
        wp.write_text(wp.read_text('utf-8') + '\nevent_id=10099\n', encoding='utf-8')
        assert run_cli('build', mod_dir).returncode == 1
        assert run_cli('pack', mod_dir, '--out', tmp / 'bad.zip').returncode == 1

    # Confirm zero mutations to game directory.
    assert (root / 'config/registration.ini').read_bytes() == reg_before
    assert (root / 'config/load_plan.json').read_bytes() == plan_before
    print('PASS P1.3 failure quarantine, cascade exclusion, profile check, explain, build, clean pack')


if __name__ == '__main__':
    exercise(Path(sys.argv[1]))
