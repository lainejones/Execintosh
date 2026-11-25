"""cpuscan.py COLLECTION_DIR OUT.tsv [TMPDIR] - which Mac applications in a software collection are 68k.

For every file under COLLECTION_DIR: archives (.sit .sitx .sea .hqx .bin .cpt .zip and files without
an extension) are unpacked with unar (WSL, ~/unar/env.sh) keeping resource forks as NAME.rsrc; disk
images (.toast .img .iso .cdr .hfv .dsk .dmg) are read with MacBrowse (host build), and the resource
fork of every APPL is taken. Each resource fork is classified by its resource map:
    68k   - CODE resources only           (runs under Execintosh in principle)
    fat   - CODE and cfrg                 (has 68k code: worth a try)
    ppc   - cfrg without CODE             (PowerPC only: no)
Only forks that have CODE or cfrg are reported (applications). Output: one line per application:
    top-folder <TAB> file <TAB> app <TAB> class <TAB> CODE-count <TAB> notes
The copy of each collection file is deleted after it has been looked at."""
import os, shutil, struct, subprocess, sys

ARCH = {'.sit', '.sitx', '.sea', '.hqx', '.bin', '.cpt', '.zip', '.set', ''}
IMG = {'.toast', '.img', '.iso', '.cdr', '.hfv', '.dsk', '.dmg', '.image'}
MB = '/mnt/c/projects/MacBrowse/out/macbrowse-host'

def wsl(p):
    p = os.path.abspath(p)
    return '/mnt/' + p[0].lower() + p[2:].replace('\\', '/')

def run(cmd, timeout=600):
    try:
        return subprocess.run(['wsl', '-e', 'bash', '-lc', cmd], capture_output=True, timeout=timeout).stdout.decode('latin-1', 'replace')
    except subprocess.TimeoutExpired:
        return ''

def q(s):
    return "'" + s.replace("'", "'\\''") + "'"

def rtypes(data):
    """resource type -> count, or None if not a resource fork (AppleDouble/AppleSingle: its fork)"""
    if len(data) >= 26 and data[:4] in (b'\x00\x05\x16\x07', b'\x00\x05\x16\x00'):
        n = struct.unpack('>H', data[24:26])[0]
        for i in range(n):
            e = 26 + i * 12
            eid, off, ln = struct.unpack('>III', data[e:e + 12])
            if eid == 2: return rtypes(data[off:off + ln])
        return None
    if len(data) < 16: return None
    doff, moff, dlen, mlen = struct.unpack('>IIII', data[:16])
    if moff + 30 > len(data) or mlen < 30: return None
    tl = moff + struct.unpack('>H', data[moff + 24:moff + 26])[0]
    if tl + 2 > len(data): return None
    n = (struct.unpack('>H', data[tl:tl + 2])[0] + 1) & 0xFFFF
    if n > 500: return None
    out = {}
    for i in range(n):
        e = tl + 2 + i * 8
        if e + 8 > len(data): return None
        t = data[e:e + 4].decode('mac_roman', 'replace')
        out[t] = struct.unpack('>H', data[e + 4:e + 6])[0] + 1
    return out

def classify(types):
    c, f = types.get('CODE', 0), 'cfrg' in types
    if not c and not f: return None
    return ('fat' if f else '68k') if c else 'ppc'

def scan_forks(root):
    found = []
    for dp, dn, fn in os.walk(root):
        for n in fn:
            p = os.path.join(dp, n)
            try:
                if os.path.getsize(p) > 64 * 1024 * 1024: continue
                d = open(p, 'rb').read()
            except OSError:
                continue
            t = rtypes(d)
            if not t: continue
            k = classify(t)
            if k:
                name = n[:-5] if n.endswith('.rsrc') else n
                found.append((os.path.relpath(os.path.join(dp, name), root), k, t.get('CODE', 0)))
    return found

def main():
    coll, out = sys.argv[1], sys.argv[2]
    tmp = sys.argv[3] if len(sys.argv) > 3 else os.path.join(os.environ['TEMP'], 'cpuscan')
    done = set()
    if os.path.exists(out):
        for line in open(out, encoding='utf-8'):
            done.add(line.split('\t')[1])
    fo = open(out, 'a', encoding='utf-8')
    for dp, dn, fn in os.walk(coll):
        dn.sort(); fn.sort()
        for n in fn:
            src = os.path.join(dp, n)
            rel = os.path.relpath(src, coll)
            if rel in done: continue
            top = rel.split(os.sep)[0]
            ext = os.path.splitext(n)[1].lower()
            if ext not in ARCH and ext not in IMG:
                continue
            shutil.rmtree(tmp, ignore_errors=True)
            seq = getattr(main, 'seq', 0) + 1; main.seq = seq
            tmp1 = os.path.join(tmp, str(seq))         # (a fresh folder each time: WSL may still hold the last one)
            os.makedirs(tmp1, exist_ok=True)
            local = os.path.join(tmp1, 'in' + (ext if ext else ''))
            try:
                shutil.copyfile(src, local)
            except OSError as e:
                fo.write(f'{top}\t{rel}\t-\terror\t0\tcopy: {e}\n'); fo.flush(); continue
            ox = os.path.join(tmp1, 'x'); os.makedirs(ox, exist_ok=True)
            note = ''
            if ext in IMG:
                lst = run(f'{MB} {q(wsl(local))} LIST ALL', 900)
                apps = []
                for line in lst.splitlines():
                    parts = line.split()
                    if len(parts) >= 3 and 'APPL' in parts:
                        i = parts.index('APPL')
                        apps.append(' '.join(parts[:i]))
                if not lst.strip(): note = 'not HFS (or not readable)'
                for a in apps[:40]:
                    run(f'{MB} {q(wsl(local))} GET {q(a)} TO {q(wsl(ox))} MODE RSRC QUIET', 300)
            else:
                r = subprocess.run(['wsl', '-e', 'bash', '-lc', f'. ~/unar/env.sh; unar -q -f -forks visible -o {q(wsl(ox))} {q(wsl(local))}'],
                                   capture_output=True, timeout=1800)
                if r.returncode: note = 'unar: ' + r.stderr.decode('latin-1', 'replace').strip().splitlines()[-1][:80] if r.stderr.strip() else 'unar failed'
                # archives inside archives (a .sit holding .hqx etc.): one more round
                for dp2, dn2, fn2 in os.walk(ox):
                    for m in fn2:
                        if os.path.splitext(m)[1].lower() in ('.sit', '.hqx', '.sea', '.cpt', '.bin') and not m.endswith('.rsrc'):
                            run(f'. ~/unar/env.sh; unar -q -f -forks visible -o {q(wsl(dp2))} {q(wsl(os.path.join(dp2, m)))}', 900)
            apps = scan_forks(ox)
            if not apps:
                fo.write(f'{top}\t{rel}\t-\tnone\t0\t{note or "no application found"}\n')
            for a, k, c in apps:
                fo.write(f'{top}\t{rel}\t{a}\t{k}\t{c}\t{note}\n')
            fo.flush()
            print(f'{rel}: {len(apps)} app(s) {note}', flush=True)
    shutil.rmtree(tmp, ignore_errors=True)

main()
