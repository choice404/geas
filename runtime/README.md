# runtime

libgeasrt, the Geas runtime, written in C++23 behind the C ABI of the
headers under `runtime/include/geas`, over the vendored SQLite, and built
into `target/geas-out/libgeasrt.so.0` with the soname `libgeasrt.so.0`, the
library every compiled module, `--bin` program, host, and installed system
binds to. What it prints, exports, and writes is held to the bytes
recorded in `tests/engine/golden` and `tests/engine/fixtures`, see
[docs/engine.md](../docs/engine.md).

## Building and checking

```sh
make runtime                   # target/geas-out/libgeasrt.so.0 and the .so link
make -j24 check                # every gate, every gate binary under target/geas-out
make -j24 check-bytes          # exports, the differential and cross texts, the fixture rows, stress, GEAS_RUNTIME_LIB
```

Every gate binary links the runtime's flavour archive
(`target/geas-out/rt/<flavour>/`), and every module, `--bin` program, and
host binds to `libgeasrt.so.0` in `target/geas-out`. The smoke walk, the
soname gate, the standalone program, and the Python gates run with
`tests/engine/engine_probe.c` preloaded, which fails the process at exit
unless every `libgeasrt` it mapped came from `target/geas-out`.
`make check` runs all 85 gates, the seven gates of a fork's lanes and the
lanes that wait among them, with all 29 rounds of `tsan-workflow` beside
them. `test-free-queued` and its round `tsan-free-queued` free an ended
instance while receipts, together calls, lanes, and a course entry of it
still wait on the pool behind another instance's long body. [docs/engine.md](../docs/engine.md) says how a host picks a library.

`test-engine-diff` runs every differential section,
`tests/engine/diff_bytes.sh`, over the shared library and with the runtime
linked whole under ASan with UBSan and under TSan, and holds every text to
the line `tests/engine/golden/manifest` records for it, its line count and
its sha256. `tests/engine/diff_values` walks thousands of seeded random value
trees through the builders, the wire codec, the deep copy, equality, and the
renderer, then hundreds of contracts with random type tables signed with
conforming and faulty vows, and slot tables the registrar holds to the
smallest value rules. `tests/engine/diff_core` walks random host driven
contracts and prints every event, then, with `diff_coretxn.c`, store backed
ones whose transactional episodes commit, roll back midway, and roll back at
a break, with the rows the instance sees and the rows its file keeps.
`tests/engine/diff_store` walks the store surface the
same way: keyed rows, raw queries, transactions, and refusals over random
schemas, park rows written, read, and taken, an older park table brought
forward, the 1.0.0 fixture read, the scheme rules, and a recording backend
that prints every statement it is handed, then every file dumped through
SQLite itself with the park generation aside, and with its `instance`
argument, which the gate passes, the Store calls an instance makes.
`tests/engine/diff_flow` walks random workflow contracts on a clock it moves
by hand, terms, signals, retries, remedies, and a contract term, printing
every event, retry wait, and remedy run, then a park segment that parks,
resumes, claims, releases, and arms autopark from the host, a retry wait, a
remedy body, and a pledge body. `test-engine-stress` runs `stress_core`,
`stress_flow`, and `stress_park` under both sanitizers, racing host
threads, the last two with the ticker running, the third over park, claim,
release, and break, each freeing every ended instance at once with the
pool still busy with it, a free that meets work still running tried again. `tests/engine/diff_course`
walks contracts with a course on the same hand moved clock, calls with
retries, togethers, forks whose lanes call, fire, stop, await, sleep, and
select and rest at their waits, and make calls off a lane's rules,
selects, sleeps, awaits, checkpoints, and calls made from inside a body, a
retry wait, a remedy, a course step, a lane step, and a lane's body, every
lane read after every step, then the park segment over course rows,
version 6 rows among them, and version 1 rows taken as version 2 through an
amends block, then the scripted walks of `diff_courselanewait.c`, whose
lanes wait on one signal, a within, a sleep, and both arms of a select
through signals, ticks, parks, resumes, claims, and every cut, and
`stress_course` races the host over running courses and their forks on many
workers, two of the lanes resting at a sleep and a select, every other
round freeing its instances at once with their nodes still on the pool.

`test-engine-cross`, `tests/engine/cross_bytes.sh` over the host
`tests/engine/cross_flow`, parks seeded workflow walks and holds the text to
the manifest and every park row, `gen` aside, to the row of the fixture
store recorded for the same walk, then copies each store
out as blob versions 4, 3, and 2 and as the ten column table of format 1,
the copies held to the fixture's copies, and resumes or claims every row of
the fixture's stores and of its own, both texts of one version the
manifest's. Course walks and version 1 rows an amends block takes up go the
same way, parked, held to the fixture, and resumed, claimed, and driven to
the end from both stores, and one contract with a course is taken alike
from the fixture's row and from its own. `tests/engine/cross_fork.c` parks
a fork at each lane's steps, after a lane ended, fired, or stopped, with a
release or an autopark from a lane, and around the fork, the version 6 and
version 5 rows the fixture's, then resumes and claims every one, and
`tests/engine/cross_forkrow.c` holds every malformed version 6 row to its
recorded answer. `tests/engine/cross_forkwait.c` parks lanes resting at
their waits, the rows of version 6 with their wait fields the fixture's,
resumes and claims every one and drives it to the end, and holds the wait
fields that do and do not hold up, a row with every wait field 0 among
them, to their recorded answers. The park stores live under `/dev/shm` when
the system has it, `ENGINE_STORE_DIR` in the Makefile.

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
- Every function keeps the order of checks the recorded bytes hold: NULL,
  frozen, state, type, OOM, and the depth limits land on the same status in
  the same order, so `make check-bytes` reads the same text before and after
  a change that means to move nothing.

## Ownership

Every value an instance builds lives on its `Heap`, a chain of malloc'd
blocks freed whole at an explicit break. The heap is
touched only under the instance lock; `instanceBytes` takes it, and
`lockInstance` and `unlockInstance` in `contract.cpp` are the one door to
it, so the core hangs event delivery and autopark on the outermost release
there. Descriptors are the runtime's own zero padded copies; the tables they
point at stay the module's until shutdown.

Every node on the pool, a receipt's task, a course entry, a `together`
call, and a lane, holds its instance's memory from `poolEnqueue` until its
worker is done with it, the count `poolHolds` raised at the enqueue and
dropped in `pool.cpp` under the runtime lock. `geas_contract_free` waits on
what runs and never on what only waits there: it takes the instance out of
the table at once, and the free itself falls to the last of the tick's pins
and the pool's holds to let go, a node that runs after the free finding
the instance ended and leaving it as it is.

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
| `runtime.hpp` `runtime.cpp` | `GeasRuntime`: registry, pool, bindings, event hook, store schemes, and the ticker | core |
| `contract.hpp` `contract.cpp` | `GeasContract`: sign, break, free, latches, futures, events, the flow, the course, and the store connection | core |
| `flow.hpp` | `Flow`, every piece of an instance's workflow state, each field named against the flow blob | core |
| `core.*` `coregate.cpp` `corebreak.cpp` `req.cpp` `fulfill*` `pool*` `events.*` `bind.cpp` `partial*` | the host driven core | core |
| `terms.cpp` `termsretry.cpp` `tick.cpp` | eligibility, deadlines, lapses, the contract term, retries and their waits, the tick and the ticker | core |
| `signal.hpp` `signal.cpp` `remedy.cpp` `process.cpp` `abi_workflow.cpp` | signal delivery and payloads, the remedy pass, program steps, and their shims | core |
| `park.hpp` | the park row and the handoff: the flow blob, the row, the resume halves, the release, the claim, and autopark | handoff |
| `flowblob.cpp` `flowread.cpp` | the flow blob written at version 5, or 6 while a fork is in flight, and read at versions 2 through 6, a row with none rebuilt from its latches | handoff |
| `park.cpp` | the readiness rules, the vows and errs columns, the row put, `geas_instance_park`, and the String forms | handoff |
| `resume.cpp` `resumerow.cpp` | the read into an arena, the resolve and its refusals, the row decoded column by column and held to the type table, and the publish | handoff |
| `handoff.cpp` | the release, deferred or carried, and the claim's rounds of read, build, hold, take, and publish | handoff |
| `handoffhook.cpp` | autopark: the mark, the write at the outermost release and before a remedy body, the last row of a release and a break, and arming it | handoff |
| `abi_handoff.cpp` | shims for the seven calls above | handoff |
| `episode.cpp` | the store side of sign and reclaim, and the transactional episode | core |
| `future.hpp` | `GeasFuture` skeleton | core |
| `store.hpp` `storeinst.hpp` `storeseam.cpp` `storecalls.cpp` `storecore.cpp` `storeschema.cpp` `storesqlite.cpp` `storepark.cpp` `storesql.cpp` `storeops.cpp` `storeagg.cpp` `abi_store.cpp` `abi_storeinst.cpp` | `GeasStore`, the seam and the scheme table, SQLite, the park row, the SQL text, and every Store call an instance makes | store |
| `course.hpp` `course.cpp` | `Course`: the run loop on the pool, the published block, and the hooks sign, resume, the tick, a signal, a lapse, a state change, a release, and the free call | course |
| `courseops.hpp` `courseops.cpp` | the operations a course function or a lane makes: a pledge call, an await, a sleep, a select, and the clock | course |
| `coursejoin.cpp` | together, its calls on the pool beside the course, and the course's own wait for another thread's delivery | course |
| `courselane.hpp` `courselane.cpp` | the fork, the branches of a together: its lanes on the pool beside the course, each over a frame of its own whose slots are the course's, the cut, the drain barrier, and `geas_course_lane_info` | course |
| `courselanewait.cpp` | the lanes that wait: a lane at rest off the pool, put back by a signal, a lapse, or a due deadline, cut where it stands, and the nearest deadline a reader sees | course |
| `courselanerow.cpp` | the fork section of a version 6 flow blob with each lane's wait fields, read alike by a plain resume and an amended one | course |
| `coursehost.cpp` | `geas_course_info`, `geas_course_wait`, and the checkpoint, the course's or a lane's, where an armed autopark writes | course |
| `abi_course.cpp` | shims for the eleven course calls | course |
| `abi_probe.cpp` | the hidden probes `tests/runtime/rt_probe.h` reads the engine's insides through, linked from the static archives and left out of the shared library | tests |
| `amend.hpp` `amendrow.cpp` `amend.cpp` | a row of an earlier version decoded against its amends block's old name lists and mapped onto the registered version | handoff |

The core and the store each add fields only below the marked line of the
structs they own and add files of their own; a new `.cpp` under `src/`
joins the build with no Makefile change. A store connection belongs to one
instance and is touched under its lock; the scheme table is a field of
`GeasRuntime` under a leaf lock of its own, a registration ordered against
the freeze by the runtime lock.

## What the runtime answers

Sign resolves dispatch (a host binding, a compiled body, then a foreign
symbol), binds and checks the vows, opens the store a schema bearing
contract's `dsn` vow names and reconciles every schema, and publishes a
Signed instance. Fulfill runs the gate, the body, the checked return, the
latch, the requirements, and the episode of a transactional subcontract,
which opens at its first pledge, commits when the last latches Ok, and
rolls back at the first Err, a failure, or a break before the commit. The
terms run on the runtime clock or the host's: eligibility and `after`,
`within`, the contract `term`, and `retry` with its waits, all moved along
by every call's tick, `geas_instance_tick`, `geas_runtime_tick`, and the
ticker. Signals deliver with their payload checked. Break publishes the
cancel, runs the remedy pass newest first under Remedying, rolls back an
open episode, closes the store, and reclaims the heap. Park writes the
fixtures' row byte for byte, `gen` aside, its flow blob at version 5, or
6 while a fork is in flight; resume and claim read rows of format 1 and
blob versions 2 through 6,
settle a remedy a row caught in flight, and hold every value to the type
table before the instance publishes; release reclaims with no remedy and
no state change, deferred inside a body, a delivery, or a pass; and an
armed autopark writes at the outermost release of the instance lock,
before a remedy body, at a course's checkpoint and landing, and as the last
row of a release or a break.

A contract with a course is engine driven: sign schedules its first entry
on the pool, a worker runs the course function under one instance hold,
and its calls, awaits, sleeps, selects, togethers, and forks suspend and
resume it until it finishes, halts, or is cancelled by a break, a request,
or a state past the live ones. The lanes of a fork run on the pool, each
under one instance hold with the lock given up around its pledge bodies,
a lane that fires or stops ending only itself, and the first stopped lane,
or else the first fired one, deciding the step once every lane ended. A
lane awaits, sleeps, and selects on its own frame and rests WAITING off the
pool while its wait has to wait, put back on the pool in lane order by a
signal's delivery or lapse and alone by a tick that finds its deadline due,
the course entered again only once no lane is out and none rests; a break,
a release, or the contract leaving the live states cuts every lane, a
resting one where it stands, and waits for the ones inside their function
before the pass and the reclaim run. The frame rides the flow blob, so a
course parks while it waits, inside a retry wait, with a together in
flight, or with a fork in flight, each lane at its own step with its wait
fields, and a resume, a claim, or a release's last row enters it again
where it stood, every resting lane polling its wait again. A row of
an earlier version that one of the contract's amends blocks names resumes
and claims through that block, the vows, items, subcontracts, remedies,
seeds, and course frame mapped in the recorded order.
