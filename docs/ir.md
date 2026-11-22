# The Contract IR

So the contract IR is the one lowered form of a checked program, the thing every backend reads, and this document walks through what it holds, why it is split the way it is, how to read the listing `geas dump-ir` prints, and how a backend picks it up. It is a compiler internal and not part of the frozen surface, so nothing here is a promise the way [abi.md](abi.md) is, the IR moves whenever the compiler needs it to, and the listing moves with it.

## Where it sits

Now the pipeline is short. The front end loads the program, resolves it, and checks it, which leaves a syntax tree, the resolver's namespaces, the signature tables, the type arena, the contract shapes, the lowered courses, and a pile of side tables, all of them pointing into each other. The IR builder in `compiler/src/irbuild.cpp` takes that whole checked program by value, folds what the emitters need into plain values, and lets the rest go when it returns, so the declarations, the resolver, the signatures, and the side tables are gone before the first emitter runs. Every emitter after that, the module C behind `geas build`, the entry wrapper of `build --bin`, `emit-header`, `emit-proto` and its two session wrappers, `record`, `dump-shape`, `dump-types`, and `dump-course`, reads the IR and nothing else.

```text
load, resolve, check  ->  CheckedProgram  ->  buildIR  ->  ModuleIR  ->  emitters
```

You can see that from the outside too: no emit file includes the syntax tree's declarations, the checker, the resolver, the signature tables, the loader, or the shape builder, not even through another header, and none could use them if it did, since the checked program they live in is gone by the time an emitter runs and the only thing an emitter is handed is a `ModuleIR` and the `IRLookup` over it.

## The layers

The IR has three layers, and the split follows who needs what. A backend that only wants to describe a contract, a header, a proto, a recorded shape, reads the first two and never opens a body; a backend that runs code reads all three.

### The module layer

This is everything that is not one contract's: the type arena with every type the checker interned, the declared records with their fields already lowered to types, the declared sums with their variants in tag order, each variant's fields lowered the same way, and one global namespace naming every record, sum, variant, provisional clause set, and contract by its index in those tables and the package it lives in. The source map rides here too, the program buffer and where each loaded file sits in it, so a backend that faults can render the fault against the file it came from the same way the front end does.

### The descriptor layer

Then there is one `IRContract` per contract, in declaration order, and that is where most of the IR lives, because a contract's descriptor is most of what the runtime reads. Each one carries:

- its name, whether it is internal, its package, its version, and its contract `term` in milliseconds
- its vows, each with its type and its default expression
- its pledges in pledges table order, each with its parameter names, its lowered signature, its signature string and hash, its mangled name, the subcontract it sits in, its body when it has one, its terms, and its attributes
- its signals, which ride the pledges table after every pledge, then its subcontracts with their transactional flag, its remedies with the row of the pledge each one undoes and whether the thunk is handed that pledge's Ok value, its clauses, and its schemas with the record their rows are
- the terms of every item already resolved, `within` as milliseconds, each `after` target as a pledges table row or a subcontract ordinal, each `retry on` variant beside its tag in the error sum
- every attribute as written, marked builtin when it is one the language reads itself, `version` and `term` on a contract and `abi` and `symbol` on a pledge or remedy, so a backend knows which ones belong in the declared attribute table
- the requirements, lowered to the postfix programs the runtime runs, the written block serialized in atom order or the grammar's defaults synthesized when the contract wrote none
- one plan per `amends N` block, the recorded shape of N, the four maps from N's indices to this version's, the latch seeds, whether the course restarts, the vow items, and the types of N's vows read back so a `prior` read is typed
- the type table the checked boundary walks, built here once, and the faults met building it so a backend reports them at the point it lands the table
- the shape string, the shape hash, the course hash, the layouts the hash covers, and the recorded shape `geas record` writes
- the contract namespace, every member name with its kind and index, and what an instance of the contract answers to by name, so a call on an instance resolves without the resolver

A name the builder could not place, an after target, a retry variant, a requirements atom, is kept and marked rather than dropped, an index of -1 or a resolved flag of false, so the backend raises the same fault at the same point it always did instead of emitting a wrong index.

### The body layer

Now the bodies. Every pledge, clause, and remedy body, every vow default, every amends vow value, and every attribute value lives in one bodies arena, as the checked tree the parser built: statements, expressions, patterns, and blocks, each named by a small typed index. The arena is moved out of the syntax tree whole, so every index the checker handed out keeps its meaning. Beside it sit the checker's type for every expression and every pattern, the use the checker settled for every expression, a local, a vow, a variant value, a clause call, a store call, a prior vow read and so on, and the lowered type of every annotation a body spells, a `let`'s type and a constructor's, so a backend never lowers a type name itself.

So the body layer is sized to what the C backend needs today, and it is worth being exact about where that line is. Names are resolved and types are decided, so a backend never runs the resolver or the checker; however, the implicit operations of a body are not yet nodes of their own. Where a value is deep copied, which integer operation is checked for overflow, how `?` returns its None or its Err, and how a match expands into tag tests are still decided by the backend from the types the IR carries, the way the C emitter decides them. Lowering those into the IR is the next step on the roadmap.

### The course

A contract with a course carries its lowered state machine, the same `LoweredCourse` the course hash is taken over: the slots of its frame with their types, its resume steps, and its lowered statements over an arena of its own that reads the same annotation table. A backend that drives a course reads only that.

## Reading dump-ir

`geas dump-ir file.geas` checks the program, builds the IR, and prints all of it, two spaces of indentation a level and one node a line, deterministic for a given source: every name the IR keeps in a map is printed sorted, and there is no path, pointer, or time anywhere in it. Here is the start of `skeleton/hello.geas`:

```text
module
  record 0 PartialResult { state: String, fulfilled: List<String>, pending: List<String>, broken: List<String> }
  sum 0 GreetError
    tag 0 Empty
  globals
    Empty variant 0 tag 0 package 0
    GreetError sum 0 package 0
    Greeter contract 0 package 0
    PartialResult record 0 package 0
  contract Greeter version 1 package 0
    shape hash 0x8b67a53d561ff526
    shape contract Greeter;vow prefix:S;pledge greet:(S)->R(S,NGreetError);pledge shout:(S)->R(S,NGreetError);type GreetError=Empty;
    layout GreetError =Empty
    vow 0 prefix: String default
      string "hello, " : String
    pledge row 0 greet(name: String) -> Result<String, GreetError> loose
      mangled __geas_ash_7Greeter_5greet_5155c52e95ed821d_v1
      signature (S)->R(S,NGreetError) hash 0x5155c52e95ed821d
      body
        return
          wrap Ok : Result<String, GreetError>
            binary add : String
              name prefix : String [vow]
              name name : String [local]
```

The module layer comes first, records and sums by their index, then the globals. Then each contract: its header line, its hashes and shape, its layouts and attributes, then its items in table order, a pledge on its pledges table row with `loose` or the subcontract it sits in. Under an item come its terms, its attributes, and its body, or `abstract` for one the host binds. A body prints one node a line with its children under it; an expression line ends in `: Type`, the type the checker settled, `?` where it settled none, and then the checker's use in brackets when it is anything beyond what the syntax already says, so `name prefix : String [vow]` is a vow read and `name name : String [local]` a parameter. After the items come the contract namespace under `members`, the requirements with each atom and the three programs in postfix, each amends plan, the type table with its nodes and each table's indices into them, and last the course in the same listing `geas dump-course` prints.

The goldens in `compiler/tests/ir` pin the listing for every skeleton program and for representative programs of the codegen and check suites, `make test-ir` runs them, and every program is dumped twice and held to itself, so the listing is a function of the source and nothing else.

## Not a surface

The listing is a tool for reading the IR and for diffing it, not a format to parse. Its layout follows the IR, the IR follows what the backends need, and both change between versions with no notice beyond the goldens moving, so a script that reads `dump-ir` today should expect to be rewritten. What is frozen is what the backends emit from it, the C surface, the mangled names, the hashes, and the wire formats, and those do not move when the IR does.

## Writing a backend

So a backend is a function from a `ModuleIR` to text, and that is the whole contract. `compiler/src/irbuild.hpp` gives you `buildIR`, which takes the checked program and hands back the IR; `compiler/src/irlookup.hpp` gives you `IRLookup`, which answers the questions every emitter asks, which record, sum, or contract a type names, which slot a field or a variant sits in, the ABI tag of a type, and the public contracts of the module, and collects your faults as diagnostics over spans, which `renderIRDiagnostic` renders against the source map. Walk `ir.contracts` for the descriptors, `ir.bodies` with `ir.exprTypes`, `ir.exprUses`, and `ir.annotation` for the bodies, and `contract.course` for the course, and if you build a composite type the checker never interned, intern it into `ir.types`, which only ever appends, so every id the builder handed out keeps its meaning. The C backend in `compiler/src/emit*.cpp` is the worked example, every one of its files reading exactly this and nothing more.
