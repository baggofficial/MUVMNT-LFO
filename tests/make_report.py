#!/usr/bin/env python3
"""Builds one HTML page of pictures from what LfoAudioTest writes when LFO_PLOTS_DIR is set.
   Usage: LFO_PLOTS_DIR=out ./LfoAudioTest && python3 tests/make_report.py out [svg_dir]   (standard library only)"""
import base64, csv, os, sys

D = sys.argv[1] if len(sys.argv) > 1 else "."
SAVE_DIR = sys.argv[2] if len(sys.argv) > 2 else None   # optional: also write standalone SVG charts here (for the README)
if SAVE_DIR: os.makedirs(SAVE_DIR, exist_ok=True)
BG, GRID, TXT = "#16212c", "#2a3a4a", "#9ab"
COL = ["#6cf", "#fc6", "#f66", "#9e6", "#c9f", "#f9c"]

def rows(name):
    with open(os.path.join(D, name)) as f:
        return list(csv.DictReader(f))

def info(name):
    r = rows(name + ".info")[0]
    return {k: float(v) for k, v in r.items()}

def chart(series, xkey, xmin, xmax, ymin, ymax, title, xlabel, ylabel, log=False, w=900, h=300, vlines=(), hlines=(), note="", step=False, save=None):
    import math
    L, R, T, B = 56, 14, 22, 34
    def X(x):
        if log:
            return L + (math.log10(max(x, 1e-9)) - math.log10(xmin)) / (math.log10(xmax) - math.log10(xmin)) * (w - L - R)
        return L + (x - xmin) / (xmax - xmin) * (w - L - R)
    def Y(y):
        return T + (1 - (min(max(y, ymin), ymax) - ymin) / (ymax - ymin)) * (h - T - B)
    g = []
    n = 5
    for i in range(n + 1):
        v = ymin + (ymax - ymin) * i / n
        g.append(f'<line x1="{L}" x2="{w-R}" y1="{Y(v):.1f}" y2="{Y(v):.1f}" stroke="{GRID}"/><text x="4" y="{Y(v)+4:.1f}" fill="{TXT}" font-size="11">{v:g}</text>')
    if log:
        for v in (20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000):
            if xmin <= v <= xmax:
                g.append(f'<line y1="{T}" y2="{h-B}" x1="{X(v):.1f}" x2="{X(v):.1f}" stroke="{GRID}"/><text x="{X(v)-12:.1f}" y="{h-18}" fill="{TXT}" font-size="11">{v if v<1000 else str(v//1000)+"k"}</text>')
    else:
        import math as _m
        span = xmax - xmin
        raw = span / 8
        mag = 10 ** _m.floor(_m.log10(raw))
        stepv = next(m * mag for m in (1, 2, 5, 10) if m * mag >= raw)
        v = _m.ceil(xmin / stepv) * stepv
        while v <= xmax + 1e-9:
            g.append(f'<line y1="{T}" y2="{h-B}" x1="{X(v):.1f}" x2="{X(v):.1f}" stroke="{GRID}"/><text x="{X(v)-10:.1f}" y="{h-18}" fill="{TXT}" font-size="11">{v:g}</text>')
            v += stepv
    for v, lab, c in vlines:
        g.append(f'<line y1="{T}" y2="{h-B}" x1="{X(v):.1f}" x2="{X(v):.1f}" stroke="{c}" stroke-dasharray="4 3"/><text x="{X(v)+4:.1f}" y="{T+12}" fill="{c}" font-size="11">{lab}</text>')
    for v, lab, c in hlines:
        g.append(f'<line x1="{L}" x2="{w-R}" y1="{Y(v):.1f}" y2="{Y(v):.1f}" stroke="{c}" stroke-dasharray="4 3"/><text x="{L+4}" y="{Y(v)-4:.1f}" fill="{c}" font-size="11">{lab}</text>')
    leg = []
    for i, (name, data, c) in enumerate(series):
        pts = []
        for x, y in data:
            if xmin <= x <= xmax:
                if step and pts:
                    pts.append(f"{X(x):.1f},{pts[-1].split(',')[1]}")
                pts.append(f"{X(x):.1f},{Y(y):.1f}")
        g.append(f'<polyline fill="none" stroke="{c}" stroke-width="1.6" points="{" ".join(pts)}"/>')
        leg.append(f'<span style="color:{c}">&#9632;</span> {name}')
    g.append(f'<text x="{w/2-30:.0f}" y="{h-3}" fill="{TXT}" font-size="11">{xlabel}</text>')
    g.append(f'<text x="{L}" y="13" fill="{TXT}" font-size="11">{ylabel}</text>')
    if save and SAVE_DIR:   # a standalone SVG for the README: the same chart with its title and legend inside
        head = "".join(f'<text x="{L + 170 * i}" y="44" fill="{c}" font-size="12">&#9632; {n}</text>' for i, (n, _, c) in enumerate(series))
        svg = (f'<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h + 52}" viewBox="0 0 {w} {h + 52}" font-family="sans-serif">'
               f'<rect width="{w}" height="{h + 52}" fill="{BG}"/><text x="{L}" y="20" fill="#dde" font-size="15" font-weight="bold">{title}</text>{head}'
               f'<g transform="translate(0,52)">{"".join(g)}</g></svg>')
        open(os.path.join(SAVE_DIR, save + ".svg"), "w").write(svg)
    return f'<h3>{title}</h3><div class="leg">{" &nbsp; ".join(leg)}</div><svg width="{w}" height="{h}" style="background:{BG}">{"".join(g)}</svg>' + (f'<p class="note">{note}</p>' if note else "")

def col(rs, xk, yk):
    return [(float(r[xk]), float(r[yk])) for r in rs]

def img(f):
    return "data:image/png;base64," + base64.b64encode(open(os.path.join(D, f), "rb").read()).decode()

out = []
out.append("<h1>MUVMNT LFO: measurements</h1><p>Everything here is measured on the real plugin code by the test program, at 48 kHz unless it says otherwise. Run <code>LFO_PLOTS_DIR=out ./LfoAudioTest</code> and then <code>python3 tests/make_report.py out</code> to make it again.</p>")

# sweep + tone
out.append("<h2>Sweep and tone: distortion and aliasing</h2><p>A sweep from 20 Hz to 22 kHz through the plugin (Multiband, flat curves). Time runs left to right, frequency bottom to top, colour is level. A clean plugin is one diagonal line.</p>")
for f, t in (("sweep_neutral.png", "Neutral (clipper off)"), ("sweep_soft.png", "Soft clipper, 1 dB over the ceiling"), ("sweep_hard.png", "Hard clipper, 1 dB over the ceiling")):
    if os.path.exists(os.path.join(D, f)):
        out.append(f'<h3>{t}</h3><img src="{img(f)}" width="900">')
out.append("<p class='note'>The extra lines in the clipper pictures are harmonics. The ones that bend back down at the top are aliasing: the clipper does not oversample.</p>")
tone = rows("tone_spectra.csv")
out.append(chart([("neutral", col(tone, "hz", "neutral_db"), COL[0])], "hz", 0, 24000, -160, 0, "10 kHz tone, neutral", "Hz", "dB", save="m-tone-neutral", note="Only the tone, with a floor near -150 dB (the limit of 32-bit audio)."))
out.append(chart([("soft clipper", col(tone, "hz", "soft_db"), COL[1]), ("hard clipper", col(tone, "hz", "hard_db"), COL[2])], "hz", 0, 24000, -160, 0, "10 kHz tone, soft and hard clipper 1 dB over the ceiling", "Hz", "dB", save="m-tone-clipper", note="The peaks besides the tone are aliasing."))

# 1 kick start
out.append("<h2>1. Kick start: the sound is gone before the kick is heard</h2><p>The first milliseconds of a kick. The sound is a constant, so its level out is exactly the gain the curve gives it. Without Pre-duck the detector finds the kick a moment late and the sound leaks through; with the recommended Pre-duck the sound is held back a few milliseconds (the plugin tells the DAW, which makes up for it), so the gain is already at zero when the kick's first sample arrives. The red line is hidden behind it where they match.</p>")
for shape, name in ((0, "Click + body kick"), (4, "Click first, body 4 ms later")):
    rs = rows(f"kickstart_{shape}.csv"); inf = info(f"kickstart_{shape}.csv")
    out.append(chart([("kick (sidechain)", col(rs, "t_ms", "kick"), COL[3]), ("sound level, with Pre-duck", col(rs, "t_ms", "gain_preduck"), COL[0]), ("sound level, no Pre-duck", col(rs, "t_ms", "gain_no_preduck"), COL[2])],
                     "t_ms", -1 if shape == 0 else -3, 3 if shape == 0 else 12, -1, 1, f"{name}", "ms from the first sample of the kick", "kick (green) and how loud the sound is (1 = full, 0 = silent)", save=f"m-kickstart-{shape}", vlines=[(0, "kick starts", TXT), (inf["lag_ms"], f"found {inf['lag_ms']:.2f} ms in: red sound cut off here", COL[2])], hlines=[(0, "", GRID)],
                     note=f"Without Pre-duck (red) the sound plays at full level until the kick is found, {inf['lag_ms']:.2f} ms after it starts. With the recommended Pre-duck of {inf['preduck_ms']:.1f} ms (blue) the sound is held back by that much (the DAW makes up the delay), so it is already silent when the kick starts."))

# 2 crossover
out.append("<h2>2. Crossover and Linear phase</h2><p>The low and high band of a split at 200 Hz for every slope, and their sum (which is a flat line, so the bands add back to the original level).</p>")
cr = rows("crossover.csv")
for sl, lab in enumerate(("6", "12", "24", "48", "72", "96")):
    pass
slopes = sorted({int(float(r["slope_db"])) for r in cr})
names = ["6 dB", "12 dB", "24 dB", "48 dB", "72 dB", "96 dB"]
ser = []
for sl in slopes:
    rr = [r for r in cr if int(float(r["slope_db"])) == sl]
    ser.append((names[sl] + " low", col(rr, "hz", "low_db"), COL[sl % 6]))
    ser.append((names[sl] + " high", col(rr, "hz", "high_db"), COL[sl % 6]))
out.append(chart(ser, "hz", 20, 20000, -80, 6, "Low and high band, split at 200 Hz", "Hz", "dB", log=True, save="m-crossover-bands", vlines=[(200, "200 Hz", TXT)], hlines=[(-3, "-3 dB", GRID)]))
ser = [(names[sl] + " sum", [(float(r["hz"]), float(r["sum_db"])) for r in cr if int(float(r["slope_db"])) == sl], COL[sl % 6]) for sl in slopes]
out.append(chart(ser, "hz", 20, 20000, -3, 3, "Low + high added together (zoomed on 0 dB)", "Hz", "dB", log=True, note="Flat: the split loses nothing. (Crossover mode shifts phase, not level.)"))
im = rows("impulse.csv")
out.append(chart([("Crossover", col(im, "t_ms", "crossover"), COL[2]), ("Linear phase", col(im, "t_ms", "linear_phase"), COL[0])], "t_ms", float(im[0]["t_ms"]), float(im[-1]["t_ms"]), -0.4, 1.1, "Impulse through the plugin, flat curves", "ms after the click went in", "level", save="m-impulse",
                 note="Crossover keeps the click at once but smears its phase. Linear phase delays everything by the same amount (shown as the single spike) and does not change the shape of it."))

# 3 spectral duck
out.append("<h2>3. Spectral duck</h2><p>A saw wave under a kick. Spectral duck cuts the frequencies the kick is made of and leaves the rest.</p>")
sp = rows("spectralduck_spectrum.csv")
out.append(chart([("Spectral duck off", col(sp, "hz", "off_db"), COL[3]), ("Spectral duck 100%", col(sp, "hz", "on_db"), COL[0])], "hz", 20, 1200, -80, 0, "Spectrum of the saw, 30 to 330 ms after the kick", "Hz", "dB", log=True, save="m-spectral-duck-spectrum", note="Each peak is a harmonic. The low ones, where the kick is, are cut; the higher ones are left alone."))
st = rows("spectralduck_time.csv")
out.append(chart([("Length 100 ms", col(st, "t_ms", "len100"), COL[2]), ("Length 250 ms", col(st, "t_ms", "len250"), COL[1]), ("Length 500 ms", col(st, "t_ms", "len500"), COL[0])], "t_ms", 0, 700, -40, 3, "How loud the saw is after the kick, against uncut", "ms after the kick", "dB", save="m-spectral-duck-length", hlines=[(0, "uncut", GRID)], note="Each Length sets how long the cut lasts before the sound is back at full level."))

# 5 trigger
out.append("<h2>5. Trigger detection</h2><p>What the detector hears and when it fires. Threshold is -24 dB (the dashed line). The detector only listens below 150 Hz unless Full band is on, so a kick whose body comes later is found later, which is why Pre-duck exists.</p>")
for shape, name in ((0, "Click + body"), (2, "Slow attack sine"), (4, "Click first, body 4 ms later (low-pass detector)"), (3, "Click only (Full band on)")):
    rs = rows(f"trigger_{shape}.csv"); inf = info(f"trigger_{shape}.csv")
    out.append(chart([("kick", col(rs, "t_ms", "kick"), COL[3]), ("what the detector hears", col(rs, "t_ms", "heard"), COL[1])], "t_ms", -4, 40, -1, 1, f"{name}: found {inf['found_ms']:.2f} ms after the first sample", "ms from the first sample of the kick", "level", save=f"m-trigger-{shape}",
                     vlines=[(inf["found_ms"], "found", COL[2])], hlines=[(inf["threshold"], "threshold", COL[0])]))

# 6 cpu
out.append("<h2>6. CPU</h2><p>Share of one core to process stereo audio in blocks of 512 with a kick in the sidechain, on this computer. Lower is better.</p>")
cp = rows("cpu.csv")
feats = []
for r in cp:
    if r["feature"] not in feats: feats.append(r["feature"])
rates = sorted({int(r["sample_rate"]) for r in cp})
bars = []
mx = max(float(r["percent"]) for r in cp)
w, rowh = 900, 20
body = []
y = 10
for f in feats:
    body.append(f'<text x="4" y="{y+14}" fill="{TXT}" font-size="12">{f}</text>')
    for i, rt in enumerate(rates):
        v = float([r for r in cp if r["feature"] == f and int(r["sample_rate"]) == rt][0]["percent"])
        bw = v / mx * 560
        body.append(f'<rect x="230" y="{y+i*5}" width="{bw:.1f}" height="4" fill="{COL[i]}"/>')
    v = float([r for r in cp if r["feature"] == f and int(r["sample_rate"]) == rates[-1]][0]["percent"])
    body.append(f'<text x="{235+v/mx*560:.0f}" y="{y+14}" fill="{TXT}" font-size="11">{v:.2f}% at 192 kHz</text>')
    y += 30
leg = " &nbsp; ".join(f'<span style="color:{COL[i]}">&#9632;</span> {r/1000:g} kHz' for i, r in enumerate(rates))
out.append(f'<div class="leg">{leg}</div><svg width="{w}" height="{y+10}" style="background:{BG}">{"".join(body)}</svg>')

html = f"""<!doctype html><meta charset=utf-8><title>MUVMNT LFO measurements</title>
<style>body{{background:#10161d;color:#dde;font-family:system-ui;margin:24px auto;max-width:960px}}h2{{margin-top:40px;border-top:1px solid #2a3a4a;padding-top:20px}}h3{{margin:22px 0 4px;font-size:15px}}.leg{{font-size:12px;margin-bottom:4px;color:#9ab}}.note{{color:#9ab;font-size:13px;margin:4px 0}}code{{background:#1d2b38;padding:1px 5px;border-radius:4px}}</style><body>{"".join(out)}</body>"""
open(os.path.join(D, "measurements.html"), "w").write(html)
print("wrote", os.path.join(D, "measurements.html"), len(html))
