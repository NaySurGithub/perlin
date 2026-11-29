#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../.."
out=${1:-/tmp/perlin-ui-fractional-text}
mkdir -p "$(dirname "$out")"
"${CXX:-g++}" -std=c++23 -O1 -g0 -ffunction-sections -fdata-sections -DPERLIN_UI_VISUAL_BITMAP_ONLY -Isrc \
  tests/ui_fractional_text_selftest.cpp tools/ui_visual/bitmap_only_ten.cpp \
  src/client/ui/draw/{Canvas,Color,SceneView,Style,Text}.cpp \
  src/client/systems/text/{McFont,FontProviderTables,FormatCodes}.cpp \
  src/util/{JsonValue,Resources,Paths}.cpp -Wl,--gc-sections -pthread -o "$out"
"$out"
