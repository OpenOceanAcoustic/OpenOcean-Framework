"""Authored regressions; do not execute during the deferred-verification work package."""
import unittest
from openocean_sdk.json_boundary import copy_json, parse_json
from openocean_sdk.generate import cpp_json_object, cpp_string


class JsonBoundaryTests(unittest.TestCase):
    def test_boundaries_reject_ambiguity_range_and_budget(self):
        for text in ('{"x":1,"x":2}', '{"x":1,"\\u0078":2}', '1e9999', '1e-9999',
                     '18446744073709551616', '-9223372036854775809', 'NaN', '{} trailing'):
            with self.subTest(text=text), self.assertRaises(ValueError):
                parse_json(text)
        self.assertEqual(parse_json('18446744073709551615'), 2**64-1)
        with self.assertRaises(ValueError): parse_json('[[]]', max_depth=1)
        with self.assertRaises(ValueError): parse_json('[1,2]', max_nodes=2)
        with self.assertRaises(ValueError): parse_json('[1]', max_bytes=2)

    def test_object_copy_is_detached_and_has_no_coercions(self):
        source = {"value": [{"text": '{"literal":true}'}]}
        target = copy_json(source)
        source["value"][0]["text"] = "changed"
        self.assertEqual(target["value"][0]["text"], '{"literal":true}')
        cyclic = []; cyclic.append(cyclic)
        for invalid in (cyclic, {1: 'key'}, float('nan'), (1, 2), '\ud800'):
            with self.assertRaises((ValueError, UnicodeError)): copy_json(invalid)

    def test_generator_emits_semantic_constructors_and_safe_source_strings(self):
        generated = cpp_json_object({"text": "海洋\0\\u0000", "count": 2**64-1})
        self.assertNotIn('::parse', generated)
        self.assertIn('ordered_json::object', generated)
        self.assertIn('18446744073709551615ULL', generated)
        self.assertIn('\\000', cpp_string('\0'))
        self.assertIn('\\\\u0000', cpp_string('\\u0000'))
