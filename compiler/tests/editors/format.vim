" Runs gggqG over every file in the argument list through the Geas
" formatexpr, with $GEAS_BIN first on PATH, and writes the buffer beside
" each file with a .gq suffix and the count of valid location list entries
" with a .loc suffix, then quits
set nocompatible
let s:root = fnamemodify(expand('<sfile>:p'), ':h:h:h:h')
execute 'set runtimepath^=' . fnameescape(s:root . '/editors/vim')
filetype plugin indent on
set noswapfile nobackup nowritebackup
let $PATH = $GEAS_BIN . ':' . $PATH
for s:path in argv()
  execute 'edit! ' . fnameescape(s:path)
  call setloclist(0, [], 'f')
  silent! normal! gggqG
  call writefile(getline(1, '$'), s:path . '.gq')
  let s:valid = len(filter(getloclist(0), 'v:val.valid'))
  call writefile([s:valid], s:path . '.loc')
endfor
qall!
