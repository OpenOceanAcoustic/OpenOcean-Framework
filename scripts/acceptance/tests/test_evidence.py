import importlib.util
from pathlib import Path
import unittest

SOURCE = Path(__file__).parents[1] / "run_framework_acceptance.py"
SPEC = importlib.util.spec_from_file_location("acceptance", SOURCE)
acceptance = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(acceptance)


class EvidenceTests(unittest.TestCase):
    def test_long_profiles_cannot_be_shortened(self):
        for profile, seconds in (("1h", 3600), ("8h", 28800)):
            self.assertEqual(acceptance.validate_profile(profile, None), seconds)
            for override in (1, seconds, seconds + 1):
                with self.assertRaises(ValueError):
                    acceptance.validate_profile(profile, override)
        self.assertEqual(acceptance.validate_profile("short", 1), 1)

    def test_noisy_or_underpowered_performance_never_passes(self):
        self.assertFalse(acceptance.trace_gate([100] * 3, [99] * 3, .01)["passed"])
        self.assertFalse(acceptance.trace_gate([50, 150] * 15, [49, 149] * 15, .01)["passed"])
        self.assertFalse(acceptance.trace_gate([100] * 30, [102] * 30, .01)["passed"])
        self.assertTrue(acceptance.trace_gate([100] * 30, [100.5] * 30, .01)["passed"])

    def test_debug_binaries_are_not_production_timing_evidence(self):
        with self.assertRaises(ValueError):
            acceptance.verify_identity({"compiled_commit": "same", "build_configuration": "Debug", "passed": True}, "same", True)
        acceptance.verify_identity({"compiled_commit": "same", "build_configuration": "Release", "passed": True}, "same", True)

    def test_identity_and_negative_components_cannot_certify(self):
        with self.assertRaises(ValueError):
            acceptance.verify_identity({"compiled_commit": "old", "passed": True}, "new", True)
        with self.assertRaises(ValueError):
            acceptance.verify_identity({"compiled_commit": "same", "passed": False}, "same", False)


if __name__ == "__main__":
    unittest.main()
