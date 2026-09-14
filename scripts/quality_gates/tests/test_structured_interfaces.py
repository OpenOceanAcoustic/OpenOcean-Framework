"""Source-gate regressions; authored only in the structured-interface work package."""
import sys
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

GATE = Path(__file__).resolve().parents[1] / 'check_structured_interfaces.py'

class StructuredInventoryTests(unittest.TestCase):
    def test_new_changed_and_duplicated_candidates_require_review(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            subprocess.run(['git', 'init', '-q', str(root)], check=True)
            source = root / 'entry.cpp'
            source.write_text('auto result = Json::parse(text);\n')
            report = root / 'scan.json'
            subprocess.run([sys.executable, str(GATE), '--root', str(root), '--scan', '--report', str(report)], check=True)
            candidate = json.loads(report.read_text())['candidates'][0]
            ledger = root / 'ledger.json'
            ledger.write_text(json.dumps({'entries': []}))
            command = [sys.executable, str(GATE), '--root', str(root), '--ledger', str(ledger)]
            self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)
            candidate.update(classification='protocol_boundary', occurrences=1,
                             owner='fixture', reason='bounded protocol adapter fixture', evidence='source inspection')
            ledger.write_text(json.dumps({'entries': [candidate]}))
            self.assertEqual(subprocess.run(command, capture_output=True).returncode, 0)
            source.write_text(source.read_text() * 2)
            self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)
            source.write_text('auto result = Json::parse(unreviewed);\n')
            self.assertNotEqual(subprocess.run(command, capture_output=True).returncode, 0)

    def test_replaced_entries_do_not_whitelist_new_code(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            subprocess.run(['git', 'init', '-q', str(root)], check=True)
            (root / 'entry.cpp').write_text('auto key = left + "@" + right;\n')
            ledger = root / 'ledger.json'
            ledger.write_text(json.dumps({'entries': [{
                'id': 'old-source-id', 'repository': 'Framework', 'path': 'entry.cpp',
                'classification': 'replaced', 'owner': 'fixture', 'reason': 'removed', 'evidence': 'diff'}]}))
            result = subprocess.run([sys.executable, str(GATE), '--root', str(root), '--ledger', str(ledger)], capture_output=True)
            self.assertNotEqual(result.returncode, 0)

    def test_module_scripts_and_native_ffi_boundaries_are_inventoried(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            subprocess.run(['git', 'init', '-q', str(root)], check=True)
            (root / 'entry.mjs').write_text('const value = JSON.parse(text);\n')
            (root / 'bridge.cpp').write_text('const auto dumps = json.attr("dumps");\n')
            report = root / 'scan.json'
            subprocess.run([sys.executable, str(GATE), '--root', str(root), '--scan', '--report', str(report)], check=True)
            candidates = json.loads(report.read_text())['candidates']
            self.assertEqual({item['kind'] for item in candidates}, {'json_decode', 'ffi_json_codec'})
