"""Report Complete-Rig scenario artifacts using only the Python standard library.

Failure modes (covered by subprocess cases in test_suite_report.py):
- Missing suite folder or a path that is a file.
- Empty suite with no result.json files.
- Malformed JSON, invalid UTF-8, or unreadable result files.
- UTF-8 BOM in result.json or suite.json.
- Invalid record shapes, result values, or non-finite/negative timings.
- Missing optional keys, null build, or no checks on a failed/setup run.
- Non-ASCII, HTML/XML markup, and XML-forbidden control characters in text.
- Huge steps lists (retain every step without recursive rendering).
- Nested scenarios with identical rig names (keep distinct runs).
- PNG/artifact paths with spaces, Unicode, #, or Windows separators; HTML
  outside the suite; crash records naming the original absolute source file.
- Suite ordering/names/attempts/classification, missing results, and unlisted runs.
- Malformed suite metadata (report failure and still discover results).
- PASS, FAIL, and SETUP mixtures, including failures without failed checks.
- Existing history with malformed lines and more than 20 runs per scenario.
- Output/history paths that cannot be written.

Usage: py tools/analysis/suite_report.py SUITE [--junit FILE] [--html FILE]
                                  [--history JSONL]
"""

import argparse
from collections import Counter, defaultdict, deque
import html
import json
import math
import os
from pathlib import Path
import re
import sys
from urllib.parse import quote
import xml.etree.ElementTree as ET


def read_json(path):
    with path.open(encoding="utf-8-sig") as stream:
        return json.load(stream)


def number(value):
    try:
        value = float(value)
    except (TypeError, OverflowError) as error:
        raise ValueError("timing must be a finite nonnegative number") from error
    if not math.isfinite(value) or value < 0:
        raise ValueError("timing must be finite and nonnegative")
    return value


def failure(directory, problem):
    return dict(name=directory.name, directory=directory, result="FAIL", seconds=0,
                classification="hard", checks=[], problems=[problem], crashes=[],
                steps=[], build=None)


def load_run(path):
    try:
        data = read_json(path)
        if not isinstance(data, dict) or data.get("result") not in ("PASS", "FAIL", "SETUP"):
            raise ValueError("expected an object with result PASS, FAIL, or SETUP")
        data["seconds"] = number(data.get("seconds", 0))
        for key in ("checks", "crashes", "steps"):
            data.setdefault(key, [])
            if not isinstance(data[key], list) or any(not isinstance(v, dict) for v in data[key]):
                raise ValueError(key + " must be a list of objects")
        for check in data["checks"]:
            if not isinstance(check.get("pass"), bool):
                raise ValueError("check pass must be a boolean")
        for key in ("problems", "artifacts"):
            data.setdefault(key, [])
            if not isinstance(data[key], list) or any(not isinstance(v, str) for v in data[key]):
                raise ValueError(key + " must be a list of strings")
        if data.get("build") is not None and not isinstance(data["build"], dict):
            raise ValueError("build must be an object or null")
        data.update(name=str(data.get("scenario") or data.get("rig") or path.parent.name),
                    directory=path.parent)
        data["classification"] = {"PASS": "pass", "FAIL": "hard", "SETUP": "setup"}[data["result"]]
        return data
    except (OSError, ValueError, RecursionError) as error:
        return failure(path.parent, "cannot read result.json: " + str(error))


def discover(folder):
    metadata = {}
    runs = []
    if not folder.is_dir():
        return metadata, [failure(folder, "suite folder does not exist or is not a directory")]
    manifest = folder / "suite.json"
    if manifest.exists():
        try:
            metadata = read_json(manifest)
            if not isinstance(metadata, dict) or not isinstance(metadata.get("scenarios", []), list):
                raise ValueError("suite must be an object with a scenarios list")
            for entry in metadata.get("scenarios", []):
                if not isinstance(entry, dict) or not isinstance(entry.get("dir"), str):
                    raise ValueError("scenario must have a directory string")
                if entry.get("budget") is not None:
                    number(entry["budget"])
                if entry.get("seconds") is not None:
                    number(entry["seconds"])
                if not isinstance(entry.get("attempts", []), list):
                    raise ValueError("attempts must be a list")
        except (OSError, ValueError, RecursionError) as error:
            metadata = {}
            runs.append(failure(folder, "cannot read suite.json: " + str(error)))
    paths = sorted(folder.rglob("result.json"))
    remaining = set(paths)
    for entry in metadata.get("scenarios", []):
        directory = (folder / entry["dir"].replace("\\", "/")).resolve()
        path = directory / "result.json"
        run = load_run(path) if path in remaining else failure(
            directory, "no result.json (rig died before Complete-Rig)")
        remaining.discard(path)
        run["name"] = str(entry.get("name", directory.name))
        for key in ("attempts", "classification", "budget", "over_budget"):
            if key in entry:
                run[key] = entry[key]
        if "seconds" in entry:
            run["seconds"] = number(entry["seconds"])
        runs.append(run)
    runs.extend(load_run(path) for path in paths if path in remaining)
    if not runs:
        runs.append(failure(folder, "no result.json found"))
    return metadata, runs


def first_problem(run):
    for check in run["checks"]:
        if not check["pass"]:
            return str(check.get("name", "check")) + ": " + str(check.get("detail", ""))
    return str(next(iter(run.get("problems", [])), ""))


def crash_text(crash):
    return "{file}: {exception} {guest_function}".format(
        **{key: str(crash.get(key, "")) for key in ("file", "exception", "guest_function")})


def steps_text(run):
    return "\n".join(f"{step.get('t', '')}s {step.get('text', '')}" for step in run["steps"])


def xml_text(value):
    # ElementTree escapes markup but does not reject XML 1.0 control characters.
    return re.sub(r"[^\x09\x0a\x0d\x20-\ud7ff\ue000-\ufffd\U00010000-\U0010ffff]", "\ufffd", str(value))


def write_junit(path, runs):
    root = ET.Element("testsuites")
    for run in runs:
        suite = ET.SubElement(root, "testsuite", name=xml_text(run["name"]),
                              time=str(run["seconds"]))
        checks = list(run["checks"])
        # A rig can die before emitting checks, or fail for a problem alone.
        if run["result"] != "PASS" and not any(not c["pass"] for c in checks):
            checks.append(dict(name="scenario outcome", **{"pass": False},
                               detail=first_problem(run) or run["result"]))
        for check in checks:
            case = ET.SubElement(suite, "testcase", name=xml_text(check.get("name", "check")),
                                 classname=xml_text(run["name"]), time="0")
            if not check["pass"]:
                detail = xml_text(check.get("detail", ""))
                ET.SubElement(case, "failure", message=detail,
                              type=run["result"]).text = detail
        suite.set("tests", str(len(checks)))
        suite.set("failures", str(sum(not c["pass"] for c in checks)))
        suite.set("errors", "0")
        suite.set("skipped", "0")
        properties = ET.SubElement(suite, "properties")
        for key in ("result", "classification", "attempts"):
            ET.SubElement(properties, "property", name=key, value=xml_text(run.get(key, "")))
        ET.SubElement(suite, "system-err").text = xml_text("\n".join(
            run.get("problems", []) + [crash_text(c) for c in run["crashes"]]))
        ET.SubElement(suite, "system-out").text = xml_text(steps_text(run))
    for key in ("tests", "failures", "errors", "skipped"):
        root.set(key, str(sum(int(s.get(key)) for s in root)))
    ET.ElementTree(root).write(path, encoding="utf-8", xml_declaration=True)


def link(path, report):
    try:
        return quote(Path(os.path.relpath(path, report.parent)).as_posix(), safe="/.")
    except ValueError:
        # Different Windows volumes cannot have a relative path.
        return path.resolve().as_uri()


def totals(runs):
    counts = Counter(run["result"] for run in runs)
    return (f"Totals: PASS {counts['PASS']}, FAIL {counts['FAIL']}, SETUP {counts['SETUP']}, "
            f"flaky {sum(r.get('classification') == 'intermittent' for r in runs)}")


def write_html(path, name, tier, runs):
    esc = lambda value: html.escape(str(value), quote=True)
    ordered = sorted(runs, key=lambda r: {"FAIL": 0, "SETUP": 1, "PASS": 2}[r["result"]])
    builds = sorted({str((r.get("build") or {}).get("sha256_16") or "unknown") for r in runs})
    hosts = sorted({str(r.get("host") or "unknown") for r in runs})
    with path.open("w", encoding="utf-8") as out:
        def emit(text):
            out.write(text + "\n")
        emit('<!doctype html><html lang="en"><meta charset="utf-8">'
             '<meta name="viewport" content="width=device-width"><title>' + esc(name) + '</title>')
        emit('<style>body{font:16px system-ui;margin:2em;background:#fafafa;color:#222}'
             'table{border-collapse:collapse;width:100%}td,th{padding:.6em;border:1px solid #ccc;text-align:left}'
             'details{margin:1em 0;padding:1em;border:1px solid #aaa}pre{white-space:pre-wrap;overflow-wrap:anywhere}'
             'img{max-width:320px;height:auto;margin:.5em}.FAIL{color:#a00}.SETUP{color:#854b00}'
             '.PASS{color:#17682a}</style><body>')
        emit(f'<h1>{esc(name)}</h1><p>Tier: {esc(tier)} | Build: {esc(", ".join(builds))}'
             f' | Host: {esc(", ".join(hosts))}</p><p>{esc(totals(runs))}</p>')
        emit('<table><thead><tr><th>Scenario</th><th>Result</th><th>Classification</th>'
             '<th>Seconds / budget</th><th>First failure</th></tr></thead><tbody>')
        for i, run in enumerate(ordered):
            emit(f'<tr><td><a href="#scenario-{i}">{esc(run["name"])}</a></td>'
                 f'<td class="{run["result"]}">{run["result"]}</td>'
                 f'<td>{esc(run.get("classification", ""))}</td><td>{run["seconds"]:g}s / '
                 f'{esc(run.get("budget", "unspecified"))}</td><td>{esc(first_problem(run))}</td></tr>')
        emit('</tbody></table>')
        for i, run in enumerate(ordered):
            emit(f'<details id="scenario-{i}"><summary>{esc(run["name"])}: {run["result"]}</summary>')
            emit(f'<p>Classification: {esc(run.get("classification", ""))}; '
                 f'attempts: {esc(run.get("attempts", []))}</p><h3>Checks</h3><ul>')
            for check in run["checks"]:
                emit(f'<li>{"PASS" if check["pass"] else "FAIL"} {esc(check.get("name", ""))}: '
                     f'{esc(check.get("detail", ""))}</li>')
            emit('</ul><h3>Problems</h3><pre>' + esc("\n".join(run.get("problems", []))) + '</pre><h3>Crashes</h3><ul>')
            for crash in run["crashes"]:
                filename = str(crash.get("file", "")).replace("\\", "/").split("/")[-1]
                href = link(run["directory"] / "crashes" / filename, path)
                emit(f'<li><a href="{esc(href)}">{esc(crash_text(crash))}</a></li>')
            emit('</ul>')
            if run.get("repro"):
                emit('<h3>Repro</h3><pre>' + esc(run["repro"]) + '</pre>')
            emit('<h3>Steps</h3><pre>' + esc(steps_text(run)) + '</pre>')
            for artifact in run.get("artifacts", []):
                href = link(run["directory"] / artifact.replace("\\", "/"), path)
                emit(f'<p><a href="{esc(href)}">{esc(artifact)}</a></p>')
            for png in sorted(run["directory"].rglob("*")):
                if png.is_file() and png.suffix.lower() == ".png":
                    href = esc(link(png, path))
                    emit(f'<a href="{href}"><img src="{href}" alt="{esc(png.name)}" loading="lazy"></a>')
            emit('</details>')
        emit('</body></html>')


def append_history(path, name, tier, runs):
    history = defaultdict(lambda: deque(maxlen=20))
    earlier = False
    if path.exists():
        with path.open(encoding="utf-8-sig", errors="replace") as stream:
            for line in stream:
                try:
                    row = json.loads(line)
                    if isinstance(row, dict) and isinstance(row.get("scenario"), str):
                        history[row["scenario"]].append(row.get("result") != "PASS")
                        earlier = True
                except (ValueError, RecursionError):
                    continue
    with path.open("a", encoding="utf-8") as stream:
        # A truncated last line must not swallow the first newly appended record.
        if path.stat().st_size:
            with path.open("rb") as existing:
                existing.seek(-1, 2)
                if existing.read(1) != b"\n":
                    stream.write("\n")
        for run in runs:
            row = dict(suite=name, tier=run.get("tier", tier), scenario=run["name"],
                       result=run["result"], classification=run.get("classification"),
                       seconds=run["seconds"], build=run.get("build"),
                       started_utc=run.get("started_utc"),
                       failing_checks=[c.get("name", "check") for c in run["checks"] if not c["pass"]])
            stream.write(json.dumps(row, ensure_ascii=True) + "\n")
            history[run["name"]].append(run["result"] != "PASS")
    if earlier:
        for scenario in dict.fromkeys(r["name"] for r in runs):
            values = history[scenario]
            print(f"flake rate {scenario}: {sum(values)}/{len(values)} ({sum(values)/len(values):.0%})")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("suite", type=Path)
    for option in ("junit", "html", "history"):
        parser.add_argument("--" + option, type=Path)
    args = parser.parse_args()
    # Windows redirected consoles may otherwise reject Unicode scenario names.
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(errors="backslashreplace")
    folder = args.suite.resolve()
    metadata, runs = discover(folder)
    name = str(metadata.get("suite", folder.name))
    tier = metadata.get("tier") or next((r.get("tier") for r in runs if r.get("tier")), "unknown")
    for run in runs:
        problem = " ".join(first_problem(run).splitlines())
        print(f'{run["result"]} {run["name"]} {run["seconds"]:g}s [{run.get("classification", "")}] {problem}'.rstrip())
    print(totals(runs))
    output_failed = False
    for option, writer in (("junit", lambda p: write_junit(p, runs)),
                           ("html", lambda p: write_html(p, name, tier, runs)),
                           ("history", lambda p: append_history(p, name, tier, runs))):
        path = getattr(args, option)
        if path is not None:
            try:
                path = path.resolve()
                path.parent.mkdir(parents=True, exist_ok=True)
                writer(path)
            except (OSError, ValueError) as error:
                print(f"cannot write {option}: {error}", file=sys.stderr)
                output_failed = True
    if output_failed or any(r["result"] == "FAIL" for r in runs):
        return 1
    return 2 if any(r["result"] == "SETUP" for r in runs) else 0


if __name__ == "__main__":
    sys.exit(main())
