# État des lieux : runs every test of LISEZMOI.md in Sugarbox (Explore harness) on CRTC 0, 1, 2 (or the
# 6128 Plus), saves the screen, the text read from the video RAM, and the text of the CLAUDESTRAD capture.
# etat_des_lieux.py <unitTests binary> <output dir> [test names, comma separated] [--slices N]
import sys, os, re, json, subprocess, concurrent.futures as cf
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
from screen_text import text as ram_text
from png_text import ocr

def tests():
    out = []
    for line in open(os.path.join(ROOT, 'LISEZMOI.md'), encoding='utf-8'):
        m = re.match(r'\| (\w+) \| `([^`]+)` \| `RUN"(\w+)`(.*?)\| ([^|]+)\|', line)
        if not m: continue
        name, disk, prog, rest, caps = m.groups()
        keys = 'touche' in rest
        many = 'chaque' in rest
        machines = ['plus'] if '6128plus' in caps else ['0', '1', '2']
        folder = name if os.path.isdir(os.path.join(ROOT, name)) else None
        if folder is None:          # tests on a shared disk : the folder of the test still holds the captures
            folder = name
        dpath = None
        for d in (name, disk.split('.')[0]):
            p = os.path.join(ROOT, d, disk)
            if os.path.exists(p): dpath = p; break
        out.append(dict(name=name, disk=dpath, prog=prog, key=keys, many=many, machines=machines, folder=folder))
    return out

def run(binary, outdir, t, m, slices):
    tag = f"{t['name']}_{m}"
    env = dict(os.environ)
    env.update(EXPLORE_OUT=outdir + '/', EXPLORE_TAG=tag, EXPLORE_DISK=t['disk'], EXPLORE_RUN=f'run"{t["prog"].lower()}',
               EXPLORE_SLICES=str(slices), EXPLORE_STEP=str(slices // 4), EXPLORE_DUMP=f'{outdir}/{tag}.bin',
               CPCCORE_TEST_FIXTURES=os.path.normpath(os.path.join(ROOT, '..')))
    if m == 'plus': env.update(EXPLORE_MACHINE='6128PLUS', EXPLORE_CART_MENU='1')
    else: env['EXPLORE_CRTC'] = m
    if t['key']:
        # the program is loaded and waits after about 1000 slices (20 s) ; tests with a key after each step : one
        # key every 25 s
        env['EXPLORE_KEY_AT'] = str(min(slices // 2, 1500)); env['EXPLORE_KEY'] = ' '
        if t['many']: env['EXPLORE_KEY_EVERY'] = '1250'
    r = subprocess.run([binary, '--gtest_filter=Explore.Sna'], env=env, cwd=os.path.dirname(binary) + '/Release',
                       capture_output=True, text=True, timeout=3600)
    try: txt = ram_text(f'{outdir}/{tag}.bin')
    except Exception as e: txt = f'(texte illisible : {e})'
    cap = os.path.join(ROOT, t['folder'], f'claudestrad_{"6128plus" if m == "plus" else "crtc" + m}.png')
    try: ref = ocr(cap) if os.path.exists(cap) else '(pas de capture)'
    except Exception as e: ref = f'(OCR impossible : {e})'
    return tag, dict(test=t['name'], machine=m, sugarbox=txt, claudestrad=ref, ok=r.returncode == 0)

if __name__ == '__main__':
    binary, outdir = sys.argv[1], sys.argv[2]
    only = sys.argv[3].split(',') if len(sys.argv) > 3 and not sys.argv[3].startswith('--') else None
    slices = int(sys.argv[sys.argv.index('--slices') + 1]) if '--slices' in sys.argv else 3000
    os.makedirs(outdir, exist_ok=True)
    jobs = [(t, m) for t in tests() if t['disk'] and (not only or t['name'] in only) for m in t['machines']]
    missing = [t['name'] for t in tests() if not t['disk']]
    if missing: print('disque introuvable :', missing)
    res = {}
    with cf.ThreadPoolExecutor(16) as ex:
        for tag, r in ex.map(lambda j: run(binary, outdir, j[0], j[1], slices), jobs):
            res[tag] = r; print(tag, 'ok' if r['ok'] else 'ÉCHEC', flush=True)
    json.dump(res, open(f'{outdir}/resultats.json', 'w'), ensure_ascii=False, indent=1)
