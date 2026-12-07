"""Subprocess self-test; no game, GPU, network, or third-party packages.

py tools/analysis/test_suite_report.py [--keep]
--keep retains the scratch inputs and report artifacts printed at the end.
"""

import argparse
import base64
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from html.parser import HTMLParser
from urllib.parse import unquote, urlparse
import xml.etree.ElementTree as ET


REPORT = Path(__file__).with_name("suite_report.py")


def require(condition, why):
    if not condition:
        raise AssertionError(why)


def record(**extra):
    data = dict(rig="stand-in", result="PASS", exit_code=0, seconds=1.25,
                started_utc="2026-11-27T12:00:00Z", host="test-host",
                build=dict(exe="game.exe", sha256_16="0123456789abcdef", bytes=123,
                           modified_utc="2026-11-27T11:00:00Z"),
                seed=42, env={"NHL_TEST": "1"},
                checks=[{"name": "run completed", "pass": True, "detail": ""}],
                problems=[], crashes=[], steps=[{"t": 1, "text": "ready"}])
    data.update(extra)
    return data


def save(directory, data, filename="result.json", bom=False):
    directory.mkdir(parents=True, exist_ok=True)
    (directory / filename).write_text(json.dumps(data, ensure_ascii=True),
                                      encoding="utf-8-sig" if bom else "utf-8")


def run(suite, code=0, *options):
    result = subprocess.run([sys.executable, str(REPORT), str(suite), *map(str, options)],
                            capture_output=True, encoding="utf-8", errors="replace",
                            timeout=30, env={**os.environ, "PYTHONIOENCODING": "utf-8"})
    require(result.returncode == code,
            f"exit {result.returncode}, expected {code}: {result.stdout} {result.stderr}")
    require("Traceback" not in result.stderr, result.stderr)
    require("Totals:" in result.stdout, "no plain-text totals")
    return result


class Links(HTMLParser):
    def __init__(self, text):
        super().__init__()
        self.images = []
        self.hrefs = []
        self.feed(text)

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == "img":
            self.images.append(attrs)
        if tag == "a":
            self.hrefs.append(attrs["href"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--keep", action="store_true")
    args = parser.parse_args()
    scratch = Path(tempfile.mkdtemp(prefix="suite-report-selftest-"))
    failures = 0

    def case(name, body):
        nonlocal failures
        directory = scratch / name.replace(" ", "_")
        directory.mkdir()
        try:
            body(directory)
            print("ok " + name)
        except Exception as error:
            failures += 1
            print(f"FAIL {name}: {error}")

    def missing(d):
        require("suite folder" in run(d / "absent", 1).stdout, "missing folder hidden")
    case("missing folder", missing)

    def file_folder(d):
        path = d / "file"
        path.write_text("x")
        run(path, 1)
    case("folder is a file", file_folder)
    case("empty suite", lambda d: require("no result.json found" in run(d, 1).stdout, "empty suite passed"))

    def bad_json(d):
        (d / "result.json").write_text('{"result":', encoding="utf-8")
        xml = d / "report.xml"
        result = run(d, 1, "--junit", xml)
        require(f"FAIL {d.name}" in result.stdout, "parse failure not named after folder")
        require("cannot read result.json" in ET.parse(xml).findtext(".//system-err"), "parse error lost")
        require(ET.parse(xml).find(".//failure") is not None, "parse error appears green in JUnit")
    case("malformed JSON", bad_json)

    def bad_utf8(d):
        (d / "result.json").write_bytes(b"\xff")
        require("cannot read result.json" in run(d, 1).stdout, "UTF-8 error hidden")
    case("invalid UTF8", bad_utf8)

    def unreadable(d):
        # A directory at the result path forces an OS read error even as administrator.
        (d / "result.json").mkdir()
        require("cannot read result.json" in run(d, 1).stdout, "read error hidden")
    case("unreadable result", unreadable)

    def bom(d):
        save(d / "run", record(), bom=True)
        save(d, dict(suite="BOM suite", tier="smoke", scenarios=[dict(name="BOM run", dir="run")]),
             "suite.json", bom=True)
        require("PASS BOM run" in run(d).stdout, "BOM manifest/result not read")
    case("UTF8 BOM", bom)

    def invalid_shapes(d):
        values = [[], {"result": "UNKNOWN"}, record(checks="bad"), record(checks=[{}]),
                  record(problems=[{}]), record(build=[]), record(crashes=[None]),
                  record(steps=["bad"]), record(artifacts={}), record(seconds="bad"),
                  record(seconds=float("nan")), record(seconds=float("inf")), record(seconds=-1),
                  record(seconds=None), record(seconds=[])]
        for i, value in enumerate(values):
            save(d / str(i), value)
        result = run(d, 1)
        require(f"FAIL {len(values)}" in result.stdout, "invalid schema/timing not all failed")
    case("invalid shapes and timings", invalid_shapes)

    def optional(d):
        save(d, {"result": "PASS", "rig": "minimal", "build": None})
        xml, page = d / "out.xml", d / "out.html"
        run(d, 0, "--junit", xml, "--html", page)
        require(ET.parse(xml).find("testsuite").get("tests") == "0", "invented passing checks")
        require("unknown" in page.read_text(encoding="utf-8"), "null metadata not handled")
    case("missing optional keys and null build", optional)

    def text(d):
        detail = 'café 棒 <script>& "quoted"\x01'
        save(d, record(result="FAIL", checks=[{"name": detail, "pass": False, "detail": detail}],
                       problems=[detail], steps=[{"t": 0, "text": detail}]))
        xml, page = d / "out.xml", d / "out.html"
        run(d, 1, "--junit", xml, "--html", page)
        tree = ET.parse(xml)
        require(tree.find(".//failure").get("message") == detail.replace("\x01", "\ufffd"), "XML text lost")
        rendered = page.read_text(encoding="utf-8")
        require("<script>" not in rendered and "&lt;script&gt;" in rendered and "café" in rendered,
                "HTML text unescaped or Unicode lost")
    case("Unicode markup and XML controls", text)

    def huge_steps(d):
        save(d, record(steps=[{"t": i, "text": f"step {i}"} for i in range(20000)]))
        xml, page = d / "out.xml", d / "out.html"
        run(d, 0, "--junit", xml, "--html", page)
        require("step 19999" in ET.parse(xml).findtext(".//system-out"), "XML steps truncated")
        require("step 19999" in page.read_text(encoding="utf-8"), "HTML steps truncated")
    case("huge steps list", huge_steps)

    def nested(d):
        save(d / "a" / "nested", record())
        save(d / "b" / "nested", record())
        xml = d / "out.xml"
        run(d, 0, "--junit", xml)
        require(len(ET.parse(xml).findall("testsuite")) == 2, "duplicate rig names collapsed")
    case("nested duplicate rig names", nested)

    def paths(d):
        suite, scenario = d / "suite", d / "suite" / "run space"
        save(scenario, record(result="FAIL", repro='py rerun.py --name "café"',
                             artifacts=["logs\\artifact #.txt"],
                             crashes=[dict(file="C:\\original\\crash #.txt", exception="access violation",
                                           guest_function="sub_81111111")]))
        (scenario / "crashes").mkdir()
        (scenario / "crashes" / "crash #.txt").write_text("crash")
        (scenario / "logs").mkdir()
        (scenario / "logs" / "artifact #.txt").write_text("artifact")
        for filename in ("shot # café.png", "second.PNG"):
            (scenario / filename).write_bytes(base64.b64decode(
                "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mP8/x8AAwMCAO+jRZkAAAAASUVORK5CYII="))
        page = d / "reports" / "out.html"
        xml = d / "out.xml"
        run(suite, 1, "--html", page, "--junit", xml)
        rendered = page.read_text(encoding="utf-8")
        links = Links(rendered)
        require(len(links.images) == 2 and all(i.get("loading") == "lazy" for i in links.images), "thumbnails missing")
        local = [href for href in links.hrefs if not href.startswith("#")]
        require(all(not urlparse(href).scheme and (page.parent / unquote(href)).is_file() for href in local),
                "relative links do not resolve")
        require("crash%20%23.txt" in rendered and "max-width:320px" in rendered, "crash/thumbnail format")
        require("py rerun.py" in rendered and "sub_81111111" in rendered, "repro/crash omitted")
        require("access violation" in ET.parse(xml).findtext(".//system-err"), "JUnit crash omitted")
    case("relative PNG artifact and crash paths", paths)

    def manifest(d):
        save(d / "z", record())
        save(d / "a", record(result="FAIL", problems=["died"]))
        save(d / "extra", record(scenario="unlisted"))
        save(d, dict(suite="nightly suite", tier="nightly", scenarios=[
            dict(name="first", dir="z", classification="intermittent", attempts=[1, 0], budget=5, seconds=4),
            dict(name="second", dir="a", classification="hard"),
            dict(name="absent", dir="missing", classification="missing", seconds=3)]), "suite.json")
        xml, page, history = d / "out.xml", d / "out.html", d / "history.jsonl"
        output = run(d, 1, "--junit", xml, "--html", page, "--history", history).stdout
        require(output.index("PASS first") < output.index("FAIL second") < output.index("FAIL absent"), "manifest order lost")
        require("no result.json (rig died before Complete-Rig)" in output, "missing run hidden")
        require("PASS 2, FAIL 2, SETUP 0, flaky 1" in output, "wrong totals")
        tree = ET.parse(xml)
        require([s.get("name") for s in tree.findall("testsuite")] == ["first", "second", "absent", "unlisted"], "JUnit order")
        rendered = page.read_text(encoding="utf-8")
        require(rendered.index('>second</a>') < rendered.index('>first</a>'), "HTML failures not first")
        require("[1, 0]" in rendered and "4s / 5" in rendered, "attempts/budget lost")
        require("nightly suite" in rendered and "0123456789abcdef" in rendered and "test-host" in rendered, "header metadata")
        rows = [json.loads(line) for line in history.read_text().splitlines()]
        require(rows[0]["classification"] == "intermittent" and rows[0]["suite"] == "nightly suite", "history metadata")
    case("manifest metadata missing and unlisted runs", manifest)

    def bad_manifest(d):
        save(d / "real", record())
        (d / "suite.json").write_text("{")
        output = run(d, 1).stdout
        require("cannot read suite.json" in output and "PASS stand-in" in output, "bad manifest hides runs")
    case("malformed suite metadata", bad_manifest)

    def outcomes(d):
        for status, code in (("PASS", 0), ("SETUP", 2), ("FAIL", 1)):
            directory = d / status
            save(directory, record(result=status, checks=[], problems=["reason"] if code else []))
            xml = directory / "out.xml"
            run(directory, code, "--junit", xml)
            require((ET.parse(xml).find(".//failure") is not None) == bool(code), "JUnit outcome green")
        require("PASS 1, FAIL 1, SETUP 1" in run(d, 1).stdout, "mixed precedence wrong")
        save(d / "FAIL", record())
        run(d, 2)
    case("outcomes and exit precedence", outcomes)

    def history(d):
        save(d, record(scenario="trend", result="FAIL", checks=[dict(name="broken", **{"pass": False}, detail="bad")]))
        path = d / "history.jsonl"
        prior = [dict(scenario="trend", result="FAIL") for _ in range(5)]
        prior += [dict(scenario="trend", result="PASS") for _ in range(19)]
        path.write_text("\n".join(json.dumps(r) for r in prior) + '\nnot json\n[]\n{"partial":', encoding="utf-8-sig")
        output = run(d, 1, "--history", path).stdout
        require("flake rate trend: 1/20 (5%)" in output, "window not last 20 including new run")
        last = json.loads(path.read_text(encoding="utf-8-sig").splitlines()[-1])
        require(set(last) == {"suite", "tier", "scenario", "result", "classification", "seconds", "build", "started_utc", "failing_checks"}, "history schema")
        require(last["failing_checks"] == ["broken"] and last["build"]["bytes"] == 123, "history values")
        run(d, 1, "--history", path)
        require(json.loads(path.read_text(encoding="utf-8-sig").splitlines()[-1])["scenario"] == "trend", "second append")
    case("history malformed lines and rolling window", history)

    def unwritable(d):
        save(d, record())
        destination = d / "directory"
        destination.mkdir()
        for option in ("--html", "--junit", "--history"):
            result = run(d, 1, option, destination)
            require("cannot write" in result.stderr, "output failure hidden")
    case("unwritable outputs and history", unwritable)

    if args.keep:
        print("artifacts: " + str(scratch))
    else:
        shutil.rmtree(scratch)
    if failures:
        print(f"{failures} failed")
        return 1
    print("all passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
