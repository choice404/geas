# geas doc

So `geas doc` writes the reference of a contract, the page a host author reads before binding its pledges and a reviewer reads before signing off on its terms. It checks the program the way `geas check` does and reads everything it prints off what the compiler already knows: the checked tree for what only the source spells, the file's opening comment, its imports, attribute declarations, provisional clause sets, the requirements lines as written, and the amends items, and the contract IR for everything else, the signatures, the terms, the course steps, the shape and course hashes, and the mangled names. So a hash or a symbol on the page is the very one `geas build` hands a host, and nothing in it is parsed a second time.

```sh
target/bin/geas doc skeleton/order_course.geas                       # Markdown on standard output
target/bin/geas doc --format json skeleton/order_course.geas         # the same facts as JSON
target/bin/geas doc --out target/doc skeleton/saga.geas skeleton/payment.geas
```

## Running it

```text
geas doc <file.geas>... [--out DIR | --stdout] [--format md|json]
```

One file prints on standard output, with `--stdout` or without it. Several files need `--out DIR`, and each document lands there named by its source's stem, `saga.geas` as `saga.md` or `saga.json`; the directory is made when it is missing, and each document written prints a `[geas] wrote PATH` line on standard error. Two files whose documents would share a name, `a/hello.geas` and `b/hello.geas`, are a usage fault before anything is written. So are several files with no `--out` or with `--stdout`, `--out` beside `--stdout`, a flag given twice or with no value, and a `--format` other than `md` or `json`; a usage fault prints the reason and the usage line on standard error and exits 1. `--format md` is the default.

A file that does not check gets no document. It prints the faults `geas check` prints, on standard error, the same bytes, nothing on standard output, and the run goes on to the files after it and exits 1 at the end. Every file that checks is documented whatever the others did.

The output is the same bytes for the same input, every run, so a document can sit in a repository beside its source and a diff of it reads as a diff of the contract.

## What it documents

The root file's own declarations, in source order within each kind. An import is listed with the file it loaded, and what that file declares is documented by a run over it, so a program built from a library and a contract file gets one page per file. Each declaration carries its line and the comment written right above it, the comment a hover in `geas lsp` shows, so a contract documents itself the way it is already written. The comment the file opens with, before any token, is the page's introduction; when it sits right above the first declaration with no blank line between, the declaration does not repeat it.

For the file:

- the imports, each with the file it loaded
- the records, each field and its type
- the sums, each variant and its payload
- the attribute declarations, each type and target and whether it is internal
- the provisional clause sets, each clause signature

For every contract:

- its version, its term, its declared attributes with their values as written, and the provisional sets it incorporates
- the vows, each type and default as written, or `required` when it has none
- the pledges, each signature, terms, declared attributes, where its body comes from (written in Geas, bound by the host, or a foreign symbol and the symbol's name), and the subcontract it sits in and whether that one is transactional
- the subcontracts, their members, terms, attributes, and the transactional flag
- the signals, each payload, terms, attributes, and subcontract
- the remedies, each target, parameter, return, terms, attributes, and body
- the clauses, each signature
- the schemas, each column and its type, the first the primary key
- the requirements, the written `fulfill`, `partial`, and `break` lines as the source spells them, or, with no block, the note that the defaults hold and the subcontracts and loose items they fold over
- the course, one row per numbered step, see below
- the amends blocks, each version it amends from and every item in source order
- the host names: the shape hash, the course hash when there is a course, the contract descriptor's mangled name, and the mangled name of every pledge and remedy

Terms read the way the source writes them: `within` and `retry`'s `every` and `cap` as duration literals, `1h30m` or `250ms`, `after` by the names of the pledges, signals, or subcontracts it waits on, `retry` with its count, backoff, and the variants it retries `on`. An internal contract stays inside its package, so its page carries no host names.

## The course

The course outline is the lowered course, one row per step in the numbering the runtime keeps, so the `step` a host reads off `geas_course_info`, an event, or the bridge's `GetCourse` is the row of the same number. Steps are numbered in the order they are written, before their operands and their arms, the way [ir.md](ir.md) says the lowering numbers them; execution may visit them in another order, a select's timeout arm reaching step 6 after step 5 for instance. Each row names its kind and what it does as the source writes it:

- `call`, a call to one of the contract's own pledges with its `?` when it carries one
- `await`, the awaited signal and its `within` when it has one
- `sleep`, the duration
- `select`, every arm, `await SIGNAL` or `timeout DURATION`
- `together`, every call the group runs at once
- `fork`, a `together` that holds `branch` lanes, its calls, awaits, selects, and sleeps listed as steps of their own under the lane that runs them

and the line it sits on. From `skeleton/order_course.geas`:

```markdown
| Step | Kind | Operation | Line |
| --- | --- | --- | --- |
| 1 | call | `plan(hold)?` | 120 |
| 2 | call | `authorize(Card { number: card })?` | 121 |
| 3 | together | `capture(auth)?`, `reserve(sku, window)?` | 124 |
| 4 | call | `ship(held)?` | 127 |
| 5 | select | `await delivered`, `timeout 2d` | 131 |
| 6 | call | `chase(tracking, now() - shipped)?` | 134 |
| 7 | await | `await delivered` | 135 |
```

A course with a fork reads differently in one place only. The fork is a step of kind `fork`, and each step inside a lane follows it, numbered in the order written, with the number of its lane, the lanes counted across the course from 0 in the order written. A step of the course itself leaves the cell empty. The table gains a Lane column between Kind and Operation, and one sentence above it says a step with a lane runs in that branch of its fork. A course with no fork has neither, so its table is the one above:

```markdown
| Step | Kind | Lane | Operation | Line |
| --- | --- | --- | --- | --- |
| 1 | fork | | `fork` | 17 |
| 2 | call | 0 | `reserve(order)?` | 18 |
| 3 | call | 0 | `confirm(held)?` | 19 |
| 4 | call | 1 | `quote(order)?` | 22 |
```

## Markdown

The page opens with the file's name as its title, the introduction, and the source path, then a section per kind at the second level, Imports, Records, Sums, Attributes, Provisional clause sets, and one `Contract NAME` section per contract. Inside a contract, the third level holds Vows, Pledges, Subcontracts, Signals, Remedies, Clauses, Schemas, Requirements, Course, Amends, and Host names, each only when the contract has one, and the fourth level holds one subsection per pledge, signal, remedy, clause, subcontract, schema, and amends block. Vows and the callables open with a table, one row each, and every callable's subsection opens with its signature in a `geas` block followed by its comment and a list of its facts. A bar inside a table cell is escaped, and a code span is widened past any backtick it holds, so a value as written always reads back the same.

## JSON

`--format json` writes the same facts, indented two spaces, keys in a fixed order, every key of an object present on every object of its kind with an absent value written `null`. Durations are counts of milliseconds under keys ending in `Ms`; hashes are strings, `0x` and sixteen hex digits, since a 64 bit hash does not fit a JSON number.

```text
{ format: 1, source, intro, imports: [{ path, file }],
  records: [{ name, line, doc, fields: [{ name, type }] }],
  sums: [{ name, line, doc, variants: [{ name, fields }] }],
  attributes: [{ name, line, doc, type, on, internal }],
  provisionals: [{ name, line, doc, internal, clauses }],
  contracts: [{
    name, line, doc, internal, version, termMs, attributes: [{ key, value }], incorporates,
    vows: [{ name, line, doc, type, default }],
    pledges: [{ name, line, doc, params, returns, terms, attributes, subcontract,
                transactional, body, symbol, mangled }],
    subcontracts: [{ name, line, doc, transactional, terms, attributes, members }],
    signals: [{ name, line, doc, params, terms, attributes, subcontract }],
    remedies: [{ name, line, doc, params, returns, for, terms, attributes, body, symbol,
                 mangled }],
    clauses: [{ name, line, doc, params, returns }],
    schemas: [{ name, line, doc, columns }],
    requirements: { written, line, fulfill, partial, break, defaultSubcontracts,
                    defaultItems },
    course: { line, doc, steps: [{ step, kind, text, line, withinMs, arms, calls, lane? }] },
    amends: [{ version, line, items }],
    host: { shapeHash, courseHash, descriptor }
  }] }
```

`lane?` is the lane index of a step inside a branch, `null` for a step of the course itself, and the key is written only on the steps of a course that holds a fork.

`terms` is `{ withinMs, after, retry }` and `retry` is `{ count, everyMs, backoff, capMs, on }` or `null`. `body` is `geas`, `host`, or `foreign`, and `symbol` the foreign symbol or `null`. `course` is `null` for a contract with no course, `host` `null` for an internal one. `format` counts the shape of this object, and a key added later lands at the end of its object.

## Where the names come from

The shape hash, the course hash, and every mangled name are read off the contract IR that every emitter reads, so they are the ones `geas emit-header` writes as `GEAS_HASH_` and `GEAS_MANGLED_` defines, `geas dump-shape` prints, and `geas dump-course` prints as the course's `hash`. The contract descriptor's name, `__geas_ash_{len}{Contract}_0_{shapehash}_v{version}`, is the one the runtime builds at registration, see Mangling in [abi.md](abi.md).

## The gate

`make test-doc` runs `compiler/tests/run_doc.sh`. The goldens in `compiler/tests/doc` hold both forms of a set of sources that between them carry a course, an amends block, subcontracts, a transactional one with a schema, remedies, signals, terms, declared attributes, provisional clause sets, and foreign symbols, byte for byte, and again under the ASan build when one of the same version sits beside the plain one. Every tracked source is then documented twice in each form, the JSON parsed, the two runs held to each other, and every shape hash, course hash, mangled name, and descriptor held to what `geas dump-shape` and `geas dump-course` print for the same program; a source that does not check must print nothing, exit 1, and print the very standard error `geas check` prints. Then the command itself: several files under `--out` with one among them that does not check, two stems alike, and every usage fault. The sources run side by side, under a second on 24 cores. `BLESS=1` rewrites the goldens.
