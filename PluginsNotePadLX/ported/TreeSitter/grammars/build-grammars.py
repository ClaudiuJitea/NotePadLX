#!/usr/bin/env python3
"""Downloads and compiles tree-sitter grammars for the TreeSitter plugin of NotePadLX (upstream: build-grammars.ps1).

    python3 build-grammars.py [--out DIR] [--sources DIR] LANGUAGE... | --all | --list

LANGUAGE is a name such as python, c-sharp or tsx. Each grammar of grammars.json that has it is downloaded from GitHub,
compiled with $CC (cc) into DIR/tree-sitter-<language>.so, and its queries are written to DIR/<language>-highlights.scm,
-locals.scm, -injections.scm and -tags.scm. DIR is ~/.config/notepadlx/plugins/Config/TreeSitterGrammars by default.
A grammar without generated sources also needs npm (tree-sitter-cli). --sources: a folder with <repository>.tar.gz files
to use in place of the download. GPL v2 or later.
"""
import argparse, io, json, os, pathlib, shutil, subprocess, sys, tarfile, tempfile, urllib.error, urllib.request

HERE = pathlib.Path(__file__).resolve().parent
KINDS = ('highlights', 'locals', 'injections', 'tags')
PARTS = {'tsx': 'typescript', 'ocaml_interface': 'ocaml', 'fsharp_signature': 'fsharp', 'php_only': 'php',
         'markdown_inline': 'markdown', 'dtd': 'xml'}  # a second grammar of another one's repository


def repo_name(entry):
    return entry['repo'].split('/')[-1]


def language(entry):
    return entry.get('name') or repo_name(entry).removeprefix('tree-sitter-')


def download(entry, sources):
    name = repo_name(entry)
    if sources:
        return (pathlib.Path(sources) / f'{name}.tar.gz').read_bytes()
    base = f"https://github.com/{entry['repo']}"
    for url in (f"{base}/releases/download/{entry['tag']}/{name}.tar.gz", f"{base}/archive/refs/tags/{entry['tag']}.tar.gz"):
        try:
            print('Downloading', url, flush=True)
            with urllib.request.urlopen(url, timeout=60) as r:
                return r.read()
        except urllib.error.HTTPError as e:
            if e.code != 404:
                raise
    raise RuntimeError(f"no source archive for {entry['repo']} {entry['tag']}")


def extract(data, to):
    with tarfile.open(fileobj=io.BytesIO(data)) as tar:
        tar.extractall(to, filter='data')
    # GitHub's archives have one top folder, the release archives none
    entries = list(to.iterdir())
    if len(entries) == 1 and entries[0].is_dir() and not (to / 'src').exists():
        return entries[0]
    return to


def queries(spec, kind, repo_dir, grammar_dir):
    names = spec if isinstance(spec, list) else [spec] if spec else [f'queries/{kind}.scm']
    out = []
    for name in names:
        candidates = [repo_dir / name, grammar_dir / name, HERE / name]
        found = next((c for c in candidates if c.is_file()), None)
        if not found and name.startswith('node_modules/'):  # another grammar's query (cpp needs c's): "tree-sitter-c/..."
            out.append(('needs', name.removeprefix('node_modules/')))
        elif found:
            out.append(('file', found))
    return out


def build(entry, out, config, sources, work):
    repo_dir = extract(download(entry, sources), work / repo_name(entry))
    meta = repo_dir / 'tree-sitter.json'
    if meta.is_file():
        grammars = json.loads(meta.read_text(encoding='utf-8')).get('grammars', [])
    else:
        grammars = [{'name': language(entry), 'path': '.'}]
    built = []
    for g in grammars:
        grammar_dir = repo_dir / (g.get('path') or '.')
        src = grammar_dir / 'src'
        name = g['name']
        if not (src / 'parser.c').is_file():
            if not shutil.which('npm'):
                raise RuntimeError(f'{name} has no generated parser: npm is needed (tree-sitter-cli)')
            subprocess.run(['npm', 'exec', '--yes', 'tree-sitter-cli', '--', 'generate'], cwd=grammar_dir, check=True)
        objects = []
        for source in ['parser.c'] + [s for s in ('scanner.c', 'scanner.cc', 'scanner.cpp') if (src / s).is_file()][:1]:
            cxx = not source.endswith('.c')
            compiler = os.environ.get('CXX', 'c++') if cxx else os.environ.get('CC', 'cc')
            obj = work / f'{name}-{source}.o'
            print('Compiling', name, source, flush=True)
            subprocess.run([compiler, '-c', '-O2', '-fPIC', '-w', '-I', str(src)] + ([] if cxx else ['-std=gnu11']) +
                           [str(src / source), '-o', str(obj)], check=True)
            objects.append((str(obj), cxx))
        linker = os.environ.get('CXX', 'c++') if any(cxx for _, cxx in objects) else os.environ.get('CC', 'cc')
        library = work / f'tree-sitter-{name}.so'
        subprocess.run([linker, '-shared', '-o', str(library)] + [o for o, _ in objects], check=True)

        texts = {}
        for kind in KINDS:
            text = ''
            for what, q in queries(entry.get(kind) or g.get(kind), kind, repo_dir, grammar_dir):
                if what == 'needs':
                    other_name, path = q.split('/', 1)
                    other = next((e for e in config if repo_name(e) == other_name), None)
                    if not other:
                        continue
                    other_dir = work / other_name
                    if not other_dir.exists():
                        other_dir.mkdir()
                        extract(download(other, sources), other_dir)
                    q = next(iter(other_dir.glob('**/' + path)), None)
                    if not q:
                        continue
                text += f'; Source: {q.name}\n{q.read_text(encoding="utf-8")}\n'
            if text:
                texts[kind] = text
        if 'highlights' not in texts:
            print(f'No highlights query for {name}: left out', flush=True)
            continue
        out.mkdir(parents=True, exist_ok=True)
        for kind, text in texts.items():
            (out / f'{name}-{kind}.scm').write_text(text, encoding='utf-8')
        # a new file in place of the old one, which NotePadLX may have loaded
        temporary = out / f'.tree-sitter-{name}.so.new'
        shutil.copyfile(library, temporary)
        os.replace(temporary, out / f'tree-sitter-{name}.so')
        built.append(name)
        print('Built', name, flush=True)
    return built


def main():
    config = json.loads((HERE / 'grammars.json').read_text(encoding='utf-8'))['grammars']
    default = pathlib.Path(os.environ.get('XDG_CONFIG_HOME') or pathlib.Path.home() / '.config') / 'notepadlx/plugins/Config/TreeSitterGrammars'
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('languages', nargs='*')
    ap.add_argument('--all', action='store_true')
    ap.add_argument('--list', action='store_true')
    ap.add_argument('--out', type=pathlib.Path, default=default)
    ap.add_argument('--sources')
    a = ap.parse_args()
    if a.list:
        print('\n'.join(sorted([language(e) for e in config] + list(PARTS))))
        return 0
    wanted = [PARTS.get(name, name) for name in a.languages]
    entries = [e for e in config if a.all or language(e) in wanted]
    missing = [name for name in wanted if name not in [language(e) for e in config]]
    if missing or not entries:
        print('Not in grammars.json:', ', '.join(missing) or 'nothing asked for (see --help)', file=sys.stderr)
        return 1
    failed = 0
    for entry in entries:
        with tempfile.TemporaryDirectory(prefix='nplx-tree-sitter-') as work:
            work = pathlib.Path(work)
            (work / repo_name(entry)).mkdir()
            try:
                build(entry, a.out, config, a.sources, work)
            except (OSError, RuntimeError, tarfile.TarError, subprocess.CalledProcessError) as e:
                print(f'{language(entry)}: {e}', file=sys.stderr, flush=True)
                failed += 1
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
