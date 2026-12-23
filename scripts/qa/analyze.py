"""Per-scene analysis: contribution maps, detectors, crops, report; then pruning."""
import html
import json
import math
import shutil
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

from . import capture, detectors as det, flipmetric, imgops as im, thresholds as th
from .decode import Frame, Trace, lum709, lum2020

CROPS_PER_DETECTOR = 3   # per detector, effect and buffer (2 on the lighting buffer)
EFFECT_LABEL = {"gi": "GI (hybrid RT GI + RT AO fold)", "rt_reflections": "RT reflections (D-RF)",
                "rt_shadows": "RT sun shadows", "rt_sun_replace": "RT sun replacing the game's mask (in-frame vs min)",
                "rt_local_shadows": "RT local-light shadows (D-LS)",
                "all_rt": "all RT effects", "sharc": "SHaRC radiance cache (all on)",
                "gi_sharc": "GI with the SHaRC radiance cache (reflections off)"}


# ---------------------------------------------------------------- display helpers
def display(lin, exposure):
    x = np.maximum(lin, 0) * exposure
    return np.clip((x / (1 + x)) ** (1 / 2.2), 0, 1)


def heat_ratio(r):
    v = np.clip(np.log2(np.maximum(r, 1e-3)) / 2.0, -1, 1)   # +-2 stops
    out = np.ones(r.shape + (3,), np.float32)
    neg, pos = np.minimum(v, 0), np.maximum(v, 0)
    out[..., 1] += neg + -pos * 0.6
    out[..., 2] += neg
    out[..., 0] -= pos
    out[..., 1] = np.clip(out[..., 1], 0, 1)
    return np.clip(out, 0, 1)


def heat_scalar(s, vmax):
    v = np.clip(s / max(vmax, 1e-9), 0, 1)
    return np.stack([v, v ** 2, 0.2 * (1 - v)], -1)


def to_img(a):
    a = np.asarray(a)
    if a.ndim == 2:
        a = np.repeat(a[..., None], 3, -1)
    return Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8))


def crop_window(bb, shape, pad=24, lo=160, hi=400, focus=None):
    y0, y1, x0, x1 = bb
    cy, cx = focus if focus else ((y0 + y1) // 2, (x0 + x1) // 2)
    h = int(np.clip(y1 - y0 + 2 * pad, lo, hi))
    w = int(np.clip(x1 - x0 + 2 * pad, lo, hi))
    ya = int(np.clip(cy - h // 2, 0, max(0, shape[0] - h)))
    xa = int(np.clip(cx - w // 2, 0, max(0, shape[1] - w)))
    return ya, min(shape[0], ya + h), xa, min(shape[1], xa + w)


def sheet(tiles, labels, title, path):
    """Tiles side by side at 1:1 with a caption line."""
    imgs = [to_img(t) for t in tiles]
    w = sum(i.width for i in imgs) + 4 * (len(imgs) - 1)
    h = max(i.height for i in imgs)
    out = Image.new("RGB", (w, h + 32), (20, 20, 20))
    d = ImageDraw.Draw(out)
    d.text((4, 2), title[:200], fill=(255, 255, 255))
    x = 0
    for img, lab in zip(imgs, labels):
        out.paste(img, (x, 32))
        d.text((x + 4, 18), lab, fill=(200, 200, 120))
        x += img.width + 4
    out.save(path, optimize=True)


def outline(img, mask):
    o = img.copy()
    edge = mask & ~im.erode(mask, 1)
    o[edge] = (1.0, 0.0, 1.0)
    return o


def nonfinite_check(traces):
    """Compare each dump to matching OFF dumps, including count and image support."""
    def counts(trace):
        occurrences = {}
        result = {}
        for dump in trace.dumps.values():
            signature = (dump["fmt"], dump["pass_fs"], dump.get("slot"), dump.get("w"), dump.get("h"))
            ordinal = occurrences.get(signature, 0)
            occurrences[signature] = ordinal + 1
            result[(signature, ordinal)] = int(dump.get("nonfinite") or 0)
        return result
    by = {n: counts(t) for n, t in traces.items()}
    baseline = {}
    for n, dumps in by.items():
        if n.startswith("off"):
            for key, count in dumps.items():
                baseline[key] = max(baseline.get(key, 0), count)
    excess = {n: sum(max(0, count - baseline.get(key, 0)) for key, count in dumps.items())
              for n, dumps in by.items() if not n.startswith("off")}
    worst = max(excess.values(), default=0)
    return {"detector": "nonfinite", "effect": "all", "buffer": "every dump", "on": "*", "off": "*",
            "score": worst, "threshold": 0, "pass": worst == 0,
            "unit": "values above matching OFF dump counts (max over ON traces)",
            "metrics": {"per_trace": {n: t.nonfinite() for n, t in traces.items()}, "excess": excess,
                        "dumps": {n: t.nonfinite_by_dump() for n, t in traces.items()}}}


# ---------------------------------------------------------------- scene analysis
def analyze_scene(d: Path, pool):
    t0 = time.time()
    meta = json.loads((d / "run.json").read_text())
    raw = d / "raw"
    # Validate planned evidence before analysis; missing captures cannot qualify a run.
    expected = {name for name, _ in meta.get("phases", []) if not name.startswith("warm")}
    expected.update(name for name in meta["traces"] if not name.startswith("warm"))
    expected.update(("on0", "off0"))
    traces, missing = {}, []
    for name in sorted(expected):
        sub = meta["traces"].get(name)
        if sub is None or not (raw / sub / "dumps.json").is_file():
            missing.append(name)
            continue
        try:
            trace = Trace(raw / sub)
            if trace.final_key() is None:
                raise ValueError("no final frame")
            for dump in trace.dumps.values():
                image = trace.path / dump["png"]
                if not image.is_file() and not image.with_suffix(".f32").is_file():
                    raise ValueError(f"missing image {dump['png']}")
            traces[name] = trace
        except (OSError, ValueError, KeyError, TypeError) as error:
            missing.append(f"{name}: {error}")
    if any(sum(n.startswith(prefix) for n in traces) < 2 for prefix in ("on", "off")):
        missing.append("temporal comparison requires at least 2 ON and 2 OFF captures")
    fr = {n: Frame(t) for n, t in traces.items()}
    crops = d / "crops"
    if crops.exists():
        shutil.rmtree(crops)
    crops.mkdir()
    res = {"scene": meta["scene"], "save": meta["save"], "run_ok": meta["ok"], "run_s": meta.get("run_s"),
           "exclusive": meta.get("exclusive", True),
           "traces": list(traces), "checks": [], "crops": [], "notes": [],
           # Layer counters that explain RT geometry artifacts (alpha-test fallbacks, dropped draws).
           "log": [l for l in meta.get("log_tail", []) if "[alpha]" in l or "RT capture" in l][-2:]}
    if missing:
        res["invalid"] = missing
        res["run_ok"] = False
        res["notes"].extend(missing)
        res["summary"] = summarize(res)
        (d / "result.json").write_text(json.dumps(res, indent=1, default=_json))
        return res

    # Load every image the detectors need, in parallel (PNG decode releases the GIL).
    def load(n):
        f = fr[n]
        return n, {"final": f.final_linear(), "code": f.final_code(), "compose": f.compose()}
    data = dict(pool.map(load, list(fr)))
    for n, v in data.items():
        v["Yf"] = lum2020(v["final"])
        v["Yc"] = lum709(v["compose"]) if v["compose"] is not None else None

    # ---- same view? The G-buffer albedo does not depend on any lighting setting: a trace
    # whose albedo is shifted against on0's by 1 px or more on an axis (sub-pixel phase
    # correlation; the jitter moves it by < 1 px) shows another view (the camera moved), and every comparison
    # with it is void. The share of px changed beyond the jitter bound (scene motion, or a
    # rotation/zoom that has no single shift) is reported for review.
    def view_change(n, anchor="on0"):
        a, b = fr[n].albedo(), fr[anchor].albedo()
        if a is None or b is None or a.shape != b.shape:
            return n, (0.0, (0, 0))
        dy, dx, _, _ = det.view_shift(b, a)
        return n, (det.view_changed(b, a), (dy, dx))

    def views(anchor):
        vs = dict(pool.map(lambda n: view_change(n, anchor), [n for n in fr if n != anchor]))
        sh = {n: v[1] for n, v in vs.items()}
        return {n: v[0] for n, v in vs.items()}, sh, sorted(n for n, s in sh.items() if max(abs(c) for c in s) >= th.JITTER_PX)
    view, shift, moved = views("on0")
    # The camera can settle after on0 (S7, 2026-10-27: every later trace shifted by the same
    # amount): when most traces agree with each other and not with on0, they are the view.
    if len(moved) * 2 > len(fr) - 1:
        alt = next((n for n in fr if n != "on0" and n in moved), None)
        if alt is not None:
            v2, s2, m2 = views(alt)
            if len(m2) < len(moved):
                res["notes"].append(f"view anchored on {alt}: on0 differs from the {len(fr) - 1 - len(m2)} traces that agree")
                view, shift, moved = v2, s2, m2
                # on0 and the onN traces have the same settings: the first agreeing one takes on0's
                # place (and leaves the on set, so it is not counted twice in the noise).
                if alt.startswith("on") and "on0" in moved:
                    moved.remove("on0")
                    data["on0"], fr["on0"] = data.pop(alt), fr[alt]
                    traces["on0"] = traces[alt]
    # The sun debug traces are evaluated each on its own (in-frame), so another view than
    # on0's does not void them. (Their crops show on0's lighting only when the view agrees.)
    self_contained = ("sun_dbg", "sun_check", "sun_trust")
    tlas_set = sorted(n for n in fr if n.startswith("tlas"))
    # The tlas* traces are compared with each other, not with on0: a view change between them
    # voids the gate (below), one against on0 only hides the on0 tile of the crops.
    moved_self = [n for n in moved if n in self_contained or n in tlas_set]
    moved = [n for n in moved if n not in self_contained and n not in tlas_set]
    res["view_change"] = {n: round(v, 4) for n, v in view.items()}
    res["view_shift"] = {n: list(s) for n, s in shift.items()}
    if moved:
        res["notes"].append(f"camera moved: {', '.join(moved)} show another view than on0 (shifted by "
                            f"{', '.join(f'{shift[n]}' for n in moved)} px; albedo differs on "
                            f"{', '.join(f'{100 * view[n]:.0f}%' for n in moved)} of px); their comparisons are void")
        res["checks"].append({"detector": "same_view", "effect": "all", "buffer": "G-buffer albedo", "on": "on0",
                              "off": ",".join(moved), "score": max(max(abs(c) for c in shift[n]) for n in moved),
                              "threshold": th.JITTER_PX, "pass": False,
                              "unit": "px of global shift (the jitter moves < 1 px)",
                              "metrics": {"changed_frac": res["view_change"], "shift_px": res["view_shift"]}})
        for n in moved:
            data.pop(n)
    on_set = [n for n in data if n.startswith("on")]
    off_set = [n for n in data if n.startswith("off")]

    def noise(names, key, blur):
        ys = [im.box(data[n][key], blur) for n in names if data[n][key] is not None]
        if len(ys) < 2:
            return None
        return np.stack(ys).std(axis=0)

    def sigma_of(key, blur):
        # Per-pixel noise of a difference of two frames (docs/QA.md "Thresholds and their
        # derivation"): the temporal std of the static view (RR noise, wind in foliage, idle
        # animation), the larger of the all-on and all-off sets; with the rounding of the 8-bit
        # preview (step / sqrt(12), in linear units at the pixel's level) added in quadrature,
        # since a static pixel rounds the same way in every frame of one setting and its std is
        # then 0; max-filtered over the box radius + 1 px (the jitter) so a moving edge covers
        # both of its positions; x sqrt(2) for the difference of two frames.
        s = [x for x in (noise(on_set, key, blur), noise(off_set, key, blur)) if x is not None]
        src, kind, which = ("final", "pq", "final") if key == "Yf" else ("compose", "hdr", "compose")
        base = data["on0"][src]
        q = None
        if base is not None and not fr["on0"].is_raw(which):
            w = (0.2627, 0.678, 0.0593) if key == "Yf" else (0.2126, 0.7152, 0.0722)
            qc = th.preview_quant_sigma(base, kind)
            q = np.sqrt(sum((w[c] * qc[..., c]) ** 2 for c in range(3)))
        if not s and q is None:
            return 0.0
        t = np.maximum.reduce(s) if s else 0.0
        tot = np.sqrt(np.square(t) + (np.square(q) if q is not None else 0.0))
        return im.maxf(np.asarray(tot, np.float32), blur + 1) * np.sqrt(2.0)
    sig = {k: sigma_of(k, b) for k, b in (("Yf", 1), ("Yc", 2))}

    def sigma(key):
        return sig[key]

    expo_f = 0.18 / max(float(np.median(data["on0"]["Yf"])), 1e-6)
    expo_c = 0.18 / max(float(np.median(data["on0"]["Yc"])), 1e-6) if data["on0"]["Yc"] is not None else 1.0
    disp = {}

    def dsp(n, key):
        if (n, key) not in disp:
            src, ex = (data[n]["final"], expo_f) if key == "final" else (data[n]["compose"], expo_c)
            disp[(n, key)] = display(src, ex)
        return disp[(n, key)]

    # ---- per-effect contribution detectors (final frame and lighting buffer)
    jobs = []
    effects = dict(capture.EFFECTS)
    if "sharc_on0" in traces:   # a --sharc run
        effects.update(capture.SHARC_EFFECTS)
    # The pipeline's measured point spread per buffer (th.psf_sigma, from the all-on repeats):
    # the reference for hard_dark's "as sharp as a geometric edge" (det.step_sharpness).
    psf = {}
    for key in ("Yf", "Yc"):
        ys = [data[n][key] for n in on_set if data[n][key] is not None]
        if len(ys) >= 2:
            mean = np.mean(ys, axis=0)
            psf[key] = th.psf_sigma([y - mean for y in ys])
    res["psf_sigma_px"] = {k: round(v, 3) for k, v in psf.items()}
    moving_cache = {}

    def moved_between(a, f, shape):
        # Scene inputs that changed between the effect's trace and its floor (jitter-derived).
        if (a, f, shape) not in moving_cache:
            moving_cache[(a, f, shape)] = det.animated([fr[a].albedo(), fr[f].albedo()], [], shape,
                                                       [fr[a].normal(), fr[f].normal()])
        return moving_cache[(a, f, shape)]
    for eff, (a, b) in effects.items():
        if a not in data or b not in data:
            res["notes"].append(f"{eff}: traces {a}/{b} missing")
            continue
        fl = capture.FLOORS.get(eff)
        if fl is not None and fl not in data:
            res["notes"].append(f"{eff}: light-off floor {fl} missing: hard_dark is review only")
            fl = None
        for buf, key, blur in (("final", "Yf", 1), ("lighting", "Yc", 2)):
            if data[a][key] is None or data[b][key] is None:
                continue
            s = sigma(key)
            floor = data[fl][key] if fl is not None else None
            mov = moved_between(a, fl, data[a][key].shape) if floor is not None else None
            jobs.append(("hard_dark", eff, buf, a, b, pool.submit(det.hard_dark, data[a][key], data[b][key], s, blur, eff,
                                                                  floor, mov, psf.get(key))))
            jobs.append(("brightening", eff, buf, a, b,
                         pool.submit(det.brightening, data[a][key], data[b][key], s, eff, blur)))
    contrib = {}
    for kind, eff, buf, a, b, fut in jobs:
        r = fut.result()
        ratio = r.pop("map")[1]
        emask = r.pop("energy_mask", None)
        if buf == "final" and kind == "hard_dark":
            Ya, Yb = data[a]["Yf"], data[b]["Yf"]
            contrib[eff] = {"mean_change_pct": round(100 * (float(Ya.mean()) / max(float(Yb.mean()), 1e-9) - 1), 2),
                            "px_darker_50pct": round(100 * float((ratio < 0.5).mean()), 3),
                            "px_brighter_2x": round(100 * float((ratio > 2).mean()), 3)}
        chk = {"detector": kind, "effect": eff, "buffer": buf, "on": a, "off": b, **{k: v for k, v in r.items() if k != "regions"},
               "top": r["regions"][:6]}
        res["checks"].append(chk)
        if not r["pass"]:
            key = "final" if buf == "final" else "compose"
            # Gate regions (below the floor) first, then the review signature regions.
            shown = [g for g in r["regions"] if g["qualified"] or g.get("signature")]
            fl = capture.FLOORS.get(eff) if kind == "hard_dark" else None
            for j, g in enumerate(shown[:CROPS_PER_DETECTOR - (buf != "final")]):
                y0, y1, x0, x1 = crop_window(g["bbox"], ratio.shape, focus=g.get("focus"))
                m = np.zeros(ratio.shape, bool)
                gy0, gy1, gx0, gx1 = g["bbox"]
                m[gy0:gy1, gx0:gx1] = True
                if kind == "hard_dark" and g.get("kind") == "energy" and emask is not None:
                    reg = emask.copy()
                elif kind == "hard_dark":
                    reg = ratio < 1.0 - det.T["dark_removed"]
                else:
                    reg = ratio > det.T["bright_ratio"].get(eff, 2)
                reg &= m
                name = f"{kind}_{eff}_{buf}_{j}.png"
                info = {k: v for k, v in g.items() if k not in ("bbox", "rank", "qualified", "focus")}
                tiles = [dsp(b, key)[y0:y1, x0:x1], dsp(a, key)[y0:y1, x0:x1], heat_ratio(ratio[y0:y1, x0:x1]),
                         outline(dsp(a, key)[y0:y1, x0:x1], reg[y0:y1, x0:x1])]
                labs = [f"{EFFECT_LABEL[eff]} off ({b})", f"on ({a})", "on/off (red darker, blue brighter)", "flagged"]
                if fl is not None and fl in data and data[fl][key if key == "final" else "compose"] is not None:
                    tiles.insert(2, dsp(fl, key)[y0:y1, x0:x1])
                    labs.insert(2, f"its light off ({fl}): the floor")
                sheet(tiles, labs, f"{meta['scene']} {kind} {eff} [{buf}] at x{x0}-{x1} y{y0}-{y1}: {info}", crops / name)
                res["crops"].append({"file": f"crops/{name}", "detector": kind, "effect": eff, "buffer": buf,
                                     "bbox": g["bbox"], "shape": list(ratio.shape), **info})
    res["contribution"] = contrib

    # ---- sun-shadow disagreement (rt_debug=2 trace)
    if "sun_dbg" in data:
        dif, src = fr["sun_dbg"].diffuse()
        if dif is not None:
            game, rt = np.clip(2 * dif[..., 0], 0, 1), np.clip(2 * dif[..., 1], 0, 1)
            # Blue: the visibility written into the mask (rt_sun_replace; older builds write 0).
            applied = np.clip(2 * dif[..., 2], 0, 1)
            if float(applied.max()) <= 0.0:
                applied = None
            sun_ratio = None
            if data["on0"]["Yc"] is not None and "sun_off" in data:
                sun_ratio = det.ratio_map(data["on0"]["Yc"], data["sun_off"]["Yc"], 2)[0]
            cls = fr["sun_dbg"].material_class()
            if cls is not None and cls.shape != game.shape:
                cls = None
            sd = det.sun_disagreement(game, rt, sun_ratio, cls, applied)
            gm = fr["off0"].sun_mask() if "off0" in data else None
            if gm is not None and gm.shape == game.shape:
                sd["extra"]["metrics"]["game_mask_vs_alloff_mad"] = round(float(np.abs(gm - game).mean()), 4)
            same = "sun_dbg" not in moved_self   # on0's lighting and ratios match this view
            if not same:
                sun_ratio = None
            for sub, r in sd.items():
                dname = "sun_replaced" if sub == "replaced" else f"sun_{sub}_casters"
                res["checks"].append({"detector": dname, "effect": "rt_sun_replace" if sub == "replaced" else "rt_shadows",
                                      "buffer": f"sun mask ({src})",
                                      "on": "sun_dbg", "off": "sun_dbg", **{k: v for k, v in r.items() if k != "regions"},
                                      "top": r["regions"][:6]})
                regs = r["regions"] if not r["pass"] else r["regions"][:1]
                for j, g in enumerate(regs[:CROPS_PER_DETECTOR]):
                    y0, y1, x0, x1 = crop_window(g["bbox"], game.shape)
                    blue = applied if applied is not None else np.zeros_like(game)
                    ov = np.stack([game, im.box(rt, 2), blue], -1)
                    name = f"sun_{sub}_{j}.png"
                    tiles = [ov[y0:y1, x0:x1]]
                    labs = ["red game mask, green RT, blue written (white all lit)"]
                    if same:
                        tiles.insert(0, dsp("on0", "compose")[y0:y1, x0:x1])
                        labs.insert(0, "all on (lighting)")
                        if sub != "replaced":
                            if sun_ratio is not None:
                                tiles.append(heat_ratio(sun_ratio[y0:y1, x0:x1]))
                                labs.append("sun term on/off")
                            if "sun_off" in data:
                                tiles.insert(0, dsp("sun_off", "compose")[y0:y1, x0:x1])
                                labs.insert(0, "RT sun off (lighting)")
                    info = {k: v for k, v in g.items() if k not in ("bbox", "rank", "qualified", "focus")}
                    sheet(tiles, labs, f"{meta['scene']} {dname} at x{x0}-{x1} y{y0}-{y1}: {info}"
                          + ("" if not r["pass"] else " (largest, below threshold)"), crops / name)
                    res["crops"].append({"file": f"crops/{name}", "detector": dname, "effect": "rt_shadows",
                                         "buffer": "sun mask", "bbox": g["bbox"], "shape": list(game.shape), **info})

    # ---- rt_sun_replace in-frame A/B (rt_debug=7 trace): the written mask against
    # min(game, traced) of the same pixel and frame; animation cannot fake it.
    if "sun_check" in data:
        dif, src = fr["sun_check"].diffuse()
        if dif is not None:
            view = np.clip(2 * dif, 0, 1)
            sc = det.sun_check(view)
            over = None
            if "sun_dbg" in data:
                dd, _ = fr["sun_dbg"].diffuse()
                if dd is not None and dd.shape == dif.shape:
                    over = np.clip(2 * dd, 0, 1)
            for sub, r in sc.items():
                res["checks"].append({"detector": f"sun_check_{sub}", "effect": "rt_sun_replace",
                                      "buffer": f"debug diffuse ({src})", "on": "sun_check", "off": "sun_check",
                                      **{k: v for k, v in r.items() if k != "regions"}, "top": r["regions"][:6]})
                # Every far region is for review; the edge ones are expected (largest two).
                regs = r["regions"][:CROPS_PER_DETECTOR] if sub != "edge" else r["regions"][:2]
                for j, g in enumerate(regs):
                    y0, y1, x0, x1 = crop_window(g["bbox"], view.shape[:2])
                    tiles = [view[y0:y1, x0:x1]]
                    labs = ["changed by the replace (yellow edge, red far, blue darker)"]
                    if over is not None:
                        tiles.append(over[y0:y1, x0:x1])
                        labs.append("next trace: red game, green RT, blue written")
                    if "sun_check" not in moved_self:
                        tiles.insert(0, dsp("on0", "compose")[y0:y1, x0:x1])
                        labs.insert(0, "all on (lighting)")
                    name = f"sun_check_{sub}_{j}.png"
                    info = {k: v for k, v in g.items() if k not in ("bbox", "rank", "qualified", "focus")}
                    sheet(tiles, labs, f"{meta['scene']} sun_check {sub} at x{x0}-{x1} y{y0}-{y1}: {info}", crops / name)
                    res["crops"].append({"file": f"crops/{name}", "detector": f"sun_check_{sub}",
                                         "effect": "rt_sun_replace", "buffer": "debug diffuse", "bbox": g["bbox"],
                                         "shape": list(view.shape[:2]), **info})

    # ---- SHaRC (--sharc). roofed_brightening: a review map (GI brightening inside asset-DB roofed
    # rooms, with the cache against without it); the physical checks follow it.
    interior = None
    if "sharc_roof" in traces:
        dif, src = fr["sharc_roof"].diffuse()
        need = ("sharc_refl_off", "refl_off", "gi_off")
        if dif is None:
            res["notes"].append("roofed_brightening: no debug diffuse dump in sharc_roof")
        elif any(n not in data or data[n]["Yc"] is None for n in need) or "sharc_roof" not in data:
            res["notes"].append("roofed_brightening: traces sharc_refl_off/refl_off/gi_off/sharc_roof missing or moved")
        else:
            roofed, outside, unknown = det.roof_mask(dif)
            yw, yb, yo = data["sharc_refl_off"]["Yc"], data["refl_off"]["Yc"], data["gi_off"]["Yc"]
            if roofed.shape != yw.shape:
                res["notes"].append(f"roofed_brightening: mask {roofed.shape} and lighting {yw.shape} differ")
            else:
                # Sunlit exterior: the game's sun mask (sun_dbg red = mask x 0.5) lit somewhere.
                # Interior: roofed and not itself lit by the game's sun. The volumes are padded
                # (1 m sideways, 3 m up) for the sun test, so they also cover sunlit exterior
                # walls and rock next to a building: in the second run every S8 region flagged
                # was such an exterior surface (RR speckle at 1.5-2.5x on 24-64 px).
                lit = None
                if "sun_dbg" in fr:
                    sd, _ = fr["sun_dbg"].diffuse()
                    if sd is not None and sd.shape[:2] == roofed.shape:
                        sun_px = np.clip(2 * sd[..., 0], 0, 1) > 0.1
                        lit = float((np.clip(2 * sd[..., 0], 0, 1) > 0.5).mean())
                        roofed = roofed & ~im.dilate(sun_px, 2)
                interior = roofed if lit is not None and lit > 0 else None
                r = det.roofed_brightening(yw, yb, yo, roofed, sigma("Yc"), sun_lit_frac=lit)
                ratio = r.pop("map")[1]
                r["metrics"].update(outside_permille=round(1000.0 * outside.mean(), 2),
                                    unknown_permille=round(1000.0 * unknown.mean(), 2))
                if not r["metrics"]["applies"]:
                    res["notes"].append("roofed_brightening: not applicable (too few roofed px, no sunlit px in the "
                                        "game's sun mask, or the level's roof volumes are unknown)")
                res["checks"].append({"detector": "roofed_brightening", "effect": "gi_sharc", "buffer": f"lighting ({src} mask)",
                                      "on": "sharc_refl_off", "off": "gi_off", **{k: v for k, v in r.items() if k != "regions"},
                                      "top": r["regions"][:6]})
                for j, g in enumerate(r["regions"][:CROPS_PER_DETECTOR]):
                    y0, y1, x0, x1 = crop_window(g["bbox"], ratio.shape)
                    mk = np.stack([outside, roofed, unknown], -1).astype(np.float32) * 0.6
                    name = f"roofed_brightening_{j}.png"
                    info = {k: v for k, v in g.items() if k not in ("bbox", "rank", "qualified", "focus")}
                    sheet([dsp("gi_off", "compose")[y0:y1, x0:x1], dsp("refl_off", "compose")[y0:y1, x0:x1],
                           dsp("sharc_refl_off", "compose")[y0:y1, x0:x1], heat_ratio(ratio[y0:y1, x0:x1]), mk[y0:y1, x0:x1]],
                          ["GI off", "GI, no cache", "GI with the cache", "with cache / GI off", "roofed (green)"],
                          f"{meta['scene']} roofed_brightening at x{x0}-{x1} y{y0}-{y1}: {info}", crops / name)
                    res["crops"].append({"file": f"crops/{name}", "detector": "roofed_brightening", "effect": "gi_sharc",
                                         "buffer": "lighting", "bbox": g["bbox"], "shape": list(ratio.shape), **info})

    # sharc_leak_cells: the share of the cache's GI contribution supplied by cells that lie behind
    # an occluder from the query point (sharc_debug=6, the rejection off for the measurement).
    if "sharc_leak" in traces:
        dif, src = fr["sharc_leak"].diffuse()
        if dif is None:
            res["notes"].append("sharc_leak_cells: no debug diffuse dump in sharc_leak")
        else:
            r = det.sharc_leak_cells(dif, interior)
            # The score comes from the GPU counters ("sharc stats ... leak test", the lines logged
            # with the rejection off): the debug-diffuse preview's tone mapping mixes the view's
            # channels (S7/S8, 2026-10-27: 63% "thin" in the view against 0.000% counted), so the
            # view only locates the regions.
            import re as _re
            lines = [l for l in meta.get("log_tail", []) if "leak test" in l and "reject_occluded 0" in l]
            if lines:
                m_ = _re.search(r"occluded cells ([\d.]+)%, thin ([\d.]+)%", lines[-1])
                h_ = _re.search(r"query point ([\d.]+)%", lines[-1])
                if m_:
                    r["metrics"]["view"] = {k: v for k, v in r["metrics"].items()}
                    r["metrics"]["counters"] = {"occluded_contribution": float(m_.group(1)) / 100.0,
                                                "thin_contribution": float(m_.group(2)) / 100.0,
                                                "occluded_hits": float(h_.group(1)) / 100.0 if h_ else None,
                                                "line": lines[-1][:200]}
                    r["score"] = float(m_.group(1)) / 100.0
                    r["pass"] = r["score"] == 0.0
            res["checks"].append({"detector": "sharc_leak_cells", "effect": "sharc", "buffer": f"debug diffuse ({src})",
                                  "on": "sharc_leak", "off": "sharc_leak", **{k: v for k, v in r.items() if k != "regions"},
                                  "top": r["regions"][:6]})
            for j, g in enumerate(r["regions"][:CROPS_PER_DETECTOR]):
                y0, y1, x0, x1 = crop_window(g["bbox"], dif.shape[:2])
                v = dif / max(float(np.percentile(dif.sum(-1), 99)), 1e-9)
                tiles, labs = [np.clip(v[y0:y1, x0:x1], 0, 1)], ["cache contribution: red occluded cell, green clean, blue thin"]
                if "sharc_leak" not in moved_self and "sharc_on0" in data:
                    tiles.insert(0, dsp("sharc_on0", "compose")[y0:y1, x0:x1])
                    labs.insert(0, "with the cache (lighting)")
                name = f"sharc_leak_cells_{j}.png"
                sheet(tiles, labs, f"{meta['scene']} sharc_leak_cells at x{x0}-{x1} y{y0}-{y1}: area {g['area']}", crops / name)
                res["crops"].append({"file": f"crops/{name}", "detector": "sharc_leak_cells", "effect": "sharc",
                                     "buffer": "debug diffuse", "bbox": g["bbox"], "shape": list(dif.shape[:2]), "area": g["area"]})

    # sharc_fine_reference: the cache's coarse cells against its own leak-free limit, a grid with
    # cells sharc_fine_scale times smaller fed by the same injection (the sharc_leak trace,
    # sharc_fine_check=1). Per cache hit with both entries: coarse - fine luminance; the GPU logs
    # the mean and its standard error over 300 frames. Production uses the clean cells (occluded
    # ones are rejected): it fails if their mean excess is above one measured standard error.
    # The SHaRC gates of one scene form one test family (sharc_fine_reference, sharc_reference on the
    # interior): each runs at ALPHA_FW / 2 (Bonferroni), z = thresholds.z_one_sided(2).
    z_sharc = th.z_one_sided(2)
    if "sharc_leak" in traces:
        import re as _re
        fine = {}
        for l in meta.get("log_tail", []):
            m_ = _re.search(r"fine-cell reference \(cells ([\d.]+)x smaller\), (clean|occluded) cells: ([\d.]+) pairs/frame, "
                            r"coarse - fine luminance ([+-][\d.]+) \+- ([\d.]+) \(1 SE; ([+-][\d.]+)% of the fine ([\d.]+)\)", l)
            if m_:
                fine[m_.group(2)] = {"scale": float(m_.group(1)), "pairs_per_frame": float(m_.group(3)),
                                     "mean": float(m_.group(4)), "se": float(m_.group(5)),
                                     "mean_pct_of_fine": float(m_.group(6)), "fine_mean": float(m_.group(7))}
        if "clean" in fine:
            c = fine["clean"]
            res["checks"].append({"detector": "sharc_fine_reference", "effect": "sharc", "buffer": "GPU counters (sharc_leak)",
                                  "on": "sharc_leak", "off": "sharc_leak", "score": c["mean"], "threshold": round(z_sharc * c["se"], 6),
                                  "pass": c["mean"] <= z_sharc * c["se"],
                                  "unit": f"coarse - fine luminance per cache hit (clean cells) against z x SE (z {z_sharc:.3f}, "
                                          f"ALPHA_FW {th.ALPHA_FW} / 2)",
                                  "metrics": dict(fine, z=round(z_sharc, 3))})
        else:
            res["notes"].append("sharc_fine_reference: no 'fine-cell reference' line in the log (sharc_fine_check did not run)")

    # sharc_reference: the cache's lighting against its physical reference (no cache, long rays,
    # 8 per pixel), with tolerances from the traces' own per-pixel noise. The gate is on the roofed
    # interior (sharc_roof mask, not lit by the game's sun); the whole frame is reported for review.
    cs = sorted(n for n in data if n.startswith("sharc_on") and data[n]["Yc"] is not None)
    rs = sorted(n for n in data if n.startswith("sref") and data[n]["Yc"] is not None)
    if rs:
        if len(cs) < 2 or len(rs) < 2:
            res["notes"].append(f"sharc_reference: needs 2+ traces each (cache {len(cs)}, reference {len(rs)})")
        else:
            ys_c, ys_r = [data[n]["Yc"] for n in cs], [data[n]["Yc"] for n in rs]
            whole = np.ones(ys_c[0].shape, bool)
            for scope, m in (("interior", interior), ("frame", whole)):
                if m is None or m.shape != whole.shape or not m.any():
                    res["notes"].append(f"sharc_reference ({scope}): no roofed interior with a sunlit exterior in view")
                    continue
                r = det.sharc_reference(ys_c, ys_r, m, z=z_sharc)
                z = r.pop("map")[1]
                if scope == "frame":
                    r["gate"] = False
                res["checks"].append({"detector": "sharc_reference", "effect": f"sharc ({scope})", "buffer": "lighting",
                                      "on": "+".join(cs), "off": "+".join(rs), **{k: v for k, v in r.items() if k != "regions"},
                                      "top": r["regions"][:6]})
                if scope != "interior" or r["pass"]:
                    continue
                for j, g in enumerate(r["regions"][:CROPS_PER_DETECTOR]):
                    y0, y1, x0, x1 = crop_window(g["bbox"], z.shape)
                    name = f"sharc_reference_{j}.png"
                    sheet([dsp(rs[0], "compose")[y0:y1, x0:x1], dsp(cs[0], "compose")[y0:y1, x0:x1],
                           heat_ratio(np.exp2(np.clip(z[y0:y1, x0:x1], -2, 2)))],
                          ["reference (no cache, long rays, 8 spp)", "with the cache", "difference in sigma_d (blue: cache brighter)"],
                          f"{meta['scene']} sharc_reference at x{x0}-{x1} y{y0}-{y1}: {g['area']} px, {g['excess_sigmas']} sigma",
                          crops / name)
                    res["crops"].append({"file": f"crops/{name}", "detector": "sharc_reference", "effect": "sharc",
                                         "buffer": "lighting", "bbox": g["bbox"], "shape": list(z.shape), "area": g["area"]})

    # ---- geometry in front (rt_debug=8, tlas* traces): alpha-tested TLAS geometry in front of the
    # raster surface beyond the derived depth tolerance and k sigma (detectors.tlas_front).
    if len(tlas_set) >= 2:
        views = []
        for n in tlas_set:
            dif, src = fr[n].diffuse()
            if dif is not None:
                views.append(np.clip(2 * dif, 0, 1))
        shifts = [det.view_shift(fr[tlas_set[0]].albedo(), fr[n].albedo())[:2] for n in tlas_set[1:]
                  if fr[n].albedo() is not None and fr[tlas_set[0]].albedo() is not None]
        if any(max(abs(c) for c in s_) >= th.JITTER_PX for s_ in shifts):
            res["notes"].append("tlas_front: the tlas traces show different views; not evaluated")
        elif len(views) >= 2 and all(v.shape == views[0].shape for v in views):
            raw_dump = any(fr[n].is_raw("compose") for n in tlas_set)
            tf, lmean = det.tlas_front(views, preview=not raw_dump)
            for sub, r in tf.items():
                res["checks"].append({"detector": f"tlas_front_{sub}", "effect": "all_rt", "buffer": f"debug diffuse ({src})",
                                      "on": "+".join(tlas_set), "off": "raster depth",
                                      **{k: v for k, v in r.items() if k != "regions"}, "top": r["regions"][:6]})
                for j, g in enumerate(r["regions"][:CROPS_PER_DETECTOR]):
                    y0, y1, x0, x1 = crop_window(g["bbox"], lmean.shape)
                    tiles = [heat_scalar(lmean[y0:y1, x0:x1], 8.0), views[0][y0:y1, x0:x1]]
                    labs = ["log2(in front / tolerance), mean", "R in front, G 1 alpha / 0.5 opaque"]
                    if "on0" in data and tlas_set[0] not in moved_self and data["on0"]["compose"] is not None \
                            and data["on0"]["compose"].shape[:2] == lmean.shape:
                        tiles.insert(0, dsp("on0", "compose")[y0:y1, x0:x1])
                        labs.insert(0, "all on (lighting)")
                    name = f"tlas_front_{sub}_{j}.png"
                    info = {k: v for k, v in g.items() if k not in ("bbox", "rank", "qualified", "focus")}
                    sheet(tiles, labs, f"{meta['scene']} tlas_front {sub} at x{x0}-{x1} y{y0}-{y1}: {info}", crops / name)
                    res["crops"].append({"file": f"crops/{name}", "detector": f"tlas_front_{sub}", "effect": "all_rt",
                                         "buffer": "debug diffuse", "bbox": g["bbox"], "shape": list(lmean.shape), **info})

    # ---- non-finite values
    res["checks"].append(nonfinite_check(traces))

    # ---- temporal stability
    # Sets: on* (all on), off* (all RT off), nogi* (all on but the GI neutral: --temporal-gi).
    nogi_set = [n for n in data if n.startswith("nogi")]
    nosun_set = [n for n in data if n.startswith("nosun")]   # --temporal-sun
    if len(on_set) >= 2 and len(off_set) >= 2:
        # Scene motion in any set (geometry or the game's own shadows moved) is excluded.
        shape = data["on0"]["code"].shape[:2]
        sets = [s for s in (on_set, off_set, nogi_set, nosun_set) if len(s) >= 2]
        moving = np.zeros(shape, bool)
        for s in sets:
            moving |= det.animated([fr[n].albedo() for n in s], [fr[n].sun_mask() for n in s], shape,
                                   [fr[n].normal() for n in s])
        pairs = [("all_rt", off_set, "all RT off")]
        if len(nogi_set) >= 2:
            pairs.append(("gi", nogi_set, "GI neutral (gi_strength=0 gi_ao=0)"))
        if len(nosun_set) >= 2:
            pairs.append(("rt_shadows", nosun_set, "RT sun off (rt_shadows=0)"))
        for eff, base, base_label in pairs:
            r = det.temporal([data[n]["code"] for n in on_set], [data[n]["code"] for n in base], moving)
            s_on = r.pop("map")[1]
            res["checks"].append({"detector": "flicker", "effect": eff, "buffer": "final (PQ code), static px",
                                  "on": "+".join(on_set), "off": "+".join(base),
                                  **{k: v for k, v in r.items() if k != "regions"}, "top": r["regions"][:6]})
            if r["pass"]:
                continue
            vmax = float(np.percentile(s_on, 99.5)) + 1e-6
            s_base = np.stack([lum2020(data[n]["code"]) for n in base]).std(axis=0)
            for j, g in enumerate(r["regions"][:CROPS_PER_DETECTOR]):
                y0, y1, x0, x1 = crop_window(g["bbox"], s_on.shape)
                name = f"flicker_{j}.png" if eff == "all_rt" else f"flicker_{eff}_{j}.png"
                info = {k: v for k, v in g.items() if k not in ("bbox", "rank", "qualified", "focus")}
                sheet([dsp("on0", "final")[y0:y1, x0:x1], heat_scalar(s_on[y0:y1, x0:x1], vmax),
                       heat_scalar(s_base[y0:y1, x0:x1], vmax), moving[y0:y1, x0:x1].astype(np.float32) * 0.5],
                      ["all on", f"temporal std, all on ({len(on_set)} frames)", f"temporal std, {base_label}",
                       "scene motion (excluded)"],
                      f"{meta['scene']} flicker ({eff}) at x{x0}-{x1} y{y0}-{y1}: {info}", crops / name)
                res["crops"].append({"file": f"crops/{name}", "detector": "flicker", "effect": eff, "buffer": "final",
                                     "bbox": g["bbox"], "shape": list(s_on.shape), **info})

    else:
        res.setdefault("invalid", []).append("same-view temporal comparison requires 2 ON and 2 OFF captures")
        res["run_ok"] = False

    # ---- reference (optional)
    if "ref" in data:
        a, ref = dsp("on0", "final"), dsp("ref", "final")
        # Rank test against the measured noise (docs/QA.md "Thresholds and their derivation"):
        # FLIP of the reference against every all-on frame, and of every pair of all-on frames
        # (RR noise and animation). If the reference were just another sample of the same image,
        # the test values would be the largest of all with probability 1 / C(n_t + n_n, n_t)
        # (exchangeable values; 0.05 = ALPHA_FW with three all-on frames, and conservative since
        # the reference is less noisy). It fails only when every test value exceeds every null
        # value and that probability is <= ALPHA_FW; with fewer frames it is reported, not gated.
        ons = sorted(n for n in on_set if data[n]["final"] is not None)
        pairs = [(x, y) for i, x in enumerate(ons) for y in ons[i + 1:]]
        jobs_f = {("ref", n): pool.submit(flipmetric.flip, ref, dsp(n, "final")) for n in ons}
        jobs_f.update({p: pool.submit(flipmetric.flip, dsp(p[0], "final"), dsp(p[1], "final")) for p in pairs})
        fm = {k: f.result() for k, f in jobs_f.items()}
        fmap = fm[("ref", "on0")] if ("ref", "on0") in fm else flipmetric.flip(ref, a)
        test = [float(fm[("ref", n)].mean()) for n in ons]
        null = [float(fm[p].mean()) for p in pairs]
        mean = float(fmap.mean())
        alpha = 1.0 / math.comb(len(test) + len(null), len(test)) if test and null else 1.0
        score = (min(test) - max(null)) if test and null else 0.0
        gated = alpha <= th.ALPHA_FW
        r = {"detector": "reference", "effect": "all_rt", "buffer": "final", "on": "+".join(ons), "off": "ref",
             "score": round(score, 4), "threshold": 0.0, "gate": gated, "pass": score <= 0.0,
             "unit": flipmetric.NAME + ": min FLIP(ref, on_i) - max FLIP(on_i, on_j)",
             "metrics": {"mean": round(mean, 4), "p99": round(float(np.percentile(fmap, 99)), 4),
                         "flip_ref_on": [round(v, 4) for v in test], "flip_on_on": [round(v, 4) for v in null],
                         "false_alarm_p": round(alpha, 4),
                         "noise_floor_on0_vs_on1": round(null[0], 4) if null else None,
                         "psnr_db": round(float(-10 * np.log10(max(np.mean((a - ref) ** 2), 1e-12))), 2),
                         "reference": "gi_rr_rays=8, ls_samples=2, RR on, same view"}}
        if not gated:
            res["notes"].append(f"reference: {len(ons)} all-on frames give a false-alarm probability of {alpha:.2f} "
                                f"> {th.ALPHA_FW}; reported for review (use --temporal 3 or more)")
        # Crops (review): the largest regions of high FLIP error.
        m = im.opening(im.box(fmap, 2) > 0.35, 2)
        lab, n = im.label(m)
        regs = sorted(im.regions(lab, n, 400), key=lambda t: -t[1])[:2]
        for j, (_, area, bb) in enumerate(regs):
            y0, y1, x0, x1 = crop_window(bb, fmap.shape)
            name = f"reference_{j}.png"
            sheet([ref[y0:y1, x0:x1], a[y0:y1, x0:x1], heat_scalar(fmap[y0:y1, x0:x1], 1.0)],
                  ["reference (8 GI rays)", "all on (1 ray)", "FLIP error"],
                  f"{meta['scene']} reference difference at x{x0}-{x1} y{y0}-{y1}, {area} px", crops / name)
            res["crops"].append({"file": f"crops/{name}", "detector": "reference", "effect": "all_rt", "buffer": "final",
                                 "bbox": bb, "shape": list(fmap.shape), "area": area})
        res["checks"].append(r)

    # ---- overview: the all-on frame with every cropped region boxed
    ov = to_img(dsp("on0", "final"))
    W = 1280
    s = W / ov.width
    ov = ov.resize((W, int(ov.height * s)))
    dr = ImageDraw.Draw(ov)
    for i, c in enumerate(res["crops"]):
        y0, y1, x0, x1 = c["bbox"]
        k = W / c["shape"][1]
        col = (255, 0, 255) if c["detector"] == "hard_dark" else (255, 200, 0) if c["detector"].startswith("sun") else (0, 200, 255)
        dr.rectangle([x0 * k - 2, y0 * k - 2, x1 * k + 2, y1 * k + 2], outline=col, width=2)
        dr.text((x0 * k, max(0, y0 * k - 12)), str(i + 1), fill=col)
    ov.save(d / "overview.jpg", quality=85)
    res["analysis_s"] = round(time.time() - t0, 1)
    res["summary"] = summarize(res)
    (d / "result.json").write_text(json.dumps(res, indent=1, default=_json))
    return res


def _json(o):
    if isinstance(o, (np.integer,)):
        return int(o)
    if isinstance(o, (np.floating,)):
        return float(o)
    return str(o)


def summarize(res):
    fails = [c for c in res["checks"] if not c["pass"] and c.get("gate", True)]
    warns = [c for c in res["checks"] if not c["pass"] and not c.get("gate", True)]
    if res.get("invalid"):
        head = "INVALID: " + "; ".join(res["invalid"])
    elif not res["run_ok"]:
        head = "RUN INCOMPLETE"
    else:
        head = "FAIL" if fails else "PASS"
    parts = []
    by = {}
    for c in fails:
        by.setdefault(c["detector"], []).append(c)
    for kind, cs in by.items():
        if kind in ("hard_dark", "brightening"):
            effs = {}
            for c in cs:
                effs.setdefault(c["effect"], []).append(f"{c['buffer']} {c['score']}‰")
            parts.append(f"{kind.replace('_', '-')}: " + "; ".join(f"{e} ({', '.join(v)})" for e, v in effs.items()))
        elif kind == "flicker":
            for c in cs:
                m = c["metrics"]
                parts.append(f"flicker {c['effect']}{' INCONCLUSIVE (too much scene motion)' if m.get('inconclusive') else ''}: mean std excess {c['score']} PQ "
                             f"(limit {c['threshold']}: one 10-bit step; ratio {m.get('ratio')}), excess area "
                             f"{m['excess_area']}‰ (limit {m['excess_threshold']}; scene motion "
                             f"{100 * m.get('animated_frac', 0):.1f}% excluded, unmasked "
                             f"{m.get('unmasked', {}).get('excess_area', '?')}‰)")
        else:
            c = cs[0]
            parts.append(f"{kind} {c['score']} (> {c['threshold']})")
    for c in warns:
        eff = f" {c['effect']}" if c.get("effect") else ""
        lim = f" (> {c['threshold']})" if c.get("threshold") is not None else ""
        parts.append(f"review {c['detector']}{eff} {c['score']}{lim}")
    passes = [c["detector"] for c in res["checks"] if c["pass"]]
    tail = f" | ok: {', '.join(sorted(set(passes) - set(by)))}" if passes else ""
    # A PASS says what it did not check: "warp not evaluated: no usable RR matrices" alone in the HTML was read as a pass.
    missing = [n for n in res.get("notes", []) if any(w in n for w in ("not evaluated", "missing", "no debug", "needs 2+", "did not run"))]
    tail += f" | NOT EVALUATED: {'; '.join(missing)}" if missing else ""
    return f"{res['scene']} {res['save']}: {head}" + (" - " + " | ".join(parts) if parts else "") + tail


def passed(results):
    """Every scene analysed, valid and without a failed gate (the exit code of `python -m scripts.qa`)."""
    return bool(results) and all(r.get("run_ok") and not r.get("invalid") and not r.get("error")
                                 and all(c["pass"] or not c.get("gate", True) for c in r.get("checks", [])) for r in results)


# ---------------------------------------------------------------- report
CSS = """body{font:14px system-ui,sans-serif;margin:16px;background:#111;color:#ddd}
table{border-collapse:collapse;margin:8px 0}td,th{border:1px solid #444;padding:3px 6px;font-size:12px;vertical-align:top}
.p{color:#6c6}.w{color:#fc4}.f{color:#f55;font-weight:bold}img{max-width:100%;display:block;margin:6px 0}
code{color:#fc8}h2{border-top:1px solid #555;padding-top:12px}.sum{font-family:monospace;white-space:pre-wrap}"""


def write_report(results, out: Path, wall_s):
    rows = []
    for r in results:
        sc = r["scene"]
        rows.append(f"<h2 id='{sc}'>{sc} {html.escape(r['save'])}</h2><p class='sum'>{html.escape(r.get('summary', 'RUN INCOMPLETE'))}</p>")
        rows.append(f"<p>Traces: {', '.join(r['traces'])}. Game run {r.get('run_s')} s{'' if r.get('exclusive', True) else ' (shared run: not a timing)'}, analysis {r.get('analysis_s')} s.</p>")
        if r.get("notes"):
            rows.append("<p>Notes: " + html.escape("; ".join(r["notes"])) + "</p>")
        for l in r.get("log", []):
            rows.append(f"<p><code>{html.escape(l)}</code></p>")
        rows.append(f"<img src='{sc}/overview.jpg' alt='overview'>")
        if r.get("contribution"):
            rows.append("<table><tr><th>effect</th><th>mean luminance change</th><th>px darker &gt;50%</th><th>px brighter &gt;2x</th></tr>")
            for e, c in r["contribution"].items():
                rows.append(f"<tr><td>{e}</td><td>{c['mean_change_pct']:+.2f}%</td><td>{c['px_darker_50pct']}%</td><td>{c['px_brighter_2x']}%</td></tr>")
            rows.append("</table>")
        rows.append("<table><tr><th>detector</th><th>effect</th><th>buffer</th><th>score</th><th>threshold</th><th>result</th><th>metrics</th></tr>")
        for c in r["checks"]:
            ok = ("<span class='p'>pass</span>" if c["pass"] else "<span class='f'>FAIL</span>" if c.get("gate", True)
                  else "<span class='w'>warn</span>")
            met = html.escape(json.dumps(c.get("metrics", {}), default=_json))[:400]
            rows.append(f"<tr><td>{c['detector']}</td><td>{c['effect']}</td><td>{html.escape(c['buffer'])}</td><td>{c['score']} "
                        f"{html.escape(c.get('unit', ''))}</td><td>{'review' if c.get('threshold') is None else c['threshold']}</td>"
                        f"<td>{ok}</td><td>{met}</td></tr>")
        rows.append("</table>")
        for i, c in enumerate(r["crops"]):
            info = {k: v for k, v in c.items() if k not in ("file", "shape")}
            rows.append(f"<p>{i + 1}. <code>{html.escape(json.dumps(info, default=_json))}</code></p>"
                        f"<img src='{sc}/{c['file']}' alt='crop'>")
    sums = "\n".join(html.escape(r.get("summary", "RUN INCOMPLETE")) for r in results)
    doc = (f"<!doctype html><html><head><meta charset='utf-8'><title>BG3RTX QA</title><style>{CSS}</style></head><body>"
           f"<h1>BG3RTX image-quality QA</h1><p>{time.strftime('%Y-%m-%d %H:%M')}, {len(results)} scene(s), "
           f"{wall_s:.0f} s analysis. Thresholds: <code>{html.escape(json.dumps(det.T))}</code>. "
           f"Perceptual metric: {flipmetric.NAME}. Rules: docs/QA.md.</p><p class='sum'>{sums}</p>"
           + "".join(rows) + "</body></html>")
    (out / "report.html").write_text(doc, encoding="utf-8")


def prune(d: Path):
    """Disk hygiene: keep crops, overview, result.json, run metadata; drop raw dumps."""
    shutil.rmtree(d / "raw", ignore_errors=True)
    ar = d / "auto-run.out"
    if ar.exists():
        lines = ar.read_text(errors="replace").splitlines()
        ar.write_text("\n".join(lines[-150:]))


def analyze_all(dirs, out: Path, keep_raw=False):
    t0 = time.time()
    results = []
    with ThreadPoolExecutor(max_workers=8) as pool:
        for i, d in enumerate(dirs):
            if len(dirs) > 1:   # several scenes: say which one, with the ETA from the scenes done
                el = time.time() - t0
                eta = f", ETA {el / i * (len(dirs) - i):.0f} s" if i else ""
                print(f"analysing {d.name} ({i + 1}/{len(dirs)}, {el:.0f} s elapsed{eta})", flush=True)
            if not (d / "raw").exists():
                if (d / "result.json").exists():
                    results.append(json.loads((d / "result.json").read_text()))
                    continue
                print(f"{d}: no raw captures; validating missing evidence")
            r = analyze_scene(d, pool)
            results.append(r)
            # A scene whose run stalled or moved has no summary, only an error.
            print(r.get("summary") or f"{d.name}: {r.get('error', r)}", flush=True)
            if not keep_raw:
                prune(d)
    wall = time.time() - t0
    write_report(results, out, wall)
    (out / "summary.json").write_text(json.dumps([{"scene": r["scene"], "summary": r.get("summary", "RUN INCOMPLETE")} for r in results], indent=1))
    print(f"report: {out / 'report.html'} ({wall:.0f} s analysis)")
    return passed(results)
