" Vim indent file
" Language: Geas
"
" The indents of the canonical layout, docs/format.md, the same walk geas fmt
" makes: a stack of the open brackets, each remembering the indent of the
" line that opened it, a declaration's body brace counting from where the
" declaration started, and a line that carries the one above on sitting one
" level in. The walk runs from the top of the buffer and keeps its state per
" line, so indenting a whole file walks it about once

if exists('b:did_indent')
  finish
endif
let b:did_indent = 1

setlocal indentexpr=GeasIndent(v:lnum)
setlocal indentkeys=0{,0},0),0],!^F,o,O,e,=within,=after,=retry,=or\
setlocal autoindent nolisp nosmartindent nocindent
let b:undo_indent = 'setlocal indentexpr< indentkeys< autoindent< lisp< smartindent< cindent<'
      \ . ' | unlet! b:geas_indent'

if exists('*GeasIndent')
  finish
endif

let s:keepcpo = &cpo
set cpo&vim

" One token at the start of a string: a block comment opener, a string, a
" char, a float, a number, a word, a two byte operator, or any other byte
let s:tokenPattern = '^\%(/\*\|"\%([^"\\]\|\\.\)*"\=\|''\%(\\u{[^}]*}\|\\.\|[^''\\]\)''\='
      \ . '\|\d[0-9_]*\.\d[0-9_]*\%([eE][+-]\=\d\+\)\=\|\d\w*\|\h\w*'
      \ . '\|->\|==\|!=\|<=\|>=\|&&\|||\|.\)'

" The tokens that carry a statement onto the next line, a comma aside
let s:continuing = ['+', '-', '*', '/', '%', '==', '!=', '<', '<=', '>', '>=', '&&', '||',
      \ '=', '->', '.', ':', 'is', 'either']
let s:continuationStarts = ['within', 'after', 'retry', 'or']
let s:declarationHeads = ['contract', 'subcontract', 'provisional', 'internal', 'pledge',
      \ 'clause', 'remedy', 'signal']
let s:composites = ['List', 'Map', 'Option', 'Result', 'Tuple']

" The code tokens of one line and whether a block comment is still open after
" it, each token a [kind, text] pair, kind one of w (word), n (number),
" s (string or char), and o (operator or punctuation)
function! s:Tokens(text, isInComment) abort
  let l:tokens = []
  let l:rest = a:text
  let l:isInComment = a:isInComment
  while 1
    if l:isInComment
      let l:close = stridx(l:rest, '*/')
      if l:close < 0
        return [l:tokens, 1]
      endif
      let l:rest = strpart(l:rest, l:close + 2)
      let l:isInComment = 0
    endif
    let l:rest = substitute(l:rest, '^\s\+', '', '')
    if l:rest ==# '' || l:rest =~# '^//'
      return [l:tokens, 0]
    endif
    let l:token = matchstr(l:rest, s:tokenPattern)
    let l:rest = strpart(l:rest, len(l:token))
    if l:token ==# '/*'
      let l:isInComment = 1
      continue
    endif
    call add(l:tokens, [s:KindOf(l:token), l:token])
  endwhile
endfunction

function! s:KindOf(token) abort
  if a:token =~# '^\h'
    return 'w'
  endif
  if a:token =~# '^\d'
    return 'n'
  endif
  return a:token =~# '^["'']' ? 's' : 'o'
endfunction

" Whether an open bracket holds a list of items rather than statements
function! s:IsGrouped(state) abort
  if empty(a:state.stack)
    return 0
  endif
  let l:top = a:state.stack[-1]
  return l:top.kind !=# '{' || l:top.fields == 1
endfunction

function! s:EndsValue(token) abort
  if empty(a:token)
    return 0
  endif
  if a:token.role ==# 'member' || a:token.role ==# 'gclose' || a:token.kind !=# 'o'
    return 1
  endif
  return index([')', ']', '}', '?'], a:token.text) >= 0
endfunction

" Whether the last token of a line carries its statement onto the next
function! s:Continues(token, isGrouped) abort
  if empty(a:token) || a:token.role !=# 'plain' || a:token.kind ==# 's'
    return 0
  endif
  if a:token.text ==# ','
    return !a:isGrouped
  endif
  return index(s:continuing, a:token.text) >= 0
endfunction

" A brace's fields guess as it opens: fields after record or schema, members
" after contract, subcontract, or clause, and after any other name the
" tokens inside decide, 2 standing for undecided
function! s:FieldsGuess(state) abort
  let l:previous = a:state.previous
  if empty(l:previous) || l:previous.kind !=# 'w'
    return 0
  endif
  if index(['record', 'schema'], a:state.beforePrevious) >= 0
    return 1
  endif
  return index(['contract', 'subcontract', 'clause'], a:state.beforePrevious) >= 0 ? 0 : 2
endfunction

" Settles an undecided brace at its first token: fields when it closes at
" once or opens with a name and a colon
function! s:SettleBrace(state, tokens, at) abort
  let l:top = a:state.stack[-1]
  if l:top.fields != 2
    return
  endif
  let [l:kind, l:text] = a:tokens[a:at]
  let l:next = a:at + 1 < len(a:tokens) ? a:tokens[a:at + 1][1] : ''
  let l:top.fields = l:text ==# '}' || (l:kind ==# 'w' && l:next ==# ':') ? 1 : 0
endfunction

function! s:StartsStatement(state, tokens, at) abort
  let l:previous = a:state.previous
  if empty(l:previous)
    return 1
  endif
  if l:previous.text ==# '{' && l:previous.kind ==# 'o'
    return a:state.stack[-1].fields != 1
  endif
  let l:text = a:tokens[a:at][1]
  if a:at > 0 || s:IsGrouped(a:state) || index([')', ']', '}'], l:text) >= 0
    return 0
  endif
  if l:text ==# 'else' || index(s:continuationStarts, l:text) >= 0
    return 0
  endif
  return !s:Continues(l:previous, s:IsGrouped(a:state))
endfunction

function! s:RoleOf(state, tokens, at) abort
  let l:previous = a:state.previous
  let [l:kind, l:text] = a:tokens[a:at]
  if !empty(l:previous) && l:previous.text ==# '.' && l:previous.kind ==# 'o'
    return 'member'
  endif
  if l:kind !=# 'o'
    return 'plain'
  endif
  if l:text ==# '<'
    let l:isGeneric = !empty(l:previous) && index(s:composites, l:previous.text) >= 0
    return l:isGeneric ? 'gopen' : 'plain'
  endif
  if l:text ==# '>'
    let l:generics = a:state.generics
    let l:isClose = !empty(l:generics) && l:generics[-1] == len(a:state.stack)
    return l:isClose ? 'gclose' : 'plain'
  endif
  if l:text ==# '-'
    let l:isLineStart = a:at == 0 && !s:IsGrouped(a:state)
    return l:isLineStart || !s:EndsValue(l:previous) ? 'unary' : 'plain'
  endif
  return 'plain'
endfunction

" Pushes or pops the bracket a token opens or closes, and the type argument
" list a generic < or > opens or closes
function! s:TrackBrackets(state, text, role, indent, anchor) abort
  if a:role ==# 'gopen'
    call add(a:state.generics, len(a:state.stack))
  elseif a:role ==# 'gclose'
    call remove(a:state.generics, -1)
  endif
  if index(['(', '['], a:text) >= 0
    call add(a:state.stack, {'kind': a:text, 'fields': 0, 'close': a:indent})
  elseif a:text ==# '{'
    let l:isAnchored = index(s:declarationHeads, a:state.head) >= 0
    let l:close = l:isAnchored ? a:anchor : a:indent
    call add(a:state.stack, {'kind': '{', 'fields': s:FieldsGuess(a:state), 'close': l:close})
  elseif index([')', ']', '}'], a:text) >= 0 && !empty(a:state.stack)
    call remove(a:state.stack, -1)
    while !empty(a:state.generics) && a:state.generics[-1] > len(a:state.stack)
      call remove(a:state.generics, -1)
    endwhile
  endif
endfunction

" Walks the tokens of one line through the state
function! s:WalkTokens(state, tokens, indent, anchor) abort
  for l:at in range(len(a:tokens))
    let [l:kind, l:text] = a:tokens[l:at]
    let l:previous = a:state.previous
    if !empty(l:previous) && l:previous.text ==# '{' && l:previous.kind ==# 'o'
      call s:SettleBrace(a:state, a:tokens, l:at)
    endif
    if s:StartsStatement(a:state, a:tokens, l:at)
      let a:state.head = l:text
    endif
    let l:role = s:RoleOf(a:state, a:tokens, l:at)
    let l:isBracket = l:kind ==# 'o' && l:role ==# 'plain'
    call s:TrackBrackets(a:state, l:isBracket ? l:text : '', l:role, a:indent, a:anchor)
    let a:state.beforePrevious = empty(l:previous) ? '' : l:previous.text
    let a:state.previous = {'kind': l:kind, 'text': l:text, 'role': l:role}
  endfor
endfunction

" The level a code line takes from the state before it and its first token,
" with the anchor a declaration body opened on it counts from, and the level
" a comment line just above it takes
function! s:Place(state, first) abort
  let l:stack = a:state.stack
  let l:isCloser = a:first[0] ==# 'o' && index([')', ']', '}'], a:first[1]) >= 0
  if l:isCloser && !empty(l:stack)
    let l:close = l:stack[-1].close
    return [l:close, l:close, l:close + 1]
  endif
  let l:anchor = empty(l:stack) ? 0 : l:stack[-1].close + 1
  let l:isContinued = s:Continues(a:state.previous, s:IsGrouped(a:state))
        \ || index(s:continuationStarts, a:first[1]) >= 0
  let l:level = l:anchor + (l:isContinued ? 1 : 0)
  return [l:level, l:anchor, l:level]
endfunction

" Moves the state past one line. Answers the line's level, -1 for a line
" that opens inside a block comment, and -2 for a blank or comment line,
" beside the level a comment line above it would take
function! s:Step(state, text) abort
  let l:wasInComment = a:state.isInComment
  let [l:tokens, a:state.isInComment] = s:Tokens(a:text, l:wasInComment)
  if empty(l:tokens)
    return [l:wasInComment ? -1 : -2, -2]
  endif
  let [l:level, l:anchor, l:commentLevel] = s:Place(a:state, l:tokens[0])
  call s:WalkTokens(a:state, l:tokens, l:level, l:anchor)
  return [l:wasInComment ? -1 : l:level, l:commentLevel]
endfunction

function! s:Fresh() abort
  return {'stack': [], 'generics': [], 'previous': {}, 'beforePrevious': '', 'head': '',
        \ 'isInComment': 0}
endfunction

" How many leading lines the cache still holds, a line whose indent alone
" moved still counting, since an indent changes no state
function! s:ValidPrefix(cache, texts) abort
  let l:valid = min([len(a:cache.texts), len(a:texts)])
  if l:valid == 0 || a:cache.texts[: l:valid - 1] ==# a:texts[: l:valid - 1]
    return l:valid
  endif
  let l:at = 0
  while l:at < l:valid
    let l:old = substitute(a:cache.texts[l:at], '^\s\+', '', '')
    if l:old !=# substitute(a:texts[l:at], '^\s\+', '', '')
      break
    endif
    let a:cache.texts[l:at] = a:texts[l:at]
    let l:at += 1
  endwhile
  return l:at
endfunction

" The state after line lnum - 1, from the per line cache where the lines
" above still read as they did
function! s:StateBefore(lnum) abort
  let l:texts = getline(1, a:lnum - 1)
  let l:cache = get(b:, 'geas_indent', {'texts': [], 'states': []})
  let l:valid = s:ValidPrefix(l:cache, l:texts)
  let l:cache.texts = l:valid > 0 ? l:cache.texts[: l:valid - 1] : []
  let l:cache.states = l:valid > 0 ? l:cache.states[: l:valid - 1] : []
  let l:state = l:valid > 0 ? deepcopy(l:cache.states[-1]) : s:Fresh()
  for l:at in range(l:valid, len(l:texts) - 1)
    call s:Step(l:state, l:texts[l:at])
    call add(l:cache.texts, l:texts[l:at])
    call add(l:cache.states, deepcopy(l:state))
  endfor
  let b:geas_indent = l:cache
  return l:state
endfunction

" A comment line takes the level of the code after it, the content level of
" the block when that code closes it
function! s:CommentLevel(state, lnum) abort
  let l:last = line('$')
  let l:lnum = a:lnum + 1
  while l:lnum <= l:last
    let [l:level, l:commentLevel] = s:Step(a:state, getline(l:lnum))
    if l:level >= 0
      return l:commentLevel
    endif
    let l:lnum += 1
  endwhile
  return empty(a:state.stack) ? 0 : a:state.stack[-1].close + 1
endfunction

function! GeasIndent(lnum) abort
  let l:state = s:StateBefore(a:lnum)
  let l:text = getline(a:lnum)
  let [l:level, l:commentLevel] = s:Step(l:state, l:text)
  if l:level == -1
    return -1
  endif
  if l:level >= 0
    return l:level * shiftwidth()
  endif
  if l:text =~# '^\s*$'
    return 0
  endif
  return s:CommentLevel(l:state, a:lnum) * shiftwidth()
endfunction

let &cpo = s:keepcpo
unlet s:keepcpo
