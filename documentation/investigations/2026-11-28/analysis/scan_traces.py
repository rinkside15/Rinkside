"""Review retained trace record headers without interpreting heap pointer differences."""
import collections
import datetime as dt
import json
import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parent
def read_records(path):
    data = path.read_bytes()
    version, count, size, ms, n = struct.unpack_from('<IIIqI', data, 8)
    assert data[:8] == b'NHLDSY1\0' and version == 1 and count == 41 and size == 256
    pos = 32
    records = []
    for _ in range(n):
        gt, state, tag, gate, short = struct.unpack_from('<IIBBh', data, pos)
        enc = struct.unpack_from('<I', data, pos + 12 + count * 4)[0]
        records.append((gt, state, tag, gate, short))
        pos += 12 + count * 4 + 4 + enc
    assert pos == len(data), (path, pos, len(data))
    return records
groups = []
for p in sorted((ROOT / 'reports' / 'desync').glob('*.bin')):
    uploaded = dt.datetime.strptime(p.name[:15], '%Y%m%d-%H%M%S')
    if not groups or (uploaded-groups[-1][-1][0]).total_seconds() > 3:
        groups.append([])
    groups[-1].append((uploaded, p))
summary = []
for group in groups:
    rows = {p.name: read_records(p) for _, p in group}
    sets = {name: {r[0]:r[1] for r in records} for name, records in rows.items()}
    if len(sets) > 1:
        common = sorted(set.intersection(*(set(s) for s in sets.values())))
        mismatches = [gt for gt in common if len({s[gt] for s in sets.values()}) > 1]
    else:
        common, mismatches = [], []
    first = None
    if mismatches:
        gt = mismatches[0]
        states = collections.defaultdict(list)
        for name, s in sets.items(): states[f'{s[gt]:08X}'].append(name)
        first = {'gt':gt, 'states':dict(states)}
    pair_splits = []
    names = list(sets)
    for i, name in enumerate(names):
        for other in names[i+1:]:
            times = sets[name].keys() & sets[other].keys()
            split = sorted(gt for gt in times if sets[name][gt] != sets[other][gt])
            if split: pair_splits.append({'a':name,'b':other,'first_gt':split[0],'mismatches':len(split),'common':len(times)})
    item = {'upload_begin':group[0][0].isoformat(), 'files':names,
            'records':{name:len(r) for name,r in rows.items()}, 'common':len(common),
            'mismatch_count':len(mismatches), 'first_mismatch':first,
            'pair_mismatches':pair_splits,
            'duplicate_game_times':{name:len(r)-len(sets[name]) for name,r in rows.items() if len(r)!=len(sets[name])}}
    summary.append(item)
    if pair_splits: print(json.dumps(item), flush=True)
(ROOT/'trace-scan.json').write_text(json.dumps(summary,indent=2))
print('GROUPS',len(groups),'MULTI',sum(len(g)>1 for g in groups),'SPLIT_GROUPS',sum(bool(s['pair_mismatches']) for s in summary),flush=True)
