"""Negative architecture gates must fail on new/unowned code and graph drift."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('check_modules', Path(__file__).parents[1] / 'check_modules.py')
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)


class ModuleGateTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.write('cpp/modules/modules.json', {'modules': ['lower', 'upper']})
        for name in ('lower', 'upper'):
            self.module(name, ['lower'] if name == 'upper' else [])
            self.write(f'cpp/include/openocean/{name}/api.hpp', '#pragma once\n')
        self.write('cpp/src/upper.cpp', '#include "openocean/lower/api.hpp"\n')

    def write(self, path, value):
        target = self.root / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_text(value if isinstance(value, str) else json.dumps(value))

    def module(self, name, dependencies):
        self.write(f'cpp/modules/{name}/module.json', {
            'target': 'openocean_' + name, 'dependencies': dependencies,
            'sources': ['cpp/src/upper.cpp'] if name == 'upper' else [],
            'headers': [f'cpp/include/openocean/{name}/api.hpp']})

    def test_legal_dependency(self):
        self.assertEqual(checker.inspect(self.root)[1], [])

    def test_undeclared_dependency(self):
        self.module('upper', [])
        self.assertTrue(any('undeclared' in e for e in checker.inspect(self.root)[1]))

    def test_cycle_and_unknown_dependency(self):
        self.module('lower', ['upper', 'missing'])
        errors = checker.inspect(self.root)[1]
        self.assertTrue(any('cycle' in e for e in errors))
        self.assertTrue(any('unknown dependency' in e for e in errors))

    def test_unowned_source_and_unknown_module(self):
        self.write('cpp/src/new.cpp', '')
        self.write('cpp/modules/surprise/module.json', {})
        errors = checker.inspect(self.root)[1]
        self.assertTrue(any('unowned file' in e for e in errors))
        self.assertTrue(any('unknown module' in e for e in errors))

    def test_unknown_framework_header(self):
        self.write('cpp/src/upper.cpp', '#include "openocean/missing/api.hpp"\n')
        self.assertTrue(any('unknown public include' in e for e in checker.inspect(self.root)[1]))

    def test_test_include_requires_link_dependency(self):
        path = self.root / 'cpp/modules/lower/module.json'
        module = json.loads(path.read_text())
        module['tests'] = ['test_lower']
        self.write('cpp/tests/unit/test_lower.cpp', '#include "openocean/upper/api.hpp"\n')
        self.write('cpp/modules/lower/module.json', module)
        self.assertTrue(any('undeclared test dependency' in e for e in checker.inspect(self.root)[1]))
        module['test_dependencies'] = {'test_lower': ['upper']}
        self.write('cpp/modules/lower/module.json', module)
        self.assertEqual(checker.inspect(self.root)[1], [])


if __name__ == '__main__':
    unittest.main()
