#!/usr/bin/env python3
"""Records a decision about a plugin of the list in status.json (kept by gen_status.py: "manual").

    tools/set_status.py "<plugin name>" unsupported "the reason"
    tools/set_status.py "<plugin name>" planned
"""
import json
import os
import sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
STATUS = os.path.join(HERE, 'status.json')


def main():
    if len(sys.argv) < 3 or sys.argv[2] not in ('unsupported', 'planned', 'ported'):
        sys.exit(__doc__)
    name, status = sys.argv[1], sys.argv[2]
    reason = sys.argv[3] if len(sys.argv) > 3 else ''
    with open(STATUS, encoding='utf-8') as f:
        data = json.load(f)
    for e in data['plugins']:
        if e['name'] == name:
            e['status'] = status
            e['reason'] = reason
            e['manual'] = True
            break
    else:
        sys.exit(f'no plugin named {name!r} in status.json')
    with open(STATUS, 'w', encoding='utf-8') as f:
        json.dump(data, f, indent=1, ensure_ascii=False)
        f.write('\n')


if __name__ == '__main__':
    main()
