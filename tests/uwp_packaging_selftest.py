#!/usr/bin/env python3
"""Static package checks and synthetic Conduit patch/rollback regression tests.

These fixtures exercise the adapter's fail-closed behavior; they are not a
replacement for compiling the actual upstream revision on a Windows runner.
"""
import importlib.util
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from pathlib import Path

sys.dont_write_bytecode = True
root = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('prepare_conduit', root / 'tools/uwp/prepare_conduit.py')
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)
ns = {'p': 'http://schemas.microsoft.com/appx/manifest/foundation/windows10',
      'uap': 'http://schemas.microsoft.com/appx/manifest/uap/windows10'}
manifest = ET.parse(root / 'packaging/xbox/Package.appxmanifest').getroot()
assert manifest.find('p:Identity', ns).attrib['ProcessorArchitecture'] == 'x64'
assert manifest.find('p:Identity', ns).attrib['Publisher'] == 'CN=PerlinXboxDev'
app = manifest.find('p:Applications/p:Application', ns)
assert app.attrib['Executable'] == 'Perlin.exe' and app.attrib['EntryPoint'] == 'Perlin.App'
for key in ('Square150x150Logo', 'Square44x44Logo'):
    path = app.find('uap:VisualElements', ns).attrib[key].replace('\\', '/')
    assert (root / 'packaging/xbox' / path).is_file()
assert (root / 'packaging/xbox/Assets/StoreLogo.png').is_file()
assert 'runFullTrust' not in ET.tostring(manifest, encoding='unicode')
assert not (root / 'packaging/xbox/Probe.cpp').exists()
assert not (root / '.github/workflows/xbox-probe.yml').exists()
workflow = (root / '.github/workflows/uwp.yml').read_text()
assert workflow.startswith('name: uwp\n')
assert 'Build-Uwp.ps1' in workflow and 'Sign-Uwp.ps1' in workflow
assert 'PERLIN_UWP_PFX_BASE64' not in workflow.split('name: Sign Xbox sideload package')[0]
assert 'perlin_uwp_stage' in (root / 'packaging/xbox/Build-Uwp.ps1').read_text()
assert 'add_executable(Perlin WIN32 ${PERLIN_SOURCES}' in (root / 'CMakeLists.txt').read_text()
print('UWP manifest, assets, real game target, workflow, signing separation: passed')

fixtures = {
 'src/d3d12/d3d12_swapchain.cpp': '''static_cast<HWND>(desc_.window.window)
 HWND hwnd_ = nullptr;
 tearing_ = device_.instance_info().tearing;
 DXGI_SWAP_EFFECT_FLIP_DISCARD
 CreateSwapChainForHwnd(q, hwnd_, &sd, nullptr, nullptr, sc1.put());
 CreateSwapChainForHwnd(q, hwnd_, &sd, nullptr, nullptr, sc1.put());
 device_.instance_info().factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
 if (!hwnd_ || IsIconic(hwnd_)) return;
''',
 'src/d3d12/d3d12_instance.cpp': '''lib.d3d12 = LoadLibraryW(L"d3d12.dll");
 other_dynamic_imports();
 if (options_.hooks.dxgi_create_factory) {}
''',
 'src/d3d12/d3d12_device.cpp': '''CreateEventW(nullptr, FALSE, FALSE, nullptr);
 WaitForSingleObject(event.get(), left);
''',
 'src/render_profile.cpp': '''#include <windows.h>
        MEMORYSTATUSEX memory{};
        GlobalMemoryStatusEx(&memory);
#elif defined(__APPLE__)
''',
}
def git(repo, *args):
    return subprocess.check_output(['git', '-C', str(repo), *args], stderr=subprocess.STDOUT, text=True).strip()

def make_repo(path, broken=False):
    path.mkdir()
    git(path, 'init', '-q')
    for name, text in fixtures.items():
        p = path / name
        p.parent.mkdir(parents=True, exist_ok=True)
        if broken and name.endswith('render_profile.cpp'):
            text = text.replace('MEMORYSTATUSEX memory{};', 'changed_upstream;')
        p.write_text(text)
    git(path, 'add', '.')
    git(path, '-c', 'user.name=Test', '-c', 'user.email=test@example.invalid', 'commit', '-qm', 'fixture')

def reject(path):
    try:
        mod.prepare(path)
    except ValueError:
        return
    raise AssertionError('expected rejection')

with tempfile.TemporaryDirectory() as temp:
    path = Path(temp) / 'good'
    make_repo(path)
    revision = git(path, 'rev-parse', 'HEAD')
    assert mod.prepare(path) == revision
    assert (path / '.perlin-uwp-prepared').read_text().strip() == revision
    s = (path / 'src/d3d12/d3d12_swapchain.cpp').read_text()
    assert s.count('CreateSwapChainForCoreWindow(') == 2 and 'CreateSwapChainForHwnd' not in s
    assert 'IUnknown*' in s and 'MakeWindowAssociation' not in s
    assert 'LoadLibraryW' not in (path / 'src/d3d12/d3d12_instance.cpp').read_text()
    assert 'CreateEventExW' in (path / 'src/d3d12/d3d12_device.cpp').read_text()
    assert 'AppMemoryUsageLimit' in (path / 'src/render_profile.cpp').read_text()
    reject(path)
    broken = Path(temp) / 'broken'
    make_repo(broken, True)
    reject(broken)
    assert not git(broken, 'status', '--porcelain')
    dirty = Path(temp) / 'dirty'
    make_repo(dirty)
    (dirty / 'new-file').write_text('dirty')
    reject(dirty)
print('Conduit transformation, revision recording, dirty checkout rejection, upstream mismatch atomic preflight: passed')
