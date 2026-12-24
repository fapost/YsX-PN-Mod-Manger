"""Read-only white cat observer report. Evidence is not an acceptance verdict."""
import argparse
import json
import math
from collections import Counter
from pathlib import Path

OUTCOMES = ('native', 'immune', 'miss', 'perfect', 'break', 'hit')
EVENTS = {'arm','warning','end_marker','actor','reset','zero_delta','positive_delta','contact'}
INPUTS = {'manual','guard','parry','age','window'}


def report(lines):
    counts, outcomes, inputs = Counter(), Counter(), Counter()
    differences, invalid, details, issues, repeats = [], [], [], [], []
    history, active, seen = {}, {}, {}
    session = 0
    evidence = {f'C{i:02}': [] for i in range(1,12)}

    rewards = []
    pending = current = None

    def close_reward(reason, line=None):
        nonlocal current
        if current is not None:
            current.update(stop=reason, stop_line=line)
            if reason not in ('end', 'reset'):
                issues.append(dict(line=current['perfect_line'], reason='unfinished reward: '+reason))
            current = None

    def issue(line, reason):
        issues.append(dict(line=line, reason=reason))
        if not invalid or invalid[-1] != line:
            invalid.append(line)

    for n, line in enumerate(lines, 1):
        if '[WC_FLASH]' not in line:
            continue
        if '[READY]' in line:
            close_reward('session', n)
            pending = None
            history.clear()
            active.clear()
            seen.clear()
            session += 1
        if '[PERFECT]' in line:
            close_reward('superseded', n)
            if pending is None:
                issues.append(dict(line=n, reason='PERFECT without matched contact'))
            else:
                current = dict(session=session, epoch=pending['epoch'], contact_line=pending['line'],
                               perfect_line=n, hero=pending['hero'], last_hero=pending['hero'],
                               transitions=[], zero_line=None)
                rewards.append(current)
                pending = None
            continue
        if '[END]' in line:
            if current is None:
                issues.append(dict(line=n, reason='END without PERFECT'))
            close_reward('end', n)
            pending = None
            continue
        if '[P3]' not in line:
            continue
        pending = None
        try:
            fields = {}
            for token in line.partition('[P3]')[2].split():
                key, sep, value = token.partition('=')
                if sep:
                    if key in fields:
                        raise ValueError('duplicate '+key)
                    fields[key] = value
            event = fields['event']
            if event == 'observer_error':
                counts[event] += 1
                raise ValueError(event)
            if event not in EVENTS:
                raise ValueError('unknown event')
            scene, tick, cast, arm, owner, hero = ids = [
                int(fields[k]) for k in ('epoch','tick','cast','arm','owner','hero')]
            if not scene or min(ids)<0:
                raise ValueError('invalid identifiers')
            time = float(fields['time']) if 'time' in fields else None
            last_tick, last_time = history.get(scene,(0,0))
            if tick < last_tick or time is not None and (not math.isfinite(time) or time < last_time):
                raise ValueError('clock regression or nonfinite time')
            if event in ('arm','contact') and not all((cast,arm,owner)):
                raise ValueError('missing attack identifiers')
            if event == 'contact':
                live, shadow = int(fields['live']), int(fields['shadow'])
                if not hero or not (0<=live<len(OUTCOMES) and 0<=shadow<len(OUTCOMES)):
                    raise ValueError('invalid hero or outcome')
                mode = 'unknown'
                if INPUTS.intersection(fields):
                    manual, guard, parry = [int(fields[k]) for k in ('manual','guard','parry')]
                    age, window = float(fields['age']), float(fields['window'])
                    if (not {manual,guard,parry} <= {0,1} or parry>guard or
                            not math.isfinite(age) or not math.isfinite(window) or window<0):
                        raise ValueError('invalid contact input')
                    if manual:
                        mode = 'inside' if 0<=age and age+1e-6<window else 'outside'
                    else:
                        mode = 'parry' if parry else 'guard' if guard else 'unguarded'
        except (KeyError,ValueError,OverflowError) as exc:
            issue(n, str(exc))
            continue

        if current is not None:
            if scene != current['epoch']:
                close_reward('epoch_change', n)
            elif event == 'reset':
                evidence['C10'].append(n)
                close_reward('reset', n)
            elif event == 'actor' and hero and hero != current['last_hero']:
                evidence['C09'].append(n)
                current['transitions'].append(dict(event=event, line=n, tick=tick,
                                                   previous=current['last_hero'], hero=hero))
                current['last_hero'] = hero
            elif event == 'zero_delta' and current['zero_line'] is None:
                current['zero_line'] = n
            elif event == 'positive_delta' and current['zero_line'] is not None:
                first = current['zero_line']
                current['transitions'].append(dict(event='clock_pair', first=first, line=n, tick=tick))
                evidence['C08'].extend([first, n])
                current['zero_line'] = None
        history[scene] = tick, last_time if time is None else time
        counts[event] += 1
        key = (scene,cast,arm,owner)
        if event == 'reset':
            active.clear()
            seen.clear()
            history.clear()
        elif event in ('end_marker','warning'):
            active.pop(scene,None)
        elif event == 'arm':
            active[scene] = (key,n)
        if event != 'contact':
            continue
        prior, arm_line = active.get(scene,(None,None))
        if prior != key:
            counts['no_arm_in_log'] += 1
            issues.append(dict(line=n,reason='no matching active arm'))
            arm_line = None
        row = dict(line=n,session=session,epoch=scene,tick=tick,time=time,cast=cast,arm=arm,
                   arm_line=arm_line,owner=owner,hero=hero,mode=mode,live=OUTCOMES[live],
                   shadow=OUTCOMES[shadow])
        if mode != 'unknown':
            row.update(manual=manual,guard=guard,parry=parry,age=age,window=window)
        details.append(row)
        outcomes[row['live']] += 1
        if live!=shadow:
            differences.append(row.copy())
        if arm_line is None:
            continue
        if row['live'] == 'perfect':
            pending = row
        inputs[mode] += 1
        case = {'outside':'C02','inside':'C03','guard':'C04','parry':'C05','unguarded':'C06'}.get(mode)
        if case:
            evidence[case].append(n)
        identity = key+(hero,)
        if identity in seen:
            repeats.append(dict(first=seen[identity],line=n,hero=hero,cast=cast,arm=arm))
            evidence['C07'].append(n)
        else:
            seen[identity] = n

    close_reward('end_of_file')
    status = 'review' if issues or differences else 'captured' if details else 'no_contacts'
    return dict(status=status,reward_windows=rewards,events=dict(counts),live=dict(outcomes),differences=differences,
                invalid=invalid,issues=issues,contacts=details,matched_inputs=dict(inputs),
                repeated_contacts=repeats,candidate_lines=evidence,
                missing_inputs=[k for k in ('C02','C03','C04','C05','C06') if not evidence[k]],
                manual_review=['C01','C07','C08','C09','C10','C11'])


def summarize(paths):
    reports=[]
    for path in paths:
        with path.open(encoding='utf-8-sig',errors='replace') as stream:
            reports.append(dict(file=str(path),**report(stream)))
    if not reports:
        raise ValueError('supply at least one log')
    if len(reports)==1:
        return reports[0]
    statuses={r['status'] for r in reports}
    status='review' if 'review' in statuses else 'captured' if 'captured' in statuses else 'no_contacts'
    candidates = {case: [dict(file=r['file'],line=n) for r in reports for n in r['candidate_lines'][case]]
                  for case in reports[0]['candidate_lines']}
    return dict(status=status,files=reports,candidate_lines=candidates,
                missing_inputs=sorted(set.intersection(*(set(r['missing_inputs']) for r in reports))),
                no_contacts=[r['file'] for r in reports if r['status']=='no_contacts'])


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log',type=Path,nargs='+')
    args=parser.parse_args()
    data=summarize(args.log)
    print(json.dumps(data,indent=2))
    raise SystemExit(int(data['status']=='review'))
