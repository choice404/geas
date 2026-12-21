#!/bin/sh
# Workflow instances parked by one engine and resumed by the other, both
# ways. For each seed the park run goes once under each engine and the two
# texts, row dumps included, must be the same bytes. Each parked store is
# then read as it is and copied out as blob versions 4, 3, and 2 and as the
# ten column table of format 1, and every one of those ten stores is resumed
# under each engine: the four texts of one row version, two stores by two
# engines, must be the same bytes, and the walks of versions 5 through 2
# must read the same, an older blob resuming as the newest does. Beside
# them, for each seed, course contracts and then two versions of amended
# ones are parked under each engine, the two texts the same bytes, and each
# of those stores is resumed and claimed and walked to its end under each
# engine, version 2 taking version 1's rows through its amends block, the
# four texts of one seed the same bytes again. Last, one contract with a
# course parked by the C engine is resumed and claimed under each engine,
# the two texts compared, the row in the store afterwards, and one contract
# whose course forks is parked mid fork under each engine, taken back under
# each, and its malformed version 6 rows held to the same refusals by both,
# and the same again for a fork whose lanes rest at their waits.
#
#   tests/engine/cross_flow.sh HOST C_DIR CXX_DIR WORK CASES SEEDS WALK_CASES
set -eu
host=$1
c_dir=$2
cxx_dir=$3
work=$4
cases=$5
seeds=$6
walk_cases=$7

fail() {
    echo "[engine-cross] $*"
    exit 1
}

# run ENGINE ARGS...: the host under one engine's library
run() {
    if [ "$1" = c ]; then lib_dir=$c_dir; else lib_dir=$cxx_dir; fi
    shift
    LD_LIBRARY_PATH=$lib_dir "$host" "$@"
}

same() {
    cmp "$1" "$2" || fail "$1 and $2 differ"
}

# The store a row version is resumed from: the parked file, or its older copy
store_of() {
    if [ "$2" = 5 ]; then echo "$1"; else echo "$1.v$2"; fi
}

# park_one SEED ENGINE: one park run and its older copies
park_one() {
    dir=$work/$1
    run $2 park "$dir/park.$2.db" "$cases" "$1" > "$dir/park.$2.txt" || return 1
    for version in 4 3 2 1; do
        run c older "$dir/park.$2.db" "$dir/park.$2.db.v$version" $version \
            > "$dir/older.$2.v$version.txt" || return 1
    done
}

park_seed() {
    seed=$1
    dir=$work/$seed
    mkdir -p "$dir"
    park_one "$seed" c & c_pid=$!
    park_one "$seed" cxx & cxx_pid=$!
    wait $c_pid || fail "park under c, seed $seed"
    wait $cxx_pid || fail "park under cxx, seed $seed"
    same "$dir/park.c.txt" "$dir/park.cxx.txt"
    for version in 4 3 2 1; do
        same "$dir/older.c.v$version.txt" "$dir/older.cxx.v$version.txt"
    done
}

# resume_one SEED VERSION PARKED ENGINE: one resume run on its own copy
resume_one() {
    dir=$work/$1
    name=v$2.$3.$4
    cp "$(store_of "$dir/park.$3.db" $2)" "$dir/resume.$name.db"
    run $4 resume "$dir/resume.$name.db" "$cases" "$1" > "$dir/resume.$name.txt"
}

# Every resume of one seed runs at once, each on its own store, and the
# texts are compared once all of them ended
resume_seed() {
    seed=$1
    dir=$work/$seed
    pids=
    for version in 5 4 3 2 1; do
        for parked in c cxx; do
            for engine in c cxx; do
                resume_one "$seed" $version $parked $engine & pids="$pids $!"
            done
        done
    done
    for pid in $pids; do
        wait $pid || fail "a resume run of seed $seed"
    done
    for version in 5 4 3 2 1; do
        for parked in c cxx; do
            for engine in c cxx; do
                same "$dir/resume.v$version.c.c.txt" "$dir/resume.v$version.$parked.$engine.txt"
            done
        done
        sed '/^done$/q' "$dir/resume.v$version.c.c.txt" > "$dir/walk.v$version.txt"
        [ $version = 5 ] || [ $version = 1 ] || same "$dir/walk.v5.txt" "$dir/walk.v$version.txt"
    done
}

# seed_all SEED: the park, then every resume of one seed
seed_all() {
    park_seed "$1"
    resume_seed "$1"
}

# walks_seed MODE SEED: the course or the amend walks of one seed, parked
# under each engine and every parked store resumed under each
walks_seed() {
    mode=$1
    seed=$2
    dir=$work/$seed
    mkdir -p "$dir"
    run c $mode-park "$dir/$mode.c.db" "$walk_cases" "$seed" > "$dir/$mode.park.c.txt" & c_pid=$!
    run cxx $mode-park "$dir/$mode.cxx.db" "$walk_cases" "$seed" > "$dir/$mode.park.cxx.txt" & cxx_pid=$!
    wait $c_pid || fail "$mode park under c, seed $seed"
    wait $cxx_pid || fail "$mode park under cxx, seed $seed"
    same "$dir/$mode.park.c.txt" "$dir/$mode.park.cxx.txt"
    pids=
    for parked in c cxx; do
        for engine in c cxx; do
            cp "$dir/$mode.$parked.db" "$dir/$mode.$parked.$engine.db"
            run $engine $mode-resume "$dir/$mode.$parked.$engine.db" "$walk_cases" "$seed" \
                > "$dir/$mode.resume.$parked.$engine.txt" & pids="$pids $!"
        done
    done
    for pid in $pids; do
        wait $pid || fail "a $mode resume run of seed $seed"
    done
    for parked in c cxx; do
        for engine in c cxx; do
            same "$dir/$mode.resume.c.c.txt" "$dir/$mode.resume.$parked.$engine.txt"
        done
    done
}

course_check() {
    run c course-park "$work/course.db" > "$work/course.park.txt" || fail "course park"
    for engine in c cxx; do
        cp "$work/course.db" "$work/course.$engine.db"
        run $engine course-take "$work/course.$engine.db" > "$work/course.$engine.txt" || {
            cat "$work/course.$engine.txt"
            fail "course under $engine"
        }
    done
    same "$work/course.c.txt" "$work/course.cxx.txt"
}

# The fork contract parked mid fork under each engine, the two texts and
# rows the same bytes; every parked store then taken, and its malformed
# version 6 rows taken, under each engine, the texts of one kind the same
# fork_check KIND: KIND is fork, the fork caught mid flight, or wait, the
# fork whose lanes rest at their waits
fork_check() {
    kind=$1
    for engine in c cxx; do
        run $engine $kind-park "$work/$kind.$engine.db" > "$work/$kind.park.$engine.txt" ||
            fail "$kind park under $engine"
    done
    same "$work/$kind.park.c.txt" "$work/$kind.park.cxx.txt"
    for parked in c cxx; do
        for engine in c cxx; do
            for mode in take rows; do
                cp "$work/$kind.$parked.db" "$work/$kind.$mode.$parked.$engine.db"
                run $engine $kind-$mode "$work/$kind.$mode.$parked.$engine.db" \
                    > "$work/$kind.$mode.$parked.$engine.txt" || fail "$kind $mode of $parked under $engine"
            done
        done
    done
    for parked in c cxx; do
        for engine in c cxx; do
            same "$work/$kind.take.c.c.txt" "$work/$kind.take.$parked.$engine.txt"
            same "$work/$kind.rows.c.c.txt" "$work/$kind.rows.$parked.$engine.txt"
        done
    done
}

[ -n "$work" ] || fail "no work directory"
rm -rf "$work"
mkdir -p "$work"
# The seeds run side by side, each in a directory of its own
seed_pids=
for seed in $seeds; do
    seed_all "$seed" & seed_pids="$seed_pids $!"
    walks_seed courses "$seed" & seed_pids="$seed_pids $!"
    walks_seed amend "$seed" & seed_pids="$seed_pids $!"
done
for pid in $seed_pids; do
    wait $pid || fail "a seed failed"
done
course_check
fork_check fork
fork_check wait

count() {
    pattern=$1
    shift
    cat "$@" | grep -c -- "$pattern" || true
}
echo "[engine-cross] ok: $(count '^case' "$work"/*/park.c.txt "$work"/*/resume.*.c.c.txt) walks," \
    "$(count '^row ' "$work"/*/park.c.txt) rows parked and" \
    "$(count '^row ' "$work"/*/resume.*.c.c.txt) left by the resumes; resumed as version 5," \
    "as $(count 'blob v4$' "$work"/*/older.c.v4.txt) of version 4," \
    "$(count 'blob v3$' "$work"/*/older.c.v3.txt) of version 3," \
    "$(count 'blob v2$' "$work"/*/older.c.v2.txt) of version 2 beside" \
    "$(count 'blob v3$' "$work"/*/older.c.v2.txt) a saved retry keeps at 3," \
    "and as $(count 'format 1$' "$work"/*/older.c.v1.txt) of format 1"
echo "[engine-cross] across $(ls "$work"/*/resume.*.txt | wc -l) resume runs:" \
    "$(count '^take resume.*: 0 fresh 1' "$work"/*/resume.*.txt) resumes," \
    "$(count '^take claim.*: 0 fresh 1' "$work"/*/resume.*.txt) claims," \
    "$(count ' kind 22 ' "$work"/*/resume.*.txt) releases," \
    "$(count ' kind 10 ' "$work"/*/resume.*.txt) parks"
echo "[engine-cross] course: $(count '^case' "$work"/*/courses.park.c.txt) walks parked," \
    "$(count '^row ' "$work"/*/courses.park.c.txt) rows left," \
    "$(count '^left in the wait' "$work"/*/courses.park.c.txt) of them written inside a retry wait;" \
    "across $(ls "$work"/*/courses.resume.*.txt | wc -l) resume runs" \
    "$(count '^ take resume.*: 0 fresh 1' "$work"/*/courses.resume.*.txt) resumes," \
    "$(count '^ take claim: 0 fresh 1' "$work"/*/courses.resume.*.txt) claims," \
    "$(count '^  step ' "$work"/*/courses.resume.*.txt) course steps," \
    "$(count ' kind 18 ' "$work"/*/courses.resume.*.txt) courses finished," \
    "$(count ' kind 19 ' "$work"/*/courses.resume.*.txt) halted," \
    "$(count ' kind 20 ' "$work"/*/courses.resume.*.txt) cancelled"
echo "[engine-cross] amend: $(count '^case' "$work"/*/amend.park.c.txt) walks parked as version 1," \
    "$(count '^row ' "$work"/*/amend.park.c.txt) rows left," \
    "$(count '^left in the wait' "$work"/*/amend.park.c.txt) of them written inside a retry wait;" \
    "across $(ls "$work"/*/amend.resume.*.txt | wc -l) resume runs" \
    "$(count ' kind 21 ' "$work"/*/amend.resume.*.txt) amended," \
    "$(count '^ take .*: [1-9][0-9]* fresh 0' "$work"/*/amend.resume.*.txt) takes refused," \
    "$(count '^  vows_fn' "$work"/*/amend.resume.*.txt) vows_fn calls," \
    "$(count '^  step ' "$work"/*/amend.resume.*.txt) course steps"
echo "[engine-cross] one course row resumed and claimed alike under both engines"
echo "[engine-cross] fork: $(count '^scenario' "$work"/fork.park.c.txt) scenarios parked under each engine," \
    "$(sed -n '/^done$/,$p' "$work"/fork.park.c.txt | grep -c 'blob v6$') rows of version 6 and" \
    "$(sed -n '/^done$/,$p' "$work"/fork.park.c.txt | grep -c 'blob v5$') of version 5 left;" \
    "$(count '^variant' "$work"/fork.rows.c.c.txt) malformed or edge rows," \
    "$(count '^ resume [1-9]' "$work"/fork.rows.c.c.txt) refused at resume," \
    "$(count '^  course fork: [1-9]' "$work"/fork.rows.c.c.txt) refused at the fork's poll;" \
    "$(count '^  step [0-9]* fork' "$work"/*/courses.resume.c.c.txt "$work"/*/amend.resume.c.c.txt) fork polls" \
    "and $(count ' blob v6$' "$work"/*/courses.park.c.txt "$work"/*/amend.park.c.txt) version 6 rows in the course walks"
echo "[engine-cross] lane waits: $(count '^scenario' "$work"/wait.park.c.txt) scenarios parked under each engine," \
    "$(sed -n '/^done$/,$p' "$work"/wait.park.c.txt | grep -c 'blob v6$') rows of version 6 left," \
    "$(count ' 6:[0-9]*:0' "$work"/wait.take.c.c.txt) reads of a lane resting after a take;" \
    "$(count '^variant' "$work"/wait.rows.c.c.txt) rows of wait fields," \
    "$(count '^ resume [1-9]' "$work"/wait.rows.c.c.txt) refused at resume," \
    "$(count '^  course fork: [1-9]' "$work"/wait.rows.c.c.txt) refused at the fork's poll"
