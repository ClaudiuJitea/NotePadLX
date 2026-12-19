#!/usr/bin/env python3
"""Writes status.json: every plugin of the Notepad++ x64 list with its Linux port status.

    python3 -I tools/gen_status.py            (run from PluginsNotePadLX/)

Keeps the hand-written entries already in status.json ("status"/"reason"/"port" set by hand win) and fills the rest
from the upstream sources in plugins/: no source, .NET, Delphi, or C/C++ (not ported yet).
"""
import json, os, re, sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LIST = os.path.join(HERE, 'plugin_list_x64.md')
SRC = os.path.join(HERE, 'plugins')
OUT = os.path.join(HERE, 'status.json')

# Windows-only by nature: the reason shown in Plugins Admin
WINDOWS_ONLY = {
    'ActiveX Plugin': 'Windows ActiveX/COM automation',
    'NppUISpy': 'inspects Win32 menus and windows',
    'TopMost': 'Win32 window manager feature (use your desktop\'s "always on top")',
    'MenuIcons': 'Win32 menu icons',
    'Customize Toolbar': 'Win32 toolbar customization',
    'Dark Mode C': 'Win32 dark mode subclassing (NotePadLX themes the UI itself)',
    'BAT Path IntelliSense': 'Windows .bat / .cmd paths',
}

def rows():
    for line in open(LIST, encoding='utf-8'):
        if line.startswith('| ') and not line.startswith('| Plugin name'):
            cols = [c.strip() for c in line.split('|')[1:-1]]
            yield cols[0], cols[1], cols[2]

def language(name):
    d = os.path.join(SRC, re.sub(r'[:<>"/\\|?*]', '_', name))
    if not os.path.isdir(d):
        d = os.path.join(SRC, name.replace('::', '__'))
    if not os.path.isdir(d) or os.path.exists(os.path.join(d, 'SOURCE_NOT_AVAILABLE.md')):
        return 'none'
    counts = {}
    for root, dirs, files in os.walk(d):
        dirs[:] = [x for x in dirs if x != '.git']
        for f in files:
            ext = os.path.splitext(f)[1].lower()
            lang = {'.cpp': 'cpp', '.cxx': 'cpp', '.cc': 'cpp', '.c': 'cpp', '.cs': 'cs', '.pas': 'pas', '.dpr': 'pas',
                    '.py': 'py', '.d': 'd', '.rs': 'rs'}.get(ext)
            if lang:
                counts[lang] = counts.get(lang, 0) + 1
    return max(counts, key=counts.get) if counts else 'none'

def main():
    old = {}
    if os.path.exists(OUT):
        old = {e['name']: e for e in json.load(open(OUT, encoding='utf-8'))['plugins']}
    out = []
    for name, author, homepage in rows():
        e = old.get(name)
        if e and e.get('manual'):
            out.append(e)
            continue
        lang = language(name)
        if name in WINDOWS_ONLY:
            status, reason = 'unsupported', WINDOWS_ONLY[name]
        elif lang == 'none':
            status, reason = 'unsupported', 'no source code published'
        elif lang == 'cs':
            status, reason = 'planned', 'a .NET plugin: needs a C++/Qt rewrite'
        elif lang == 'pas':
            status, reason = 'planned', 'a Delphi plugin: needs a C++/Qt rewrite'
        else:
            status, reason = 'planned', 'not ported yet'
        out.append({'name': name, 'author': author, 'homepage': homepage, 'language': lang,
                    'status': status, 'reason': reason})
    json.dump({'version': 1, 'plugins': out}, open(OUT, 'w', encoding='utf-8'), indent=1, ensure_ascii=False)
    counts = {}
    for e in out:
        counts[e['status']] = counts.get(e['status'], 0) + 1
    print(len(out), 'plugins', counts)

if __name__ == '__main__':
    sys.exit(main())
