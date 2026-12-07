import io
import os
import tempfile
import unittest

from digest_compare import compare, load, report

HEADER = "index,sub,frame,all,puck,home,away,goalies,state\n"


def row(i, all_, puck="p", home="h0", away="a", goalies="g", state="s", sub=0):
    return f"{i},{sub},0,{all_},{puck},{home},{away},{goalies},{state}\n"


class DigestCompareTest(unittest.TestCase):
    def write(self, text):
        f = tempfile.NamedTemporaryFile("w", suffix=".csv", delete=False)
        f.write(text)
        f.close()
        self.addCleanup(os.unlink, f.name)
        return f.name

    def test_divergence_and_reconvergence(self):
        # Kickoff at 12 (home hash moves). Puck differs 40..41, both match again at 42.
        a = HEADER + "".join(row(i, "x", home="h0" if i < 12 else f"h{i}") for i in range(10, 50))
        b = HEADER + "".join(
            row(i, "y" if i in (40, 41) else "x", puck="q" if i in (40, 41) else "p",
                home="h0" if i < 12 else f"h{i}") for i in range(11, 50)) + "# match end: 39 ticks\n"
        res = compare(load(self.write(a)), load(self.write(b)))
        self.assertEqual(res["common"], 39)
        self.assertEqual((res["only_a"], res["only_b"]), (1, 0))
        self.assertEqual(res["kickoff"], 12)
        self.assertEqual(res["first"], (40, 0))
        self.assertEqual(res["groups_at_first"], ["puck"])
        self.assertEqual(res["group_first"]["home"], None)
        self.assertEqual(res["group_differ"]["puck"], 2)
        self.assertEqual([(r[0][0], r[1][0], r[2]) for r in res["runs"]],
                         [(11, 39, True), (40, 41, False), (42, 49, True)])
        out = io.StringIO()
        report(res, out)
        self.assertIn("+28 ticks, +0.9 s from kickoff", out.getvalue())
        self.assertIn("re-converged: yes, 1 time(s), first at index 42", out.getvalue())

    def test_state_parts(self):
        # Newer probes add the state group's raw fields: a per-copy counter shows up alone.
        hdr = HEADER.strip() + ",ad_a8,stats\n"
        a = hdr + "".join(row(i, "x", state=f"s{i}").strip() + f",{i:x},st\n" for i in range(3))
        b = hdr + "".join(row(i, "y", state=f"t{i}").strip() + f",{i + 28:x},st\n" for i in range(3))
        res = compare(load(self.write(a)), load(self.write(b)), kickoff=0)
        self.assertEqual(res["groups_at_first"], ["state", "ad_a8"])
        self.assertIsNone(res["group_first"]["stats"])

    def test_truncated_last_row(self):
        # A copy stopped mid-write leaves a short last row: it is skipped, not a crash.
        hdr = HEADER.strip() + ",ad_a8,stats\n"
        rows = "".join(row(i, "x").strip() + ",1,st\n" for i in range(3))
        a = hdr + rows + row(3, "x").strip() + ",1,st\n"
        b = hdr + rows + "3,0,0,x,p,h0"
        res = compare(load(self.write(a)), load(self.write(b)), kickoff=0)
        self.assertEqual(res["common"], 3)
        self.assertIsNone(res["first"])

    def test_repeated_index_keeps_the_last(self):
        # A live-joined spectator's rows before its restore reuse indices its later rows have.
        a = HEADER + row(5, "x") + row(6, "x")
        b = HEADER + row(6, "junk") + row(5, "x") + row(6, "x")
        res = compare(load(self.write(a)), load(self.write(b)), kickoff=5)
        self.assertIsNone(res["first"])

    def test_identical(self):
        a = HEADER + row(5, "x") + row(5, "z", sub=1) + row(6, "x")
        res = compare(load(self.write(a)), load(self.write(a)), kickoff=5)
        self.assertEqual(res["common"], 3)
        self.assertIsNone(res["first"])
        out = io.StringIO()
        report(res, out)
        self.assertIn("identical on every common tick", out.getvalue())


if __name__ == "__main__":
    unittest.main()
