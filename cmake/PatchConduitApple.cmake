# Compatibility for upstream Metal sources before the platform availability fix.
set(source "src/metal/metal_device.mm")
if(NOT EXISTS "${source}")
    return()
endif()
file(READ "${source}" contents)
set(patched "${contents}")
# DeviceRemoved is explicitly macOS-only; AccessRevoked is also available on iOS.
string(REPLACE
    "if (code == MTLCommandBufferErrorDeviceRemoved || code == MTLCommandBufferErrorAccessRevoked)"
    "bool deviceLost = code == MTLCommandBufferErrorAccessRevoked;\n#if TARGET_OS_OSX\n               deviceLost = deviceLost || code == MTLCommandBufferErrorDeviceRemoved;\n#endif\n               if (deviceLost)"
    patched "${patched}")
# iOS 15 has no recommendedMaxWorkingSetSize. Do not report an invented budget.
string(REPLACE
    "m.device_budget = device_.recommendedMaxWorkingSetSize;\n        m.device_usage = device_.currentAllocatedSize;\n        m.valid = true;"
    "m.device_usage = device_.currentAllocatedSize;\n        if (@available(macOS 10.13, iOS 16.0, *)) {\n            m.device_budget = device_.recommendedMaxWorkingSetSize;\n            m.valid = true;\n        } else {\n            m.valid = false;\n        }"
    patched "${patched}")
if(NOT contents STREQUAL patched)
    file(WRITE "${source}" "${patched}")
endif()
