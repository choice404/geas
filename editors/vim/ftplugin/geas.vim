" Vim filetype plugin
" Language: Geas

if exists('b:did_ftplugin')
  finish
endif
let b:did_ftplugin = 1

let s:keepcpo = &cpo
set cpo&vim

setlocal commentstring=//\ %s
setlocal comments=s1:/*,mb:*,ex:*/,://
setlocal formatoptions-=t formatoptions+=croql
setlocal shiftwidth=4 softtabstop=4 tabstop=4 expandtab
setlocal formatprg=geas\ fmt\ -
" gq runs formatprg through geas#Format, which leaves a range that does not
" parse as it was rather than putting the faults in its place
setlocal formatexpr=geas#Format()
setlocal suffixesadd=.geas

" geas check on the current file, its faults in the quickfix list
compiler geas

let b:undo_ftplugin = 'setlocal commentstring< comments< formatoptions< shiftwidth<'
      \ . ' softtabstop< tabstop< expandtab< formatprg< formatexpr< suffixesadd< makeprg< errorformat<'

let &cpo = s:keepcpo
unlet s:keepcpo
