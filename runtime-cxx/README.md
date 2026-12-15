# runtime-cxx

The C++ engine of libgeasrt: the same C ABI as `runtime/`, the same headers
under `runtime/include/geas`, the same vendored SQLite, written in C++23 and
built into `target/geas-out/cxx/libgeasrt.so.0` with the soname
`libgeasrt.so.0`, so a compiled module or a Python host binds to it exactly
as it binds to the C engine. The two engines live in separate directories and
never share a process.

## Building and checking

```sh
make ENGINE=cxx runtime        # target/geas-out/cxx/libgeasrt.so.0 and the .so link
make -j24 ENGINE=cxx check     # the gates in CXX_GATES, every gate binary under target/geas-out/cxx
make -j24 check-cxx            # link and export check, the engine differential, GEAS_RUNTIME_LIB
```

`ENGINE` defaults to `c`, and `make check` runs the C engine as it always
has. With `ENGINE=cxx` every gate binary links the C++ engine's flavour
archive (`target/geas-out/rt-cxx/<flavour>/`) and every Python host opens the
C++ library through `GEAS_RUNTIME_LIB`. A gate joins `CXX_GATES` in the
Makefile once it passes on this engine.

`test-engine-diff` runs one host, `tests/engine/diff_values`, against both
engines and compares the text byte for byte: thousands of seeded random value
trees through the builders, the wire codec, the deep copy, equality, and the
renderer, then hundreds of contracts with random type tables signed with
conforming and faulty vows, and slot tables the registrar holds to the
smallest value rules. `tests/engine/diff_store` walks the store surface the
same way: keyed rows, raw queries, transactions, and refusals over random
schemas, park rows written, read, and taken, an older park table brought
forward, the 1.0.0 fixture read, the scheme rules, and a recording backend
that prints every statement it is handed, then every file dumped through
SQLite itself with the park generation aside. Its `instance` argument adds
the Store calls an instance makes. The same run links the C++ engine whole
under ASan with UBSan and under TSan.

## Rules of the code

- `-std=c++23 -fno-exceptions -fno-rtti -fno-threadsafe-statics
  -fvisibility=hidden`, linked with `$(CC)` and nothing past libc and the
  loader. Header only std alone: `expected`, `span`, `string_view`,
  `optional`, `atomic`, `bit`, `array`, `utility`. No `new` or `delete`, no
  std containers, no std threads, mutexes, or condition variables.
- Every allocation is `malloc`, `calloc`, or `realloc`, and a NULL answer is
  `Status::OOM`, since a gate wraps `malloc`. `Buf<T>` is the growable array,
  `Owned<T>` the single owner, and a heap struct is all zero when empty, so
  `allocZeroed` is its construction and an explicit call its teardown.
- A `thread_local` is trivial.
- Namespace `geas::rt`, types PascalCase, functions camelCase, acronyms in
  capitals. Fallible calls answer `Status` or `Result<T>`
  (`std::expected<T, Status>`).
- `extern "C"` lives in the `abi*.cpp` shims and nowhere else, through
  `GEAS_EXPORT`. A shim checks its pointers, calls into the engine, and maps
  the status; it holds no logic of its own.
- The C runtime is the specification. Before writing a function, read its C
  twin and keep its order of checks: NULL, frozen, state, type, OOM, and the
  depth limits land on the same status in the same order.

## Ownership

Every value an instance builds lives on its `Heap`, a chain of malloc'd
blocks freed whole at an explicit break, the C runtime's layout. The heap is
touched only under the instance lock; `instanceBytes` takes it, and
`lockInstance` and `unlockInstance` in `contract.cpp` are the one door to
it, so the core hangs event delivery and autopark on the outermost release
there. Descriptors are the runtime's own zero padded copies; the tables they
point at stay the module's until shutdown.

## Lock order

Instance, then runtime, then future, then the leaf locks. `sync.hpp` carries
`Mutex`, `RecursiveMutex` (the instance lock), `CondVar` on
`CLOCK_MONOTONIC` through `pthread_cond_timedwait`, and `Guard`. Every
flavour but `plain` builds with `GEAS_DEBUG_LOCKS`, which checks each
acquisition against the ranks the thread holds and aborts on one taken out
of order.

## Files and owners

| file | what | owner |
|---|---|---|
| `status.hpp` `buf.hpp` `owned.hpp` `heap.*` `sync.*` `clock.hpp` | the base | shared, change with care |
| `values.hpp` `values.cpp` `copy.cpp` `bytes.cpp` `render.cpp` `textcheck.cpp` | values | done |
| `wire.hpp` `wire.cpp` `wiredecode.cpp` | the codec | done |
| `conform.*` `typetable.cpp` `courseslot.cpp` | the checked boundary, slot types | done |
| `desc.hpp` `registrar.cpp` `attrs.*` `iname.*` `amendcheck.cpp` `foreign.cpp` `termscheck.cpp` | the registry and descriptor checks | done |
| `abi_values.cpp` `abi_wire.cpp` `abi_runtime.cpp` `abi_contract.cpp` | shims for the above | done |
| `runtime.hpp` `runtime.cpp` | `GeasRuntime`: registry done, pool, ticker, bindings, event hook to add below its marked line | core |
| `contract.hpp` `contract.cpp` | `GeasContract`: arena sign, break, free done; latches, flow, futures, events, course to add below its marked line | core |
| `future.hpp` | `GeasFuture` skeleton | core |
| `store.hpp` `storeinst.hpp` `storeseam.cpp` `storecalls.cpp` `storecore.cpp` `storeschema.cpp` `storesqlite.cpp` `storepark.cpp` `storesql.cpp` `storeops.cpp` `storeagg.cpp` `abi_store.cpp` | `GeasStore`, the seam and the scheme table, SQLite, the park row, the SQL text, and the store half of every Store call an instance makes | store |
| `abi_pending.cpp` | every public symbol not yet carried, answering `GEAS_ERR_STATE` or a zero value | whoever lands one deletes it there |

The core and the store each add fields only below the marked line of the
structs they own and add files of their own; a new `.cpp` under `src/`
joins the build with no Makefile change. A store connection belongs to one
instance and is touched under its lock; the scheme table is a field of
`GeasRuntime` under the runtime lock.

## What the arena lifecycle answers today

Sign resolves dispatch (a compiled body, then a foreign symbol; host
bindings arrive with `geas_pledge_bind`), binds and checks the vows, and
publishes a Signed instance. A contract with a schema or a course answers
`GEAS_ERR_STATE` after its vows bind, until the store and the core open the
connection and start the course. Break moves Signed straight to Broken, since
nothing can have latched yet, and reclaims the heap; free hands a reclaimed
handle back. State reads do not tick.
