import collections
import datetime as dt
import hashlib
import json
import pathlib
import re
import struct

ROOT = pathlib.Path(__file__).resolve().parent
def utc(ms): return dt.datetime.fromtimestamp(ms / 1000, dt.timezone.utc).isoformat()
def clean(s):
    s = re.sub(r'\b\d{1,3}(?:\.\d{1,3}){3}(?::\d+)?\b', '[endpoint]', s)
    s = re.sub(r'(?i)(bearer|token|ticket|password|secret)([=: ]+)[^\s,;]+', r'\1\2[redacted]', s)
    return s
metadata = []
for p in sorted((ROOT / 'reports' / 'desync').glob('*.bin')):
    with p.open('rb') as f: h = f.read(44)
    v, count, size, ms, records = struct.unpack_from('<IIIqI', h, 8)
    gt, state = struct.unpack_from('<II', h, 32)
    metadata.append(dict(path=p.name, first_utc=utc(ms), first_ms=ms, records=records,
                         first_gt=gt, first_state=f'{state:08X}', size=p.stat().st_size))
(ROOT / 'trace-index.json').write_text(json.dumps(metadata, indent=2))
groups = []
for m in sorted(metadata, key=lambda x: x['first_ms']):
    if not groups or m['first_ms'] - groups[-1][0]['first_ms'] > 5000:
        groups.append([])
    groups[-1].append(m)
(ROOT / 'trace-groups.json').write_text(json.dumps(groups, indent=2))
games = collections.defaultdict(list)
for p in ROOT.glob('server-*.log'):
    for lineno, line in enumerate(p.read_text(errors='replace').splitlines(), 1):
        if 'DESYNC' not in line and 'LAGKICK' not in line: continue
        match = re.search(r'\[game (\d+) port (\d+)\]', line)
        if match:
            games[match[1]].append(dict(source=p.name, line=lineno, text=clean(line)))
(ROOT / 'relay-events.json').write_text(json.dumps(games, indent=2))
logs = []
pattern = re.compile(r'(?i)desync|out of step|crash|fatal|exception|\[c1-|\[faceoff-state\]|\[input-queue|\[story-barrier\]|\[loading-watch\]')
for p in sorted((ROOT / 'reports').glob('*.log')):
    text = p.read_text(errors='replace')
    lines = text.splitlines()
    hits = [(i, clean(s)) for i, s in enumerate(lines, 1) if pattern.search(s)]
    (ROOT / 'log-excerpts').mkdir(exist_ok=True)
    (ROOT / 'log-excerpts' / p.name).write_text('\n'.join(f'{i}: {s}' for i, s in hits), encoding='utf-8')
    logs.append(dict(path=p.name, lines=len(lines), versions=sorted(set(re.findall(r'(?:version[: =]+|RinkSide[ /]+)(0\.\d+\.\d+)', text, re.I))),
                     hits=len(hits), crash=any('RinkSide crash report' in s or '[fatal]' in s.lower() for s in lines),
                     beginning=[clean(s) for s in lines[:7]], tail=[clean(s) for s in lines[-5:]]))
(ROOT / 'log-index.json').write_text(json.dumps(logs, indent=2))
print('Traces:', len(metadata), 'start-time groups:', len(groups), 'logs:', len(logs))
for game, events in games.items():
    if not any('DESYNC' in e['text'] for e in events): continue
    print('GAME', game, len(events), events[0]['text'][:420])
    when = dt.datetime.strptime(events[0]['text'][1:20], '%Y-%m-%d %H:%M:%S').replace(tzinfo=dt.timezone.utc).timestamp()*1000
    nearby = [g for g in groups if abs(g[0]['first_ms']-when) < 120000]
    for g in nearby:
        print(' traces', g[0]['first_utc'], len(g), [m['path'] for m in g[:3]])
print('CRASH LOGS', [m['path'] for m in logs if m['crash']])
