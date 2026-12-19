# The two engines

Geas ships two engines behind one C ABI. The C runtime under `runtime/src` is the one every release has carried, and the C++ engine under `runtime-cxx/src` is the second, written in C++23 against the same headers, `geas.h`, `geas_abi.h`, `geas_wire.h`, and `geas_store.h`, over the same vendored SQLite. A compiled module, a C host, a Python host, and a dusk host bind to either one without a rebuild, since neither the module nor the host can tell them apart: the same symbols, the same status for the same mistake, the same events in the same order, the same SQL text, and the same row bytes.

The C runtime stays the specification. Every function of the C++ engine keeps the order of checks of its C twin, so a NULL, a frozen runtime, a wrong state, a malformed value, an allocation that fails, and a value past the depth limit land on the same status in the same order on both, and the differential gate below holds them to it.

## Side by side

```sh
make runtime                   # target/geas-out/libgeasrt.so.0, the C engine
make ENGINE=cxx runtime        # target/geas-out/cxx/libgeasrt.so.0, the C++ engine, and the C one
```

Both libraries carry the soname `libgeasrt.so.0`, and they live in different directories on purpose. A compiled module names its runtime by that soname with a RUNPATH of `$ORIGIN`, and a host links it the same way, so the soname is the contract and the directory is the choice. Two files under one name in one directory could not both exist, and two names would mean a module built for one engine never loads on the other. The two engines never share a process: a process maps one `libgeasrt.so.0`, and every module it loads binds to that one copy, since the loader matches a module's dependency against the soname it already holds.

## Choosing an engine

A process runs on whichever `libgeasrt.so.0` it maps first.

- A C host linked with `-L target/geas-out/cxx -lgeasrt` and a RUNPATH of `$ORIGIN` beside the library runs on the C++ engine, the way `make ENGINE=cxx smoke` builds `target/geas-out/cxx/host`.
- A C host, a `--bin` program, or a dusk program linked against the C engine runs on the C++ one with `LD_LIBRARY_PATH=target/geas-out/cxx`, which the loader reads before any RUNPATH, so the program and every module it loads bind there.
- A Python host reads `GEAS_RUNTIME_LIB`: when it is set, `Runtime` opens the library it names in place of the path its caller passed, and the gRPC bridge's default runtime follows it, so `GEAS_RUNTIME_LIB=target/geas-out/cxx/libgeasrt.so` moves every Runtime in the process to the C++ engine with no code changed.

Nothing else selects an engine. There is no switch inside the library and no symbol that names which one it is, so a host that wants to know reads its own mappings, the way the gates below do.

## What it keeps today

The C++ engine runs host driven contracts and their workflow in memory, a store behind them or not:

- values, the wire codec, deep copies, equality, and the renderer, the checked boundary and the type table, attributes, the iname table, the registrar, and foreign symbols
- sign, fulfill and its receipts, sync and pooled, host bound, user bound, compiled, and foreign bodies, refs and their write backs, the latches, the requirements evaluator, the partial surface, cancel, break, free, and the event hook in a gapless sequence
- the store: the scheme table and the backend seam, the SQLite backend, the keyed rows, the predicate reads and the aggregates with the C engine's SQL text, the park row entries a host calls on a connection, and every `Store` call a body makes on its instance
- a store backed contract opening its `dsn` at sign and reconciling every schema, and closing it at break
- a transactional subcontract as one all or nothing episode: it opens at the first fulfillment of one of its pledges, commits when the last of them latches Ok, and rolls back at the first Err, a failed body, a failed write, or a break before the commit, a resolved episode refusing another run
- the terms on the runtime clock or a host's: `after` and eligibility, `within` counted from eligibility, the contract `term`, and `retry` with its count, `every`, `backoff`, `cap`, and `on`, its delay worked out in the C engine's order to the millisecond and its wait woken by a cancel or a shutdown
- the tick on one instance and over a runtime, and the ticker thread, which shutdown stops before the pool
- signals: delivery with the checked boundary on the payload, the payload read back, their own `within` and `after`, and their lapse
- the remedy pass: Remedying, newest first, each remedy handed its pledge's Ok value, its own `within` and `retry`, one thread owning the pass while the lock is let go between remedies and across a wait, a second break waiting the pass out, and every outcome on the partial surface
- cancel requests a body reads, raised by a break, a shutdown, or the host, and program steps through `geas_process_run`

What it does not keep yet it refuses outright, never half way. A contract with a course answers `GEAS_ERR_STATE` at sign, before a store opens, so a refused sign leaves no table behind. Park, resume, claim, release, autopark, and the course calls answer `GEAS_ERR_STATE`. Park and the handoff, the course, and amendment arrive over the next releases, each gate joining as its part lands.

## The gates it passes

```sh
make -j24 ENGINE=cxx check     # the gates in CXX_GATES, against the C++ engine
make -j24 check-cxx            # the link check, the differential, and the GEAS_RUNTIME_LIB seam
```

`make check` runs the C engine as it always has. `make ENGINE=cxx check` runs every gate named in `CXX_GATES` in the Makefile, a gate joining the list once it passes on this engine, 25 of the 77 today: the wire codec, the descriptor sizes, the attributes, the runtime's value unit, the thread and iname gates, the partial surface, the language, the standard library, the header, the requirements, the Python package, the smoke walk, the soname, the store unit, the Ledger store gates, transactional, failing, and crashing, the Python Ledger, the standalone program, the terms, the signals, and the Python saga and dispatch walks, with the terms and signal rounds of `tsan-workflow` beside them. Every gate binary links the C++ engine's archive of its sanitizer flavour from `target/geas-out/rt-cxx/` and lands in `target/geas-out/cxx`, every module a gate loads finds `libgeasrt.so.0` in `target/geas-out/cxx` through `LD_LIBRARY_PATH`, and every Python gate opens it through `GEAS_RUNTIME_LIB`.

The gates that run over the shared library prove which one they ran on. Under `ENGINE=cxx` the smoke walk, the soname gate, the standalone program, and every Python gate run with `tests/engine/engine_probe.c` preloaded, which reads `/proc/self/maps` as the process exits and fails it unless every `libgeasrt` it mapped came from `target/geas-out/cxx`, so a host, a module, or a package that reached the C engine, or no engine at all, fails the gate rather than passing on the wrong library.

## How it is checked

`check-cxx` runs beside either engine, and `make check` never calls it.

- `test-cxx-link` holds the C++ library to the C one: the same exported `geas_*` and `sqlite3_*` symbols, the one soname, and nothing needed past libc and the loader, no C++ runtime among it.
- `test-engine-diff` runs one host against both engines and compares the text byte for byte. `diff_values` walks 3000 seeded value trees through the builders, the codec, the deep copy, equality, and the renderer, then 500 random type tables signed with conforming and faulty vows and 300 slot tables. `diff_core` walks 600 random host driven contracts through sign, fulfill, receipts, breaks from the host and from a body, free, and every partial and state read, printing every event, then 200 store backed contracts whose transactional episodes commit, roll back midway, and roll back at a break before the commit, printing the rows the instance sees after every step and the rows its file holds at the end. `diff_store` walks keyed rows, raw queries, transactions, refusals, park rows, an older park table, the 1.0.0 fixture, the scheme rules, and a recording backend printing every statement it is handed, then 1000 `Store` calls on an instance, every file dumped through SQLite itself at the end. `diff_flow` walks 2000 random workflow contracts under each of four seeds on a clock it moves by hand: within, after, and retry with every option on pledges, signals, and subcontracts, remedies with their own terms, and a contract term, then fulfillments that fail a set number of times by status or by Err variant, bodies that move the clock, signals early, late, and malformed, ticks, cancel requests, breaks, and every partial, lapse, and remedy read, printing every event, retry wait, and remedy run. The same hosts link the C++ engine whole under ASan with UBSan and under TSan, and every output is compared with the C engine's. `stress_core` and `stress_flow` race host threads over shared instances under both sanitizers, the second with the ticker running, short deadlines, retries, a signal, remedies, and a term, holding the gapless event sequence, nothing after a reclaim, Broken as final, each remedy started once and ended once, and the calls a hook may not make.
- `test-engine-runtime-lib` holds the `GEAS_RUNTIME_LIB` seam: a Runtime handed the C engine's path opens the library the variable names, a module loaded through it binds to that same copy, and with the variable unset the path opens as it always has.

## What does not move

The C runtime, its build, and its gates are untouched by the second engine: `make check` builds and runs exactly what it did. The frozen surface is the same on both, the headers, the mangled names, the shape and course hashes, the wire codec, the park row, and the status numbers, and a module built once runs on either engine. The C++ engine is written with no exceptions, no RTTI, no standard containers, threads, or locks, and nothing from the C++ library that needs linking, so its shared library depends on libc and the loader alone, the same as the C one. [runtime-cxx/README.md](../runtime-cxx/README.md) carries the rules its code keeps.
