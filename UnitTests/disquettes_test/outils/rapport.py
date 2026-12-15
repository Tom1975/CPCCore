# HTML report of the état des lieux : per test, Sugarbox / CLAUDESTRAD captures and text, the photos of the
# real machines, the verdict (verdicts.json next to this script, filled by hand).
# rapport.py <results dir (etat_des_lieux.py)> <photos converted to png dir>
import sys, os, json, glob, html, difflib
from PIL import Image
HERE = os.path.dirname(os.path.abspath(__file__)); ROOT = os.path.dirname(HERE)
res_dir, photo_dir = sys.argv[1], sys.argv[2]
R = json.load(open(os.path.join(res_dir, 'resultats.json')))
V = json.load(open(os.path.join(HERE, 'verdicts.json'), encoding='utf-8')) if os.path.exists(os.path.join(HERE, 'verdicts.json')) else {}
out = os.path.join(res_dir, 'rapport'); os.makedirs(out + '/img', exist_ok=True)

def thumb(src, name, w=760):
    dst = f'{out}/img/{name}.jpg'
    if not os.path.exists(dst):
        im = Image.open(src).convert('RGB'); im.thumbnail((w, w)); im.save(dst, quality=85)
    return f'img/{name}.jpg'

def norm(s):
    return [' '.join(l.split()) for l in s.split('\n') if l.strip() and not set(l.strip()) <= set('? ')]

tests = []
for k, v in R.items():
    if v['test'] not in tests: tests.append(v['test'])
CLS = {'ok': ('conforme', 'good'), 'ko': ('différent', 'bad'), 'doute': ('douteux', 'warn'), 'inconnu': ('pas de référence', 'muted')}
rows = []; counts = {}
for t in tests:
    ms = [k for k in R if R[k]['test'] == t]
    photos = sorted(glob.glob(f'{photo_dir}/{t}__photos__*.png'))
    cells = []
    for k in sorted(ms):
        v = R[k]; m = v['machine']
        a, b = norm(v['sugarbox']), norm(v['claudestrad'])
        cands = sorted(glob.glob(f'{res_dir}/{k}_*.png'), key=lambda p: int(p.rsplit('_', 1)[1][:-4]))
        sbimg = thumb(cands[-1], 'sb_' + k) if cands else ''
        cap = os.path.join(ROOT, t, f'claudestrad_{"6128plus" if m == "plus" else "crtc" + m}.png')
        climg = thumb(cap, 'cl_' + k) if os.path.exists(cap) else ''
        d = '\n'.join(l for l in difflib.unified_diff(b, a, 'claudestrad', 'sugarbox', lineterm='', n=0) if not l.startswith('@@'))
        vd = V.get(k, {'note': 'Pas de photo. Texte ' + ('identique à' if a == b else 'différent de') + ' CLAUDESTRAD.'})
        c = vd.get('verdict', 'inconnu'); counts[c] = counts.get(c, 0) + 1
        lab, cl = CLS.get(c, (c, 'muted'))
        cells.append(f"<div class='m'><h3>{html.escape(k)} <span class='{cl}'>{lab}</span></h3>"
                     f"<p class='note'>{html.escape(vd.get('note', ''))}</p>"
                     f"<div class='pair'><figure><img src='{sbimg}'><figcaption>Sugarbox</figcaption></figure>"
                     f"<figure><img src='{climg}'><figcaption>CLAUDESTRAD</figcaption></figure></div>"
                     f"<details><summary>texte Sugarbox / écart avec CLAUDESTRAD</summary><pre>{html.escape(v['sugarbox'])}</pre>"
                     f"<pre class='diff'>{html.escape(d) or '(texte identique)'}</pre></details></div>")
    ph = ''.join(f"<a href='{thumb(p, 'ph_' + os.path.basename(p)[:-4], 1600)}'><figure class='ph'><img src='{thumb(p, 'pt_' + os.path.basename(p)[:-4], 400)}'><figcaption>{html.escape(os.path.basename(p).split('__photos__')[1][:-4])}</figcaption></figure></a>" for p in photos)
    rows.append(f"<section id='{t}'><h2>{t}</h2>{''.join(cells)}<div class='photos'>{ph or '<i>pas de photo</i>'}</div></section>")
summary = ' · '.join(f"<span class='{CLS.get(c, (c, 'muted'))[1]}'>{n} {CLS.get(c, (c, ''))[0]}</span>" for c, n in counts.items())
page = f"""<!doctype html><meta charset='utf-8'><title>État des lieux disquettes</title>
<style>body{{font:14px system-ui;margin:16px;background:#fafafa;color:#222}} h2{{border-bottom:2px solid #888}}
.m{{display:inline-block;vertical-align:top;margin:6px;padding:6px;background:#fff;border:1px solid #ddd;width:780px}}
.pair{{display:flex;gap:6px}} figure{{margin:0}} .pair img{{width:380px}} .ph img{{height:180px}} .ph{{display:inline-block;margin:3px}}
figcaption{{font-size:11px;color:#555}} pre{{font-size:11px;white-space:pre-wrap}} .diff{{background:#f3f3f3}}
.good{{color:#080}} .bad{{color:#c00}} .warn{{color:#b70}} .muted{{color:#888}} .note{{margin:2px 0}}</style>
<h1>État des lieux des disquettes de test — Sugarbox</h1><p>{summary}</p>
<p>{' '.join(f"<a href='#{t}'>{t}</a>" for t in tests)}</p>{''.join(rows)}"""
open(f'{out}/index.html', 'w', encoding='utf-8').write(page)
print(out + '/index.html')
