"""Unified Ys X PN MOD SDK CLI: build, check, explain, test, pack."""
import argparse
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

from . import planner


def _repo_root():
    return Path(__file__).resolve().parents[3]


def _dump(payload):
    print(json.dumps(payload, ensure_ascii=False, indent=2, sort_keys=True))


def cmd_build(args):
    try:
        limits = json.loads(args.limits.read_text('utf-8-sig')) if args.limits else None
        samples = json.loads(args.samples.read_text('utf-8-sig')) if args.samples else None
        if args.samples and not isinstance(samples,dict):
            raise ValueError('expected a samples mapping')
        manifest = planner.validate_package(
            args.mod_dir,
            mod_id=args.mod_id,
            ui_font=args.ui_font,
            msg_font=args.msg_font,
            limits=limits, samples=samples, strict_text=args.strict_text,
        )
    except (OSError, ValueError) as err:
        _dump(dict(ok=False, mod_dir=str(args.mod_dir), error=str(err)))
        return 1
    out = dict(ok=True, manifest=manifest)
    if args.out_manifest:
        args.out_manifest.parent.mkdir(parents=True, exist_ok=True)
        args.out_manifest.write_text(json.dumps(manifest, ensure_ascii=False, indent=2, sort_keys=True), 'utf-8')
    _dump(out)
    return 0


def cmd_check(args):
    if args.publish and args.profile:
        _dump(dict(ok=False, error='--publish cannot be combined with --profile'))
        return 1
    try:
        report = planner.check(args.game, profile=args.profile)
    except (ValueError,OSError) as err:
        _dump(dict(ok=False,published=False,error=str(err)))
        return 1
    if args.publish:
        if not report['ok']:
            _dump(report)
            return 1
        try:
            planner.publish(args.game, expected=report['plan'])
        except (ValueError, OSError) as err:
            _dump(dict(ok=False, published=False, error=str(err)))
            return 1
        report['published'] = True
    _dump(report)
    if args.strict and not report['ok']:
        return 1
    return 0 if report['plan'] is not None else 1


def cmd_inspect_shop(args):
    from .tbl import inspect_shop

    try:
        _dump(inspect_shop(args.table, args.items))
    except (ValueError, OSError) as err:
        _dump(dict(ok=False, error=str(err)))
        return 1
    return 0


def cmd_explain(args):
    try:
        result = planner.explain(args.game, args.key, profile=args.profile)
    except (ValueError,OSError) as err:
        _dump(dict(ok=False,error=str(err)))
        return 1
    _dump(result)
    return 0 if result['found'] else 1


def cmd_pack(args):
    try:
        limits = json.loads(args.limits.read_text('utf-8-sig')) if args.limits else None
        samples = json.loads(args.samples.read_text('utf-8-sig')) if args.samples else None
        if args.samples and not isinstance(samples,dict):
            raise ValueError('expected a samples mapping')
        result = planner.pack_mod(
            args.mod_dir,
            args.out,
            mod_id=args.mod_id,
            ui_font=args.ui_font,
            msg_font=args.msg_font,
            limits=limits, samples=samples, strict_text=args.strict_text,
        )
    except (OSError, ValueError) as err:
        _dump(dict(ok=False, mod_dir=str(args.mod_dir), error=str(err)))
        return 1
    result['ok'] = True
    _dump(result)
    return 0


def _find_vcvars():
    vswhere = Path(r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe')
    if vswhere.is_file():
        res = subprocess.run(
            [str(vswhere), '-latest', '-property', 'installationPath'],
            capture_output=True, text=True, check=False,
        )
        root = res.stdout.strip()
        if root:
            cand = Path(root) / 'VC/Auxiliary/Build/vcvars64.bat'
            if cand.is_file():
                return cand
    for year in ('18', '2022', '2019'):
        for ed in ('Community', 'Professional', 'Enterprise', 'BuildTools'):
            cand = Path(rf'C:\Program Files\Microsoft Visual Studio\{year}\{ed}\VC\Auxiliary\Build\vcvars64.bat')
            if cand.is_file():
                return cand
    return None


def cmd_test(args):
    repo = _repo_root()
    tests_dir = repo / 'tests'
    game = str(args.game)
    py = sys.executable

    if args.blue_source and not args.with_cpp:
        _dump(dict(ok=False,error='--blue-source requires --with-cpp'))
        return 1
    python_suites = [
        ('test_plan', [py, str(tests_dir / 'test_plan.py'), game]),
        ('test_words', [py, str(tests_dir / 'test_words.py'), game]),
        ('test_shop', [py, str(tests_dir / 'test_shop.py')]),
        ('test_media', [py, str(tests_dir / 'test_media.py')]),
        ('test_motion', [py, str(tests_dir / 'test_motion.py'), game]),
        ('test_offline_assets', [py, str(tests_dir / 'test_offline_assets.py'), game]),
        ('test_combat_report', [py, str(tests_dir / 'test_combat_report.py')]),
    ]
    if args.wall_sources:
        python_suites.append(('verify_wall_sources',[py,str(tests_dir/'verify_wall_sources.py'),str(args.wall_sources)]))
    cli_test = tests_dir / 'test_cli_and_quarantine.py'
    if cli_test.is_file() and not args.skip_cli_test:
        python_suites.append(('test_cli_and_quarantine', [py, str(cli_test), game]))

    results = []
    failed = False
    for name, cmd in python_suites:
        proc = subprocess.run(cmd, capture_output=True, text=True, encoding='utf-8', errors='replace')
        ok = proc.returncode == 0
        if not ok:
            failed = True
        results.append(dict(
            name=name,
            ok=ok,
            returncode=proc.returncode,
            stdout=proc.stdout.strip().splitlines()[-5:],
            stderr=proc.stderr.strip().splitlines()[-5:],
        ))

    if args.with_cpp:
        vcvars = _find_vcvars()
        if not vcvars:
            failed = True
            results.append(dict(name='cpp_toolchain', ok=False, error='vcvars64.bat not found'))
        else:
            tmp_dir = Path(tempfile.mkdtemp(prefix='ysx-test-'))
            try:
                # 1. C++ unit & state tests (run_state_tests.cmd) via a temp .cmd to avoid cmd.exe quote escaping.
                state_bat = tmp_dir / 'run_state.cmd'
                state_bat.write_text(
                    f'@echo off\r\ncall "{vcvars}" >nul || exit /b 1\r\ncall "{tests_dir / "run_state_tests.cmd"}"\r\n',
                    encoding='utf-8',
                )
                proc = subprocess.run(
                    ['cmd.exe', '/c', str(state_bat)],
                    capture_output=True, text=True, encoding='utf-8', errors='replace',
                )
                ok = proc.returncode == 0
                if not ok:
                    failed = True
                results.append(dict(
                    name='run_state_tests',
                    ok=ok,
                    returncode=proc.returncode,
                    stdout=proc.stdout.strip().splitlines()[-10:],
                    stderr=proc.stderr.strip().splitlines()[-10:],
                ))

                # 2. Isolated DLL publication + word_test + wall_vm + reward_media_test
                fixture = tmp_dir / 'fixture'
                prep = subprocess.run(
                    [py, str(tests_dir / 'prepare_publication.py'), game, str(fixture), '--migrate'],
                    capture_output=True, text=True, encoding='utf-8', errors='replace',
                )
                if prep.returncode != 0:
                    failed = True
                    results.append(dict(name='prepare_publication', ok=False, stderr=prep.stderr.strip().splitlines()[-5:]))
                else:
                    shutil.copy2(repo / 'sdk/examples/p21/arena/systems.ini',
                                 fixture / 'YsX PN Mod/mods/mod_test_arena/systems.ini')
                    subprocess.run(
                        [py, str(tests_dir / 'test_media.py'), str(fixture)],
                        capture_output=True, text=True, encoding='utf-8', errors='replace', check=True,
                    )
                    build_out = tmp_dir / 'bin'
                    build_out.mkdir(parents=True, exist_ok=True)
                    sdk_inc = repo / 'sdk'
                    content_dll = Path(game) / 'YsX PN Mod/core_mod/content_core/plugin.dll'
                    world_dll = Path(game) / 'YsX PN Mod/core_mod/world_core/plugin.dll'
                    lang_dll = Path(game) / 'YsX PN Mod/core_mod/lang_core/plugin.dll'
                    system_dll = Path(game) / 'YsX PN Mod/core_mod/system_core/plugin.dll'
                    reward_dll = Path(game) / 'YsX PN Mod/mods/mod_test_arena/plugin.dll'
                    q_fixture = tmp_dir / 'q_fixture'
                    subprocess.run(
                        [py, str(tests_dir / 'prepare_publication.py'), game, str(q_fixture), '--migrate'],
                        capture_output=True, text=True, encoding='utf-8', errors='replace', check=True,
                    )
                    # Compare only an explicitly supplied local reference. Do not ship the source.
                    reference=[]
                    if args.blue_source:
                        source=args.blue_source.read_text('utf-8-sig')
                        first=source.index('constexpr float duration=')
                        last=source.index('} state;',first)
                        (build_out/'blue_baseline.inc').write_text(
                            '#include <algorithm>\nnamespace baseline { using U=uint32_t; using Ptr=uintptr_t;\n'
                            +source[first:last]+'};\n}\n',encoding='utf8')
                        reference=[
                            f'cl /nologo /utf-8 /std:c++17 /EHsc /Od /MTd /DCOMPARE_BLUE /I. /I"{sdk_inc}" "{tests_dir / "combat_test.cpp"}" /Fe:compare.exe || exit /b 1',
                            'compare.exe || exit /b 1']
                    integ_bat = tmp_dir / 'run_integ.cmd'
                    integ_lines = [
                        '@echo off',
                        f'call "{vcvars}" >nul || exit /b 1',
                        f'cd /d "{build_out}" || exit /b 1',
                        *reference,
                        f'cl /nologo /utf-8 /std:c++17 /EHsc /Od /MTd /Gy /I"{sdk_inc}" /I"{repo}" "{tests_dir / "asset_state_test.cpp"}" /Fe:routes.exe /link /OPT:REF || exit /b 1',
                        f'routes.exe "{Path(game).resolve()}" || exit /b 1',
                        f'cl /nologo /utf-8 /std:c++17 /EHsc /Od /MTd /Gy /I"{sdk_inc}" /I"{repo}" "{tests_dir / "item_image_test.cpp"}" /Fe:image_test.exe /link /OPT:REF windowscodecs.lib ole32.lib || exit /b 1',
                        f'image_test.exe "{fixture / "YsX PN Mod/mods/mod_test_arena/media"}" || exit /b 1',
                        f'cl /nologo /utf-8 /std:c++17 /EHsc /Od /MTd /I"{sdk_inc}" /I"{repo}" "{tests_dir / "word_test.cpp"}" /Fe:word_test.exe || exit /b 1',
                        f'word_test.exe "{fixture}" || exit /b 1',
                        f'cl /nologo /utf-8 /std:c++17 /EHsc /Od /MTd /I"{sdk_inc}" "{tests_dir / "reward_media_test.cpp"}" /Fe:reward_test.exe || exit /b 1',
                        f'reward_test.exe "{reward_dll}" || exit /b 1',
                        f'cl /nologo /utf-8 /std:c++17 /EHsc /Od /MTd /I"{sdk_inc}" "{tests_dir / "quarantine_dll_test.cpp"}" /Fe:quar_test.exe || exit /b 1',
                        f'quar_test.exe "{q_fixture}" "{content_dll}" "{world_dll}" "{lang_dll}" || exit /b 1',
                        f'quar_test.exe "{q_fixture}" "{content_dll}" "{world_dll}" "{lang_dll}" repaired || exit /b 1',
                        f'cl /nologo /utf-8 /std:c++17 /EHsc /Od /MTd /I"{sdk_inc}" "{tests_dir / "publication_test.cpp"}" /Fe:pub_test.exe || exit /b 1',
                        f'pub_test.exe "{fixture}" "{content_dll}" "{world_dll}" "{lang_dll}" || exit /b 1',
                    ]
                    if system_dll.is_file():
                        integ_lines.extend([
                            f'cl /nologo /utf-8 /std:c++17 /EHsc /Od /MTd /I"{sdk_inc}" "{tests_dir / "system_core_dll_test.cpp"}" /Fe:sys_test.exe || exit /b 1',
                            f'sys_test.exe "{system_dll}" || exit /b 1',
                        ])
                    integ_bat.write_text('\r\n'.join(integ_lines) + '\r\n', encoding='utf-8')
                    proc = subprocess.run(
                        ['cmd.exe', '/c', str(integ_bat)],
                        capture_output=True, text=True, encoding='utf-8', errors='replace',
                    )
                    ok = proc.returncode == 0
                    if not ok:
                        failed = True
                    results.append(dict(
                        name='cpp_integration_dlls',
                        ok=ok,
                        returncode=proc.returncode,
                        stdout=proc.stdout.strip().splitlines(),
                        stderr=proc.stderr.strip().splitlines()[-10:],
                    ))
                    if ok:
                        wvm = subprocess.run(
                            [py, str(tests_dir / 'wall_vm.py'), str(fixture)],
                            capture_output=True, text=True, encoding='utf-8', errors='replace',
                        )
                        w_ok = wvm.returncode == 0
                        if not w_ok:
                            failed = True
                        results.append(dict(
                            name='wall_vm',
                            ok=w_ok,
                            returncode=wvm.returncode,
                            stdout=wvm.stdout.strip().splitlines()[-5:],
                            stderr=wvm.stderr.strip().splitlines()[-5:],
                        ))
            finally:
                if not args.keep_temp:
                    shutil.rmtree(tmp_dir, ignore_errors=True)

    _dump(dict(ok=not failed, results=results))
    return 0 if not failed else 1


def build_parser():
    p = argparse.ArgumentParser(prog='ysx', description='Ys X: Proud Nordics MOD SDK CLI')
    sub = p.add_subparsers(dest='command', required=True)

    pb = sub.add_parser('build', help='Validate a relocatable author package and emit its manifest')
    pb.add_argument('mod_dir', type=Path)
    pb.add_argument('--mod-id', default=None)
    pb.add_argument('--ui-font', type=Path, default=None)
    pb.add_argument('--msg-font', type=Path, default=None)
    pb.add_argument('--limits', type=Path, default=None)
    pb.add_argument('--samples', type=Path)
    pb.add_argument('--strict-text', action='store_true', help='require bounded and fully resolved FCV lines')
    pb.add_argument('--out-manifest', type=Path, default=None)
    pb.set_defaults(func=cmd_build)

    pc = sub.add_parser('check', help='Read-only preflight with failure quarantine and recalculation')
    pc.add_argument('--game', type=Path, required=True)
    pc.add_argument('--profile', type=Path, default=None)
    pc.add_argument('--strict', action='store_true', help='Exit 1 if any package is quarantined')
    pc.add_argument('--publish', action='store_true', help='Atomically update load_plan.json when ok')
    pc.set_defaults(func=cmd_check)

    shop = sub.add_parser('inspect-shop', help='Read S1 shop reference candidates without changing files')
    shop.add_argument('table', type=Path)
    shop.add_argument('--items', type=Path, help='matching t_item.tbl for optional candidate checks')
    shop.set_defaults(func=cmd_inspect_shop)

    pe = sub.add_parser('explain', help='Explain symbol/resource ownership, ID, references, and overrides')
    pe.add_argument('key')
    pe.add_argument('--game', type=Path, required=True)
    pe.add_argument('--profile', type=Path, default=None)
    pe.set_defaults(func=cmd_explain)

    pk = sub.add_parser('pack', help='Validate and package only author assets into a clean ZIP')
    pk.add_argument('mod_dir', type=Path)
    pk.add_argument('--out', type=Path, required=True)
    pk.add_argument('--mod-id', default=None)
    pk.add_argument('--ui-font', type=Path, default=None)
    pk.add_argument('--msg-font', type=Path, default=None)
    pk.add_argument('--limits', type=Path, default=None)
    pk.add_argument('--samples', type=Path)
    pk.add_argument('--strict-text', action='store_true', help='require bounded and fully resolved FCV lines')
    pk.set_defaults(func=cmd_pack)

    pt = sub.add_parser('test', help='Run offline SDK & isolated DLL regression suite')
    pt.add_argument('--game', type=Path, required=True)
    pt.add_argument('--with-cpp', action='store_true', help='Also compile and run C++ unit & DLL integration tests')
    pt.add_argument('--wall-sources',type=Path,help='optional extracted script and script_eng parent')
    pt.add_argument('--blue-source',type=Path,help='optional trusted local whitecat plugin.cpp for comparison')
    pt.add_argument('--keep-temp', action='store_true')
    pt.add_argument('--skip-cli-test', action='store_true')
    pt.set_defaults(func=cmd_test)

    return p


def main(argv=None):
    args = build_parser().parse_args(argv)
    return args.func(args)


if __name__ == '__main__':
    sys.exit(main())
