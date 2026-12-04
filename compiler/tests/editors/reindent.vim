" Reindents every file in the argument list with the Geas indent file and
" writes each beside itself with a .vim suffix, then quits
set nocompatible
let s:root = fnamemodify(expand('<sfile>:p'), ':h:h:h:h')
execute 'set runtimepath^=' . fnameescape(s:root . '/editors/vim')
filetype plugin indent on
set noswapfile nobackup nowritebackup
for s:path in argv()
  execute 'edit! ' . fnameescape(s:path)
  setlocal filetype=geas
  silent normal! gg=G
  execute 'silent write! ' . fnameescape(s:path . '.vim')
endfor
qall!
