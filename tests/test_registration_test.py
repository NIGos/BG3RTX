"""Keep portable QA and asset suites reachable through build.ps1 -Test."""
import json
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class TestRegistration(unittest.TestCase):
    def test_qa_and_asset_suites_registered(self):
        cmake = (ROOT / "CMakeLists.txt").read_text()
        names = re.search(r"foreach\(py_test (.*?)\)", cmake, re.S).group(1).split()
        required = {"assets_discovery", "qa_evidence", "qa_detectors", "fg_log_audit", "fg_motion_gate",
                    "fg_static_effects", "m1_coverage_log", "pan_artifacts", "pan_fg_evidence", "rebase_gate",
                    "rotation_preflight", "build_config", "test_registration"}
        self.assertFalse(required - set(names), f"unregistered suites: {required - set(names)}")
        wrapper = (ROOT / "tests/assets_discovery_test.py").read_text()
        self.assertIn("defaultTestLoader.discover", wrapper)
        self.assertIn("tools/assets/tests", wrapper)
        self.assertIn("sys.exit(not result.wasSuccessful())", wrapper)

    # Manual branch gates: byte identity against the merge base with main, minutes of DXC. merge-green compiles every
    # request (tools/compile_shaders.py) and checks identity with tools/shader_identity.py.
    MANUAL = {"hair_origin_shader", "hit_emission_shader", "ls_exact_k_shader", "native_hit_bounce_shader",
              "native_scalp_shader", "rf_hit_shade_shader"}

    def test_every_python_test_is_registered_or_manual(self):
        cmake = (ROOT / "CMakeLists.txt").read_text()
        names = set(" ".join(re.findall(r"foreach\(py_test (.*?)\)", cmake, re.S)).split())
        names |= set(re.findall(r"tests/(\w+)_test\.py", cmake))
        have = {p.name[:-len("_test.py")] for p in (ROOT / "tests").glob("*_test.py")}
        self.assertEqual(have - names, self.MANUAL)

    def test_expected_skips_name_registered_tests(self):
        cmake = (ROOT / "CMakeLists.txt").read_text()
        for name, reason in json.loads((ROOT / "tests/expected_skips.json").read_text(encoding="utf-8")).items():
            self.assertIn(name.removesuffix("_test"), cmake, name)
            self.assertGreater(len(reason), 20, name)


if __name__ == "__main__":
    unittest.main()
