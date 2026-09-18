"""A real nested Git checkout must match both plugin and model source identities."""
import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[3]
SPEC = importlib.util.spec_from_file_location('distribution_lock', ROOT / 'scripts/distribution_lock.py')
LOCK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(LOCK)

class ModelLockTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.plugin = Path(self.temp.name) / 'plugin'
        self.model = self.plugin / 'model/openocean_bellhop'
        self.model.mkdir(parents=True)
        for root in (self.plugin, self.model):
            self.git(root, 'init', '-q')
            self.git(root, 'config', 'user.name', 'Source Lock Test')
            self.git(root, 'config', 'user.email', 'fixture@example.invalid')
        (self.model / 'model.txt').write_text('exact model source\n')
        self.git(self.model, 'add', 'model.txt')
        self.git(self.model, 'commit', '-qm', 'fixture model')
        (self.plugin / '.gitmodules').write_text(
            '[submodule "openocean_bellhop"]\n'
            '\tpath = model/openocean_bellhop\n'
            '\turl = https://github.com/OpenOceanAcoustic/OpenOcean-Field-RayMode.git\n')
        self.git(self.plugin, 'add', '.gitmodules', 'model/openocean_bellhop')
        self.git(self.plugin, 'commit', '-qm', 'fixture plugin')
        self.lock = json.loads((ROOT / 'distribution/openocean-distribution.lock.json').read_text())
        external = self.lock['components']['bellhop_reference_plugin']
        external.update(commit=self.git(self.plugin, 'rev-parse', 'HEAD'),
                        source_tree=self.git(self.plugin, 'rev-parse', 'HEAD^{tree}'))
        external['models'][0].update(commit=self.git(self.model, 'rev-parse', 'HEAD'),
                                    source_tree=self.git(self.model, 'rev-parse', 'HEAD^{tree}'))

    @staticmethod
    def git(root, *args):
        return subprocess.check_output(['git', '-C', str(root), *args], text=True, stderr=subprocess.DEVNULL).strip()

    def test_exact_real_checkout(self):
        self.assertTrue(LOCK.validate(ROOT, self.lock, self.plugin, True)['external_verified'])

    def test_rejects_each_changed_model_identity(self):
        for field in ('commit', 'source_tree', 'path', 'repository'):
            with self.subTest(field=field):
                changed = copy.deepcopy(self.lock)
                changed['components']['bellhop_reference_plugin']['models'][0][field] = (
                    '0' * 40 if field in ('commit', 'source_tree') else '../wrong')
                with self.assertRaises(ValueError):
                    LOCK.validate(ROOT, changed, self.plugin, True)

    def test_rejects_modified_model_source(self):
        (self.model / 'model.txt').write_text('uncommitted model mutation\n')
        with self.assertRaisesRegex(ValueError, 'clean'):
            LOCK.validate(ROOT, self.lock, self.plugin, True)

    def test_rejects_missing_model_closure(self):
        self.lock['components']['bellhop_reference_plugin']['models'] = []
        with self.assertRaisesRegex(ValueError, 'closure'):
            LOCK.validate(ROOT, self.lock, self.plugin, True)

if __name__ == '__main__':
    unittest.main()
