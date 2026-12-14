#!/usr/bin/env bash
set -euo pipefail

jsonui_source=${PERLIN_JSONUI_DIR:-third_party/jsonui}
jsonui_build=${PERLIN_UI_VISUAL_JSONUI_BUILD:-build/ui-visual-jsonui}
cmake -S "$jsonui_source" -B "$jsonui_build" \
  -DCMAKE_CXX_COMPILER="${CXX:-g++}" -DCMAKE_BUILD_TYPE=Release \
  -DJSONUI_REFERENCE_PARSER=ON -DJSONUI_BUILD_TESTS=OFF \
  -DJSONUI_BUILD_TOOLS=OFF -DJSONUI_BUILD_WEB_PREVIEW=OFF
cmake --build "$jsonui_build" --target jsonui --parallel "${PERLIN_BUILD_JOBS:-2}"
jsonui_include=(-I"$jsonui_source/include")
jsonui_link=("$jsonui_build/libjsonui.a")
