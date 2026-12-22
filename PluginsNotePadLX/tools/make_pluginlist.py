#!/usr/bin/env python3
"""Builds the release assets and pluginlist.json of the NotePadLX plugins.

    python3 -I tools/make_pluginlist.py --build ../build-plugins/plugins --dist ../dist-plugins \
        --base-url https://github.com/<owner>/NotePadLX/releases/download/plugins-YYYY.MM.DD

For each ported/<Name>/port.json, every file of <build>/<Name>/ becomes the asset <Name>-<version>-<path>
('/' replaced by '__', other special characters by '_') in --dist, listed in pluginlist.json with its URL and SHA-256. The upstream plugins that are
not ported (status.json) are listed under "unsupported" with their reason. Writes pluginlist.json next to this
folder (PluginsNotePadLX/pluginlist.json) unless --out is given, and marks the ported plugins in status.json.
"""
import argparse, hashlib, json, os, re, shutil, sys

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--build', required=True, help='the plugins folder of a PluginsNotePadLX build')
    ap.add_argument('--dist', required=True, help='where to put the release assets')
    ap.add_argument('--base-url', required=True, help='the release download URL the assets are published at')
    ap.add_argument('--out', default=os.path.join(HERE, 'pluginlist.json'))
    a = ap.parse_args()

    os.makedirs(a.dist, exist_ok=True)
    status_path = os.path.join(HERE, 'status.json')
    status = json.load(open(status_path, encoding='utf-8'))
    by_name = {e['name']: e for e in status['plugins']}

    plugins = []
    assets = set()
    ported_dir = os.path.join(HERE, 'ported')
    for name in sorted(os.listdir(ported_dir)):
        meta_path = os.path.join(ported_dir, name, 'port.json')
        if not os.path.exists(meta_path):
            continue
        meta = json.load(open(meta_path, encoding='utf-8'))
        folder = meta['folder-name']
        built = os.path.join(a.build, folder)
        if not os.path.exists(os.path.join(built, folder + '.so')):
            print(f'skip {folder}: not built', file=sys.stderr)
            continue
        files = []
        for root, _, fs in os.walk(built):
            for f in sorted(fs):
                full = os.path.join(root, f)
                rel = os.path.relpath(full, built).replace(os.sep, '/')
                # GitHub changes other characters in the name of an asset, and the URL would not match
                asset = re.sub(r'[^A-Za-z0-9._-]', '_', f"{folder}-{meta['version']}-{rel.replace('/', '__')}")
                if asset.lower() in assets:
                    sys.exit(f'two files would be the asset {asset}')
                assets.add(asset.lower())
                shutil.copyfile(full, os.path.join(a.dist, asset))
                sha = hashlib.sha256(open(full, 'rb').read()).hexdigest()
                files.append({'path': rel, 'url': a.base_url.rstrip('/') + '/' + asset, 'sha256': sha})
        entry = {k: meta[k] for k in ('folder-name', 'display-name', 'version', 'author', 'category', 'stability',
                                      'description', 'homepage', 'upstream') if k in meta}
        entry['files'] = files
        plugins.append(entry)
        up = meta.get('upstream-name')
        if up in by_name:
            by_name[up].update({'status': 'ported', 'reason': '', 'port': folder, 'manual': True})

    unsupported = [{'display-name': e['name'], 'reason': e['reason']}
                   for e in status['plugins'] if e['status'] != 'ported']
    out = {'version': 1, 'plugins': plugins, 'unsupported': unsupported}
    json.dump(out, open(a.out, 'w', encoding='utf-8'), indent=1, ensure_ascii=False)
    json.dump(status, open(status_path, 'w', encoding='utf-8'), indent=1, ensure_ascii=False)
    print(f'{len(plugins)} plugins in {a.out}, {len(unsupported)} not ported; assets in {a.dist}')

if __name__ == '__main__':
    sys.exit(main())
