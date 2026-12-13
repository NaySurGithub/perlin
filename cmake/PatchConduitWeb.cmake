# Conduit's formatter split the strict equality operator inside EM_JS.
# The Emscripten linker parses this body only after compiling the C++.
set(source "src/webgpu/webgpu_instance.cpp")
file(READ "${source}" contents)
string(REPLACE "getPreferredCanvasFormat() == =" "getPreferredCanvasFormat() ===" patched "${contents}")
if(NOT contents STREQUAL patched)
    file(WRITE "${source}" "${patched}")
endif()
