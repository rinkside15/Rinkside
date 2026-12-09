import collections
import json
import pathlib
import re

ROOT=pathlib.Path(__file__).resolve().parent
groups=collections.defaultdict(list)
for p in sorted((ROOT/'reports').glob('*.log')):
    text=p.read_text(errors='replace'); lines=text.splitlines()
    if 'RinkSide crash report' not in text: continue
    def field(name):
        m=re.search(r'^'+re.escape(name)+r': (.*)$',text,re.M)
        return m.group(1) if m else ''
    exception=field('exception'); guest=field('guest')
    stack=re.findall(r'^\s+#\d+ (.*)$',text,re.M)[:12]
    key=exception.split(' at ')[0]
    symbol=re.search(r'(sub_[A-F0-9]+)', exception)
    if symbol: key+=' '+symbol.group(1)
    elif 'abort' in exception: key+=' '+guest[:11]
    fatals=[(i+1,s) for i,s in enumerate(lines) if re.search(r'(?i)\[(?:critical|fatal)\]|invalid or unregistered|assertion failed|Fatal error|failed to allocate',s)]
    groups[key].append(dict(path=p.name,version=field('version'),online=field('online'),utc=field('time (UTC)'),
                            exception=exception,guest=guest,stack=stack,fatal_lines=fatals[-8:]))
(ROOT/'crash-groups.json').write_text(json.dumps(groups,indent=2))
for key, rows in groups.items():
    print('\nGROUP',key,'COUNT',len(rows))
    for r in rows:
        print(r['path'],'v='+r['version'],r['exception'])
        for i,s in r['fatal_lines'][-2:]: print(' FATAL',i,s[:500])
    print(' STACK',rows[-1]['stack'][:7])
errors=collections.defaultdict(list)
for p in ROOT.glob('server-*.log'):
    lines=p.read_text(errors='replace').splitlines()
    for i,s in enumerate(lines):
        if '[BlazeServer][ERROR]' not in s: continue
        block='\n'.join(lines[i:i+15])
        methods=re.findall(r'at ((?:Zamboni3|ZamboniUltimateTeam)\.[^\r\n]+)',block)
        key=methods[0] if methods else s.split(']:')[-1][:120]
        errors[key].append(dict(source=p.name,line=i+1,text='\n'.join(lines[i:i+12])))
(ROOT/'server-errors.json').write_text(json.dumps(errors,indent=2))
print('\nSERVER ERRORS')
for key,rows in errors.items(): print(len(rows),key,rows[0]['source'],rows[0]['line'])
