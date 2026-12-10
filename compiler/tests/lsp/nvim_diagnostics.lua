-- Waits for the diagnostics of the current buffer to arrive through the
-- geas language server and writes their count, then each line and column
-- in scalars the way geas check counts them, sorted, to the file
-- LSP_NVIM_OUT names, and quits
local out = os.getenv('LSP_NVIM_OUT')
vim.wait(15000, function()
    return #vim.diagnostic.get(0) > 0
end, 50)
local diagnostics = vim.diagnostic.get(0)
local places = {}
for _, diagnostic in ipairs(diagnostics) do
    local line = vim.api.nvim_buf_get_lines(0, diagnostic.lnum, diagnostic.lnum + 1, false)[1] or ''
    local column = vim.fn.strchars(line:sub(1, diagnostic.col)) + 1
    table.insert(places, (diagnostic.lnum + 1) .. ':' .. column)
end
table.sort(places)
table.insert(places, 1, tostring(#diagnostics))
vim.fn.writefile(places, out)
vim.cmd('qa!')
