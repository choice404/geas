# Editor support

So this directory holds what an editor needs to read Geas: a vim plugin that works the same in vim and neovim, plain vimscript, a neovim language server config for `geas lsp`, and a VS Code extension that is nothing but JSON, no node modules and no build step. Both color the same words, the hard keywords the lexer reads and the builtin names the parser and checker read, and `make test-editors` holds them to `geas dump-keywords` both ways, so a keyword the compiler gains or drops fails the gate until the syntax files follow it.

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
ln -s ~/projects/geas/editors/vscode ~/.vscode/extensions/geas-1.17.0
```

It gives `.geas` files the TextMate grammar in `syntaxes/geas.tmLanguage.json`, the comment toggles, bracket matching, auto closing pairs, and four space indents. The grammar is a plain TextMate grammar under the scope `source.geas`, so any other editor that reads TextMate grammars can load the same file.

The extension colors, and that is all it does. A language client in VS Code is a node package with a build behind it, which this directory does not carry, so the diagnostics, formatting, and outline of `geas lsp` reach VS Code through a generic language client extension, any of the ones that start a command for a language id, pointed at `geas lsp` for the `geas` language.

## The language server

`geas lsp` is a language server on standard input and output, see [docs/lsp.md](../docs/lsp.md) for every request it answers. It checks each open buffer through the very front end `geas check` runs, with the buffers you have open standing in for their files and every other import read from disk, so the faults it publishes are the ones `:make` would list, at the same lines and columns. It formats a buffer through `geas fmt`, one edit over the whole text, lists the declarations of a file, the contracts and their vows, pledges, clauses, signals, remedies, subcontracts, and course, as an outline, and follows a name: go to definition lands on where it is declared, across imports too, hover shows its declaration line, the type the checker gave a local, and the comment above it, and find references lists every use of it in the open buffers and the files they import. Inside a call it shows the callee's signature with the parameter you are on, from the `(` and every `,` on. Edits reach it as ranges, so a keystroke sends the few characters it changed, not the whole file. `geas` has to be on `PATH`, and a file that imports `std` needs `GEAS_HOME` set in the editor's environment, the way `geas check` does.

`editors/nvim/lsp/geas.lua` is the config for neovim 0.11 and later. Put `editors/nvim` on the runtimepath beside `editors/vim`, which gives the buffer its `geas` filetype, and enable it:

```lua
vim.opt.runtimepath:append(vim.fn.expand("~/projects/geas/editors/vim"))
vim.opt.runtimepath:append(vim.fn.expand("~/projects/geas/editors/nvim"))
vim.lsp.enable("geas")
```

`vim.lsp.config` finds `lsp/geas.lua` on the runtimepath by its name, so the config needs no other line, and `vim.lsp.config("geas", { cmd = { "/path/to/geas", "lsp" } })` before the enable points it at a `geas` off `PATH`. On a neovim older than 0.11 start it from an autocommand instead:

```lua
vim.api.nvim_create_autocmd("FileType", {
    pattern = "geas",
    callback = function(args)
        vim.lsp.start({ name = "geas", cmd = { "geas", "lsp" },
            root_dir = vim.fs.root(args.buf, { ".git" }) })
    end,
})
```

Then `vim.lsp.buf.format()` runs the buffer through `geas fmt`, the outline pickers read the symbols, and the faults land in `vim.diagnostic` as you type. Neovim 0.11 maps `K` to hover, `grr` to references, `grn` to rename, and `gO` to the outline on its own, `CTRL-]` goes to the definition through the server's tagfunc, and `CTRL-X CTRL-O` in insert mode completes through the server's omnifunc, `CTRL-S` in insert mode shows the signature of the call; `gd` stays vim's own search, so map it if you want it on the server, and turn on completion as you type, which opens the menu after every `.`:

```lua
vim.api.nvim_create_autocmd("LspAttach", {
    callback = function(args)
        local client = vim.lsp.get_client_by_id(args.data.client_id)
        vim.keymap.set("n", "gd", vim.lsp.buf.definition, { buffer = args.buf })
        vim.keymap.set("n", "<leader>rn", vim.lsp.buf.rename, { buffer = args.buf })
        vim.lsp.completion.enable(true, client.id, args.buf, { autotrigger = true })
    end,
})
```

A rename opened under a root, a `.git` directory above the file in the config above, also edits the files under that root that import the declaration and are not open, and neovim opens them in hidden buffers to apply it, so `:wa` writes them all. `make test-lsp` starts a headless neovim with this setup on a faulted file and holds what it shows to `geas check`.
