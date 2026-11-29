#!/usr/bin/env python3
"""Inventory UI features in pack trees, including JSON with comments.
Counts lexical property occurrences (not active controls or coverage assertions).
"""
import argparse
import collections
import json
import re
from pathlib import Path

FIELDS = ('binding_type', 'binding_condition', 'resolve_sibling_scope',
          'anim_type', 'play_event', 'start_event', 'end_event', 'reset_event',
          'animation_reset_name', 'destroy_at_end', 'reversible', 'focus_enabled',
          'focus_identifier', 'renderer', 'type', 'texture_file_system')
STRING = r'"(?:\\.|[^"\\])*"'
TOKEN = re.compile(STRING + r'|//[^\n]*|/\*[\s\S]*?\*/')
PROPERTY = re.compile(r'"(' + '|'.join(FIELDS) + r')"\s*:\s*(' + STRING + r'|true|false|null|-?\d+(?:\.\d+)?)')

def audit(root):
    counts = {name: collections.Counter() for name in FIELDS}
    files = set()
    for path in root.rglob('*.json'):
        if 'ui' not in path.relative_to(root).parts[:-1]:
            continue
        files.add(path)
    for path in sorted(files):
        text = path.read_text(encoding='utf-8-sig', errors='replace')
        text = TOKEN.sub(lambda m: '' if m.group().startswith('/') else m.group(), text)
        for m in PROPERTY.finditer(text):
            value = json.loads(m.group(2))
            counts[m.group(1)][str(value)] += 1
    return {'method': 'Lexical declarations in extracted UI JSON files, including duplicate pack versions. Not runtime coverage.',
            'ui_json_files': len(files), 'properties': {k: dict(v.most_common()) for k, v in counts.items()}}

if __name__ == '__main__':
    p = argparse.ArgumentParser(); p.add_argument('pack_root', type=Path); p.add_argument('output', type=Path)
    a = p.parse_args(); a.output.write_text(json.dumps(audit(a.pack_root), indent=2) + '\n')
