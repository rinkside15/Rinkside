"""Checks that the precompiled header does not change any source's code.

Compiles every source that uses the PCH twice to pre-link LLVM IR, with and
without the PCH and shared/app/pch_fixup.h, and compares function bodies and global
definitions by name (order, metadata and attribute numbering ignored). Prints
"same" or the names that differ; differing .ll pairs are kept in <out dir>.
Run from a configured build dir inside the build environment (scripts/build/_env.bat),
after building the PCH:
  ninja CMakeFiles/nhllegacy.dir/cmake_pch.hxx.pch
  python tools/re/pch_irdiff.py <build dir> <out dir> [jobs] [filter-substring]
"""
import re, subprocess, sys, os
from concurrent.futures import ThreadPoolExecutor

bdir, out = sys.argv[1], sys.argv[2]
jobs = int(sys.argv[3]) if len(sys.argv) > 3 else 12
flt = sys.argv[4] if len(sys.argv) > 4 else ''
os.makedirs(out, exist_ok=True)
cmds = subprocess.run(['ninja', '-C', bdir, '-t', 'commands', 'nhllegacy'], capture_output=True, text=True).stdout.splitlines()
pch_re = re.compile(r' -Xclang -include-pch -Xclang \S+ -Xclang -include -Xclang \S+')
fix_re = re.compile(r' -include \S+pch_fixup\.h')
todo = []
for c in cmds:
    if '-include-pch' not in c or flt not in c:
        continue
    m = re.search(r' -o (CMakeFiles/nhllegacy\.dir/\S+)\.obj', c)
    if not m:
        continue
    name = m.group(1).split('nhllegacy.dir/')[1].replace('/', '_')
    base = re.sub(r' -MD -MT \S+ -MF \S+', '', c)
    base = re.sub(r' -o \S+', ' -o OUT -S -emit-llvm', base)
    todo.append((name, base, fix_re.sub('', pch_re.sub('', base))))


def run(cmd, path):
    r = subprocess.run(cmd.replace(' -o OUT', ' -o "' + path + '"'), shell=True, cwd=bdir, capture_output=True, text=True)
    return r.returncode, r.stderr[-2000:]


def norm(path):
    """name -> normalized text for each define / global definition."""
    items = {}
    cur = None
    for line in open(path, encoding='utf-8', errors='replace'):
        # Private globals are named after a hash of the module's symbols; compare by content.
        line = re.sub(r'anon\.[0-9a-f]+\.', 'anon.H.', line.rstrip('\n'))
        if cur is not None:
            buf.append(re.sub(r', !\S+ !\d+|!\d+|#\d+', '', line))
            if line == '}':
                items[cur] = '\n'.join(buf)
                cur = None
            continue
        if line.startswith('define '):
            cur = re.search(r'@("[^"]+"|[\w.$?@]+)', line).group(1)
            buf = [re.sub(r'#\d+|!\S+ !\d+', '', line)]
        elif line.startswith('@') or line.startswith('$'):
            key = line.split(' ', 1)[0]
            items[key] = re.sub(r', !\S+ !\d+|#\d+', '', line)
    return items


def one(t):
    name, with_pch, without = t
    a, b = os.path.join(out, name + '.pch.ll'), os.path.join(out, name + '.nopch.ll')
    ra = run(with_pch, a)
    rb = run(without, b)
    if ra[0] or rb[0]:
        return name, 'COMPILE FAIL', (ra[1] or rb[1])[-500:]
    x, y = norm(a), norm(b)
    diffs = sorted(k for k in set(x) | set(y) if x.get(k) != y.get(k))
    os.remove(a) if not diffs else None
    os.remove(b) if not diffs else None
    return name, ('same' if not diffs else f'{len(diffs)} differ'), ' '.join(diffs[:8])


with ThreadPoolExecutor(jobs) as ex:
    for i, (name, status, detail) in enumerate(ex.map(one, todo), 1):
        print(f'[{i}/{len(todo)}] {name}: {status} {detail}', flush=True)
