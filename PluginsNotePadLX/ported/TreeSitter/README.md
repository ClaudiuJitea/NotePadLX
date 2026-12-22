# TreeSitter for NotePadLX

Port of [NppTreeSitter](https://github.com/Thorium/NppTreeSitter) 1.4.3 by Tuomas Hietanen: syntax highlighting, folding
and syntax-aware commands from [tree-sitter](https://tree-sitter.github.io/) grammars.

The JSON grammar comes with the plugin: open a `.json` file and choose **Install Missing Bundled Grammar**. For the other
languages the same command offers to download the grammar's source from GitHub and compile it (needs `python3` and a C
compiler; `sudo apt install build-essential`). From a terminal, in the plugin's folder:

```sh
python3 grammars/build-grammars.py --list            # the languages
python3 grammars/build-grammars.py python rust tsx   # build and install some
```

Grammars are in `~/.config/notepadlx/plugins/Config/TreeSitterGrammars` as `tree-sitter-<language>.so` with their queries
`<language>-highlights.scm`, `-locals.scm`, `-injections.scm` and `-tags.scm`. They appear in the Language menu after a restart.

What differs from the Windows plugin is in the `NPLX:` lines of `TreeSitter.cpp`.
