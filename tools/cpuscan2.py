"""cpuscan2.py FILE... - second pass for disk images packed in archives (.img.sit, .toast.zip ...):
unpack with unar, then read every image found with MacBrowse and classify its applications as
cpuscan.py does. Prints: file <TAB> app <TAB> class <TAB> CODE count."""
import os, sys, shutil, subprocess, importlib.util
spec = importlib.util.spec_from_file_location('cs', os.path.join(os.path.dirname(__file__), 'cpuscan.py'))
src = open(spec.origin).read().replace('\nmain()\n', '\n')
cs = {}; exec(compile(src, spec.origin, 'exec'), cs)
tmp = os.path.join(os.environ['TEMP'], 'cpuscan2')
for i, f in enumerate(sys.argv[1:]):
    shutil.rmtree(tmp, ignore_errors=True)
    t = os.path.join(tmp, str(i)); os.makedirs(t, exist_ok=True)
    local = os.path.join(t, os.path.basename(f))
    shutil.copyfile(f, local)
    ox = os.path.join(t, 'x'); os.makedirs(ox, exist_ok=True)
    cs['run'](f'. ~/unar/env.sh; unar -q -f -o {cs["q"](cs["wsl"](ox))} {cs["q"](cs["wsl"](local))}', 1800)
    for _ in range(2):          # .toast.sit.hqx: two layers
        for dp, dn, fn in os.walk(ox):
            for n in fn:
                if os.path.splitext(n)[1].lower() in ('.sit', '.zip', '.hqx'):
                    p = os.path.join(dp, n)
                    cs['run'](f'. ~/unar/env.sh; unar -q -f -o {cs["q"](cs["wsl"](dp))} {cs["q"](cs["wsl"](p))}', 1800)
                    os.remove(p)
    imgs = [os.path.join(dp, n) for dp, dn, fn in os.walk(ox) for n in fn if os.path.getsize(os.path.join(dp, n)) > 5_000_000]
    ax = os.path.join(t, 'apps'); os.makedirs(ax, exist_ok=True)
    found = False
    for im in imgs:
        lst = cs['run'](f'{cs["MB"]} {cs["q"](cs["wsl"](im))} LIST ALL', 900)
        for line in lst.splitlines():
            parts = line.split()
            if 'APPL' in parts:
                a = ' '.join(parts[:parts.index('APPL')])
                cs['run'](f'{cs["MB"]} {cs["q"](cs["wsl"](im))} GET {cs["q"](a)} TO {cs["q"](cs["wsl"](ax))} MODE RSRC QUIET', 300)
        if not lst.strip(): print(f'{f}\t{os.path.basename(im)}: not readable by MacBrowse', flush=True)
    for a, k, c in cs['scan_forks'](ax):
        found = True
        print(f'{os.path.basename(f)}\t{a}\t{k}\t{c}', flush=True)
    if not found: print(f'{os.path.basename(f)}\t-\tnone\t0\t(images: {", ".join(os.path.basename(x) for x in imgs) or "none"})', flush=True)
shutil.rmtree(tmp, ignore_errors=True)
