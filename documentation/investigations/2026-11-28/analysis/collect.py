import datetime
import hashlib
import json
import pathlib
import subprocess
import tarfile

ROOT = pathlib.Path(__file__).resolve().parent
SSH = ['ssh', '-o', 'BatchMode=yes', 'ubuntu@nhllegacy.duckdns.org']
SINCE = '2026-11-27 00:00:00 UTC'
ROOT.mkdir(parents=True, exist_ok=True)
def capture(name, command):
    with (ROOT / name).open('wb') as out, (ROOT / (name + '.stderr')).open('wb') as err:
        subprocess.run(SSH + [command], stdout=out, stderr=err, check=True)
    print(name, (ROOT / name).stat().st_size, flush=True)
capture('inventory.txt', f"find /opt/nhl/match/reports -maxdepth 2 -type f -newermt '{SINCE}' -printf '%TY-%Tm-%TdT%TH:%TM:%TS %s %P\\n' | sort")
capture('reports.tar.gz', f"cd /opt/nhl/match/reports && find . -maxdepth 2 -type f -newermt '{SINCE}' -print0 | tar --null -czf - -T -")
with tarfile.open(ROOT / 'reports.tar.gz') as tar:
    for entry in tar.getmembers():
        path = (ROOT / 'reports' / entry.name).resolve()
        assert path.is_relative_to((ROOT / 'reports').resolve())
        assert entry.isfile() or entry.isdir()
    tar.extractall(ROOT / 'reports')
capture('blaze-journal.log.gz', f"sudo journalctl -u nhl-blaze@a -u nhl-blaze@b --since '{SINCE}' --no-pager -o short-iso-precise | gzip")
for slot in 'ab':
    for day in ['2026-11-27', '2026-11-28']:
        capture(f'server-{slot}-{day}.log', f'cat /opt/nhl/slots/{slot}/build/logs/server-{slot}-{day}.log')
files = [{'path': str(p.relative_to(ROOT)), 'size': p.stat().st_size,
          'sha256': hashlib.sha256(p.read_bytes()).hexdigest()}
         for p in sorted(ROOT.rglob('*')) if p.is_file() and p.name != 'collection.json']
(ROOT / 'collection.json').write_text(json.dumps({'since': SINCE, 'captured_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(), 'files': files}, indent=2))
print('Collection complete', flush=True)
