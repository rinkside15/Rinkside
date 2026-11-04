import contextlib
import io
import os
import tempfile
import unittest

from bench_pair import ci95, load, paired, window

HEADER = "index,sub,frame,all,puck,home,away,goalies,state,ad_a8,ad_ac,ad_1aa,ad_1ac,ad_1b0,ad_1b4,stats,a_us,live\n"


def row(sub, h, a_us, live):
    return f"0,{sub},0,{h},0,0,0,0,0,0,0,0,0,0,0,0,{a_us},{int(live)}\n"


class BenchPairTest(unittest.TestCase):
    def test_window_starts_at_first_live_tick(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "probe_digest_1.csv")
            with open(p, "w") as f:
                f.write(HEADER + row(0, "x", 500, 0) + row(1, "y", 9000, 1) + row(2, "z", 1000, 0) + row(3, "w", 7000, 1))
            rows = window(load(p), 2)
        self.assertEqual(rows, [("y", 9.0, True), ("z", 1.0, False)])

    def test_batch_interval(self):
        m, h = ci95([1.0, 3.0] * 30, 2)  # every batch mean is 2
        self.assertEqual((m, h), (2.0, 0.0))

    def test_pairs_only_same_state(self):
        a = [(str(i), 10.0, True) for i in range(120)]
        b = [(str(i) if i < 90 else "other", 11.0, True) for i in range(120)]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            paired(a, b, 30)
        self.assertIn("90 of 120 ticks in the same state (first different at tick 90", out.getvalue())
        self.assertIn("+10.00%", out.getvalue())


if __name__ == "__main__":
    unittest.main()
