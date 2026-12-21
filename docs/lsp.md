# geas lsp

So `geas lsp` is the language server, the process an editor starts and talks to over standard input and output while you write a contract. It speaks JSON-RPC 2.0 in `Content-Length` frames, the way every language server does, and everything it knows about a file it gets from the same front end the command line runs: a fault it publishes is a fault `geas check` prints, a formatted buffer is what `geas fmt` writes, the outline is the parser's tree, a name you follow lands where the resolver and the checker say it does, and a completion, a signature, or a rename reads the same program. Setting an editor up with it is in [editors/README.md](../editors/README.md).

```sh
geas lsp
```

It takes no arguments. Faults in the server itself, a frame it could not read or a notification it could not use, go to standard error as `geas lsp: ...` lines, which an editor keeps in its log. It exits 0 on `exit` after `shutdown`, and 1 on `exit` without one or when its input ends first.

## Lifecycle

`initialize` answers the capabilities below and `serverInfo` `{ "name": "geas", "version": "1.23.0" }`. A second `initialize` answers `-32600`. Any other request before `initialize` answers `-32002`, and any notification before it is dropped, except `exit`. `initialized` is read and needs nothing. The workspace root is the first of `workspaceFolders`, else `rootUri`, and `initializationOptions` may carry `workspaceMaxFiles` and `workspaceMaxFileBytes`, see Workspace below. `shutdown` answers `null`, and every request after it answers `-32600` until `exit`.

```json
{
  "positionEncoding": "utf-8",
  "textDocumentSync": { "openClose": true, "change": 2, "save": { "includeText": true } },
  "documentFormattingProvider": true,
  "documentSymbolProvider": true,
  "definitionProvider": true,
  "hoverProvider": true,
  "referencesProvider": true,
  "completionProvider": { "triggerCharacters": ["."], "resolveProvider": false },
  "signatureHelpProvider": { "triggerCharacters": ["(", ","] },
  "renameProvider": { "prepareProvider": true }
}
```

## Positions

A position's character counts in UTF-8 bytes when the client lists `utf-8` among `capabilities.general.positionEncodings` at `initialize`, and in UTF-16 code units otherwise, the protocol's default, and `positionEncoding` in the answer says which. Either way the server counts from the source bytes, so a line holding `é` or `😀` before a fault puts the fault where the client draws it, one unit for `é` and two for `😀` in UTF-16, two and four in UTF-8. A line ends at `\n`, the break `geas check` counts lines by.

A position the client sends is read back onto the text the same way: a line past the last is the end of the text, a character past the end of its line is that line's end, and a character that falls inside a scalar, the second half of a surrogate pair in UTF-16 or the middle of a multibyte sequence in UTF-8, rounds back to the start of that scalar. So no position is out of range, and an edit never splits a character.

## Documents

`textDocument/didOpen`, `didChange`, `didClose`, and `didSave` keep every open buffer in memory. `change` is 2, so a change carries a range and the text that replaces it, and a didChange holding several applies them in order, each against the text the one before it left, the way the protocol lays it out. A change with no range replaces the whole text. Both ends of a range are read as the positions above, so a range past the end appends and a range whose end comes before its start is taken in order. A change the server cannot read, one with no text or a range with no line and character, is logged with the changes after it in the same message, and the ones before it stand. `didSave` takes the saved text when the client sends it. URIs are `file://` URIs, percent escapes decoded on the way in and every byte outside the unreserved set and `/` escaped on the way out. A buffer whose URI is no file still formats and outlines, and is never checked.

After every open, change, save, and close, the server checks every open buffer and publishes `textDocument/publishDiagnostics` for each:

- The check is the one `geas check` runs on the buffer's path: the loader, every import, the resolver, the type checker, the requirements solver, and the course and amends checks, stopping at the first stage that faults, the way the command line does. The open buffers stand in for their files, read from memory in place of the disk, and every other import is read from disk, searched beside the file, under `GEAS_HOME`, under `lib` in the server's working directory, then the shared directories, in the order `geas check` searches.
- Each diagnostic carries the fault's message, severity 1, source `geas`, and the range of its span, so its start is the line and column `geas check` prints. A fault the front end raises with no span, a file it cannot read or a course it cannot lower, lands at the start of the buffer with the whole printed text as its message.
- A fault in an imported file lands under that file's URI. A file that is open itself has its own check, so another buffer's check leaves its faults to it, and a file that is not open gets the faults every open buffer's check finds in it, each once. When a file's faults go away the server publishes an empty list for it, and closing a buffer clears its own.

`textDocument/formatting` runs the buffer through `geas fmt` and answers one edit that replaces the whole text with the canonical one, or an empty array when the buffer already is canonical or does not parse, whose faults the diagnostics already show. The formatting options are not read, the layout is the canonical one, see [format.md](format.md).

`textDocument/documentSymbol` answers a `DocumentSymbol` tree from the parser alone, so a buffer that does not check still has its outline. The top level holds every record (Struct), sum (Enum), provisional (Interface), attribute (Property), and contract (Class), and under a contract its incorporates (Interface), vows (Field), pledges (Method), clauses (Function), subcontracts (Namespace, holding their pledges and signals), schemas (Struct), requirements (Object), remedies (Method, detail `remedy for` its target), signals (Event), course (Function), and amends blocks (Module, named `amends N`). A symbol's range runs from its keyword to the last token before the next declaration or the closing brace it sits in, and its selection range is the declared name.

A request for a document that is not open reads the file its URI names from disk.

## Navigation

`textDocument/definition`, `textDocument/hover`, and `textDocument/references` read the name under the position. The program is read from the document's file the way `geas check` reads it, the open buffers standing in for their files, and the server builds a name index over it: every declaration with the token of its name, every use with the declaration it lands on. A use lands where the checker lands it, a local on the let, for, parameter, or pattern that binds it in scope, a bare name on a member of the contract around it and then on a global, a member read on whatever the checker typed its base as, a signed instance's pledge, signal, or vow, or a record's field. The names the tree keeps no node for, a type in a signature, an after term, a requirements atom, a remedy's target, a latch, a retry's variants, or an attribute key, land on a member of the contract around them, a global, or a declared attribute, by what they spell.

A `branch` block of a `together` is a scope of its own, so a local a lane declares lands only inside it, an `await` binding and a `select` arm's name included, and a rename or a references request on it stays there. `let x = branch { ... }` declares `x` in the scope around the `together`, so the course reads it after the block, and its hover is `let x: T` with `T` the type of the block's final expression.

These land somewhere: records and their fields, at a literal and at a read, sums and their variants and the variants' fields, contracts, provisionals and their clauses, declared attributes, schemas and their columns, and in a contract its vows, pledges, clauses, signals, remedies, subcontracts, and the pledges and signals inside them, the parameters of each, and every local. An import path lands on the file it loaded.

- Definition answers one `Location`, the name token of the declaration, in whichever file declares it, under the open buffer's URI when that file is open. On an import path it answers the start of the file. A builtin word, `Int`, `len`, `Some`, `sign`, `status`, `Store.find`, and the like, has no declaration to go to and answers `null`, the same as whitespace, a comment, a literal, or a name nothing declares.
- Hover answers markdown: a `geas` code block with the declaration's line, `pledge charge(card: Card, amount: Int) -> Result<Int, PayError>`, `vow currency: String`, `let total: Duration` with the type the checker gave a local that declares none, then a line saying where it sits, in contract Shop or field of Card, then the comment written right above the declaration with its markers taken off, line comments or a block, as long as nothing but space sits between it and the declaration. A builtin word gets its own line and one sentence from a small table beside the vocabulary the compiler reads. The range is the token under the cursor.
- References answers every use of the declaration under the cursor, read from the document asked about and from every open document, each with every file its imports reach, so a record used by an open buffer that imports its file finds that use too. A declaration is the same declaration in every one of those reads by its file and the offset of its name. `context.includeDeclaration` false leaves the declaration's own name out. A builtin word answers an empty array.

A position right after the last character of a name reads that name, the way a cursor sitting at the end of a word means it.

A buffer that does not check still answers. The front end runs as far as it gets: a buffer that faults in its parse indexes what the parser recovered, a buffer the resolver faults indexes everything that needs no type, and a buffer that only faults in the checker has the checker's side tables as far as it got, so its member reads land as they would in a clean file wherever the base got a type. A member read off a base with no type stays `null`, never a guess, and nothing about a broken buffer stops the server or holds a reply. The server never reads an older check of a buffer in place of the current text, so a definition always points at the text the client holds; every open, change, save, and close drops what the server read, and the next request reads the buffers as they are then.

The name index is the language server's alone. `geas check`, build, and every emit run the front end exactly as they did, and none of them builds it.

## Completion

`textDocument/completion` answers a `CompletionList` for the position, `isIncomplete` false, every item with a `kind`, a `detail` that is the first line its hover shows, and `documentation`, markdown holding the comment above the declaration, or the builtin's sentence. Items sort locals first, then the labels a call takes, the members of the contract around the cursor, the globals, the builtin words, and the keywords last. There is no `completionItem/resolve`, every item comes whole.

After a `.` it offers the members of what sits on the left:

- a signed instance, a contract typed local or parameter, its pledges, signals, subcontracts and the pledges and signals inside them, and the builtin methods `status`, `partial`, `park`, and `break`
- a record, its fields, and a schema's row, its columns; `p.partial()` the fields of the builtin record it answers
- a contract's name, `sign` and `resume`
- a sum's name, its variants, each item's text edit replacing the whole `Sum.Name` so the client filters on what was typed
- `prior` inside an amends block, the vows of the version it amends, read from the recorded shape
- an imported module's name, its public declarations, and `Store.` and `Process.` their operations

Without a `.` it offers what the position can hold: the locals and parameters in scope, innermost first, the members of the contract around the cursor, every global the program reaches through its imports, the builtin types and callees, and the keywords of the place. The places are the top level, a contract body and its header, a subcontract body, a record body, a requirements block, an amends block, a function body, a course, a select, an import line, and every type position, a parameter's or a field's type, a let annotation, a generic argument, or what follows `->`, which offers types alone. A few places offer the labels they read: the vows a `sign(` takes, the parameters of the pledge, clause, or variant being called, a record literal's fields, a schema's columns inside `Store.` calls with `asc`, `desc`, and `limit`, an attribute's keys and the types and targets an attribute declaration takes, and the packages and files an `import` can name. Inside a string or a comment it answers an empty list.

Inside a `branch` it offers `await` and `select` the way the course body does, and `sleep` at the start of a statement. Directly inside a `together`, at the start of a statement, it also offers `branch`, and hover on the word `branch` shows `branch { ... }` with the sentence "A lane of a together, its statements run in order beside the together's others."

A buffer you are typing in rarely parses, so completion never waits for one. The server lexes the text before the cursor and walks its brackets into frames, the contract, the pledge, the block, the paren the cursor sits in, with the names each `let`, parameter, `for`, and pattern binds; the frames choose the place and the keywords, and nothing in that walk needs a parse. For the type of what sits left of a `.` it first reads the buffer's own check when the base got a type there. When it did not, the server builds a patched copy of the buffer: the text up to the end of the base, the brackets still open closed in order, and the rest of the declaration taken from the last text of that file that checked clean, then runs the front end as far as it gets on that copy and reads the type the checker gave the base. A few such copies are tried, and the first that types the base wins. The scope comes the same way, from the first patched copy that loads whole. When nothing types the base the answer is the generic set, every field, column, vow, pledge, and signal in reach with the builtin methods and the scope, and when nothing loads it is the scope the frames saw with the keywords. No text the client sends stops the server or holds a reply.

## Signature help

`textDocument/signatureHelp`, triggered on `(` and `,`, answers a `SignatureHelp` holding one signature for the call the cursor sits in, its `activeSignature` 0 and its `activeParameter` the parameter the cursor is on, or `null` outside every call. The signature's `label` is the line a hover shows for the callee, its `documentation` the comment above the declaration as markdown, or the builtin's sentence, and each parameter's `label` the offsets of that parameter inside the label, counted in the agreed position unit.

The callee is any of them:

- a pledge, clause, or signal of the contract around the cursor called by its name, a variant built by its name, a pledge or signal called on a signed instance, the label the declaration's line, `pledge charge(card: Card, amount: Int) -> Result<Int, PayError>`
- `Contract.sign(...)`, its label the contract's vows in order, `Shop.sign(id: String, limit: Int) -> Shop`
- a pledge value, a local or parameter typed `pledge(T, ...) -> R`, its label that type under the value's name
- a builtin callee, `len`, `bytes`, `text`, `byte_list`, `now`, `Some`, `Ok`, `Err`, `mut`, `asc`, `desc`, `limit`, a builtin method, `status`, `partial`, `park`, `break`, `resume`, or a `Store` or `Process` operation, its line from the hover table
- a generic constructor, `List<T>(...)`, `Option<T>(...)`, `Result<T, E>(...)`, `Tuple<A, B>(...)`, its type as written, a tuple's parameters its element types
- a record literal, `Card { number: "4111", expiry: ... }`, its label the record's line with every field, a schema row's with every column, and its active parameter the field last named before the cursor, one on past a comma after it

The call is found the way completion finds its place, from a scan of the tokens before the cursor into bracket frames, so the buffer never has to parse. The innermost paren the cursor sits in names the call by the token right before it; a paren with no name before it groups an expression and the scan looks past it, as it looks past a bracket or a type argument list, and a brace that is no record literal ends the search with `null`, as does a declaration's own parameter list. The active parameter counts the commas met right inside that paren, so a comma inside a nested call, a list, a type argument list, or a string never counts, and `outer(inner(1, 2), |` is on `outer`'s second parameter. The callee is read through the name index of the buffer as it stands, then of the last text of that file that checked clean, then by its name among the members of the contract around the cursor, the pledges and signals of every contract, and the variants, then as a builtin word, so a call typed into a buffer that does not parse yet, cut short right after its comma, still shows its signature.

## Rename

`textDocument/prepareRename` answers the range of the name under the cursor and its text as the placeholder, and `textDocument/rename` answers a `WorkspaceEdit` whose `changes` hold, by URI, an edit on the declaration and on every use the references request finds, in every file that reads it, open or not, see Workspace. Anything references can find can be renamed: records, fields, sums, variants, contracts, provisionals and their clauses, attributes, schemas, columns, vows, pledges, clauses, signals, remedies, subcontracts, parameters, and locals.

A rename the server will not make answers `-32602` with a message saying why, and so does a prepareRename on it:

- the name is a builtin word, a builtin type or constructor, or names nothing a declaration holds
- the new name is not an identifier, or is a keyword, a builtin type, or a constructor
- a declaration with the new name already sits in the same scope, the same contract's members, the same record's fields, or the globals, or the new name would change what another name reads, a local shadowing it or it shadowing a global
- the result would leave a program that checks now with a fault
- the declaration lives in the library, under `lib/std` or `GEAS_HOME`
- the name is an import path, which names a file, so the file itself is what to rename
- the name is one an amends block reads from a recorded shape, the old name of a rename, a retired item, or a vow or item the recorded shape of an earlier version holds, since the shape file on disk keeps the old name

Renaming a vow, a pledge, a signal, a subcontract, or a contract changes the contract's shape hash and with it which park rows resume under it, which is what the language means by the shape; the server makes the rename all the same and leaves the version and its amends block to you.

## Workspace

With a root, references and rename reach past the open documents. On the first such request the server walks the root for `.geas` files, stepping over hidden directories, `target`, `node_modules`, and symbolic links, at most 64 directories deep, reads each file's imports, from the open buffer when it is open, and keeps a table of which files a program rooted at each file loads, read backward: given the declaring file, every file whose program loads it. A request then reads the document asked about, every open document, and every file that table names for the declaring file, so a file that imports the declaration and was never opened is read and renamed too.

The walk stops at 10000 files, and a file past 4 MiB is stepped over, each logged as a `geas lsp: the workspace scan ...` line on standard error, and `initializationOptions.workspaceMaxFiles` and `workspaceMaxFileBytes` set other limits. The table is built when a request first needs it and dropped on every open, change, save, and close and on `workspace/didChangeWatchedFiles`, so the next request walks the root again. The imports read off a file on disk outlive the table, kept by the file's inode, size, and modification time and read again once one of those moves or a watched file change names the file, so walking the root again rereads only what changed. With no root the server reads the open documents and what they import, as before.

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
- A navigation request after an edit reads the program again from the root file, one front end pass per root per edit, which is what keeps every answer on the current text.
- A name in an amends block that the older version declares, the `from` of a rename, a retired item, or `prior.NAME` of a vow this version dropped, lives in the recorded shape and not in the source, so it answers `null`.
- References and rename read past the open documents only under a workspace root; without one, a file that imports the declaring file and is not open is not read.
- A completion after a `.` whose base types only in a patched copy costs a front end pass per copy tried, a few at most.
- Completion offers what is declared above the cursor in a buffer that never checked clean, and the whole file once it has; a name declared further down a file that never checked is offered once that file checks.
- Rename checks every program it reads once before and once after, which is a front end pass per root file the name reaches.
- There is no `completionItem/resolve`, and signature help answers one signature, the callee's, never the overloads Geas has none of.
- A member call whose base the buffer's check does not type is read by the callee's name alone, the first pledge or signal of that name among the contracts in reach.

## The gate

`make test-lsp` runs `compiler/tests/run_lsp.sh`, which drives `geas lsp` from Python clients built on the standard library: the handshake in both encodings, diagnostics on a clean file, a faulted one, and one whose faults follow `é` and `😀`, held to `geas check` fault for fault, line, column, and message, an import read from disk and from an open buffer, formatting held to the fmt goldens, the outline of `skeleton/saga.geas`, `order_course_v2.geas`, and `ledger.geas` held to the goldens in `compiler/tests/lsp`, every error code, the navigation cases, definition, hover, and references on every kind of name in both encodings, across an import, through buffers that were never saved, on builtin words, whitespace, and comments, and on buffers that fault in the parser, the resolver, and the checker, the hovers over every name of `compiler/tests/lsp/nav/shop.geas`, `parts.geas`, `skeleton/saga.geas`, and `order_course_v2.geas` held to the `*.hover.json` goldens, a seeded run of ranged edits in both encodings held to the client's own copy through formatting, hostile frames and a seeded run of mutated messages each under a deadline, and every tracked source opened alone with as many diagnostics as `geas check` prints faults, and every tracked source that checks asked for the definition and the hover of every name token in it, each answer in time and its range inside its file, with the share of names that land somewhere printed on the last line. The completion cases ask every place above and every kind of `.` base, on buffers cut mid statement and inside an open paren, on lines holding `é` and `😀` in both encodings, and in strings and comments, each item held to a kind, a detail, and markdown documentation, the label sets held to `compiler/tests/lsp/completion.json`. Then every tracked source that checks is cut right after every member read's `.` and right before every use of a name, and the member or the name the source goes on with must be offered, once with the clean file known to the server and once cold, the cut text alone, the shares printed. The signature cases ask every kind of callee above in both encodings, on a line holding `é` and `😀` before the cursor, in nested calls, past commas inside strings, lists, and type argument lists, in buffers cut short inside a call, and at every place that answers `null`; then every tracked source that checks is asked right after the paren of every call and after every comma of its own, whole and cut short right there, and each answer must name the callee and sit on the parameter the commas count, the shares printed. The rename cases rename every kind of name under a temporary workspace root, across files and into a file that imports the declaration and was never opened, check every file with `geas check`, rename back, and hold every file byte for byte, then ask every refusal and walk the workspace with no root, past its file and size limits, and through a watched file change and a save; a seeded sample of declarations of every tracked source that checks then makes the same round trip in a mirror of the checkout. The protocol, navigation, completion, signature, rename, ranged, and input parts run again over the ASan and UBSan build, and with neovim 0.11 or later on `PATH` a headless neovim with the config in `editors/nvim` opens a faulted file and must show the faults `geas check` prints. The cases run side by side and the sweeps one after another beside them, each sweep dealing its sources, largest first, over as many worker processes as the machine has cores, `JOBS` to say otherwise, each worker with a server of its own, so the gate takes about twelve seconds on 24 cores. `BLESS=1` rewrites the symbol, hover, and completion goldens.
