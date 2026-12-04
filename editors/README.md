# Editor support

So this directory holds what an editor needs to read Geas: a vim plugin that works the same in vim and neovim, plain vimscript, and a VS Code extension that is nothing but JSON, no node modules and no build step. Both color the same words, the hard keywords the lexer reads and the builtin names the parser and checker read, and `make test-editors` holds them to `geas dump-keywords` both ways, so a keyword the compiler gains or drops fails the gate until the syntax files follow it.

## Vim and neovim

`editors/vim` is a runtime directory: `ftdetect` sets the `geas` filetype on `*.geas`, `syntax` colors it, `indent` gives each line the indent `geas fmt` gives it, `ftplugin` sets the buffer up, and `compiler` runs `geas check`.

With vim's own packages, link it in as a start package:

```sh
mkdir -p ~/.vim/pack/geas/start
ln -s ~/projects/geas/editors/vim ~/.vim/pack/geas/start/geas
```

Neovim reads `~/.local/share/nvim/site/pack/geas/start/geas` the same way, or with lazy.nvim point a spec at the directory:

```lua
{ dir = "~/projects/geas/editors/vim", ft = "geas" }
```

The ftplugin sets four space indents with `expandtab`, `commentstring` to `// %s`, `formatprg` to `geas fmt -` with a `formatexpr` that runs it, so `gq` runs a selection or `gggqG` a whole file through the formatter, and the `geas` compiler, so `:make` runs `geas check` on the current file and puts every fault in the quickfix list. A fault prints as `path: line:col: error: message` followed by the source line and a caret, so the errorformat is `%f:\ %l:%c:\ %trror:\ %m`, with the indented echo lines and the `[geas] check ok` line skipped. `geas` has to be on `PATH`, and `:make` on a file that imports `std` needs `GEAS_HOME` set the way the command line does.

The indent file walks the buffer the way the formatter does, the brackets open at each line, a declaration's body counted from where the declaration starts, and a line that carries the one above on one level in, and `gg=G` gives every tracked source that is already canonical back exactly as it was. It only decides indents, though. The spaces between tokens, the blank lines, and the folds of a long line are the formatter's, so a file that is not canonical comes out of `gg=G` with canonical indents and the rest as it was, and `gggqG` is the way to the whole layout. A `gq` over part of a file formats that part as if it were a file of its own, so it suits whole declarations; a range that does not parse on its own, a few lines out of the middle of a body, is left as it was and its faults land in the location list against the lines they sit on, where a bare `formatprg` filter would have put the faults in place of the code. The lines inside a block comment keep the indent they have, since they are its text.

## VS Code

`editors/vscode` is the extension itself. Link it into the extensions directory and restart:

```sh
ln -s ~/projects/geas/editors/vscode ~/.vscode/extensions/geas-1.11.0
```

It gives `.geas` files the TextMate grammar in `syntaxes/geas.tmLanguage.json`, the comment toggles, bracket matching, auto closing pairs, and four space indents. The grammar is a plain TextMate grammar under the scope `source.geas`, so any other editor that reads TextMate grammars can load the same file.
