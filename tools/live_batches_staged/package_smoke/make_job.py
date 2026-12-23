"""package_smoke: Ultra at Water Queens House from an unpacked player ZIP outside the repository. STAGED, not queued.

    .\\scripts\\package-smoke-tree.ps1 -Zip dist\\BG3RTX-<version>.zip        (creates ..\\BG3RTX-package-smoke)
    py -3 -m tools.live_batches_staged.package_smoke.make_job              (before the tree: it copies the plan)

Every other smoke runs in a checkout, where the layer finds data the package does not have. This job sets only the
preset and log periods: the packaged bg3rtx.ini, presets, shaders and data decide the rest. Derived from release_final's
rel1 (warmup, producer check, one pan, one rotation).
"""
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT))
from tools.live_batches import live_flow as flow

BATCH = 'tools/live_batches_staged/package_smoke'
SOURCE = ROOT / 'tools/live_batches_staged/release_final/jobs/rel1-smoke-ultra-s8.json'
NAME = 'pk-s8-ultra'
KEEP = ('warmup', 'producer-sanity-warmup', 'pan-q', 'rotate-r')
# Shipped state, one line per data path a package lacks (tests/package_runtime_test.py NOT_SHIPPED). When masks ship or
# are generated on the player's PC, the first line becomes "[1-9]\d* masks loaded".
SHIPPED = [r'\[vt alpha\] no index', r'\[assetdb\] loaded .*\(from this checkout\)']
# No forbid on the repository's paths: every VALID development log has them, so the lint would refuse the job. The two
# positive lines prove the same: the database came from the package folder and no mask folder was found.


def main():
    job, plan, _ = flow.load_job(SOURCE)
    plan = [p for p in plan if p['label'] in KEEP]
    state = flow.settings(job['set'])
    keys = ('preset', 'detailed_logging', 'headless', 'rt_timing_frames', 'rt_scene_wait_log_frames', 'rt_stats_period_frames',
            'fg_state_every', 'dump_images')
    job.update(name=NAME, tree='../BG3RTX-package-smoke', live_batch='package-smoke', liveness='off',
               set=','.join(f'{k}={state[k]}' for k in keys if k in state),
               purpose='The unpacked player ZIP, outside the repository, reaches and holds its shipped Ultra state.')
    job['args'][-1] = f'{BATCH}/plans/{NAME}.json'
    job['expect'] = [rx for rx in job['expect'] if r'\[ab\]' not in rx] + SHIPPED
    job['patterns'] += [r'\[vt alpha\]', r'\[assetdb\]']
    for g in list(job['expect_every']):
        if g.get('windows'):
            g['windows'] = [w for w in g['windows'] if w in KEEP]
            if not g['windows']:
                job['expect_every'].remove(g)
    job['expect_runner'] = [r'\[window-mode\].*visible_unfocused', '^Run ended: done',
                            rf'\[motion-plan\] complete phases={len(plan)}\b']
    flow.write(HERE / 'jobs' / f'{NAME}.json', job)
    flow.write(HERE / 'plans' / f'{NAME}.json', plan)
    flow.write(HERE / 'predicted.json', dict(
        status='STAGED, not queued, not authorized', job=NAME, launches=1, max_minutes=job['max_minutes'],
        observable='A player package runs RT, GI, local shadows, reflections, water, RR and 2x FG from its own files.',
        predicted='assetdb from its own folder; no index in data/assetdb/vt_alpha, so 0 micro-maps; every other gate as rel1.',
        fails_when='a file the layer needs is missing (a FAILED or unavailable line), or data comes from the repository.'))
    print('Generated', NAME, '; no queue staging')


if __name__ == '__main__':
    main()
