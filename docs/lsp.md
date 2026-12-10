# geas lsp

So `geas lsp` is the language server, the process an editor starts and talks to over standard input and output while you write a contract. It speaks JSON-RPC 2.0 in `Content-Length` frames, the way every language server does, and everything it knows about a file it gets from the same front end the command line runs: a fault it publishes is a fault `geas check` prints, a formatted buffer is what `geas fmt` writes, and the outline is the parser's tree. Setting an editor up with it is in [editors/README.md](../editors/README.md).

```sh
geas lsp
```

It takes no arguments. Faults in the server itself, a frame it could not read or a notification it could not use, go to standard error as `geas lsp: ...` lines, which an editor keeps in its log. It exits 0 on `exit` after `shutdown`, and 1 on `exit` without one or when its input ends first.

## Lifecycle

`initialize` answers the capabilities below and `serverInfo` `{ "name": "geas", "version": "1.12.0" }`. A second `initialize` answers `-32600`. Any other request before `initialize` answers `-32002`, and any notification before it is dropped, except `exit`. `initialized` is read and needs nothing. `shutdown` answers `null`, and every request after it answers `-32600` until `exit`.

```json
{
  "positionEncoding": "utf-8",
  "textDocumentSync": { "openClose": true, "change": 1, "save": { "includeText": true } },
  "documentFormattingProvider": true,
  "documentSymbolProvider": true
}
```

## Positions

A position's character counts in UTF-8 bytes when the client lists `utf-8` among `capabilities.general.positionEncodings` at `initialize`, and in UTF-16 code units otherwise, the protocol's default, and `positionEncoding` in the answer says which. Either way the server counts from the source bytes, so a line holding `é` or `😀` before a fault puts the fault where the client draws it, one unit for `é` and two for `😀` in UTF-16, two and four in UTF-8. A line ends at `\n`, the break `geas check` counts lines by.

## Documents

`textDocument/didOpen`, `didChange`, `didClose`, and `didSave` keep every open buffer in memory. A change carries the whole text, `change` is 1, and `didSave` takes the saved text when the client sends it. URIs are `file://` URIs, percent escapes decoded on the way in and every byte outside the unreserved set and `/` escaped on the way out. A buffer whose URI is no file still formats and outlines, and is never checked.

After every open, change, save, and close, the server checks every open buffer and publishes `textDocument/publishDiagnostics` for each:

- The check is the one `geas check` runs on the buffer's path: the loader, every import, the resolver, the type checker, the requirements solver, and the course and amends checks, stopping at the first stage that faults, the way the command line does. The open buffers stand in for their files, read from memory in place of the disk, and every other import is read from disk, searched beside the file, under `GEAS_HOME`, under `lib` in the server's working directory, then the shared directories, in the order `geas check` searches.
- Each diagnostic carries the fault's message, severity 1, source `geas`, and the range of its span, so its start is the line and column `geas check` prints. A fault the front end raises with no span, a file it cannot read or a course it cannot lower, lands at the start of the buffer with the whole printed text as its message.
- A fault in an imported file lands under that file's URI. A file that is open itself has its own check, so another buffer's check leaves its faults to it, and a file that is not open gets the faults every open buffer's check finds in it, each once. When a file's faults go away the server publishes an empty list for it, and closing a buffer clears its own.

`textDocument/formatting` runs the buffer through `geas fmt` and answers one edit that replaces the whole text with the canonical one, or an empty array when the buffer already is canonical or does not parse, whose faults the diagnostics already show. The formatting options are not read, the layout is the canonical one, see [format.md](format.md).

`textDocument/documentSymbol` answers a `DocumentSymbol` tree from the parser alone, so a buffer that does not check still has its outline. The top level holds every record (Struct), sum (Enum), provisional (Interface), attribute (Property), and contract (Class), and under a contract its incorporates (Interface), vows (Field), pledges (Method), clauses (Function), subcontracts (Namespace, holding their pledges and signals), schemas (Struct), requirements (Object), remedies (Method, detail `remedy for` its target), signals (Event), course (Function), and amends blocks (Module, named `amends N`). A symbol's range runs from its keyword to the last token before the next declaration or the closing brace it sits in, and its selection range is the declared name.

A request for a document that is not open reads the file its URI names from disk.

## Errors

| code | when |
|---|---|
| `-32700` | a body that is not JSON, nested past 128 levels, holding a string that is not UTF-8 or a lone surrogate, or a frame with no `Content-Length`, a malformed one, or one past 64 MiB |
| `-32600` | a message that is no JSON-RPC object, a second `initialize`, a request after `shutdown` |
| `-32601` | a request for a method the server does not answer |
| `-32602` | a request with no `textDocument.uri`, or one for a document that is neither open nor readable |
| `-32002` | a request before `initialize` |

A notification the server does not know is dropped with no answer, `$/cancelRequest` among them, since every request is answered in order before the next is read. A frame with no length or a malformed one is answered and the server reads on. A body past 64 MiB is answered first and then stepped over unread. A header line past 8 KiB, a header block past 64 lines, or input that ends inside a frame ends the server with exit 1.

## Limits

- Every change rechecks every open buffer, which keeps a buffer that imports another in step with it at the cost of a check per open buffer per change.
- Diagnostics follow `geas check` stage for stage, so a buffer whose parse faults shows those faults alone, and type faults appear once it parses.
- Only a whole document change is read; `change` 1 is what the server asks for, and a client that sends ranges anyway has the change logged and dropped.
- There is no hover, completion, go to definition, or rename.

## The gate

`make test-lsp` runs `compiler/tests/run_lsp.sh`, which drives `geas lsp` from Python clients built on the standard library: the handshake in both encodings, diagnostics on a clean file, a faulted one, and one whose faults follow `é` and `😀`, held to `geas check` fault for fault, line, column, and message, an import read from disk and from an open buffer, formatting held to the fmt goldens, the outline of `skeleton/saga.geas`, `order_course_v2.geas`, and `ledger.geas` held to the goldens in `compiler/tests/lsp`, every error code, hostile frames and a seeded run of mutated messages each under a deadline, and every tracked source opened alone with as many diagnostics as `geas check` prints faults. The protocol and input parts run again over the ASan and UBSan build, and with neovim 0.11 or later on `PATH` a headless neovim with the config in `editors/nvim` opens a faulted file and must show the faults `geas check` prints. `BLESS=1` rewrites the symbol goldens.
