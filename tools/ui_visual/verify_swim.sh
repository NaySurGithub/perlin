#!/usr/bin/env bash
# Render representative form data against the user's original extracted packs.
# Pass the three pack roots in UI priority order, then an optional vanilla resource pack root.
set -euo pipefail
cd "$(dirname "$0")/../.."
if (( $# < 4 )); then
  echo 'usage: verify_swim.sh OUTPUT_DIR HIGHEST_PACK NEXT_PACK LOWEST_PACK [VANILLA_PACK]' >&2
  exit 2
fi
out=$(realpath -m "$1"); shift
mkdir -p "$out"
roots=("$@")
fixture="$PWD/tools/ui_visual/swim_fixture"
if (( ${#roots[@]} == 3 )); then
  roots+=("$fixture")
  echo 'No vanilla pack supplied: using limited test-only common-control shim, vanilla icons may be missing.'
fi
# Optional prebuilt harness for repeat runs.
if [[ -z ${PERLIN_UI_CAPTURE:-} ]]; then
  tools/ui_visual/build.sh "$out/capture"
  PERLIN_UI_CAPTURE="$out/capture"
fi
export LIBGL_ALWAYS_SOFTWARE=1
for form in game duels regions ffa; do
  export PERLIN_UI_VISUAL_DATA="$fixture/$form.json" PERLIN_UI_VISUAL_TIME=0.35
  status=0
  xvfb-run -a -s '-screen 0 1280x720x24 +extension GLX' "$PERLIN_UI_CAPTURE" server_form.long_form 640 360 2 "$out/$form.png" "${roots[@]}" > "$out/$form.log" 2>&1 || status=$?
  if (( status != 0 && status != 3 )); then cat "$out/$form.log"; exit "$status"; fi
  echo "$form status=$status (3 means missing dependencies; inspect log)"
  head -4 "$out/$form.log"
done
export PERLIN_UI_VISUAL_DATA="$fixture/ffa.json" PERLIN_UI_VISUAL_TIME=0.65 PERLIN_UI_VISUAL_HOVER=150,135
status=0
xvfb-run -a -s '-screen 0 1280x720x24 +extension GLX' "$PERLIN_UI_CAPTURE" server_form.long_form 640 360 2 "$out/ffa-hover.png" "${roots[@]}" > "$out/ffa-hover.log" 2>&1 || status=$?
if (( status != 0 && status != 3 )); then cat "$out/ffa-hover.log"; exit "$status"; fi
