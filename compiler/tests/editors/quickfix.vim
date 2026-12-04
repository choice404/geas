" Reads the geas check output named by the first argument into the quickfix
" list through the Geas compiler file and writes one line per valid entry,
" "line:col:type:text", to the second, then quits
set nocompatible
let s:root = fnamemodify(expand('<sfile>:p'), ':h:h:h:h')
execute 'set runtimepath^=' . fnameescape(s:root . '/editors/vim')
compiler geas
execute 'cgetfile ' . fnameescape(argv(0))
let s:lines = []
for s:item in getqflist()
  if s:item.valid
    call add(s:lines, s:item.lnum . ':' . s:item.col . ':' . s:item.type . ':' . s:item.text)
  endif
endfor
call writefile(s:lines, argv(1))
qall!
