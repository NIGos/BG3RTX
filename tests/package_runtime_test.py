"""Check runtime source dependencies against the real package plan; never run payloads."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PLAN = None
# Generated output, user configuration and developer-only directories are not inputs.
EXCLUDED = {'bg3rtx_user.ini', 'trace_terrain_packet.request', 'trace', 'bg3rtx',
            'shaders', 'common', 'captures', 'sl_logs', 'bin/hot', 'bin/hot/',
            'bin/sl', 'bin/sl/',  # NGX snippet search directories, not payload files.
            'bin/GFSDK_Aftermath_Lib.x64.dll',
            'bin/sl/nvngx_dlssnr.dll'}  # Launcher-staged user runtime, never bundled.
PREFIXES = ('captures/', 'external/', '../../../external/')
# Data the layer opens beside the asset database (assetdb_file()) that no package contains, on purpose. A path in
# neither this list nor the package plan fails: 0.9.6 shipped texts that promised a feature whose data was missing.
# value: (why, words of a player text that may only appear in a paragraph that says it is not there).
NOT_SHIPPED = {
    'data/assetdb/vt_alpha': ('cutout masks derive from game textures; generated on the development PC (P4_OMM 11.2j)',
                              r'(?i)cut-?out masks?|opacity micro-?maps?'),
    'data/assetdb/hair_grooms': ("RTX Hair styles, converted on the player's PC by bg3rtx_hairconv", None),
    'data/assetdb/hair_capture': ('hair meshes the layer records while playing', None),
    'data/assetdb/hair_seen.txt': ('list of hair meshes the layer has seen', None),
}
SAYS_MISSING = re.compile(r'(?i)\bnot (yet )?(active|included?|in the download)|\b(does|are|is) not include')
TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|/\*.*?\*/|//[^\n]*', re.S)


def code_only(text):
    return TOKEN.sub(lambda m: m[0] if m[0].startswith('"') else '', text)


def direct_paths(code):
    """Collect root/bin paths before classifying them, including unknown extensions."""
    paths = set()
    for match in re.finditer(r'\b(root_dir|bin_dir)\s*\(\s*\)\s*\+\s*"([^"\n]+)"', code):
        path = match[2].replace('\\\\', '/').lstrip('/')
        if match[1] == 'bin_dir':
            path = 'bin/' + path
        if path not in EXCLUDED and not path.startswith(PREFIXES):
            paths.add(path)
    return paths


def assetdb_paths(code):
    """(paths built from the asset database's folder, uses of assetdb_file() this could not read)."""
    uses = [m.start() for m in re.finditer(r'\bassetdb_file\s*\(\s*\)\s*;', code)]
    paths, unread = set(), 0
    for i, at in enumerate(uses):
        body = code[at:min(at + 400, uses[i + 1] if i + 1 < len(uses) else len(code))].split('\n}')[0]
        found = re.findall(r'\+\s*"\\\\([^"\n]+)"', body)
        paths.update('data/assetdb/' + f.replace('\\\\', '/') for f in found)
        unread += not found
    return paths, unread


def layer_assetdb_paths():
    paths = set()
    for source in sorted(p for d in ('layer', 'core') for p in (ROOT / d).rglob('*') if p.suffix in ('.cpp', '.h', '.inl')):
        if source.name in ('assetdb.cpp', 'assetdb.h'):
            continue   # defines it; its own file is a direct path
        found, unread = assetdb_paths(code_only(source.read_text(encoding='utf-8')))
        if unread:
            raise AssertionError(f'{source.name}: {unread} use(s) of assetdb_file() with no path this test can read')
        paths |= found
    return paths


def text_problems(name, text):
    """Paragraphs, list items and table rows of a player text that name an unshipped feature as if it worked."""
    out = []
    for part in re.split(r'\n\s*\n|\n(?=\s*(?:- |\[\*\]|\|))', text.replace('\r\n', '\n')):
        for path, (_, words) in NOT_SHIPPED.items():
            if words and re.search(words, part) and not SAYS_MISSING.search(' '.join(part.split())):
                out.append(f'{name}: "{" ".join(part.split())[:140]}" but {path} is not in the package')
    return out


def player_texts():
    version = re.search(r'"(\d+\.\d+\.\d+)', (ROOT / 'tools/launcher/version.h').read_text(encoding='utf-8'))[1]
    release = ROOT / 'docs/release'
    named = [ROOT / 'README.md', ROOT / 'docs/USER_SETTINGS.md', release / 'README.md',
             release / f'RELEASE_NOTES_{version}.md', release / f'nexus/changelog_{version}.txt',
             *sorted((release / 'nexus').glob('*.bbcode'))]
    return [p for p in named if p.is_file()]


def runtime_files():
    required = set()
    for folder in ('layer', 'core'):
        for source in (ROOT / folder).rglob('*'):
            if source.suffix not in ('.cpp', '.h', '.inl'):
                continue
            code = code_only(source.read_text(encoding='utf-8'))
            required.update(direct_paths(code))
            # Streamline selects bin/sl (production) or bin/sl_dev at runtime,
            # then loads from that directory rather than directly from bin_dir().
            if source.name == 'streamline.cpp':
                for dll in re.findall(r'"(?:\\\\)?(sl\.[A-Za-z0-9_.-]+\.dll)"', code):
                    required.add('bin/sl/' + dll)
            # Shader requests can be passed indirectly through helper functions.
            for request in re.findall(r'"([A-Za-z0-9_./-]+\.hlsl)(?:\?[^"\n]*)?"', code):
                required.add('shaders/' + request)
    # Include dependencies are runtime inputs too, not C++ build dependencies.
    pending = [p for p in required if p.endswith('.hlsl')]
    seen = set()
    while pending:
        name = pending.pop()
        if name in seen:
            continue
        seen.add(name)
        source = ROOT / name
        if not source.is_file():
            raise AssertionError(f'Runtime source missing: {name}')
        for delimiter, include in re.findall(r'^\s*#\s*include\s*([<"])([^">]+)[">]',
                                             source.read_text(encoding='utf-8'), re.M):
            candidates = [source.parent / include, ROOT / 'shaders' / include]
            target = next((p.resolve() for p in candidates if p.is_file()), None)
            if target is None:
                # Optional SHaRC is excluded. Shared headers also contain C++-only
                # angle system includes; quoted missing inputs must always fail.
                if include.startswith('Sharc') or delimiter == '<':
                    continue
                raise AssertionError(f'Unresolved runtime include: {name}: {include}')
            path = target.relative_to(ROOT).as_posix()
            required.add(path)
            pending.append(path)
    return required


def check_plan(plan, required):
    entries = json.loads(Path(plan).read_text(encoding='utf-8-sig'))
    destinations = {e['Destination'].replace('\\', '/') for e in entries}
    if any(Path(p).name.lower() == 'nvngx_dlssnr.dll' for p in destinations):
        raise AssertionError('User-supplied nvngx_dlssnr.dll must never be packaged')
    missing = sorted(required - destinations)
    if missing:
        raise AssertionError('Runtime inputs absent from package plan: ' + ', '.join(missing))
    leaked = sorted(d for d in destinations for n in NOT_SHIPPED if d == n or d.startswith(n + '/'))
    if leaked:
        raise AssertionError('Declared not shipped but in the package plan: ' + ', '.join(leaked))
    return entries


class PackageRuntimeTest(unittest.TestCase):
    def test_snippet_search_directory_is_not_a_required_file(self):
        self.assertEqual(direct_paths('bin_dir() + "/sl";'), set())
        self.assertEqual(direct_paths(r'bin_dir() + "\\sl\\";'), set())
        self.assertEqual(direct_paths('bin_dir() + "/sl/nvngx_dlssnr.dll";'), set())
        # Excluding the directory must not exclude ordinary required files inside it.
        self.assertEqual(direct_paths('bin_dir() + "/sl/nvngx_dlssd.dll";'),
                         {'bin/sl/nvngx_dlssd.dll'})

    def test_neural_runtime_excluded_even_when_staged(self):
        (ROOT / '.scratch').mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='nr-package-', dir=ROOT / '.scratch') as temp:
            plan = Path(temp) / 'payload-list.json'
            plan.write_text(json.dumps([{'Source': 'local staged runtime',
                                         'Destination': 'bin/sl/nvngx_dlssnr.dll'}]), encoding='utf-8')
            with self.assertRaisesRegex(AssertionError, 'must never be packaged'):
                check_plan(plan, set())
        manifest = json.loads((ROOT / 'scripts/package-third-party.json').read_text(encoding='utf-8'))
        self.assertFalse(any(Path(e['destination']).name.lower() == 'nvngx_dlssnr.dll'
                             for e in manifest['binaries']))

    def test_every_assetdb_path_is_shipped_or_declared_not_shipped(self):
        self.assertEqual(assetdb_paths('std::string d = assetdb_file();\nreturn d + "\\\\new_data";\n}'),
                         ({'data/assetdb/new_data'}, 0))
        self.assertEqual(assetdb_paths('auto d = assetdb_file();\nreturn d;\n}')[1], 1)
        used = layer_assetdb_paths()
        self.assertEqual(sorted(used - set(NOT_SHIPPED)), [], 'ship it, or declare it in NOT_SHIPPED and tell players')
        self.assertEqual(sorted(set(NOT_SHIPPED) - used), [], 'NOT_SHIPPED names a path the layer no longer opens')

    def test_player_texts_do_not_promise_unshipped_data(self):
        self.assertTrue(text_problems('x', '- All 71 cutout masks load; 17 were rejected before.'))
        self.assertTrue(text_problems('x', '- Opacity micromaps work again in High and Ultra.\n- Water is not active.'))
        self.assertFalse(text_problems('x', '- Opacity micromaps are not active in\n  the download.'))
        texts = player_texts()
        self.assertGreaterEqual(len(texts), 6)
        self.assertEqual([p for t in texts for p in text_problems(t.name, t.read_text(encoding='utf-8'))], [])
        sticky = ROOT / 'docs/release/nexus/sticky_post.bbcode'
        self.assertLess(len(sticky.read_text(encoding='utf-8')), 5000, 'Nexus refuses a longer sticky post')

    def test_source_runtime_inputs_in_package_plan(self):
        required = runtime_files()
        self.assertTrue({'shaders/rt/alpha_fs.txt', 'shaders/rt/camera_fade_fs.txt',
                         'bg3rtx.ini', 'data/assetdb/bg3rtx_assetdb.bin'} <= required)
        # A future data type must be picked up without extending a suffix whitelist.
        self.assertEqual(direct_paths(r'root_dir() + "\\data\\new.runtime";'),
                         {'data/new.runtime'})
        (ROOT / '.scratch').mkdir(exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='pkg-runtime-', dir=ROOT / '.scratch') as temp:
            plan = PLAN
            if plan is None:
                ps = shutil.which('pwsh') or shutil.which('powershell')
                self.assertIsNotNone(ps, 'PowerShell required for the real package plan')
                result = subprocess.run([ps, '-NoProfile', '-NonInteractive', '-ExecutionPolicy',
                                         'Bypass', '-File', str(ROOT / 'scripts/package.ps1'),
                                         '-DryRun', '-Version', 'runtime-test', '-OutDir', temp],
                                        capture_output=True, text=True, timeout=60)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                plan = Path(temp) / 'BG3RTX-runtime-test/payload-list.json'
            entries = check_plan(plan, required)
            # Prove the original omission is rejected even when files.txt agrees with it.
            broken = Path(temp) / 'missing-alpha.json'
            for table in ('alpha_fs.txt', 'camera_fade_fs.txt'):
                broken.write_text(json.dumps([e for e in entries if e['Destination'].replace('\\', '/')
                                             != 'shaders/rt/' + table]), encoding='utf-8')
                with self.assertRaisesRegex(AssertionError, table):
                    check_plan(broken, required)
        print(f'Runtime package guard: {len(required)} source dependencies covered', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('--plan', type=Path, help='Existing package payload-list.json (verify_rc)')
    args, remaining = parser.parse_known_args()
    PLAN = args.plan
    unittest.main(argv=[__file__, *remaining], verbosity=2)
