#!/usr/bin/env python3
"""Partial-release regressions, independent of GitHub and C++ dependencies."""
import importlib.util
import pathlib
import tempfile
import unittest
import zipfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('collect_release', ROOT / 'tools/package/collect_release.py')
release = importlib.util.module_from_spec(spec)
spec.loader.exec_module(release)


class ReleaseAssets(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        self.packages = self.root / 'packages'
        self.folders = self.root / 'folders'
        self.out = self.root / 'release'
        self.packages.mkdir()
        self.folders.mkdir()

    def make_zip(self, name, file='Perlin', data='application'):
        with zipfile.ZipFile(self.packages / name, 'w') as z:
            z.writestr(file, data)

    def collect(self):
        return release.collect(self.packages, self.folders, self.out)

    def test_one_platform_without_web_or_symbols(self):
        self.make_zip('Perlin-linux-x64.zip')
        self.assertEqual(self.collect(), ['Perlin-linux-x64.zip'])

    def test_web_only(self):
        d = self.folders / 'Perlin-web'
        d.mkdir()
        (d / 'index.html').write_text('Perlin')
        self.assertEqual(self.collect(), ['Perlin-web.zip'])

    def test_symbols_are_not_a_build(self):
        d = self.folders / 'Perlin-windows-x64-symbols'
        d.mkdir()
        (d / 'Perlin.pdb').write_text('symbol')
        with self.assertRaisesRegex(ValueError, 'no usable'):
            self.collect()

    def test_no_builds(self):
        with self.assertRaisesRegex(ValueError, 'no usable'):
            self.collect()

    def test_invalid_web(self):
        d = self.folders / 'Perlin-web'
        d.mkdir()
        (d / 'readme.txt').write_text('not a build')
        with self.assertRaisesRegex(ValueError, 'index.html'):
            self.collect()

    def test_nested_zip(self):
        self.make_zip('Perlin-linux-x64.zip', 'Perlin-linux-x64.zip')
        with self.assertRaisesRegex(ValueError, 'another zip'):
            self.collect()

    def test_duplicate_assets(self):
        self.make_zip('Perlin-linux-x64.zip')
        nested = self.packages / 'nested'
        nested.mkdir()
        (nested / 'Perlin-linux-x64.zip').write_bytes((self.packages / 'Perlin-linux-x64.zip').read_bytes())
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            self.collect()

    def test_stale_assets(self):
        self.assertEqual(release.stale_assets(
            ['Perlin.ipa', 'Perlin.apk', 'Perlin-linux-x64.zip', 'Perlin-windows-x64-symbols.zip', 'altstore-source.json', 'downloads.json', 'manual.pdf', 'Perlin-manual.zip'],
            {'Perlin-linux-x64.zip', 'downloads.json'}),
            ['Perlin-windows-x64-symbols.zip', 'Perlin.apk', 'Perlin.ipa', 'altstore-source.json'])

    def test_mixed_release(self):
        self.make_zip('Perlin-linux-x64.zip')
        self.make_zip('Perlin.apk', 'AndroidManifest.xml')
        (self.packages / 'unrelated.zip').write_text('ignore')
        d = self.folders / 'Perlin-windows-x64-symbols'
        d.mkdir()
        (d / 'Perlin.pdb').write_text('symbol')
        self.assertEqual(self.collect(), ['Perlin-linux-x64.zip', 'Perlin-windows-x64-symbols.zip', 'Perlin.apk'])


if __name__ == '__main__':
    unittest.main()
