"""gi_mv: gi_mv_copy 0 / 1 / 0 at S8, Ultra: are the GI's motion vectors missing today, and does the copy supply them?

    py -3 -m tools.live_batches_staged.gi_mv.make_jobs

STAGED, not queued. Per state a static window, a pan Q and E back, and a static energy window (exposure held, float
traces). Last, one GI replay pack while the camera moves (key 1). predicted.json precedes the job; the helpers are
perf_ab's and vram_rightsize's (one copy). Nothing here writes a watched queue inbox.
"""
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT))
from tools.live_batches import live_flow as flow
from tools.live_batches_staged.perf_ab import make_jobs as pab
from tools.live_batches_staged.vram_rightsize import make_jobs as vr

BATCH = "tools/live_batches_staged/gi_mv"
KEY = "gi_mv_copy"
PERIOD = pab.PERIOD
START = vr.START + ",replay_pack=0,replay_pack_cap_mb=2048"
LINE = r"gi: motion vectors \("


def keys(on, hold=0, pack=0):
    return f"{KEY}={int(on)},qa_exposure_hold={hold},replay_pack={pack}"


def window(label, kind, on):
    p = pab.phase(label, 12, keys(on), frames=vr.FRAMES[kind])
    if kind == "pan":
        p.update(vr.PAN, direction=1 if label.endswith("-e") else -1)
    return p


def job():
    warm = pab.phase
    plan = [warm("warmup", 20, keys(0)), warm("warm-on", 4, keys(1)), warm("warm-off", 4, keys(0))]
    for state, on in (("off-a", 0), ("on", 1), ("off-b", 0)):
        plan += [window(f"static-{state}", "static", on), window(f"pan-{state}-q", "pan", on),
                 window(f"pan-{state}-e", "pan", on), pab.energy_phase(f"energy-{state}", keys(on, hold=1), 3)]
    pack = pab.phase("pack-on", 6, keys(1, pack=1))
    pack.update(vr.PAN, direction=-1, motion_start=0, motion_end=6)
    plan += [pack, warm("restore", 2, keys(0))]
    name = "gm-s8-gi-mv"
    j = pab.focused_job(name, pab.S8, f"{START},{keys(0)}", plan, [], [r"\[ngx\] RR create .*: Success"],
                        "gi_mv_copy 0 / 1 / 0 at S8, Ultra, FG 3x, unfocused: per state a static window, a pan Q and E and "
                        "3 float traces with the exposure held; then one GI replay pack in motion. Decides whether the GI "
                        "and the reflections run without motion vectors today (has_mv) and whether the copy supplies them "
                        "at unchanged energy and cost.", batch=BATCH, live_batch="gi-mv")
    timed = [p["label"] for p in plan if p.get("frames") and not p.get("trace_at")]
    on = [w for w in timed if "-on" in w]
    off = [w for w in timed if "-off-" in w]
    j.update(window_mode="visible_unfocused_fg", args=[a for a in j["args"] if a != "-Foreground"],
             timeout=600, max_minutes=10, fail_fast=False,
             patterns=vr.PATTERNS + ["gi: motion vectors", "gi: gi_mv_copy", r"\[replay\]"],
             expect_every=[pab.every(n + " in every window", s, s, timed, min=1) for n, s in pab.LINES] +
                          [pab.every("has_mv on in every ON window", LINE,
                                     rf"motion vectors \({PERIOD} frames, gi_mv_copy 1\): has_mv 1 on 1[12]\d;", on, min=1),
                           pab.every("has_mv counted in every OFF window", LINE,
                                     rf"motion vectors \({PERIOD} frames, gi_mv_copy 0\): has_mv 1 on \d+;", off, min=1)])
    j["expect"] += [r"\[trace\] frame \d+ written", r"\[rrpost\] exposure held \(qa_exposure_hold=1\) at EV [-0-9.]+",
                    r"gi: gi_mv_copy: motion vector copy \d+x\d+ allocated"]
    j["forbid"] = j["forbid"] + [flow.NONFINITE_EVENT]
    j["live_flow"].update(startup_only=["fg", "replay_pack_cap_mb"], trace_stall_s=3)
    j.pop("post", None)
    j["post_gate"] = False   # sane_gates by hand: predicted.json
    return plan, j


def measured(p):
    if p.get("trace_at"):
        return None
    return vr.FRAMES["pan" if p.get("kind") == "pan" else "static"]


def main():
    assert (HERE / "predicted.json").exists(), "predicted.json precedes the jobs"
    made = [job()]
    pab.write_made(HERE, made)
    added = pab.retime([j["name"] for _, j in made], here=HERE, measured=measured)
    print("Generated", ", ".join(j["name"] for _, j in made), f"- no queue staging; {added} new entries appended to "
          "lint_corpus_snapshot.json")


if __name__ == "__main__":
    main()
