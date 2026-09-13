"""Validate the complete module ownership/dependency graph (no unknown allow-list)."""
from __future__ import annotations
import argparse
import json
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[2]

def inspect(root: Path) -> tuple[dict, list[str]]:
    errors: list[str] = []
    index = json.loads((root / 'cpp/modules/modules.json').read_text())
    modules = {name: json.loads((root / 'cpp/modules' / name / 'module.json').read_text())
               for name in index['modules']}
    if len(index['modules']) != len(modules): errors.append('duplicate module in index')
    for directory in (root / 'cpp/modules').iterdir():
        if directory.is_dir() and directory.name not in modules:
            errors.append(f'unknown module directory: {directory.name}')
    owners = {}
    test_owners = {}

    for name, module in modules.items():
        if module['target'] != 'openocean_' + name:
            errors.append(f'inconsistent target: {name}')
        for test in module.get('tests', []):
            if test in test_owners: errors.append(f'duplicate test owner: {test}')
            test_owners[test] = name
            if not list((root / 'cpp/tests').rglob(test + '.cpp')):
                errors.append(f'unknown test: {test}')
        for kind in ('sources', 'headers'):
            for path in module[kind]:
                if path in owners: errors.append(f'duplicate owner: {path}')
                owners[path] = name
                if not (root / path).is_file(): errors.append(f'missing file: {path}')
        for test, dependencies in module.get('test_dependencies', {}).items():
            if test not in module.get('tests', []): errors.append(f'unowned test dependency: {test}')
            for dep in dependencies:
                if dep not in modules: errors.append(f'unknown test dependency: {test} -> {dep}')
        for dep in module['dependencies']:
            if dep not in modules: errors.append(f'unknown dependency: {name} -> {dep}')
    for test in (root / 'cpp/tests/unit').rglob('test_*.cpp'):
        if test.stem not in test_owners: errors.append(f'unowned test: {test.stem}')
    for base in ('cpp/src', 'cpp/include/openocean'):
        for path in (root / base).rglob('*'):
            if path.suffix in ('.cpp', '.hpp') and path.relative_to(root).as_posix() not in owners:
                errors.append(f'unowned file: {path.relative_to(root)}')
    tools_file = root / 'cpp/tools/tools.json'
    tools = json.loads(tools_file.read_text()).get('tools', []) if tools_file.is_file() else []
    tool_owners, tool_names = {}, set()
    for tool in tools:
        target = tool['target']
        if target in tool_names: errors.append(f'duplicate tool: {target}')
        tool_names.add(target)
        if tool['owner'] not in modules: errors.append(f'unknown tool owner: {target}')
        for dep in tool['dependencies']:
            if dep not in modules: errors.append(f'unknown tool dependency: {target} -> {dep}')
        for kind in ('sources', 'headers'):
            for path in tool[kind]:
                if path in owners or path in tool_owners: errors.append(f'duplicate tool source: {path}')
                tool_owners[path] = target
                if not (root / path).is_file(): errors.append(f'missing tool source: {path}')
    for file in (root / 'cpp/tools').rglob('*'):
        if file.suffix in ('.cpp', '.hpp') and file.relative_to(root).as_posix() not in tool_owners:
            errors.append(f'unowned tool source: {file.relative_to(root)}')
    tool_graph = {tool['target']: tool.get('header_dependencies', []) for tool in tools}
    tool_visited, tool_active = set(), []
    def visit_tool(name):
        if name in tool_active:
            errors.append('tool header dependency cycle: ' + ' -> '.join(tool_active + [name]))
            return
        if name in tool_visited or name not in tool_graph: return
        tool_active.append(name)
        for dependency in tool_graph[name]: visit_tool(dependency)
        tool_active.pop()
        tool_visited.add(name)
    for name in tool_graph: visit_tool(name)
    visited, active = set(), []
    def visit(name):
        if name in active:
            errors.append('dependency cycle: ' + ' -> '.join(active + [name])); return
        if name in visited or name not in modules: return
        active.append(name)
        for dep in modules[name]['dependencies']: visit(dep)
        active.pop(); visited.add(name)
    for name in modules: visit(name)
    for path, name in owners.items():
        file = root / path
        if not file.is_file(): continue
        for line_number, line in enumerate(file.read_text(encoding='utf-8').splitlines(), 1):
            match = re.match(r'\s*#\s*include\s*["<]([^">]+)[">]', line)
            if not match: continue
            include = match[1]
            if include.endswith('.cpp'):
                errors.append(f'{path}:{line_number}: implementation include is forbidden: {include}')
            if include == 'openocean/product_build.hpp': continue  # generated Foundation facts
            if include.startswith('openocean/'):
                target = 'cpp/include/' + include
                if target not in owners:
                    errors.append(f'{path}:{line_number}: unknown public include {include}'); continue
            else:
                candidate = (file.parent / include).resolve()
                if not candidate.is_relative_to(root): continue
                target = candidate.relative_to(root).as_posix()
                if target not in owners: continue  # standard/vendor include
            dependency = owners[target]
            if dependency != name:
                if '/src/' in target or '/detail/' in target:
                    errors.append(f'{path}:{line_number}: private include across modules: {target}')
                if dependency not in modules[name]['dependencies']:
                    errors.append(f'{path}:{line_number}: undeclared {name} -> {dependency}')
    for tool in tools:
        for dependency in tool.get('header_dependencies', []):
            if dependency not in tool_names: errors.append(f'unknown tool header dependency: {dependency}')
        allowed = set(tool['dependencies'])
        pending = list(allowed)
        while pending:
            module = pending.pop()
            for dep in modules.get(module, {}).get('dependencies', []):
                if dep not in allowed: allowed.add(dep); pending.append(dep)
        for path in tool['sources'] + tool['headers']:
            file = root / path
            if not file.is_file(): continue
            for number, line in enumerate(file.read_text(encoding='utf-8').splitlines(), 1):
                match = re.match(r'\s*#\s*include\s*["<]([^">]+)[">]', line)
                if not match: continue
                include = match[1]
                if include.endswith('.cpp'): errors.append(f'{path}:{number}: implementation include is forbidden')
                if include.startswith('openocean/'):
                    if include == 'openocean/product_build.hpp': continue
                    dep = owners.get('cpp/include/' + include)
                    if dep not in allowed: errors.append(f'{path}:{number}: undeclared tool dependency: {include}')
                else:
                    candidate = (file.parent / include).resolve()
                    if not candidate.is_relative_to(root): continue
                    relative = candidate.relative_to(root).as_posix()
                    if relative in owners and '/src/' in relative:
                        errors.append(f'{path}:{number}: tool includes private module implementation: {relative}')
                    if relative in tool_owners and tool_owners[relative] not in {tool['target'], *tool.get('header_dependencies', [])}:
                        errors.append(f'{path}:{number}: private include across tools: {relative}')
    # Test includes participate in the same ownership graph; aggregate linking must
    # not conceal a missing dependency in an independently built module test.
    for test, owner in test_owners.items():
        allowed = {owner, *modules[owner].get('test_dependencies', {}).get(test, [])}
        pending = list(allowed)
        while pending:
            name = pending.pop()
            if name not in modules: continue
            for dependency in modules[name]['dependencies']:
                if dependency not in allowed:
                    allowed.add(dependency)
                    pending.append(dependency)
        for file in (root / 'cpp/tests').rglob(test + '.cpp'):
            for line_number, line in enumerate(file.read_text(encoding='utf-8').splitlines(), 1):
                match = re.match(r'\s*#\s*include\s*["<](openocean/[^">]+)[">]', line)
                if not match or match[1] == 'openocean/product_build.hpp': continue
                target = 'cpp/include/' + match[1]
                dependency = owners.get(target)
                if dependency is None:
                    errors.append(f'{test}:{line_number}: unknown public include {match[1]}')
                elif dependency not in allowed:
                    errors.append(f'{test}:{line_number}: undeclared test dependency {owner} -> {dependency}')
    return modules, errors

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=ROOT)
    parser.add_argument('--changed', nargs='*', help='Repo-relative changed paths; emit affected modules and tests')
    args = parser.parse_args()
    modules, errors = inspect(args.root.resolve())
    for error in errors: print(error)
    print(f'{len(modules)} modules; {len(errors)} ownership/dependency violations')
    if args.changed is not None and not errors:
        impacted = set()
        shared_build = any(path in ('CMakeLists.txt', 'cpp/CMakeLists.txt') or
                           path.startswith('cpp/cmake/') or path == 'cpp/tools/tools.json' for path in args.changed)
        for name, module in modules.items():
            if shared_build or any(path in module['sources'] + module['headers'] or
                path.startswith(f'cpp/modules/{name}/') for path in args.changed):
                impacted.add(name)
        tools_file = args.root / 'cpp/tools/tools.json'
        if tools_file.is_file():
            for tool in json.loads(tools_file.read_text())['tools']:
                if any(path in tool['sources'] + tool['headers'] for path in args.changed):
                    impacted.add(tool['owner'])
        while True:
            downstream = {name for name, module in modules.items()
                          if impacted.intersection(module['dependencies'])}
            if downstream <= impacted: break
            impacted.update(downstream)
        affected_tests = {test for name in impacted for test in modules[name].get('tests', [])}
        for module in modules.values():
            for test, dependencies in module.get('test_dependencies', {}).items():
                if impacted.intersection(dependencies): affected_tests.add(test)
            affected_tests.update(test for test in module.get('tests', [])
                                  if any(Path(path).stem == test for path in args.changed))
        print(json.dumps({'modules': sorted(impacted), 'tests': sorted(affected_tests)}))
    return int(bool(errors))

if __name__ == '__main__': sys.exit(main())
