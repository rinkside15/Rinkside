import contextlib
import io
import os
import tempfile
import unittest

from bench_pair import compare, load, same_match, window

HEADER = "index,sub,frame,all,puck,home,away,goalies,state,ad_a8,ad_ac,ad_1aa,ad_1ac,ad_1b0,ad_1b4,stats,a_us,live\n"


def row(sub, h, a_us, live):
    return f"0,{sub},0,{h},0,0,0,0,0,0,0,0,0,0,0,0,{a_us},{int(live)}\n"


def run(ms, n=60, other_from=None):
    return [(str(i) if other_from is None or i < other_from else "other", ms, True) for i in range(n)]


class BenchPairTest(unittest.TestCase):
    def test_window_starts_at_first_live_tick(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "probe_digest_1.csv")
            with open(p, "w") as f:
                f.write(HEADER + row(0, "x", 500, 0) + row(1, "y", 9000, 1) + row(2, "z", 1000, 0) + row(3, "w", 7000, 1))
            rows = window(load(p), 2)
        self.assertEqual(rows, [("y", 9.0, True), ("z", 1.0, False)])

    def test_drops_a_row_cut_short(self):
        # The game stopped mid-write: the last row has fewer fields than the header.
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "probe_digest_1.csv")
            with open(p, "w") as f:
                f.write(HEADER + row(0, "x", 500, 1) + "0,1,0,y,0,0,0")
            rows = load(p)
        self.assertEqual(rows, [("x", 0.5, True)])

    def test_compares_only_ticks_in_the_same_state(self):
        # B's last 20 ticks are in another state at 100 ms; they must not count.
        b2 = run(11.0, other_from=40)
        b2 = b2[:40] + [(h, 100.0, live) for h, _, live in b2[40:]]
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            compare([run(10.0), run(10.2)], [run(11.0), b2])
        text = out.getvalue()
        self.assertIn("same state in every run: 40 of 60 ticks (first different at tick 40", text)
        # A 10.1, B 11.0: +8.91%; t95(df 1) * sqrt(0.02 / 2) = 12.706 * 0.1.
        self.assertIn("B - A = +0.900 ms +- 1.271", text)
        self.assertIn("+8.91%", text)

    def test_leaves_out_a_run_in_another_match(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            keep = same_match(["a", "b", "c"], [run(10.0), run(10.0, other_from=5), run(10.0)])
        self.assertEqual(keep, [0, 2])
        self.assertIn("left out, a different match from the others: b", out.getvalue())


if __name__ == "__main__":
    unittest.main()
