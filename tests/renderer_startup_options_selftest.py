#!/usr/bin/env python3
"""Source contract: a restart-only device preference must survive backend startup and rebuild."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
gpu = root / 'src/client/systems/renderer/gpu'
source = (gpu / 'RenderContext_rhi.cpp').read_text(encoding='utf-8')
header = (gpu / 'RenderContext_rhi.hpp').read_text(encoding='utf-8')

# Keep the startup request distinct from the selected adapter's effective queue depth.
assert re.search(r'\bbool\s+lowLatencyRequested\s*=\s*false\s*;', header)
init = source.split('bool RenderContext_rhi::Initialize(', 1)[1].split('bool RenderContext_rhi::StartDevice(', 1)[0]
assert init.index('lowLatencyRequested = options.lowLatency;') < init.index('StartDevice(forced, pack, false)')
start = source.split('bool RenderContext_rhi::StartDevice(', 1)[1].split('bool RenderContext_rhi::InitializeOffscreen(', 1)[0]
assert not re.search(r'\boptions\s*\.', start), 'StartDevice has no Options parameter'
# Apply after the adapter/platform defaults and before ring sizing and device initialization.
assert start.index('selected.frames_in_flight') < start.index('if (lowLatencyRequested) s.framesInFlight = 1;')
assert start.index('if (lowLatencyRequested) s.framesInFlight = 1;') < start.index('selected.upload_ring_bytes / s.framesInFlight') < start.index('gpu.Init(s, pack, &error)')
# Rebuild and fallback both call the same startup path without replacing the saved request.
assert source.count('lowLatencyRequested =') == 1
assert 'StartDevice(api, pack, true)' in source
assert 'bringUp(conduit::api_id(previous))' in source
# Verify that Gpu passes the chosen frame count to the actual device.
core = (gpu / 'GpuCore.cpp').read_text(encoding='utf-8')
assert 'dop.frames_in_flight = std::max(1u, s.framesInFlight);' in core
assert 'instance->create_device(dop)' in core
print('renderer_startup_options_selftest OK')
