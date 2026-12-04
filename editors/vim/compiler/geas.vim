" Vim compiler file
" Compiler: geas check
"
" A fault reads "path: line:col: error: message", followed by the source line
" and a caret line, both indented two spaces, and a clean check prints
" "[geas] check ok" on stderr

if exists('current_compiler')
  finish
endif
let current_compiler = 'geas'

if exists(':CompilerSet') != 2
  command -nargs=* CompilerSet setlocal <args>
endif

let s:keepcpo = &cpo
set cpo&vim

CompilerSet makeprg=geas\ check\ %:S
CompilerSet errorformat=%f:\ %l:%c:\ %trror:\ %m,%-G\ \ %.%#,%-G[geas]\ check\ ok

let &cpo = s:keepcpo
unlet s:keepcpo
