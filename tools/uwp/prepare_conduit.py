#!/usr/bin/env python3
"""Apply Xbox AppContainer-specific changes to a *separate* Conduit checkout.

All substitutions are checked before any file is written. Never use this checkout
for a desktop build. The source revision is recorded alongside the package.
"""
import argparse
import re
import subprocess
from pathlib import Path


def replace(text, old, new, count=1):
    if text.count(old) != count:
        raise ValueError(f"expected {count} occurrence(s) of {old!r}; upstream changed")
    return text.replace(old, new)


def region(text, begin, end, replacement):
    if text.count(begin) != 1:
        raise ValueError(f"missing/ambiguous start {begin!r}")
    a = text.index(begin)
    b = text.index(end, a + len(begin))
    return text[:a] + replacement + text[b:]


def swapchain(s):
    s = replace(s, 'static_cast<HWND>(desc_.window.window)', 'static_cast<IUnknown*>(desc_.window.window)')
    s = replace(s, 'HWND hwnd_ = nullptr;', 'IUnknown* hwnd_ = nullptr;')
    s = replace(s, 'tearing_ = device_.instance_info().tearing;', 'tearing_ = false;')
    s = replace(s, 'DXGI_SWAP_EFFECT_FLIP_DISCARD', 'DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL')
    s = replace(s, 'CreateSwapChainForHwnd(', 'CreateSwapChainForCoreWindow(', 2)
    s = replace(s, 'hwnd_, &sd, nullptr, nullptr, sc1.put()', 'hwnd_, &sd, nullptr, sc1.put()', 2)
    s = replace(s, 'device_.instance_info().factory->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);', '// CoreWindow is managed by the app lifecycle.')
    s = replace(s, ' || IsIconic(hwnd_)', '')
    return s


def instance(s):
    return region(s, 'lib.d3d12 = LoadLibraryW(', 'if (options_.hooks.dxgi_create_factory)', '''lib.create_device = &D3D12CreateDevice;
                lib.get_debug_interface = &D3D12GetDebugInterface;
                lib.serialize_root_signature = &D3D12SerializeVersionedRootSignature;
                lib.create_factory2 = &CreateDXGIFactory2;
                ''')


def device(s):
    s = replace(s, 'CreateEventW(nullptr, FALSE, FALSE, nullptr)', 'CreateEventExW(nullptr, nullptr, 0, EVENT_MODIFY_STATE | SYNCHRONIZE)')
    s = replace(s, 'WaitForSingleObject(event.get(), left)', 'WaitForSingleObjectEx(event.get(), left, FALSE)')
    return s


def profile(s):
    # UWP process memory budget instead of desktop physical RAM; the latter can
    # badly overstate the usable memory on a console.
    s = replace(s, '#include <windows.h>', '#include <windows.h>\n#include <winrt/Windows.System.h>')
    return region(s, '        MEMORYSTATUSEX memory{};', '#elif defined(__APPLE__)', '''        try {
            info.memory_bytes = winrt::Windows::System::MemoryManager::AppMemoryUsageLimit();
        } catch (...) { info.memory_bytes = 0; }
''')


TRANSFORMS = {
    'src/d3d12/d3d12_swapchain.cpp': swapchain,
    'src/d3d12/d3d12_instance.cpp': instance,
    'src/d3d12/d3d12_device.cpp': device,
    'src/render_profile.cpp': profile,
}


def prepare(root):
    stamp = root / '.perlin-uwp-prepared'
    if stamp.exists():
        raise ValueError('checkout was already transformed; use a fresh checkout')
    status = subprocess.check_output(['git', '-C', str(root), 'status', '--porcelain'], text=True)
    if status.strip():
        raise ValueError('refusing to change a dirty Conduit checkout')
    rev = subprocess.check_output(['git', '-C', str(root), 'rev-parse', 'HEAD'], text=True).strip()
    staged = {name: transform((root / name).read_text(encoding='utf-8')) for name, transform in TRANSFORMS.items()}
    for name, content in staged.items():
        (root / name).write_text(content, encoding='utf-8')
    stamp.write_text(rev + '\n', encoding='utf-8')
    return rev


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('checkout', type=Path)
    args = p.parse_args()
    try:
        print('Prepared UWP Conduit from', prepare(args.checkout.resolve()))
    except (ValueError, OSError, subprocess.CalledProcessError) as e:
        p.exit(1, f'Conduit UWP preparation failed: {e}\n')
