import unittest

from probe_ticks import summarize, windows


def line(a_mean, a_p95, n=300):
    return (f"[I] [probe] last 300 A ticks: A ms n={n} mean={a_mean} p95={a_p95} p99=9.000 max=12.000; "
            "B ms n=600 mean=1.000 p95=2.000 p99=3.000 max=4.000; pass ms n=310 mean=5.000 p95=6.000 "
            "p99=7.000 max=8.000; frames/pass n=310 mean=2.000 p95=3.000 p99=4.000 max=5.000; index 0")


class ProbeTicksTest(unittest.TestCase):
    def test_marks_skip_and_weighted_mean(self):
        log = [line(99, 99), "[dev-pad] mark ingame", line(50, 50), line(2.0, 4.0, 100),
               line(4.0, 6.0, 300), line(1.0, 8.0), "[dev-pad] mark done", line(99, 99)]
        res = summarize(windows(log, "ingame", "done", skip=1))
        a = res["A ms"]
        self.assertEqual(a["windows"], 3)
        self.assertEqual(a["n"], 700)
        self.assertAlmostEqual(a["mean"], (200 + 1200 + 300) / 700)
        self.assertEqual((a["p95_med"], a["p95_max"]), (6.0, 8.0))
        self.assertEqual(res["frames/pass"]["mean"], 2.0)


if __name__ == "__main__":
    unittest.main()
