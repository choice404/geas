" Autoload functions for Geas buffers

" The formatexpr of a Geas buffer. Pipes the lines gq covers through
" formatprg, geas fmt - by default, and puts the canonical text in their
" place. A range that does not parse is left as it is and its faults go to
" the location list, named against this buffer and its own line numbers.
" Insert mode wrapping is left to Vim
function! geas#Format() abort
  if mode() =~# '[iR]'
    return 1
  endif
  let l:first = v:lnum
  let l:last = v:lnum + v:count - 1
  let l:lines = getline(l:first, l:last)
  let l:output = systemlist(&l:formatprg, l:lines)
  if v:shell_error != 0
    call s:ReportFaults(l:output, l:first)
    return 0
  endif
  if l:output !=# l:lines
    call s:Replace(l:first, l:last, l:output)
  endif
  return 0
endfunction

" Swaps the lines first through last for the formatted ones. Deleting every
" line leaves one empty line behind, which goes too
function! s:Replace(first, last, lines) abort
  let l:view = winsaveview()
  let l:isWhole = a:first == 1 && a:last == line('$')
  silent execute a:first . ',' . a:last . 'delete _'
  call append(a:first - 1, a:lines)
  if l:isWhole
    silent execute '$delete _'
  endif
  call winrestview(l:view)
endfunction

" Moves each fault of geas fmt - onto this buffer and the line it sits on
" here, then lists them
function! s:ReportFaults(output, first) abort
  let l:name = expand('%')
  let l:faults = []
  for l:line in a:output
    let l:parts = matchlist(l:line, '^<stdin>: \(\d\+\)\(:.*\)$')
    if empty(l:parts)
      call add(l:faults, l:line)
      continue
    endif
    call add(l:faults, l:name . ': ' . (l:parts[1] + a:first - 1) . l:parts[2])
  endfor
  call setloclist(0, [], ' ', {'lines': l:faults, 'efm': &errorformat, 'title': 'geas fmt'})
  echohl WarningMsg
  echomsg 'geas fmt: the lines do not parse on their own, left as they were, see :lopen'
  echohl None
endfunction
