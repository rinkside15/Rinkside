import json
import os
import tempfile
import unittest

import hold_rate


class HoldRateTest(unittest.TestCase):
    def ticklog(self, lines):
        f = tempfile.NamedTemporaryFile("w", suffix=".jsonl", delete=False)
        f.write("\n".join(json.dumps(x) for x in lines))
        f.close()
        self.addCleanup(os.remove, f.name)
        return f.name

    def test_holds_finds_empty_runs_and_pauses(self):
        lines = [{"k": "setup", "unix_ms": 1000}, {"k": "tick", "t": 0, "e": [{"s": 1, "k": 1}]}, {"k": "play"}]
        t = 0
        for n in range(60):  # slot 1 empty for ticks 10..39 (1 s)
            t += 33
            lines.append({"k": "tick", "t": t, "e": [{"s": 0, "k": 2}, {"s": 1, "k": 1 if 10 <= n < 40 else 2}]})
        lines.append({"k": "tick", "t": t + 2000, "e": [{"s": 0, "k": 2}, {"s": 1, "k": 2}]})
        runs = hold_rate.holds(self.ticklog(lines), 15)
        self.assertEqual(runs, [(1, 1000 + 33 * 11, 1000 + 33 * 41), ("-", 1000 + t, 1000 + t + 2000)])

    def test_rates_keeping_up_and_frozen(self):
        samples = []
        for sec in range(6):  # copy 1 flushes 30 rows every second; copy 2 stops for 2 s
            samples += [(sec * 1000, 1, sec * 30 + i) for i in range(30)]
            if sec not in (2, 3):
                samples += [(sec * 1000, 2, sec * 30 + i) for i in range(30)]
        r = hold_rate.rates(samples, 1500, 3500)
        self.assertEqual(r[1], (60.0, 90, 1000))
        self.assertEqual(r[2], (20.0, 30, 3000))


if __name__ == "__main__":
    unittest.main()
