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

So that checked tree is the source, and what a backend translates is the lowered form the builder makes from it, one more pass at the end of `buildIR` (`compiler/src/lower*.cpp`). Every pledge, clause, and remedy body becomes an `LBody`, every amends vows function an `LAmendBody`, and every course its list of `LCourseOp`, all over one `LoweredArena` in `ir.lowered` (`compiler/src/lowered.hpp`, `loweredcourse.hpp`). The point of it is that the implicit operations of a body are nodes of their own: where a value is deep copied, which integer operation is checked, how `?` leaves the body, how a match tests its arms, where a value another instance owns is copied home. The lowering makes each of those decisions once, from the Geas type rules, and a backend translates node by node without knowing any of them. The only thing a backend still reads off a type is its representation, the ABI tag and the union field `IRLookup` answers with `tagOf` and `unionFieldOf`, which is how the C backend picks `.as.i` or `.as.f`.

Every expression node carries the type it produces, already lowered. Locals are `LLocal` entries, a parameter, an amends vow slot, a `let`, a loop variable, a pattern binding, or an alias, so a read names a local and never a source name. A construct the C backend refuses, an operator on a type that has no such operation, a pattern that cannot match, comes through as an `LFault` node with its span and message where the construct stood, carrying the operands lowered before it, so a backend that raises the fault when it reaches the node reports it in the same order the walk meets it.

The expressions, with what each one means and what a backend does with it:

- `LLiteral`, `LString`, `LUnit`, `LNone`: a constant of the node's type; an Integer literal is already the type its context wants, so a backend writes the value into the type's field.
- `LLocalRead`, `LSlotRead`, `LPriorVow`, `LNow`: a read of a local, a course frame slot, a parked vow inside an amends block, or the course clock, no copy implied.
- `LVowRead`: a borrow of the running instance's vow, a struct copy of the locked value; a backend copies the handle and nothing more, any deep copy the value needs is its own node around it.
- `LDeepCopy`: copy in or copy out, the value deep copied onto the running instance; this is where value semantics live, a `let` of a composite, a record field read, a list element, a course store.
- `LCopyHome`: the deep copy of a value another instance owns, the answer of a fulfill or a borrowed vow of another instance, onto the running one.
- `LField`, `LListIndex`, `LBytesIndex`, `LMapLookup`: a field by its declaration index; a list or bytes element whose index is bounds checked, out of range leaving the body with `GEAS_ERR_TYPE`; a map lookup answering `Some` around a deep copy of the slot or `None`.
- `LArith`, `LNegate`: an arithmetic operation in `Checked` or `Float` mode. A checked + - * or negation that leaves the type's range, a / or % by zero, and with `hasLeastGuard` the least Int over minus one all leave the body with `GEAS_ERR_TYPE`; a Float follows IEEE and never faults.
- `LNot`, `LCompare`, `LEqual`, `LShortCircuit`, `LConcat`: logic, an ordering on the operand type's field, equality in one of four modes (`Scalar` on the field, `String` by bytes, `Deep` structural, `Unit` constant), `&&` and `||` whose right operand runs only when the left has not decided, and String or Bytes concatenation onto the running instance.
- `LBox`, `LListNew`, `LTupleNew`, `LRecordNew`, `LVariantNew`, `LMapNew`, `LRecast`: the constructors, a boxed Option or Result with its ABI tag, a list with its element tag, a tuple, a record slot by slot, a sum variant with its tag and field count, an empty map with its key tag; `LRecast` is the same value under another type, nothing to do at runtime.
- `LPropagate`: the `?` operator expanded, a test of `failTag` that either returns the whole value through the out slot, `returnAs` naming the body's return type the value now stands for, or ends the course when `endsCourse`, and otherwise lifts the payload out of its box.
- `LLen`, `LBytesConvert`, `LProcessRun`: the built in calls, `len` in its List, Map, or Bytes form, the Bytes conversions, and a program step.
- `LClauseCall`, `LSign`, `LResume`, `LFulfill`, `LFulfillValue`, `LPledgeValue`, `LInstanceVow`, `LInstanceCall`, `LSignal`: the calls, a clause by name, a sign with its vow bindings, a resume from a store, a synchronous fulfill on another instance or through a pledge value, the pledge value itself, a borrowed vow of another instance, `break`, `status`, `park`, and `partial` on one, and a signal delivered into one. Whatever another instance answers arrives wrapped in `LCopyHome`.
- `LStoreOp`: one Store operation with its schema index, its operands, and its predicate already folded into groups, an OR of AND groups of `LStoreTerm` comparisons by column, with the order column, the direction, and the limit for the query forms.
- `LMatch`: the scrutinee and its arms in source order. Each arm carries an `LArmTest`, either irrefutable, with an optional alias local, or a test program over pattern values, value 0 the scrutinee and each `LUnboxRead` or `LFieldRead` opening the next, with `LTagTest` and `LLiteralTest` checks and `LBindValue` stores into the arm's hoisted locals. A backend runs the program and takes the arm when every check passes.

The statements are `LLet`, `LAssign` to an `LPlace`, `LMapSet` for a final map index, `LReturn`, `LIf`, `LWhile`, `LFor` over a List or a Map's keys, `LBreak`, `LContinue`, `LEval` for an expression run for its effect, and `LFault`. A place is a chain from a local or a slot through record fields, bounds checked list elements, and map slots that must already be present, so a backend resolves it pointer by pointer. An `LBody` marks `isEpisode` when it runs inside a transactional subcontract, where the runtime opens and closes the episode around the call, so a backend has nothing to emit for it beyond knowing it is there.

### The course

A contract with a course carries its lowered state machine, the same `LoweredCourse` the course hash is taken over: the slots of its frame with their types, its resume steps, and its lowered statements over an arena of its own that reads the same annotation table. Beside it sits its translation into ops over the shared node set, `contract.course->ops`: a store into a slot, deep copied when the slot's type is a composite, an assignment, a place checked before a suspending right side, a numbered step with its calls, awaits, sleep, select arms, or together group, the labels with whether anything jumps to them, jumps and branches, a match or select dispatch whose arms are the same `LArmTest` programs a body match uses, and one pass of a `for` loop over its collection copy. A backend that drives a course reads the slots and the steps from `LoweredCourse` and spells the ops in order.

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
      lowered
        param %0 name
        return
          box result tag 0 : Result<String, GreetError>
            concat string : String
              vow prefix borrowed : String
              local %0 name : String
```

The module layer comes first, records and sums by their index, then the globals. Then each contract: its header line, its hashes and shape, its layouts and attributes, then its items in table order, a pledge on its pledges table row with `loose` or the subcontract it sits in. Under an item come its terms, its attributes, and its lowered body, or `abstract` for one the host binds. A lowered body prints its parameters, then one node a line with its children under it in the order they run, and every expression line ends in `: Type`, the type it produces, `_` where none was settled. A local prints as `%N` and its source name, the same number wherever it is bound or read, so `local %0 name` reads the parameter `%0`; a match arm prints its hoisted locals and then its test program one op a line, pattern values numbered from `v0`. A vow default still prints as the checked tree, `name prefix : String [vow]` style, the checker's use in brackets, since a default is a constant a backend lays out as data rather than code. After the items come the contract namespace under `members`, the requirements with each atom and the three programs in postfix, each amends plan with its lowered vow items, the type table with its nodes and each table's indices into them, and last the course in the same listing `geas dump-course` prints, followed by its `lowered ops`, slots as `sN` and labels as `LN`.

The goldens in `compiler/tests/ir` pin the listing for every skeleton program and for representative programs of the codegen and check suites, `make test-ir` runs them, and every program is dumped twice and held to itself, so the listing is a function of the source and nothing else.

## Not a surface

The listing is a tool for reading the IR and for diffing it, not a format to parse. Its layout follows the IR, the IR follows what the backends need, and both change between versions with no notice beyond the goldens moving, so a script that reads `dump-ir` today should expect to be rewritten. What is frozen is what the backends emit from it, the C surface, the mangled names, the hashes, and the wire formats, and those do not move when the IR does.

## Writing a backend

So a backend is a function from a `ModuleIR` to text, and that is the whole contract. `compiler/src/irbuild.hpp` gives you `buildIR`, which takes the checked program and hands back the IR; `compiler/src/irlookup.hpp` gives you `IRLookup`, which answers the questions every emitter asks, which record, sum, or contract a type names, which slot a field or a variant sits in, the ABI tag of a type, and the public contracts of the module, and collects your faults as diagnostics over spans, which `renderIRDiagnostic` renders against the source map. Walk `ir.contracts` for the descriptors, each item's `lowered` body over `ir.lowered` for the code, and `contract.course` with its `ops` for the course, reading `ir.bodies` with `ir.exprTypes`, `ir.exprUses`, and `ir.annotation` only for the vow defaults and attribute values a backend lays out as data, and if you build a composite type the checker never interned, intern it into `ir.types`, which only ever appends, so every id the builder handed out keeps its meaning. The C backend in `compiler/src/emit*.cpp` is the worked example, every one of its files reading exactly this and nothing more, and its body files translating one lowered node to a few lines of C with no Geas type rule of their own.
