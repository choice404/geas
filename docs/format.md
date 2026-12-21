# The Canonical Layout

So `geas fmt` is the formatter, it reads a source file and writes it back in the one layout every Geas file can share, and this document says what that layout is, what the formatter promises never to touch, and how the repository holds it to that promise. It is tooling beside the frozen surface, so the layout can grow a rule in a later release the way any tool can, while the grammar it reads stays the one in [grammar.md](grammar.md).

## Running it

```sh
target/bin/geas fmt skeleton/saga.geas           # rewrite the file in place
target/bin/geas fmt --check skeleton lib tests   # list every file that is not canonical
target/bin/geas fmt --stdout skeleton/saga.geas  # print the canonical text, write nothing
target/bin/geas fmt - < skeleton/saga.geas       # read standard input, print the canonical text
```

A directory stands for every `.geas` file under it, sorted, with hidden directories left out. `--check` writes nothing, prints the path of each file whose canonical text differs from what is on disk, and exits 1 when it printed any, 0 when every file is already canonical. A rewrite in place writes only the files that change. A file that does not parse is never touched: `fmt` prints the very faults `geas parse` prints for it, goes on to the files after it, and exits 1 at the end.

A `-` among the arguments stands for standard input, which is what an editor hands the formatter: `fmt -` prints the canonical text on standard output, and with `--check` prints `<stdin>` and exits 1 when that text differs from what came in. Input that does not parse prints nothing on standard output, the faults `geas parse` prints on standard error, each named `<stdin>`, and exits 1, so an editor that pipes a buffer through it can tell a refusal from a result. [editors/README.md](../editors/README.md) sets vim, neovim, and VS Code up with it, and `make test-editors` holds the pipe to `--stdout` over every golden below. `geas lsp` formats a buffer through the same `formatSource`, one edit over the whole text, see [lsp.md](lsp.md).

## The one rule underneath

Now the thing to see first is that a line break means something in Geas. It ends a statement outside parentheses and brackets, a `{` on the next line is not a pledge body, and a line that starts with an operator does not continue the one above, so a formatter that joined or split lines freely would be a formatter that changes programs. So `geas fmt` keeps every line break the author wrote, adds a break only where the grammar says a break ends nothing, and never adds, drops, or reorders a token or a comment. It decides the whitespace and nothing else: the indent in front of each line, the spaces between the tokens on it, and the blank lines between them. Imports keep their order, declarations keep their order, members keep their order, and a comma the author left off stays off.

## Indents

Four spaces a level, never a tab. The level of a line comes from the brackets open at its start:

- A line inside an open `(`, `[`, or `{` sits one level in from the line that opened it, and a line that closes it sits at that line's level, so `})` and `) {` and `} else {` line up with what they close.
- A declaration's body brace counts from where the declaration starts, so terms stacked under a signature and a body that opens on the last term's line keep the body one level in from the `pledge`, not from the term.
- A line that carries the statement above on sits one more level in. That is a line after one ending in a binary operator, `=`, `->`, `.`, `:`, `is`, `either`, or a `,` outside any bracket, and a line starting with `within`, `after`, `retry`, or a sum's `or`. Continuation lines do not stack, every one of them sits that one level in; inside a bracket a line after a `,` is the next item and takes the bracket's level.
- A comment on a line of its own takes the level of the code after it, and the content level of a block when what follows is the block's closing brace.

## Spaces

One space between two tokens, except where the table says none:

| No space | Example |
| -------- | ------- |
| after `(` and `[`, before `)` and `]` | `charge(card)`, `xs[0]`, `[1, 2]` |
| before `,`, `:`, `?`, and `.`, after `.` | `x: Int`, `p.charge(c)?` |
| around a type argument list | `List<Map<String, Int>>()` |
| after a unary `-` or `!`, unless a second `-` follows | `-n`, `!ready`, `- -9223372036854775808` |
| before a `(` that calls or opens a list | `f(x)`, `mut(basket)`, `pledge(Int) -> R` |
| before an index `[` | `ages["ada"]` |
| inside an empty `{}` | `pledge done() -> Unit {}` |

So binary operators, `=`, and `->` take a space on each side, `,` and `:` take one after, a brace takes one on each side, `{ return x }` included, and an attribute list takes one before it, `contract Order [version: 2]`. A `<` after `List`, `Map`, `Option`, `Result`, or `Tuple` opens type arguments and is tight; every other `<` compares and is spaced.

A `branch` block of a `together` lays out like any other block: one space before its `{`, its statements one level in, and `let mut seen = branch { audit(order)? }` stays on one line the way a block written on one line elsewhere does. An `await`, a `select`, or a `sleep` inside a branch lays out the way it does in the course body. The goldens `compiler/tests/fmt/branch.geas` and `compiler/tests/fmt/branch_wait.geas` pin it.

## Blank lines and comments

A run of blank lines folds to one, a blank line just after an opening bracket or just before a closing one goes, the file starts at its first line of code or comment, and it ends in exactly one line break.

Every comment stays, with its text byte for byte, in the place it holds against the tokens around it. A comment on a line of its own is reindented with the code after it. A trailing line comment sits one space after the code, or at the column it was aligned to in the source when the code still leaves it room, which keeps a column of aligned comments aligned. A block comment that runs across lines keeps its inner lines exactly as written, since they are its text. Strings, chars, durations, sizes, and numbers are never respelled, `1_000.5` and `1h30m` and `64M` come out as they went in.

## Long lines

A line may run 100 scalars before it folds, the width the repository's own sources hold to everywhere but a few long signatures and generated stress cases. A line past it folds at the outermost bracket that opens and closes on it and holds a comma outside any type arguments, the parameters or arguments of a call or a signature, a list literal, the attribute list, a record literal, or an inline schema, the widest of them when several sit side by side. The folded bracket holds one item to a line, one level in, and its closer sits on a line of its own:

```text
pledge stamp(
    data: Bytes,
    wait: Duration,
    flag: Bool,
    marks: Map<Char, Int>
) -> Result<Int, String> {
```

Then each new line is held to the width again, so a long item folds in turn. A requirements line with no such bracket folds after each of its outermost `||` operators, or its outermost `&&` operators when it has no `||`, every operand on a line of its own under the label. These are the only breaks the formatter adds, and each one is safe by the grammar: a break inside parentheses and brackets ends nothing, a record literal reads none, and a line ending in an operator carries on. A line with nowhere to fold, a long string, a long chain with no bracket, stays as it is, and a trailing comment never makes a line fold.

## What holds it

Before `fmt` hands back a result it lexes and parses that result again and holds it to the source: the same tokens with the same spellings, the same comments with the same text, and the same syntax tree. A result that misses any of them is refused and the file left as it was, so a fault in a layout rule shows up as a refusal, never as a quietly changed program.

`make test-fmt` runs `compiler/tests/run_fmt.sh`, which has two parts. The goldens in `compiler/tests/fmt` pin the layout, each input beside the text `fmt` must make of it, covering every construct of the grammar, every place a comment sits, blank lines, continuations, every kind of fold, a file that is already canonical, and inputs that do not parse, each of which must print what `geas parse` prints and stay untouched. Then every tracked `.geas` file in the repository is formatted twice and the second pass must change nothing, and the tracked sources and recorded shapes are copied into two trees, one of them formatted through a directory argument, and every program that builds in the first tree must check the same in the second, emit the same module C, and record the same shapes, shape hashes, and mangled names.

The repository's own sources are not rewritten, since the line numbers in the `.err` goldens of the front end pin where every fault sits. Of the 442 files the 1.9.0 tree carried that parse, 420 are already canonical; the 22 that are not are eleven files with a line past the width, eight requirements stress cases whose one line runs hundreds of scalars, and three course hash and spacing cases spaced oddly on purpose to show a course hash ignores whitespace.
