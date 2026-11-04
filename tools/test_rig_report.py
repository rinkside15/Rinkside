"""Tests for rig_report.py.

    python -m unittest tools/test_rig_report.py -v
"""

import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).parent))
import rig_report  # noqa: E402


class RigReportTest(unittest.TestCase):
    def run_folder(self, scenarios: dict[str, dict[str, str]]) -> tuple[int, dict]:
        with tempfile.TemporaryDirectory() as tmp:
            run = pathlib.Path(tmp)
            for name, files in scenarios.items():
                for rel, text in files.items():
                    path = run / name / rel
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(text, encoding="utf-8")
            verdicts = {n: rig_report.verdict(rig_report.scan(run / n)) for n in scenarios}
            return rig_report.main([str(run)]), verdicts

    def test_verdicts(self):
        code, v = self.run_folder({
            "clean": {
                "p1/nhllegacy_p1.log": "[sync-check] 600 records compared, 0 differed\n"
                                       "[sync-check] 1200 records compared, 0 differed\n",
                "blaze/blaze.log": "[INFO]: Play started (812 ms after the games loaded)\n"
                                   "[WARN]: LAGKICK [[1][192.0.2.1:3659][slot 1]]: lagging\n",
            },
            # Running totals: only the last line of a file counts.
            "drifted": {"p1/nhllegacy_p1.log": "[sync-check] 600 records compared, 0 differed\n"
                                               "[sync-check] 1200 records compared, 3 differed\n"},
            "rewound": {"p2/x.log": "[sync-check] record 4 (tag 8, game time 90): the other copy is out of step, the game rewinds\n"
                                    "[sync-check] 600 records compared, 0 differed\n"},
            "relay": {"relay.log": "Play started (1 ms after the games loaded)\n"
                                   "DESYNC [[40002][127.0.0.1:40002][slot 2]] out of step with 3 of 4 at game time 20\n"
                                   "DESYNC [[40002][127.0.0.1:40002][slot 2]] back in step at game time 30\n"},
            "silent": {"relay.log": "Server started!\n"},
        })
        self.assertEqual(v["clean"], (True, "in step"))
        self.assertEqual(v["drifted"], (False, "differed 3"))
        self.assertEqual(v["rewound"], (False, "rewinds 1"))
        self.assertEqual(v["relay"], (False, "desyncs 1"))
        self.assertEqual(v["silent"], (False, "no sync records seen"))
        self.assertEqual(code, 1)

    def test_synth_not_started(self):
        _, v = self.run_folder({"load": {"relay.log": "Play started\n",
                                         "synth.txt": "match 0: started\nmatch 1: NOT STARTED, x\n"}})
        self.assertEqual(v["load"], (False, "not_started 1"))

    def test_all_pass(self):
        code, _ = self.run_folder({"a": {"relay.log": "Play started\n"}})
        self.assertEqual(code, 0)


if __name__ == "__main__":
    unittest.main()
