"""Read final receipts: reset-aligned GPU costs and float pre-post energy.

No game/queue access. --capture is the one energy export, never a PNG proxy.
"""
import argparse
import json
import math
from pathlib import Path
import re
import statistics
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT))
from scripts.queue_gates import stamped_lines, windows, complete_period_lines
from tools.live_batches import live_flow as flow, sane_gates as sane

REFERENCE = Path(__file__).with_name('reference_final.json')
CONTROL = 'RR'

COSTS = {
    'RT': r'rt passes: GPU cost ([\d.]+) ms/frame',
    'GI': r'gi: GPU cost ([\d.]+) ms/frame',
    'GI trace': r'gi: trace pass .*GPU median ([\d.]+) ms',
    'local shadows': r'ls: local-light shadow pass GPU median ([\d.]+) ms',
    'reflections': r'rf: reflection pass GPU median ([\d.]+) ms',
    'water reflections': r'\[water\] reflections GPU ([\d.]+) ms median',
    'water compose': r'\[water\] compose GPU ([\d.]+) ms median',
    'water build': r'\[water\] build GPU ([\d.]+) ms median',
    'scene build': r'scene build GPU .*total median ([\d.]+) ms',
    'RR': r'gpu RR:.*= ([\d.]+) ms',
    'post chain': r'gpu: render-res chain ([\d.]+) ms/frame',
    'post grade': r'gpu:.*output-res grade ([\d.]+) ms/frame',
    'post temporal': r'gpu temporal: ([\d.]+) ms/frame',
}


def costs(log, runner, plan=None, extra_costs=None, skip_first=()):
    lines = stamped_lines(Path(log).read_text(encoding='utf-8-sig', errors='replace'))
    run = Path(runner).read_text(encoding='utf-8-sig', errors='replace')
    if plan is None:
        labels = {int(i): label for i, label in re.findall(r'\[motion-ready\] phase=(\d+) label=(\S+)', run)}
        plan = [dict(label=labels.get(i, str(i))) for i in range(max(labels)+1)]
    out = {}
    for w in windows(run, plan, lines):
        label = w['label'].rsplit('--', 1)[-1]
        if label not in ('static-a', 'static-b', 'pan-q', 'pan-e', 'rotate-r', 'rotate-l', 'cost-hair'):
            continue
        if not w['ready']:
            raise ValueError('unacknowledged cost window: '+w['label'])
        picked = [(t, s) for t, s in lines if w['applied'] <= t < w['end']]
        picked = complete_period_lines(picked, w)
        row = {}
        for name, rx in dict(COSTS, **(extra_costs or {})).items():
            values = [float(m[1]) for s in picked if (m := re.search(rx, s))]
            if name in skip_first:
                values = values[1:]  # producers without a stats-reset contract
            if values:
                row[name] = dict(median_ms=statistics.median(values), min_ms=min(values),
                                 max_ms=max(values), samples=len(values))
        out[w['label']] = row
    return out


HANDOUT_OMM = r'\[rt\] scene handout: \d+ frames,.*OMM accelerated commits (\d+), downgraded (\d+);'


def omm_downgrades(log, runner, plan):
    """INFO (AGENTS.md sensible gates): {window: {accelerated, downgraded}} summed over the window's complete handout
    periods. A downgraded slot traces the reference scene, a correct image; the release gate does not fail on it."""
    lines = stamped_lines(Path(log).read_text(encoding='utf-8-sig', errors='replace'))
    run = Path(runner).read_text(encoding='utf-8-sig', errors='replace')
    out = {}
    for w in windows(run, plan, lines):
        if not w['ready'] or w['label'].rsplit('--', 1)[-1] not in ('static-a', 'pan-q', 'pan-e', 'rotate-r', 'rotate-l'):
            continue
        found = [m for s in complete_period_lines([(t, s) for t, s in lines if w['applied'] <= t < w['end']], w)
                 if (m := re.search(HANDOUT_OMM, s))]
        if found:
            out[w['label']] = dict(accelerated=sum(int(m[1]) for m in found), downgraded=sum(int(m[2]) for m in found),
                                   status='INFO')
    return out


def energy(capture):
    cap = Path(capture)
    frame, dumps = flow.read(cap/'frame.json'), flow.read(cap/'dumps.json')
    # Slot 2 is scene C before post, not AC, bloom or the display image.
    rows = []
    for submit in frame['submits']:
        for cmd in submit['cmds']:
            events = cmd['events']
            for i, e in enumerate(events):
                if e.get('op') == 'pass' and e.get('tag') == 'rrpost':
                    end = next(x for x in events[i+1:] if x.get('op') == 'end')
                    rows += [dumps[k] for k in end.get('dumps', []) if k in dumps and dumps[k]['slot'] == 2]
    if len(rows) != 1 or rows[0].get('nonfinite') != 0:
        raise ValueError('expected one finite rrpost scene-colour dump')
    mean = rows[0]['mean'][:3]
    if len(mean) != 3 or not all(math.isfinite(x) for x in mean):
        raise ValueError('invalid scene float mean')
    return dict(mean_rgb=mean, luminance=sum(x*w for x, w in zip(mean, (.2126, .7152, .0722))),
                dimensions=[rows[0]['w'], rows[0]['h']], source=str(cap/'dumps.json'))


def make_reference(paths, note):
    """Reference table from kept *.final.json results: two or more runs of today's release profile per job, so that
    their spread is the cross-run noise. Replace it on purpose when a merged change moves a cost, with the reason."""
    out = dict(note=note, jobs={})
    for path in paths:
        r = flow.read(path)
        job = out['jobs'].setdefault(r['job'], dict(runs=[], gpu_costs={}, energy=[]))
        job['runs'].append(Path(path).name)
        job['energy'].append([e['luminance'] for e in r['energy']])
        for window, passes in r['gpu_costs'].items():
            for name, v in passes.items():
                job['gpu_costs'].setdefault(window, {}).setdefault(name, []).append(v['median_ms'])
    return out


def judge(result, reference):
    """[(status, text)], worst first (sane_gates.py rules). Costs: a rise beyond the reference runs' spread plus the
    floor FAILS, such a drop is EXPLAIN (possibly skipped work). Energy: EXPLAIN only, the reference is another run.

    Ray Reconstruction does the same work in every run (fixed resolution), so its own window's RR against the
    reference RR measures the machine that day: 2.23 to 2.85 ms over the 8 kept smokes, driver and clocks. A cost may
    move by that ratio on top. An RR rise itself is EXPLAIN: the machine, or RR."""
    ref, rows = reference['jobs'].get(result['job']), []
    if not ref:
        return [(sane.FAIL, f"no reference runs for {result['job']} in {REFERENCE.name}")]
    for window, passes in result['gpu_costs'].items():
        rr = ref['gpu_costs'].get(window, {}).get(CONTROL, [])
        speed = passes[CONTROL]['median_ms'] / (sum(rr) / len(rr)) - 1 if rr and CONTROL in passes else 0
        for name, v in passes.items():
            seen = ref['gpu_costs'].get(window, {}).get(name, [])
            if len(seen) < 2:
                rows.append((sane.INFO, f'{window} {name}: {v["median_ms"]:.3f} ms, not judged ({len(seen)} reference runs)'))
                continue
            lo, hi, mid = min(seen), max(seen), sum(seen) / len(seen)
            machine = 0 if name == CONTROL or speed * (v['median_ms'] - mid) < 0 else abs(speed) * mid
            status, delta, noise = sane.compare(lo, hi, v['median_ms'], sane.cost_floor(mid) + machine,
                                                'equal' if name == CONTROL else 'not higher', off_values=seen)
            rows.append((status, f'{window} {name}: {v["median_ms"]:.3f} ms, reference {lo:.3f}..{hi:.3f} '
                                 f'({delta:+.3f}, noise {noise:.3f}, machine speed {machine:.3f})'))
    for window, passes in ref['gpu_costs'].items():
        for name in sorted(set(passes) - set(result['gpu_costs'].get(window, {}))):
            rows.append((sane.EXPLAIN, f'{window} {name}: the reference has this cost line, the run does not'))
    for i, seen in enumerate(zip(*ref['energy'])):
        value, mid = result['energy'][i]['luminance'], sum(seen) / len(seen)
        status, delta, _ = sane.compare(min(seen), max(seen), value, sane.ENERGY_FLOOR_REL * mid, 'equal', off_values=seen)
        rows.append((status, f'energy {i}: {value:.5f}, reference {min(seen):.5f}..{max(seen):.5f} ({100 * delta / mid:+.2f}%)'))
    order = [sane.FAIL, sane.EXPLAIN, sane.INFO, sane.OK]
    return sorted(rows, key=lambda r: order.index(r[0]))


def report(result, reference):
    rows = judge(result, reference)
    counts = {s: sum(r[0] == s for r in rows) for s in (sane.FAIL, sane.EXPLAIN, sane.INFO, sane.OK)}
    result.update(status='FAIL' if counts[sane.FAIL] else 'REVIEW_REQUIRED',
                  verdicts=[list(r) for r in rows if r[0] != sane.OK],
                  reference_runs=reference['jobs'].get(result['job'], {}).get('runs', []))
    # The runner keeps the last 6 lines: the worst rows and the summary come last.
    for status, text in reversed(rows):
        if status in (sane.FAIL, sane.EXPLAIN):
            print(f'  {status} {text}')
    if counts[sane.FAIL]:
        print(f'  If a merged change explains the rise, refresh {REFERENCE.name} (--make-reference) and say why in its note.')
    print(f"final {result['job']}: {result['status']}; " + ', '.join(f'{n} {s}' for s, n in counts.items()))
    return 1 if counts[sane.FAIL] else 0


def stored(argv):
    ap = argparse.ArgumentParser(description='Reference table and stored results; no log is read.')
    ap.add_argument('--make-reference', nargs='+', default=[], metavar='FINAL_JSON')
    ap.add_argument('--note', default='')
    ap.add_argument('--rejudge', nargs='+', default=[], metavar='FINAL_JSON')
    a = ap.parse_args(argv)
    if a.make_reference:
        if not a.note:
            ap.error('--make-reference needs --note: which profile and why')
        flow.write(REFERENCE, make_reference(a.make_reference, a.note))
    return max([report(flow.read(p), flow.read(REFERENCE)) for p in a.rejudge], default=0)


def main():
    if {'--make-reference', '--rejudge'} & set(sys.argv):
        return stored(sys.argv[1:])
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--job', required=True)
    ap.add_argument('--log', required=True)
    ap.add_argument('--runner', required=True)
    ap.add_argument('--capture', nargs='+')
    ap.add_argument('--out', required=True)
    a = ap.parse_args()
    job, plan, _ = flow.load_job(a.job)
    captures = a.capture or re.findall(r'\[trace\] frame \d+ written:.* -> ([^\r\n]+)',
        Path(a.log).read_text(encoding='utf-8-sig', errors='replace'))
    expected = sum(len(p.get('trace_at', [])) for p in plan)
    if len(captures) != expected:
        raise ValueError(f'expected {expected} energy exports, got {len(captures)}')
    result = dict(job=job['name'], gpu_costs=costs(a.log, a.runner, plan),
                  energy=[energy(p) for p in captures],
                  visual='Inspect cutout edges / stock cards and face-neck shadows.')
    result['omm_downgrades'] = omm_downgrades(a.log, a.runner, plan)
    code = report(result, flow.read(REFERENCE))
    flow.write(a.out, result)
    return code


if __name__ == '__main__':
    sys.exit(main())
