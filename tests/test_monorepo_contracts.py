import copy
import json
import unittest

from scripts.distribution_lock import ROOT, validate


class ProductContractTests(unittest.TestCase):
    def setUp(self):
        self.lock = json.loads((ROOT / "distribution/openocean-distribution.lock.json").read_text())

    def test_current_components_share_one_service_schema(self):
        result = validate(ROOT, self.lock)
        self.assertTrue(result["ok"])
        self.assertFalse(result["external_verified"])

    def test_rejects_stale_component_versions_and_protocols(self):
        for field, value in (("component_version", "999.0.0"), ("contracts", {"rest": "unknown"})):
            with self.subTest(field=field):
                lock = copy.deepcopy(self.lock)
                lock["components"]["service"][field] = value
                with self.assertRaises(ValueError):
                    validate(ROOT, lock)

    def test_rejects_path_escape_and_float_plugin_revision(self):
        lock = copy.deepcopy(self.lock)
        lock["components"]["studio"]["path"] = "../OpenOcean-Framework-Studio"
        with self.assertRaisesRegex(ValueError, "path mismatch"):
            validate(ROOT, lock)
        lock = copy.deepcopy(self.lock)
        lock["components"]["bellhop_reference_plugin"]["commit"] = "main"
        with self.assertRaisesRegex(ValueError, "exact Git identity"):
            validate(ROOT, lock)

    def test_release_requires_external_source_verification(self):
        with self.assertRaisesRegex(ValueError, "requires --plugin-root"):
            validate(ROOT, self.lock, require_external=True)

    def test_rejects_changed_service_artifact(self):
        lock = copy.deepcopy(self.lock)
        lock["components"]["service"]["openapi_sha256"] = "0" * 64
        with self.assertRaisesRegex(ValueError, "digest mismatch"):
            validate(ROOT, lock)


if __name__ == "__main__":
    unittest.main()
