#!/usr/bin/env python3
"""Writes ported/<Folder>/port.json, the author and homepage taken from status.json.

    tools/new_port.py <Folder> "<upstream name>" <version> <category> "<description>" [display name]
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def main():
    if len(sys.argv) < 6:
        sys.exit(__doc__)
    folder, upstream, version, category, description = sys.argv[1:6]
    display = sys.argv[6] if len(sys.argv) > 6 else upstream
    with open(os.path.join(HERE, 'status.json'), encoding='utf-8') as f:
        entry = next((e for e in json.load(f)['plugins'] if e['name'] == upstream), None)
    if not entry:
        sys.exit(f'no plugin named {upstream!r} in status.json')
    port = {
        'upstream-name': upstream,
        'folder-name': folder,
        'display-name': display,
        'version': version,
        'author': entry.get('author', ''),
        'category': category,
        'stability': 'Good',
        'homepage': entry.get('homepage', ''),
        'upstream': entry.get('homepage', ''),
        'description': description,
    }
    os.makedirs(os.path.join(HERE, 'ported', folder), exist_ok=True)
    with open(os.path.join(HERE, 'ported', folder, 'port.json'), 'w', encoding='utf-8') as f:
        json.dump(port, f, indent=2, ensure_ascii=False)
        f.write('\n')


if __name__ == '__main__':
    main()
