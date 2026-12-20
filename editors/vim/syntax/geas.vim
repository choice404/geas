" Vim syntax file
" Language: Geas
"
" The hard keywords and builtin names here are the ones geas dump-keywords
" prints, and make test-editors holds this file to that list both ways. A
" contextual word is colored only in the position that makes it a keyword

if exists('b:current_syntax')
  finish
endif

let s:keepcpo = &cpo
set cpo&vim

syntax case match

" Hard keywords
syntax keyword geasDeclaration contract vow pledge clause provisional subcontract
syntax keyword geasDeclaration requirements record schema remedy signal course amends
syntax keyword geasInclude import incorporate
syntax keyword geasStorageClass internal transactional mut
syntax keyword geasStatement let return is either or await sleep together select
syntax keyword geasConditional if else match
syntax keyword geasRepeat while for in break continue
syntax keyword geasTerm within after retry
syntax keyword geasBoolean true false

" Builtin types and the constructors of Option and Result
syntax keyword geasBuiltinType Int UInt Float Bool Byte Char String Bytes Unit Duration Time
syntax keyword geasBuiltinType List Map Option Result Tuple StoreError
syntax keyword geasConstructor Some Ok Err None

" Any other capitalized name is a declared type, a sum variant, or a contract
syntax match geasTypeName "\<\u\w*\>"

" The name a declaration introduces
syntax match geasDeclName "\%(\<\%(contract\|pledge\|clause\|record\|remedy\|signal\|subcontract\|schema\)\s\+\)\@<=\h\w*"

" Contextual words, each in the position that makes it a keyword
syntax match geasLabel "^\s*\zs\<\%(fulfill\|partial\)\>\ze\s*:"
syntax match geasTermOption "\%(\<retry\>.*\)\@200<=\<\%(every\|backoff\|cap\|on\)\>"
syntax match geasStatement "\%(\<\%(await\|latch\)\s\+\h\w*\s\+\)\@<=\<as\>"
syntax match geasStatement "\<timeout\>\ze\s\+\d"
syntax match geasStatement "\<branch\>\ze\s*{"
syntax match geasAmend "^\s*\zs\<\%(rename\|retire\|latch\|restart\)\>\ze\s\+\h"
syntax match geasLatchState "\%(\<as\s\+\)\@<=\<\%(fulfilled\|pending\|broken\)\>"
syntax match geasAmend "\<prior\>\ze\."
syntax match geasDeclaration "^\s*\%(internal\s\+\)\=\zs\<attribute\>\ze\s\+\h"
syntax match geasDeclaration "\%(^\s*\%(internal\s\+\)\=attribute\>.*\)\@200<=\<on\>"
syntax match geasMethod "\.\@1<=\<\%(sign\|resume\|status\|park\|partial\)\>\ze\s*("
syntax match geasBuiltin "\.\@1<!\<\%(len\|bytes\|text\|byte_list\|now\)\>\ze\s*("
syntax match geasAttribute "\<\%(version\|term\|abi\|symbol\)\>\ze\s*:"

" Numbers, sizes, and durations, each one token with no space inside
syntax match geasNumber "\<\d[0-9_]*\>"
syntax match geasNumber "\<0x[0-9A-Fa-f_]\+\>"
syntax match geasNumber "\<0b[01_]\+\>"
syntax match geasFloat "\<\d[0-9_]*\.\d[0-9_]*\%([eE][+-]\=\d\+\)\=\>"
syntax match geasSize "\<\d[0-9_]*[KMGT]\>"
syntax match geasDuration "\<\%(\d[0-9_]*\%(ms\|d\|h\|m\|s\)\)\+\>"

" Strings and chars with their escapes
syntax match geasEscapeError "\\." contained
syntax match geasEscape "\\[ntr0\\\"']" contained
syntax match geasEscape "\\u{\x\+}" contained
syntax region geasString start=+"+ skip=+\\\\\|\\"+ end=+"+ end=+$+ oneline
      \ contains=geasEscapeError,geasEscape,@Spell
syntax match geasChar "'\%([^'\\]\|\\[ntr0\\\"']\|\\u{\x\+}\)'" contains=geasEscape

" Operators
syntax match geasOperator "->\|==\|!=\|<=\|>=\|&&\|||\|[-+*/%<>=!?]"

" Comments, block comments not nesting
syntax keyword geasTodo TODO FIXME XXX NOTE contained
syntax region geasComment start="//" end="$" contains=geasTodo,@Spell
syntax region geasComment start="/\*" end="\*/" contains=geasTodo,@Spell

highlight default link geasDeclaration Keyword
highlight default link geasInclude Include
highlight default link geasStorageClass StorageClass
highlight default link geasStatement Statement
highlight default link geasConditional Conditional
highlight default link geasRepeat Repeat
highlight default link geasTerm Keyword
highlight default link geasTermOption Keyword
highlight default link geasLabel Label
highlight default link geasAmend Keyword
highlight default link geasLatchState Constant
highlight default link geasBoolean Boolean
highlight default link geasBuiltinType Type
highlight default link geasTypeName Type
highlight default link geasConstructor Constant
highlight default link geasDeclName Function
highlight default link geasMethod Function
highlight default link geasBuiltin Function
highlight default link geasAttribute PreProc
highlight default link geasNumber Number
highlight default link geasFloat Float
highlight default link geasSize Number
highlight default link geasDuration Number
highlight default link geasString String
highlight default link geasChar Character
highlight default link geasEscape SpecialChar
highlight default link geasEscapeError Error
highlight default link geasOperator Operator
highlight default link geasTodo Todo
highlight default link geasComment Comment

let b:current_syntax = 'geas'

let &cpo = s:keepcpo
unlet s:keepcpo
