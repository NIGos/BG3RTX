"""Source contracts of core/gi.cpp and core/sharc.cpp that no CPU fixture reaches (hunt round 3, area gi)."""
from pathlib import Path
import re
import unittest

ROOT = Path(__file__).resolve().parents[1]
GI = (ROOT / "core/gi.cpp").read_text(encoding="utf-8")


class GiSource(unittest.TestCase):
    def test_pipelines_are_destroyed_in_one_place(self):
        """A reused VkPipeline handle must find nothing of the old one: only retire_pipeline defers a destroy (and the
        unclaimed background builds, which were never bound), and it forgets the handle in every table keyed by it."""
        lines = [l for l in GI.splitlines() if "BG3_DEFER_PIPELINE," in l]
        self.assertEqual(len(lines), 2, lines)
        self.assertIn("pipe_async::Result", lines[0])
        body = GI[GI.index("void retire_pipeline(VkPipeline pipeline) {"):]
        body = body[:body.index("\n}")]
        tables = re.findall(r"^std::unordered_set<VkPipeline> (\w+);", GI, re.M)
        self.assertEqual(sorted(tables), ["g_handout_pipelines", "g_omm_pipelines"])
        for table in tables + ["g_rt_sbt.slots"]:
            self.assertIn(f"{table}.erase(pipeline)", body)
        self.assertEqual(len(re.findall(r"unordered_map<VkPipeline", GI)), 1)   # g_rt_sbt.slots

    def test_sharc_fine_line_is_what_the_qa_parses(self):
        """core/sharc.cpp prints the line scripts/qa/analyze.py's sharc_fine_reference gate reads."""
        src = (ROOT / "core/sharc.cpp").read_text(encoding="utf-8")
        qa = (ROOT / "scripts/qa/analyze.py").read_text(encoding="utf-8")
        at = src.index("fine-cell reference (cells")
        text = src[src.rindex("host->log(", 0, at):]
        fmt = "".join(re.findall(r'"([^"]*)"', text[:text.index("g_sum_n,")]))
        at = qa.index("_re.search(r\"fine-cell reference")
        rx = "".join(re.findall(r'r"([^"]*)"', qa[at:qa.index(", l)", at)]))
        for mean in (0.0125, -0.0125):
            line = fmt % (60, 4.0, "clean", 1234.0, mean, 0.001, 100 * mean / 0.5, 0.5)
            m = re.search(rx, line)
            self.assertIsNotNone(m, line)
            self.assertEqual((m[2], float(m[3]), float(m[4]), float(m[7])), ("clean", 1234.0, mean, 0.5))


if __name__ == "__main__":
    unittest.main()
