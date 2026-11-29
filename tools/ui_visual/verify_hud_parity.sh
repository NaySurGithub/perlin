#!/usr/bin/env bash
# Uses the extracted packs, never copies them into the source archive.
set -euo pipefail
cd "$(dirname "$0")/../.."
if (( $# < 4 )); then echo 'usage: verify_hud_parity.sh OUTPUT_DIR HIGH_PACK NEXT_PACK LOW_PACK [VANILLA_PACK]' >&2; exit 2; fi
out=$(realpath -m "$1"); shift
roots=("$PWD/tools/ui_visual/hud_parity_fixture" "$@")
if (( $# == 3 )); then roots+=("$PWD/tools/ui_visual/swim_fixture"); fi
mkdir -p "$out"
if [[ -z ${PERLIN_UI_CAPTURE:-} ]]; then tools/ui_visual/build.sh "$out/capture"; PERLIN_UI_CAPTURE="$out/capture"; fi
export LIBGL_ALWAYS_SOFTWARE=1 PERLIN_UI_VISUAL_BG=0.25
export PERLIN_UI_VISUAL_DATA="$PWD/tools/ui_visual/hud_parity_fixture/state.json" PERLIN_UI_VISUAL_TIME=0.75
capture() {
    local result=0
    xvfb-run -a -s '-screen 0 1600x800x24 +extension GLX' "$PERLIN_UI_CAPTURE" "$@" "${roots[@]}" || result=$?
    # Missing vanilla assets are reported separately by the capture utility.
    if (( result != 0 && result != 3 )); then return "$result"; fi
}
for scale in 1 2 3 4; do
    capture hud_parity.screen 400 200 "$scale" "$out/hud-$scale.png" > "$out/hud-$scale.log" 2>&1
    head -5 "$out/hud-$scale.log"
done
export PERLIN_UI_VISUAL_DATA="$PWD/tools/ui_visual/swim_fixture/duels.json"
for elapsed in 0 0.09 0.179 0.181 0.25; do
    export PERLIN_UI_VISUAL_EXIT_ELAPSED="$elapsed"
    capture hud_parity.form_exit 640 360 1 "$out/exit-$elapsed.png" > "$out/exit-$elapsed.log" 2>&1
    grep -E 'exit_duration=|batches=' "$out/exit-$elapsed.log"
done
python3 - "$out" <<'PY'
import pathlib, re, sys
out=pathlib.Path(sys.argv[1])
for scale in (1,2,3,4):
    data=(out/f'hud-{scale}.log').read_text()
    assert 'missing_controls=0 unresolved_vars=0 missing_textures=0' in data, data
    assert int(re.search(r'\bbatches=(\d+)',data)[1])>0, data
for elapsed in ('0','0.09','0.179','0.181','0.25'):
    data=(out/f'exit-{elapsed}.log').read_text()
    duration,remaining=map(float,re.search(r'exit_duration=([0-9.]+) remaining=([0-9.]+)',data).groups())
    assert abs(duration-.23)<.001, data
    assert abs(remaining-max(0,.23-float(elapsed)))<.001, data
    batches=int(re.search(r'\bbatches=(\d+)',data)[1])
    assert (batches>0)==(float(elapsed)<.18), data
print('SwimGG HUD and authored exit duration regression passed')
PY
