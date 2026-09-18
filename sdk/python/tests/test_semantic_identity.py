"""Authored regression coverage; execution deferred by the user."""
import hashlib
import struct
import unittest
from openocean_sdk.semantic_identity import semantic_digest


class SemanticIdentityTests(unittest.TestCase):
    def test_grammar_matches_canonical_unsigned_encoding(self):
        def text(value):
            data = value.encode('utf-8')
            return struct.pack('>Q', len(data)) + data
        encoded = text('openocean.semantic_value.v1') + text('fixture') + struct.pack('>QQ', 2, 17)
        self.assertEqual(semantic_digest('fixture', 17), 'sha256:' + hashlib.sha256(encoded).hexdigest())

    def test_order_types_domains_and_delimiters(self):
        self.assertEqual(semantic_digest('fixture', {'海': 1, 'a.b': [2]}),
                         semantic_digest('fixture', {'a.b': [2], '海': 1}))
        self.assertEqual(semantic_digest('fixture', -0.0), semantic_digest('fixture', 0.0))
        self.assertNotEqual(semantic_digest('fixture', 1), semantic_digest('fixture', 1.0))
        self.assertNotEqual(semantic_digest('fixture', ['a@b', 'c']), semantic_digest('fixture', ['a', 'b@c']))
        self.assertNotEqual(semantic_digest('fixture', 1), semantic_digest('other', 1))

    def test_rejects_invalid_objects(self):
        cyclic = []; cyclic.append(cyclic)
        for value in (float('nan'), 2**64, {1: 'x'}, cyclic):
            with self.assertRaises(ValueError):
                semantic_digest('fixture', value)
