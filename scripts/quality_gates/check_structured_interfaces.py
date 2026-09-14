"""Review ledger gate for textual codecs and composite-key candidates.

This is a source inventory, not a proof of semantic correctness. New or changed
candidates require an explicit reviewed ledger entry; there is no auto-accept mode.
--scan emits candidates without changing the ledger. Tests are never executed.
"""
from __future__ import annotations
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
SUFFIXES = {'.cpp', '.cc', '.cxx', '.hpp', '.h', '.hxx', '.py', '.ts', '.tsx', '.js', '.mjs', '.cjs'}
PATTERNS = {
    'ffi_json_codec': re.compile(r'\.attr\(\s*[\'\"](?:dumps|loads|parse_json)[\'\"]\s*\)'),
    'json_decode': re.compile(r'(?:\b(?:Json|OrderedJson|json|ordered_json)::parse\s*\(|\bjson\.loads?\s*\(|\bJSON\.parse\s*\(|\b(?:parse_json|parse_json_or_throw)\s*\()'),
    'json_encode': re.compile(r'(?:\.dump\s*\(|\bjson\.dumps?\s*\(|\bJSON\.stringify\s*\()'),
    'yaml_decode': re.compile(r'(?:\bYAML::(?:Load|LoadFile|Parser)|\byaml\.(?:safe_load|load)|\bparseDocument\s*\()'),
    'delimiter_parser': re.compile(r'(?:\.(?:split|rsplit|find|rfind)\(\s*[\'\"][.@:|/]|\b(?:std::)?(?:stoi|stoul|stoll|stod)\s*\()'),
    'string_registry': re.compile(r'\b(?:unordered_)?map\s*<\s*std::string\b'),
    'composite_identity': re.compile(r'(?:\b(?:key|address|identity|executor_key|frame_id|state_key|request_id)\b[^;\n]*\+|\+\s*[\'\"][|@][\'\"]|\+\s*[\'\"]::[\'\"])'),
    'json_roundtrip': re.compile(r'(?:\b(?:parse|from_json)\s*\([^\n]*(?:\.dump\(|\.to_json\()|json\.loads\s*\(json\.dumps|JSON\.parse\s*\(JSON\.stringify)'),
}
CATEGORIES = {'replaced', 'protocol_boundary', 'standard_format', 'display_text', 'explicit_exception'}

def source_files(root: Path):
    command = ['git', '-C', str(root), 'ls-files', '--cached', '--others', '--exclude-standard', '-z']
    for name in sorted(set(subprocess.check_output(command).decode().split('\0'))):
        path = Path(name)
        if path.suffix not in SUFFIXES or not (root / path).is_file():
            continue
        if any(part in {'third-party', 'third_party', 'node_modules', 'build', 'tests', 'e2e', '__pycache__', 'generated'} for part in path.parts):
            continue
        if path.name.startswith('test_') or any(token in path.name for token in ('.test.', '.spec.', '.generated.')):
            continue
        if 'generated' in path.stem or path.parts[0] == 'docs':
            continue
        yield path

def scan(label: str, root: Path):
    found = {}
    files = list(source_files(root))
    for path in files:
        for number, line in enumerate((root / path).read_text(encoding='utf-8').splitlines(), 1):
            stripped = line.strip()
            if stripped.startswith(('//', '# ', '* ', '/*')):
                continue
            for kind, pattern in PATTERNS.items():
                if not pattern.search(line):
                    continue
                key = hashlib.sha256(json.dumps([label, path.as_posix(), kind, stripped], ensure_ascii=False, separators=(',', ':')).encode()).hexdigest()
                if key not in found:
                    found[key] = {'id': key, 'repository': label, 'path': path.as_posix(), 'kind': kind, 'code': stripped, 'lines': []}
                found[key]['lines'].append(number)
    return found, len(files)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    parser.add_argument('--marine', type=Path)
    parser.add_argument('--ledger', type=Path)
    parser.add_argument('--scan', action='store_true')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    found, count = scan('Framework', args.root)
    counts = {'Framework': count}
    if args.marine:
        marine, count = scan('Domain-Marine', args.marine)
        found.update(marine)
        counts['Domain-Marine'] = count
    if args.scan:
        output = {'files': counts, 'candidates': list(found.values())}
        encoded = json.dumps(output, ensure_ascii=False, indent=2) + '\n'
        if args.report: args.report.write_text(encoded)
        else: print(encoded, end='')
        return 0
    ledger_path = args.ledger or args.root / 'audit/structured-interfaces.json'
    ledger = json.loads(ledger_path.read_text())
    entries = {entry['id']: entry for entry in ledger['entries']}
    errors = []
    if len(entries) != len(ledger['entries']): errors.append('duplicate ledger identity')
    for key, candidate in found.items():
        entry = entries.get(key)
        if entry is None:
            errors.append(f"unreviewed {candidate['kind']}: {candidate['repository']}/{candidate['path']}:{candidate['lines'][0]}")
            continue
        if entry.get('classification') not in CATEGORIES - {'replaced'}:
            errors.append(f'invalid active classification: {key}')
        if any(not entry.get(field) for field in ('owner', 'reason', 'evidence')):
            errors.append(f'incomplete review: {key}')
        if entry.get('occurrences') != len(candidate['lines']):
            errors.append(f"candidate occurrence count changed: {candidate['path']}:{candidate['lines'][0]}")
    repositories = set(counts)
    for key, entry in entries.items():
        if entry.get('repository') in repositories and key not in found and entry.get('classification') != 'replaced':
            errors.append(f"stale classification; review replacement: {entry.get('path')} ({key})")
    summary = {'files': counts, 'candidates': len(found), 'classification': dict(Counter(entries[key]['classification'] for key in found if key in entries)), 'violations': errors}
    if args.report: args.report.write_text(json.dumps(summary, ensure_ascii=False, indent=2) + '\n')
    print(json.dumps(summary, ensure_ascii=False))
    return 1 if errors else 0

if __name__ == '__main__':
    sys.exit(main())
