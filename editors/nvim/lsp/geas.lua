-- The geas language server for neovim 0.11 and later. With this directory
-- on the runtimepath, vim.lsp.config finds the file by its name and
-- vim.lsp.enable('geas') starts `geas lsp` for every buffer of the geas
-- filetype, which editors/vim detects. Diagnostics come from geas check,
-- formatting from geas fmt, and the outline from the declarations
return {
    cmd = { 'geas', 'lsp' },
    filetypes = { 'geas' },
    root_markers = { '.git' },
}
