#!/usr/bin/env bash
# Replay representative SwimGG title routes with the production form validator.
# The original server form packet payloads are not available in the supplied log.
set -euo pipefail
cd "$(dirname "$0")/../.."
if (( $# < 4 )); then
  echo 'usage: verify_form_entrance.sh OUTPUT_DIR HIGHEST_PACK NEXT_PACK LOWEST_PACK [VANILLA_PACK]' >&2
  exit 2
fi
out=$(realpath -m "$1"); shift
mkdir -p "$out/fixtures"
roots=("$@")
fixture="$PWD/tools/ui_visual/swim_fixture"
if (( ${#roots[@]} == 3 )); then roots+=("$fixture"); fi
if [[ -z ${PERLIN_UI_CAPTURE:-} ]]; then
  tools/ui_visual/build.sh "$out/capture"
  PERLIN_UI_CAPTURE="$out/capture"
fi
python3 - "$fixture" "$out/fixtures" <<'PY'
import json, pathlib, sys
base, out = map(pathlib.Path, sys.argv[1:])
titles = {
    'server-region':'Select Server Region', 'party':'Party Menu', 'event-create':'Create an Event',
    'event-list':'Events Available', 'cosmetics':'Cosmetics', 'cosmetics-preview':'Cosmetics Preview',
    'ranked':'Ranked', 'bot-duels':'Bot Duels', 'social':'Social & Friends', 'kit-editor':'Kit Editor',
    'replays':'Your Replays', 'clans':'Clans & Friends', 'generic':'Default Settings',
}
for key, title in titles.items():
    data = json.loads((base/'game.json').read_text())
    data['bindings']['#title_text'] = '\u00a72' + title
    (out/(key+'.json')).write_text(json.dumps(data, indent=2)+'\n')
data = json.loads((base/'settings.json').read_text())
data['collections']['form_buttons'] = data['collections']['form_buttons'][:2]
data['bindings']['#form_button_contents'] = data['bindings']['#form_button_length'] = 2
(out/'settings-2.json').write_text(json.dumps(data, indent=2)+'\n')
PY
export LIBGL_ALWAYS_SOFTWARE=1
printf 'fixture,time_seconds,validation,unique_button_actions\n' > "$out/results.csv"
for f in "$fixture"/{settings,game,duels,ffa,regions}.json "$out"/fixtures/*.json; do
  name=$(basename "$f" .json)
  for t in 0 .8; do
    prefix="$out/$name-$t"
    status=0
    PERLIN_UI_VISUAL_DATA="$f" PERLIN_UI_VISUAL_TIME="$t" xvfb-run -a \
      -s '-screen 0 960x540x24 +extension GLX' "$PERLIN_UI_CAPTURE" server_form.long_form \
      480 270 1 "$prefix.png" "${roots[@]}" > "$prefix.log" 2>&1 || status=$?
    if (( status != 0 && status != 3 )); then cat "$prefix.log"; exit "$status"; fi
    state=$(grep '^form_button_validation=' "$prefix.log" | cut -d= -f2)
    count=$( (grep -o 'id=fb:[0-9]*' "$prefix.png.scene.txt" || true) | sort -u | wc -l)
    if [[ "$t" == 0 ]]; then
      [[ "$state" == present || "$state" == pending ]]
    else
      [[ "$state" == present && "$count" -gt 0 ]]
    fi
    printf '%s,%s,%s,%s\n' "$name" "$t" "$state" "$count" >> "$out/results.csv"
  done
done
# This is the original regression, not just a check of the final screenshot.
grep -qx 'settings,0,pending,0' "$out/results.csv"
grep -qx 'settings,.8,present,2' "$out/results.csv"
cat "$out/results.csv"
