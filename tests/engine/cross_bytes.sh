#!/bin/sh
# Workflow instances parked and stood back up, held to the bytes and the
# rows recorded from the C build of 1.21.0. For each seed the park run's
# text, row dumps included, must be the manifest's bytes, and every row it
# leaves, gen aside, must be the row of the fixture store, the same walk as
# parked then. Each parked store is copied out as blob versions 4, 3, and 2
# and as the ten column table of format 1, the copies held to the fixture's
# copies the same way, and every one of those stores is resumed twice, once
# from the fixture's rows and once from the run's own: both texts of one row
# version must be the manifest's bytes, and the walks of versions 5 through
# 2 must read the same, an older blob resuming as the newest does. Beside
# them, for each seed, course contracts and then amended ones are parked,
# the text and the rows held the same way, and the fixture's store and the
# run's own are each resumed and claimed and walked to their end, version 2
# taking version 1's rows through its amends block. Last, one contract with
# a course is parked and taken, and one contract whose course forks is
# parked mid fork, taken back, and its malformed version 6 rows held to
# their refusals, and the same again for a fork whose lanes rest at their
# waits, each from the fixture's rows and from the run's own.
#
# With BYTES_RECORD set the run is the recording, see record.sh: each
# parked store is the fixture and is copied to BYTES_FIXTURES_OUT.
#
#   tests/engine/cross_bytes.sh HOST LIB_DIR WORK
set -eu
host=$1
lib_dir=$2
work=$3
. "$(dirname "$0")/bytes_lib.sh"

CASES=400
SEEDS="0 1 2 3"
# The course walks and the amended walks, per seed
WALK_CASES=300

fail() {
    echo "[engine-cross] $*"
    exit 1
}

# run ARGS...: the host over the shared library in LIB_DIR
run() {
    LD_LIBRARY_PATH=$lib_dir "$host" "$@"
}

# fixture NAME DEST OWN: the fixture store NAME at DEST; while recording,
# the run's own store OWN is the fixture
fixture() {
    if [ -n "${BYTES_RECORD:-}" ]; then
        cp "$3" "$BYTES_FIXTURES_OUT/$1.db"
        cp "$3" "$2"
        return 0
    fi
    unpack "$1" "$2"
}

# same_rows FIXTURE OWN: every park row of the two stores, gen aside
same_rows() {
    run rows "$1" > "$1.rows" || return 1
    run rows "$2" > "$2.rows" || return 1
    cmp -s "$1.rows" "$2.rows" || {
        echo "[engine-cross] the rows of $2 are not the rows of $1"
        diff "$1.rows" "$2.rows" | head -10
        return 1
    }
}

# The store a row version is resumed from: the parked file, or its older copy
store_of() {
    if [ "$2" = 5 ]; then echo "$1"; else echo "$1.v$2"; fi
}

# park_seed SEED: the park run and its older copies, each held to the
# fixture's
park_seed() {
    seed=$1
    dir=$work/$seed
    mkdir -p "$dir"
    run park "$dir/own.db" "$CASES" "$seed" > "$dir/park.txt" || fail "park, seed $seed"
    hold "cross.park.$seed" "$dir/park.txt" || fail "park text, seed $seed"
    fixture "flow.$seed" "$dir/fixture.db" "$dir/own.db"
    same_rows "$dir/fixture.db" "$dir/own.db" || fail "park rows, seed $seed"
    for version in 4 3 2 1; do
        run older "$dir/own.db" "$dir/own.db.v$version" $version > "$dir/older.v$version.txt" ||
            fail "older v$version, seed $seed"
        hold "cross.older.$seed.v$version" "$dir/older.v$version.txt" ||
            fail "older v$version text, seed $seed"
        fixture "flow.$seed.v$version" "$dir/fixture.db.v$version" "$dir/own.db.v$version"
        same_rows "$dir/fixture.db.v$version" "$dir/own.db.v$version" ||
            fail "older v$version rows, seed $seed"
    done
}

# resume_one SEED VERSION FROM: one resume run on its own copy
resume_one() {
    dir=$work/$1
    name=v$2.$3
    cp "$(store_of "$dir/$3.db" $2)" "$dir/resume.$name.db"
    run resume "$dir/resume.$name.db" "$CASES" "$1" > "$dir/resume.$name.txt"
}

# Every resume of one seed runs at once, each on its own store, and the
# texts are held once all of them ended
resume_seed() {
    seed=$1
    dir=$work/$seed
    pids=
    for version in 5 4 3 2 1; do
        for from in fixture own; do
            resume_one "$seed" $version $from & pids="$pids $!"
        done
    done
    for pid in $pids; do
        wait $pid || fail "a resume run of seed $seed"
    done
    for version in 5 4 3 2 1; do
        for from in fixture own; do
            hold "cross.resume.$seed.v$version" "$dir/resume.v$version.$from.txt" ||
                fail "resume v$version from the $from rows, seed $seed"
        done
        sed '/^done$/q' "$dir/resume.v$version.own.txt" > "$dir/walk.v$version.txt"
        [ $version = 5 ] || [ $version = 1 ] || cmp -s "$dir/walk.v5.txt" "$dir/walk.v$version.txt" ||
            fail "the walk of version $version is not the walk of version 5, seed $seed"
    done
}

# seed_all SEED: the park, then every resume of one seed
seed_all() {
    park_seed "$1"
    resume_seed "$1"
}

# walks_seed MODE SEED: the course or the amend walks of one seed, parked,
# and the fixture's store and the run's own each resumed
walks_seed() {
    mode=$1
    seed=$2
    dir=$work/$seed
    mkdir -p "$dir"
    run $mode-park "$dir/$mode.own.db" "$WALK_CASES" "$seed" > "$dir/$mode.park.txt" ||
        fail "$mode park, seed $seed"
    hold "cross.$mode.park.$seed" "$dir/$mode.park.txt" || fail "$mode park text, seed $seed"
    fixture "$mode.$seed" "$dir/$mode.fixture.db" "$dir/$mode.own.db"
    same_rows "$dir/$mode.fixture.db" "$dir/$mode.own.db" || fail "$mode park rows, seed $seed"
    pids=
    for from in fixture own; do
        cp "$dir/$mode.$from.db" "$dir/$mode.resume.$from.db"
        run $mode-resume "$dir/$mode.resume.$from.db" "$WALK_CASES" "$seed" \
            > "$dir/$mode.resume.$from.txt" & pids="$pids $!"
    done
    for pid in $pids; do
        wait $pid || fail "a $mode resume run of seed $seed"
    done
    for from in fixture own; do
        hold "cross.$mode.resume.$seed" "$dir/$mode.resume.$from.txt" ||
            fail "$mode resume from the $from rows, seed $seed"
    done
}

# One contract with a course, parked, and taken from the fixture's row and
# from the run's own
course_check() {
    run course-park "$work/course.own.db" > "$work/course.park.txt" || fail "course park"
    hold cross.course.park "$work/course.park.txt" || fail "course park text"
    fixture course "$work/course.fixture.db" "$work/course.own.db"
    same_rows "$work/course.fixture.db" "$work/course.own.db" || fail "course park rows"
    for from in fixture own; do
        cp "$work/course.$from.db" "$work/course.take.$from.db"
        run course-take "$work/course.take.$from.db" > "$work/course.take.$from.txt" || {
            cat "$work/course.take.$from.txt"
            fail "course take from the $from row"
        }
        hold cross.course.take "$work/course.take.$from.txt" || fail "course take from the $from row"
    done
}

# The fork contract parked mid fork, its text and rows held; the fixture's
# store and the run's own then taken, and their malformed version 6 rows
# taken, the texts of one kind held to the same bytes
# fork_check KIND: KIND is fork, the fork caught mid flight, or wait, the
# fork whose lanes rest at their waits
fork_check() {
    kind=$1
    run $kind-park "$work/$kind.own.db" > "$work/$kind.park.txt" || fail "$kind park"
    hold "cross.$kind.park" "$work/$kind.park.txt" || fail "$kind park text"
    fixture "$kind" "$work/$kind.fixture.db" "$work/$kind.own.db"
    same_rows "$work/$kind.fixture.db" "$work/$kind.own.db" || fail "$kind park rows"
    for from in fixture own; do
        for mode in take rows; do
            cp "$work/$kind.$from.db" "$work/$kind.$mode.$from.db"
            run $kind-$mode "$work/$kind.$mode.$from.db" > "$work/$kind.$mode.$from.txt" ||
                fail "$kind $mode from the $from rows"
            hold "cross.$kind.$mode" "$work/$kind.$mode.$from.txt" ||
                fail "$kind $mode from the $from rows"
        done
    done
}

[ -n "$work" ] || fail "no work directory"
rm -rf "$work"
mkdir -p "$work"
# The seeds run side by side, each in a directory of its own
seed_pids=
for seed in $SEEDS; do
    seed_all "$seed" & seed_pids="$seed_pids $!"
    walks_seed courses "$seed" & seed_pids="$seed_pids $!"
    walks_seed amend "$seed" & seed_pids="$seed_pids $!"
done
course_check & seed_pids="$seed_pids $!"
fork_check fork & seed_pids="$seed_pids $!"
fork_check wait & seed_pids="$seed_pids $!"
for pid in $seed_pids; do
    wait $pid || fail "a run failed"
done

count() {
    pattern=$1
    shift
    cat "$@" | grep -c -- "$pattern" || true
}
echo "[engine-cross] ok: $(count '^case' "$work"/*/park.txt "$work"/*/resume.*.own.txt) walks," \
    "$(count '^row ' "$work"/*/park.txt) rows parked and" \
    "$(count '^row ' "$work"/*/resume.*.own.txt) left by the resumes; resumed as version 5," \
    "as $(count 'blob v4$' "$work"/*/older.v4.txt) of version 4," \
    "$(count 'blob v3$' "$work"/*/older.v3.txt) of version 3," \
    "$(count 'blob v2$' "$work"/*/older.v2.txt) of version 2 beside" \
    "$(count 'blob v3$' "$work"/*/older.v2.txt) a saved retry keeps at 3," \
    "and as $(count 'format 1$' "$work"/*/older.v1.txt) of format 1"
echo "[engine-cross] across $(ls "$work"/*/resume.*.txt | wc -l) resume runs:" \
    "$(count '^take resume.*: 0 fresh 1' "$work"/*/resume.*.txt) resumes," \
    "$(count '^take claim.*: 0 fresh 1' "$work"/*/resume.*.txt) claims," \
    "$(count ' kind 22 ' "$work"/*/resume.*.txt) releases," \
    "$(count ' kind 10 ' "$work"/*/resume.*.txt) parks"
echo "[engine-cross] course: $(count '^case' "$work"/*/courses.park.txt) walks parked," \
    "$(count '^row ' "$work"/*/courses.park.txt) rows left," \
    "$(count '^left in the wait' "$work"/*/courses.park.txt) of them written inside a retry wait;" \
    "across $(ls "$work"/*/courses.resume.*.txt | wc -l) resume runs" \
    "$(count '^ take resume.*: 0 fresh 1' "$work"/*/courses.resume.*.txt) resumes," \
    "$(count '^ take claim: 0 fresh 1' "$work"/*/courses.resume.*.txt) claims," \
    "$(count '^  step ' "$work"/*/courses.resume.*.txt) course steps," \
    "$(count ' kind 18 ' "$work"/*/courses.resume.*.txt) courses finished," \
    "$(count ' kind 19 ' "$work"/*/courses.resume.*.txt) halted," \
    "$(count ' kind 20 ' "$work"/*/courses.resume.*.txt) cancelled"
echo "[engine-cross] amend: $(count '^case' "$work"/*/amend.park.txt) walks parked as version 1," \
    "$(count '^row ' "$work"/*/amend.park.txt) rows left," \
    "$(count '^left in the wait' "$work"/*/amend.park.txt) of them written inside a retry wait;" \
    "across $(ls "$work"/*/amend.resume.*.txt | wc -l) resume runs" \
    "$(count ' kind 21 ' "$work"/*/amend.resume.*.txt) amended," \
    "$(count '^ take .*: [1-9][0-9]* fresh 0' "$work"/*/amend.resume.*.txt) takes refused," \
    "$(count '^  vows_fn' "$work"/*/amend.resume.*.txt) vows_fn calls," \
    "$(count '^  step ' "$work"/*/amend.resume.*.txt) course steps"
echo "[engine-cross] one course row taken from the fixture's row and from its own alike"
echo "[engine-cross] fork: $(count '^scenario' "$work"/fork.park.txt) scenarios parked," \
    "$(sed -n '/^done$/,$p' "$work"/fork.park.txt | grep -c 'blob v6$') rows of version 6 and" \
    "$(sed -n '/^done$/,$p' "$work"/fork.park.txt | grep -c 'blob v5$') of version 5 left;" \
    "$(count '^variant' "$work"/fork.rows.own.txt) malformed or edge rows," \
    "$(count '^ resume [1-9]' "$work"/fork.rows.own.txt) refused at resume," \
    "$(count '^  course fork: [1-9]' "$work"/fork.rows.own.txt) refused at the fork's poll;" \
    "$(count '^  step [0-9]* fork' "$work"/*/courses.resume.own.txt "$work"/*/amend.resume.own.txt) fork polls" \
    "and $(count ' blob v6$' "$work"/*/courses.park.txt "$work"/*/amend.park.txt) version 6 rows in the course walks"
echo "[engine-cross] lane waits: $(count '^scenario' "$work"/wait.park.txt) scenarios parked," \
    "$(sed -n '/^done$/,$p' "$work"/wait.park.txt | grep -c 'blob v6$') rows of version 6 left," \
    "$(count ' 6:[0-9]*:0' "$work"/wait.take.own.txt) reads of a lane resting after a take;" \
    "$(count '^variant' "$work"/wait.rows.own.txt) rows of wait fields," \
    "$(count '^ resume [1-9]' "$work"/wait.rows.own.txt) refused at resume," \
    "$(count '^  course fork: [1-9]' "$work"/wait.rows.own.txt) refused at the fork's poll"
